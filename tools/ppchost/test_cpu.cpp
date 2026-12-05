// SPDX-License-Identifier: MPL-2.0
//
// Runs the full-system PowerPC core against instruction test vectors: one instruction a line, with
// the operands and the expected result, XER, CR and FPSCR. The format is DingusPPC's
// (ppcinttests.csv and ppcfloattests.csv); the files are given on the command line as a directory.
// With -jit after the directory, every vector runs through the translator instead (a block of one
// instruction each; docs/ppc/08-speed.md section 5).

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <limits>
#include <string>
#include <vector>

#include "emu68/ppc/cpu.hpp"
#include "emu68/ppc/jit.hpp"
#include "emu68/ppc/memory.hpp"
#include "jit_host.hpp"

using namespace Emu68::PPC;

namespace {

constexpr uint32_t RAM_SIZE = 0x10000;
constexpr uint32_t CODE_ADDRESS = 0x1000;

Cpu cpu;
uint8_t ram[RAM_SIZE];
bool exception_seen;
int tested;
int failed;
int shown;

uint32_t busRead(void*, uint32_t, int) { return 0xFFFFFFFF; }
void busWrite(void*, uint32_t, int, uint32_t) {}
void onException(Cpu*, uint32_t, uint32_t, uint32_t) { exception_seen = true; }

std::vector<std::string> split(const char* line)
{
    std::vector<std::string> tokens;
    std::string token;
    for (const char* p = line; *p && *p != '\n' && *p != '\r'; p++) {
        if (*p == ',') {
            tokens.push_back(token);
            token.clear();
        } else {
            token += *p;
        }
    }
    tokens.push_back(token);
    return tokens;
}

double parseDouble(const std::string& text)
{
    if (text == "snan") {
        return std::numeric_limits<double>::signaling_NaN();
    }
    if (text == "qnan") {
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (text == "FLT_MAX") {
        return std::numeric_limits<float>::max();
    }
    if (text == "-FLT_MAX") {
        return -std::numeric_limits<float>::max();
    }
    if (text == "FLT_MIN") {
        return std::numeric_limits<float>::min();
    }
    if (text == "-FLT_MIN") {
        return -std::numeric_limits<float>::min();
    }
    if (text == "DBL_MAX") {
        return std::numeric_limits<double>::max();
    }
    if (text == "-DBL_MAX") {
        return -std::numeric_limits<double>::max();
    }
    if (text == "DBL_MIN") {
        return std::numeric_limits<double>::min();
    }
    if (text == "-DBL_MIN") {
        return -std::numeric_limits<double>::min();
    }
    return strtod(text.c_str(), nullptr);
}

void runOne(uint32_t opcode)
{
    const uint32_t raw = BE32(opcode);
    memcpy(ram + CODE_ADDRESS, &raw, 4);
    mmuDmaWritten(&cpu, CODE_ADDRESS, 4);       // the translation of the previous vector is thrown away
    cpu.pc = CODE_ADDRESS;
    cpu.msr = MSR_FP;
    mmuSelectTables(&cpu);
    exception_seen = false;
    cpuRun(&cpu, 1);
}

bool startsWith(const std::string& text, const char* prefix)
{
    return text.compare(0, strlen(prefix), prefix) == 0;
}

void runIntegerTests(const std::string& path)
{
    FILE* file = fopen(path.c_str(), "r");
    if (file == nullptr) {
        printf("cannot open %s\n", path.c_str());
        exit(2);
    }
    char line[512];
    int line_number = 0;
    while (fgets(line, sizeof(line), file)) {
        line_number++;
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }
        const std::vector<std::string> tokens = split(line);
        if (tokens.size() < 5) {
            continue;
        }
        const uint32_t opcode = (uint32_t)strtoul(tokens[1].c_str(), nullptr, 16);
        uint32_t dest = 0;
        uint32_t a = 0;
        uint32_t b = 0;
        uint32_t want_xer = 0;
        uint32_t want_cr = 0;
        for (size_t i = 2; i < tokens.size(); i++) {
            const std::string& token = tokens[i];
            if (startsWith(token, "rD=")) {
                dest = (uint32_t)strtoul(token.c_str() + 3, nullptr, 16);
            } else if (startsWith(token, "rA=")) {
                a = (uint32_t)strtoul(token.c_str() + 3, nullptr, 16);
            } else if (startsWith(token, "rB=")) {
                b = (uint32_t)strtoul(token.c_str() + 3, nullptr, 16);
            } else if (startsWith(token, "XER=")) {
                want_xer = (uint32_t)strtoul(token.c_str() + 4, nullptr, 16);
            } else if (startsWith(token, "CR=")) {
                want_cr = (uint32_t)strtoul(token.c_str() + 3, nullptr, 16);
            }
        }
        cpu.gpr[3] = a;
        cpu.gpr[4] = b;
        cpu.xer = 0;
        cpu.cr = 0;
        runOne(opcode);
        tested++;
        const bool compare_only = startsWith(tokens[0], "CMP");
        if (exception_seen || (!compare_only && cpu.gpr[3] != dest) || cpu.xer != want_xer || cpu.cr != want_cr) {
            failed++;
            if (shown++ < 40) {
                printf("%s:%d %s %08x a=%08x b=%08x: want rD=%08x XER=%08x CR=%08x, got rD=%08x XER=%08x CR=%08x%s\n",
                       "int", line_number, tokens[0].c_str(), opcode, a, b, dest, want_xer, want_cr, cpu.gpr[3],
                       cpu.xer, cpu.cr, exception_seen ? " (exception)" : "");
            }
        }
    }
    fclose(file);
}

void runFloatTests(const std::string& path)
{
    FILE* file = fopen(path.c_str(), "r");
    if (file == nullptr) {
        printf("cannot open %s\n", path.c_str());
        exit(2);
    }
    char line[512];
    int line_number = 0;
    while (fgets(line, sizeof(line), file)) {
        line_number++;
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }
        const std::vector<std::string> tokens = split(line);
        if (tokens.size() < 5) {
            continue;
        }
        const uint32_t opcode = (uint32_t)strtoul(tokens[1].c_str(), nullptr, 16);
        uint64_t dest = 0;
        double a = 0;
        double b = 0;
        double c = 0;
        uint32_t want_fpscr = 0;
        uint32_t want_cr = 0;
        uint32_t fpscr = 0;
        for (size_t i = 2; i < tokens.size(); i++) {
            const std::string& token = tokens[i];
            if (startsWith(token, "frD=")) {
                dest = strtoull(token.c_str() + 4, nullptr, 16);
            } else if (startsWith(token, "frA=")) {
                a = parseDouble(token.substr(4));
            } else if (startsWith(token, "frB=")) {
                b = parseDouble(token.substr(4));
            } else if (startsWith(token, "frC=")) {
                c = parseDouble(token.substr(4));
            } else if (startsWith(token, "round=")) {
                const std::string mode = token.substr(6, 3);
                fpscr = mode == "RTZ" ? 1 : (mode == "RPI" ? 2 : (mode == "RNI" ? 3 : (mode == "VEN" ? 0x80 : 0)));
            } else if (startsWith(token, "FPSCR=")) {
                want_fpscr = (uint32_t)strtoul(token.c_str() + 6, nullptr, 16);
            } else if (startsWith(token, "CR=")) {
                want_cr = (uint32_t)strtoul(token.c_str() + 3, nullptr, 16);
            }
        }
        cpu.fpr_bits[3] = 0;
        cpu.fpr[4] = a;
        cpu.fpr[5] = b;
        cpu.fpr[6] = c;
        cpu.fpscr = fpscr;
        cpu.cr = 0;
        runOne(opcode);
        tested++;
        const bool compare_only = startsWith(tokens[0], "FCMP");
        if (exception_seen || (!compare_only && cpu.fpr_bits[3] != dest) || cpu.fpscr != want_fpscr ||
            cpu.cr != want_cr) {
            failed++;
            if (shown++ < 40) {
                printf("float:%d %s: want frD=%016llx FPSCR=%08x CR=%08x, got frD=%016llx FPSCR=%08x CR=%08x%s\n   %s",
                       line_number, tokens[0].c_str(), (unsigned long long)dest, want_fpscr, want_cr,
                       (unsigned long long)cpu.fpr_bits[3], cpu.fpscr, cpu.cr, exception_seen ? " (exception)" : "",
                       line);
            }
        }
    }
    fclose(file);
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        printf("usage: test_cpu DIRECTORY [-jit]   (DIRECTORY holding ppcinttests.csv and ppcfloattests.csv)\n");
        return 2;
    }
    const bool jit = argc > 2 && !strcmp(argv[2], "-jit");
    cpuInit(&cpu, 0x00080200);
    cpu.bus.read = busRead;
    cpu.bus.write = busWrite;
    cpu.trace_exception = onException;
    cpuAddRegion(&cpu, 0, RAM_SIZE, ram, true);
    if (jit) {
        JitHost host = {};
        JitOptions options = {};
        options.max_block = 1;
        if (!JitNativeHost::make(&host, 4) || !jitAttach(&cpu, &host, &options)) {
            printf("the translator cannot run here\n");
            return 2;
        }
    }

    const std::string directory = argv[1];
    runIntegerTests(directory + "/ppcinttests.csv");
    const int integer_tested = tested;
    const int integer_failed = failed;
    printf("integer: %d tested, %d failed\n", integer_tested, integer_failed);
    shown = 0;
    runFloatTests(directory + "/ppcfloattests.csv");
    printf("floating point: %d tested, %d failed\n", tested - integer_tested, failed - integer_failed);
    if (jit) {
        JitStats stats;
        jitGetStats(&cpu, &stats);
        printf("translator: %llu blocks translated, %llu instructions executed by the interpreter from them\n",
               (unsigned long long)stats.blocks_translated, (unsigned long long)stats.fallback_instructions);
    }
    return failed ? 1 : 0;
}
