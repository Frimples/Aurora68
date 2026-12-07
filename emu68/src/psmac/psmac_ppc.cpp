/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// AuroraPPC's place in the kernel: with mac.cpu=ppc the kernel does not build the 68k Macintosh but a
// Power Macintosh G3 (the Gossamer machine of src/ppcsys) from the ROM in the initramfs, and the Pi's
// four cores share the work as they do for Aurora68:
//   core 0  the PowerPC, in slices of a millisecond of machine time, kept to real time (run())
//   core 1  the USB controller's start and every later enumeration (psmac_usb.c)
//   core 2  the serial log and the heartbeat (psmac_ppc_core2, from psmac_bus.c's service core)
//   core 3  the SD card, Bluetooth, the USB keyboard's and mouse's polls, the picture on HDMI, and with
//           remote=on the network (WiFi, the wired port) and Aurora68's remote control (docs/13)
// The 68k Macintosh's own set-up (psmac_setup_memory, the mailbox window, the 68030 MMU shim, the JIT)
// never runs. The other parts are psmac_ppc_input.cpp, psmac_ppc_storage.cpp and psmac_ppc_display.cpp.
// docs/ppc/05-kernel.md is the record. With mac.jit=on the PowerPC runs through the translator
// (src/ppcsys/jit*.cpp, docs/ppc/08-speed.md section 5) instead of the interpreter alone.

#include <stdint.h>

#include "support.h"
#include "mmu.h"

#include "emu68/ppc/jit.hpp"
#include "psmac_ppc.hpp"
#include "psmac_ppc_card_rom.h"

namespace Emu68::PPC {

// From emu68/ppc/memory.hpp, which cannot be included beside support.h
bool mmuProbe(Cpu* cpu, uint32_t effective_address, AccessKind kind, uint32_t* physical_address);
uint8_t* mmuHostPointer(Cpu* cpu, uint32_t physical_address, bool for_write);

namespace {

constexpr uint32_t NOMINAL_IPS = 67;                // instructions a microsecond: the machine's own speed
constexpr uint32_t SLICE_MICROSECONDS = 1000;       // machine time between two looks at the input ring
constexpr uint64_t MAX_LAG_MICROSECONDS = 50000;    // further behind real time than this is given up, not caught up
constexpr uint64_t MAX_AHEAD_MICROSECONDS = 100000;  // further ahead than this: the counter jumped, not the machine
// The adaptive speed (docs/ppc/08-speed.md section 11): once a second, faster while the Pi is ahead of real time
// after running, back towards the starting rate (never under it) while it falls behind; never from a measured
// rate, which Mac OS's own mix of work skews (slower machine time, more of its housekeeping in each instruction)
constexpr uint32_t ADAPT_MAX_IPS = 400;
constexpr uint32_t ADAPT_STEP_PERCENT = 3;            // smaller changes are left alone
constexpr uint32_t CALIBRATION_MILLISECONDS = 300;
constexpr uint64_t CALIBRATION_INSTRUCTIONS = 8000000;      // well before Open Firmware first writes the NVRAM
constexpr uint32_t HEARTBEAT_SECONDS = 5;
constexpr int UNKNOWN_ACCESS_LINES = 32;
constexpr uint64_t OF_WAIT_INSTRUCTIONS = 400000000;

// Memory, in MiB. What is kept back from the Macintosh: the 16 that psmac_card.c keeps free behind what it
// takes from the same pool and 8 more for the kernel, and the card's cache for the disk image (16) where
// the card has not taken it already.
constexpr uint32_t MAX_RAM_MB = 768;
constexpr uint32_t MIN_RAM_MB = 32;
constexpr uint32_t KEEP_MB = 24;
constexpr uint32_t CARD_CACHE_MB = 16;
constexpr uint32_t DEFAULT_VRAM_MB = 4;
// Aurora68's card window (psmb.h, alice_psmac.h), which no Power Macintosh maps: the kernel's services keep
// their state at their usual places in it (section 13 of the record)
constexpr uintptr_t CARD_WINDOW_BYTES = 0x100000;   // PSMB_WIN_SIZE
constexpr uintptr_t NET_BOARD_OFFSET = 0x20000;     // ALICE_NET_WINDOW_OFF: the network board, Bluetooth's state
constexpr uintptr_t STATUS_PAGE_OFFSET = 0x50000;   // ALICE_STATUS_WINDOW_OFF: the Pi's temperature and clock
constexpr uint32_t CARD_WINDOW_MB = 2;              // what carve() takes for it
constexpr uint32_t NETWORK_WAIT_SECONDS = 10;       // the card may take this long; then the network starts alone

// The translator (mac.jit=on or check; off by default until it has run on a real Pi): its code memory is
// mapped executable next to Emu68's own JIT pools (start.c maps them at 0xffffffe0 and 0xffffffe2 with the
// same attributes: MMU_ACCESS | MMU_ISHARE | MMU_ATTR_CACHED of A64.h, no execute-never bit); its tables are
// ordinary memory. Both are carved from the pool before the Macintosh's memory is chosen.
constexpr uint32_t CARD_FRAME_MB = 16;              // the display card's frame buffer (2560 x 1440 in 32 bits)
constexpr uint32_t JIT_CODE_MB = 64;               // mac.jitmb= changes it; 16 MiB held a tenth of Mac OS 9's code
constexpr uint32_t JIT_CODE_MAX_MB = 96;           // a block's branch reaches 128 MiB: every block, every trampoline
constexpr uint64_t JIT_CODE_VIRT = 0xffffffe400000000ull;
constexpr uint32_t JIT_CODE_ATTRIBUTES = 0x400 | 0x300 | (1u << 2);

constexpr uint32_t PL011_DATA = 0x201000;
constexpr uint32_t PL011_FLAGS = 0x201018;
constexpr uint32_t PL011_RX_EMPTY = 1u << 4;

Gossamer* machine;
int active = -1;
volatile int services_ready;
volatile int network_ready;         // the card window exists and the card has been looked at: core 3 may begin
uint8_t* card_window;
int remote_choice = -1;             // remote=on: the network and the remote control run (else neither is touched)
volatile uint64_t boot_started;
const char* volatile park_reason;
uint32_t ram_megabytes;
bool serial_input;
int unknown_lines;
int exception_lines;
bool of_pending;

// What the run loop tells the heartbeat (one writer, core 0)
struct Pace {
    volatile uint64_t idle_ticks;             // spent waiting for real time
    volatile uint64_t lost_microseconds;      // machine time given up because the interpreter was behind
    volatile uint32_t measured_kips;          // the interpreter's rate at the start, thousands a second
    volatile uint32_t stopped;                // 1 switched off, 2 the core stopped
    volatile uint32_t clock_jumps;            // the Pi's counter seen to jump (docs/ppc/05-kernel.md section 15)
    volatile uint32_t adaptive;               // the machine's speed follows what this Pi keeps up with (no mac.ips)
    volatile uint32_t speed_changes;
};
Pace pace;

void hostLog(void*, const char* line)
{
    kprintf("[PPC] %s\n", line);
}

// The Macintosh's serial port A is Open Firmware's console when there is no display
void serialOut(void*, int channel, uint8_t character)
{
    if (channel == 0 && character != 0) {
        kprintf("%c", character);
    }
}

// The kernel's console line is that port's input too, while the PL011 is the console (bt=off: with
// Bluetooth on, the PL011 is the Bluetooth chip's and the log is sent from the mini UART)
int serialIn(void*, int channel)
{
    if (channel != 0 || !serial_input || (rd32le(PERIPHERALS + PL011_FLAGS) & PL011_RX_EMPTY)) {
        return -1;
    }
    return (int)(rd32le(PERIPHERALS + PL011_DATA) & 0xFF);
}

void powerRequest(void*, PowerRequest request)
{
    kprintf("[PPC] the Macintosh asked to %s\n", request == POWER_RESTART ? "restart" : "switch off");
}

void unknownAccessLog(void*, uint32_t address, int size, uint32_t value, bool is_write)
{
    if (unknown_lines < UNKNOWN_ACCESS_LINES) {
        unknown_lines++;
        kprintf("[PPC] %08x: no device at %08x (%s%d, %08x)\n", machine->cpu.pc, address, is_write ? "write" : "read",
                size * 8, value);
    }
}

void onException(Cpu* state, uint32_t vector, uint32_t srr0, uint32_t srr1_bits)
{
    if (vector == VEC_MACHINE_CHECK && exception_lines < 16) {
        exception_lines++;
        kprintf("[PPC] machine check at %08x (SRR1 bits %08x, MSR %08x)\n", srr0, srr1_bits, state->msr);
    }
}

JitHost jit_host;
bool jit_reserved;

// Written code becomes runnable: the data cache cleaned to the point of unification, the instruction cache
// invalidated (Emu68's own pair for its 68k translator)
void jitFlushCode(void* start, size_t bytes)
{
    arm_flush_dcache_for_jit((uintptr_t)start, (uint32_t)bytes);
    arm_flush_icache_for_jit((uintptr_t)start, (uint32_t)bytes);
}

void jitLog(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vkprintf(format, arguments);
    va_end(arguments);
}

// Takes `size` bytes of the Pi's memory away from the kernel's pool; 2 MiB granules, as the 68k side does
uintptr_t carve(uintptr_t size)
{
    const uintptr_t base = (sys_memory[0].mb_Base + 0x1fffff) & ~(uintptr_t)0x1fffff;
    const uintptr_t end = (base + size + 0x1fffff) & ~(uintptr_t)0x1fffff;
    if (end > sys_memory[0].mb_Base + sys_memory[0].mb_Size) {
        return 0;
    }
    sys_memory[0].mb_Size -= end - sys_memory[0].mb_Base;
    sys_memory[0].mb_Base = end;
    return base;
}

// The Macintosh cannot start. The network and the remote control still do: the log says why from afar.
[[noreturn]] void park(const char* why)
{
    kprintf("[PPC] %s\n", why);
    psmac_splash_alert(0, "%s", why);
    park_reason = why;
    __atomic_store_n(&network_ready, 1, __ATOMIC_RELEASE);
    for (;;) {
        __asm__ volatile("wfe");
    }
}

// Asked on three cores, each for itself
bool remoteWanted()
{
    if (remote_choice < 0) {
        const char* choice = psmac_option("remote");
        remote_choice = choice != nullptr && ((choice[0] == 'o' && choice[1] == 'n') || choice[0] == '1');
    }
    return remote_choice > 0;
}

// Before anything that can stop the start: the card window for the kernel's own services. The log's ring
// moves into it (the remote control reads it there), the network board is where Bluetooth, the WiFi and
// the wired port keep their state, the status page has the Pi's temperature.
void makeCardWindow()
{
    const uintptr_t base = carve(CARD_WINDOW_BYTES);
    if (base == 0) {
        kprintf("[PPC] no memory for the kernel's services: no Bluetooth, no network, no remote control\n");
        return;
    }
    card_window = (uint8_t*)(KERNEL_ALIAS + base);
    memset(card_window, 0, CARD_WINDOW_BYTES);
    psmac_log_attach(card_window);
    alice_net_attach(card_window + NET_BOARD_OFFSET);
    alice_status_attach(card_window + STATUS_PAGE_OFFSET);
}

bool endsWith(const char* name, const char* suffix)
{
    uint32_t n = 0;
    uint32_t m = 0;
    while (name[n] != 0) {
        n++;
    }
    while (suffix[m] != 0) {
        m++;
    }
    if (m > n) {
        return false;
    }
    for (uint32_t i = 0; i < m; i++) {
        if ((name[n - m + i] | 32) != suffix[i]) {
            return false;
        }
    }
    return true;
}

uint32_t hex8(const uint8_t* p)
{
    uint32_t value = 0;
    for (int i = 0; i < 8; i++) {
        const uint8_t c = p[i];
        value = value * 16 + (uint32_t)(c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0');
    }
    return value;
}

// The Power Macintosh ROM in the initramfs: the initramfs itself when it is a bare 4 MB ROM, or the 4 MB
// *.rom of a container (tools/mkcontainer.py, cpio "newc"), whose other files are the WiFi and Bluetooth
// firmware for the Alice modules as in Aurora68 (psmac_bus.c walk_container)
const uint8_t* findRom(const uint8_t* image, uint32_t size)
{
    if (image == nullptr || size < 110) {
        return nullptr;
    }
    if (memcmp(image, "070701", 6) != 0) {
        return size == ROM_SIZE ? image : nullptr;
    }
    const uint8_t* rom = nullptr;
    uint32_t offset = 0;
    while (offset + 110 <= size && memcmp(image + offset, "070701", 6) == 0) {
        const uint8_t* header = image + offset;
        const uint32_t file_size = hex8(header + 54);
        const uint32_t name_size = hex8(header + 94);
        const char* name = (const char*)header + 110;
        const uint32_t data = (offset + 110 + name_size + 3) & ~3u;
        if (data + file_size > size || (name_size == 11 && memcmp(name, "TRAILER!!!", 10) == 0)) {
            break;
        }
        const char* base = name;
        for (const char* p = name; *p != 0; p++) {
            if (*p == '/') {
                base = p + 1;
            }
        }
        if (endsWith(base, ".rom")) {
            if (file_size == ROM_SIZE) {
                rom = image + data;
                kprintf("[PPC] container: ROM %s, %u bytes\n", base, file_size);
            } else {
                kprintf("[PPC] container: %s is %u bytes, not a 4 MB Power Macintosh ROM: left alone\n", base,
                        file_size);
            }
        } else if (endsWith(base, ".declrom") || endsWith(base, ".img") || endsWith(base, ".hda") ||
                   endsWith(base, ".image") || endsWith(base, ".hfv") || endsWith(base, ".dsk")) {
            kprintf("[PPC] container: %s is not used by the Power Macintosh (disk images go in the card's root)\n",
                    base);
        } else if (file_size != 0) {
            alice_fw_preload(base, image + data, file_size);
        }
        offset = (data + file_size + 3) & ~3u;
    }
    return rom;
}

// mac.jit=on (or check, the lockstep comparison with the interpreter, slow): the translator's memory, taken
// before the Macintosh's memory is shared out
void jitReserve()
{
    if (!optionIs("mac.jit", "on") && !optionIs("mac.jit", "check")) {
        return;
    }
    const char* asked = psmac_option("mac.jitmb");
    uint32_t code_mb = asked != nullptr ? parseNumber(asked) : JIT_CODE_MB;
    code_mb = code_mb < 1 ? 1 : code_mb > JIT_CODE_MAX_MB ? JIT_CODE_MAX_MB : code_mb;
    const uintptr_t code_bytes = (uintptr_t)code_mb << 20;
    const uintptr_t data_bytes = jitDataBytes(code_bytes);
    const uintptr_t base = carve(code_bytes + data_bytes);
    if (base == 0) {
        kprintf("[PPC] mac.jit: no memory for the translator; the interpreter runs alone\n");
        return;
    }
    mmu_map(base, JIT_CODE_VIRT, code_bytes, JIT_CODE_ATTRIBUTES, 0);
    jit_host.code = (uint32_t*)JIT_CODE_VIRT;
    jit_host.code_bytes = code_bytes;
    jit_host.data = (void*)(KERNEL_ALIAS + base + code_bytes);
    jit_host.data_bytes = data_bytes;
    jit_host.flush_code = jitFlushCode;
    jit_host.log = jitLog;
    jit_reserved = true;
}

// The display cards of our own (docs/ppc/09-display-card.md): each a frame buffer, the ROM with the driver, and
// the modes it offers. The SE's screen, 512 x 342 in one bit, which Mac OS then draws as the original Macintosh
// did; the HDMI monitor, the mode in force (the monitor's own size when aurora68-display.txt asks for it) and
// its half, then the usual sizes.
void attachCard(Gossamer* card_machine, int index, bool se_screen, uint8_t* frame, uint32_t size)
{
    memset(frame, 0, size);
    if (!gossamerAttachCard(card_machine, index, frame, size, CARD_ROM, sizeof(CARD_ROM))) {
        kprintf("[PPC] display: display card %d could not be attached\n", index);
        return;
    }
    const uint32_t colour = CARD_DEPTH_8 | CARD_DEPTH_16 | CARD_DEPTH_32;
    if (se_screen) {
        gossamerCardAddMode(card_machine, index, 512, 342, CARD_DEPTH_1);
    } else {
        if (fb_width >= 640 && fb_height >= 480 && fb_width <= 2560 && fb_height <= 1600) {
            gossamerCardAddMode(card_machine, index, fb_width, fb_height, colour);
            if (fb_width / 2 >= 640) {
                gossamerCardAddMode(card_machine, index, fb_width / 2, fb_height / 2, colour);
            }
        }
        if (fb_width != 1920 || fb_height != 1080) {
            gossamerCardAddMode(card_machine, index, 1920, 1080, colour);
        }
        gossamerCardAddMode(card_machine, index, 1280, 1024, colour);
        gossamerCardAddMode(card_machine, index, 1024, 768, colour);
        gossamerCardAddMode(card_machine, index, 800, 600, colour);
        gossamerCardAddMode(card_machine, index, 640, 480, colour | CARD_DEPTH_1);
    }
    const DisplayCard* card = &card_machine->cards[index];
    kprintf("[PPC] display: display card %d of our own in slot %u (%s), %u MiB of frame buffer, %u modes, the first "
            "%ux%u (docs/ppc/09-display-card.md)\n", index + 1, index == 0 ? 14u : 13u,
            se_screen ? "the SE's screen" : "HDMI", size >> 20, card->mode_count, card->modes[0].width,
            card->modes[0].height);
}

// How much memory the Macintosh gets. The machine takes up to three DIMMs of 8 to 256 MiB, powers of two;
// without mac.ram= it is the largest such sum that leaves the kernel its margin.
uint32_t chooseRam(uint32_t vram_mb, uint32_t cache_taken_mb)
{
    const uint32_t keep_mb = KEEP_MB + (cache_taken_mb < CARD_CACHE_MB ? CARD_CACHE_MB - cache_taken_mb : 0);
    const uintptr_t base = (sys_memory[0].mb_Base + 0x1fffff) & ~(uintptr_t)0x1fffff;
    const uintptr_t end = sys_memory[0].mb_Base + sys_memory[0].mb_Size;
    const uint32_t free_now_mb = end > base ? (uint32_t)((end - base) >> 20) : 0;
    // The card window was taken before this was asked; it is counted on both sides so that the line reads as
    // it always did
    const uint32_t window_mb = card_window != nullptr ? CARD_WINDOW_MB : 0;
    const uint32_t free_mb = free_now_mb + window_mb;
    const uint32_t state_mb = (uint32_t)((sizeof(Gossamer) + 0x1fffff) >> 21) * 2;
    const uint32_t fixed_mb = (ROM_SIZE >> 20) + vram_mb + state_mb + CARD_WINDOW_MB;
    const uint32_t most = free_mb > fixed_mb + keep_mb ? free_mb - fixed_mb - keep_mb : 0;
    uint32_t dimms[3];
    const char* option = psmac_option("mac.ram");
    const uint32_t asked = option != nullptr ? parseNumber(option) : 0;
    uint32_t ram_mb = most > MAX_RAM_MB ? MAX_RAM_MB : most & ~7u;
    while (ram_mb >= 8 && !i2cPlanDimms(ram_mb << 20, dimms)) {
        ram_mb -= 8;
    }
    if (asked != 0) {
        if (asked > MAX_RAM_MB || !i2cPlanDimms(asked << 20, dimms)) {
            kprintf("[PPC] mac.ram=%u cannot be made of at most three memory modules of 8, 16, 32, 64, 128 or 256 MiB "
                    "(768 at most): %u MiB instead\n", asked, ram_mb);
        } else if (asked > most) {
            kprintf("[PPC] mac.ram=%u does not fit: the Pi has %u MiB free and the kernel keeps %u: %u MiB instead\n",
                    asked, free_mb, fixed_mb + keep_mb, ram_mb);
        } else {
            ram_mb = asked;
        }
    }
    if (ram_mb < MIN_RAM_MB || !i2cPlanDimms(ram_mb << 20, dimms)) {
        return 0;
    }
    kprintf("[PPC] memory: %u MiB free on this Pi - %u (ROM, %u MiB of video RAM, the machine's state) - %u kept for "
            "the kernel and the disk's cache = %u; the Macintosh gets %u MiB (modules of %u, %u and %u)%s\n",
            free_mb, fixed_mb, vram_mb, keep_mb, most, ram_mb, dimms[0], dimms[1], dimms[2],
            asked != 0 && ram_mb == asked ? ", mac.ram" : "");
    return ram_mb;
}

// The rate of the ROM's first instructions on this Pi, in thousands a second
uint32_t measureRate()
{
    const uint64_t frequency = COUNTER_FREQUENCY();
    gossamerRun(machine, 500000);       // the first pass over the interpreter's code is not its speed
    const uint64_t start = COUNTER();
    const uint64_t count = machine->cpu.insn_count;
    while (COUNTER() - start < frequency * CALIBRATION_MILLISECONDS / 1000 &&
           machine->cpu.insn_count - count < CALIBRATION_INSTRUCTIONS && !machine->cpu.stopped) {
        gossamerRun(machine, 100000);
    }
    const uint64_t ticks = COUNTER() - start;
    const uint64_t executed = machine->cpu.insn_count - count;
    return (uint32_t)(executed * frequency / (ticks != 0 ? ticks : 1) / 1000);
}

// The interpreter's speed on this Pi: the ROM's first instructions run for a moment and are counted.
// mac.ips=N sets the machine's rate without measuring. With the translator the count says little: those
// instructions are Open Firmware compiling its dictionary, so nearly all of the time is spent translating
// code that is written over again at once (docs/ppc/08-speed.md section 6); machine time is then the G3's own.
uint32_t chooseSpeed()
{
    const char* option = psmac_option("mac.ips");
    storageHold(true);
    pace.measured_kips = measureRate();
    storageHold(false);
    machine->nvram.dirty = false;
    machine->cuda.pram_dirty = false;
    uint32_t ips = pace.measured_kips * 85 / 100000;    // some in hand, so that real time can be kept
    const char* how = "85 % of the measured rate";
    if (machine->cpu.jit != nullptr) {
        ips = NOMINAL_IPS;
        how = "the translator: the Power Macintosh's own speed, whatever this Pi keeps up with";
    } else if (ips >= NOMINAL_IPS) {
        ips = NOMINAL_IPS;
        how = "the Power Macintosh's own speed";
    }
    if (ips == 0) {
        ips = 1;
    }
    pace.adaptive = 1;
    if (option != nullptr && parseNumber(option) != 0) {
        ips = parseNumber(option) > 1000 ? 1000 : parseNumber(option);
        how = "mac.ips";
        pace.adaptive = 0;
    }
    kprintf("[PPC] speed: the %s runs %u thousand instructions a second on this Pi; machine time is %u "
            "instructions a microsecond to start with (%s; 67 is a real G3/233)%s, the time base 16705 kHz of "
            "machine time\n", machine->cpu.jit != nullptr ? "translator" : "interpreter", pace.measured_kips, ips, how,
            pace.adaptive ? ", then what this Pi keeps up with" : "");
    return ips;
}

// This core's timer event stream: a wfe wakes at least every 100 to 200 microseconds, whoever sends no event
void startEventStream()
{
    const uint64_t frequency = COUNTER_FREQUENCY();
    uint64_t bit = 0;
    while (bit < 15 && ((uint64_t)2 << (bit + 1)) * 1000000 / frequency <= 200) {
        bit++;
    }
    uint64_t control;
    __asm__ volatile("mrs %0, CNTKCTL_EL1" : "=r"(control));
    control = (control & ~0xf0ull) | (bit << 4) | (1u << 2);        // EVNTI, EVNTEN
    __asm__ volatile("msr CNTKCTL_EL1, %0; isb" : : "r"(control));
}

void startMachine(uint32_t ips)
{
    machine->instructions_per_microsecond = ips;
    seScreenStart(machine);
    gossamerReset(machine);
}

[[noreturn]] void run()
{
    Cpu* const cpu = &machine->cpu;
    const uint64_t frequency = COUNTER_FREQUENCY();
    uint32_t ips = machine->instructions_per_microsecond;
    uint64_t slice = (uint64_t)ips * SLICE_MICROSECONDS;
    uint64_t epoch_counter = COUNTER();
    uint64_t epoch_count = cpu->insn_count;
    uint32_t turn = 0;
    uint64_t check_counter = epoch_counter;
    uint64_t ahead_ticks = 0;
    const uint32_t floor_ips = ips;                 // the start's rate: 67 with the translator (a real G3/233)
    uint64_t check_lost = pace.lost_microseconds;

    startEventStream();
    for (;;) {
        const uint64_t idle_before_turn = cpu->insn_idle;
        gossamerRun(machine, slice);
        inputDrain(machine);
        displayTick(machine);
        if ((++turn & 63) == 0) {
            storagePoll(machine, false);
            if (of_pending && storageApplyOpenFirmware(machine) > 0) {
                // Open Firmware has written its defaults into the empty NVRAM; with mac.of's settings in, it
                // starts again
                of_pending = false;
                kprintf("[PPC] Open Firmware's settings are in the NVRAM: the Macintosh starts again with them\n");
                startMachine(ips);
            } else if (of_pending && cpu->insn_count > OF_WAIT_INSTRUCTIONS) {
                of_pending = false;
                kprintf("[PPC] mac.of: the NVRAM still has no Open Firmware configuration; nothing set\n");
            }
        }
        if (machine->power_request == POWER_RESTART) {
            storagePoll(machine, true);
            startMachine(ips);
        } else if (cpu->stopped) {
            storagePoll(machine, true);
            psmac_card_flush_soon("the Power Macintosh stopped");
            if (machine->power_request == POWER_DOWN) {
                pace.stopped = 1;
                kprintf("[PPC] the Macintosh is switched off: unplug the Pi once the card's light is quiet\n");
                psmac_splash_status("The Macintosh is switched off");
            } else {
                pace.stopped = 2;
                kprintf("[PPC] the core stopped at PC %08x: %s\n", cpu->pc,
                        cpu->stop_reason ? cpu->stop_reason : "no reason given");
            }
            for (;;) {
                __asm__ volatile("wfe");
            }
        }
        // Machine time against real time: ahead, this core sleeps; behind by more than a few slices, the
        // difference is given up (the Macintosh's clock loses it) rather than run after
        const uint64_t machine_ticks = (cpu->insn_count - epoch_count) * frequency / ((uint64_t)ips * 1000000);
        const uint64_t target = epoch_counter + machine_ticks;
        uint64_t now = COUNTER();
        if (now < target && target - now > MAX_AHEAD_MICROSECONDS * frequency / 1000000) {
            // Ahead by more than a run slice can put it: the Pi's counter jumped back. A new origin, or this
            // core would sleep until the counter came back (docs/ppc/05-kernel.md section 15)
            pace.clock_jumps = pace.clock_jumps + 1;
            epoch_counter = now;
            epoch_count = cpu->insn_count;
        } else if (now < target) {
            const uint64_t before = now;
            while (now < target && now >= before) {
                __asm__ volatile("wfe");
                now = COUNTER();
            }
            pace.idle_ticks += now >= before ? now - before : 0;
            if (cpu->insn_idle == idle_before_turn) {
                ahead_ticks += now >= before ? now - before : 0;    // ahead after work, not after sleeping
            }
        } else if (now - target > MAX_LAG_MICROSECONDS * frequency / 1000000) {
            pace.lost_microseconds += (now - target) * 1000000 / frequency;
            epoch_counter = now;
            epoch_count = cpu->insn_count;
        }
        if (pace.adaptive && now - check_counter >= frequency) {
            // Once a second: ahead of real time after running (the pacer slept although the Macintosh was not
            // asleep), the machine may go faster; behind it (machine time given up), slower; asleep, as it was
            const uint64_t elapsed_us = (now - check_counter) * 1000000 / frequency;
            const uint64_t ahead_us = ahead_ticks * 1000000 / frequency;
            const uint64_t lost_us = pace.lost_microseconds - check_lost;
            uint64_t next = ips;
            if (lost_us * 100 > elapsed_us * ADAPT_STEP_PERCENT) {
                next = ips - ips * (lost_us > elapsed_us / 2 ? elapsed_us / 2 : lost_us) / elapsed_us;
            } else if (ahead_us * 100 > elapsed_us * ADAPT_STEP_PERCENT) {
                const uint64_t share = ahead_us > elapsed_us / 4 ? elapsed_us / 4 : ahead_us;
                next = ips + ips * share / elapsed_us;
            }
            next = next < floor_ips ? floor_ips : next > ADAPT_MAX_IPS ? ADAPT_MAX_IPS : next;
            if (next != ips) {
                gossamerSetSpeed(machine, (uint32_t)next);
                ips = (uint32_t)next;
                slice = (uint64_t)ips * SLICE_MICROSECONDS;
                epoch_counter = now;
                epoch_count = cpu->insn_count;
                pace.speed_changes = pace.speed_changes + 1;
            }
            check_counter = now;
            check_lost = pace.lost_microseconds;
            ahead_ticks = 0;
        }
        if (cpu->insn_count - epoch_count > (uint64_t)1 << 32) {
            // A new origin now and then keeps the arithmetic above inside 64 bits
            epoch_counter = target;
            epoch_count = cpu->insn_count;
        }
    }
}

struct TextBuffer {
    char* text;
    uint32_t length;
    uint32_t capacity;
};

void bufferPut(void* data, char character)
{
    TextBuffer* buffer = (TextBuffer*)data;
    if (buffer->length + 1 < buffer->capacity) {
        buffer->text[buffer->length++] = character;
    }
}

// The heartbeat's network lines (Aurora68's, said when something changed), and the remote control's
// address on the splash for as long as that is what HDMI shows
void networkReport()
{
    static uint8_t shown[4];
    uint8_t address[4];
    alice_net_report();
    psmac_ip_report();
    if (psmac_ip_address(address) && memcmp(address, shown, 4) != 0) {
        memcpy(shown, address, 4);
        psmac_splash_status("Starting the Power Macintosh G3... remote control at http://%u.%u.%u.%u/", address[0],
                            address[1], address[2], address[3]);
    }
}

// The Pi's two clocks side by side: the ARM counter (CNTPCT, what pacing and the heartbeat use) and the SoC's
// free-running 1 MHz system timer. On a Pi 3B with the translator on, the counter was seen to start again
// every 28 s (5 December 2026), which stalled both; this line says when the two disagree, with the ARM local
// block's control, prescaler and timer registers (docs/ppc/05-kernel.md section 15).
void clockReport(uint64_t clock, uint32_t jumps)
{
    (void)clock;
    uint64_t counter;
    __asm__ volatile("mrs %0, CNTPCT_EL0" : "=r"(counter));     // the generic counter itself, to watch it
    constexpr uintptr_t SYSTEM_TIMER_LOW = 0x3004;
    constexpr uintptr_t SYSTEM_TIMER_HIGH = 0x3008;
    constexpr uintptr_t ARM_LOCAL = 0x40000000;    // identity-mapped, as intc.c uses it

    static uint64_t last_counter;
    static uint64_t last_timer;
    static uint32_t last_jumps;
    static bool reported;
    const uint32_t high = rd32le(PERIPHERALS + SYSTEM_TIMER_HIGH);
    const uint32_t low = rd32le(PERIPHERALS + SYSTEM_TIMER_LOW);
    const uint64_t timer = ((uint64_t)high << 32) | low;
    const uint64_t frequency = COUNTER_FREQUENCY();
    const int64_t counter_us = (int64_t)(counter - last_counter) * 1000000 / (int64_t)frequency;
    const int64_t timer_us = (int64_t)(timer - last_timer);
    const int64_t difference = counter_us - timer_us;
    if (!reported || jumps != last_jumps || difference > 100000 || difference < -100000) {
        uint64_t virtual_counter;
        __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(virtual_counter));
        kprintf("[PPC]   clock: counter %08x%08x (virtual %08x%08x), system timer %08x%08x; since the last line "
                "the counter says %d ms, the timer %d ms; %u jumps | local control %08x prescaler %08x\n",
                (uint32_t)(counter >> 32), (uint32_t)counter, (uint32_t)(virtual_counter >> 32),
                (uint32_t)virtual_counter, high, low, (int32_t)(counter_us / 1000), (int32_t)(timer_us / 1000), jumps,
                rd32le(ARM_LOCAL + 0x00), rd32le(ARM_LOCAL + 0x08));
        reported = true;
    }
    last_counter = counter;
    last_timer = timer;
    last_jumps = jumps;
}

// One word of the guest's memory at an effective address, translated as the processor would now (no
// reference or change bits set); false when it is not mapped or not memory
bool peekWord(Cpu* cpu, uint32_t address, AccessKind kind, uint32_t* value, uint32_t* physical)
{
    if (!mmuProbe(cpu, address, kind, physical)) {
        return false;
    }
    const uint8_t* host = mmuHostPointer(cpu, *physical, false);
    if (host == nullptr) {
        return false;
    }
    *value = ((uint32_t)host[0] << 24) | ((uint32_t)host[1] << 16) | ((uint32_t)host[2] << 8) | host[3];
    return true;
}

// `words` words of code from `first`, eight to a line; a word that cannot be read now shows as dashes
void codeRows(Cpu* cpu, const char* what, uint32_t first, int words)
{
    for (int row = 0; row < words; row += 8) {
        char text[8 * 9 + 1];
        int length = 0;
        for (int i = row; i < row + 8 && i < words; i++) {
            uint32_t word = 0;
            uint32_t physical = 0;
            const bool known = peekWord(cpu, first + (uint32_t)i * 4, ACCESS_EXECUTE, &word, &physical);
            for (int nibble = 7; nibble >= 0; nibble--) {
                text[length++] = known ? "0123456789abcdef"[(word >> (nibble * 4)) & 15] : '-';
            }
            text[length++] = ' ';
        }
        text[length - 1] = 0;
        kprintf("[PPC]   code %s %08x: %s\n", what, first + (uint32_t)row * 4, text);
    }
}

// The processor within 64 bytes of the same PC, with the same LR, at two heartbeats in a row: a loop that calls nothing. Its registers, the
// code around the PC and the LR, and what the loads near the PC read, so that a log from someone else's Pi
// says what the guest waits for (docs/ppc/05-kernel.md section 17). A snapshot taken while core 0 runs on.
void stallReport(Cpu* cpu, uint32_t pc, uint32_t lr)
{
    kprintf("[PPC]   stalled: the PC and LR are about where they were 5 s ago; CTR %08x CR %08x XER %08x SRR0 %08x "
            "SRR1 %08x\n", cpu->ctr, cpu->cr, cpu->xer, cpu->spr[26], cpu->spr[27]);
    for (int row = 0; row < 4; row++) {
        const uint32_t* r = &cpu->gpr[row * 8];
        kprintf("[PPC]   r%u-r%u: %08x %08x %08x %08x %08x %08x %08x %08x\n", row * 8, row * 8 + 7, r[0], r[1],
                r[2], r[3], r[4], r[5], r[6], r[7]);
    }
    constexpr int CODE_BEFORE = 8;
    constexpr int CODE_AFTER = 8;
    uint32_t code[CODE_BEFORE + CODE_AFTER];
    bool known[CODE_BEFORE + CODE_AFTER];
    const uint32_t first = pc - CODE_BEFORE * 4;
    for (int i = 0; i < CODE_BEFORE + CODE_AFTER; i++) {
        uint32_t physical = 0;
        known[i] = peekWord(cpu, first + (uint32_t)i * 4, ACCESS_EXECUTE, &code[i], &physical);
    }
    for (int half = 0; half < 2; half++) {
        char text[CODE_BEFORE * 9 + 1];
        int length = 0;
        for (int i = half * CODE_BEFORE; i < (half + 1) * CODE_BEFORE; i++) {
            for (int nibble = 7; nibble >= 0; nibble--) {
                text[length++] = known[i] ? "0123456789abcdef"[(code[i] >> (nibble * 4)) & 15] : '-';
            }
            text[length++] = ' ';
        }
        text[length - 1] = 0;
        kprintf("[PPC]   code at %08x: %s\n", first + (uint32_t)half * CODE_BEFORE * 4, text);
    }
    // The caller's loop is usually just before the LR, and a routine called through CTR at its start
    codeRows(cpu, "before the LR, at", lr - 96, 32);
    codeRows(cpu, "at the CTR,", cpu->ctr & ~3u, 16);
    // The D-form loads in that code (lwz, lwzu, lbz, lbzu, lhz, lhzu, lha, lhau): where each reads and what is there
    int loads = 0;
    for (int i = 0; i < CODE_BEFORE + CODE_AFTER && loads < 6; i++) {
        const uint32_t primary = code[i] >> 26;
        if (!known[i] || !(primary == 32 || primary == 33 || primary == 34 || primary == 35 ||
                           (primary >= 40 && primary <= 43))) {
            continue;
        }
        loads++;
        const uint32_t base_register = (code[i] >> 16) & 31;
        const uint32_t base = (base_register == 0 && (primary & 1) == 0) ? 0 : cpu->gpr[base_register];
        const uint32_t address = base + (uint32_t)(int32_t)(int16_t)(code[i] & 0xFFFF);
        uint32_t physical = 0;
        uint32_t value = 0;
        if (peekWord(cpu, address & ~3u, ACCESS_READ, &value, &physical)) {
            kprintf("[PPC]   the load at %08x reads %08x (physical %08x): the word there is %08x\n",
                    first + (uint32_t)i * 4, address, physical, value);
        } else if (mmuProbe(cpu, address, ACCESS_READ, &physical)) {
            kprintf("[PPC]   the load at %08x reads %08x (physical %08x): a device, not memory\n",
                    first + (uint32_t)i * 4, address, physical);
        } else {
            kprintf("[PPC]   the load at %08x reads %08x: not mapped now\n", first + (uint32_t)i * 4, address);
        }
    }
}

}  // namespace

Gossamer* runningMachine()
{
    return __atomic_load_n(&services_ready, __ATOMIC_ACQUIRE) ? machine : nullptr;
}

uint32_t parseNumber(const char* text)
{
    uint32_t value = 0;
    while (*text >= '0' && *text <= '9') {
        value = value * 10 + (uint32_t)(*text - '0');
        text++;
    }
    return value;
}

bool textEqual(const char* a, const char* b)
{
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

bool optionIs(const char* key, const char* value)
{
    const char* option = psmac_option(key);
    return option != nullptr && textEqual(option, value);
}

}  // namespace Emu68::PPC

// Whether mac.cpu=ppc was asked for: every hook in Aurora68's files asks this first
int psmac_ppc_active(void)
{
    using namespace Emu68::PPC;

    if (active < 0) {
        const char* choice = psmac_option("mac.cpu");
        active = choice != nullptr && choice[0] == 'p';
    }
    return active;
}

// Core 1: the USB controller's start, which takes about a second, then every later enumeration
void psmac_ppc_core1(void)
{
    using namespace Emu68::PPC;

    while (!__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE)) {
        __asm__ volatile("yield");
    }
    psmac_usb_start();
    psmac_boot_mark("core 1: USB started");
    psmac_usb_core1();
}

// Core 2, one turn of its loop (psmac_bus.c sends the serial log between turns): the heartbeat
void psmac_ppc_core2(void)
{
    using namespace Emu68::PPC;

    static uint64_t next;
    static uint64_t last_count;
    static uint64_t last_idle;
    static uint32_t beats;
    seService();                    // in a compact Macintosh: its bus, its ADB devices, its screen (psmac_ppc_se.cpp)
    const uint64_t now = COUNTER();
    const uint64_t frequency = COUNTER_FREQUENCY();
    const uint64_t started = boot_started;
    if (!__atomic_load_n(&network_ready, __ATOMIC_ACQUIRE)) {
        if (started != 0 && card_window != nullptr && now - started > frequency * NETWORK_WAIT_SECONDS) {
            // The card's start has not come back (core 0 is in it): the log must still be reachable
            kprintf("[PPC] the start has been at the SD card for %u s: the network begins without waiting for it\n",
                    NETWORK_WAIT_SECONDS);
            __atomic_store_n(&network_ready, 1, __ATOMIC_RELEASE);
        }
        __asm__ volatile("yield");
        return;
    }
    if (now < next && next - now <= frequency * HEARTBEAT_SECONDS) {
        __asm__ volatile("yield");
        return;
    }
    if (next == 0) {
        next = now + frequency * HEARTBEAT_SECONDS;
        return;
    }
    next = now + frequency * HEARTBEAT_SECONDS;
    if (remoteWanted()) {
        networkReport();
    }
    if (!__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE)) {
        const char* why = park_reason;
        kprintf("[PPC] heartbeat: the Power Macintosh has not started (%s)\n",
                why != nullptr ? why : "still setting up");
        return;
    }
    const Cpu* cpu = &machine->cpu;
    const uint64_t count = cpu->insn_count;
    const uint64_t idle = pace.idle_ticks;
    const InputCounters* input = inputCounters();
    const StorageCounters* storage = storageCounters();
    kprintf("[PPC] heartbeat: %u million instructions (+%u thousand a second), PC %08x LR %08x MSR %08x%s | "
            "asleep %u %%, %u ms of machine time lost in all, machine time %u a microsecond\n",
            (uint32_t)(count / 1000000), (uint32_t)((count - last_count) / (HEARTBEAT_SECONDS * 1000)), cpu->pc,
            cpu->lr, cpu->msr, pace.stopped == 1 ? " (switched off)" : pace.stopped == 2 ? " (STOPPED)" : "",
            (uint32_t)((idle - last_idle) * 100 / (frequency * HEARTBEAT_SECONDS)),
            (uint32_t)(pace.lost_microseconds / 1000), machine->instructions_per_microsecond);
    kprintf("[PPC]   input: %u key transitions, %u mouse movements (sum %d, %d), %u button changes, %u dropped | "
            "disk: %u blocks read, %u written, %u errors | settings saved %u times\n",
            input->keys, input->mouse_events, input->mouse_x, input->mouse_y, input->button_changes, input->dropped,
            storage->disk_reads, storage->disk_writes, storage->disk_errors, storage->nvram_saves);
    if (cpu->jit != nullptr) {
        JitStats jit;
        jitGetStats(cpu, &jit);
        kprintf("[PPC]   translator: %u blocks translated, %u KiB of code in use, %u flushes, %u code pages written, "
                "%u thousand instructions through the interpreter, %u thousand dispatches\n",
                (uint32_t)jit.blocks_translated, (uint32_t)(jit.code_bytes_used / 1024), (uint32_t)jit.flushes,
                (uint32_t)jit.pages_invalidated, (uint32_t)((jit.fallback_instructions + jit.single_steps) / 1000),
                (uint32_t)(jit.block_entries / 1000));
        jitReportWrites(&machine->cpu);
    }
    static uint32_t last_pc;
    static uint32_t last_lr;
    static uint32_t stalled_beats;
    // Not while it mostly sleeps, nor in Mac OS 9's idle task, which waits at one address with MSR[POW]
    // (docs/ppc/07-macos9.md): with the translator the machine is ahead and asleep only about half the time there
    const bool busy = (idle - last_idle) * 2 < frequency * HEARTBEAT_SECONDS && (cpu->msr & MSR_POW) == 0;
    const uint32_t pc_now = cpu->pc;
    const bool near = pc_now - last_pc + 64 < 128;      // a loop is caught at any of its instructions
    if (near && cpu->lr == last_lr && count != last_count && busy && pace.stopped == 0) {
        if ((stalled_beats++ % 12) == 0) {
            stallReport(&machine->cpu, pc_now, last_lr);      // at once, then once a minute while it lasts
        }
    } else {
        stalled_beats = 0;
    }
    last_pc = pc_now;
    last_lr = cpu->lr;
    clockReport(now, pace.clock_jumps);
    displayReport();
    seReport(machine);
    last_count = count;
    last_idle = idle;
    psmac_usb_report();
    if ((beats++ % 6) == 0) {
        bt_pi_report();
        psmac_card_report();
    }
}

// Core 3: the services the Power Macintosh needs from the Pi, for ever. With remote=on the network and
// the remote control come first and do not wait for the Macintosh: they run from the moment the card has
// been looked at, and go on when the Macintosh cannot start or stops (docs/ppc/05-kernel.md section 13).
void psmac_ppc_core3(void)
{
    using namespace Emu68::PPC;

    const bool remote_wanted = remoteWanted();
    const bool early = remote_wanted || psmac_option("mac.remotefile") != nullptr;
    while (!__atomic_load_n(&services_ready, __ATOMIC_ACQUIRE) &&
           !(early && __atomic_load_n(&network_ready, __ATOMIC_ACQUIRE))) {
        __asm__ volatile("yield");
    }
    if (card_window != nullptr) {
        if (remote_wanted) {
            kprintf("[PPC] core 3: the network and the remote control (remote=on), before the Macintosh\n");
        }
        psmac_remote_init(card_window);     // Aurora68's: it stays off without remote=on and a token
    }
    bool machine_services = false;
    for (;;) {
        if (!machine_services && __atomic_load_n(&services_ready, __ATOMIC_ACQUIRE)) {
            machine_services = true;
            kprintf("[PPC] core 3: the SD card, Bluetooth, USB input and the HDMI picture\n");
            psmac_boot_mark("core 3: the service loop begins");
        }
        if (machine_services) {
            psmac_card_poll();          // the settings file's and the disk image's changes back to the card
            bt_pi_uart_pump();
        }
        if (remote_wanted) {
            // Aurora68's network turn: the status page, Bluetooth (bt_pi_poll), the wired port, the WiFi's
            // coroutine; then the Pi's power state
            alice_net_poll();
            bt_pi_uart_pump();
            psmac_power_poll();
        } else if (machine_services) {
            bt_pi_poll();               // Bluetooth keyboards and mice (it says so itself with bt=off)
        }
        bt_pi_uart_pump();
        if (machine_services) {
            psmac_usb_poll();           // the USB keyboard and mouse, a poll a millisecond
            bt_pi_uart_pump();
            displayService(machine);
        }
        psmac_remote_poll();            // the remote control: its IP stack, HTTP and input queue; one test when off
        __asm__ volatile("yield");
    }
}

// The remote control's /state (psmac_remote.c): the "mac" object, what the heartbeat says
uint32_t psmac_ppc_state_json(char* out, uint32_t capacity)
{
    using namespace Emu68::PPC;

    TextBuffer buffer = {out, 0, capacity};
    const Gossamer* running = runningMachine();
    if (running == nullptr) {
        const char* why = park_reason;
        kprintf_pc(bufferPut, &buffer, "{\"machine\": \"Power Macintosh G3\", \"state\": \"%s\", \"why\": \"%s\"}",
                   why != nullptr ? "cannot start" : "starting", why != nullptr ? why : "");
    } else {
        const Cpu* cpu = &running->cpu;
        const InputCounters* input = inputCounters();
        const StorageCounters* storage = storageCounters();
        // Mac OS's own word on where its pointer is (low memory); null before Mac OS
        char pointer[32] = "null";
        int32_t pointer_x = 0;
        int32_t pointer_y = 0;
        if (inputPointer(running, &pointer_x, &pointer_y)) {
            TextBuffer text = {pointer, 0, sizeof(pointer)};
            kprintf_pc(bufferPut, &text, "[%d, %d]", pointer_x, pointer_y);
            pointer[text.length] = 0;
        }
        kprintf_pc(bufferPut, &buffer,
                   "{\"machine\": \"Power Macintosh G3\", \"state\": \"%s\", \"ram_mb\": %u, \"pointer\": %s, "
                   "\"instructions_millions\": %u, \"instructions_per_microsecond\": %u, \"interpreter_kips\": %u, "
                   "\"pc\": \"0x%08x\", \"lr\": \"0x%08x\", \"msr\": \"0x%08x\", \"lost_ms\": %u,\n"
                   "    \"input\": {\"keys\": %u, \"mouse_events\": %u, \"button_changes\": %u, \"dropped\": %u}, "
                   "\"disk\": {\"blocks_read\": %u, \"blocks_written\": %u, \"errors\": %u}, \"settings_saved\": %u}",
                   pace.stopped == 1 ? "switched off" : pace.stopped == 2 ? "stopped" : "running", ram_megabytes,
                   pointer,
                   (uint32_t)(cpu->insn_count / 1000000), running->instructions_per_microsecond, pace.measured_kips,
                   cpu->pc, cpu->lr, cpu->msr, (uint32_t)(pace.lost_microseconds / 1000), input->keys,
                   input->mouse_events, input->button_changes, input->dropped, storage->disk_reads,
                   storage->disk_writes, storage->disk_errors, storage->nvram_saves);
    }
    out[buffer.length < capacity ? buffer.length : capacity - 1] = 0;
    return buffer.length;
}

// Whether the remote control's keys and clicks have somewhere to go, and how many still wait
int psmac_ppc_input_ready(void)
{
    using namespace Emu68::PPC;

    return runningMachine() != nullptr && pace.stopped == 0;
}

uint32_t psmac_ppc_input_backlog(void)
{
    using namespace Emu68::PPC;

    const Gossamer* running = runningMachine();
    return running != nullptr ? inputBacklog(running) : 0;
}

// Called before the 68k Macintosh is set up; returns 0 when mac.cpu=ppc was not asked for, and does
// not return when it was
int psmac_ppc_boot(void* image, uint32_t size)
{
    using namespace Emu68::PPC;

    if (!psmac_ppc_active()) {
        return 0;
    }
    boot_started = COUNTER();
    kprintf("[PPC] AuroraPPC: mac.cpu=ppc, a Power Macintosh G3 instead of the 68k Macintosh\n");
    psmac_counter_use_timer();      // waits and pacing from the system timer from here on (05-kernel section 15)
    psmac_splash_status("Starting the Power Macintosh G3...");
    if (optionIs("mac.board", "se")) {
        kprintf("[PPC] mac.board=se: the SE's keyboard, mouse, screen and SCSI bus are the kernel's "
                "(docs/ppc/06-se.md)\n");
    } else if (!optionIs("mac.board", "solo")) {
        kprintf("[PPC] mac.board is neither solo nor se: only the Pi alone and the Macintosh SE are supported\n");
    }
    makeCardWindow();

    // The testbed's host files are known once the service core has read the options (psmac_bus.c)
    if (optionIs("mac.semihost", "1")) {
        const uint64_t limit = COUNTER() + COUNTER_FREQUENCY() / 5;
        while (!psmac_sh_available() && COUNTER() < limit) {
            __asm__ volatile("yield");
        }
        psmac_mbox_net_open();          // mac.net=, mac.wifinet=: the testbed's Ethernet and its radio's air
    }
    // The container's firmware files are in the kernel's hands before core 3 starts the WiFi
    const uint8_t* rom_image = findRom((const uint8_t*)image, size);
    if (rom_image == nullptr) {
        kprintf("[PPC] the initramfs is %u bytes: neither a 4 MB Power Macintosh ROM nor a container with one\n", size);
        park("No Power Macintosh ROM (4 MB) in the container: the Macintosh cannot start");
    }
    serial_input = optionIs("bt", "off");
    const uintptr_t pool_before = sys_memory[0].mb_Size;
    storageOpen();      // before the memory is shared out: the card's cache comes from the same pool
    const uint32_t cache_taken_mb = (uint32_t)((pool_before - sys_memory[0].mb_Size) >> 20);
    if (!optionIs("mac.display", "off")) {
        // The HDMI monitor, as Aurora68 reads it: what config.txt and aurora68-display.txt ask for, the EDID,
        // the best mode a Pi 3 can send (docs/ppc/05-kernel.md section 16). The firmware's buffer is the mode.
        psmac_hdmi_early(image, size);
        psmac_hdmi_init(fb_width, fb_height);
        displaySetPanel(fb_width, fb_height);
    }
    // The card has been looked at, as in Aurora68 before its core 3 begins: the network and the remote
    // control start here, whatever becomes of the Macintosh below
    __atomic_store_n(&network_ready, 1, __ATOMIC_RELEASE);

    const char* vram_option = psmac_option("mac.vram");
    uint32_t vram_mb = vram_option != nullptr ? parseNumber(vram_option) : DEFAULT_VRAM_MB;
    if (optionIs("mac.display", "off")) {
        vram_mb = 0;
    } else if (vram_mb != 1 && vram_mb != 2 && vram_mb != 4 && vram_mb != 8) {
        vram_mb = DEFAULT_VRAM_MB;
    }
    // The display card of our own instead of the ATI: mac.display=card, and in an SE unless mac.display=ati
    // (docs/ppc/09-display-card.md)
    const bool use_card = optionIs("mac.display", "card") ||
                          (optionIs("mac.board", "se") && !optionIs("mac.display", "ati") &&
                           !optionIs("mac.display", "off"));
    // In an SE a second card for HDMI beside the SE's screen, unless mac.hdmi=log or mac.console=hdmi keep the
    // log there (or mac.display2=off)
    const bool second_card = use_card && optionIs("mac.board", "se") && !optionIs("mac.display2", "off") &&
                             !optionIs("mac.hdmi", "log") && !optionIs("mac.console", "hdmi");
    const uint32_t card_mb = use_card ? CARD_FRAME_MB * (second_card ? 2 : 1) : 0;
    if (use_card) {
        vram_mb = 0;
    }
    jitReserve();
    const uint32_t ram_mb = chooseRam(vram_mb + card_mb, cache_taken_mb);
    const uintptr_t ram_size = (uintptr_t)ram_mb << 20;
    const uintptr_t vram_size = (uintptr_t)vram_mb << 20;
    const uintptr_t card_size = (uintptr_t)card_mb << 20;
    const uintptr_t state_size = (sizeof(Gossamer) + 0xfff) & ~(uintptr_t)0xfff;
    const uintptr_t base = ram_mb != 0 ? carve(ram_size + ROM_SIZE + vram_size + state_size + card_size) : 0;
    if (base == 0) {
        park("Not enough memory on this Pi for a Power Macintosh");
    }
    uint8_t* const ram = (uint8_t*)(KERNEL_ALIAS + base);
    uint8_t* const rom = ram + ram_size;
    uint8_t* const vram = rom + ROM_SIZE;
    machine = (Gossamer*)(vram + vram_size);
    ram_megabytes = ram_mb;
    inputGuestRam(ram, (uint32_t)ram_size);
    memcpy(rom, rom_image, ROM_SIZE);
    memset(vram, 0, vram_size);

    const uint32_t checksum = ((uint32_t)rom[0] << 24) | ((uint32_t)rom[1] << 16) | ((uint32_t)rom[2] << 8) | rom[3];
    kprintf("[PPC] ROM %08x, RAM %u MiB at Pi %p: a Power Macintosh G3 with a PowerPC 750\n", checksum, ram_mb,
            (void*)base);

    GossamerHost host = {};
    host.log = hostLog;
    host.serial_out = serialOut;
    host.serial_in = serialIn;
    host.storage_load = storageLoad;
    host.storage_save = storageSave;
    host.time_of_day = storageTimeOfDay;
    host.power = powerRequest;
    host.unknown_access = unknownAccessLog;
    host.disk_blocks = diskBlocks;
    host.disk_read = diskRead;
    host.disk_write = diskWrite;
    host.disk_kind = diskKind;
    if (!gossamerInit(machine, &host, ram, (uint32_t)ram_size, rom)) {
        park("The Power Macintosh could not be set up with this much memory");
    }
    machine->cpu.trace_exception = onException;
    if (psmac_option("mac.hdlog") != nullptr) {
        gossamerLogDiskCommands(machine, true);     // every command the guest gives a drive, beside the blocks
    }
    gossamerAddKeyboard(machine);
    gossamerAddMouse(machine);
    if (use_card) {
        const uint32_t one = CARD_FRAME_MB << 20;
        attachCard(machine, 0, optionIs("mac.board", "se"), (uint8_t*)machine + state_size, one);
        if (second_card) {
            attachCard(machine, 1, false, (uint8_t*)machine + state_size + one, one);
        }
    } else if (vram_mb != 0 && !gossamerAttachDisplay(machine, vram, (uint32_t)vram_size)) {
        kprintf("[PPC] display: the machine did not take %u MiB of video RAM; no display\n", vram_mb);
    } else if (vram_mb == 0) {
        kprintf("[PPC] display: none (mac.display=off): Open Firmware's console is the serial port\n");
    }

    seScreenInit(machine);
    if (optionIs("mac.board", "se")) {
        seScsiAttach(machine);          // the SE's SCSI bus behind the machine's SCSI cell (psmac_ppc_scsi.cpp)
    }

    if (jit_reserved) {
        JitOptions options = {};
        options.check = optionIs("mac.jit", "check");
        options.watch_stores = optionIs("mac.jitwatch", "on");     // as before 5 December: every store watched
        if (jitAttach(&machine->cpu, &jit_host, &options)) {
            kprintf("[PPC] mac.jit=%s: the translator runs the PowerPC (%u MiB of code at %p, docs/ppc/08-speed.md)\n",
                    options.check ? "check" : "on", (uint32_t)(jit_host.code_bytes >> 20), (void*)jit_host.code);
        } else {
            kprintf("[PPC] mac.jit: the translator did not start; the interpreter runs alone\n");
        }
    }
    const uint32_t ips = chooseSpeed();
    memset(ram, 0, ram_size);           // the measurement ran the ROM's first instructions over it
    jitFlush(&machine->cpu);            // and the translator's code of them goes with it
    of_pending = storageApplyOpenFirmware(machine) < 0;
    if (of_pending) {
        kprintf("[PPC] mac.of: the NVRAM is empty; Open Firmware writes its defaults first, then the settings go in\n");
    }
    startMachine(ips);
    psmac_boot_mark("the Power Macintosh's first instruction");
    __atomic_store_n(&services_ready, 1, __ATOMIC_RELEASE);
    run();
}
