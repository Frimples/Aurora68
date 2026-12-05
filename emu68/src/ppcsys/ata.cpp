/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// Heathrow's two IDE channels and the ATA hard disks on them (the CD-ROM drives' packet commands are in
// atapi.cpp). A disk is whatever the host says it has: GossamerHost::disk_blocks gives the size of disk
// 0 to 3 (channel times two plus the unit), disk_kind says which are CD-ROM drives, and disk_read and
// disk_write move 512-byte blocks. The registers are a byte every 16 bytes: 0 data, 1
// error and features, 2 sector count, 3 to 5 the address, 6 device, 7 status and command, 0x16 the
// alternate status and device control, 0x20 Heathrow's own timing register. Data is moved either
// through the data register (PIO) or by the channel's DBDMA engine (dbdma.cpp), which calls
// ataDmaTransfer for each stretch of memory its program names.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

#include "emu68/ppc/memory.hpp"

namespace Emu68::PPC {

namespace {

constexpr uint32_t REG_DATA = 0x00;
constexpr uint32_t REG_ERROR = 0x01;            // features when written
constexpr uint32_t REG_SECTOR_COUNT = 0x02;
constexpr uint32_t REG_LBA_LOW = 0x03;
constexpr uint32_t REG_LBA_MID = 0x04;
constexpr uint32_t REG_LBA_HIGH = 0x05;
constexpr uint32_t REG_DEVICE = 0x06;
constexpr uint32_t REG_STATUS = 0x07;           // command when written
constexpr uint32_t REG_ALT_STATUS = 0x16;       // device control when written
constexpr uint32_t REG_TIMING = 0x20;

constexpr uint8_t STATUS_BUSY = 0x80;
constexpr uint8_t STATUS_READY = 0x40;
constexpr uint8_t STATUS_SEEK_COMPLETE = 0x10;
constexpr uint8_t STATUS_DATA_REQUEST = 0x08;
constexpr uint8_t STATUS_ERROR = 0x01;
constexpr uint8_t STATUS_IDLE = STATUS_READY | STATUS_SEEK_COMPLETE;

constexpr uint8_t ERROR_ABORTED = 0x04;
constexpr uint8_t ERROR_NOT_FOUND = 0x10;
constexpr uint8_t ERROR_UNCORRECTABLE = 0x40;
constexpr uint8_t DIAGNOSTIC_PASSED = 0x01;

constexpr uint8_t DEVICE_UNIT = 0x10;
constexpr uint8_t DEVICE_LBA = 0x40;

constexpr uint8_t CONTROL_NO_INTERRUPT = 0x02;
constexpr uint8_t CONTROL_RESET = 0x04;

constexpr uint8_t CMD_RECALIBRATE = 0x10;       // 10 to 1F
constexpr uint8_t CMD_READ_SECTORS = 0x20;      // 21: without retries
constexpr uint8_t CMD_WRITE_SECTORS = 0x30;
constexpr uint8_t CMD_READ_VERIFY = 0x40;
constexpr uint8_t CMD_SEEK = 0x70;              // 70 to 7F
constexpr uint8_t CMD_DIAGNOSTIC = 0x90;
constexpr uint8_t CMD_INIT_PARAMETERS = 0x91;
constexpr uint8_t CMD_READ_MULTIPLE = 0xC4;
constexpr uint8_t CMD_WRITE_MULTIPLE = 0xC5;
constexpr uint8_t CMD_SET_MULTIPLE = 0xC6;
constexpr uint8_t CMD_READ_DMA = 0xC8;
constexpr uint8_t CMD_WRITE_DMA = 0xCA;
constexpr uint8_t CMD_STANDBY_IMMEDIATE = 0xE0;
constexpr uint8_t CMD_IDLE_IMMEDIATE = 0xE1;
constexpr uint8_t CMD_STANDBY = 0xE2;
constexpr uint8_t CMD_IDLE = 0xE3;
constexpr uint8_t CMD_CHECK_POWER = 0xE5;
constexpr uint8_t CMD_SLEEP = 0xE6;
constexpr uint8_t CMD_FLUSH_CACHE = 0xE7;
constexpr uint8_t CMD_IDENTIFY = 0xEC;
constexpr uint8_t CMD_SET_FEATURES = 0xEF;

constexpr uint8_t FEATURE_SET_TRANSFER_MODE = 0x03;
constexpr uint8_t POWER_MODE_ACTIVE = 0xFF;

// The geometry a disk announces: 16 heads and 63 sectors, and as many cylinders as ATA allows
constexpr uint32_t DEFAULT_HEADS = 16;
constexpr uint32_t DEFAULT_SECTORS = 63;
constexpr uint32_t MAX_CYLINDERS = 16383;
constexpr uint32_t MAX_LBA28 = 0x0FFFFFFF;
constexpr uint8_t MAX_MULTIPLE = 16;

// No drive on a channel: the data lines float high except bit 7, which the board pulls down so that
// the status register never reads as busy
constexpr uint32_t NO_DRIVE = 0xFF7F;

// The interrupt follows the event it reports by this long, as it does behind a real drive's electronics;
// a driver that arms its completion routine after writing the command has it armed by then
constexpr uint32_t INTERRUPT_DELAY_MICROSECONDS = 20;

AtaDrive* selectedDrive(AtaChannel* channel)
{
    return &channel->drives[(channel->device & DEVICE_UNIT) ? 1 : 0];
}

int channelIndex(Gossamer* machine, const AtaChannel* channel)
{
    return (int)(channel - machine->ata.channels);
}

void updateInterrupt(Gossamer* machine, AtaChannel* channel)
{
    const bool level = channel->interrupt && !(channel->control & CONTROL_NO_INTERRUPT);
    heathrowSetIrq(machine, IRQ_IDE0 + channelIndex(machine, channel), level);
}

void raiseInterrupt(Gossamer* machine, AtaChannel* channel)
{
    ataInterrupt(machine, channelIndex(machine, channel));
}

void clearInterrupt(Gossamer* machine, AtaChannel* channel)
{
    const int index = channelIndex(machine, channel);
    timerCancel(machine, (TimerId)(TIMER_ATA_0 + index));
    channel->interrupt = false;
    updateInterrupt(machine, channel);
    // The host has looked at the status before the interrupt came: the command is over for it, and so is the
    // DMA channel's wait for it
    dbdmaDeviceDone(machine, DBDMA_IDE0 + index);
}

void finish(Gossamer* machine, AtaChannel* channel, AtaDrive* drive)
{
    channel->phase = ATA_IDLE;
    drive->status = STATUS_IDLE;
    drive->error = 0;
    raiseInterrupt(machine, channel);
}

void fail(Gossamer* machine, AtaChannel* channel, AtaDrive* drive, uint8_t error)
{
    channel->phase = ATA_IDLE;
    drive->status = STATUS_IDLE | STATUS_ERROR;
    drive->error = error;
    raiseInterrupt(machine, channel);
}

bool hostRead(Gossamer* machine, AtaChannel* channel, uint32_t block)
{
    const GossamerHost* host = &machine->host;
    const int disk = channelIndex(machine, channel) * ATA_DRIVES + ((channel->device & DEVICE_UNIT) ? 1 : 0);
    return host->disk_read != nullptr && host->disk_read(host->opaque, disk, block, 1, channel->buffer);
}

bool hostWrite(Gossamer* machine, AtaChannel* channel, uint32_t block)
{
    const GossamerHost* host = &machine->host;
    const int disk = channelIndex(machine, channel) * ATA_DRIVES + ((channel->device & DEVICE_UNIT) ? 1 : 0);
    return host->disk_write != nullptr && host->disk_write(host->opaque, disk, block, 1, channel->buffer);
}

// The address in the registers as a block number; false when it is not on the disk
bool blockAddress(const AtaChannel* channel, const AtaDrive* drive, uint32_t* block)
{
    if (channel->device & DEVICE_LBA) {
        *block = ((uint32_t)(channel->device & 0x0F) << 24) | ((uint32_t)channel->lba_high << 16) |
                 ((uint32_t)channel->lba_mid << 8) | channel->lba_low;
    } else {
        const uint32_t cylinder = ((uint32_t)channel->lba_high << 8) | channel->lba_mid;
        const uint32_t head = channel->device & 0x0F;
        if (channel->lba_low == 0 || channel->lba_low > drive->sectors || head >= drive->heads) {
            return false;
        }
        *block = (cylinder * drive->heads + head) * drive->sectors + channel->lba_low - 1;
    }
    return *block < drive->blocks;
}

// Puts a block number into the address registers, as a drive does with the last block it handled
void setBlockAddress(AtaChannel* channel, const AtaDrive* drive, uint32_t block)
{
    if (channel->device & DEVICE_LBA) {
        channel->lba_low = (uint8_t)block;
        channel->lba_mid = (uint8_t)(block >> 8);
        channel->lba_high = (uint8_t)(block >> 16);
        channel->device = (uint8_t)((channel->device & 0xF0) | ((block >> 24) & 0x0F));
    } else {
        const uint32_t track = block / drive->sectors;
        const uint32_t cylinder = track / drive->heads;
        channel->lba_low = (uint8_t)(block % drive->sectors + 1);
        channel->lba_mid = (uint8_t)cylinder;
        channel->lba_high = (uint8_t)(cylinder >> 8);
        channel->device = (uint8_t)((channel->device & 0xF0) | (track % drive->heads));
    }
}

void putWord(uint8_t* data, int word, uint32_t value)
{
    data[word * 2] = (uint8_t)value;
    data[word * 2 + 1] = (uint8_t)(value >> 8);
}

// A string of IDENTIFY DEVICE: padded with spaces, the first character in the high byte of each word
void putString(uint8_t* data, int first_word, int words, const char* text)
{
    bool ended = false;
    for (int i = 0; i < words * 2; i++) {
        ended = ended || text[i] == 0;
        data[first_word * 2 + (i ^ 1)] = ended ? ' ' : (uint8_t)text[i];
    }
}

void identify(const AtaDrive* drive, uint8_t* data)
{
    memset(data, 0, ATA_SECTOR_SIZE);
    const uint32_t per_cylinder = DEFAULT_HEADS * DEFAULT_SECTORS;
    const uint32_t cylinders = drive->blocks / per_cylinder > MAX_CYLINDERS ? MAX_CYLINDERS
                                                                             : drive->blocks / per_cylinder;
    const uint32_t current_cylinders = drive->blocks / ((uint32_t)drive->heads * drive->sectors);
    const uint32_t current_capacity = current_cylinders * drive->heads * drive->sectors;
    putWord(data, 0, 0x0040);                   // a fixed disk
    putWord(data, 1, cylinders);
    putWord(data, 3, DEFAULT_HEADS);
    putWord(data, 6, DEFAULT_SECTORS);
    putString(data, 10, 10, "AURORA00000000000001");
    putString(data, 23, 4, "1.0");
    putString(data, 27, 20, "AuroraPPC ATA disk");
    putWord(data, 47, 0x8000 | MAX_MULTIPLE);
    putWord(data, 49, 0x0B00);                  // LBA, DMA, IORDY
    putWord(data, 51, 0x0200);                  // PIO mode 2
    putWord(data, 52, 0x0200);
    putWord(data, 53, 0x0003);                  // words 54 to 58 and 64 to 70 are valid
    putWord(data, 54, current_cylinders > 0xFFFF ? 0xFFFF : current_cylinders);
    putWord(data, 55, drive->heads);
    putWord(data, 56, drive->sectors);
    putWord(data, 57, current_capacity & 0xFFFF);
    putWord(data, 58, current_capacity >> 16);
    putWord(data, 59, drive->multiple != 0 ? 0x0100 | drive->multiple : 0);
    putWord(data, 60, drive->blocks & 0xFFFF);
    putWord(data, 61, drive->blocks >> 16);
    // Multiword DMA modes 0 to 2, and the one chosen with SET FEATURES
    putWord(data, 63, 0x0007 | ((drive->transfer_mode & 0xF8) == 0x20 ? 0x0100 << (drive->transfer_mode & 7) : 0));
    putWord(data, 64, 0x0003);                  // PIO modes 3 and 4
    putWord(data, 65, 120);                     // cycle times in nanoseconds
    putWord(data, 66, 120);
    putWord(data, 67, 120);
    putWord(data, 68, 120);
    putWord(data, 80, 0x000E);                  // ATA-1 to ATA-3
}

// What the drives show after a reset or the diagnostic command. A packet device is not ready until
// its first command, which is how a host that only looks at the status tells the two kinds apart.
void setSignature(AtaChannel* channel)
{
    channel->device = 0;
    for (int unit = 0; unit < ATA_DRIVES; unit++) {
        channel->drives[unit].status = channel->drives[unit].packet ? 0 : STATUS_IDLE;
        channel->drives[unit].error = DIAGNOSTIC_PASSED;
    }
    channel->phase = ATA_IDLE;
    ataSignature(channel);
}

uint32_t transferCount(const AtaChannel* channel)
{
    return channel->sector_count == 0 ? 256 : channel->sector_count;
}

// The next block of a PIO read is in the buffer and the host may take it
void offerBlock(Gossamer* machine, AtaChannel* channel, AtaDrive* drive)
{
    if (!hostRead(machine, channel, channel->block)) {
        fail(machine, channel, drive, ERROR_UNCORRECTABLE);
        return;
    }
    channel->position = 0;
    if (channel->group_left == 0) {
        channel->group_left = channel->left < channel->group ? channel->left : channel->group;
        drive->status = STATUS_IDLE | STATUS_DATA_REQUEST;
        raiseInterrupt(machine, channel);
    }
}

void startTransfer(Gossamer* machine, AtaChannel* channel, AtaDrive* drive, AtaPhase phase, uint32_t group)
{
    uint32_t block;
    const uint32_t count = transferCount(channel);
    if (!blockAddress(channel, drive, &block) || count > drive->blocks - block) {
        fail(machine, channel, drive, ERROR_NOT_FOUND);
        return;
    }
    channel->phase = phase;
    channel->block = block;
    channel->left = count;
    channel->group = group;
    channel->group_left = 0;
    channel->position = 0;
    drive->error = 0;
    drive->status = STATUS_IDLE | STATUS_DATA_REQUEST;
    switch (phase) {
        case ATA_PIO_IN:
            offerBlock(machine, channel, drive);
            break;
        case ATA_PIO_OUT:
            channel->group_left = count < group ? count : group;
            break;
        default:
            // The DBDMA channel may have been started already and be waiting for this
            dbdmaKick(machine, DBDMA_IDE0 + channelIndex(machine, channel));
            break;
    }
}

// A block has gone one way or the other: the registers move on, and the command ends with the last
void blockDone(AtaChannel* channel, AtaDrive* drive)
{
    setBlockAddress(channel, drive, channel->block);
    channel->block++;
    channel->left--;
    channel->sector_count = (uint8_t)channel->left;
    channel->position = 0;
    if (channel->group_left != 0) {
        channel->group_left--;
    }
}

uint16_t dataRead(Gossamer* machine, AtaChannel* channel, AtaDrive* drive)
{
    if (channel->phase == ATA_PACKET_IN) {
        return atapiDataRead(machine, channelIndex(machine, channel));
    }
    if (channel->phase != ATA_PIO_IN) {
        return 0;
    }
    const uint8_t* bytes = channel->buffer + channel->position;
    const uint16_t value = (uint16_t)((bytes[0] << 8) | bytes[1]);
    channel->position += 2;
    if (channel->position < ATA_SECTOR_SIZE) {
        return value;
    }
    if (channel->identify) {
        channel->identify = false;
        channel->phase = ATA_IDLE;
        drive->status = STATUS_IDLE;
        return value;
    }
    blockDone(channel, drive);
    if (channel->left == 0) {
        channel->phase = ATA_IDLE;
        drive->status = STATUS_IDLE;
    } else {
        offerBlock(machine, channel, drive);
    }
    return value;
}

void dataWrite(Gossamer* machine, AtaChannel* channel, AtaDrive* drive, uint16_t value)
{
    if (channel->phase == ATA_PACKET_COMMAND || channel->phase == ATA_PACKET_OUT) {
        atapiDataWrite(machine, channelIndex(machine, channel), value);
        return;
    }
    if (channel->phase != ATA_PIO_OUT) {
        return;
    }
    channel->buffer[channel->position] = (uint8_t)(value >> 8);
    channel->buffer[channel->position + 1] = (uint8_t)value;
    channel->position += 2;
    if (channel->position < ATA_SECTOR_SIZE) {
        return;
    }
    if (!hostWrite(machine, channel, channel->block)) {
        fail(machine, channel, drive, ERROR_ABORTED);
        return;
    }
    blockDone(channel, drive);
    if (channel->left == 0) {
        finish(machine, channel, drive);
    } else if (channel->group_left == 0) {
        channel->group_left = channel->left < channel->group ? channel->left : channel->group;
        raiseInterrupt(machine, channel);
    }
}

void command(Gossamer* machine, AtaChannel* channel, AtaDrive* drive, uint8_t code)
{
    channel->identify = false;
    if (machine->ata.log_commands) {
        const uint32_t address = ((uint32_t)channel->lba_high << 16) | ((uint32_t)channel->lba_mid << 8) |
                                 channel->lba_low;
        machineLog(machine, "ata: channel and command %, device, features and count %, address %",
                   ((uint32_t)channelIndex(machine, channel) << 8) | code,
                   ((uint32_t)channel->device << 16) | ((uint32_t)channel->features << 8) | channel->sector_count,
                   address);
    }
    if (code == CMD_DIAGNOSTIC) {
        // Both drives run it, and drive 0 answers for the two
        setSignature(channel);
        raiseInterrupt(machine, channel);
        return;
    }
    if (!drive->present) {
        return;
    }
    if (drive->packet) {
        atapiCommand(machine, channelIndex(machine, channel), code);
        return;
    }
    if ((code & 0xF0) == CMD_RECALIBRATE || (code & 0xF0) == CMD_SEEK) {
        finish(machine, channel, drive);
        return;
    }
    switch (code) {
        case CMD_READ_SECTORS:
        case CMD_READ_SECTORS + 1:
            startTransfer(machine, channel, drive, ATA_PIO_IN, 1);
            break;
        case CMD_WRITE_SECTORS:
        case CMD_WRITE_SECTORS + 1:
            startTransfer(machine, channel, drive, ATA_PIO_OUT, 1);
            break;
        case CMD_READ_MULTIPLE:
        case CMD_WRITE_MULTIPLE:
            if (drive->multiple == 0) {
                fail(machine, channel, drive, ERROR_ABORTED);
            } else {
                startTransfer(machine, channel, drive, code == CMD_READ_MULTIPLE ? ATA_PIO_IN : ATA_PIO_OUT,
                              drive->multiple);
            }
            break;
        case CMD_READ_DMA:
        case CMD_READ_DMA + 1:
            startTransfer(machine, channel, drive, ATA_DMA_IN, 1);
            break;
        case CMD_WRITE_DMA:
        case CMD_WRITE_DMA + 1:
            startTransfer(machine, channel, drive, ATA_DMA_OUT, 1);
            break;
        case CMD_READ_VERIFY:
        case CMD_READ_VERIFY + 1: {
            uint32_t block;
            if (!blockAddress(channel, drive, &block) || transferCount(channel) > drive->blocks - block) {
                fail(machine, channel, drive, ERROR_NOT_FOUND);
            } else {
                setBlockAddress(channel, drive, block + transferCount(channel) - 1);
                finish(machine, channel, drive);
            }
            break;
        }
        case CMD_INIT_PARAMETERS:
            // The translation for addresses given as cylinder, head and sector
            if (channel->sector_count == 0) {
                fail(machine, channel, drive, ERROR_ABORTED);
            } else {
                drive->sectors = channel->sector_count;
                drive->heads = (uint8_t)((channel->device & 0x0F) + 1);
                finish(machine, channel, drive);
            }
            break;
        case CMD_SET_MULTIPLE:
            if (channel->sector_count > MAX_MULTIPLE || (channel->sector_count & (channel->sector_count - 1)) != 0) {
                fail(machine, channel, drive, ERROR_ABORTED);
            } else {
                drive->multiple = channel->sector_count;
                finish(machine, channel, drive);
            }
            break;
        case CMD_IDENTIFY:
            identify(drive, channel->buffer);
            channel->phase = ATA_PIO_IN;
            channel->identify = true;
            channel->position = 0;
            drive->error = 0;
            drive->status = STATUS_IDLE | STATUS_DATA_REQUEST;
            raiseInterrupt(machine, channel);
            break;
        case CMD_SET_FEATURES:
            if (channel->features == FEATURE_SET_TRANSFER_MODE) {
                drive->transfer_mode = channel->sector_count;
            }
            // The other features (caches, read-ahead, power management) have nothing to switch here
            finish(machine, channel, drive);
            break;
        case CMD_CHECK_POWER:
            channel->sector_count = POWER_MODE_ACTIVE;
            finish(machine, channel, drive);
            break;
        case CMD_STANDBY_IMMEDIATE:
        case CMD_IDLE_IMMEDIATE:
        case CMD_STANDBY:
        case CMD_IDLE:
        case CMD_SLEEP:
        case CMD_FLUSH_CACHE:
            finish(machine, channel, drive);
            break;
        default:
            // This includes the packet commands: the signature after a reset already says "not ATAPI"
            if (code != 0xA1 && code != 0x08 && code != 0x00) {
                machineLog(machine, "ata: command % is not modelled (channel %)", code,
                           (uint32_t)channelIndex(machine, channel));
            }
            fail(machine, channel, drive, ERROR_ABORTED);
            break;
    }
}

uint8_t registerRead(Gossamer* machine, AtaChannel* channel, uint32_t reg)
{
    AtaDrive* drive = selectedDrive(channel);
    switch (reg) {
        case REG_ERROR:
            return drive->present ? drive->error : 0;
        case REG_SECTOR_COUNT:
            return channel->sector_count;
        case REG_LBA_LOW:
            return channel->lba_low;
        case REG_LBA_MID:
            return channel->lba_mid;
        case REG_LBA_HIGH:
            return channel->lba_high;
        case REG_DEVICE:
            return channel->device;
        case REG_STATUS:
            clearInterrupt(machine, channel);
            return drive->present ? drive->status : 0;
        case REG_ALT_STATUS:
            // With only one drive on the cable it answers for the other with a status of zero
            return drive->present ? drive->status : 0;
        default:
            return 0;
    }
}

void registerWrite(Gossamer* machine, AtaChannel* channel, uint32_t reg, uint8_t value)
{
    switch (reg) {
        case REG_ERROR:
            channel->features = value;
            break;
        case REG_SECTOR_COUNT:
            channel->sector_count = value;
            channel->signature = false;
            break;
        case REG_LBA_LOW:
            channel->lba_low = value;
            channel->signature = false;
            break;
        case REG_LBA_MID:
            channel->lba_mid = value;
            channel->signature = false;
            break;
        case REG_LBA_HIGH:
            channel->lba_high = value;
            channel->signature = false;
            break;
        case REG_DEVICE:
            channel->device = value;
            if (channel->signature) {
                // Each drive has its own signature; one set of registers serves both here
                ataSignature(channel);
            }
            updateInterrupt(machine, channel);
            break;
        case REG_STATUS:
            clearInterrupt(machine, channel);
            channel->signature = false;
            command(machine, channel, selectedDrive(channel), value);
            break;
        case REG_ALT_STATUS: {
            const uint8_t changed = channel->control ^ value;
            channel->control = value;
            if (changed & CONTROL_RESET) {
                clearInterrupt(machine, channel);
                if (value & CONTROL_RESET) {
                    channel->phase = ATA_IDLE;
                    channel->identify = false;
                    for (int unit = 0; unit < ATA_DRIVES; unit++) {
                        channel->drives[unit].status = STATUS_BUSY;
                    }
                } else {
                    setSignature(channel);
                }
            }
            updateInterrupt(machine, channel);
            break;
        }
        default:
            break;
    }
}

}  // namespace

// Copies between the sector buffer and guest memory: at once where the memory is RAM, a byte at a
// time through the bus where it is not
void ataCopyToGuest(Gossamer* machine, uint32_t address, const uint8_t* data, uint32_t count)
{
    Cpu* cpu = &machine->cpu;
    uint8_t* first = mmuHostPointer(cpu, address, true);
    if (first != nullptr && mmuHostPointer(cpu, address + count - 1, true) == first + count - 1) {
        mmuDmaWritten(cpu, address, count);     // translated code there is thrown away (docs/ppc/08-speed.md)
        memcpy(first, data, count);
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        physicalWrite(cpu, address + i, 1, data[i]);
    }
}

void ataCopyFromGuest(Gossamer* machine, uint32_t address, uint8_t* data, uint32_t count)
{
    Cpu* cpu = &machine->cpu;
    const uint8_t* first = mmuHostPointer(cpu, address, false);
    if (first != nullptr && mmuHostPointer(cpu, address + count - 1, false) == first + count - 1) {
        memcpy(data, first, count);
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        data[i] = (uint8_t)physicalRead(cpu, address + i, 1);
    }
}

void ataInterrupt(Gossamer* machine, int index)
{
    timerSet(machine, (TimerId)(TIMER_ATA_0 + index), microseconds(machine, INTERRUPT_DELAY_MICROSECONDS));
}

void ataSignature(AtaChannel* channel)
{
    const bool packet = channel->drives[(channel->device & DEVICE_UNIT) ? 1 : 0].packet;
    channel->sector_count = 1;
    channel->lba_low = 1;
    channel->lba_mid = packet ? 0x14 : 0;
    channel->lba_high = packet ? 0xEB : 0;
    channel->signature = true;
}

void ataReset(Gossamer* machine)
{
    const GossamerHost* host = &machine->host;
    const bool log_commands = machine->ata.log_commands;
    memset(&machine->ata, 0, sizeof(machine->ata));
    machine->ata.log_commands = log_commands;
    for (int index = 0; index < ATA_CHANNELS; index++) {
        AtaChannel* channel = &machine->ata.channels[index];
        for (int unit = 0; unit < ATA_DRIVES; unit++) {
            AtaDrive* drive = &channel->drives[unit];
            const int disk = index * ATA_DRIVES + unit;
            uint32_t blocks = 0;
            if (host->disk_blocks != nullptr && host->disk_read != nullptr) {
                blocks = host->disk_blocks(host->opaque, disk);
            }
            if (host->disk_kind != nullptr && host->disk_kind(host->opaque, disk) == DISK_CDROM) {
                // The drive is there with or without a disc
                drive->packet = true;
                drive->present = true;
                drive->blocks = blocks / (CD_SECTOR_SIZE / ATA_SECTOR_SIZE);
            } else {
                drive->blocks = blocks > MAX_LBA28 ? MAX_LBA28 : blocks;
                drive->present = drive->blocks != 0;
            }
            drive->heads = DEFAULT_HEADS;
            drive->sectors = DEFAULT_SECTORS;
        }
        setSignature(channel);
        timerCancel(machine, (TimerId)(TIMER_ATA_0 + index));
    }
}

void gossamerLogDiskCommands(Gossamer* machine, bool enabled)
{
    machine->ata.log_commands = enabled;
}

void gossamerDiskChanged(Gossamer* machine, int disk)
{
    const GossamerHost* host = &machine->host;
    if (disk < 0 || disk >= ATA_CHANNELS * ATA_DRIVES) {
        return;
    }
    AtaDrive* drive = &machine->ata.channels[disk / ATA_DRIVES].drives[disk % ATA_DRIVES];
    if (!drive->packet) {
        return;         // a hard disk does not change under a running machine
    }
    uint32_t blocks = 0;
    if (host->disk_blocks != nullptr && host->disk_read != nullptr) {
        blocks = host->disk_blocks(host->opaque, disk);
    }
    drive->blocks = blocks / (CD_SECTOR_SIZE / ATA_SECTOR_SIZE);
    drive->unit_attention = true;
    drive->media_event = true;
    drive->locked = false;
    drive->head = 0;
}

void ataTimerFired(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    dbdmaDeviceDone(machine, DBDMA_IDE0 + index);     // the DMA channel's end of the transfer comes first
    channel->interrupt = true;
    updateInterrupt(machine, channel);
}

bool ataInterruptPending(const Gossamer* machine, int index)
{
    return timerActive(machine, (TimerId)(TIMER_ATA_0 + index));
}

uint32_t ataRead(Gossamer* machine, int index, uint32_t offset, int size)
{
    AtaChannel* channel = &machine->ata.channels[index];
    const uint32_t reg = (offset >> 4) & 0xFF;
    if (reg == REG_TIMING) {
        return LE_REGISTER_READ(channel->timing, offset & 3, size);
    }
    if (!channel->drives[0].present && !channel->drives[1].present) {
        return size == 1 ? (NO_DRIVE & 0xFF) : (size == 2 ? NO_DRIVE : (NO_DRIVE << 16) | NO_DRIVE);
    }
    if (reg == REG_DATA) {
        // The bus value carries the bytes in the order the disk has them
        AtaDrive* drive = selectedDrive(channel);
        if (size == 4) {
            const uint32_t high = dataRead(machine, channel, drive);
            return (high << 16) | dataRead(machine, channel, drive);
        }
        const uint32_t value = dataRead(machine, channel, drive);
        return size == 2 ? value : value >> 8;
    }
    return (uint32_t)registerRead(machine, channel, reg) << ((size - 1) * 8);
}

void ataWrite(Gossamer* machine, int index, uint32_t offset, int size, uint32_t value)
{
    AtaChannel* channel = &machine->ata.channels[index];
    const uint32_t reg = (offset >> 4) & 0xFF;
    if (reg == REG_TIMING) {
        channel->timing = LE_REGISTER_WRITE(channel->timing, offset & 3, size, value);
        return;
    }
    if (reg == REG_DATA) {
        AtaDrive* drive = selectedDrive(channel);
        if (size == 4) {
            dataWrite(machine, channel, drive, (uint16_t)(value >> 16));
        }
        dataWrite(machine, channel, drive, (uint16_t)(size == 1 ? value << 8 : value));
        return;
    }
    registerWrite(machine, channel, reg, (uint8_t)(value >> ((size - 1) * 8)));
}

uint32_t ataDmaTransfer(Gossamer* machine, int index, bool to_memory, uint32_t address, uint32_t count)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    if (channel->phase == ATA_PACKET_DMA_IN || channel->phase == ATA_PACKET_DMA_OUT) {
        return atapiDmaTransfer(machine, index, to_memory, address, count);
    }
    if (channel->phase != (to_memory ? ATA_DMA_IN : ATA_DMA_OUT)) {
        return 0;
    }
    uint32_t moved = 0;
    while (moved < count && channel->left != 0) {
        if (to_memory && channel->position == 0 && !hostRead(machine, channel, channel->block)) {
            fail(machine, channel, drive, ERROR_UNCORRECTABLE);
            return moved;
        }
        const uint32_t room = ATA_SECTOR_SIZE - channel->position;
        const uint32_t part = count - moved < room ? count - moved : room;
        if (to_memory) {
            ataCopyToGuest(machine, address + moved, channel->buffer + channel->position, part);
        } else {
            ataCopyFromGuest(machine, address + moved, channel->buffer + channel->position, part);
        }
        moved += part;
        channel->position += part;
        if (channel->position < ATA_SECTOR_SIZE) {
            break;
        }
        if (!to_memory && !hostWrite(machine, channel, channel->block)) {
            fail(machine, channel, drive, ERROR_ABORTED);
            return moved;
        }
        blockDone(channel, drive);
    }
    if (channel->left == 0) {
        finish(machine, channel, drive);
    }
    return moved;
}

}  // namespace Emu68::PPC
