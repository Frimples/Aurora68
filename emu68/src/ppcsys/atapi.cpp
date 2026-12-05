/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// The ATAPI CD-ROM drives on the IDE channels of ata.cpp: the PACKET command's protocol and the SCSI
// commands a CD-ROM drive is sent (SFF-8020i and MMC). A disc is a data image of 2048-byte sectors
// behind the host's 512-byte block callbacks, shown as one session with one data track. The channel's
// registers have other meanings here: the sector count is the interrupt reason (bit 0: a command or
// status, not data; bit 1: towards the host) and the two upper address registers are the byte count of
// the next stretch of data. Commands that are not modelled are answered with ILLEGAL REQUEST and
// logged once each.

#include "emu68/ppc/gossamer.hpp"

#include <stdint.h>
#include <string.h>

namespace Emu68::PPC {

namespace {

constexpr uint8_t STATUS_READY = 0x40;
constexpr uint8_t STATUS_SEEK_COMPLETE = 0x10;
constexpr uint8_t STATUS_DATA_REQUEST = 0x08;
constexpr uint8_t STATUS_ERROR = 0x01;          // CHECK CONDITION, for a packet command
constexpr uint8_t STATUS_IDLE = STATUS_READY | STATUS_SEEK_COMPLETE;

constexpr uint8_t ERROR_ABORTED = 0x04;
constexpr uint8_t DIAGNOSTIC_PASSED = 0x01;
constexpr uint8_t DEVICE_UNIT = 0x10;

constexpr uint8_t REASON_COMMAND = 0x01;        // the interrupt reason: command packet or status
constexpr uint8_t REASON_TO_HOST = 0x02;

constexpr uint8_t FEATURE_DMA = 0x01;           // the PACKET command's features
constexpr uint8_t FEATURE_SET_TRANSFER_MODE = 0x03;
constexpr uint8_t POWER_MODE_ACTIVE = 0xFF;

// The ATA commands a packet device takes
constexpr uint8_t ATA_NOP = 0x00;
constexpr uint8_t ATA_DEVICE_RESET = 0x08;
constexpr uint8_t ATA_PACKET = 0xA0;
constexpr uint8_t ATA_IDENTIFY_PACKET = 0xA1;
constexpr uint8_t ATA_STANDBY_IMMEDIATE = 0xE0;
constexpr uint8_t ATA_IDLE_IMMEDIATE = 0xE1;
constexpr uint8_t ATA_CHECK_POWER = 0xE5;
constexpr uint8_t ATA_SLEEP = 0xE6;
constexpr uint8_t ATA_IDENTIFY = 0xEC;
constexpr uint8_t ATA_SET_FEATURES = 0xEF;

// The packet commands
constexpr uint8_t CMD_TEST_UNIT_READY = 0x00;
constexpr uint8_t CMD_REZERO_UNIT = 0x01;
constexpr uint8_t CMD_REQUEST_SENSE = 0x03;
constexpr uint8_t CMD_INQUIRY = 0x12;
constexpr uint8_t CMD_MODE_SELECT_6 = 0x15;
constexpr uint8_t CMD_MODE_SENSE_6 = 0x1A;
constexpr uint8_t CMD_START_STOP_UNIT = 0x1B;
constexpr uint8_t CMD_PREVENT_ALLOW = 0x1E;
constexpr uint8_t CMD_READ_CAPACITY = 0x25;
constexpr uint8_t CMD_READ_10 = 0x28;
constexpr uint8_t CMD_SEEK_10 = 0x2B;
constexpr uint8_t CMD_VERIFY_10 = 0x2F;
constexpr uint8_t CMD_SYNCHRONIZE_CACHE = 0x35;
constexpr uint8_t CMD_READ_SUB_CHANNEL = 0x42;
constexpr uint8_t CMD_READ_TOC = 0x43;
constexpr uint8_t CMD_READ_HEADER = 0x44;
constexpr uint8_t CMD_PLAY_AUDIO_10 = 0x45;
constexpr uint8_t CMD_GET_CONFIGURATION = 0x46;
constexpr uint8_t CMD_PLAY_AUDIO_MSF = 0x47;
constexpr uint8_t CMD_GET_EVENT_STATUS = 0x4A;
constexpr uint8_t CMD_PAUSE_RESUME = 0x4B;
constexpr uint8_t CMD_STOP_PLAY_SCAN = 0x4E;
constexpr uint8_t CMD_MODE_SELECT_10 = 0x55;
constexpr uint8_t CMD_MODE_SENSE_10 = 0x5A;
constexpr uint8_t CMD_PLAY_AUDIO_12 = 0xA5;
constexpr uint8_t CMD_READ_12 = 0xA8;
constexpr uint8_t CMD_READ_CD_MSF = 0xB9;
constexpr uint8_t CMD_SET_CD_SPEED = 0xBB;
constexpr uint8_t CMD_MECHANISM_STATUS = 0xBD;
constexpr uint8_t CMD_READ_CD = 0xBE;

constexpr uint8_t SENSE_NOT_READY = 0x02;
constexpr uint8_t SENSE_MEDIUM_ERROR = 0x03;
constexpr uint8_t SENSE_ILLEGAL_REQUEST = 0x05;
constexpr uint8_t SENSE_UNIT_ATTENTION = 0x06;

// Additional sense codes
constexpr uint8_t ASC_UNRECOVERED_READ = 0x11;
constexpr uint8_t ASC_INVALID_COMMAND = 0x20;
constexpr uint8_t ASC_OUT_OF_RANGE = 0x21;
constexpr uint8_t ASC_INVALID_FIELD = 0x24;
constexpr uint8_t ASC_MEDIUM_CHANGED = 0x28;
constexpr uint8_t ASC_SAVING_NOT_SUPPORTED = 0x39;
constexpr uint8_t ASC_NO_MEDIUM = 0x3A;
constexpr uint8_t ASC_ILLEGAL_MODE_FOR_TRACK = 0x64;

constexpr uint32_t SENSE_SIZE = 18;
constexpr uint32_t INQUIRY_SIZE = 36;

// Mode pages
constexpr uint8_t PAGE_ERROR_RECOVERY = 0x01;
constexpr uint8_t PAGE_CD_PARAMETERS = 0x0D;
constexpr uint8_t PAGE_CD_AUDIO = 0x0E;
constexpr uint8_t PAGE_CAPABILITIES = 0x2A;
constexpr uint8_t PAGE_ALL = 0x3F;

// The disc: one session, one data track (mode 1) from sector 0, the lead-out after the last sector
constexpr uint8_t TRACK_DATA = 0x14;            // ADR 1 (position), control 4 (data)
constexpr uint8_t TRACK_LEAD_OUT = 0xAA;
constexpr uint32_t MSF_OFFSET = 150;            // sector 0 is at 00:02:00
constexpr uint32_t FRAMES_PER_SECOND = 75;

// The parts of a sector READ CD may ask for (byte 9 of its packet), and their sizes
constexpr uint8_t PART_SYNC = 0x80;
constexpr uint8_t PART_SUBHEADER = 0x40;
constexpr uint8_t PART_HEADER = 0x20;
constexpr uint8_t PART_USER_DATA = 0x10;
constexpr uint8_t PART_CHECK_BYTES = 0x08;
constexpr uint8_t PART_ERROR_FLAGS = 0x06;
constexpr uint32_t SYNC_SIZE = 12;
constexpr uint32_t HEADER_SIZE = 4;
constexpr uint32_t CHECK_SIZE = 288;

// The drive's speed in kilobytes a second, as the capabilities page gives it: 24 times 176
constexpr uint32_t SPEED_KILOBYTES = 4224;

AtaDrive* selectedDrive(AtaChannel* channel)
{
    return &channel->drives[(channel->device & DEVICE_UNIT) ? 1 : 0];
}

uint32_t get16(const uint8_t* p)
{
    return ((uint32_t)p[0] << 8) | p[1];
}

uint32_t get24(const uint8_t* p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

uint32_t get32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | get24(p + 1);
}

void put16(uint8_t* p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

void put32(uint8_t* p, uint32_t value)
{
    put16(p, value >> 16);
    put16(p + 2, value);
}

// A sector's address as minutes, seconds and frames behind a zero byte, or as a number
void putAddress(uint8_t* p, uint32_t sector, bool msf)
{
    if (!msf) {
        put32(p, sector);
        return;
    }
    const uint32_t frames = sector + MSF_OFFSET;
    p[0] = 0;
    p[1] = (uint8_t)(frames / (60 * FRAMES_PER_SECOND));
    p[2] = (uint8_t)(frames / FRAMES_PER_SECOND % 60);
    p[3] = (uint8_t)(frames % FRAMES_PER_SECOND);
}

void putText(uint8_t* p, uint32_t size, const char* text)
{
    bool ended = false;
    for (uint32_t i = 0; i < size; i++) {
        ended = ended || text[i] == 0;
        p[i] = ended ? ' ' : (uint8_t)text[i];
    }
}

void putWord(uint8_t* data, int word, uint32_t value)
{
    data[word * 2] = (uint8_t)value;
    data[word * 2 + 1] = (uint8_t)(value >> 8);
}

// A string of IDENTIFY PACKET DEVICE: padded with spaces, the first character in the high byte of each word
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
    // A packet device, a CD-ROM, removable; data request within 50 microseconds of PACKET, without an
    // interrupt; packets of 12 bytes
    putWord(data, 0, 0x85C0);
    putString(data, 10, 10, "AURORA00000000000002");
    putString(data, 23, 4, "1.0");
    putString(data, 27, 20, "AuroraPPC CD-ROM");
    putWord(data, 49, 0x0B00);                  // LBA, DMA, IORDY
    putWord(data, 51, 0x0200);                  // PIO mode 2
    putWord(data, 53, 0x0003);                  // words 54 to 58 and 64 to 70 are valid
    // Multiword DMA modes 0 to 2, and the one chosen with SET FEATURES
    putWord(data, 63, 0x0007 | ((drive->transfer_mode & 0xF8) == 0x20 ? 0x0100 << (drive->transfer_mode & 7) : 0));
    putWord(data, 64, 0x0003);                  // PIO modes 3 and 4
    putWord(data, 65, 120);                     // cycle times in nanoseconds
    putWord(data, 66, 120);
    putWord(data, 67, 120);
    putWord(data, 68, 120);
    putWord(data, 80, 0x001E);                  // ATA-1 to ATA/ATAPI-4
    putWord(data, 82, 0x4210);                  // NOP, DEVICE RESET, the PACKET feature set
    putWord(data, 85, 0x4210);
}

// The end of a packet command without an error
void complete(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    channel->phase = ATA_IDLE;
    channel->sector_count = REASON_COMMAND | REASON_TO_HOST;
    drive->status = STATUS_IDLE;
    drive->error = 0;
    ataInterrupt(machine, index);
}

// The end of a packet command with CHECK CONDITION: the sense key goes into the error register as well
void check(Gossamer* machine, int index, uint8_t key, uint8_t code, uint8_t qualifier = 0)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    drive->sense_key = key;
    drive->sense_code = code;
    drive->sense_qualifier = qualifier;
    channel->phase = ATA_IDLE;
    channel->sector_count = REASON_COMMAND | REASON_TO_HOST;
    drive->status = STATUS_IDLE | STATUS_ERROR;
    drive->error = (uint8_t)(key << 4);
    ataInterrupt(machine, index);
}

// An ATA command ends
void finishAta(Gossamer* machine, int index, bool aborted)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    channel->phase = ATA_IDLE;
    drive->status = aborted ? (STATUS_IDLE | STATUS_ERROR) : STATUS_IDLE;
    drive->error = aborted ? ERROR_ABORTED : 0;
    ataInterrupt(machine, index);
}

// One sector of the disc as READ CD wants it, at the start of the buffer; false when the host cannot
// read it. The check bytes are zeros: nothing a Macintosh runs is known to verify them.
bool fetchSector(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    const GossamerHost* host = &machine->host;
    const int disk = index * ATA_DRIVES + ((channel->device & DEVICE_UNIT) ? 1 : 0);
    const uint8_t parts = channel->sector_parts;
    const uint32_t sector = channel->block;
    uint8_t* p = channel->buffer;
    if (parts & PART_SYNC) {
        p[0] = 0;
        memset(p + 1, 0xFF, 10);
        p[11] = 0;
        p += SYNC_SIZE;
    }
    if (parts & PART_HEADER) {
        // The address in binary coded decimal, then the mode
        uint8_t address[4];
        putAddress(address, sector, true);
        for (int i = 0; i < 3; i++) {
            p[i] = (uint8_t)((address[i + 1] / 10) << 4 | (address[i + 1] % 10));
        }
        p[3] = 1;
        p += HEADER_SIZE;
    }
    if (parts & PART_USER_DATA) {
        // A block at a time, as the hard disks ask
        for (uint32_t i = 0; i < CD_SECTOR_SIZE / ATA_SECTOR_SIZE; i++) {
            const uint32_t block = sector * (CD_SECTOR_SIZE / ATA_SECTOR_SIZE) + i;
            if (host->disk_read == nullptr || !host->disk_read(host->opaque, disk, block, 1, p)) {
                return false;
            }
            p += ATA_SECTOR_SIZE;
        }
    }
    if (parts & PART_CHECK_BYTES) {
        memset(p, 0, CHECK_SIZE);
        p += CHECK_SIZE;
    }
    channel->filled = (uint32_t)(p - channel->buffer);
    channel->position = 0;
    channel->data_left -= channel->filled;
    channel->sector_left--;
    channel->block++;
    drive->head = sector;
    return true;
}

// Bytes of the command's data that have not been moved yet
uint32_t remaining(const AtaChannel* channel)
{
    return channel->filled - channel->position + channel->data_left;
}

// The buffer has been emptied: the next sector goes into it. False when there was an error, which has
// then ended the command.
bool refill(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    if (channel->position < channel->filled || channel->sector_left == 0) {
        return true;
    }
    if (!fetchSector(machine, index)) {
        check(machine, index, SENSE_MEDIUM_ERROR, ASC_UNRECOVERED_READ);
        return false;
    }
    return true;
}

// PIO: the next stretch of data is announced with its byte count and an interrupt, or the command ends
void nextChunk(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    const uint32_t left = channel->phase == ATA_PACKET_OUT ? channel->data_left : remaining(channel);
    if (left == 0) {
        complete(machine, index);
        return;
    }
    // A host that gives no limit takes whatever comes; an odd limit is rounded down unless all fits
    uint32_t limit = channel->byte_limit == 0 ? 0xFFFE : channel->byte_limit;
    if (left > limit) {
        limit &= ~1u;
    }
    channel->chunk_left = left < limit ? left : limit;
    channel->lba_mid = (uint8_t)channel->chunk_left;
    channel->lba_high = (uint8_t)(channel->chunk_left >> 8);
    channel->sector_count = channel->phase == ATA_PACKET_OUT ? 0 : REASON_TO_HOST;
    drive->status = STATUS_IDLE | STATUS_DATA_REQUEST;
    ataInterrupt(machine, index);
}

// The command's answer is ready: `size` bytes in the buffer, of which the host wants at most `wanted`;
// for a read, `sector_left` sectors follow through fetchSector instead
void dataIn(Gossamer* machine, int index, uint32_t size, uint32_t wanted)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    const bool dma = channel->features & FEATURE_DMA;
    channel->filled = size < wanted ? size : wanted;
    channel->position = 0;
    if (remaining(channel) == 0) {
        complete(machine, index);
        return;
    }
    if (!refill(machine, index)) {
        return;
    }
    if (dma) {
        channel->phase = ATA_PACKET_DMA_IN;
        channel->sector_count = REASON_TO_HOST;
        drive->status = STATUS_IDLE | STATUS_DATA_REQUEST;
        // The DBDMA channel may have been started already and be waiting for this
        dbdmaKick(machine, DBDMA_IDE0 + index);
        return;
    }
    channel->phase = ATA_PACKET_IN;
    nextChunk(machine, index);
}

// The host sends `size` bytes of parameters, which are taken and not looked at
void dataOut(Gossamer* machine, int index, uint32_t size)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    channel->filled = 0;
    channel->position = 0;
    channel->sector_left = 0;
    channel->data_left = size;
    if (size == 0) {
        complete(machine, index);
        return;
    }
    if (channel->features & FEATURE_DMA) {
        channel->phase = ATA_PACKET_DMA_OUT;
        channel->sector_count = 0;
        drive->status = STATUS_IDLE | STATUS_DATA_REQUEST;
        dbdmaKick(machine, DBDMA_IDE0 + index);
        return;
    }
    channel->phase = ATA_PACKET_OUT;
    nextChunk(machine, index);
}

// Sets up a read of `count` sectors from `sector` with the given parts of each
void startRead(Gossamer* machine, int index, uint32_t sector, uint32_t count, uint8_t parts)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    if (sector > drive->blocks || count > drive->blocks - sector) {
        check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_OUT_OF_RANGE);
        return;
    }
    uint32_t size = 0;
    size += (parts & PART_SYNC) ? SYNC_SIZE : 0;
    size += (parts & PART_HEADER) ? HEADER_SIZE : 0;
    size += (parts & PART_USER_DATA) ? CD_SECTOR_SIZE : 0;
    size += (parts & PART_CHECK_BYTES) ? CHECK_SIZE : 0;
    if (count == 0 || size == 0) {
        complete(machine, index);
        return;
    }
    if (count > UINT32_MAX / size) {
        check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_INVALID_FIELD);
        return;
    }
    channel->block = sector;
    channel->sector_left = count;
    channel->sector_parts = parts;
    channel->data_left = count * size;
    dataIn(machine, index, 0, 0);
}

uint32_t modePage(const AtaDrive* drive, uint8_t page, bool changeable, uint8_t* p)
{
    switch (page) {
        case PAGE_ERROR_RECOVERY:
            memset(p, 0, 8);
            p[0] = page;
            p[1] = 6;
            p[3] = changeable ? 0 : 5;          // read retries
            return 8;
        case PAGE_CD_PARAMETERS:
            memset(p, 0, 8);
            p[0] = page;
            p[1] = 6;
            if (!changeable) {
                p[3] = 0x0D;                    // stays spinning for eight minutes
                put16(p + 4, 60);               // seconds to a minute, frames to a second
                put16(p + 6, FRAMES_PER_SECOND);
            }
            return 8;
        case PAGE_CD_AUDIO:
            memset(p, 0, 16);
            p[0] = page;
            p[1] = 14;
            if (!changeable) {
                p[2] = 0x04;                    // play commands return at once
                p[8] = 1;                       // output port 0 has channel 0, full volume
                p[9] = 0xFF;
                p[10] = 2;
                p[11] = 0xFF;
            }
            return 16;
        case PAGE_CAPABILITIES:
            memset(p, 0, 20);
            p[0] = page;
            p[1] = 18;
            if (!changeable) {
                p[4] = 0x70;                    // mode 2 form 1 and 2, multi-session; no audio
                p[6] = (uint8_t)(0x29 | (drive->locked ? 0x02 : 0));    // a tray that locks and ejects
                put16(p + 8, SPEED_KILOBYTES);
                put16(p + 12, 128);             // buffer, in kilobytes
                put16(p + 14, SPEED_KILOBYTES);
            }
            return 20;
        default:
            return 0;
    }
}

// MODE SENSE with a header of 4 or of 8 bytes
void modeSense(Gossamer* machine, int index, bool ten, uint32_t wanted)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    static const uint8_t PAGES[] = {PAGE_ERROR_RECOVERY, PAGE_CD_PARAMETERS, PAGE_CD_AUDIO, PAGE_CAPABILITIES};
    const uint8_t page = channel->packet[2] & 0x3F;
    const uint8_t control = channel->packet[2] >> 6;
    if (control == 3) {
        check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_SAVING_NOT_SUPPORTED);
        return;
    }
    uint8_t* data = channel->buffer;
    const uint32_t header = ten ? 8 : 4;
    uint32_t size = header;
    memset(data, 0, header);
    for (uint32_t i = 0; i < sizeof(PAGES); i++) {
        if (page == PAGES[i] || page == PAGE_ALL) {
            size += modePage(drive, PAGES[i], control == 1, data + size);
        }
    }
    if (size == header) {
        check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_INVALID_FIELD);
        return;
    }
    // The medium type: a 120 mm data disc, or no disc, with the door closed
    const uint8_t medium = drive->blocks != 0 ? 0x01 : 0x70;
    if (ten) {
        put16(data, size - 2);
        data[2] = medium;
    } else {
        data[0] = (uint8_t)(size - 1);
        data[1] = medium;
    }
    dataIn(machine, index, size, wanted);
}

void readToc(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    const AtaDrive* drive = selectedDrive(channel);
    const uint8_t* packet = channel->packet;
    const bool msf = packet[1] & 0x02;
    const uint32_t wanted = get16(packet + 7);
    const uint8_t first = packet[6];
    // The format is in byte 2; drives of SFF-8020i's time had it in the top bits of the last byte
    uint8_t format = packet[2] & 0x0F;
    if (format == 0) {
        format = packet[9] >> 6;
    }
    uint8_t* data = channel->buffer;
    uint32_t size = 4;
    memset(data, 0, 64);
    data[2] = 1;                                // the first and the last track, or session
    data[3] = 1;
    switch (format) {
        case 0:
            // The tracks from `first` on, then the lead-out
            if (first > 1 && first != TRACK_LEAD_OUT) {
                check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_INVALID_FIELD);
                return;
            }
            if (first <= 1) {
                data[size + 1] = TRACK_DATA;
                data[size + 2] = 1;
                putAddress(data + size + 4, 0, msf);
                size += 8;
            }
            data[size + 1] = TRACK_DATA;
            data[size + 2] = TRACK_LEAD_OUT;
            putAddress(data + size + 4, drive->blocks, msf);
            size += 8;
            break;
        case 1:
            // The last session's first track
            data[size + 1] = TRACK_DATA;
            data[size + 2] = 1;
            putAddress(data + size + 4, 0, msf);
            size += 8;
            break;
        case 2: {
            // The lead-in as it is on the disc: points A0, A1 and A2, then the track; always MSF
            static const uint8_t POINTS[] = {0xA0, 0xA1, 0xA2, 1};
            for (uint32_t i = 0; i < sizeof(POINTS); i++) {
                uint8_t* entry = data + size;
                uint8_t address[4] = {0, 1, 0, 0};          // A0 and A1: the first and last track's number
                if (POINTS[i] == 0xA2) {
                    putAddress(address, drive->blocks, true);
                } else if (POINTS[i] == 1) {
                    putAddress(address, 0, true);
                }
                entry[0] = 1;                   // the session
                entry[1] = TRACK_DATA;
                entry[3] = POINTS[i];
                memcpy(entry + 8, address + 1, 3);
                size += 11;
            }
            break;
        }
        default:
            check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_INVALID_FIELD);
            return;
    }
    put16(data, size - 2);
    dataIn(machine, index, size, wanted);
}

void readSubChannel(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    const AtaDrive* drive = selectedDrive(channel);
    const uint8_t* packet = channel->packet;
    const bool msf = packet[1] & 0x02;
    const bool with_data = packet[2] & 0x40;
    const uint8_t format = packet[3];
    const uint32_t wanted = get16(packet + 7);
    uint8_t* data = channel->buffer;
    uint32_t size = 4;
    memset(data, 0, 32);
    data[1] = 0x15;                             // no audio is or was playing
    if (with_data) {
        switch (format) {
            case 1:
                // Where the head is: the track, index 1, the address on the disc and in the track
                data[4] = format;
                data[5] = TRACK_DATA;
                data[6] = 1;
                data[7] = 1;
                putAddress(data + 8, drive->head, msf);
                putAddress(data + 12, drive->head, msf);
                size = 16;
                break;
            case 2:
            case 3:
                // The catalogue number and a track's recording code: neither is on the disc
                data[4] = format;
                data[5] = format == 3 ? TRACK_DATA : 0;
                data[6] = format == 3 ? 1 : 0;
                size = 24;
                break;
            default:
                check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_INVALID_FIELD);
                return;
        }
    }
    put16(data + 2, size - 4);
    dataIn(machine, index, size, wanted);
}

void getEventStatus(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    const uint8_t* packet = channel->packet;
    constexpr uint8_t CLASS_MEDIA = 4;
    if (!(packet[1] & 0x01)) {
        // Only polling: there is no way for the drive to speak first
        check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_INVALID_FIELD);
        return;
    }
    uint8_t* data = channel->buffer;
    uint32_t size = 4;
    memset(data, 0, 8);
    data[3] = 1 << CLASS_MEDIA;                 // the classes of event this drive reports
    if (packet[4] & (1 << CLASS_MEDIA)) {
        data[2] = CLASS_MEDIA;
        if (drive->media_event) {
            data[4] = drive->blocks != 0 ? 2 : 3;           // a new disc, or the disc was taken out
            drive->media_event = false;
        }
        data[5] = drive->blocks != 0 ? 0x02 : 0;            // a disc is there, the door is closed
        size = 8;
    } else {
        data[2] = 0x80;                         // none of the classes asked for
    }
    put16(data, size - 4);
    dataIn(machine, index, size, get16(packet + 7));
}

void getConfiguration(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    const AtaDrive* drive = selectedDrive(channel);
    const uint8_t* packet = channel->packet;
    constexpr uint32_t PROFILE_CD_ROM = 0x0008;
    const uint32_t first = get16(packet + 2);
    uint8_t* data = channel->buffer;
    uint32_t size = 8;
    memset(data, 0, 32);
    put16(data + 6, drive->blocks != 0 ? PROFILE_CD_ROM : 0);
    if (first == 0) {
        // The profile list: CD-ROM, current while a disc is in
        data[size + 2] = 0x03;
        data[size + 3] = 4;
        put16(data + size + 4, PROFILE_CD_ROM);
        data[size + 6] = drive->blocks != 0 ? 1 : 0;
        size += 8;
    }
    if (first <= 1) {
        // The core feature: the physical interface is ATAPI
        put16(data + size, 1);
        data[size + 2] = 0x03;
        data[size + 3] = 4;
        put32(data + size + 4, 2);
        size += 8;
    }
    put32(data, size - 4);
    dataIn(machine, index, size, get16(packet + 7));
}

bool needsDisc(uint8_t code)
{
    switch (code) {
        case CMD_TEST_UNIT_READY:
        case CMD_REZERO_UNIT:
        case CMD_READ_CAPACITY:
        case CMD_READ_10:
        case CMD_READ_12:
        case CMD_SEEK_10:
        case CMD_VERIFY_10:
        case CMD_READ_SUB_CHANNEL:
        case CMD_READ_TOC:
        case CMD_READ_HEADER:
        case CMD_READ_CD:
        case CMD_READ_CD_MSF:
        case CMD_PLAY_AUDIO_10:
        case CMD_PLAY_AUDIO_12:
        case CMD_PLAY_AUDIO_MSF:
            return true;
        default:
            return false;
    }
}

// The twelve bytes are in: the command runs
void packetCommand(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    const uint8_t* packet = channel->packet;
    const uint8_t code = packet[0];
    uint8_t* data = channel->buffer;
    channel->filled = 0;
    channel->position = 0;
    channel->data_left = 0;
    channel->sector_left = 0;

    if (machine->ata.log_commands) {
        machineLog(machine, "atapi: packet % % %", get32(packet), get32(packet + 4), get32(packet + 8));
    }
    // These four answer whatever state the drive is in, and leave a pending change of disc pending
    const bool always = code == CMD_INQUIRY || code == CMD_REQUEST_SENSE || code == CMD_GET_EVENT_STATUS ||
                        code == CMD_GET_CONFIGURATION;
    if (!always && drive->unit_attention) {
        drive->unit_attention = false;
        check(machine, index, SENSE_UNIT_ATTENTION, ASC_MEDIUM_CHANGED);
        return;
    }
    if (code != CMD_REQUEST_SENSE) {
        drive->sense_key = 0;
        drive->sense_code = 0;
        drive->sense_qualifier = 0;
    }
    if (drive->blocks == 0 && needsDisc(code)) {
        check(machine, index, SENSE_NOT_READY, ASC_NO_MEDIUM);
        return;
    }

    switch (code) {
        case CMD_TEST_UNIT_READY:
        case CMD_REZERO_UNIT:
        case CMD_SYNCHRONIZE_CACHE:
        case CMD_SET_CD_SPEED:
            complete(machine, index);
            break;
        case CMD_REQUEST_SENSE:
            memset(data, 0, SENSE_SIZE);
            if (drive->sense_key == 0 && drive->unit_attention) {
                // Asking for the sense is one way of being told that the disc has changed
                drive->unit_attention = false;
                drive->sense_key = SENSE_UNIT_ATTENTION;
                drive->sense_code = ASC_MEDIUM_CHANGED;
            }
            data[0] = 0x70;
            data[2] = drive->sense_key;
            data[7] = SENSE_SIZE - 8;
            data[12] = drive->sense_code;
            data[13] = drive->sense_qualifier;
            drive->sense_key = 0;
            drive->sense_code = 0;
            drive->sense_qualifier = 0;
            dataIn(machine, index, SENSE_SIZE, packet[4]);
            break;
        case CMD_INQUIRY:
            memset(data, 0, INQUIRY_SIZE);
            data[0] = 0x05;                     // a CD-ROM drive
            data[1] = 0x80;                     // the medium can be taken out
            data[3] = 0x21;                     // ATAPI's response format
            data[4] = INQUIRY_SIZE - 5;
            putText(data + 8, 8, "AURORA");
            putText(data + 16, 16, "CD-ROM");
            putText(data + 32, 4, "1.0");
            dataIn(machine, index, INQUIRY_SIZE, packet[4]);
            break;
        case CMD_START_STOP_UNIT:
            // Start, stop and load are nothing to do. Ejecting cannot take the disc away (only the host
            // can, with gossamerDiskChanged), so it is refused while locked and otherwise only noted.
            if ((packet[4] & 0x03) == 0x02) {
                if (drive->locked) {
                    check(machine, index, SENSE_ILLEGAL_REQUEST, 0x53, 0x02);   // removal prevented
                    break;
                }
                machineLog(machine, "atapi: the guest ejects the disc of channel %; it stays in", (uint32_t)index);
            }
            complete(machine, index);
            break;
        case CMD_PREVENT_ALLOW:
            drive->locked = packet[4] & 0x01;
            complete(machine, index);
            break;
        case CMD_READ_CAPACITY:
            put32(data, drive->blocks - 1);
            put32(data + 4, CD_SECTOR_SIZE);
            dataIn(machine, index, 8, 8);
            break;
        case CMD_READ_10:
            startRead(machine, index, get32(packet + 2), get16(packet + 7), PART_USER_DATA);
            break;
        case CMD_READ_12:
            startRead(machine, index, get32(packet + 2), get32(packet + 6), PART_USER_DATA);
            break;
        case CMD_READ_CD: {
            // Byte 1 names the kind of sector expected: any, or mode 1, is what this disc has
            const uint8_t kind = (packet[1] >> 2) & 7;
            if (kind != 0 && kind != 2) {
                check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_MODE_FOR_TRACK);
            } else if ((packet[9] & PART_ERROR_FLAGS) || (packet[10] & 7)) {
                check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_INVALID_FIELD);    // no sub-channel data
            } else {
                startRead(machine, index, get32(packet + 2), get24(packet + 6), packet[9] & ~PART_SUBHEADER);
            }
            break;
        }
        case CMD_READ_CD_MSF: {
            const uint32_t from = (packet[3] * 60u + packet[4]) * FRAMES_PER_SECOND + packet[5];
            const uint32_t to = (packet[6] * 60u + packet[7]) * FRAMES_PER_SECOND + packet[8];
            if (from < MSF_OFFSET || to < from) {
                check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_OUT_OF_RANGE);
            } else if ((packet[9] & PART_ERROR_FLAGS) || (packet[10] & 7)) {
                check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_INVALID_FIELD);
            } else {
                startRead(machine, index, from - MSF_OFFSET, to - from, packet[9] & ~PART_SUBHEADER);
            }
            break;
        }
        case CMD_SEEK_10:
        case CMD_VERIFY_10:
            if (get32(packet + 2) >= drive->blocks) {
                check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_OUT_OF_RANGE);
            } else {
                drive->head = get32(packet + 2);
                complete(machine, index);
            }
            break;
        case CMD_READ_HEADER:
            if (get32(packet + 2) >= drive->blocks) {
                check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_OUT_OF_RANGE);
            } else {
                memset(data, 0, 8);
                data[0] = 1;                    // mode 1
                putAddress(data + 4, get32(packet + 2), packet[1] & 0x02);
                dataIn(machine, index, 8, get16(packet + 7));
            }
            break;
        case CMD_READ_TOC:
            readToc(machine, index);
            break;
        case CMD_READ_SUB_CHANNEL:
            readSubChannel(machine, index);
            break;
        case CMD_MODE_SENSE_6:
            modeSense(machine, index, false, packet[4]);
            break;
        case CMD_MODE_SENSE_10:
            modeSense(machine, index, true, get16(packet + 7));
            break;
        case CMD_MODE_SELECT_6:
            dataOut(machine, index, packet[4]);
            break;
        case CMD_MODE_SELECT_10:
            dataOut(machine, index, get16(packet + 7));
            break;
        case CMD_MECHANISM_STATUS:
            // No changer, the door closed, the head's position, no slots
            memset(data, 0, 8);
            data[2] = (uint8_t)(drive->head >> 16);
            data[3] = (uint8_t)(drive->head >> 8);
            data[4] = (uint8_t)drive->head;
            dataIn(machine, index, 8, get16(packet + 8));
            break;
        case CMD_GET_EVENT_STATUS:
            getEventStatus(machine, index);
            break;
        case CMD_GET_CONFIGURATION:
            getConfiguration(machine, index);
            break;
        case CMD_PLAY_AUDIO_10:
        case CMD_PLAY_AUDIO_12:
        case CMD_PLAY_AUDIO_MSF:
            // There is no audio track to play
            check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_MODE_FOR_TRACK);
            break;
        case CMD_PAUSE_RESUME:
        case CMD_STOP_PLAY_SCAN:
            complete(machine, index);
            break;
        default:
            if (!(machine->ata.seen_packets[code >> 5] & (1u << (code & 31)))) {
                machine->ata.seen_packets[code >> 5] |= 1u << (code & 31);
                machineLog(machine, "atapi: packet command % is not modelled (bytes 1 to 8: % %)", code,
                           get32(packet + 1), get32(packet + 5));
            }
            check(machine, index, SENSE_ILLEGAL_REQUEST, ASC_INVALID_COMMAND);
            break;
    }
}

}  // namespace

void atapiCommand(Gossamer* machine, int index, uint8_t code)
{
    AtaChannel* channel = &machine->ata.channels[index];
    AtaDrive* drive = selectedDrive(channel);
    switch (code) {
        case ATA_PACKET:
            // The byte count registers hold the most the host will take at a time; then the packet
            channel->byte_limit = (uint16_t)(((uint32_t)channel->lba_high << 8) | channel->lba_mid);
            channel->phase = ATA_PACKET_COMMAND;
            channel->position = 0;
            channel->sector_count = REASON_COMMAND;
            drive->error = 0;
            drive->status = STATUS_IDLE | STATUS_DATA_REQUEST;
            break;
        case ATA_DEVICE_RESET:
            // No interrupt, and not ready until the next command
            channel->phase = ATA_IDLE;
            channel->identify = false;
            drive->status = 0;
            drive->error = DIAGNOSTIC_PASSED;
            ataSignature(channel);
            break;
        case ATA_IDENTIFY_PACKET:
            identify(drive, channel->buffer);
            channel->phase = ATA_PIO_IN;
            channel->identify = true;
            channel->position = 0;
            drive->error = 0;
            drive->status = STATUS_IDLE | STATUS_DATA_REQUEST;
            ataInterrupt(machine, index);
            break;
        case ATA_IDENTIFY:
            // Aborted, with the signature in the registers: the host is to ask with the other command
            finishAta(machine, index, true);
            ataSignature(channel);
            break;
        case ATA_SET_FEATURES:
            if (channel->features == FEATURE_SET_TRANSFER_MODE) {
                drive->transfer_mode = channel->sector_count;
            }
            finishAta(machine, index, false);
            break;
        case ATA_CHECK_POWER:
            channel->sector_count = POWER_MODE_ACTIVE;
            finishAta(machine, index, false);
            break;
        case ATA_STANDBY_IMMEDIATE:
        case ATA_IDLE_IMMEDIATE:
        case ATA_SLEEP:
            finishAta(machine, index, false);
            break;
        default:
            if (code != ATA_NOP) {
                machineLog(machine, "atapi: ATA command % is not modelled (channel %)", code, (uint32_t)index);
            }
            finishAta(machine, index, true);
            break;
    }
}

uint16_t atapiDataRead(Gossamer* machine, int index)
{
    AtaChannel* channel = &machine->ata.channels[index];
    if (channel->phase != ATA_PACKET_IN) {
        return 0;
    }
    // A word; when the data has an odd length its last word is filled up with a zero
    uint8_t bytes[2] = {0, 0};
    for (int i = 0; i < 2 && channel->chunk_left != 0; i++) {
        bytes[i] = channel->buffer[channel->position++];
        channel->chunk_left--;
        if (!refill(machine, index)) {
            return (uint16_t)((bytes[0] << 8) | bytes[1]);
        }
    }
    if (channel->chunk_left == 0) {
        nextChunk(machine, index);
    }
    return (uint16_t)((bytes[0] << 8) | bytes[1]);
}

void atapiDataWrite(Gossamer* machine, int index, uint16_t value)
{
    AtaChannel* channel = &machine->ata.channels[index];
    if (channel->phase == ATA_PACKET_COMMAND) {
        channel->packet[channel->position] = (uint8_t)(value >> 8);
        channel->packet[channel->position + 1] = (uint8_t)value;
        channel->position += 2;
        if (channel->position == ATAPI_PACKET_SIZE) {
            channel->phase = ATA_IDLE;
            packetCommand(machine, index);
        }
        return;
    }
    if (channel->phase != ATA_PACKET_OUT) {
        return;
    }
    const uint32_t bytes = channel->chunk_left < 2 ? channel->chunk_left : 2;
    channel->chunk_left -= bytes;
    channel->data_left -= bytes;
    if (channel->chunk_left == 0) {
        nextChunk(machine, index);
    }
}

uint32_t atapiDmaTransfer(Gossamer* machine, int index, bool to_memory, uint32_t address, uint32_t count)
{
    AtaChannel* channel = &machine->ata.channels[index];
    uint32_t moved = 0;
    if (channel->phase == ATA_PACKET_DMA_OUT && !to_memory) {
        moved = count < channel->data_left ? count : channel->data_left;
        channel->data_left -= moved;
        if (channel->data_left == 0) {
            complete(machine, index);
        }
        return moved;
    }
    if (channel->phase != ATA_PACKET_DMA_IN || !to_memory) {
        return 0;
    }
    while (moved < count && channel->position < channel->filled) {
        const uint32_t have = channel->filled - channel->position;
        const uint32_t part = count - moved < have ? count - moved : have;
        ataCopyToGuest(machine, address + moved, channel->buffer + channel->position, part);
        moved += part;
        channel->position += part;
        if (!refill(machine, index)) {
            return moved;
        }
    }
    if (remaining(channel) == 0) {
        complete(machine, index);
    }
    return moved;
}

}  // namespace Emu68::PPC
