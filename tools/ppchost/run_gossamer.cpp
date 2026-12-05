// SPDX-License-Identifier: MPL-2.0
//
// The Gossamer machine (emu68/src/ppcsys) as a program on the development machine: the Beige G3's ROM
// with the modelled chips around it. The serial port's output goes to standard output; the machine's
// own messages are prefixed with "[machine]" and this program's with "[host]".
//
//   run_gossamer ROM [-ram MiB] [-n INSTRUCTIONS] [-x] [-io] [-progress INSTRUCTIONS] [-nvram FILE]
//                [-ips N] [-stdin] [-type TEXT] [-adb] [-stop-on-loop] [-stats] [-regs] [-peek ADDR] [-watch ADDR]
//                [-of NAME=VALUE]...
//
//   -x          log every exception (program exceptions and machine checks are always logged)
//   -io         log every access no device claimed (once an address)
//   -progress   a line with the instruction count, PC and MSR this often (default 50000000; 0: never)
//   -nvram      keep the NVRAM in FILE and the Cuda's parameter RAM in FILE.pram
//   -ips        instructions per microsecond of machine time (default: the machine's)
//   -stdin      standard input is the serial port's input
//   -type       lines to type on the serial port, each at an Open Firmware prompt ("\r" is return)
//   -adb        attach an ADB keyboard and mouse
//   -keys       lines to type on the ADB keyboard (implies -adb), each at a prompt on the serial port;
//               letters, digits, space, return ("\r") and . , / ; ' [ ] - = \ and +
//   -stop-on-loop  stop when the PC stays put
//   -trace      print every instruction executed (-trace-from N: from instruction N on); -trace-reg N adds
//               general register N to each line (24: the 68k PC while the ROM's 68k emulator runs)
//   -watch ADDR log the accesses to the 4 KB page of device space at ADDR (the first 2000, or
//               -watch-count N of them, starting at instruction -watch-from N)
//   -regs       the general registers with each progress line
//   -peek ADDR  show the 32-bit word at this physical address with each progress line and at the end
//   -dump ADDR LENGTH  at the end, physical memory from ADDR (both in hexadecimal)
//   -vdump ADDR LENGTH  the same with ADDR an effective address, translated as a load would be with the MSR at
//               the end (with data translation on: the page table and BATs Mac OS has set); "--------" for
//               a word that has no translation
//   -stats      at the end, the exceptions taken by vector and how often each 4 KB page of device space
//               was read and written
//   -vram MiB   attach the display with this much video RAM (1, 2, 4 or 8)
//   -shot FILE  write the screen to FILE as a PPM at the end (implies -vram 2); with -shot-every N also
//               every N instructions, as FILE with the instruction count before its extension, when the
//               picture has changed
//   -rage-id HEX  give the display another PCI device identifier (to see which ones the ROM accepts)
//   -mouse-at N DX DY  move the ADB mouse by DX, DY from instruction N on (implies -adb)
//   -trace-rage FROM TO  log every write to the display's drawing engine and every operation it draws, from
//               instruction FROM to instruction TO (docs/ppc/04-display.md section 8)
//   -click-at N  press and release the mouse button at instruction N (implies -adb); the option may be
//               repeated, in rising order of N: two of them 15000000 apart are a double click
//   -monitor SENSE EXTENDED  the monitor's sense code and extended sense code, in hexadecimal (default 6 0B,
//               a multiple scan 17 inch display; 2 21 is the 12 inch RGB display)
//   -keys-at N  with a display Open Firmware's prompt is on the screen, where this program cannot see it:
//               -keys starts typing at instruction N (default 120000000) and waits -keys-gap N
//               instructions (default 40000000) after each return
//   -hd IMAGE   an ATA disk on the first IDE channel (drive 0); -hd2 IMAGE the same on the second channel.
//               What the guest writes is kept in memory and lost at the end, unless -hdwrite is given:
//               Mac OS writes to a volume whenever it mounts it. -snapshot says the default out loud.
//   -cd IMAGE   a CD-ROM drive (ATAPI) as drive 0 of the second IDE channel, where the Beige G3 has its
//               own, with IMAGE as the disc: a data image of 2048-byte sectors (.iso, .cdr, .toast).
//               "-cd none" is the drive without a disc. Never written to.
//   -hdlog      log every block access (the first 4000; -hdlog-count N for another number) and every
//               command the drives are given
//   -lowmem     with each progress line and at the end, what the Mac OS low-memory globals say: Ticks,
//               the boot drive, the system version, the current application, the drive queue with each
//               drive's driver, and the mounted volumes
//   -fixed-clock  the clock chip starts at the same date and time in every run, so that two runs with the
//               same options are the same run
//   -of NAME=VALUE  set an Open Firmware configuration variable in the NVRAM before starting, as
//               setenv would (for example -of auto-boot?=false -of output-device=ttya). Open Firmware
//               writes its defaults on the first start with an empty NVRAM; the option needs them there.
//   -jit        run with the translator (docs/ppc/08-speed.md section 5); -jit-check also runs every block
//               with the interpreter and compares (lockstep, slow); -jit-interp translates every instruction
//               as a call to the interpreter (the translator's skeleton alone); -jit-block N caps a block
//               at N instructions; -jit-code MiB the code memory (default 32)
//   -histogram N  at the end, the N most executed kinds of instruction (with -jit: of those the
//               interpreter ran for the translator, the ones still to translate)

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "emu68/ppc/cpu.hpp"
#include "emu68/ppc/gossamer.hpp"
#include "emu68/ppc/jit.hpp"
#include "emu68/ppc/memory.hpp"
#include "jit_host.hpp"

using namespace Emu68::PPC;

namespace {

Gossamer machine;
std::map<uint64_t, int> seen;
bool log_exceptions;
bool log_unknown;
bool serial_stdin;
int exception_count;
int serial_column;
uint64_t serial_characters;
std::string nvram_path;
std::string typed;
size_t typed_position;
uint64_t serial_polls;
bool typed_waiting = true;          // for Open Firmware's prompt before the next line is typed
char serial_last;

void endSerialLine()
{
    if (serial_column != 0) {
        putchar('\n');
        serial_column = 0;
    }
}

void hostLog(void*, const char* line)
{
    endSerialLine();
    printf("[machine] %12llu  %s\n", (unsigned long long)machine.cpu.insn_count, line);
}

void serialOut(void*, int channel, uint8_t character)
{
    if (channel != 0) {
        return;
    }
    serial_characters++;
    if (character == '\r') {
        return;
    }
    if (serial_last == '>' && character == ' ') {
        typed_waiting = false;
    }
    serial_last = (char)character;
    putchar(character);
    serial_column = character == '\n' ? 0 : serial_column + 1;
    fflush(stdout);
}

int serialIn(void*, int channel)
{
    if (channel != 0) {
        return -1;
    }
    serial_polls++;
    if (typed_position < typed.size()) {
        // Paced, so that the guest's input routine sees one key at a time, and a line is only typed
        // at a prompt ("> "): a command that is still running would lose it
        if (!typed_waiting && serial_polls % 2000 == 0) {
            const uint8_t character = (uint8_t)typed[typed_position++];
            typed_waiting = character == '\r';
            return character;
        }
        return -1;
    }
    if (serial_stdin && serial_polls % 500 == 0) {
        uint8_t character;
        if (read(STDIN_FILENO, &character, 1) == 1) {
            return character == '\n' ? '\r' : character;
        }
    }
    return -1;
}

std::string storagePath(StorageKind kind)
{
    return kind == STORAGE_NVRAM ? nvram_path : nvram_path + ".pram";
}

bool storageLoad(void*, StorageKind kind, uint8_t* data, uint32_t size)
{
    if (nvram_path.empty()) {
        return false;
    }
    FILE* file = fopen(storagePath(kind).c_str(), "rb");
    if (file == nullptr) {
        return false;
    }
    const bool complete = fread(data, 1, size, file) == size;
    fclose(file);
    return complete;
}

void storageSave(void*, StorageKind kind, const uint8_t* data, uint32_t size)
{
    if (nvram_path.empty()) {
        return;
    }
    FILE* file = fopen(storagePath(kind).c_str(), "wb");
    if (file == nullptr) {
        printf("[host] cannot write %s\n", storagePath(kind).c_str());
        return;
    }
    fwrite(data, 1, size, file);
    fclose(file);
}

bool fixed_clock;

uint32_t timeOfDay(void*)
{
    if (fixed_clock) {
        return 3871800000u;     // 9 September 2026, 12:00: the same run every time
    }
    // Seconds from 1904 to 1970, then local time
    const time_t now = time(nullptr);
    struct tm local;
    localtime_r(&now, &local);
    return (uint32_t)(now + local.tm_gmtoff) + 2082844800u;
}

void powerRequest(void*, PowerRequest request)
{
    endSerialLine();
    printf("[host] the guest asked to %s\n", request == POWER_RESTART ? "restart" : "switch off");
}

void unknownAccessLog(void*, uint32_t address, int size, uint32_t value, bool is_write)
{
    if (!log_unknown) {
        return;
    }
    const uint64_t key = ((uint64_t)address << 1) | (is_write ? 1 : 0);
    if (seen[key]++ != 0) {
        return;
    }
    endSerialLine();
    if (is_write) {
        printf("[io] %12llu  pc=%08x  write%-2d %08x = %x\n", (unsigned long long)machine.cpu.insn_count,
               machine.cpu.pc, size * 8, address, value);
    } else {
        printf("[io] %12llu  pc=%08x  read%-2d  %08x\n", (unsigned long long)machine.cpu.insn_count,
               machine.cpu.pc, size * 8, address);
    }
}

// -stats: this program puts itself between the core and the machine's bus functions and counts
Bus machine_bus;
std::map<uint32_t, uint64_t> vector_counts;
std::map<uint32_t, uint64_t> page_reads;
std::map<uint32_t, uint64_t> page_writes;

bool watching;
uint32_t watch_page;
uint64_t watch_from;
int watch_left = 2000;

void endSerialLine();

uint32_t countingRead(void* opaque, uint32_t address, int size)
{
    page_reads[address >> 12]++;
    const uint32_t value = machine_bus.read(opaque, address, size);
    if (watching && (address >> 12) == watch_page && machine.cpu.insn_count >= watch_from && watch_left > 0) {
        watch_left--;
        endSerialLine();
        printf("[watch] %12llu  pc=%08x  read%-2d  %08x -> %x\n", (unsigned long long)machine.cpu.insn_count,
               machine.cpu.pc, size * 8, address, value);
    }
    return value;
}

void countingWrite(void* opaque, uint32_t address, int size, uint32_t value)
{
    page_writes[address >> 12]++;
    if (watching && (address >> 12) == watch_page && machine.cpu.insn_count >= watch_from && watch_left > 0) {
        watch_left--;
        endSerialLine();
        printf("[watch] %12llu  pc=%08x  write%-2d %08x = %x\n", (unsigned long long)machine.cpu.insn_count,
               machine.cpu.pc, size * 8, address, value);
    }
    machine_bus.write(opaque, address, size, value);
}

void printStats()
{
    printf("[host] exceptions by vector:");
    for (const auto& vector : vector_counts) {
        printf("  %04x: %llu", vector.first, (unsigned long long)vector.second);
    }
    printf("\n[host] device accesses by page:\n");
    for (const auto& page : page_reads) {
        page_writes[page.first] += 0;
    }
    for (const auto& page : page_writes) {
        printf("  %08x  %10llu reads %10llu writes\n", page.first << 12, (unsigned long long)page_reads[page.first],
               (unsigned long long)page.second);
    }
}

uint32_t last_exception_at;
int same_exception_count;

// The last exceptions taken, for the end of a run that stopped on a crash
struct ExceptionRecord {
    uint64_t at;
    uint32_t vector, srr0, bits, msr, dar, lr;
};
constexpr int RECENT_EXCEPTIONS = 48;
ExceptionRecord recent_exceptions[RECENT_EXCEPTIONS];
uint64_t recent_exception_count;

void printRecentExceptions()
{
    const uint64_t count = recent_exception_count < RECENT_EXCEPTIONS ? recent_exception_count : RECENT_EXCEPTIONS;
    for (uint64_t i = recent_exception_count - count; i < recent_exception_count; i++) {
        const ExceptionRecord* record = &recent_exceptions[i % RECENT_EXCEPTIONS];
        printf("[host] %12llu  exception %04x at %08x (bits %08x, msr %08x, dar %08x, lr %08x)\n",
               (unsigned long long)record->at, record->vector, record->srr0, record->bits, record->msr,
               record->dar, record->lr);
    }
}

constexpr uint64_t CRASH_INSTRUCTIONS = 500000000;     // about seven seconds of a real G3's time
uint64_t same_exception_since;

bool logged_vectors[16];            // -log-vector: exception vectors logged in full, by vector >> 8

void onException(Cpu* cpu, uint32_t vector, uint32_t srr0, uint32_t bits)
{
    exception_count++;
    vector_counts[vector]++;
    recent_exceptions[recent_exception_count++ % RECENT_EXCEPTIONS] = {cpu->insn_count, vector, srr0, bits,
                                                                       cpu->msr, cpu->spr[SPR_DAR], cpu->lr};
    // A program exception or machine check at one address over and over, with no other exception between
    // for a long time (no timer, no interrupt), is a guest that has crashed. A short run of them is not: Mac
    // OS 9's 68k emulator calls its kernel with a trap at one address from a 68k loop, hundreds of instructions
    // apart, and its idle task does the same each time it goes to sleep (docs/ppc/07-macos9.md).
    if (vector != VEC_PROGRAM && vector != VEC_MACHINE_CHECK) {
        last_exception_at = 0xFFFFFFFF;
    } else {
        if (srr0 != last_exception_at) {
            same_exception_since = cpu->insn_count;
        }
        same_exception_count = srr0 == last_exception_at ? same_exception_count + 1 : 0;
        last_exception_at = srr0;
        if (same_exception_count >= 16 && cpu->insn_count - same_exception_since > CRASH_INSTRUCTIONS) {
            cpuStop(cpu, "the same exception keeps recurring: the guest has crashed");
        }
        if (same_exception_count > 3) {
            return;
        }
    }
    if (vector < 0x1000 && logged_vectors[vector >> 8]) {
        // -log-vector: every one of these, with the DSISR beside the DAR
        endSerialLine();
        printf("[vec] %12llu  exception %04x at %08x (bits %08x, msr %08x, dar %08x, dsisr %08x, lr %08x)\n",
               (unsigned long long)cpu->insn_count, vector, srr0, bits, cpu->msr, cpu->spr[SPR_DAR],
               cpu->spr[SPR_DSISR], cpu->lr);
        return;
    }
    if (log_exceptions || vector == VEC_PROGRAM || vector == VEC_MACHINE_CHECK) {
        static int logged;
        if (logged++ < 2000) {
            endSerialLine();
            printf("[cpu] %12llu  exception %04x at %08x (bits %08x, msr %08x, dar %08x, lr %08x)\n",
                   (unsigned long long)cpu->insn_count, vector, srr0, bits, cpu->msr, cpu->spr[SPR_DAR], cpu->lr);
        }
    }
}

uint64_t trace_from;
int trace_register = -1;

void onInstruction(Cpu* cpu, uint32_t opcode)
{
    if (cpu->insn_count < trace_from) {
        return;
    }
    if (trace_register >= 0) {
        printf("%08x: %08x  r%d=%08x\n", cpu->pc, opcode, trace_register, cpu->gpr[trace_register]);
        return;
    }
    printf("%08x: %08x\n", cpu->pc, opcode);
}

void printState(const char* why)
{
    const Cpu* cpu = &machine.cpu;
    endSerialLine();
    printf("\n[host] %s after %llu instructions: pc=%08x lr=%08x msr=%08x, %d exceptions, %llu serial characters%s%s\n",
           why, (unsigned long long)cpu->insn_count, cpu->pc, cpu->lr, cpu->msr, exception_count,
           (unsigned long long)serial_characters, cpu->stop_reason ? ": " : "",
           cpu->stop_reason ? cpu->stop_reason : "");
    for (int i = 0; i < 32; i += 4) {
        printf("  r%-2d %08x %08x %08x %08x\n", i, cpu->gpr[i], cpu->gpr[i + 1], cpu->gpr[i + 2], cpu->gpr[i + 3]);
    }
    printf("  srr0 %08x srr1 %08x ctr %08x cr %08x dec %08x  irq %d events %016llx mask %016llx\n",
           cpu->spr[SPR_SRR0], cpu->spr[SPR_SRR1], cpu->ctr, cpu->cr, cpuDecrementer(cpu), cpu->external_irq,
           (unsigned long long)machine.heathrow.irq_events, (unsigned long long)machine.heathrow.irq_mask);
}

// Open Firmware 1.x/2.x keeps its configuration variables in the last 2 KB of the NVRAM: a header
// (signature 1275, version, pages, checksum, the bounds of the free space), a word of flags, the
// integer variables, and for each string variable its address and length; the strings are packed
// downward from the end. The checksum makes the 16-bit one's complement sum of the partition FFFF.
constexpr uint32_t OF_PARTITION = 0x1800;
constexpr uint32_t OF_PARTITION_SIZE = 0x800;

const char* const OF_FLAGS[] = {"little-endian?", "real-mode?", "auto-boot?", "diag-switch?",
                                "fcode-debug?",   "oem-banner?", "oem-logo?", "use-nvramrc?"};
const char* const OF_INTEGERS[] = {"real-base",      "real-size",       "virt-base",    "virt-size",    "load-base",
                                   "pci-probe-list", "screen-#columns", "screen-#rows", "selftest-#megs"};
const char* const OF_STRINGS[] = {"boot-device",   "boot-file",  "diag-device", "diag-file", "input-device",
                                  "output-device", "oem-banner", "oem-logo",    "nvramrc",   "boot-command"};
constexpr uint32_t OF_FLAGS_OFFSET = 0x0C;
constexpr uint32_t OF_INTEGERS_OFFSET = 0x10;
constexpr uint32_t OF_STRINGS_OFFSET = 0x34;

uint32_t get16(const uint8_t* p)
{
    return (uint32_t)(p[0] << 8) | p[1];
}

void put16(uint8_t* p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

uint16_t ofChecksum(const uint8_t* partition)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < OF_PARTITION_SIZE; i += 2) {
        sum += get16(partition + i);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return (uint16_t)sum;
}

bool ofSetVariable(uint8_t* nvram, const std::string& name, const std::string& value)
{
    uint8_t* partition = nvram + OF_PARTITION;
    if (get16(partition) != 0x1275 || partition[3] * 256u != OF_PARTITION_SIZE || ofChecksum(partition) != 0xFFFF) {
        printf("[host] the NVRAM has no Open Firmware configuration yet: start once without -of\n");
        return false;
    }
    bool found = false;
    for (size_t i = 0; i < sizeof(OF_FLAGS) / sizeof(OF_FLAGS[0]); i++) {
        if (name == OF_FLAGS[i]) {
            const uint8_t bit = (uint8_t)(0x80 >> i);
            partition[OF_FLAGS_OFFSET] = (uint8_t)((partition[OF_FLAGS_OFFSET] & ~bit) | (value == "true" ? bit : 0));
            found = true;
        }
    }
    for (size_t i = 0; i < sizeof(OF_INTEGERS) / sizeof(OF_INTEGERS[0]); i++) {
        if (name == OF_INTEGERS[i]) {
            const uint32_t number = (uint32_t)strtoul(value.c_str(), nullptr, 16);
            put16(partition + OF_INTEGERS_OFFSET + i * 4, number >> 16);
            put16(partition + OF_INTEGERS_OFFSET + i * 4 + 2, number & 0xFFFF);
            found = true;
        }
    }
    for (size_t i = 0; i < sizeof(OF_STRINGS) / sizeof(OF_STRINGS[0]); i++) {
        if (name != OF_STRINGS[i]) {
            continue;
        }
        found = true;
        // Take the old string out by moving the strings below it up, then put the new one at the bottom
        uint8_t* entry = partition + OF_STRINGS_OFFSET + i * 4;
        const uint32_t old_address = get16(entry);
        const uint32_t old_length = get16(entry + 2);
        const uint32_t here = get16(partition + 6);
        uint32_t top = get16(partition + 8);
        if (top + old_length < here + value.size()) {
            printf("[host] no room in the NVRAM for %s\n", name.c_str());
            return false;
        }
        memmove(nvram + top + old_length, nvram + top, old_address - top);
        for (size_t j = 0; j < sizeof(OF_STRINGS) / sizeof(OF_STRINGS[0]); j++) {
            uint8_t* other = partition + OF_STRINGS_OFFSET + j * 4;
            if (get16(other) < old_address) {
                put16(other, get16(other) + old_length);
            }
        }
        top = top + old_length - (uint32_t)value.size();
        memcpy(nvram + top, value.data(), value.size());
        put16(entry, top);
        put16(entry + 2, (uint32_t)value.size());
        put16(partition + 8, top);
    }
    if (!found) {
        printf("[host] %s is not an Open Firmware configuration variable\n", name.c_str());
        return false;
    }
    put16(partition + 4, 0);
    put16(partition + 4, (uint16_t)~ofChecksum(partition));
    return true;
}

// ADB key codes of the characters -keys can type, by ASCII code from space on; FF for none
constexpr uint8_t KEY_SHIFT = 0x38;
constexpr uint8_t KEY_RETURN = 0x24;
constexpr uint8_t NO_KEY = 0xFF;
const uint8_t ADB_KEYS[] = {
    0x31, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, 0x27, NO_KEY, NO_KEY, NO_KEY, NO_KEY, 0x2B, 0x1B, 0x2F, 0x2C,
    0x1D, 0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C, 0x19, NO_KEY, 0x29, NO_KEY, 0x18, NO_KEY, NO_KEY,
    NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY,
    NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY, NO_KEY,
    0x21, 0x2A, 0x1E, NO_KEY, NO_KEY, NO_KEY,
    0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03, 0x05, 0x04, 0x22, 0x26, 0x28, 0x25, 0x2E, 0x2D, 0x1F, 0x23,
    0x0C, 0x0F, 0x01, 0x11, 0x20, 0x09, 0x0D, 0x07, 0x10, 0x06,
};

std::string keys;
size_t keys_position;
int keys_phase;

// One step of typing on the ADB keyboard: a key goes down, and on the next step comes up again
void typeNextKey()
{
    if (keys_position >= keys.size() || (typed_waiting && keys_phase == 0)) {
        return;
    }
    const char character = keys[keys_position];
    const bool shifted = character == '+';
    uint8_t code = NO_KEY;
    if (character == '\r') {
        code = KEY_RETURN;
    } else if (shifted) {
        code = ADB_KEYS['=' - ' '];
    } else if (character >= ' ' && (size_t)(character - ' ') < sizeof(ADB_KEYS)) {
        code = ADB_KEYS[character - ' '];
    }
    if (code == NO_KEY) {
        keys_position++;
        return;
    }
    if (keys_phase == 0) {
        if (shifted) {
            gossamerKeyEvent(&machine, KEY_SHIFT, true);
        }
        typed_waiting = character == '\r';    // before the key goes down: the prompt may come before it is up
        gossamerKeyEvent(&machine, code, true);
        keys_phase = 1;
    } else {
        gossamerKeyEvent(&machine, code, false);
        if (shifted) {
            gossamerKeyEvent(&machine, KEY_SHIFT, false);
        }
        keys_phase = 0;
        keys_position++;
    }
}

// ---- The display ----

uint8_t* vram;
std::string shot_path;
uint64_t display_frames;
uint64_t keys_at = 120000000;
uint64_t keys_gap = 40000000;

void displayFrame(void*)
{
    display_frames++;
}

// The screen as a PPM: the mode the guest has set, the palette applied, the hardware cursor drawn in
bool writeShot(const std::string& path)
{
    DisplayMode mode;
    if (!gossamerDisplayMode(&machine, &mode)) {
        return false;
    }
    FILE* file = fopen(path.c_str(), "wb");
    if (file == nullptr) {
        printf("[host] cannot write %s\n", path.c_str());
        return false;
    }
    fprintf(file, "P6\n%u %u\n255\n", mode.width, mode.height);
    static uint32_t pixels[4096];
    static uint8_t bytes[4096 * 3];
    for (uint32_t y = 0; y < mode.height && mode.width <= 4096; y++) {
        gossamerDisplayRow(&machine, &mode, y, pixels);
        for (uint32_t x = 0; x < mode.width; x++) {
            bytes[x * 3] = (uint8_t)(pixels[x] >> 16);
            bytes[x * 3 + 1] = (uint8_t)(pixels[x] >> 8);
            bytes[x * 3 + 2] = (uint8_t)pixels[x];
        }
        fwrite(bytes, 3, mode.width, file);
    }
    fclose(file);
    endSerialLine();
    printf("[host] %12llu  %s: %ux%u, %u bits, %u bytes a row at %x of the video RAM%s%s, frame %llu (%u us)\n",
           (unsigned long long)machine.cpu.insn_count, path.c_str(), mode.width, mode.height, mode.depth,
           mode.row_bytes, mode.offset, mode.blanked ? ", blanked" : "",
           mode.cursor_visible ? ", hardware cursor" : "", (unsigned long long)display_frames,
           mode.frame_microseconds);
    return true;
}

// The display cards' pictures as PPMs beside the screen's: PATH with .card (and .card2) before its extension
void writeCardShot(const std::string& path, int index)
{
    DisplayMode mode;
    if (!gossamerCardMode(&machine, index, &mode)) {
        return;
    }
    const size_t dot = path.rfind('.');
    const std::string tag = index == 0 ? ".card" : ".card2";
    const std::string card_path = dot == std::string::npos ? path + tag : path.substr(0, dot) + tag + path.substr(dot);
    FILE* file = fopen(card_path.c_str(), "wb");
    if (file == nullptr) {
        return;
    }
    fprintf(file, "P6\n%u %u\n255\n", mode.width, mode.height);
    static uint32_t pixels[4096];
    static uint8_t bytes[4096 * 3];
    for (uint32_t y = 0; y < mode.height && mode.width <= 4096; y++) {
        gossamerCardRow(&machine, index, &mode, y, pixels);
        for (uint32_t x = 0; x < mode.width; x++) {
            bytes[x * 3] = (uint8_t)(pixels[x] >> 16);
            bytes[x * 3 + 1] = (uint8_t)(pixels[x] >> 8);
            bytes[x * 3 + 2] = (uint8_t)pixels[x];
        }
        fwrite(bytes, 3, mode.width, file);
    }
    fclose(file);
    printf("[host] %12llu  %s: display card %d, %ux%u, %u bits\n", (unsigned long long)machine.cpu.insn_count,
           card_path.c_str(), index, mode.width, mode.height, mode.depth);
}

// ---- The disks: image files behind GossamerHost's block callbacks ----

constexpr int DISKS = 4;
constexpr uint32_t BLOCK_SIZE = 512;

struct DiskImage {
    FILE* file;
    uint32_t blocks;
    std::map<uint32_t, std::array<uint8_t, BLOCK_SIZE>> written;    // without -hdwrite: the guest's writes
    uint64_t blocks_read;
    uint64_t blocks_written;
};

DiskImage disks[DISKS];
std::string disk_paths[DISKS];
bool disk_is_cd[DISKS];
bool disk_write_through;
bool disk_log;
int disk_log_left = 4000;

uint32_t diskBlocks(void*, int disk)
{
    return disk >= 0 && disk < DISKS && disks[disk].file != nullptr ? disks[disk].blocks : 0;
}

void diskLog(const char* what, int disk, uint32_t block, uint32_t count)
{
    if (!disk_log || disk_log_left <= 0) {
        return;
    }
    disk_log_left--;
    endSerialLine();
    printf("[disk] %12llu  pc=%08x  %s disk %d block %u", (unsigned long long)machine.cpu.insn_count, machine.cpu.pc,
           what, disk, block);
    if (count != 1) {
        printf(" +%u", count);
    }
    printf("\n");
}

bool diskRead(void*, int disk, uint32_t block, uint32_t count, uint8_t* data)
{
    if (diskBlocks(nullptr, disk) == 0 || block >= disks[disk].blocks || count > disks[disk].blocks - block) {
        return false;
    }
    DiskImage* image = &disks[disk];
    diskLog("read ", disk, block, count);
    image->blocks_read += count;
    for (uint32_t i = 0; i < count; i++) {
        const auto found = image->written.find(block + i);
        if (found != image->written.end()) {
            memcpy(data + i * BLOCK_SIZE, found->second.data(), BLOCK_SIZE);
        } else if (fseeko(image->file, (off_t)(block + i) * BLOCK_SIZE, SEEK_SET) != 0 ||
                   fread(data + i * BLOCK_SIZE, 1, BLOCK_SIZE, image->file) != BLOCK_SIZE) {
            return false;
        }
    }
    return true;
}

bool diskWrite(void*, int disk, uint32_t block, uint32_t count, const uint8_t* data)
{
    if (diskBlocks(nullptr, disk) == 0 || block >= disks[disk].blocks || count > disks[disk].blocks - block) {
        return false;
    }
    DiskImage* image = &disks[disk];
    diskLog("write", disk, block, count);
    image->blocks_written += count;
    for (uint32_t i = 0; i < count; i++) {
        if (!disk_write_through) {
            memcpy(image->written[block + i].data(), data + i * BLOCK_SIZE, BLOCK_SIZE);
        } else if (fseeko(image->file, (off_t)(block + i) * BLOCK_SIZE, SEEK_SET) != 0 ||
                   fwrite(data + i * BLOCK_SIZE, 1, BLOCK_SIZE, image->file) != BLOCK_SIZE) {
            return false;
        }
    }
    return true;
}

DiskKind diskKind(void*, int disk)
{
    return disk >= 0 && disk < DISKS && disk_is_cd[disk] ? DISK_CDROM : DISK_HARD;
}

// A disc image has to be the data of 2048-byte sectors and nothing else. The two other things a file
// with a CD's name can be are told apart here so that the reason is on the screen, not a dead machine.
bool checkDiscImage(FILE* file, const char* path, off_t size)
{
    static const uint8_t SYNC[12] = {0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
    uint8_t start[12] = {};
    fseeko(file, 0, SEEK_SET);
    if (fread(start, 1, sizeof(start), file) == sizeof(start) && memcmp(start, SYNC, sizeof(SYNC)) == 0) {
        printf("%s is a raw image (2352-byte sectors, it starts with a sector's sync pattern): convert it to "
               "2048-byte sectors first\n", path);
        return false;
    }
    if (size % 2048 != 0) {
        printf("[host] %s: %lld bytes is not a whole number of 2048-byte sectors; the rest is ignored\n", path,
               (long long)size);
    }
    return true;
}

bool openDisks()
{
    for (int disk = 0; disk < DISKS; disk++) {
        if (disk_paths[disk].empty() || (disk_is_cd[disk] && disk_paths[disk] == "none")) {
            continue;
        }
        DiskImage* image = &disks[disk];
        image->file = fopen(disk_paths[disk].c_str(), disk_write_through && !disk_is_cd[disk] ? "r+b" : "rb");
        if (image->file == nullptr) {
            printf("cannot open %s\n", disk_paths[disk].c_str());
            return false;
        }
        fseeko(image->file, 0, SEEK_END);
        image->blocks = (uint32_t)(ftello(image->file) / BLOCK_SIZE);
        if (disk_is_cd[disk]) {
            if (!checkDiscImage(image->file, disk_paths[disk].c_str(), ftello(image->file))) {
                return false;
            }
            printf("[host] disk %d: %s, a CD-ROM of %u sectors\n", disk, disk_paths[disk].c_str(), image->blocks / 4);
            continue;
        }
        printf("[host] disk %d: %s, %u blocks, %s\n", disk, disk_paths[disk].c_str(), image->blocks,
               disk_write_through ? "written to" : "writes kept in memory");
    }
    return true;
}

void printDiskTotals()
{
    for (int disk = 0; disk < DISKS; disk++) {
        if (disks[disk].file != nullptr) {
            printf("[host] disk %d: %llu blocks read, %llu written%s\n", disk,
                   (unsigned long long)disks[disk].blocks_read, (unsigned long long)disks[disk].blocks_written,
                   disk_write_through || disks[disk].blocks_written == 0 ? "" : " (and now dropped)");
        }
    }
}

// ---- Mac OS as its low-memory globals show it ----

constexpr uint32_t LOW_UNIT_TABLE = 0x11C;      // UTableBase
constexpr uint32_t LOW_SYSTEM_VERSION = 0x15A;
constexpr uint32_t LOW_TICKS = 0x16A;
constexpr uint32_t LOW_UNIT_COUNT = 0x1D2;
constexpr uint32_t LOW_BOOT_DRIVE = 0x210;
constexpr uint32_t LOW_DRIVE_QUEUE = 0x308;
constexpr uint32_t LOW_VOLUME_QUEUE = 0x356;
constexpr uint32_t LOW_APPLICATION_NAME = 0x910;
constexpr uint32_t LOW_SYSTEM_MAP = 0xA58;
constexpr uint32_t LOW_SYSTEM_ERROR = 0xAF0;

uint32_t ram_bytes;

uint32_t low(uint32_t address, int size)
{
    return address + size <= ram_bytes ? physicalRead(&machine.cpu, address, size) : 0;
}

// A Pascal string at `address`, as far as it is printable
std::string pascalString(uint32_t address, uint32_t most)
{
    std::string text;
    uint32_t length = low(address, 1);
    length = length > most ? most : length;
    for (uint32_t i = 0; i < length; i++) {
        const char character = (char)low(address + 1 + i, 1);
        text += character >= ' ' && character < 127 ? character : '.';
    }
    return text;
}

// The name of the driver with this reference number, through the unit table
std::string driverName(int16_t reference)
{
    const uint32_t unit = (uint32_t)(~reference) & 0xFFFF;
    if (unit >= low(LOW_UNIT_COUNT, 2)) {
        return "?";
    }
    const uint32_t control_entry = low(low(low(LOW_UNIT_TABLE, 4) + unit * 4, 4), 4);
    if (control_entry == 0) {
        return "?";
    }
    // dCtlDriver is a handle when the driver is in RAM (bit 6 of the flags' high byte), else a pointer
    uint32_t driver = low(control_entry, 4);
    if (low(control_entry + 4, 1) & 0x40) {
        driver = low(driver, 4);
    }
    return pascalString(driver + 18, 31);
}

void printLowMemory()
{
    printf("[mac] Ticks %u, boot drive %d, system %x.%02x (file %d), error %d, application \"%s\"\n",
           low(LOW_TICKS, 4), (int16_t)low(LOW_BOOT_DRIVE, 2), low(LOW_SYSTEM_VERSION, 1),
           low(LOW_SYSTEM_VERSION + 1, 1), (int16_t)low(LOW_SYSTEM_MAP, 2), (int16_t)low(LOW_SYSTEM_ERROR, 2),
           pascalString(LOW_APPLICATION_NAME, 31).c_str());
    int guard = 0;
    for (uint32_t drive = low(LOW_DRIVE_QUEUE + 2, 4); drive != 0 && guard < 16; drive = low(drive, 4), guard++) {
        const int16_t reference = (int16_t)low(drive + 8, 2);
        printf("[mac]   drive %d: driver %d \"%s\", %u blocks\n", (int16_t)low(drive + 6, 2), reference,
               driverName(reference).c_str(), low(drive + 12, 2) | (low(drive + 14, 2) << 16));
    }
    guard = 0;
    for (uint32_t volume = low(LOW_VOLUME_QUEUE + 2, 4); volume != 0 && guard < 16; volume = low(volume, 4), guard++) {
        printf("[mac]   volume \"%s\" on drive %d, signature %04x\n", pascalString(volume + 44, 27).c_str(),
               (int16_t)low(volume + 78, 2), low(volume + 8, 2));
    }
}


// ---- The control channel (-control FILE) ----
//
// Lines appended to FILE are carried out while the machine runs, so that a person or a script can drive Mac OS
// without a window: install it, answer its dialogs, look at the screen (docs/ppc/07-macos9.md). The commands:
//   shot PATH        the screen as a PPM, now
//   move X Y         the pointer to the screen position X, Y (Mac OS's own idea of where it is decides)
//   click, dclick    a click or a double-click where the pointer is; down and up do one half each
//   type TEXT        the text on the keyboard (letters, digits, space and simple punctuation)
//   key CODE         one ADB key code, in hexadecimal (24 Return, 30 Tab, 35 Escape, 7E up arrow, 37 Command)
//   cmdkey LETTER    the letter with the Command key held (cmdkey q is Quit)
//   keydown CODE     one key held down (keydown 38 holds Shift: extensions off at startup); keyup CODE lets go
//   wait MILLIONS    nothing for that many million instructions (between commands that must not run together)
//   quit             stop the machine as if its budget were used up

enum class ActionKind { KEY_DOWN, KEY_UP, BUTTON_DOWN, BUTTON_UP, MOVE, WAIT, SHOT, QUIT };

struct Action {
    ActionKind kind;
    int a;
    int b;
    std::string text;
};

constexpr uint32_t LOW_MOUSE = 0x830;          // Mac OS's pointer position: the vertical, then the horizontal
constexpr int MOVE_ATTEMPTS = 400;
constexpr uint8_t KEY_COMMAND = 0x37;

std::deque<Action> control_actions;
std::string control_path;
long control_offset;
int move_attempts;
uint64_t wait_until;
bool control_quit;
bool button_down;

// The ADB key code of a character, and whether it needs Shift; false for one the table does not have
bool keyForCharacter(char character, uint8_t* code, bool* shifted)
{
    *shifted = false;
    if (character >= 'A' && character <= 'Z') {
        character = (char)(character - 'A' + 'a');
        *shifted = true;
    }
    if (character == '\r' || character == '\n') {
        *code = KEY_RETURN;
        return true;
    }
    if (character < ' ' || (size_t)(character - ' ') >= sizeof(ADB_KEYS) || ADB_KEYS[character - ' '] == NO_KEY) {
        return false;
    }
    *code = ADB_KEYS[character - ' '];
    return true;
}

void queueKey(uint8_t code, bool shifted, bool command)
{
    if (command) {
        control_actions.push_back({ActionKind::KEY_DOWN, KEY_COMMAND, 0, ""});
    }
    if (shifted) {
        control_actions.push_back({ActionKind::KEY_DOWN, KEY_SHIFT, 0, ""});
    }
    control_actions.push_back({ActionKind::KEY_DOWN, code, 0, ""});
    control_actions.push_back({ActionKind::KEY_UP, code, 0, ""});
    if (shifted) {
        control_actions.push_back({ActionKind::KEY_UP, KEY_SHIFT, 0, ""});
    }
    if (command) {
        control_actions.push_back({ActionKind::KEY_UP, KEY_COMMAND, 0, ""});
    }
}

// One line of the control file into actions
void parseControlLine(const std::string& line)
{
    const size_t space = line.find(' ');
    const std::string word = line.substr(0, space);
    const std::string rest = space == std::string::npos ? "" : line.substr(space + 1);
    if (word == "shot") {
        control_actions.push_back({ActionKind::SHOT, 0, 0, rest});
    } else if (word == "move") {
        int x = 0;
        int y = 0;
        if (sscanf(rest.c_str(), "%d %d", &x, &y) == 2) {
            control_actions.push_back({ActionKind::MOVE, x, y, ""});
        }
    } else if (word == "click" || word == "dclick") {
        const int count = word == "click" ? 1 : 2;
        for (int i = 0; i < count; i++) {
            control_actions.push_back({ActionKind::BUTTON_DOWN, 0, 0, ""});
            control_actions.push_back({ActionKind::BUTTON_UP, 0, 0, ""});
        }
    } else if (word == "down") {
        control_actions.push_back({ActionKind::BUTTON_DOWN, 0, 0, ""});
    } else if (word == "up") {
        control_actions.push_back({ActionKind::BUTTON_UP, 0, 0, ""});
    } else if (word == "type") {
        for (char character : rest) {
            uint8_t code;
            bool shifted;
            if (keyForCharacter(character, &code, &shifted)) {
                queueKey(code, shifted, false);
            }
        }
    } else if (word == "key") {
        queueKey((uint8_t)strtoul(rest.c_str(), nullptr, 16), false, false);
    } else if (word == "keydown" || word == "keyup") {
        const ActionKind kind = word == "keydown" ? ActionKind::KEY_DOWN : ActionKind::KEY_UP;
        control_actions.push_back({kind, (int)strtoul(rest.c_str(), nullptr, 16), 0, ""});
    } else if (word == "cmdkey" && !rest.empty()) {
        uint8_t code;
        bool shifted;
        if (keyForCharacter(rest[0], &code, &shifted)) {
            queueKey(code, false, true);
        }
    } else if (word == "wait") {
        control_actions.push_back({ActionKind::WAIT, atoi(rest.c_str()), 0, ""});
    } else if (word == "quit") {
        control_actions.push_back({ActionKind::QUIT, 0, 0, ""});
    } else if (!word.empty()) {
        printf("[control] not a command: %s\n", line.c_str());
    }
}

// New lines of the control file, if any
void readControlFile()
{
    FILE* file = fopen(control_path.c_str(), "r");
    if (file == nullptr) {
        return;
    }
    if (fseek(file, control_offset, SEEK_SET) == 0) {
        char line[512];
        while (fgets(line, sizeof(line), file) != nullptr) {
            const size_t length = strlen(line);
            if (length == 0 || line[length - 1] != '\n') {
                break;                  // a line still being written: read it next time
            }
            control_offset += (long)length;
            line[length - 1] = 0;
            parseControlLine(line);
        }
    }
    fclose(file);
}

// One step of the control channel, every few million instructions: the first action that is due
void controlStep()
{
    Cpu* cpu = &machine.cpu;
    readControlFile();
    if (cpu->insn_count < wait_until || control_actions.empty()) {
        return;
    }
    Action& action = control_actions.front();
    switch (action.kind) {
        case ActionKind::KEY_DOWN:
        case ActionKind::KEY_UP:
            gossamerKeyEvent(&machine, (uint8_t)action.a, action.kind == ActionKind::KEY_DOWN);
            break;
        case ActionKind::BUTTON_DOWN:
        case ActionKind::BUTTON_UP:
            button_down = action.kind == ActionKind::BUTTON_DOWN;
            gossamerMouseEvent(&machine, 0, 0, button_down);
            break;
        case ActionKind::MOVE: {
            // Mac OS accelerates the mouse, so it is walked towards the place until its own position agrees
            const int y = (int16_t)physicalRead(cpu, LOW_MOUSE, 2);
            const int x = (int16_t)physicalRead(cpu, LOW_MOUSE + 2, 2);
            const int dx = action.a - x;
            const int dy = action.b - y;
            if ((dx == 0 && dy == 0) || ++move_attempts > MOVE_ATTEMPTS) {
                if (dx != 0 || dy != 0) {
                    printf("[control] the pointer stopped at %d, %d short of %d, %d\n", x, y, action.a, action.b);
                }
                move_attempts = 0;
                break;
            }
            const int step_x = dx > 8 || dx < -8 ? dx / 2 : dx;
            const int step_y = dy > 8 || dy < -8 ? dy / 2 : dy;
            gossamerMouseEvent(&machine, step_x > 40 ? 40 : (step_x < -40 ? -40 : step_x),
                               step_y > 40 ? 40 : (step_y < -40 ? -40 : step_y), button_down);
            return;                     // the same action again at the next step
        }
        case ActionKind::WAIT:
            wait_until = cpu->insn_count + (uint64_t)action.a * 1000000;
            break;
        case ActionKind::SHOT:
            writeShot(action.text);
            fflush(stdout);
            break;
        case ActionKind::QUIT:
            control_quit = true;
            break;
    }
    control_actions.pop_front();
}

std::string unescape(const char* text)
{
    std::string result;
    for (const char* p = text; *p != 0; p++) {
        if (p[0] == '\\' && p[1] == 'r') {
            result += '\r';
            p++;
        } else {
            result += *p;
        }
    }
    return result;
}

}  // namespace

// The histogram of executed instructions (-histogram), counted by the trace hook without the translator
uint64_t opcode_counts[JIT_OPCODE_KINDS];

void countInstruction(Cpu*, uint32_t opcode)
{
    opcode_counts[JIT_OPCODE_KIND(opcode)]++;
}

void printHistogram(int rows, uint64_t total)
{
    std::vector<std::pair<uint64_t, int>> kinds;
    uint64_t counted = 0;
    for (int i = 0; i < JIT_OPCODE_KINDS; i++) {
        if (opcode_counts[i] != 0) {
            kinds.push_back({opcode_counts[i], i});
            counted += opcode_counts[i];
        }
    }
    std::sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    printf("[host] histogram: %llu instructions counted of %llu executed\n", (unsigned long long)counted,
           (unsigned long long)total);
    for (int i = 0; i < rows && i < (int)kinds.size(); i++) {
        const int kind = kinds[i].second;
        char name[32];
        if (kind < 64) {
            snprintf(name, sizeof(name), "%d", kind);
        } else if (kind < 64 + 1024) {
            snprintf(name, sizeof(name), "19/%d", kind - 64);
        } else if (kind < 64 + 2048) {
            snprintf(name, sizeof(name), "31/%d", kind - 64 - 1024);
        } else {
            snprintf(name, sizeof(name), "63/%d", kind - 64 - 2048);
        }
        printf("  %-8s %14llu  %6.2f %%\n", name, (unsigned long long)kinds[i].first,
               total != 0 ? 100.0 * (double)kinds[i].first / (double)total : 0.0);
    }
}

int main(int argc, char** argv)
{
    const char* rom_path = nullptr;
    uint64_t instructions = 1000000000;
    uint64_t progress = 50000000;
    uint32_t ram_mib = 64;
    uint32_t ips = 0;
    bool trace = false;
    bool adb = false;
    bool stop_on_loop = false;
    bool low_memory = false;
    bool stats = false;
    bool progress_registers = false;
    bool peek = false;
    uint32_t peek_address = 0;
    uint32_t dump_address = 0;
    uint32_t dump_length = 0;
    uint32_t vdump_address = 0;
    uint32_t vdump_length = 0;
    std::map<std::string, std::string> of_variables;
    uint32_t vram_mib = 0;
    uint32_t rage_id = 0;
    uint64_t rage_trace_from = 0;
    uint64_t rage_trace_to = 0;
    int monitor_sense = -1;
    int monitor_extended = 0;
    uint64_t mouse_at = 0;
    int mouse_x = 0;
    int mouse_y = 0;
    uint64_t shot_every = 0;
    std::vector<uint64_t> clicks;
    size_t next_click = 0;
    bool click_down = false;
    bool jit = false;
    JitOptions jit_options = {};
    size_t jit_code_mib = 64;                 // as the kernel's default (mac.jitmb=)
    int histogram_rows = 0;
    bool card = false;
    bool card2 = false;
    bool card_colour = false;
    const char* card_rom_path = nullptr;
    const char* jit_dump_path = nullptr;       // -jit-dump FILE: the code memory at the end, for a disassembler
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n") && i + 1 < argc) {
            instructions = strtoull(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-ram") && i + 1 < argc) {
            ram_mib = (uint32_t)strtoul(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-progress") && i + 1 < argc) {
            progress = strtoull(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-nvram") && i + 1 < argc) {
            nvram_path = argv[++i];
        } else if (!strcmp(argv[i], "-ips") && i + 1 < argc) {
            ips = (uint32_t)strtoul(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-type") && i + 1 < argc) {
            typed = unescape(argv[++i]);
        } else if (!strcmp(argv[i], "-of") && i + 1 < argc && strchr(argv[i + 1], '=') != nullptr) {
            const std::string setting = argv[++i];
            const size_t equals = setting.find('=');
            of_variables[setting.substr(0, equals)] = unescape(setting.substr(equals + 1).c_str());
        } else if (!strcmp(argv[i], "-keys") && i + 1 < argc) {
            keys = unescape(argv[++i]);
            adb = true;
        } else if (!strcmp(argv[i], "-card")) {
            card = true;            // the display card of our own; -card-rom FILE gives its expansion ROM
        } else if (!strcmp(argv[i], "-card-colour")) {
            card_colour = true;     // the card without its one-bit modes
        } else if (!strcmp(argv[i], "-card2")) {
            card2 = true;           // a second display card in slot 13, with colour modes (an HDMI monitor's)
        } else if (!strcmp(argv[i], "-card-rom") && i + 1 < argc) {
            card = true;
            card_rom_path = argv[++i];
        } else if (!strcmp(argv[i], "-vram") && i + 1 < argc) {
            vram_mib = (uint32_t)strtoul(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-shot") && i + 1 < argc) {
            shot_path = argv[++i];
        } else if (!strcmp(argv[i], "-shot-every") && i + 1 < argc) {
            shot_every = strtoull(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-trace-rage") && i + 2 < argc) {
            rage_trace_from = strtoull(argv[++i], nullptr, 0);
            rage_trace_to = strtoull(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-rage-id") && i + 1 < argc) {
            rage_id = (uint32_t)strtoul(argv[++i], nullptr, 16);
        } else if (!strcmp(argv[i], "-mouse-at") && i + 3 < argc) {
            mouse_at = strtoull(argv[++i], nullptr, 0);
            mouse_x = atoi(argv[++i]);
            mouse_y = atoi(argv[++i]);
            adb = true;
        } else if (!strcmp(argv[i], "-click-at") && i + 1 < argc) {
            clicks.push_back(strtoull(argv[++i], nullptr, 0));
            adb = true;
        } else if (!strcmp(argv[i], "-monitor") && i + 2 < argc) {
            monitor_sense = (int)strtoul(argv[++i], nullptr, 16);
            monitor_extended = (int)strtoul(argv[++i], nullptr, 16);
        } else if (!strcmp(argv[i], "-keys-at") && i + 1 < argc) {
            keys_at = strtoull(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-keys-gap") && i + 1 < argc) {
            keys_gap = strtoull(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-trace-from") && i + 1 < argc) {
            trace = true;
            trace_from = strtoull(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-trace-reg") && i + 1 < argc) {
            trace_register = atoi(argv[++i]) & 31;
        } else if (!strcmp(argv[i], "-trace")) {
            trace = true;
        } else if (!strcmp(argv[i], "-fixed-clock")) {
            fixed_clock = true;
        } else if (!strcmp(argv[i], "-x")) {
            log_exceptions = true;
        } else if (!strcmp(argv[i], "-log-vector") && i + 1 < argc) {
            logged_vectors[(strtoul(argv[++i], nullptr, 16) >> 8) & 15] = true;
        } else if (!strcmp(argv[i], "-control") && i + 1 < argc) {
            control_path = argv[++i];
            adb = true;
        } else if (!strcmp(argv[i], "-io")) {
            log_unknown = true;
        } else if (!strcmp(argv[i], "-stdin")) {
            serial_stdin = true;
        } else if (!strcmp(argv[i], "-peek") && i + 1 < argc) {
            peek = true;
            peek_address = (uint32_t)strtoul(argv[++i], nullptr, 16);
        } else if (!strcmp(argv[i], "-watch") && i + 1 < argc) {
            watching = true;
            watch_page = (uint32_t)strtoul(argv[++i], nullptr, 16) >> 12;
        } else if (!strcmp(argv[i], "-watch-from") && i + 1 < argc) {
            watch_from = strtoull(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-watch-count") && i + 1 < argc) {
            watch_left = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "-regs")) {
            progress_registers = true;
        } else if (!strcmp(argv[i], "-dump") && i + 2 < argc) {
            dump_address = (uint32_t)strtoul(argv[++i], nullptr, 16);
            dump_length = (uint32_t)strtoul(argv[++i], nullptr, 16);
        } else if (!strcmp(argv[i], "-vdump") && i + 2 < argc) {
            vdump_address = (uint32_t)strtoul(argv[++i], nullptr, 16);
            vdump_length = (uint32_t)strtoul(argv[++i], nullptr, 16);
        } else if (!strcmp(argv[i], "-stats")) {
            stats = true;
        } else if (!strcmp(argv[i], "-adb")) {
            adb = true;
        } else if (!strcmp(argv[i], "-hd") && i + 1 < argc) {
            disk_paths[0] = argv[++i];
        } else if (!strcmp(argv[i], "-hd2") && i + 1 < argc) {
            disk_paths[2] = argv[++i];
            disk_is_cd[2] = false;
        } else if (!strcmp(argv[i], "-cd") && i + 1 < argc) {
            disk_paths[2] = argv[++i];
            disk_is_cd[2] = true;
        } else if (!strcmp(argv[i], "-hdwrite")) {
            disk_write_through = true;
        } else if (!strcmp(argv[i], "-snapshot")) {
            disk_write_through = false;
        } else if (!strcmp(argv[i], "-hdlog")) {
            disk_log = true;
        } else if (!strcmp(argv[i], "-hdlog-count") && i + 1 < argc) {
            disk_log = true;
            disk_log_left = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "-lowmem")) {
            low_memory = true;
        } else if (!strcmp(argv[i], "-jit")) {
            jit = true;
        } else if (!strcmp(argv[i], "-jit-check")) {
            jit = true;
            jit_options.check = true;
        } else if (!strcmp(argv[i], "-jit-dump") && i + 1 < argc) {
            jit = true;
            jit_dump_path = argv[++i];
        } else if (!strcmp(argv[i], "-jit-watch")) {
            jit = true;
            jit_options.watch_stores = true;
        } else if (!strcmp(argv[i], "-jit-trace")) {
            jit = true;
            jit_options.trace = true;
        } else if (!strcmp(argv[i], "-jit-interp")) {
            jit = true;
            jit_options.interpret_only = true;
        } else if (!strcmp(argv[i], "-jit-block") && i + 1 < argc) {
            jit_options.max_block = (uint32_t)strtoul(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-jit-code") && i + 1 < argc) {
            jit_code_mib = strtoul(argv[++i], nullptr, 0);
        } else if (!strcmp(argv[i], "-histogram") && i + 1 < argc) {
            histogram_rows = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "-stop-on-loop")) {
            stop_on_loop = true;
        } else if (argv[i][0] != '-') {
            rom_path = argv[i];
        } else {
            printf("unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if (rom_path == nullptr) {
        printf("usage: run_gossamer ROM [-ram MiB] [-n INSTRUCTIONS] [-x] [-io] [-progress INSTRUCTIONS]\n"
               "                    [-nvram FILE] [-ips N] [-stdin] [-type TEXT] [-adb] [-stop-on-loop]\n"
               "                    [-stats] [-regs] [-peek ADDR] [-watch ADDR] [-of NAME=VALUE]...\n"
               "                    [-hd IMAGE] [-hdwrite] [-cd IMAGE] [-shot PPM] [-control FILE]\n");
        return 2;
    }
    FILE* file = fopen(rom_path, "rb");
    if (file == nullptr) {
        printf("cannot open %s\n", rom_path);
        return 2;
    }
    static uint8_t rom[ROM_SIZE];
    if (fread(rom, 1, sizeof(rom), file) != sizeof(rom)) {
        printf("%s is not a 4 MB ROM\n", rom_path);
        return 2;
    }
    fclose(file);
    uint8_t* ram = (uint8_t*)calloc(ram_mib, 0x100000);
    if (serial_stdin) {
        fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK);
    }

    GossamerHost host = {};
    host.log = hostLog;
    host.serial_out = serialOut;
    host.serial_in = serialIn;
    host.storage_load = storageLoad;
    host.storage_save = storageSave;
    host.time_of_day = timeOfDay;
    host.power = powerRequest;
    host.unknown_access = unknownAccessLog;
    host.disk_blocks = diskBlocks;
    host.disk_read = diskRead;
    host.disk_write = diskWrite;
    host.disk_kind = diskKind;
    ram_bytes = ram_mib * 0x100000;
    if (!openDisks()) {
        return 2;
    }
    if (!gossamerInit(&machine, &host, ram, ram_mib * 0x100000, rom)) {
        printf("%u MB of RAM cannot be made of three DIMMs of 8 to 256 MB\n", ram_mib);
        return 2;
    }
    gossamerLogDiskCommands(&machine, disk_log);
    // the control channel takes shots too; with the display card the ATI only when asked (-vram)
    if ((!shot_path.empty() || !control_path.empty()) && vram_mib == 0 && !card) {
        vram_mib = 2;
    }
    if (card) {
        // docs/ppc/09-display-card.md: 16 MB of frame buffer, the SE's screen and the usual sizes
        static uint8_t card_rom[65536];
        uint32_t card_rom_size = 0;
        if (card_rom_path != nullptr) {
            FILE* file = fopen(card_rom_path, "rb");
            if (file != nullptr) {
                card_rom_size = (uint32_t)fread(card_rom, 1, sizeof(card_rom), file);
                fclose(file);
            }
        }
        uint8_t* card_vram = (uint8_t*)calloc(16, 0x100000);
        if (!gossamerAttachCard(&machine, 0, card_vram, 16 * 0x100000, card_rom, card_rom_size)) {
            printf("the display card cannot be attached\n");
            return 2;
        }
        if (!card_colour) {
            gossamerCardAddMode(&machine, 0, 512, 342, CARD_DEPTH_1);     // the SE's screen: one bit only
        }
        gossamerCardAddMode(&machine, 0, 640, 480,
                            (card_colour ? 0 : CARD_DEPTH_1) | CARD_DEPTH_8 | CARD_DEPTH_16 | CARD_DEPTH_32);
        gossamerCardAddMode(&machine, 0, 800, 600, CARD_DEPTH_8 | CARD_DEPTH_16 | CARD_DEPTH_32);
        gossamerCardAddMode(&machine, 0, 1024, 768, CARD_DEPTH_8 | CARD_DEPTH_16 | CARD_DEPTH_32);
        printf("[host] the display card in slot 14: 16 MB, ROM %u bytes\n", card_rom_size);
        if (card2) {
            uint8_t* card2_vram = (uint8_t*)calloc(16, 0x100000);
            if (!gossamerAttachCard(&machine, 1, card2_vram, 16 * 0x100000, card_rom, card_rom_size)) {
                printf("the second display card cannot be attached\n");
                return 2;
            }
            const uint32_t colour = CARD_DEPTH_8 | CARD_DEPTH_16 | CARD_DEPTH_32;
            gossamerCardAddMode(&machine, 1, 2560, 1440, colour);
            gossamerCardAddMode(&machine, 1, 1280, 720, colour);
            gossamerCardAddMode(&machine, 1, 1024, 768, colour);
            printf("[host] a second display card in slot 13\n");
        }
    }
    if (vram_mib != 0) {
        vram = (uint8_t*)calloc(vram_mib, 0x100000);
        machine.host.display_frame = displayFrame;
        if (!gossamerAttachDisplay(&machine, vram, vram_mib * 0x100000)) {
            printf("the display cannot have %u MB of video RAM: 1, 2, 4 or 8\n", vram_mib);
            return 2;
        }
        if (monitor_sense >= 0) {
            gossamerSetMonitor(&machine, (uint8_t)monitor_sense, (uint8_t)monitor_extended);
        }
        if (rage_id != 0) {
            // An experiment: another PCI device identifier, until the guest restarts the machine
            machine.rage.pci_config[2] = (uint8_t)rage_id;
            machine.rage.pci_config[3] = (uint8_t)(rage_id >> 8);
            machine.rage.regs[0xE0 / 4] = (machine.rage.regs[0xE0 / 4] & 0xFFFF0000) | (rage_id & 0xFFFF);
        }
    }
    if (ips != 0) {
        machine.instructions_per_microsecond = ips;
        gossamerReset(&machine);
    }
    for (const auto& variable : of_variables) {
        if (!ofSetVariable(machine.nvram.data, variable.first, variable.second)) {
            return 2;
        }
        machine.nvram.dirty = true;
    }
    if (adb) {
        gossamerAddKeyboard(&machine);
        gossamerAddMouse(&machine);
    }
    Cpu* cpu = &machine.cpu;
    cpu->trace_exception = onException;
    if (trace) {
        cpu->trace_insn = onInstruction;
    }
    if (stats || watching) {
        machine_bus = cpu->bus;
        cpu->bus.read = countingRead;
        cpu->bus.write = countingWrite;
    }
    JitHost jit_host = {};
    if (jit) {
        if (!JitNativeHost::make(&jit_host, jit_code_mib) || !jitAttach(cpu, &jit_host, &jit_options)) {
            printf("[host] the translator cannot run here\n");
            return 2;
        }
        if (histogram_rows > 0) {
            jitCountOpcodes(cpu, opcode_counts);
        }
    } else if (histogram_rows > 0 && !trace) {
        cpu->trace_insn = countInstruction;
    }
    struct timespec started;
    clock_gettime(CLOCK_MONOTONIC, &started);

    // Run in slices, watching for a PC that stays in one place: a branch to itself, or a small loop
    // that nothing will end
    constexpr uint64_t SLICE = 1000000;
    constexpr int WINDOW = 200;
    constexpr int KEY_SLICES = 3;       // a key changes every 3 slices: about 45 ms of machine time
    constexpr int MAX_RESTARTS = 8;
    uint64_t slices = 0;
    int restarts = 0;
    uint64_t next_progress = progress;
    uint64_t next_shot = shot_every;
    uint32_t window_low = 0xFFFFFFFF;
    uint32_t window_high = 0;
    int window_count = 0;
    bool loop_reported = false;
    const char* why = "instruction budget used up";
    while (cpu->insn_count < instructions) {
        const uint64_t left = instructions - cpu->insn_count;
        gossamerRun(&machine, left < SLICE ? left : SLICE);
        if (cpu->stopped && machine.power_request == POWER_RESTART && restarts < MAX_RESTARTS) {
            restarts++;
            gossamerReset(&machine);
            continue;
        }
        if (cpu->stopped) {
            why = "the CPU stopped";
            printRecentExceptions();
            break;
        }
        if (vram != nullptr && !keys.empty()) {
            // The prompt is on the screen: type by the clock instead
            if (typed_waiting && keys_phase == 0 && cpu->insn_count >= keys_at) {
                typed_waiting = false;
            }
            const size_t before = keys_position;
            if (++slices % KEY_SLICES == 0) {
                typeNextKey();
            }
            if (keys_position != before && keys[before] == '\r') {
                keys_at = cpu->insn_count + keys_gap;
            }
        } else if (++slices % KEY_SLICES == 0) {
            typeNextKey();
        }
        const bool mouse_due = mouse_at != 0 && cpu->insn_count >= mouse_at && (mouse_x != 0 || mouse_y != 0);
        if (mouse_due && slices % KEY_SLICES == 0) {
            // In steps the mouse's 7-bit counters can carry
            const int step_x = mouse_x > 40 ? 40 : (mouse_x < -40 ? -40 : mouse_x);
            const int step_y = mouse_y > 40 ? 40 : (mouse_y < -40 ? -40 : mouse_y);
            gossamerMouseEvent(&machine, step_x, step_y, click_down);
            mouse_x -= step_x;
            mouse_y -= step_y;
        }
        if (next_click < clicks.size() && cpu->insn_count >= clicks[next_click] && slices % KEY_SLICES == 0) {
            // Down for one key period, up at the next
            click_down = !click_down;
            gossamerMouseEvent(&machine, 0, 0, click_down);
            if (!click_down) {
                next_click++;
            }
        }
        if (rage_trace_to != 0) {
            machine.rage.engine_trace = cpu->insn_count >= rage_trace_from && cpu->insn_count < rage_trace_to;
        }
        if (!control_path.empty() && slices % KEY_SLICES == 0) {
            controlStep();
            if (control_quit) {
                why = "the control file said quit";
                break;
            }
        }
        if (shot_every != 0 && !shot_path.empty() && cpu->insn_count >= next_shot) {
            next_shot += shot_every;
            if (gossamerDisplayChanged(&machine)) {
                const size_t dot = shot_path.rfind('.');
                const std::string stem = dot == std::string::npos ? shot_path : shot_path.substr(0, dot);
                const std::string extension = dot == std::string::npos ? "" : shot_path.substr(dot);
                writeShot(stem + "-" + std::to_string(cpu->insn_count / 1000000) + extension);
            }
        }
        window_low = cpu->pc < window_low ? cpu->pc : window_low;
        window_high = cpu->pc > window_high ? cpu->pc : window_high;
        if (++window_count == WINDOW) {
            const bool looping = window_high - window_low < 0x200;
            if (looping && !loop_reported) {
                endSerialLine();
                printf("[host] %12llu  the PC has stayed within %08x..%08x for %llu instructions (msr %08x)\n",
                       (unsigned long long)cpu->insn_count, window_low, window_high,
                       (unsigned long long)(SLICE * WINDOW), cpu->msr);
                if (stop_on_loop) {
                    why = "the CPU is looping";
                    break;
                }
            }
            loop_reported = looping;
            window_count = 0;
            window_low = 0xFFFFFFFF;
            window_high = 0;
        }
        if (progress != 0 && cpu->insn_count >= next_progress) {
            endSerialLine();
            printf("[host] %12llu  pc=%08x msr=%08x", (unsigned long long)cpu->insn_count, cpu->pc, cpu->msr);
            if (peek && peek_address < ram_mib * 0x100000) {
                printf("  [%08x]=%08x", peek_address, physicalRead(cpu, peek_address, 4));
            }
            printf("\n");
            if (low_memory) {
                printLowMemory();
            }
            if (progress_registers) {
                for (int i = 0; i < 32; i += 8) {
                    printf("  r%-2d %08x %08x %08x %08x %08x %08x %08x %08x\n", i, cpu->gpr[i], cpu->gpr[i + 1],
                           cpu->gpr[i + 2], cpu->gpr[i + 3], cpu->gpr[i + 4], cpu->gpr[i + 5], cpu->gpr[i + 6],
                           cpu->gpr[i + 7]);
                }
            }
            next_progress += progress;
        }
    }
    struct timespec ended;
    clock_gettime(CLOCK_MONOTONIC, &ended);
    const double seconds = (double)(ended.tv_sec - started.tv_sec) + (double)(ended.tv_nsec - started.tv_nsec) / 1e9;
    printState(why);
    printDiskTotals();
    printf("[host] %.2f seconds, %.1f million instructions a second\n", seconds,
           seconds > 0 ? (double)cpu->insn_count / seconds / 1e6 : 0.0);
    if (jit) {
        JitStats jit_stats;
        jitGetStats(cpu, &jit_stats);
        if (jit_dump_path != nullptr) {
            FILE* dump = fopen(jit_dump_path, "wb");
            if (dump != nullptr) {
                fwrite(jit_host.code, 1, jit_host.code_bytes, dump);
                fclose(dump);
            }
        }
        printf("[host] translator: %llu blocks (%llu instructions) translated, %llu KB of code in use, %llu flushes, "
               "%llu pages invalidated, %llu links, %llu entries from the dispatcher\n"
               "[host]   executed by the interpreter: %llu from blocks (%.2f %%), %llu single steps (%.2f %%)%s\n",
               (unsigned long long)jit_stats.blocks_translated, (unsigned long long)jit_stats.instructions_translated,
               (unsigned long long)jit_stats.code_bytes_used / 1024, (unsigned long long)jit_stats.flushes,
               (unsigned long long)jit_stats.pages_invalidated, (unsigned long long)jit_stats.links,
               (unsigned long long)jit_stats.block_entries, (unsigned long long)jit_stats.fallback_instructions,
               100.0 * (double)jit_stats.fallback_instructions / (double)(cpu->insn_count ? cpu->insn_count : 1),
               (unsigned long long)jit_stats.single_steps,
               100.0 * (double)jit_stats.single_steps / (double)(cpu->insn_count ? cpu->insn_count : 1),
               jit_options.check ? "" : "");
        printf("[host]   dispatcher: %llu after exits not linked yet, %llu execute TLB misses, %llu jump cache misses\n",
               (unsigned long long)jit_stats.dispatch_unlinked, (unsigned long long)jit_stats.dispatch_tlb_miss,
               (unsigned long long)jit_stats.dispatch_cache_miss);
        if (jit_options.check) {
            printf("[host]   lockstep check: %llu blocks compared\n", (unsigned long long)jit_stats.checked_blocks);
        }
    }
    if (histogram_rows > 0) {
        printHistogram(histogram_rows, cpu->insn_count);
    }
    if (low_memory) {
        printLowMemory();
    }
    if (vram != nullptr) {
        // The display's registers that say what the guest set it to, and the clock synthesiser's
        const AtiRage* rage = &machine.rage;
        printf("[host] display: CRTC %08x %08x %08x %08x, off/pitch %08x, int %08x, gen %08x; clock %08x, mem %08x,\n"
               "       dac %08x, test %08x, gp_io %08x, cursor offset %08x position %08x; pll",
               rage->regs[0], rage->regs[1], rage->regs[2], rage->regs[3], rage->regs[5], rage->regs[6],
               rage->regs[7], rage->regs[0x90 / 4], rage->regs[0xB0 / 4], rage->regs[0xC4 / 4], rage->regs[0xD0 / 4],
               rage->regs[0x78 / 4], rage->regs[0x68 / 4], rage->regs[0x6C / 4]);
        for (int i = 0; i < 16; i++) {
            printf(" %02x", rage->pll[i]);
        }
        printf("\n");
    }
    if (!shot_path.empty()) {
        writeCardShot(shot_path, 0);
        writeCardShot(shot_path, 1);
    }
    if (!shot_path.empty() && !writeShot(shot_path)) {
        printf("[host] no screenshot: the guest has not set a display mode\n");
    }
    if (peek && peek_address < ram_mib * 0x100000) {
        printf("  [%08x]=%08x\n", peek_address, physicalRead(cpu, peek_address, 4));
    }
    for (uint32_t offset = 0; offset < dump_length; offset += 16) {
        printf("  %08x:", dump_address + offset);
        for (uint32_t i = 0; i < 16; i += 4) {
            printf(" %08x", physicalRead(cpu, dump_address + offset + i, 4));
        }
        printf("\n");
    }
    const uint32_t msr_at_end = cpu->msr;
    cpu->msr |= MSR_DR;
    for (uint32_t offset = 0; offset < vdump_length; offset += 16) {
        printf("  %08x:", vdump_address + offset);
        for (uint32_t i = 0; i < 16; i += 4) {
            uint32_t physical = 0;
            if (mmuProbe(cpu, vdump_address + offset + i, ACCESS_READ, &physical)) {
                printf(" %08x", physicalRead(cpu, physical, 4));
            } else {
                printf(" --------");
            }
        }
        printf("\n");
    }
    cpu->msr = msr_at_end;
    if (stats) {
        printStats();
    }
    return 0;
}
