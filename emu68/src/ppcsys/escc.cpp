/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The serial communications controller (a Z85C30 cell), as far as a polled console needs it: the
// register pointer, write registers that read back, a transmitter that is always ready and hands
// each character to the host, and a receiver that asks the host for one. No interrupts, no baud
// rate, no DMA. Of the synchronous modes only what LocalTalk's driver asks before it sends: a channel
// in a synchronous mode has an idle line (the receiver hunts for a flag and finds none, no abort), and
// what it sends goes nowhere (docs/ppc/07-macos9.md section 2).

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

namespace Emu68::PPC {

namespace {

// Register numbers as Heathrow presents them
constexpr uint32_t PORT_B_COMMAND = 0;
constexpr uint32_t PORT_B_DATA = 1;
constexpr uint32_t PORT_A_COMMAND = 2;
constexpr uint32_t PORT_A_DATA = 3;

constexpr uint8_t WR0_POINTER_MASK = 0x07;
constexpr uint8_t WR0_COMMAND_MASK = 0x38;
constexpr uint8_t WR0_POINT_HIGH = 0x08;
constexpr uint8_t WR9_RESET_MASK = 0xC0;
constexpr uint8_t WR9_RESET_B = 0x40;
constexpr uint8_t WR9_RESET_A = 0x80;

constexpr uint8_t RR0_RX_AVAILABLE = 0x01;
constexpr uint8_t RR0_TX_EMPTY = 0x04;
constexpr uint8_t RR0_DCD = 0x08;
constexpr uint8_t RR0_SYNC_HUNT = 0x10;
constexpr uint8_t RR0_CTS = 0x20;
constexpr uint8_t RR0_TX_UNDERRUN = 0x40;
constexpr uint8_t RR1_ALL_SENT = 0x01;
constexpr uint8_t RR1_RESET_VALUE = 0x06;
constexpr uint8_t WR4_STOP_BITS_MASK = 0x0C;     // 0: a synchronous mode (SDLC for LocalTalk)

// A channel in a synchronous mode: LocalTalk on the port, with nothing connected to it
bool isSynchronous(const EsccChannel* channel)
{
    return (channel->write_registers[4] & WR4_STOP_BITS_MASK) == 0;
}

void resetChannel(EsccChannel* channel)
{
    memset(channel, 0, sizeof(*channel));
    channel->received = -1;
    channel->write_registers[4] = 0x04;
    channel->write_registers[11] = 0x08;
    channel->write_registers[15] = 0xF8;
}

bool receiveReady(Gossamer* machine, int index)
{
    EsccChannel* channel = &machine->escc.channels[index];
    if (channel->received < 0 && machine->host.serial_in != nullptr) {
        channel->received = machine->host.serial_in(machine->host.opaque, index);
    }
    return channel->received >= 0;
}

uint8_t receive(Gossamer* machine, int index)
{
    EsccChannel* channel = &machine->escc.channels[index];
    const uint8_t value = receiveReady(machine, index) ? (uint8_t)channel->received : 0;
    channel->received = -1;
    return value;
}

void transmit(Gossamer* machine, int index, uint8_t value)
{
    if (isSynchronous(&machine->escc.channels[index])) {
        return;     // a LocalTalk frame, to a network that is not there
    }
    if (machine->host.serial_out != nullptr) {
        machine->host.serial_out(machine->host.opaque, index, value);
    }
}

uint8_t readRegister(Gossamer* machine, int index)
{
    Escc* escc = &machine->escc;
    EsccChannel* channel = &escc->channels[index];
    const uint8_t reg = channel->pointer;
    channel->pointer = 0;
    switch (reg) {
        case 0:
        case 4:
            if (isSynchronous(channel)) {
                // The receiver hunts for a flag on a silent line: LocalTalk reads this as "free to send"
                return RR0_TX_EMPTY | RR0_TX_UNDERRUN | RR0_DCD | RR0_CTS | RR0_SYNC_HUNT;
            }
            return RR0_TX_EMPTY | RR0_TX_UNDERRUN | RR0_DCD | RR0_CTS |
                   (receiveReady(machine, index) ? RR0_RX_AVAILABLE : 0);
        case 1:
        case 5:
            return RR1_RESET_VALUE | RR1_ALL_SENT;
        case 2:
        case 6:
            return escc->interrupt_vector;
        case 3:
        case 7:
        case 10:
            return 0;       // nothing pending
        case 8:
            return receive(machine, index);
        default:
            return channel->write_registers[reg];   // 9 and 11 and up give back what was written
    }
}

void writeRegister(Gossamer* machine, int index, uint8_t value)
{
    Escc* escc = &machine->escc;
    EsccChannel* channel = &escc->channels[index];
    const uint8_t reg = channel->pointer;
    if (reg == 0) {
        channel->pointer = value & WR0_POINTER_MASK;
        if ((value & WR0_COMMAND_MASK) == WR0_POINT_HIGH) {
            channel->pointer |= 8;
        }
        return;
    }
    channel->pointer = 0;
    switch (reg) {
        case 2:
            escc->interrupt_vector = value;
            break;
        case 8:
            transmit(machine, index, value);
            break;
        case 9:
            if ((value & WR9_RESET_MASK) == WR9_RESET_MASK) {
                resetChannel(&escc->channels[0]);
                resetChannel(&escc->channels[1]);
            } else if ((value & WR9_RESET_MASK) == WR9_RESET_A) {
                resetChannel(&escc->channels[0]);
            } else if ((value & WR9_RESET_MASK) == WR9_RESET_B) {
                resetChannel(&escc->channels[1]);
            }
            escc->master_interrupt = value & (uint8_t)~WR9_RESET_MASK;
            escc->channels[0].write_registers[9] = escc->master_interrupt;
            escc->channels[1].write_registers[9] = escc->master_interrupt;
            break;
        default:
            channel->write_registers[reg] = value;
            break;
    }
}

}  // namespace

void esccReset(Gossamer* machine)
{
    Escc* escc = &machine->escc;
    memset(escc, 0, sizeof(*escc));
    resetChannel(&escc->channels[0]);
    resetChannel(&escc->channels[1]);
}

uint8_t esccRead(Gossamer* machine, uint32_t reg)
{
    switch (reg) {
        case PORT_B_COMMAND:
            return readRegister(machine, 1);
        case PORT_B_DATA:
            return receive(machine, 1);
        case PORT_A_COMMAND:
            return readRegister(machine, 0);
        case PORT_A_DATA:
            return receive(machine, 0);
        default:
            return 0;       // the enhancement and LocalTalk registers
    }
}

void esccWrite(Gossamer* machine, uint32_t reg, uint8_t value)
{
    switch (reg) {
        case PORT_B_COMMAND:
            writeRegister(machine, 1, value);
            break;
        case PORT_B_DATA:
            transmit(machine, 1, value);
            break;
        case PORT_A_COMMAND:
            writeRegister(machine, 0, value);
            break;
        case PORT_A_DATA:
            transmit(machine, 0, value);
            break;
        default:
            break;
    }
}

}  // namespace Emu68::PPC
