/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The Macintosh SE's SCSI bus behind the Power Macintosh's MESH. The emulated machine's SCSI cell
// (src/ppcsys/mesh.cpp) asks a back end for each step of a connection; here the back end is the kernel
// as the initiator on the SE's real bus, through the SE's NCR 5380: arbitration and selection by hand
// in the chip's initiator command register, every byte of every phase with the request and
// acknowledge handshake done in software. The functions run on the core that runs the Power Macintosh
// and each bus cycle goes to the bus core as the 68k's did (psmac_wire_read, psmac_bus.c).
// Not done yet: the SE's pseudo-DMA for the data phases, and Aurora68's virtual targets from disk
// images (psmac_scsidev.c) beside the real ones. docs/ppc/06-se.md, section 5.

#include <stdint.h>

#include "support.h"

#include "psmac_ppc.hpp"

extern "C" {
uint32_t psmac_wire_read(uint32_t addr, int size);
void psmac_wire_write(uint32_t addr, int size, uint32_t data, int posted);
}

namespace Emu68::PPC {

namespace {

// The SE's 5380: eight registers sixteen bytes apart, read on the even bytes and written on the odd
constexpr uint32_t SCSI_READ_BASE = 0x5FF000;
constexpr uint32_t SCSI_WRITE_BASE = 0x5FF001;
constexpr uint32_t REG_DATA = 0;                // the bus's data lines; written: the output data register
constexpr uint32_t REG_INITIATOR = 1;           // the initiator command register
constexpr uint32_t REG_MODE = 2;
constexpr uint32_t REG_TARGET = 3;              // the phase the initiator expects
constexpr uint32_t REG_BUS_STATUS = 4;          // written: select enable
constexpr uint32_t REG_RESET_INTERRUPT = 7;

constexpr uint8_t INITIATOR_RESET = 0x80;
constexpr uint8_t INITIATOR_ARBITRATING = 0x40;         // read: arbitration in progress
constexpr uint8_t INITIATOR_LOST = 0x20;                // read: arbitration lost
constexpr uint8_t INITIATOR_ACKNOWLEDGE = 0x10;
constexpr uint8_t INITIATOR_BUSY = 0x08;
constexpr uint8_t INITIATOR_SELECT = 0x04;
constexpr uint8_t INITIATOR_ATTENTION = 0x02;
constexpr uint8_t INITIATOR_DATA = 0x01;                // the output data register drives the bus
constexpr uint8_t MODE_ARBITRATE = 0x01;
constexpr uint8_t STATUS_BUSY = 0x40;
constexpr uint8_t STATUS_REQUEST = 0x20;
constexpr uint8_t STATUS_SELECT = 0x02;

// Times, in microseconds
constexpr uint32_t ARBITRATION_TIMEOUT = 10000;
constexpr uint32_t SELECTION_TIMEOUT = 250000;          // SCSI's own
constexpr uint32_t SELECTION_TIMEOUT_AGAIN = 10000;     // an ID that was silent before (Aurora68's ROM patch: 10 ms)
constexpr uint32_t SILENT_RETRY = 5000000;              // and such an ID is asked on the bus this often at most
constexpr uint32_t REQUEST_GLANCE = 200;                // how long phase() waits for the target's request
constexpr uint32_t REQUEST_TIMEOUT = 10000000;          // within a transfer: a disk that spins up
constexpr uint32_t HANDSHAKE_TIMEOUT = 250000;
constexpr uint32_t RESET_HOLD = 100;

struct SeScsi {
    volatile bool usable;           // the bus was found terminated and free at the start (the bus core says)
    bool attention;
    bool connected;
    uint8_t silent;                 // a bit for each ID that did not answer its last selection
    uint64_t asked[8];              // when each ID was last asked on the bus
    uint32_t skipped;               // selections of silent IDs answered without the bus
    uint32_t selections;
    uint32_t answered;
    uint32_t bytes_in;
    uint32_t bytes_out;
    uint32_t timeouts;
    uint32_t resets;
    uint32_t log_left;              // mac.scsilog=N: the first N steps in the log
};

SeScsi scsi;

uint8_t chipRead(uint32_t reg)
{
    return (uint8_t)psmac_wire_read(SCSI_READ_BASE + (reg << 4), 1);
}

void chipWrite(uint32_t reg, uint8_t value)
{
    psmac_wire_write(SCSI_WRITE_BASE + (reg << 4), 1, value, 0);
}

uint64_t ticks(uint32_t microseconds)
{
    return COUNTER_FREQUENCY() * microseconds / 1000000;
}

// Waits until the bus status register has `bits` set (or clear); false when the time ran out or, while
// waiting for a request, the target let the bus go
bool waitStatus(uint8_t bits, bool set, uint32_t microseconds, uint8_t* last)
{
    const uint64_t start = COUNTER();
    const uint64_t limit = ticks(microseconds);
    for (;;) {
        const uint8_t status = chipRead(REG_BUS_STATUS);
        if (last != nullptr) {
            *last = status;
        }
        if (((status & bits) != 0) == set) {
            return true;
        }
        if (bits == STATUS_REQUEST && set && !(status & STATUS_BUSY)) {
            return false;
        }
        if (COUNTER() - start > limit) {
            return false;
        }
    }
}

uint8_t initiatorLines()
{
    return scsi.attention ? INITIATOR_ATTENTION : 0;
}

bool select(void*, uint8_t initiator, uint8_t target, bool attention)
{
    scsi.selections++;
    scsi.connected = false;
    if (!scsi.usable) {
        return false;
    }
    // The Mac OS ROM asks every ID again and again while it looks for a startup disk, and the Power
    // Macintosh stands still while the kernel waits for an answer. An ID that was silent is therefore
    // asked on the bus again only every few seconds, with a short wait; in between it is silent at once.
    const uint64_t now = COUNTER();
    const bool silent_before = (scsi.silent & (1u << target)) != 0;
    if (silent_before && now - scsi.asked[target] < ticks(SILENT_RETRY)) {
        scsi.skipped++;
        return false;
    }
    scsi.asked[target] = now;
    chipWrite(REG_TARGET, 0);
    chipWrite(REG_BUS_STATUS, 0);               // select enable: the kernel is never a target
    chipWrite(REG_INITIATOR, 0);
    // Arbitration: the chip waits for the bus to be free and puts our ID on it
    chipWrite(REG_DATA, (uint8_t)(1u << initiator));
    chipWrite(REG_MODE, MODE_ARBITRATE);
    const uint64_t start = COUNTER();
    uint8_t state = 0;
    while (!((state = chipRead(REG_INITIATOR)) & INITIATOR_ARBITRATING)) {
        if (COUNTER() - start > ticks(ARBITRATION_TIMEOUT)) {
            chipWrite(REG_MODE, 0);
            scsi.timeouts++;
            return false;
        }
    }
    if (chipRead(REG_INITIATOR) & INITIATOR_LOST) {
        chipWrite(REG_MODE, 0);
        return false;
    }
    // Won: select, with both IDs on the data lines, then let busy go and wait for the target's
    scsi.attention = attention;
    chipWrite(REG_INITIATOR, INITIATOR_SELECT | INITIATOR_BUSY);
    chipWrite(REG_DATA, (uint8_t)((1u << initiator) | (1u << target)));
    chipWrite(REG_INITIATOR, (uint8_t)(INITIATOR_SELECT | INITIATOR_BUSY | INITIATOR_DATA | initiatorLines()));
    chipWrite(REG_MODE, 0);
    chipWrite(REG_INITIATOR, (uint8_t)(INITIATOR_SELECT | INITIATOR_DATA | initiatorLines()));
    uint8_t status = 0;
    if (!waitStatus(STATUS_BUSY, true, silent_before ? SELECTION_TIMEOUT_AGAIN : SELECTION_TIMEOUT, &status)) {
        chipWrite(REG_INITIATOR, 0);
        scsi.silent |= (uint8_t)(1u << target);
        if (scsi.log_left != 0) {
            scsi.log_left--;
            kprintf("[PPC:SE] SCSI: ID %u did not answer its selection (%u ms)\n", target, silent_before ? 10 : 250);
        }
        return false;
    }
    chipWrite(REG_INITIATOR, initiatorLines());
    scsi.silent &= (uint8_t)~(1u << target);
    scsi.connected = true;
    scsi.answered++;
    if (scsi.log_left != 0) {
        scsi.log_left--;
        kprintf("[PPC:SE] SCSI: ID %u selected%s\n", target, attention ? " with attention" : "");
    }
    return true;
}

ScsiPhase phase(void*)
{
    if (!scsi.connected) {
        return SCSI_BUS_FREE;
    }
    uint8_t status = 0;
    if (waitStatus(STATUS_REQUEST, true, REQUEST_GLANCE, &status)) {
        return (ScsiPhase)((status >> 2) & 7);
    }
    if (!(status & STATUS_BUSY)) {
        scsi.connected = false;
        chipWrite(REG_INITIATOR, 0);
        chipWrite(REG_TARGET, 0);
        return SCSI_BUS_FREE;
    }
    return SCSI_NO_REQUEST;
}

// One byte with the handshake: the target's request, the byte, our acknowledge, the request gone
uint32_t transfer(ScsiPhase wanted, uint8_t* in, const uint8_t* out, uint32_t count)
{
    uint32_t moved = 0;
    chipWrite(REG_TARGET, (uint8_t)wanted);
    while (moved < count) {
        uint8_t status = 0;
        if (!waitStatus(STATUS_REQUEST, true, REQUEST_TIMEOUT, &status)) {
            if (status & STATUS_BUSY) {
                scsi.timeouts++;
            }
            break;
        }
        if (((status >> 2) & 7) != (uint8_t)wanted) {
            break;
        }
        uint8_t lines = initiatorLines();
        if (out != nullptr) {
            // Attention goes with the last byte of a message, before it is acknowledged
            if (wanted == SCSI_MESSAGE_OUT && moved + 1 == count) {
                scsi.attention = false;
                lines = 0;
            }
            chipWrite(REG_DATA, out[moved]);
            lines |= INITIATOR_DATA;
            chipWrite(REG_INITIATOR, lines);
        } else {
            in[moved] = chipRead(REG_DATA);
        }
        chipWrite(REG_INITIATOR, (uint8_t)(lines | INITIATOR_ACKNOWLEDGE));
        const bool released = waitStatus(STATUS_REQUEST, false, HANDSHAKE_TIMEOUT, nullptr);
        chipWrite(REG_INITIATOR, initiatorLines());
        if (!released) {
            scsi.timeouts++;
            break;
        }
        moved++;
    }
    if (out != nullptr) {
        scsi.bytes_out += moved;
    } else {
        scsi.bytes_in += moved;
    }
    if (scsi.log_left != 0) {
        scsi.log_left--;
        const uint8_t* data = out != nullptr ? out : in;
        kprintf("[PPC:SE] SCSI: phase %u, %u of %u bytes %s: %02x %02x %02x %02x %02x %02x\n", (uint32_t)wanted, moved,
                count, out != nullptr ? "out" : "in", moved > 0 ? data[0] : 0, moved > 1 ? data[1] : 0,
                moved > 2 ? data[2] : 0, moved > 3 ? data[3] : 0, moved > 4 ? data[4] : 0, moved > 5 ? data[5] : 0);
    }
    return moved;
}

uint32_t readBytes(void*, ScsiPhase wanted, uint8_t* data, uint32_t count)
{
    return scsi.connected ? transfer(wanted, data, nullptr, count) : 0;
}

uint32_t writeBytes(void*, ScsiPhase wanted, const uint8_t* data, uint32_t count)
{
    return scsi.connected ? transfer(wanted, nullptr, data, count) : 0;
}

void attention(void*, bool asserted)
{
    if (scsi.connected && asserted != scsi.attention) {
        scsi.attention = asserted;
        chipWrite(REG_INITIATOR, initiatorLines());
    }
}

void reset(void*)
{
    scsi.connected = false;
    scsi.attention = false;
    if (!scsi.usable) {
        return;
    }
    scsi.resets++;
    scsi.silent = 0;
    chipWrite(REG_MODE, 0);
    chipWrite(REG_INITIATOR, INITIATOR_RESET);
    const uint64_t start = COUNTER();
    while (COUNTER() - start < ticks(RESET_HOLD)) {
    }
    chipWrite(REG_INITIATOR, 0);
    (void)chipRead(REG_RESET_INTERRUPT);
}

}  // namespace

// On the bus core, at the board's start: is the SE's SCSI bus one the chip can be used on? A bus with
// no terminator floats, and the 5380 then reads busy or select asserted with nobody on the bus
// (Aurora68's finding on the owner's SE, psmac_board_se.c); such a bus is left alone.
void seScsiProbe()
{
    if (optionIs("mac.sescsi", "off") || optionIs("mac.sescsi", "empty")) {
        kprintf("[PPC:SE] SCSI: mac.sescsi=off, the SE's SCSI bus is not used; the Macintosh's SCSI bus is empty\n");
        return;
    }
    chipWrite(REG_MODE, 0);
    chipWrite(REG_INITIATOR, 0);
    chipWrite(REG_TARGET, 0);
    chipWrite(REG_BUS_STATUS, 0);
    bool floating = true;
    uint8_t status = 0;
    for (int i = 0; i < 8; i++) {
        status = chipRead(REG_BUS_STATUS);
        if (!(status & (STATUS_BUSY | STATUS_SELECT))) {
            floating = false;
        }
        const uint64_t start = COUNTER();
        while (COUNTER() - start < ticks(250)) {
        }
    }
    const char* log = psmac_option("mac.scsilog");
    scsi.log_left = log != nullptr ? parseNumber(log) : 0;
    if (floating && !optionIs("mac.sescsi", "real")) {
        kprintf("[PPC:SE] SCSI: the SE's SCSI bus has nothing on it, or no terminator (bus status %02x with nobody "
                "arbitrating): it is left alone and the Macintosh's SCSI bus is empty (mac.sescsi=real to use it all "
                "the same)\n", status);
        return;
    }
    scsi.usable = true;
    kprintf("[PPC:SE] SCSI: the SE's SCSI bus is terminated and free (bus status %02x): it is the Power Macintosh's "
            "SCSI bus, the kernel its initiator through the SE's 5380 at $5FF000 (mac.sescsi=off to leave it "
            "alone)\n", status);
}

// Before the machine's first instruction: the back end for its SCSI cell
void seScsiAttach(Gossamer* machine)
{
    ScsiBus bus = {};
    bus.select = select;
    bus.phase = phase;
    bus.read = readBytes;
    bus.write = writeBytes;
    bus.attention = attention;
    bus.reset = reset;
    gossamerAttachScsi(machine, &bus);
    const char* log = psmac_option("mac.meshlog");
    machine->mesh.log_left = log != nullptr ? parseNumber(log) : 0;     // the cell's register accesses, for the log
}

void seScsiReport(const Gossamer* machine)
{
    if (scsi.selections == 0 && !scsi.usable) {
        return;
    }
    kprintf("[PPC:SE]   SCSI: %u selections, %u answered, %u of silent IDs not put on the bus, %u bytes in, "
            "%u out, %u bus resets, %u timeouts%s\n", scsi.selections, scsi.answered, scsi.skipped, scsi.bytes_in,
            scsi.bytes_out, scsi.resets, scsi.timeouts, scsi.usable ? "" : " (the SE's bus is not used)");
    if (scsi.log_left != 0) {
        // While mac.scsilog= still counts: which of the cell's registers the driver reads, and the last command
        const uint32_t* reads = machine->mesh.reads;
        kprintf("[PPC:SE]   MESH: sequence %02x, interrupt %02x, mask %02x, exception %02x, error %02x; reads of "
                "registers 0-F: %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n", machine->mesh.sequence,
                machine->mesh.interrupt, machine->mesh.interrupt_mask, machine->mesh.exception, machine->mesh.error,
                reads[0], reads[1], reads[2], reads[3], reads[4], reads[5], reads[6], reads[7], reads[8], reads[9],
                reads[10], reads[11], reads[12],
                reads[13], reads[14], reads[15]);
    }
}

}  // namespace Emu68::PPC
