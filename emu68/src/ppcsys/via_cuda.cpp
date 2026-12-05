/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// Heathrow's VIA cell and the Cuda microcontroller behind it. The VIA is modelled as a chip: two
// timers, the shift register, the interrupt flags. The Cuda is modelled at the level of its packets:
// the three handshake lines on port B (TIP and BYTEACK from the host, TREQ from the Cuda), one byte
// through the shift register for each change of those lines, and the commands the packets carry.
// Its delays are in microseconds, turned into instruction counts by the machine.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

namespace Emu68::PPC {

namespace {

// VIA registers, by register select
constexpr uint32_t VIA_PORT_B = 0;
constexpr uint32_t VIA_PORT_A = 1;
constexpr uint32_t VIA_DIRECTION_B = 2;
constexpr uint32_t VIA_DIRECTION_A = 3;
constexpr uint32_t VIA_T1_COUNTER_LOW = 4;
constexpr uint32_t VIA_T1_COUNTER_HIGH = 5;
constexpr uint32_t VIA_T1_LATCH_LOW = 6;
constexpr uint32_t VIA_T1_LATCH_HIGH = 7;
constexpr uint32_t VIA_T2_COUNTER_LOW = 8;
constexpr uint32_t VIA_T2_COUNTER_HIGH = 9;
constexpr uint32_t VIA_SHIFT = 10;
constexpr uint32_t VIA_AUX_CONTROL = 11;
constexpr uint32_t VIA_PERIPHERAL_CONTROL = 12;
constexpr uint32_t VIA_INTERRUPT_FLAGS = 13;
constexpr uint32_t VIA_INTERRUPT_ENABLE = 14;
constexpr uint32_t VIA_PORT_A_NO_HANDSHAKE = 15;

constexpr uint8_t IRQ_SHIFT = 0x04;
constexpr uint8_t IRQ_T2 = 0x20;
constexpr uint8_t IRQ_T1 = 0x40;
constexpr uint8_t IRQ_ANY = 0x80;

constexpr uint8_t ACR_T1_CONTINUOUS = 0x40;
constexpr uint8_t ACR_SHIFT_OUT = 0x10;             // the shift register sends: host to Cuda
constexpr uint8_t ACR_IMPLEMENTED = 0x5C;

constexpr uint64_t VIA_CLOCK_HZ = 783360;

// Port B: the Cuda's lines, all active low
constexpr uint8_t PORT_B_TREQ = 0x08;
constexpr uint8_t PORT_B_BYTEACK = 0x10;
constexpr uint8_t PORT_B_TIP = 0x20;

// Cuda timing, microseconds
constexpr uint32_t DELAY_IDLE = 61;                 // from the end of a transaction to its interrupt
constexpr uint32_t DELAY_RECEIVED = 71;             // a byte from the host
constexpr uint32_t DELAY_SENT = 88;                 // a byte to the host
constexpr uint32_t DELAY_TREQ = 13;                 // from the end of a command to TREQ for its response
constexpr uint32_t DELAY_UNASKED = 30;              // TREQ of an autopoll or tick packet to its interrupt

// Packet types
constexpr uint8_t PACKET_ADB = 0;
constexpr uint8_t PACKET_PSEUDO = 1;
constexpr uint8_t PACKET_ERROR = 2;
constexpr uint8_t PACKET_TICK = 3;

// Pseudo commands
constexpr uint8_t CMD_WARM_START = 0x00;
constexpr uint8_t CMD_AUTOPOLL = 0x01;
constexpr uint8_t CMD_READ_MEMORY = 0x02;
constexpr uint8_t CMD_GET_REAL_TIME = 0x03;
constexpr uint8_t CMD_READ_PRAM = 0x07;
constexpr uint8_t CMD_WRITE_MEMORY = 0x08;
constexpr uint8_t CMD_SET_REAL_TIME = 0x09;
constexpr uint8_t CMD_POWER_DOWN = 0x0A;
constexpr uint8_t CMD_SET_POWER_UP_TIME = 0x0B;
constexpr uint8_t CMD_WRITE_PRAM = 0x0C;
constexpr uint8_t CMD_MONOSTABLE_RESET = 0x0D;
constexpr uint8_t CMD_SEND_DFAC = 0x0E;
constexpr uint8_t CMD_BATTERY_SWAP_SENSE = 0x10;
constexpr uint8_t CMD_RESTART = 0x11;
constexpr uint8_t CMD_SET_IPL = 0x12;
constexpr uint8_t CMD_FILE_SERVER_FLAG = 0x13;
constexpr uint8_t CMD_SET_AUTOPOLL_RATE = 0x14;
constexpr uint8_t CMD_GET_AUTOPOLL_RATE = 0x16;
constexpr uint8_t CMD_SET_DEVICE_BITMAP = 0x19;
constexpr uint8_t CMD_GET_DEVICE_BITMAP = 0x1A;
constexpr uint8_t CMD_ONE_SECOND_MODE = 0x1B;
constexpr uint8_t CMD_SET_POWER_MESSAGES = 0x21;
constexpr uint8_t CMD_I2C = 0x22;
constexpr uint8_t CMD_TOGGLE_WAKEUP = 0x23;
constexpr uint8_t CMD_TIMER_TICKLE = 0x24;
constexpr uint8_t CMD_I2C_COMBINED = 0x25;
constexpr uint8_t CMD_OUT_PB0 = 0x26;

constexpr uint8_t ERROR_BAD_PACKET = 1;
constexpr uint8_t ERROR_BAD_COMMAND = 2;
constexpr uint8_t ERROR_BAD_SIZE = 3;
constexpr uint8_t ERROR_BAD_PARAMETER = 4;
constexpr uint8_t ERROR_I2C = 5;

// The flags byte of an ADB packet
constexpr uint8_t ADB_FLAG_TIMEOUT = 0x02;
constexpr uint8_t ADB_FLAG_AUTOPOLL = 0x40;
constexpr uint8_t ADB_FLAG_RESPONSE = 0x80;

// The Cuda's own address space, for Read and Write Memory
constexpr uint32_t MEMORY_PRAM = 0x100;
constexpr uint32_t MEMORY_ROM = 0xF00;
constexpr uint16_t FIRMWARE_VERSION_MAJOR = 0x0002;
constexpr uint16_t FIRMWARE_VERSION_MINOR = 0x0029;

constexpr uint8_t DEFAULT_AUTOPOLL_RATE = 11;

// ---- VIA ----

uint64_t ticksToInstructions(const Gossamer* machine, uint64_t ticks)
{
    return ticks * microseconds(machine, 1000000) / VIA_CLOCK_HZ;
}

uint16_t counterNow(const Gossamer* machine, uint16_t loaded, uint64_t started)
{
    const uint64_t elapsed = machine->cpu.insn_count - started;
    return (uint16_t)(loaded - elapsed * VIA_CLOCK_HZ / microseconds(machine, 1000000));
}

void updateInterrupt(Gossamer* machine)
{
    const Via* via = &machine->via;
    heathrowSetIrq(machine, IRQ_VIA_CUDA, (via->interrupt_flags & via->interrupt_enable & 0x7F) != 0);
}

void raise(Gossamer* machine, uint8_t flag)
{
    machine->via.interrupt_flags |= flag;
    updateInterrupt(machine);
}

void lower(Gossamer* machine, uint8_t flag)
{
    machine->via.interrupt_flags &= ~flag;
    updateInterrupt(machine);
}

void startT1(Gossamer* machine, uint64_t from)
{
    Via* via = &machine->via;
    via->t1_counter = (uint16_t)((via->t1_latch_high << 8) | via->t1_latch_low);
    via->t1_started = from;
    // The interrupt comes as the counter passes zero, a tick and a half after it reads zero
    const uint64_t at = from + ticksToInstructions(machine, (uint64_t)via->t1_counter + 2);
    const uint64_t now = machine->cpu.insn_count;
    timerSet(machine, TIMER_VIA_T1, at > now ? at - now : 1);
}

// The handshake lines as port B and its direction register drive them; an input floats high
void driveLines(Gossamer* machine)
{
    const Via* via = &machine->via;
    const bool tip = !(via->direction_b & PORT_B_TIP) || (via->port_b_out & PORT_B_TIP);
    const bool byteack = !(via->direction_b & PORT_B_BYTEACK) || (via->port_b_out & PORT_B_BYTEACK);
    cudaLinesChanged(machine, tip, byteack);
}

// ---- Cuda ----

void setTreq(Gossamer* machine, bool level)
{
    machine->cuda.treq = level;
}

uint32_t realTime(const Gossamer* machine)
{
    const Cuda* cuda = &machine->cuda;
    const uint64_t elapsed = machine->cpu.insn_count - cuda->time_started;
    return cuda->time_base + (uint32_t)(elapsed / microseconds(machine, 1000000));
}

void beginResponse(Gossamer* machine, uint8_t type, uint8_t flags)
{
    Cuda* cuda = &machine->cuda;
    cuda->out_buffer[0] = type;
    cuda->out_buffer[1] = flags;
    cuda->out_buffer[2] = cuda->in_buffer[1];       // the command this answers
    cuda->out_count = 3;
    cuda->out_position = 0;
    cuda->open_ended = false;
    cuda->tail = CUDA_TAIL_ZERO;
}

void errorResponse(Gossamer* machine, uint8_t error)
{
    Cuda* cuda = &machine->cuda;
    cuda->out_buffer[0] = PACKET_ERROR;
    cuda->out_buffer[1] = error;
    cuda->out_buffer[2] = cuda->in_buffer[0];
    cuda->out_buffer[3] = cuda->in_buffer[1];
    cuda->out_count = 4;
    cuda->out_position = 0;
    cuda->open_ended = false;
    cuda->tail = CUDA_TAIL_ZERO;
}

void append8(Cuda* cuda, uint8_t value)
{
    if (cuda->out_count < CUDA_OUT_SIZE) {
        cuda->out_buffer[cuda->out_count++] = value;
    }
}

void append16(Cuda* cuda, uint16_t value)
{
    append8(cuda, (uint8_t)(value >> 8));
    append8(cuda, (uint8_t)value);
}

void append32(Cuda* cuda, uint32_t value)
{
    append16(cuda, (uint16_t)(value >> 16));
    append16(cuda, (uint16_t)value);
}

// Autopolling and the one-second packets stop when the host resynchronises or warm-starts the Cuda
void stopUnaskedPackets(Cuda* cuda)
{
    cuda->autopoll = false;
    cuda->one_second_mode = 0;
    cuda->one_second_first = true;
    cuda->one_second_missed = false;
}

void writePram(Gossamer* machine, uint32_t address, const uint8_t* data, int count)
{
    Cuda* cuda = &machine->cuda;
    for (int i = 0; i < count; i++) {
        cuda->pram[(address + i) & 0xFF] = data[i];
    }
    if (count > 0) {
        cuda->pram_dirty = true;
    }
}

void requestPower(Gossamer* machine, PowerRequest request)
{
    machine->power_request = request;
    cpuStop(&machine->cpu, request == POWER_RESTART ? "the guest asked for a restart" : "the guest switched off");
    if (machine->host.power != nullptr) {
        machine->host.power(machine->host.opaque, request);
    }
}

// Read/Write I2C: the address byte, then what to write; a read address opens a stream of bytes
void i2cSimple(Gossamer* machine, uint8_t address_byte, const uint8_t* data, int count)
{
    Cuda* cuda = &machine->cuda;
    const uint8_t address = address_byte >> 1;
    if (!i2cStart(machine, address)) {
        errorResponse(machine, ERROR_I2C);
        return;
    }
    for (int i = 0; i < count; i++) {
        if (!i2cSend(machine, address, data[i])) {
            errorResponse(machine, ERROR_I2C);
            return;
        }
    }
    if (address_byte & 1) {
        cuda->i2c_address = address;
        cuda->tail = CUDA_TAIL_I2C;
        cuda->open_ended = true;
    }
}

// Combined format: write the subaddress, then a repeated start for the read or the rest of the write
void i2cCombined(Gossamer* machine, uint8_t address_byte, uint8_t subaddress, uint8_t second_address_byte,
                 const uint8_t* data, int count)
{
    Cuda* cuda = &machine->cuda;
    const uint8_t address = address_byte >> 1;
    if ((address_byte ^ second_address_byte) & 0xFE) {
        errorResponse(machine, ERROR_I2C);
        return;
    }
    if (!i2cStart(machine, address) || !i2cSetSubaddress(machine, address, subaddress)) {
        errorResponse(machine, ERROR_I2C);
        return;
    }
    for (int i = 0; i < count; i++) {
        if (!i2cSend(machine, address, data[i])) {
            errorResponse(machine, ERROR_I2C);
            return;
        }
    }
    if (second_address_byte & 1) {
        cuda->i2c_address = address;
        cuda->tail = CUDA_TAIL_I2C;
        cuda->open_ended = true;
    }
}

void pseudoCommand(Gossamer* machine)
{
    Cuda* cuda = &machine->cuda;
    const uint8_t* in = cuda->in_buffer;
    const int count = cuda->in_count;
    const uint32_t word = (uint32_t)(in[2] << 8) | in[3];
    const uint32_t longword = ((uint32_t)in[2] << 24) | ((uint32_t)in[3] << 16) | ((uint32_t)in[4] << 8) | in[5];

    beginResponse(machine, PACKET_PSEUDO, 0);
    switch (in[1]) {
        case CMD_WARM_START:
            stopUnaskedPackets(cuda);
            break;
        case CMD_AUTOPOLL:
            cuda->autopoll = in[2] != 0;
            break;
        case CMD_READ_MEMORY:
            if (word >= MEMORY_PRAM && word < MEMORY_PRAM + 0x100) {
                cuda->pram_address = (uint8_t)(word - MEMORY_PRAM);
                cuda->tail = CUDA_TAIL_PRAM;
            } else if (word >= MEMORY_ROM) {
                // The end of the firmware: an empty copyright string, a word, and the version
                append8(cuda, 0);
                append16(cuda, 0x0019);
                append16(cuda, FIRMWARE_VERSION_MAJOR);
                append16(cuda, FIRMWARE_VERSION_MINOR);
            }
            cuda->open_ended = true;
            break;
        case CMD_GET_REAL_TIME:
            append32(cuda, realTime(machine) + cuda->time_offset);
            break;
        case CMD_WRITE_MEMORY:
            if (word >= MEMORY_PRAM && word < MEMORY_PRAM + 0x100) {
                writePram(machine, word - MEMORY_PRAM, in + 4, count - 4);
            }
            break;
        case CMD_READ_PRAM:
            if (word > 0xFF) {
                errorResponse(machine, ERROR_BAD_PARAMETER);
                break;
            }
            cuda->pram_address = (uint8_t)word;
            cuda->tail = CUDA_TAIL_PRAM;
            cuda->open_ended = true;
            break;
        case CMD_WRITE_PRAM:
            if (word > 0xFF) {
                errorResponse(machine, ERROR_BAD_PARAMETER);
                break;
            }
            writePram(machine, word, in + 4, count - 4);
            break;
        case CMD_SET_REAL_TIME:
            cuda->time_offset = longword - realTime(machine);
            break;
        case CMD_POWER_DOWN:
            requestPower(machine, POWER_DOWN);
            break;
        case CMD_RESTART:
            requestPower(machine, POWER_RESTART);
            break;
        case CMD_FILE_SERVER_FLAG:
            cuda->file_server = in[2] != 0;
            break;
        case CMD_SET_AUTOPOLL_RATE:
            cuda->autopoll_rate = in[2] != 0 ? in[2] : 1;
            break;
        case CMD_GET_AUTOPOLL_RATE:
            append8(cuda, cuda->autopoll_rate);
            break;
        case CMD_SET_DEVICE_BITMAP:
            cuda->device_bitmap = (uint16_t)word;
            break;
        case CMD_GET_DEVICE_BITMAP:
            append16(cuda, cuda->device_bitmap);
            break;
        case CMD_ONE_SECOND_MODE:
            cuda->one_second_mode = in[2];
            cuda->one_second_first = true;
            cuda->last_second = realTime(machine);
            break;
        case CMD_SET_POWER_MESSAGES:
            cuda->power_messages = in[2] != 0;
            break;
        case CMD_I2C:
            if (count < 3) {
                errorResponse(machine, ERROR_BAD_SIZE);
                break;
            }
            i2cSimple(machine, in[2], in + 3, count - 3);
            break;
        case CMD_I2C_COMBINED:
            if (count >= 5) {
                i2cCombined(machine, in[2], in[3], in[4], in + 5, count - 5);
            }
            break;
        case CMD_SET_POWER_UP_TIME:
        case CMD_MONOSTABLE_RESET:
        case CMD_SEND_DFAC:
        case CMD_BATTERY_SWAP_SENSE:
        case CMD_SET_IPL:
        case CMD_TOGGLE_WAKEUP:
        case CMD_TIMER_TICKLE:
        case CMD_OUT_PB0:
            break;      // accepted, nothing to do
        default:
            machineLog(machine, "cuda: unknown pseudo command %", in[1]);
            errorResponse(machine, ERROR_BAD_COMMAND);
            break;
    }
}

void processPacket(Gossamer* machine)
{
    Cuda* cuda = &machine->cuda;
    if (cuda->in_count < 2) {
        errorResponse(machine, ERROR_BAD_SIZE);
        return;
    }
    // Bytes the host did not send read as zero
    memset(cuda->in_buffer + cuda->in_count, 0, CUDA_IN_SIZE - cuda->in_count);
    switch (cuda->in_buffer[0]) {
        case PACKET_ADB: {
            const bool answered = adbCommand(machine, cuda->in_buffer + 1, cuda->in_count - 1);
            beginResponse(machine, PACKET_ADB, ADB_FLAG_RESPONSE | (answered ? 0 : ADB_FLAG_TIMEOUT));
            for (int i = 0; i < machine->adb.reply_count; i++) {
                append8(cuda, machine->adb.reply[i]);
            }
            break;
        }
        case PACKET_PSEUDO:
            pseudoCommand(machine);
            break;
        default:
            errorResponse(machine, ERROR_BAD_PACKET);
            break;
    }
}

// The next byte for the host goes into the shift register
void sendByte(Gossamer* machine)
{
    Cuda* cuda = &machine->cuda;
    Via* via = &machine->via;
    if (cuda->out_position < cuda->out_count) {
        via->shift = cuda->out_buffer[cuda->out_position++];
        if (!cuda->open_ended && cuda->out_position >= cuda->out_count) {
            setTreq(machine, true);     // that was the last one
        }
        return;
    }
    if (!cuda->open_ended) {
        cuda->out_count = 0;
        setTreq(machine, true);
        return;
    }
    switch (cuda->tail) {
        case CUDA_TAIL_PRAM:
            via->shift = cuda->pram[cuda->pram_address++];
            break;
        case CUDA_TAIL_I2C:
            via->shift = i2cReceive(machine, cuda->i2c_address);
            break;
        default:
            via->shift = 0;
            break;
    }
}

// A packet the host did not ask for: TREQ, then the interrupt that makes the host collect it
void offerPacket(Gossamer* machine)
{
    setTreq(machine, false);
    viaShiftDone(machine, DELAY_UNASKED);
}

void poll(Gossamer* machine)
{
    Cuda* cuda = &machine->cuda;
    timerSet(machine, TIMER_CUDA_POLL, microseconds(machine, (uint64_t)cuda->autopoll_rate * 1000));

    const uint32_t second = realTime(machine);
    const bool busy = !cuda->tip || !cuda->treq || timerActive(machine, TIMER_CUDA_TREQ) ||
                      timerActive(machine, TIMER_VIA_SHIFT);
    if (busy) {
        if (cuda->one_second_mode != 0 && second != cuda->last_second) {
            cuda->one_second_missed = true;
        }
        return;
    }
    if (cuda->autopoll) {
        const uint8_t command = adbPoll(machine);
        if (command != 0) {
            beginResponse(machine, PACKET_ADB, ADB_FLAG_RESPONSE | ADB_FLAG_AUTOPOLL);
            cuda->out_buffer[2] = command;
            for (int i = 0; i < machine->adb.reply_count; i++) {
                append8(cuda, machine->adb.reply[i]);
            }
            offerPacket(machine);
            return;
        }
    }
    if (cuda->one_second_mode != 0 && second != cuda->last_second) {
        // Mode 1 sends the time every second; modes 2 and 3 send it when they start, after a missed
        // second and every fourth second, and otherwise a packet without it (2) or a tick packet (3)
        const bool with_time = cuda->one_second_mode == 1 || cuda->one_second_first || cuda->one_second_missed ||
                               (cuda->last_second & 3) == 0;
        if (with_time || cuda->one_second_mode == 2) {
            beginResponse(machine, PACKET_PSEUDO, 0);
            cuda->out_buffer[2] = CMD_GET_REAL_TIME;
            if (with_time) {
                append32(cuda, second + cuda->time_offset);
            }
        } else {
            cuda->out_buffer[0] = PACKET_TICK;
            cuda->out_count = 1;
            cuda->out_position = 0;
            cuda->open_ended = false;
            cuda->tail = CUDA_TAIL_ZERO;
        }
        cuda->one_second_first = false;
        cuda->one_second_missed = false;
        cuda->last_second = second;
        offerPacket(machine);
    }
}

}  // namespace

void viaReset(Gossamer* machine)
{
    Via* via = &machine->via;
    memset(via, 0, sizeof(*via));
    via->t1_latch_low = 0xFF;
    via->t1_latch_high = 0xFF;
    via->t1_counter = 0xFFFF;
    via->t2_counter = 0xFFFF;
    via->t1_started = machine->cpu.insn_count;
    via->t2_started = machine->cpu.insn_count;
}

uint8_t viaRead(Gossamer* machine, uint32_t reg)
{
    Via* via = &machine->via;
    switch (reg & 0xF) {
        case VIA_PORT_B: {
            const uint8_t inputs = machine->cuda.treq ? 0xFF : (uint8_t)~PORT_B_TREQ;
            return (via->port_b_out & via->direction_b) | (inputs & ~via->direction_b);
        }
        case VIA_PORT_A:
        case VIA_PORT_A_NO_HANDSHAKE:
            return via->port_a;
        case VIA_DIRECTION_B:
            return via->direction_b;
        case VIA_DIRECTION_A:
            return via->direction_a;
        case VIA_T1_COUNTER_LOW:
            lower(machine, IRQ_T1);
            return (uint8_t)counterNow(machine, via->t1_counter, via->t1_started);
        case VIA_T1_COUNTER_HIGH:
            return (uint8_t)(counterNow(machine, via->t1_counter, via->t1_started) >> 8);
        case VIA_T1_LATCH_LOW:
            return via->t1_latch_low;
        case VIA_T1_LATCH_HIGH:
            return via->t1_latch_high;
        case VIA_T2_COUNTER_LOW:
            lower(machine, IRQ_T2);
            return (uint8_t)counterNow(machine, via->t2_counter, via->t2_started);
        case VIA_T2_COUNTER_HIGH:
            return (uint8_t)(counterNow(machine, via->t2_counter, via->t2_started) >> 8);
        case VIA_SHIFT:
            lower(machine, IRQ_SHIFT);
            return via->shift;
        case VIA_AUX_CONTROL:
            return via->aux_control;
        case VIA_PERIPHERAL_CONTROL:
            return via->peripheral_control;
        case VIA_INTERRUPT_FLAGS: {
            const uint8_t flags = via->interrupt_flags & 0x7F;
            return flags | ((flags & via->interrupt_enable) ? IRQ_ANY : 0);
        }
        case VIA_INTERRUPT_ENABLE:
        default:
            return via->interrupt_enable | 0x80;
    }
}

void viaWrite(Gossamer* machine, uint32_t reg, uint8_t value)
{
    Via* via = &machine->via;
    switch (reg & 0xF) {
        case VIA_PORT_B:
            via->port_b_out = value;
            driveLines(machine);
            break;
        case VIA_PORT_A:
        case VIA_PORT_A_NO_HANDSHAKE:
            via->port_a = value;
            break;
        case VIA_DIRECTION_B:
            via->direction_b = value;
            driveLines(machine);
            break;
        case VIA_DIRECTION_A:
            via->direction_a = value;
            break;
        case VIA_T1_COUNTER_LOW:
        case VIA_T1_LATCH_LOW:
            via->t1_latch_low = value;
            break;
        case VIA_T1_COUNTER_HIGH:
            via->t1_latch_high = value;
            lower(machine, IRQ_T1);
            startT1(machine, machine->cpu.insn_count);
            break;
        case VIA_T1_LATCH_HIGH:
            via->t1_latch_high = value;
            lower(machine, IRQ_T1);
            break;
        case VIA_T2_COUNTER_LOW:
            via->t2_latch_low = value;
            break;
        case VIA_T2_COUNTER_HIGH:
            lower(machine, IRQ_T2);
            via->t2_counter = (uint16_t)((value << 8) | via->t2_latch_low);
            via->t2_started = machine->cpu.insn_count;
            via->t2_armed = true;
            timerSet(machine, TIMER_VIA_T2, ticksToInstructions(machine, (uint64_t)via->t2_counter + 1));
            break;
        case VIA_SHIFT:
            via->shift = value;
            lower(machine, IRQ_SHIFT);
            break;
        case VIA_AUX_CONTROL:
            via->aux_control = value & ACR_IMPLEMENTED;
            break;
        case VIA_PERIPHERAL_CONTROL:
            via->peripheral_control = value;
            break;
        case VIA_INTERRUPT_FLAGS:
            lower(machine, value & 0x7F);
            break;
        case VIA_INTERRUPT_ENABLE:
        default:
            if (value & 0x80) {
                via->interrupt_enable |= value & 0x7F;
            } else {
                via->interrupt_enable &= ~value;
            }
            updateInterrupt(machine);
            break;
    }
}

void viaTimerFired(Gossamer* machine, TimerId id)
{
    Via* via = &machine->via;
    switch (id) {
        case TIMER_VIA_T1: {
            const uint64_t reached = via->t1_started + ticksToInstructions(machine, (uint64_t)via->t1_counter + 2);
            if (via->aux_control & ACR_T1_CONTINUOUS) {
                startT1(machine, reached);
            } else {
                // One shot: the counter goes on down from FFFF without another interrupt
                via->t1_counter = 0xFFFF;
                via->t1_started = reached;
            }
            raise(machine, IRQ_T1);
            break;
        }
        case TIMER_VIA_T2:
            if (via->t2_armed) {
                via->t2_armed = false;
                raise(machine, IRQ_T2);
            }
            break;
        case TIMER_VIA_SHIFT:
            raise(machine, IRQ_SHIFT);
            break;
        default:
            break;
    }
}

void viaShiftDone(Gossamer* machine, uint32_t delay_microseconds)
{
    timerSet(machine, TIMER_VIA_SHIFT, microseconds(machine, delay_microseconds));
}

void cudaReset(Gossamer* machine)
{
    Cuda* cuda = &machine->cuda;
    cuda->tip = true;
    cuda->byteack = true;
    cuda->treq = true;
    cuda->sync_state = false;
    cuda->in_count = 0;
    cuda->out_count = 0;
    cuda->out_position = 0;
    cuda->open_ended = false;
    cuda->tail = CUDA_TAIL_ZERO;
    cuda->autopoll_rate = DEFAULT_AUTOPOLL_RATE;
    cuda->device_bitmap = 0;
    cuda->file_server = false;
    cuda->power_messages = false;
    stopUnaskedPackets(cuda);
    cuda->time_base = machine->host.time_of_day != nullptr ? machine->host.time_of_day(machine->host.opaque) : 0;
    cuda->time_offset = 0;
    cuda->time_started = machine->cpu.insn_count;
    cuda->last_second = cuda->time_base;
    timerSet(machine, TIMER_CUDA_POLL, microseconds(machine, (uint64_t)cuda->autopoll_rate * 1000));
}

void cudaLinesChanged(Gossamer* machine, bool tip, bool byteack)
{
    Cuda* cuda = &machine->cuda;
    Via* via = &machine->via;
    if (tip == cuda->tip && byteack == cuda->byteack) {
        return;
    }
    cuda->tip = tip;
    cuda->byteack = byteack;

    if (tip) {
        if (byteack) {
            // Both lines up: the transaction is over. If the host sent a packet, act on it and ask
            // to send the response.
            setTreq(machine, true);
            if (cuda->sync_state) {
                stopUnaskedPackets(cuda);
                cuda->sync_state = false;
            }
            if (cuda->in_count > 0) {
                processPacket(machine);
                timerSet(machine, TIMER_CUDA_TREQ, microseconds(machine, DELAY_TREQ));
            }
            cuda->in_count = 0;
        } else {
            // BYTEACK alone: the host wants to resynchronise
            setTreq(machine, false);
            cuda->in_count = 0;
            cuda->out_count = 0;
            cuda->sync_state = true;
        }
        viaShiftDone(machine, DELAY_IDLE);
        return;
    }
    // TIP down: each change of a line moves one byte
    if (via->aux_control & ACR_SHIFT_OUT) {
        if (cuda->in_count < CUDA_IN_SIZE) {
            cuda->in_buffer[cuda->in_count++] = via->shift;
        }
        viaShiftDone(machine, DELAY_RECEIVED);
    } else {
        sendByte(machine);
        viaShiftDone(machine, DELAY_SENT);
    }
}

void cudaTimerFired(Gossamer* machine, TimerId id)
{
    if (id == TIMER_CUDA_TREQ) {
        setTreq(machine, false);
    } else if (id == TIMER_CUDA_POLL) {
        poll(machine);
    }
}

}  // namespace Emu68::PPC
