/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// Heathrow's descriptor-based DMA channels, 256 bytes of little-endian registers each. A channel runs
// a program of 16-byte command descriptors that the driver has put in memory: each names a stretch of
// memory to fill from the device or to send to it, and may interrupt, branch or wait depending on the
// channel's status. The IDE channels (0xB and 0xC) and the SCSI cell's (0) have a device behind them here. The
// serial ports' four (4 to 7) run their programs as Heathrow's do with nothing plugged in: what is sent goes
// nowhere, nothing ever arrives, and a FLUSH writes the waiting input command's status back, which Mac OS 9.2.2's
// serial driver waits for (docs/ppc/03-disk.md section 13). The others keep their registers and never become
// active, which is what their idle cells need.
// Nothing here takes time: a transfer happens as soon as both the program and the device are ready. Only an
// IDE channel's interrupt waits, for the drive's own interrupt (interrupt() below).

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

#include "emu68/ppc/memory.hpp"

namespace Emu68::PPC {

namespace {

// Registers, as indices of 32-bit words
constexpr uint32_t REG_CONTROL = 0;
constexpr uint32_t REG_STATUS = 1;
constexpr uint32_t REG_COMMAND_POINTER = 3;
constexpr uint32_t REG_INTERRUPT_SELECT = 4;
constexpr uint32_t REG_BRANCH_SELECT = 5;
constexpr uint32_t REG_WAIT_SELECT = 6;

constexpr uint32_t STATUS_RUN = 0x8000;
constexpr uint32_t STATUS_PAUSE = 0x4000;
constexpr uint32_t STATUS_FLUSH = 0x2000;
constexpr uint32_t STATUS_WAKE = 0x1000;
constexpr uint32_t STATUS_DEAD = 0x0800;
constexpr uint32_t STATUS_ACTIVE = 0x0400;
constexpr uint32_t STATUS_BRANCH_TAKEN = 0x0100;
constexpr uint32_t STATUS_DEVICE_BITS = 0x00FF;
constexpr uint32_t STATUS_WRITABLE = STATUS_RUN | STATUS_PAUSE | STATUS_FLUSH | STATUS_WAKE | STATUS_DEVICE_BITS;

// A command descriptor: a 16-bit count and a 16-bit command word, an address, a word that depends on
// the command (the branch address), then the residual count and the status the channel writes back
constexpr uint32_t DESCRIPTOR_SIZE = 16;
constexpr uint32_t DESCRIPTOR_COUNT = 0;
constexpr uint32_t DESCRIPTOR_COMMAND = 2;
constexpr uint32_t DESCRIPTOR_ADDRESS = 4;
constexpr uint32_t DESCRIPTOR_DEPENDENT = 8;
constexpr uint32_t DESCRIPTOR_RESIDUAL = 12;
constexpr uint32_t DESCRIPTOR_STATUS = 14;

constexpr uint32_t CMD_OUTPUT_MORE = 0;
constexpr uint32_t CMD_OUTPUT_LAST = 1;
constexpr uint32_t CMD_INPUT_MORE = 2;
constexpr uint32_t CMD_INPUT_LAST = 3;
constexpr uint32_t CMD_STORE_QUAD = 4;
constexpr uint32_t CMD_LOAD_QUAD = 5;
constexpr uint32_t CMD_NOP = 6;
constexpr uint32_t CMD_STOP = 7;

// The serial ports' channels: transmit and receive for port A, then for port B. Their interrupts at Heathrow have
// the same numbers.
constexpr int DBDMA_SCC_FIRST = 4;
constexpr int DBDMA_SCC_LAST = 7;

constexpr uint32_t KEY_SYSTEM = 6;              // STORE_QUAD and LOAD_QUAD: system memory

// A program that branches round and round without moving data is cut off after this many commands
// in one go; it goes on when the channel is next touched
constexpr int MAX_COMMANDS_PER_RUN = 4096;

uint32_t readLittle(Cpu* cpu, uint32_t address, int size)
{
    uint32_t value = 0;
    for (int i = size - 1; i >= 0; i--) {
        value = (value << 8) | physicalRead(cpu, address + i, 1);
    }
    return value;
}

void writeLittle(Cpu* cpu, uint32_t address, int size, uint32_t value)
{
    for (int i = 0; i < size; i++) {
        physicalWrite(cpu, address + i, 1, (value >> (i * 8)) & 0xFF);
    }
}

uint32_t statusOf(const DbdmaChannel* channel)
{
    uint32_t status = channel->status & ~STATUS_ACTIVE;
    const bool running = (status & STATUS_RUN) && !(status & (STATUS_PAUSE | STATUS_DEAD)) && !channel->stopped;
    return status | (running ? STATUS_ACTIVE : 0);
}

// The interrupt, branch and wait fields of a command: 0 never, 1 when the selected status bits have
// the selected values, 2 when they do not, 3 always. A select register has the mask in bits 16 to 23
// and the values in bits 0 to 7.
bool condition(const DbdmaChannel* channel, uint32_t field, uint32_t select)
{
    const uint32_t mask = (select >> 16) & STATUS_DEVICE_BITS;
    const bool met = (channel->status & mask) == (select & mask);
    switch (field & 3) {
        case 0:
            return false;
        case 1:
            return met;
        case 2:
            return !met;
        default:
            return true;
    }
}

bool isSerial(int number)
{
    return number >= DBDMA_SCC_FIRST && number <= DBDMA_SCC_LAST;
}

// The device behind a channel takes or gives up to `count` bytes; 0 when it is not ready to
uint32_t deviceTransfer(Gossamer* machine, int number, bool to_memory, uint32_t address, uint32_t count)
{
    if (number == DBDMA_IDE0 || number == DBDMA_IDE1) {
        return ataDmaTransfer(machine, number - DBDMA_IDE0, to_memory, address, count);
    }
    if (number == DBDMA_MESH) {
        return meshDmaTransfer(machine, to_memory, address, count);
    }
    if (isSerial(number)) {
        return to_memory ? 0 : count;           // nothing arrives; what is sent goes nowhere
    }
    return 0;
}

bool hasDevice(int number)
{
    return number == DBDMA_IDE0 || number == DBDMA_IDE1 || number == DBDMA_MESH || isSerial(number);
}

int irqOf(int number)
{
    if (isSerial(number)) {
        return number;
    }
    return number == DBDMA_MESH ? IRQ_DMA_MESH : number == DBDMA_IDE1 ? IRQ_DMA_IDE1 : IRQ_DMA_IDE0;
}

// A command's interrupt. The drive's data have all moved already, but in machine time the transfer ends with
// the drive's own interrupt, a little later (ata.cpp), and a real channel cannot finish before it; raised at
// once, it reached the ROM's ATA Manager mid-command and Mac OS 9 died with a bus error (docs/ppc/07-macos9.md
// section 7). So an IDE channel's interrupt waits for the drive's.
void interrupt(Gossamer* machine, int number)
{
    const bool ide = number == DBDMA_IDE0 || number == DBDMA_IDE1;
    if (ide && ataInterruptPending(machine, number - DBDMA_IDE0)) {
        machine->dbdma.channels[number].interrupt_held = true;
        return;
    }
    heathrowSetIrq(machine, irqOf(number), true);
}

void writeBack(Gossamer* machine, DbdmaChannel* channel, uint32_t count)
{
    Cpu* cpu = &machine->cpu;
    writeLittle(cpu, channel->command_pointer + DESCRIPTOR_RESIDUAL, 2, count - channel->done);
    writeLittle(cpu, channel->command_pointer + DESCRIPTOR_STATUS, 2, statusOf(channel));
}

void run(Gossamer* machine, int number)
{
    DbdmaChannel* channel = &machine->dbdma.channels[number];
    Cpu* cpu = &machine->cpu;
    for (int commands = 0; commands < MAX_COMMANDS_PER_RUN; commands++) {
        if (!(statusOf(channel) & STATUS_ACTIVE)) {
            return;
        }
        const uint32_t pointer = channel->command_pointer;
        const uint32_t count = readLittle(cpu, pointer + DESCRIPTOR_COUNT, 2);
        const uint32_t word = readLittle(cpu, pointer + DESCRIPTOR_COMMAND, 2);
        const uint32_t address = readLittle(cpu, pointer + DESCRIPTOR_ADDRESS, 4);
        const uint32_t dependent = readLittle(cpu, pointer + DESCRIPTOR_DEPENDENT, 4);
        const uint32_t code = word >> 12;
        const uint32_t key = (word >> 8) & 7;
        switch (code) {
            case CMD_OUTPUT_MORE:
            case CMD_OUTPUT_LAST:
            case CMD_INPUT_MORE:
            case CMD_INPUT_LAST:
                if (channel->done < count) {
                    const bool to_memory = code == CMD_INPUT_MORE || code == CMD_INPUT_LAST;
                    channel->done += deviceTransfer(machine, number, to_memory, address + channel->done,
                                                    count - channel->done);
                    if (channel->done < count) {
                        return;         // the device has no more for now: ataDmaTransfer's caller kicks
                    }
                }
                break;
            case CMD_STORE_QUAD:
            case CMD_LOAD_QUAD: {
                // Moves 1, 2 or 4 bytes between the descriptor and memory
                const int size = (count & 4) ? 4 : ((count & 2) ? 2 : 1);
                if (key != KEY_SYSTEM) {
                    channel->status |= STATUS_DEAD;
                    return;
                }
                if (code == CMD_STORE_QUAD) {
                    writeLittle(cpu, address, size, dependent);
                } else {
                    writeLittle(cpu, pointer + DESCRIPTOR_DEPENDENT, 4, readLittle(cpu, address, size));
                }
                channel->done = count;
                break;
            }
            case CMD_NOP:
                channel->done = count;
                break;
            case CMD_STOP:
                channel->stopped = true;
                return;
            default:
                machineLog(machine, "dbdma: channel % has command word % at %", (uint32_t)number, word, pointer);
                channel->status |= STATUS_DEAD;
                return;
        }
        if (condition(channel, word, channel->wait_select)) {
            return;                     // looked at again when the channel is next touched
        }
        writeBack(machine, channel, count);
        if (condition(channel, word >> 4, channel->interrupt_select)) {
            interrupt(machine, number);
        }
        // STORE_QUAD and LOAD_QUAD have no branch: their dependent word is the data
        const bool may_branch = code != CMD_STORE_QUAD && code != CMD_LOAD_QUAD;
        if (may_branch && condition(channel, word >> 2, channel->branch_select)) {
            channel->command_pointer = dependent;
            channel->status |= STATUS_BRANCH_TAKEN;
        } else {
            channel->command_pointer = pointer + DESCRIPTOR_SIZE;
            channel->status &= ~STATUS_BRANCH_TAKEN;
        }
        channel->done = 0;
    }
}

void controlWrite(Gossamer* machine, int number, uint32_t value)
{
    DbdmaChannel* channel = &machine->dbdma.channels[number];
    // The upper half says which of the bits in the lower half are to be changed
    const uint32_t mask = (value >> 16) & STATUS_WRITABLE;
    const uint32_t before = channel->status;
    channel->status = (before & ~mask) | (value & mask);
    if (!hasDevice(number)) {
        return;
    }
    if (!(channel->status & STATUS_RUN)) {
        // Stopping the channel clears what it has collected
        channel->status &= ~(STATUS_DEAD | STATUS_BRANCH_TAKEN | STATUS_WAKE | STATUS_FLUSH);
        channel->stopped = false;
        channel->done = 0;
        return;
    }
    if (!(before & STATUS_RUN)) {
        channel->stopped = false;
        channel->done = 0;
    }
    if (channel->status & STATUS_WAKE) {
        channel->status &= ~STATUS_WAKE;
        channel->stopped = false;
    }
    if (channel->status & STATUS_FLUSH) {
        // What has been moved so far of the command in hand goes into its descriptor; a serial channel's waiting
        // input command is written back even when nothing has come, as Heathrow's is
        channel->status &= ~STATUS_FLUSH;
        if (channel->done != 0 || (isSerial(number) && (statusOf(channel) & STATUS_ACTIVE))) {
            const uint32_t count = readLittle(&machine->cpu, channel->command_pointer + DESCRIPTOR_COUNT, 2);
            writeBack(machine, channel, count);
        }
    }
    run(machine, number);
}

uint32_t* storedRegister(DbdmaChannel* channel, uint32_t reg)
{
    switch (reg) {
        case REG_COMMAND_POINTER:
            return &channel->command_pointer;
        case REG_INTERRUPT_SELECT:
            return &channel->interrupt_select;
        case REG_BRANCH_SELECT:
            return &channel->branch_select;
        case REG_WAIT_SELECT:
            return &channel->wait_select;
        default:
            return reg < DBDMA_REGISTERS ? &channel->other[reg] : nullptr;
    }
}

}  // namespace

void dbdmaReset(Gossamer* machine)
{
    memset(&machine->dbdma, 0, sizeof(machine->dbdma));
}

void dbdmaKick(Gossamer* machine, int number)
{
    run(machine, number);
}

void dbdmaDeviceDone(Gossamer* machine, int number)
{
    DbdmaChannel* channel = &machine->dbdma.channels[number];
    if (channel->interrupt_held) {
        channel->interrupt_held = false;
        heathrowSetIrq(machine, irqOf(number), true);
    }
}

uint32_t dbdmaRead(Gossamer* machine, uint32_t offset, int size)
{
    const int number = (offset >> 8) & (DBDMA_CHANNELS - 1);
    DbdmaChannel* channel = &machine->dbdma.channels[number];
    const uint32_t reg = (offset & 0xFF) >> 2;
    uint32_t value = 0;
    if (reg == REG_STATUS) {
        value = hasDevice(number) ? statusOf(channel) : 0;
    } else if (reg != REG_CONTROL) {
        const uint32_t* stored = storedRegister(channel, reg);
        value = stored != nullptr ? *stored : 0;
    }
    return LE_REGISTER_READ(value, offset & 3, size);
}

void dbdmaWrite(Gossamer* machine, uint32_t offset, int size, uint32_t bus_value)
{
    const int number = (offset >> 8) & (DBDMA_CHANNELS - 1);
    DbdmaChannel* channel = &machine->dbdma.channels[number];
    const uint32_t reg = (offset & 0xFF) >> 2;
    if (reg == REG_CONTROL) {
        controlWrite(machine, number, LE_REGISTER_WRITE(0, offset & 3, size, bus_value));
        return;
    }
    if (reg == REG_STATUS) {
        return;         // read-only
    }
    if (reg == REG_COMMAND_POINTER && (statusOf(channel) & STATUS_ACTIVE) && hasDevice(number)) {
        return;         // not while the program runs
    }
    uint32_t* stored = storedRegister(channel, reg);
    if (stored != nullptr) {
        *stored = LE_REGISTER_WRITE(*stored, offset & 3, size, bus_value);
    }
}

}  // namespace Emu68::PPC
