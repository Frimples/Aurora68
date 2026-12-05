/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// MESH, Heathrow's SCSI cell: the registers and the sequencer's commands, in front of a SCSI bus that a
// back end provides (ScsiBus, gossamer.hpp). The driver gives the sequencer one command for each step of
// a connection (arbitrate, select, and one for each information phase with the number of bytes in the
// count register) and is told by an interrupt how the step ended: done, an exception (the selection
// timed out, the target is in another phase) or an error (the target let go). Bytes go through the
// sixteen-byte FIFO register or, with the command's DMA bit, through Heathrow's DBDMA channel 0.
// Without a back end the bus is empty: arbitration is won and every selection times out, which is what
// lets Open Firmware and the SCSI Manager scan the bus and find nothing.
// Two things are done here for every back end, because the bus behind may be a 5380's: the disconnect
// privilege is taken out of the IDENTIFY message (nothing reselects), and a synchronous or wide transfer
// request is not sent to the target but answered with MESSAGE REJECT. docs/ppc/06-se.md, section 5.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

namespace Emu68::PPC {

namespace {

constexpr uint32_t REG_COUNT_LOW = 0x0;
constexpr uint32_t REG_COUNT_HIGH = 0x1;
constexpr uint32_t REG_FIFO = 0x2;
constexpr uint32_t REG_SEQUENCE = 0x3;
constexpr uint32_t REG_BUS_STATUS_0 = 0x4;
constexpr uint32_t REG_BUS_STATUS_1 = 0x5;
constexpr uint32_t REG_FIFO_COUNT = 0x6;
constexpr uint32_t REG_EXCEPTION = 0x7;
constexpr uint32_t REG_ERROR = 0x8;
constexpr uint32_t REG_INTERRUPT_MASK = 0x9;
constexpr uint32_t REG_INTERRUPT = 0xA;
constexpr uint32_t REG_SOURCE_ID = 0xB;
constexpr uint32_t REG_DESTINATION_ID = 0xC;
constexpr uint32_t REG_SYNC_PARAMETERS = 0xD;
constexpr uint32_t REG_MESH_ID = 0xE;
constexpr uint32_t REG_SELECTION_TIMEOUT = 0xF;

// The sequence register: a command in the low four bits, and how it is to be carried out
constexpr uint8_t SEQ_DMA = 0x80;
constexpr uint8_t SEQ_ATTENTION = 0x20;
constexpr uint8_t SEQ_NOP = 0x0;
constexpr uint8_t SEQ_ARBITRATE = 0x1;
constexpr uint8_t SEQ_SELECT = 0x2;
constexpr uint8_t SEQ_COMMAND = 0x3;
constexpr uint8_t SEQ_STATUS = 0x4;
constexpr uint8_t SEQ_DATA_OUT = 0x5;
constexpr uint8_t SEQ_DATA_IN = 0x6;
constexpr uint8_t SEQ_MESSAGE_OUT = 0x7;
constexpr uint8_t SEQ_MESSAGE_IN = 0x8;
constexpr uint8_t SEQ_BUS_FREE = 0x9;
constexpr uint8_t SEQ_ENABLE_PARITY = 0xA;
constexpr uint8_t SEQ_DISABLE_PARITY = 0xB;
constexpr uint8_t SEQ_ENABLE_RESELECT = 0xC;
constexpr uint8_t SEQ_DISABLE_RESELECT = 0xD;
constexpr uint8_t SEQ_RESET_MESH = 0xE;
constexpr uint8_t SEQ_FLUSH_FIFO = 0xF;

// Bus status 0: the request line and the phase lines; bus status 1: reset, busy, select
constexpr uint8_t BUS_REQUEST = 0x20;
constexpr uint8_t BUS_ACKNOWLEDGE = 0x10;
constexpr uint8_t BUS_ATTENTION = 0x08;
constexpr uint8_t BUS_PHASE = 0x07;             // MSG, C/D and I/O, as ScsiPhase numbers them
constexpr uint8_t BUS_RESET = 0x80;
constexpr uint8_t BUS_BUSY = 0x40;

constexpr uint8_t EXCEPTION_SELECTION_TIMEOUT = 0x01;
constexpr uint8_t EXCEPTION_PHASE_MISMATCH = 0x02;

constexpr uint8_t ERROR_SCSI_RESET = 0x20;
constexpr uint8_t ERROR_UNEXPECTED_DISCONNECT = 0x40;

constexpr uint8_t INTERRUPT_COMMAND_DONE = 0x01;
constexpr uint8_t INTERRUPT_EXCEPTION = 0x02;
constexpr uint8_t INTERRUPT_ERROR = 0x04;
constexpr uint8_t INTERRUPT_ALL = 0x07;

constexpr uint8_t MESH_ID_HEATHROW = 4;
constexpr uint8_t DEFAULT_SOURCE_ID = 7;
constexpr uint8_t DEFAULT_SYNC_PARAMETERS = 2;

// SCSI messages the cell looks at
constexpr uint8_t MESSAGE_EXTENDED = 0x01;
constexpr uint8_t MESSAGE_REJECT = 0x07;
constexpr uint8_t MESSAGE_NO_OPERATION = 0x08;
constexpr uint8_t MESSAGE_IDENTIFY = 0x80;
constexpr uint8_t IDENTIFY_DISCONNECT = 0x40;
constexpr uint8_t EXTENDED_SYNCHRONOUS = 0x01;
constexpr uint8_t EXTENDED_WIDE = 0x03;

// What the timer is waiting for
constexpr uint8_t TIMER_NOTHING = 0;
constexpr uint8_t TIMER_SELECTION = 1;          // the selection runs out
constexpr uint8_t TIMER_BUS_FREE = 2;           // the target is looked at again: has it let go?
constexpr uint8_t TIMER_PHASE = 3;              // and again: does it ask for a byte yet?

// How long a selection that nothing answers takes here. The chip waits 10 ms for each unit of its
// timeout register (250 ms as the system sets it); a back end on a real bus has spent the real time in
// its select() already, and an empty bus need not, so the wait is cut to this.
constexpr uint32_t SELECTION_TIMEOUT_MICROSECONDS = 1000;
constexpr uint32_t BUS_FREE_POLL_MICROSECONDS = 100;
constexpr uint32_t DMA_CHUNK = 512;

void updateInterrupt(Gossamer* machine)
{
    const Mesh* mesh = &machine->mesh;
    heathrowSetIrq(machine, IRQ_MESH, (mesh->interrupt & mesh->interrupt_mask) != 0);
}

void raise(Gossamer* machine, uint8_t bits)
{
    machine->mesh.interrupt |= bits;
    updateInterrupt(machine);
}

void resetChip(Gossamer* machine)
{
    Mesh* mesh = &machine->mesh;
    const uint8_t sync_parameters = mesh->sync_parameters;
    const ScsiBus bus = mesh->bus;
    const bool connected = mesh->connected;
    const uint32_t log_left = mesh->log_left;
    memset(mesh, 0, sizeof(*mesh));
    mesh->log_left = log_left;
    mesh->source_id = DEFAULT_SOURCE_ID;
    mesh->sync_parameters = sync_parameters;
    mesh->bus = bus;
    mesh->connected = connected;        // a reset of the chip is not a reset of the bus
    timerCancel(machine, TIMER_MESH);
    updateInterrupt(machine);
}

// The phase the driver sees: a message the cell itself has for it comes before the target's
ScsiPhase busPhase(Gossamer* machine)
{
    Mesh* mesh = &machine->mesh;
    if (mesh->answer_position < mesh->answer_count) {
        return SCSI_MESSAGE_IN;
    }
    if (!mesh->connected || mesh->bus.phase == nullptr) {
        return SCSI_BUS_FREE;
    }
    const ScsiPhase phase = mesh->bus.phase(mesh->bus.opaque);
    if (phase == SCSI_BUS_FREE) {
        mesh->connected = false;
    }
    return phase;
}

bool isInput(uint8_t phase)
{
    return (phase & 1) != 0;
}

void phaseMismatch(Gossamer* machine)
{
    Mesh* mesh = &machine->mesh;
    mesh->transferring = false;
    mesh->exception |= EXCEPTION_PHASE_MISMATCH;
    raise(machine, INTERRUPT_EXCEPTION);
}

void commandDone(Gossamer* machine)
{
    machine->mesh.between = machine->mesh.transferring && isInput(machine->mesh.phase);
    machine->mesh.transferring = false;
    raise(machine, INTERRUPT_COMMAND_DONE);
}

uint32_t busRead(Gossamer* machine, uint8_t* data, uint32_t count)
{
    Mesh* mesh = &machine->mesh;
    if (mesh->phase == SCSI_MESSAGE_IN && mesh->answer_position < mesh->answer_count) {
        uint32_t moved = 0;
        while (moved < count && mesh->answer_position < mesh->answer_count) {
            data[moved++] = mesh->answer[mesh->answer_position++];
        }
        return moved;
    }
    return mesh->bus.read(mesh->bus.opaque, (ScsiPhase)mesh->phase, data, count);
}

// A whole message from the driver. IDENTIFY goes on without the disconnect privilege; a request for
// synchronous or wide transfers stays here and is answered with MESSAGE REJECT; the rest goes on as it is.
bool sendMessage(Gossamer* machine)
{
    Mesh* mesh = &machine->mesh;
    uint8_t out[MESH_FIFO_SIZE];
    uint32_t out_count = 0;
    uint32_t i = 0;
    while (i < mesh->message_count) {
        const uint8_t code = mesh->message[i];
        if (code == MESSAGE_EXTENDED && i + 1 < mesh->message_count) {
            const uint32_t length = mesh->message[i + 1] != 0 ? mesh->message[i + 1] : 256;
            const uint8_t kind = i + 2 < mesh->message_count ? mesh->message[i + 2] : 0xFF;
            if (kind == EXTENDED_SYNCHRONOUS || kind == EXTENDED_WIDE) {
                mesh->answer[0] = MESSAGE_REJECT;
                mesh->answer_count = 1;
                mesh->answer_position = 0;
            } else {
                for (uint32_t k = i; k < i + 2 + length && k < mesh->message_count; k++) {
                    out[out_count++] = mesh->message[k];
                }
            }
            i += 2 + length;
        } else {
            out[out_count++] = (code & MESSAGE_IDENTIFY) ? (uint8_t)(code & ~IDENTIFY_DISCONNECT) : code;
            i++;
        }
    }
    mesh->message_count = 0;
    if (out_count == 0) {
        // Nothing of it is for the target, which still waits for a message byte: NO OPERATION
        out[out_count++] = MESSAGE_NO_OPERATION;
    }
    return mesh->bus.write(mesh->bus.opaque, SCSI_MESSAGE_OUT, out, out_count) == out_count;
}

// One byte from the driver for the phase command under way
void byteOut(Gossamer* machine, uint8_t value)
{
    Mesh* mesh = &machine->mesh;
    bool taken = true;
    if (mesh->phase == SCSI_MESSAGE_OUT) {
        if (mesh->message_count < MESH_FIFO_SIZE) {
            mesh->message[mesh->message_count++] = value;
        }
        if (mesh->count == 1) {
            taken = sendMessage(machine);
        }
    } else {
        taken = mesh->bus.write(mesh->bus.opaque, (ScsiPhase)mesh->phase, &value, 1) == 1;
    }
    if (!taken) {
        phaseMismatch(machine);
        return;
    }
    mesh->count--;
    if (mesh->count == 0) {
        commandDone(machine);
    }
}

// Bytes from the target into the FIFO for the phase command under way, as many as fit
void fillFifo(Gossamer* machine)
{
    Mesh* mesh = &machine->mesh;
    uint32_t want = MESH_FIFO_SIZE - mesh->fifo_count;
    if (want > mesh->count) {
        want = mesh->count;
    }
    if (want == 0) {
        return;
    }
    const uint32_t got = busRead(machine, mesh->fifo + mesh->fifo_count, want);
    mesh->fifo_count = (uint8_t)(mesh->fifo_count + got);
    mesh->count = (uint16_t)(mesh->count - got);
    if (got < want) {
        phaseMismatch(machine);
    } else if (mesh->count == 0) {
        commandDone(machine);
    }
}

// A command for an information phase: COMMAND, STATUS, DATA OUT, DATA IN, MESSAGE OUT or MESSAGE IN
void phaseCommand(Gossamer* machine, uint8_t value)
{
    static const uint8_t PHASES[6] = {SCSI_COMMAND,  SCSI_STATUS,      SCSI_DATA_OUT,
                                      SCSI_DATA_IN,  SCSI_MESSAGE_OUT, SCSI_MESSAGE_IN};
    Mesh* mesh = &machine->mesh;
    const bool was_connected = mesh->connected;
    const uint8_t wanted = PHASES[(value & 0x0F) - SEQ_COMMAND];
    if (mesh->bus.attention != nullptr && mesh->connected) {
        mesh->bus.attention(mesh->bus.opaque, (value & SEQ_ATTENTION) != 0);
    }
    const ScsiPhase now = busPhase(machine);
    if (now == SCSI_BUS_FREE) {
        if (was_connected) {
            mesh->error |= ERROR_UNEXPECTED_DISCONNECT;
            raise(machine, INTERRUPT_ERROR);
        } else {
            // No target is driving the bus
            mesh->exception |= EXCEPTION_PHASE_MISMATCH;
            raise(machine, INTERRUPT_EXCEPTION);
        }
        return;
    }
    if (now == SCSI_NO_REQUEST) {
        // The target is busy (a disk that seeks): the sequencer waits for its request, as the chip does
        mesh->timer_purpose = TIMER_PHASE;
        timerSet(machine, TIMER_MESH, microseconds(machine, BUS_FREE_POLL_MICROSECONDS));
        return;
    }
    if (now != wanted) {
        phaseMismatch(machine);
        return;
    }
    mesh->phase = wanted;
    mesh->transferring = true;
    mesh->dma = (value & SEQ_DMA) != 0;
    if (mesh->count == 0) {
        commandDone(machine);
        return;
    }
    if (mesh->dma) {
        dbdmaKick(machine, DBDMA_MESH);
        return;
    }
    if (isInput(wanted)) {
        fillFifo(machine);
        return;
    }
    // Bytes the driver put into the FIFO before the command go out first
    mesh->message_count = 0;
    const uint8_t waiting = mesh->fifo_count;
    mesh->fifo_count = 0;
    for (uint8_t i = 0; i < waiting && mesh->transferring; i++) {
        byteOut(machine, mesh->fifo[i]);
    }
}

// "Bus free": done when the target has let go. A target that asks for a byte instead is a phase
// mismatch, which is how a driver waits for whatever a target does next (the Mac OS ROM's does, after the
// command bytes); one that asks for nothing yet is looked at again.
void busFree(Gossamer* machine)
{
    Mesh* mesh = &machine->mesh;
    const ScsiPhase now = busPhase(machine);
    if (now == SCSI_BUS_FREE) {
        raise(machine, INTERRUPT_COMMAND_DONE);
    } else if (now == SCSI_NO_REQUEST) {
        mesh->timer_purpose = TIMER_BUS_FREE;
        timerSet(machine, TIMER_MESH, microseconds(machine, BUS_FREE_POLL_MICROSECONDS));
    } else {
        phaseMismatch(machine);
    }
}

void sequence(Gossamer* machine, uint8_t value)
{
    Mesh* mesh = &machine->mesh;
    mesh->sequence = value;
    mesh->interrupt &= (uint8_t)~INTERRUPT_COMMAND_DONE;
    mesh->transferring = false;
    mesh->between = false;
    switch (value & 0x0F) {
        case SEQ_NOP:
        case SEQ_ENABLE_PARITY:
        case SEQ_DISABLE_PARITY:
            updateInterrupt(machine);
            break;
        case SEQ_FLUSH_FIFO:
            mesh->fifo_count = 0;
            updateInterrupt(machine);
            break;
        case SEQ_ARBITRATE:
            // Nobody else wants the bus; the back end arbitrates for real when it selects
            mesh->exception = 0;
            raise(machine, INTERRUPT_COMMAND_DONE);
            break;
        case SEQ_SELECT:
            mesh->exception = 0;
            mesh->answer_count = 0;
            mesh->answer_position = 0;
            updateInterrupt(machine);
            if (mesh->bus.select != nullptr &&
                mesh->bus.select(mesh->bus.opaque, mesh->source_id & 7, mesh->destination_id & 7,
                                 (value & SEQ_ATTENTION) != 0)) {
                mesh->connected = true;
                raise(machine, INTERRUPT_COMMAND_DONE);
            } else {
                mesh->connected = false;
                mesh->timer_purpose = TIMER_SELECTION;
                timerSet(machine, TIMER_MESH, microseconds(machine, SELECTION_TIMEOUT_MICROSECONDS));
            }
            break;
        case SEQ_BUS_FREE:
            busFree(machine);
            break;
        case SEQ_ENABLE_RESELECT:
        case SEQ_DISABLE_RESELECT:
            raise(machine, INTERRUPT_COMMAND_DONE);
            break;
        case SEQ_RESET_MESH:
            resetChip(machine);
            raise(machine, INTERRUPT_COMMAND_DONE);
            break;
        case SEQ_COMMAND:
        case SEQ_STATUS:
        case SEQ_DATA_OUT:
        case SEQ_DATA_IN:
        case SEQ_MESSAGE_OUT:
        case SEQ_MESSAGE_IN:
            phaseCommand(machine, value);
            break;
        default:
            updateInterrupt(machine);
            break;
    }
}

// The bus's lines as the registers show them
uint8_t busStatus0(Gossamer* machine)
{
    Mesh* mesh = &machine->mesh;
    uint8_t value = mesh->bus_status[0] & BUS_ATTENTION;
    if (mesh->between) {
        // After the last byte of an incoming phase the chip holds its acknowledge until the next command, so
        // the target cannot ask for more: the driver sees the old phase, ACK and no REQ. (A back end has
        // finished the handshake when it returns; without this the Mac OS ROM's driver, which waits for
        // exactly that after the status byte, waits for ever: docs/ppc/06-se.md section 5.4.)
        return (uint8_t)(value | BUS_ACKNOWLEDGE | (mesh->phase & BUS_PHASE));
    }
    const ScsiPhase phase = busPhase(machine);
    if (phase != SCSI_BUS_FREE && phase != SCSI_NO_REQUEST) {
        value |= BUS_REQUEST | ((uint8_t)phase & BUS_PHASE);
    }
    return value;
}

}  // namespace

void meshReset(Gossamer* machine)
{
    Mesh* mesh = &machine->mesh;
    mesh->sync_parameters = DEFAULT_SYNC_PARAMETERS;
    if (mesh->bus.reset != nullptr) {
        mesh->bus.reset(mesh->bus.opaque);
    }
    mesh->connected = false;
    resetChip(machine);
}

void gossamerAttachScsi(Gossamer* machine, const ScsiBus* bus)
{
    machine->mesh.bus = *bus;
}

namespace {

uint8_t readRegister(Gossamer* machine, uint32_t reg);

}  // namespace

uint8_t meshRead(Gossamer* machine, uint32_t reg)
{
    Mesh* mesh = &machine->mesh;
    const uint8_t value = readRegister(machine, reg);
    mesh->reads[reg & 0xF]++;
    // For finding out what a driver wants: reads are logged when the value is not the last one logged
    if (mesh->log_left != 0 && (mesh->logged[reg & 0xF] != value || (reg & 0xF) == REG_FIFO)) {
        mesh->log_left--;
        mesh->logged[reg & 0xF] = value;
        machineLog(machine, "mesh: register % read %", reg & 0xF, value);
    }
    return value;
}

namespace {

uint8_t readRegister(Gossamer* machine, uint32_t reg)
{
    Mesh* mesh = &machine->mesh;
    switch (reg & 0xF) {
        case REG_COUNT_LOW:
            return (uint8_t)mesh->count;
        case REG_COUNT_HIGH:
            return (uint8_t)(mesh->count >> 8);
        case REG_FIFO: {
            if (mesh->fifo_count == 0) {
                return 0;
            }
            const uint8_t value = mesh->fifo[0];
            mesh->fifo_count--;
            for (uint8_t i = 0; i < mesh->fifo_count; i++) {
                mesh->fifo[i] = mesh->fifo[i + 1];
            }
            if (mesh->fifo_count == 0 && mesh->transferring && !mesh->dma && isInput(mesh->phase)) {
                fillFifo(machine);      // more than the FIFO holds was asked for: the next bytes
            }
            return value;
        }
        case REG_SEQUENCE:
            return mesh->sequence;
        case REG_BUS_STATUS_0:
            return busStatus0(machine);
        case REG_BUS_STATUS_1:
            return (uint8_t)((mesh->bus_status[1] & BUS_RESET) | (busPhase(machine) != SCSI_BUS_FREE ? BUS_BUSY : 0));
        case REG_FIFO_COUNT:
            return mesh->fifo_count;
        case REG_EXCEPTION:
            return mesh->exception;
        case REG_ERROR:
            return mesh->error;
        case REG_INTERRUPT_MASK:
            return mesh->interrupt_mask;
        case REG_INTERRUPT:
            return mesh->interrupt;
        case REG_SOURCE_ID:
            return mesh->source_id;
        case REG_DESTINATION_ID:
            return mesh->destination_id;
        case REG_SYNC_PARAMETERS:
            return mesh->sync_parameters;
        case REG_MESH_ID:
            return MESH_ID_HEATHROW;
        case REG_SELECTION_TIMEOUT:
            return mesh->selection_timeout;
        default:
            return 0;
    }
}

}  // namespace

void meshWrite(Gossamer* machine, uint32_t reg, uint8_t value)
{
    Mesh* mesh = &machine->mesh;
    if (mesh->log_left != 0) {
        mesh->log_left--;
        machineLog(machine, "mesh: register % written %, count %", reg & 0xF, value, mesh->count);
    }
    switch (reg & 0xF) {
        case REG_COUNT_LOW:
            mesh->count = (uint16_t)((mesh->count & 0xFF00) | value);
            break;
        case REG_COUNT_HIGH:
            mesh->count = (uint16_t)((mesh->count & 0x00FF) | (value << 8));
            break;
        case REG_FIFO:
            if (mesh->transferring && !mesh->dma && !isInput(mesh->phase)) {
                byteOut(machine, value);
            } else if (mesh->fifo_count < MESH_FIFO_SIZE) {
                mesh->fifo[mesh->fifo_count++] = value;     // kept for the phase command that follows
            }
            break;
        case REG_SEQUENCE:
            sequence(machine, value);
            break;
        case REG_BUS_STATUS_0:
            mesh->bus_status[0] = value;
            break;
        case REG_BUS_STATUS_1:
            if ((value & BUS_RESET) && !(mesh->bus_status[1] & BUS_RESET)) {
                // The driver pulls the reset line: every target lets go, and the chip reports the reset
                if (mesh->bus.reset != nullptr) {
                    mesh->bus.reset(mesh->bus.opaque);
                }
                mesh->connected = false;
                mesh->transferring = false;
                mesh->answer_count = 0;
                mesh->error |= ERROR_SCSI_RESET;
                raise(machine, INTERRUPT_ERROR);
            }
            mesh->bus_status[1] = value;
            break;
        case REG_INTERRUPT_MASK:
            mesh->interrupt_mask = value & INTERRUPT_ALL;
            updateInterrupt(machine);
            break;
        case REG_INTERRUPT:
            // Writing a one clears the interrupt and, with it, what the interrupt reported
            mesh->interrupt &= (uint8_t)~(value & INTERRUPT_ALL);
            if (value & INTERRUPT_EXCEPTION) {
                mesh->exception = 0;
            }
            if (value & INTERRUPT_ERROR) {
                mesh->error = 0;
            }
            updateInterrupt(machine);
            break;
        case REG_SOURCE_ID:
            mesh->source_id = value;
            break;
        case REG_DESTINATION_ID:
            mesh->destination_id = value;
            break;
        case REG_SYNC_PARAMETERS:
            mesh->sync_parameters = value;
            break;
        case REG_SELECTION_TIMEOUT:
            mesh->selection_timeout = value;
            break;
        default:
            break;
    }
}

void meshTimerFired(Gossamer* machine)
{
    Mesh* mesh = &machine->mesh;
    const uint8_t purpose = mesh->timer_purpose;
    mesh->timer_purpose = TIMER_NOTHING;
    if (purpose == TIMER_BUS_FREE) {
        busFree(machine);
        return;
    }
    if (purpose == TIMER_PHASE) {
        phaseCommand(machine, mesh->sequence);
        return;
    }
    // The selection ran out of time: nothing has that address
    mesh->exception |= EXCEPTION_SELECTION_TIMEOUT;
    raise(machine, INTERRUPT_EXCEPTION | INTERRUPT_COMMAND_DONE);
}

uint32_t meshDmaTransfer(Gossamer* machine, bool to_memory, uint32_t address, uint32_t count)
{
    Mesh* mesh = &machine->mesh;
    if (!mesh->transferring || !mesh->dma || isInput(mesh->phase) != to_memory) {
        return 0;
    }
    uint8_t chunk[DMA_CHUNK];
    uint32_t moved = 0;
    while (moved < count && mesh->count != 0) {
        uint32_t part = count - moved;
        if (part > DMA_CHUNK) {
            part = DMA_CHUNK;
        }
        if (part > mesh->count) {
            part = mesh->count;
        }
        uint32_t done;
        if (to_memory) {
            done = busRead(machine, chunk, part);
            ataCopyToGuest(machine, address + moved, chunk, done);
        } else {
            ataCopyFromGuest(machine, address + moved, chunk, part);
            done = mesh->bus.write(mesh->bus.opaque, (ScsiPhase)mesh->phase, chunk, part);
        }
        moved += done;
        mesh->count = (uint16_t)(mesh->count - done);
        if (done < part) {
            phaseMismatch(machine);
            return moved;
        }
    }
    if (mesh->count == 0) {
        commandDone(machine);
    }
    return moved;
}

}  // namespace Emu68::PPC
