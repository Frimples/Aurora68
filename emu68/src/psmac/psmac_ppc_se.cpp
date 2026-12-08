/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The Macintosh SE around the Pi, with mac.cpu=ppc mac.board=se. Under the IIci ROM Aurora68 lets the ROM
// drive the SE's chips and only moves its accesses to the SE's addresses (psmac_board_se.c); a Power
// Macintosh G3's ROM knows a Cuda, an ATI Rage and a MESH, none of which an SE has, so here the kernel
// drives the SE's chips itself and shows the results through the emulated machine:
//   - the bus: Aurora68's transport and its bus core (core 2) unchanged; at the start the SE's VIA is
//     set up as an SE's ROM would leave it and the bus is proved (the VIA's timer, the SE's memory);
//   - ADB: the kernel is the host on the SE's bus through the transceiver on the VIA (the state on port
//     B bits 4-5, the transceiver's line on bit 3, the shift register and its interrupt flag), and what
//     the SE's keyboard and mouse say becomes events in the Power Macintosh's input ring, beside the
//     USB and Bluetooth ones (psmac_ppc_input.cpp);
//   - the screen: psmac_ppc_se_screen.cpp makes the 512 by 342 picture, Aurora68's row feeder
//     (psmac_se_service) sends it from this core.
// Every bus cycle is made on core 2. docs/ppc/06-se.md is the record.

#include <stdint.h>

#include "support.h"

#include "psmac_ppc.hpp"

extern "C" {
extern int psmac_board_se;
extern int psmac_board_solo;
extern int psmac_board_plus;
uint32_t psmac_wire_read(uint32_t addr, int size);
void psmac_wire_write(uint32_t addr, int size, uint32_t data, int posted);
void psmac_serve_waiting(void);
void psmac_bridge_flush(void);
void psmac_se_service(void);
uint32_t psmac_se_fb_base(void);
uint32_t psmac_se_ram_bytes(void);
void ps_pulse_reset(void);
}

namespace Emu68::PPC {

namespace {

// The SE's VIA: sixteen registers, 512 bytes apart, on the even bytes
constexpr uint32_t VIA_BASE = 0xEFE1FE;
constexpr uint32_t VIA_PORT_B = 0;
constexpr uint32_t VIA_DIRECTION_B = 2;
constexpr uint32_t VIA_DIRECTION_A = 3;
constexpr uint32_t VIA_T2_LOW = 8;
constexpr uint32_t VIA_T2_HIGH = 9;
constexpr uint32_t VIA_SHIFT = 10;
constexpr uint32_t VIA_AUX_CONTROL = 11;
constexpr uint32_t VIA_PERIPHERAL_CONTROL = 12;
constexpr uint32_t VIA_INTERRUPT_FLAGS = 13;
constexpr uint32_t VIA_INTERRUPT_ENABLE = 14;
constexpr uint32_t VIA_PORT_A = 15;             // without handshake

constexpr uint8_t FLAG_SHIFT = 0x04;
constexpr uint8_t FLAG_T2 = 0x20;
constexpr uint8_t SHIFT_IN_EXTERNAL = 0x0C;     // ACR: the transceiver clocks a byte in
constexpr uint8_t SHIFT_OUT_EXTERNAL = 0x1C;    // and out

// Port B on an SE: 7 sound off, 6 the SCSI interrupt masked, 5-4 the ADB state, 3 the transceiver's
// line (an input, low when asserted), 2 the clock chip's enable (high: not selected), 1 its clock, 0 its
// data. Port A: 6 the main screen buffer, 5 the floppy's head select, 4 its drive select, 3 the main
// sound buffer, 2-0 the volume.
constexpr uint8_t PORT_B_REST = 0xC4;
constexpr uint8_t PORT_B_OUTPUTS = 0xF6;
constexpr uint8_t PORT_B_ADB_LINE = 0x08;
constexpr uint8_t PORT_A_REST = 0x48;
constexpr uint8_t PORT_A_OUTPUTS = 0x7F;
constexpr uint8_t ADB_STATE_COMMAND = 0x00;
constexpr uint8_t ADB_STATE_EVEN = 0x10;
constexpr uint8_t ADB_STATE_ODD = 0x20;
constexpr uint8_t ADB_STATE_IDLE = 0x30;

constexpr uint8_t ADB_SEND_RESET = 0x00;
constexpr uint8_t ADB_KEYBOARD_ADDRESS = 2;     // the default addresses, which every device has after a reset
constexpr uint8_t ADB_MOUSE_ADDRESS = 3;
constexpr int ADB_MAX_BYTES = 8;

// Times, in microseconds
constexpr uint32_t ADB_STEP_BUSY = 100;         // between two looks at the VIA during a transfer
constexpr uint32_t ADB_STEP_IDLE = 1000;        // and while the bus is idle
constexpr uint32_t ADB_TRANSFER_TIMEOUT = 50000;
constexpr uint32_t ADB_RESET_SETTLE = 20000;    // after SendReset, before the first Talk
constexpr uint32_t ADB_MIN_POLL = 8000;         // two Talks of the kernel's own are at least this far apart
constexpr uint32_t ADB_POLL = 11000;            // Talk register 0 of the device that last had data: a Mac's pace
constexpr uint32_t ADB_QUIET_POLL = 50000;      // after a transfer the transceiver did not finish
constexpr uint32_t ADB_PROBE_PERIOD = 2000000;  // a device that did not answer at the start is asked again

enum AdbPhase {
    PHASE_OFF,
    PHASE_SETTLE,                   // SendReset has gone out
    PHASE_IDLE,                     // state 3: the transceiver repeats the last Talk by itself
    PHASE_COMMAND,                  // the command byte is going out
    PHASE_DATA,                     // the answer's bytes are coming in
};

enum AdbPurpose {
    PURPOSE_NONE,
    PURPOSE_RESET,
    PURPOSE_PROBE,                  // Talk register 3: who is there
    PURPOSE_POLL,                   // Talk register 0
};

struct AdbHost {
    AdbPhase phase;
    AdbPurpose purpose;
    uint8_t command;                // the command in hand
    uint8_t last_talk;              // the Talk the transceiver repeats while idle
    uint8_t data[ADB_MAX_BYTES];
    int count;                      // bytes taken
    int interrupts;                 // shift register interrupts of the data phase
    bool no_answer;                 // the line was low at the first byte
    bool service_request;           // and at the second: another device wants to be asked
    uint64_t next_step;
    uint64_t deadline;
    uint64_t last_poll;
    uint64_t next_probe;
    int probe_address;              // the start's Talk register 3 round: 1 to 15, then 16
    bool present[16];
    uint8_t handler[16];
    uint8_t current;                // the device that last answered a poll with data: asked every ADB_POLL
    bool wanted;                    // a device asked for service and has not been asked yet
    bool mouse_button;
    bool power_key;
};

struct SeCounters {
    uint32_t transfers;
    uint32_t answers;
    uint32_t autopolls;             // bytes the transceiver brought by itself
    uint32_t service_requests;
    uint32_t timeouts;
    uint32_t preempted;             // commands the transceiver did not send because it had data
    uint32_t keys;
    uint32_t mouse_reports;
    int32_t mouse_x;
    int32_t mouse_y;
};

bool board_started;
bool board_good;
AdbHost adb;
SeCounters counters;
uint32_t trace_left;                // mac.adbtrace=N: the first N transfers in the log

uint64_t ticks(uint32_t microseconds)
{
    return COUNTER_FREQUENCY() * microseconds / 1000000;
}

uint8_t viaRead(uint32_t reg)
{
    return (uint8_t)psmac_wire_read(VIA_BASE + (reg << 9), 1);
}

void viaWrite(uint32_t reg, uint8_t value)
{
    psmac_wire_write(VIA_BASE + (reg << 9), 1, value, 0);
}

void adbState(uint8_t state)
{
    viaWrite(VIA_PORT_B, (uint8_t)(PORT_B_REST | state));
}

// ---- The start: the VIA as an SE's ROM leaves it, and the proof that bus cycles work ----

bool proveVia()
{
    viaWrite(VIA_DIRECTION_B, 0x5A);
    const uint8_t first = viaRead(VIA_DIRECTION_B);
    viaWrite(VIA_DIRECTION_B, 0);
    const uint8_t second = viaRead(VIA_DIRECTION_B);
    // Timer 2 counts the 68000's E clock (783.36 kHz) down once and sets its flag: 1000 counts are 1.28 ms
    viaWrite(VIA_INTERRUPT_ENABLE, 0x7F);
    viaWrite(VIA_T2_LOW, 0xE8);
    viaWrite(VIA_T2_HIGH, 0x03);
    const uint64_t start = COUNTER();
    const bool clear_at_once = (viaRead(VIA_INTERRUPT_FLAGS) & FLAG_T2) == 0;
    uint32_t reads = 1;
    bool fired = false;
    while (COUNTER() - start < ticks(100000)) {
        reads++;
        if (viaRead(VIA_INTERRUPT_FLAGS) & FLAG_T2) {
            fired = true;
            break;
        }
    }
    const uint32_t elapsed = (uint32_t)((COUNTER() - start) * 1000000 / COUNTER_FREQUENCY());
    const bool good = first == 0x5A && second == 0 && fired;
    kprintf("[PPC:SE] bus: the SE's VIA at $EFE1FE: its direction register B read back %02x after 5A and %02x after "
            "00; timer 2, loaded with 1000 counts of the E clock (1.28 ms), was %s at first and %s after %u us and "
            "%u reads: %s\n", first, second, clear_at_once ? "not yet out" : "ALREADY OUT",
            fired ? "ran out" : "DID NOT RUN OUT", elapsed, reads,
            good ? "the VIA answers" : "THE VIA DOES NOT ANSWER");
    return good;
}

bool proveRam()
{
    // Sixteen words in the SE's memory below its screen, at addresses that differ in many lines, each
    // written with a word of its own and all read back afterwards; then a long, which the wire splits
    const uint32_t limit = psmac_se_fb_base() - 0x1000;
    uint32_t bad = 0;
    uint32_t first_bad = 0;
    uint32_t first_got = 0;
    for (uint32_t i = 0; i < 16; i++) {
        const uint32_t address = (0x012344 + i * 0x02468A) % limit & ~1u;
        psmac_wire_write(address, 2, 0xA5C3 ^ (i * 0x1111), 0);
    }
    for (uint32_t i = 0; i < 16; i++) {
        const uint32_t address = (0x012344 + i * 0x02468A) % limit & ~1u;
        const uint32_t got = psmac_wire_read(address, 2) & 0xFFFF;
        if (got != (0xA5C3 ^ (i * 0x1111)) && bad++ == 0) {
            first_bad = address;
            first_got = got;
        }
        psmac_wire_write(address, 2, 0, 0);
    }
    psmac_wire_write(0x020000, 4, 0x12345678, 0);
    const uint32_t whole = psmac_wire_read(0x020000, 4);
    const uint32_t high_byte = psmac_wire_read(0x020000, 1) & 0xFF;
    const uint32_t low_byte = psmac_wire_read(0x020003, 1) & 0xFF;
    psmac_wire_write(0x020000, 4, 0, 0);
    const bool good = bad == 0 && whole == 0x12345678 && high_byte == 0x12 && low_byte == 0x78;
    if (bad != 0) {
        kprintf("[PPC:SE] bus: the SE's memory: %u of 16 words read back wrong, the first at $%06x (%04x)\n", bad,
                first_bad, first_got);
    }
    kprintf("[PPC:SE] bus: the SE's memory (%u KB, the screen at $%06x): 16 words at addresses up to $%06x %s; the "
            "long 12345678 at $020000 read back %08x, its first byte %02x and its last %02x: %s\n",
            psmac_se_ram_bytes() >> 10, psmac_se_fb_base(), (0x012344 + 15 * 0x02468A) % limit & ~1u,
            bad == 0 ? "read back as written" : "DID NOT read back as written", whole, high_byte, low_byte,
            good ? "the memory answers" : "THE MEMORY DOES NOT ANSWER");
    return good;
}

void adbBegin(uint8_t command, AdbPurpose purpose);

void boardStart()
{
    board_started = true;
    if (psmac_board_plus) {
        kprintf("[PPC:SE] mac.board=plus and its relatives are not driven with mac.cpu=ppc yet (no ADB there: the "
                "keyboard and mouse are another protocol); the board is left alone\n");
        return;
    }
    // The SE's reset line, so that its VIA and its SCSI chip start from their reset state, then one access
    // to the ROM's space: the SE starts with its ROM at 0 and that access puts its memory back there
    ps_pulse_reset();
    (void)psmac_wire_read(0x400000, 2);
    const bool via_good = proveVia();
    const bool ram_good = proveRam();
    board_good = via_good && ram_good;

    // The VIA as an SE's own ROM leaves it, with the speaker off and no interrupt enabled: the kernel
    // reads the flags itself
    viaWrite(VIA_INTERRUPT_ENABLE, 0x7F);
    viaWrite(VIA_PERIPHERAL_CONTROL, 0x00);
    viaWrite(VIA_AUX_CONTROL, SHIFT_IN_EXTERNAL);
    viaWrite(VIA_PORT_A, PORT_A_REST);
    viaWrite(VIA_DIRECTION_A, PORT_A_OUTPUTS);
    viaWrite(VIA_PORT_B, PORT_B_REST | ADB_STATE_IDLE);
    viaWrite(VIA_DIRECTION_B, PORT_B_OUTPUTS);
    (void)viaRead(VIA_SHIFT);
    kprintf("[PPC:SE] the SE's board is the kernel's: main screen buffer shown (port A %02x), speaker off, SCSI "
            "interrupt masked, ADB idle (port B %02x, now read as %02x), no VIA interrupt enabled%s\n", PORT_A_REST,
            PORT_B_REST | ADB_STATE_IDLE, viaRead(VIA_PORT_B),
            board_good ? "" : " | THE BUS TEST FAILED: the keyboard, mouse and screen of the SE cannot be relied on");

    seScsiProbe();

    const char* option = psmac_option("mac.adbtrace");
    trace_left = option != nullptr ? parseNumber(option) : 0;
    if (optionIs("mac.seadb", "off")) {
        kprintf("[PPC:SE] ADB: mac.seadb=off, the SE's keyboard and mouse are not asked\n");
        return;
    }
    adb.probe_address = 1;
    adbBegin(ADB_SEND_RESET, PURPOSE_RESET);
}

// ---- The ADB host ----

void post(uint32_t type, int32_t a, int32_t b, int32_t c)
{
    psmac_ppc_input(type, a, b, c);
}

// A keyboard's register 0: two key transitions, bit 7 set for a key let go, FF for none. The power key
// is 7F in both bytes when pressed and FF in both when let go.
void keyboardData()
{
    const uint8_t first = adb.data[0];
    const uint8_t second = adb.data[1];
    if (first == 0x7F && second == 0x7F) {
        adb.power_key = true;
        counters.keys++;
        post(EVENT_ADB_KEY, 0x7F, 1, 0);
        return;
    }
    if (first == 0xFF && second == 0xFF) {
        if (adb.power_key) {
            adb.power_key = false;
            counters.keys++;
            post(EVENT_ADB_KEY, 0x7F, 0, 0);
        }
        return;
    }
    for (int i = 0; i < 2; i++) {
        const uint8_t code = adb.data[i];
        if (code != 0xFF && (code & 0x7F) != 0x7F) {
            counters.keys++;
            post(EVENT_ADB_KEY, code & 0x7F, (code & 0x80) ? 0 : 1, 0);
        }
    }
}

// A mouse's register 0: bit 7 of the first byte is the button (0 while down), then seven bits of
// vertical movement; the second byte has the horizontal movement
void mouseData()
{
    const int32_t delta_y = (int32_t)((adb.data[0] & 0x7F) ^ 0x40) - 0x40;
    const int32_t delta_x = (int32_t)((adb.data[1] & 0x7F) ^ 0x40) - 0x40;
    const bool button = (adb.data[0] & 0x80) == 0;
    if (delta_x == 0 && delta_y == 0 && button == adb.mouse_button) {
        return;
    }
    adb.mouse_button = button;
    counters.mouse_reports++;
    counters.mouse_x += delta_x;
    counters.mouse_y += delta_y;
    post(EVENT_ADB_MOUSE, delta_x, delta_y, button ? 1 : 0);
}

void adbBegin(uint8_t command, AdbPurpose purpose)
{
    adb.command = command;
    adb.purpose = purpose;
    adb.count = 0;
    adb.interrupts = 0;
    adb.no_answer = false;
    adb.service_request = false;
    viaWrite(VIA_AUX_CONTROL, SHIFT_OUT_EXTERNAL);
    viaWrite(VIA_SHIFT, command);
    adbState(ADB_STATE_COMMAND);
    adb.phase = PHASE_COMMAND;
    const uint64_t now = COUNTER();
    adb.deadline = now + ticks(ADB_TRANSFER_TIMEOUT);
    adb.next_step = now + ticks(ADB_STEP_BUSY);
    counters.transfers++;
}

// The answer's bytes: state 1 and 2 in turn, a shift register interrupt for each
void adbBeginData()
{
    adb.count = 0;
    adb.interrupts = 0;
    adb.no_answer = false;
    adb.service_request = false;
    viaWrite(VIA_AUX_CONTROL, SHIFT_IN_EXTERNAL);
    (void)viaRead(VIA_SHIFT);
    adbState(ADB_STATE_EVEN);
    adb.phase = PHASE_DATA;
    const uint64_t now = COUNTER();
    adb.deadline = now + ticks(ADB_TRANSFER_TIMEOUT);
    adb.next_step = now + ticks(ADB_STEP_BUSY);
}

void adbIdle()
{
    adbState(ADB_STATE_IDLE);
    adb.phase = PHASE_IDLE;
    adb.next_step = COUNTER() + ticks(ADB_STEP_IDLE);
}

void adbTrace(const char* what)
{
    if (trace_left == 0) {
        return;
    }
    trace_left--;
    kprintf("[PPC:SE] ADB %s: command %02x, %d bytes %02x %02x %02x %02x%s%s\n", what, adb.command,
            adb.no_answer ? 0 : adb.count, adb.data[0], adb.data[1], adb.data[2], adb.data[3],
            adb.no_answer ? ", nobody answered" : "", adb.service_request ? ", service request" : "");
}

// What the next command is, once the bus is free: the start's round of Talk register 3, then Talk
// register 0 of the device that last had data, or of the other one after a service request. -1: nothing now.
int adbNextCommand(bool wanted)
{
    const uint64_t now = COUNTER();
    if (adb.probe_address < 16) {
        adb.purpose = PURPOSE_PROBE;
        return (adb.probe_address << 4) | 0x0F;
    }
    // A request for service is remembered until it can be met: no two Talks closer than ADB_MIN_POLL, about
    // the pace of a Macintosh's own polling (MAME's transceiver shows a request after every Talk nobody
    // answers, and would be asked without a pause otherwise)
    adb.wanted = adb.wanted || wanted;
    if (now - adb.last_poll < ticks(adb.wanted ? ADB_MIN_POLL : ADB_POLL)) {
        return -1;
    }
    const bool asked = adb.wanted;
    adb.wanted = false;
    if (now >= adb.next_probe && (!adb.present[ADB_KEYBOARD_ADDRESS] || !adb.present[ADB_MOUSE_ADDRESS])) {
        // A device that was not there at the start (plugged in since, or slow to wake): asked again
        adb.next_probe = now + ticks(ADB_PROBE_PERIOD);
        adb.purpose = PURPOSE_PROBE;
        return ((adb.present[ADB_KEYBOARD_ADDRESS] ? ADB_MOUSE_ADDRESS : ADB_KEYBOARD_ADDRESS) << 4) | 0x0F;
    }
    adb.last_poll = now;
    // As a Macintosh's ADB Manager does: the device that last had data is asked every 11 ms, whether it had
    // data the last time or not (a mouse moved slowly has none in many of them); the other one only when a
    // service request says it has something, and never when it is not there
    if (adb.current == 0 || !adb.present[adb.current]) {
        adb.current = adb.present[ADB_MOUSE_ADDRESS] || !adb.present[ADB_KEYBOARD_ADDRESS] ? ADB_MOUSE_ADDRESS
                                                                                           : ADB_KEYBOARD_ADDRESS;
    }
    uint8_t address = adb.current;
    const uint8_t other = address == ADB_MOUSE_ADDRESS ? ADB_KEYBOARD_ADDRESS : ADB_MOUSE_ADDRESS;
    if (asked && adb.present[other]) {
        address = other;
    }
    adb.purpose = PURPOSE_POLL;
    return (address << 4) | 0x0C;
}

// A transfer is over: `adb.command` is the Talk the bytes answer
void adbDone()
{
    const uint8_t address = adb.command >> 4;
    const bool talk = (adb.command & 0x0C) == 0x0C;
    const uint8_t reg = adb.command & 3;
    const bool answered = talk && !adb.no_answer && adb.count >= 2;
    if (answered) {
        counters.answers++;
    }
    if (adb.service_request) {
        counters.service_requests++;
    }
    adbTrace(adb.purpose == PURPOSE_PROBE ? "probe" : adb.purpose == PURPOSE_POLL ? "poll" : "from the transceiver");
    if (talk && reg == 3) {
        if (answered && !adb.present[address]) {
            adb.present[address] = true;
            adb.handler[address] = adb.data[1];
            kprintf("[PPC:SE] ADB: a device at address %u, handler %02x (register 3: %02x %02x)%s\n", address,
                    adb.data[1], adb.data[0], adb.data[1],
                    address == ADB_KEYBOARD_ADDRESS ? ": the keyboard"
                    : address == ADB_MOUSE_ADDRESS ? ": the mouse" : ": not a keyboard or a mouse, not asked further");
        }
        if (adb.probe_address < 16 && ++adb.probe_address == 16) {
            kprintf("[PPC:SE] ADB: the bus has been asked round (Talk register 3 of addresses 1 to 15): %s, %s; "
                    "register 0 of addresses 2 and 3 is asked from now on\n",
                    adb.present[ADB_KEYBOARD_ADDRESS] ? "a keyboard at 2" : "no keyboard at 2",
                    adb.present[ADB_MOUSE_ADDRESS] ? "a mouse at 3" : "no mouse at 3");
            adb.next_probe = COUNTER() + ticks(ADB_PROBE_PERIOD);
        }
    } else if (answered && reg == 0 && address == ADB_KEYBOARD_ADDRESS) {
        keyboardData();
    } else if (answered && reg == 0 && address == ADB_MOUSE_ADDRESS) {
        mouseData();
    }
    if (answered && reg == 0 && (address == ADB_KEYBOARD_ADDRESS || address == ADB_MOUSE_ADDRESS)) {
        adb.current = address;
    }
    if (talk) {
        adb.last_talk = adb.command;
    }
    // Another device asked for service, or the round is not over: the next command at once
    const int next = adbNextCommand(adb.service_request);
    if (next >= 0) {
        adbBegin((uint8_t)next, adb.purpose);
    } else {
        adbIdle();
    }
}

// One look at the bus; a few bus cycles at most
void adbStep()
{
    const uint64_t now = COUNTER();
    if (adb.phase == PHASE_OFF || now < adb.next_step) {
        return;
    }
    if (adb.phase == PHASE_SETTLE) {
        adbBegin((uint8_t)adbNextCommand(true), adb.purpose);
        return;
    }
    const bool flagged = (viaRead(VIA_INTERRUPT_FLAGS) & FLAG_SHIFT) != 0;
    if (adb.phase == PHASE_IDLE) {
        if (flagged) {
            // The transceiver has clocked a byte in by itself: its repeat of the last Talk was answered, or
            // a device asks for service. The byte itself says nothing; the answer follows as after a Talk.
            counters.autopolls++;
            adb.command = adb.last_talk;
            adb.purpose = PURPOSE_NONE;
            adbBeginData();
            return;
        }
        // The line low while idle is a device asking for service (MAME's transceiver shows it so)
        const bool line_low = (viaRead(VIA_PORT_B) & PORT_B_ADB_LINE) == 0;
        if (line_low) {
            counters.service_requests++;
        }
        const int next = adbNextCommand(line_low);
        if (next >= 0) {
            adbBegin((uint8_t)next, adb.purpose);
        } else {
            adb.next_step = now + ticks(ADB_STEP_IDLE);
        }
        return;
    }
    if (!flagged) {
        if (now > adb.deadline) {
            // The transceiver clocked nothing: no transceiver, or one that is stuck. Back to idle.
            counters.timeouts++;
            if (counters.timeouts <= 4) {
                kprintf("[PPC:SE] ADB: the transceiver did not finish a byte in 50 ms (command %02x, %s byte %d)\n",
                        adb.command, adb.phase == PHASE_COMMAND ? "the command" : "data", adb.interrupts);
            }
            if (adb.purpose == PURPOSE_PROBE && adb.probe_address < 16) {
                adb.probe_address = 16;
            }
            (void)viaRead(VIA_SHIFT);
            adbIdle();
            adb.next_step = now + ticks(ADB_QUIET_POLL);
            return;
        }
        adb.next_step = now + ticks(ADB_STEP_BUSY);
        return;
    }
    const bool line_low = (viaRead(VIA_PORT_B) & PORT_B_ADB_LINE) == 0;
    if (adb.phase == PHASE_COMMAND) {
        if (adb.purpose == PURPOSE_RESET) {
            (void)viaRead(VIA_SHIFT);
            adbState(ADB_STATE_IDLE);
            adb.phase = PHASE_SETTLE;
            adb.next_step = now + ticks(ADB_RESET_SETTLE);
            return;
        }
        if (line_low && adb.last_talk != 0) {
            // The transceiver had a byte of its own and did not send the command: its data is read
            // instead, and the command goes out again afterwards
            counters.preempted++;
            adb.command = adb.last_talk;
            adb.purpose = PURPOSE_NONE;
        }
        adbBeginData();
        return;
    }
    // A data byte. The line low at the first: nobody answered; at the second: a service request; at any
    // later one: the end. At least three interrupts are waited for, as the Macintosh's own ROMs do.
    const uint8_t byte = viaRead(VIA_SHIFT);
    const int index = adb.interrupts++;
    bool end = false;
    if (index == 0) {
        adb.no_answer = line_low;
    } else if (index == 1) {
        adb.service_request = line_low;
    } else if (line_low) {
        end = true;
    }
    if (!end && adb.count < ADB_MAX_BYTES) {
        adb.data[adb.count++] = byte;
    }
    if (end || adb.interrupts > ADB_MAX_BYTES) {
        adbDone();
        return;
    }
    adbState((adb.interrupts & 1) ? ADB_STATE_ODD : ADB_STATE_EVEN);
    adb.deadline = now + ticks(ADB_TRANSFER_TIMEOUT);
    adb.next_step = now + ticks(ADB_STEP_BUSY);
}

}  // namespace

bool seBoardActive()
{
    return psmac_board_se && !psmac_board_solo;
}

void seService()
{
    if (!seBoardActive()) {
        return;
    }
    if (!board_started) {
        boardStart();
    }
    psmac_serve_waiting();          // a bus cycle another core asked for goes first
    adbStep();
    psmac_serve_waiting();
    psmac_se_service();             // the screen's rows that changed, a few a turn (psmac_board_se.c)
    psmac_bridge_flush();
}

void seReport(const Gossamer* machine)
{
    if (!seBoardActive() || !board_started) {
        return;
    }
    kprintf("[PPC:SE]   ADB: %u transfers, %u answered, %u brought by the transceiver itself, %u service requests, %u "
            "timeouts, %u commands held back | the SE's keyboard: %u key transitions, its mouse: %u reports (sum %d, "
            "%d)%s%s\n", counters.transfers, counters.answers, counters.autopolls, counters.service_requests,
            counters.timeouts, counters.preempted, counters.keys, counters.mouse_reports, counters.mouse_x,
            counters.mouse_y, adb.present[ADB_KEYBOARD_ADDRESS] ? "" : " | no keyboard found",
            adb.present[ADB_MOUSE_ADDRESS] ? "" : " | no mouse found");
    seScsiReport(machine);
    seScreenReport();
}

}  // namespace Emu68::PPC
