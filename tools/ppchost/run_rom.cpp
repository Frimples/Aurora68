// SPDX-License-Identifier: MPL-2.0
//
// First light for a Macintosh ROM on the full-system PowerPC core: the ROM at the top of memory, RAM
// at the bottom, and nothing else. Every access to a device that is not there is logged (once an
// address), so the log is the list of what the ROM wants, in the order it wants it.
//
//   run_rom ROM [-n INSTRUCTIONS] [-ram MiB] [-trace] [-x]      -x also logs every exception

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>

#include "emu68/ppc/cpu.hpp"
#include "emu68/ppc/memory.hpp"

using namespace Emu68::PPC;

namespace {

Cpu cpu;
std::map<uint32_t, int> seen;
bool log_exceptions;
int exception_count;

uint32_t busRead(void*, uint32_t address, int size)
{
    if (seen[address]++ == 0) {
        printf("%12llu  pc=%08x  read%d  %08x\n", (unsigned long long)cpu.insn_count, cpu.pc, size * 8, address);
    }
    return 0;
}

void busWrite(void*, uint32_t address, int size, uint32_t value)
{
    if (seen[address | 1]++ == 0 || size != 4) {
        if (seen[address | 1] < 4) {
            printf("%12llu  pc=%08x  write%d %08x = %x\n", (unsigned long long)cpu.insn_count, cpu.pc, size * 8,
                   address, value);
        }
    }
}

void onException(Cpu* c, uint32_t vector, uint32_t srr0, uint32_t bits)
{
    exception_count++;
    if (log_exceptions || vector == VEC_PROGRAM || vector == VEC_MACHINE_CHECK) {
        if (exception_count < 200) {
            printf("%12llu  exception %04x at %08x (bits %08x, msr %08x, dar %08x)\n",
                   (unsigned long long)c->insn_count, vector, srr0, bits, c->msr, c->spr[SPR_DAR]);
        }
    }
}

void onInstruction(Cpu* c, uint32_t opcode)
{
    printf("%08x: %08x\n", c->pc, opcode);
}

}  // namespace

int main(int argc, char** argv)
{
    const char* rom_path = nullptr;
    uint64_t instructions = 10000000;
    uint32_t ram_mib = 64;
    bool trace = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n") && i + 1 < argc) {
            instructions = strtoull(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-ram") && i + 1 < argc) {
            ram_mib = (uint32_t)strtoul(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-trace")) {
            trace = true;
        } else if (!strcmp(argv[i], "-x")) {
            log_exceptions = true;
        } else {
            rom_path = argv[i];
        }
    }
    if (rom_path == nullptr) {
        printf("usage: run_rom ROM [-n INSTRUCTIONS] [-ram MiB] [-trace] [-x]\n");
        return 2;
    }
    FILE* file = fopen(rom_path, "rb");
    if (file == nullptr) {
        printf("cannot open %s\n", rom_path);
        return 2;
    }
    static uint8_t rom[0x400000];
    if (fread(rom, 1, sizeof(rom), file) != sizeof(rom)) {
        printf("%s is not a 4 MB ROM\n", rom_path);
        return 2;
    }
    fclose(file);
    uint8_t* ram = (uint8_t*)calloc(ram_mib, 0x100000);

    cpuInit(&cpu, 0x00080200);      // a PowerPC 750
    cpu.bus.read = busRead;
    cpu.bus.write = busWrite;
    cpu.trace_exception = onException;
    if (trace) {
        cpu.trace_insn = onInstruction;
    }
    cpuAddRegion(&cpu, 0, ram_mib * 0x100000, ram, true);
    cpuAddRegion(&cpu, 0xFFC00000, sizeof(rom), rom, false);

    cpuRun(&cpu, instructions);

    printf("\nstopped after %llu instructions at pc=%08x lr=%08x msr=%08x, %d exceptions%s%s\n",
           (unsigned long long)cpu.insn_count, cpu.pc, cpu.lr, cpu.msr, exception_count,
           cpu.stop_reason ? ": " : "", cpu.stop_reason ? cpu.stop_reason : "");
    for (int i = 0; i < 32; i += 4) {
        printf("  r%-2d %08x %08x %08x %08x\n", i, cpu.gpr[i], cpu.gpr[i + 1], cpu.gpr[i + 2], cpu.gpr[i + 3]);
    }
    return 0;
}
