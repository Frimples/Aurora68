/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// What the parts of the kernel's Power Macintosh host share (psmac_ppc*.cpp): the kernel functions they
// call, the entry points the C side calls, and each part's interface. docs/ppc/05-kernel.md.
// Include support.h before this file; never <string.h> or emu68/ppc/memory.hpp (they clash with it).

#pragma once

#include <stdint.h>
#include <stddef.h>

#include "emu68/ppc/cpu.hpp"
#include "emu68/ppc/gossamer.hpp"

extern "C" {

// ---- Aurora68's kernel, as far as this host uses it ----

int memcmp(const void* a, const void* b, size_t size);

const char* psmac_option(const char* key);
const char* psmac_option_nth(const char* key, int nth);
void psmac_boot_mark(const char* format, ...);
void psmac_splash_status(const char* format, ...);
void psmac_splash_alert(int kind, const char* format, ...);

// Host files through QEMU's semihosting (mac.semihost=1): modes are fopen's, 1 "rb", 3 "r+b", 5 "wb"
int64_t psmac_sh_open(const char* name, uint64_t mode);
int psmac_sh_read(int64_t fd, void* buffer, uint64_t length);
int psmac_sh_write(int64_t fd, const void* buffer, uint64_t length);
int64_t psmac_sh_seek(int64_t fd, uint64_t position);
int64_t psmac_sh_flen(int64_t fd);
int psmac_sh_available(void);

// The HDMI monitor (psmac_hdmi.c, docs/10 "PiDisplay"): the card's config.txt and aurora68-display.txt, then
// the monitor's EDID judged against a Pi 3's HDMI, logged as [PSMAC:EDID] lines
void psmac_hdmi_early(const void* initramfs, uint32_t length);
void psmac_hdmi_init(uint32_t width, uint32_t height);
extern uint32_t fb_width;           // the firmware's frame buffer at the start: the HDMI mode
extern uint32_t fb_height;

// The SD card (psmac_card.c): a root file served in place, and its blocks
int psmac_card_ppc_file(const char* name, int writable, uint32_t* size, char* found, uint32_t found_max);
int psmac_card_img_io(int handle, int write, uint32_t block, uint32_t count, void* buffer, int wait);
void psmac_card_poll(void);
void psmac_card_report(void);
void psmac_card_flush_soon(const char* why);

// USB (psmac_usb.c) and Bluetooth (alice/bt/bt_pi.c, alice_net.c)
void psmac_usb_start(void);
[[noreturn]] void psmac_usb_core1(void);
void psmac_usb_poll(void);
void psmac_usb_report(void);
void bt_pi_poll(void);
void bt_pi_uart_pump(void);
void bt_pi_report(void);
void alice_net_attach(void* base);
int alice_fw_preload(const char* name, const uint8_t* data, uint32_t length);

// The network and the remote control (alice_net.c, alice_status.c, psmac_power.c, psmac_mbox.c, psmac_bus.c,
// psmac_remote.c, psmac_ip.c): Aurora68's, served to a card window that no Macintosh maps
void alice_net_poll(void);
void alice_net_report(void);
void alice_status_attach(void* page);
void psmac_power_poll(void);
void psmac_mbox_net_open(void);
void psmac_log_attach(uint8_t* window);
void psmac_remote_init(uint8_t* window);
void psmac_remote_poll(void);
void psmac_ip_report(void);
int psmac_ip_address(uint8_t address[4]);

// The VideoCore frame buffer (support_rpi.c, psmac_display.c)
uint32_t psmac_vc_setup(uint32_t width, uint32_t height, uint32_t depth, void** frame, uint32_t* pitch);
void psmac_display_recovery(void);
int psmac_display_vc(uint8_t** frame, uint32_t* pitch, uint32_t* width, uint32_t* height, int* depth, int* swap);
extern uint32_t psmac_vc_pixel_order;

// ---- This host's entry points for the C side ----

int psmac_ppc_active(void);
int psmac_ppc_boot(void* image, uint32_t size);
void psmac_ppc_core1(void);
void psmac_ppc_core2(void);
void psmac_ppc_core3(void);
void psmac_ppc_input(uint32_t type, int32_t a, int32_t b, int32_t c);

// For the remote control (psmac_remote.c): the picture, the state, and whether events can be taken
int psmac_ppc_shot(uint32_t* width, uint32_t* height, uint32_t* depth, int want_hdmi, int keep);
void psmac_ppc_shot_row(uint32_t y, uint8_t* rgb, uint32_t max_width);
uint32_t psmac_ppc_state_json(char* out, uint32_t capacity);
int psmac_ppc_input_ready(void);
uint32_t psmac_ppc_input_backlog(void);

}  // extern "C"

extern "C" uint64_t psmac_counter(void);
extern "C" void psmac_counter_use_timer(void);

namespace Emu68::PPC {

constexpr uint64_t KERNEL_ALIAS = 0xffffff9000000000ull;    // where the kernel sees physical memory
constexpr uint64_t PERIPHERALS = 0xffffffe800000000ull;     // the peripherals' kernel mapping (psmac.h)

// The kernel's reset-proof clock (psmac_boot.c), in the generic counter's ticks
static inline uint64_t COUNTER()
{
    return psmac_counter();
}

static inline uint64_t COUNTER_FREQUENCY()
{
    uint64_t value;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(value));
    return value;
}

// Small helpers (psmac_ppc.cpp)
// The machine once its services run, for the cores that only look at it; nullptr before
Gossamer* runningMachine();
uint32_t parseNumber(const char* text);
bool optionIs(const char* key, const char* value);
bool textEqual(const char* a, const char* b);

// ---- Input: psmac_ppc_input.cpp ----

struct InputCounters {
    uint32_t keys;                    // key transitions given to the ADB keyboard
    uint32_t mouse_events;
    int32_t mouse_x;                  // the sums of the movements given to the ADB mouse
    int32_t mouse_y;
    uint32_t button_changes;
    uint32_t dropped;                 // events that found the ring full
};

// On the core that runs the machine, between runs: the waiting events into the ADB keyboard and mouse
void inputDrain(Gossamer* machine);
// The Macintosh's memory, where Mac OS keeps the pointer's place (the remote control's clicks look there)
void inputGuestRam(const uint8_t* ram, uint32_t size);
// Where Mac OS has the pointer; false when low memory holds no point of the screen
bool inputPointer(const Gossamer* machine, int32_t* x, int32_t* y);
// Events waiting in the ring, and a pointer still on its way to where the remote control asked for it
uint32_t inputBacklog(const Gossamer* machine);
const InputCounters* inputCounters();

// ---- Storage: psmac_ppc_storage.cpp ----

struct StorageCounters {
    uint32_t disk_reads;              // blocks
    uint32_t disk_writes;
    uint32_t disk_errors;
    uint32_t nvram_saves;
};

// Before gossamerInit(): finds the NVRAM file and the disk image (the card, or host files in the testbed)
void storageOpen();
// The machine's callbacks
bool storageLoad(void* opaque, StorageKind kind, uint8_t* data, uint32_t size);
void storageSave(void* opaque, StorageKind kind, const uint8_t* data, uint32_t size);
uint32_t storageTimeOfDay(void* opaque);
uint32_t diskBlocks(void* opaque, int disk);
DiskKind diskKind(void* opaque, int disk);
bool diskRead(void* opaque, int disk, uint32_t block, uint32_t count, uint8_t* data);
bool diskWrite(void* opaque, int disk, uint32_t block, uint32_t count, const uint8_t* data);
// While true nothing is kept (the speed measurement runs the ROM's first instructions twice)
void storageHold(bool hold);
// Between runs: what changed goes to its file once it has been quiet for a second. `now` when true skips the wait.
void storagePoll(Gossamer* machine, bool now);
// mac.of=NAME=VALUE: 1 when the variables were set, 0 when none were given, -1 when the NVRAM has no Open
// Firmware configuration yet
int storageApplyOpenFirmware(Gossamer* machine);
const StorageCounters* storageCounters();

// ---- The HDMI picture: psmac_ppc_display.cpp ----

// On the core that runs the machine, between runs: notes that the guest changed its picture
void displayTick(Gossamer* machine);
// On a service core, every turn: a band of the picture into the VideoCore's frame buffer
void displayService(const Gossamer* machine);
void displayReport();
// The HDMI mode's size, before any buffer of the guest's is made: the picture keeps its shape on it
void displaySetPanel(uint32_t width, uint32_t height);

// ---- The Macintosh SE around the Pi (mac.board=se): psmac_ppc_se.cpp, psmac_ppc_se_screen.cpp ----

// Events the SE's own ADB keyboard and mouse put into the input ring beside alice_psmac.h's
constexpr uint32_t EVENT_ADB_KEY = 0x100;       // a: ADB key code, b: 1 down, 0 up
constexpr uint32_t EVENT_ADB_MOUSE = 0x101;     // a, b: movement, c: 1 while the button is down

// True when the kernel is in a compact Macintosh's processor socket and drives its board itself
bool seBoardActive();
// On the bus core (core 2), every turn of its loop: the SE's ADB bus, the PowerPC core's bus requests,
// the screen's rows
void seService();
void seReport(const Gossamer* machine);

// Before the machine's first instruction: mac.sescreen=, and the monitor the Macintosh is told it has
void seScreenInit(Gossamer* machine);
// At every start of the machine, and between runs on its core: which monitor it is told it has
void seScreenStart(Gossamer* machine);
void seScreenTick(Gossamer* machine);
bool seScreenActive();
// On the display's service core: each row of a frame as gossamerDisplayRow gave it, then the frame's end
void seScreenRow(const DisplayMode* mode, uint32_t y, const uint32_t* pixels);
void seScreenFrame(const Gossamer* machine, const DisplayMode* mode);
void seScreenReport();

// The SE's SCSI bus as the machine's (psmac_ppc_scsi.cpp): the look at the bus on the bus core at the
// board's start, and the back end for the machine's SCSI cell before its first instruction
void seScsiProbe();
void seScsiAttach(Gossamer* machine);
void seScsiReport(const Gossamer* machine);

}  // namespace Emu68::PPC
