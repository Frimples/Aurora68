// SPDX-License-Identifier: MPL-2.0
//
// The IDE channels and their DBDMA engine (emu68/src/ppcsys/ata.cpp, dbdma.cpp) without a guest: the
// test plays the driver, through the same bus functions the core calls, against a disk held in memory.
// It exists because the ROM's own ATA code only ever reads, a block at a time through the data
// register, so DMA, writing and the error paths would otherwise wait for Mac OS to find their faults.
// The second half does the same for the ATAPI CD-ROM drive of atapi.cpp, on the second channel: there
// is no Apple CD image to start from yet, so the packet protocol and the commands are checked here
// against what the ATA/ATAPI-4 and MMC documents say a host sees.
//
//   test_disk        prints each failed check and a count; exit status 0 when all passed

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "emu68/ppc/cpu.hpp"
#include "emu68/ppc/gossamer.hpp"
#include "emu68/ppc/memory.hpp"

using namespace Emu68::PPC;

namespace {

constexpr uint32_t BASE = 0xF3000000;
constexpr uint32_t IDE0 = BASE + 0x20000;
constexpr uint32_t IDE1 = BASE + 0x21000;
constexpr uint32_t DMA0 = BASE + 0x8B00;
constexpr uint32_t DMA1 = BASE + 0x8C00;
constexpr uint32_t CD_SECTORS = 600;
constexpr uint32_t RAM_SIZE = 8 * 0x100000;
constexpr uint32_t DISK_BLOCKS = 4096;
constexpr uint32_t PROGRAM = 0x1000;            // where the tests put their DBDMA programs
constexpr uint32_t BUFFER_A = 0x10000;
constexpr uint32_t BUFFER_B = 0x20000;

Gossamer machine;
uint8_t* ram;
uint8_t disk[DISK_BLOCKS * 512];
uint8_t disc[CD_SECTORS * 2048];
uint32_t disc_sectors;                          // 0: the drive is empty
bool cd_drive;                                  // the second channel has a CD-ROM drive
int log_lines;
int checks;
int failures;

#define CHECK(condition)                                                    \
    do {                                                                    \
        checks++;                                                           \
        if (!(condition)) {                                                 \
            failures++;                                                     \
            printf("line %d: %s\n", __LINE__, #condition);                  \
        }                                                                   \
    } while (0)

uint32_t diskBlocks(void*, int number)
{
    if (number == 2 && cd_drive) {
        return disc_sectors * 4;
    }
    return number == 0 ? DISK_BLOCKS : 0;
}

DiskKind diskKind(void*, int number)
{
    return number == 2 && cd_drive ? DISK_CDROM : DISK_HARD;
}

bool diskRead(void*, int number, uint32_t block, uint32_t count, uint8_t* data)
{
    memcpy(data, (number == 2 ? disc : disk) + block * 512, count * 512);
    return true;
}

void logLine(void*, const char*)
{
    log_lines++;
}

bool diskWrite(void*, int, uint32_t block, uint32_t count, const uint8_t* data)
{
    memcpy(disk + block * 512, data, count * 512);
    return true;
}

uint32_t rd(uint32_t address, int size)
{
    return machine.cpu.bus.read(machine.cpu.bus.opaque, address, size);
}

void wr(uint32_t address, int size, uint32_t value)
{
    machine.cpu.bus.write(machine.cpu.bus.opaque, address, size, value);
}

// A register of an IDE channel, and a little-endian register of the DBDMA channel
uint8_t ide(uint32_t reg)
{
    return (uint8_t)rd(IDE0 + reg * 16, 1);
}

void ide(uint32_t reg, uint8_t value)
{
    wr(IDE0 + reg * 16, 1, value);
}

uint32_t dma(uint32_t reg)
{
    return __builtin_bswap32(rd(DMA0 + reg, 4));
}

void dma(uint32_t reg, uint32_t value)
{
    wr(DMA0 + reg, 4, __builtin_bswap32(value));
}

// Lets the machine's timers that are due within a millisecond fire
void pass()
{
    machine.cpu.insn_count += 100000;
    machine.cpu.bus.event(machine.cpu.bus.opaque, machine.cpu.insn_count);
}

bool interrupt(int source)
{
    return (machine.heathrow.irq_levels >> source) & 1;
}

void command(uint8_t code, uint32_t block, uint8_t count)
{
    ide(6, (uint8_t)(0xE0 | (block >> 24)));
    ide(2, count);
    ide(3, (uint8_t)block);
    ide(4, (uint8_t)(block >> 8));
    ide(5, (uint8_t)(block >> 16));
    ide(7, code);
}

void descriptor(int index, uint32_t code, uint32_t flags, uint32_t count, uint32_t address, uint32_t branch = 0)
{
    uint8_t* p = ram + PROGRAM + index * 16;
    const uint32_t word = (code << 12) | flags;
    const uint32_t fields[4] = {count | (word << 16), address, branch, 0xFFFFFFFF};
    for (int i = 0; i < 16; i++) {
        p[i] = (uint8_t)(fields[i / 4] >> ((i % 4) * 8));
    }
}

uint32_t residual(int index)
{
    const uint8_t* p = ram + PROGRAM + index * 16;
    return (uint32_t)(p[12] | (p[13] << 8));
}

uint32_t transferStatus(int index)
{
    const uint8_t* p = ram + PROGRAM + index * 16;
    return (uint32_t)(p[14] | (p[15] << 8));
}

void testRegisters()
{
    CHECK(rd(IDE1 + 0x70, 1) == 0x7F);          // nothing on the second channel
    CHECK(ide(7) == 0x50);
    CHECK(ide(1) == 0x01 && ide(2) == 0x01 && ide(3) == 0x01 && ide(4) == 0 && ide(5) == 0);
    ide(6, 0xB0);                               // the drive that is not there
    CHECK(ide(7) == 0 && ide(0x16) == 0);
    ide(7, 0xEC);
    pass();
    CHECK(ide(7) == 0 && !interrupt(IRQ_IDE0));
    ide(6, 0xA0);
    ide(0x16, 0x04);                            // software reset
    CHECK(ide(0x16) == 0x80);
    ide(0x16, 0x00);
    CHECK(ide(0x16) == 0x50 && ide(1) == 0x01 && ide(4) == 0 && ide(5) == 0);
    wr(IDE0 + 0x200, 4, 0x12345678);
    CHECK(rd(IDE0 + 0x200, 4) == 0x12345678);
}

// A channel with no device behind it (here channel 7, serial port B's receive channel): FLUSH and WAKE are done at
// once, as on Heathrow, and read back clear. Mac OS 9.2.2's serial driver flushes the channel and waits for FLUSH to
// clear (docs/ppc/03-disk.md section 13).
void testIdleChannel()
{
    const uint32_t channel = BASE + 0x8700;
    auto control = [&](uint32_t value) { wr(channel, 4, __builtin_bswap32(value)); };
    auto status = [&]() { return __builtin_bswap32(rd(channel + 4, 4)); };
    control(0x20002000);                        // FLUSH
    CHECK((status() & 0x2000) == 0);
    control(0x10001000);                        // WAKE
    CHECK((status() & 0x1000) == 0);
    control(0x80008000);                        // RUN: kept
    CHECK((status() & 0x8000) != 0);
    control(0x20002000);                        // FLUSH while it runs: done at once too
    CHECK((status() & 0xA000) == 0x8000);
    control(0x80000000);                        // stopped
    CHECK((status() & 0x8400) == 0);

    // Receiving: the input command waits; a FLUSH writes its status back with nothing received
    descriptor(0, 2, 0, 16, BUFFER_A);          // INPUT_MORE of 16 bytes
    wr(channel + 12, 4, __builtin_bswap32(PROGRAM));
    control(0x80008000);
    CHECK((status() & 0x8400) == 0x8400);
    CHECK(transferStatus(0) == 0xFFFF);         // nothing written back yet
    control(0x20002000);
    CHECK(residual(0) == 16 && (transferStatus(0) & 0x8400) == 0x8400);
    CHECK((status() & 0x2400) == 0x0400);       // still waiting, FLUSH done
    control(0x80000000);

    // Sending, on port B's transmit channel: the bytes go, the command completes and the program stops
    const uint32_t transmit = BASE + 0x8600;
    descriptor(1, 1, 0, 8, BUFFER_B);           // OUTPUT_LAST of 8 bytes
    descriptor(2, 7, 0, 0, 0);                  // STOP
    wr(transmit + 12, 4, __builtin_bswap32(PROGRAM + 16));
    wr(transmit, 4, __builtin_bswap32(0x80008000));
    CHECK(residual(1) == 0 && (transferStatus(1) & 0x8000) != 0);
    CHECK((__builtin_bswap32(rd(transmit + 4, 4)) & 0x0400) == 0);
    wr(transmit, 4, __builtin_bswap32(0x80000000));
}

void testIdentify()
{
    ide(6, 0xA0);
    ide(7, 0xEC);
    CHECK(ide(0x16) == 0x58 && !interrupt(IRQ_IDE0));
    pass();
    CHECK(interrupt(IRQ_IDE0));
    CHECK(ide(7) == 0x58 && !interrupt(IRQ_IDE0));
    uint8_t data[512];
    for (int i = 0; i < 512; i += 2) {
        const uint32_t word = rd(IDE0, 2);
        data[i] = (uint8_t)(word >> 8);
        data[i + 1] = (uint8_t)word;
    }
    CHECK(ide(7) == 0x50);
    CHECK((uint32_t)(data[120] | (data[121] << 8) | (data[122] << 16) | (data[123] << 24)) == DISK_BLOCKS);
    CHECK(data[55] == 'A' && data[54] == 'u');  // the model, a pair of characters to a word
    CHECK((data[99] & 0x03) == 0x03);           // DMA and LBA
    ide(7, 0xA1);                               // no packet device here
    CHECK((ide(0x16) & 0x01) && (ide(1) & 0x04));
    pass();
    ide(7);
}

void testPio()
{
    uint8_t data[512 * 6];
    command(0x20, 5, 2);
    for (int sector = 0; sector < 2; sector++) {
        CHECK(ide(0x16) == 0x58);
        pass();
        CHECK(interrupt(IRQ_IDE0));
        ide(7);
        for (int i = 0; i < 512; i += 2) {
            const uint32_t word = rd(IDE0, 2);
            data[sector * 512 + i] = (uint8_t)(word >> 8);
            data[sector * 512 + i + 1] = (uint8_t)word;
        }
    }
    pass();
    CHECK(ide(7) == 0x50 && !interrupt(IRQ_IDE0));
    CHECK(memcmp(data, disk + 5 * 512, 1024) == 0);
    CHECK(ide(3) == 6 && ide(2) == 0);          // the last block's address is left in the registers

    command(0x30, 100, 2);
    CHECK(ide(0x16) == 0x58);
    pass();
    CHECK(!interrupt(IRQ_IDE0));                // a write does not interrupt before its first block
    for (int i = 0; i < 1024; i += 2) {
        wr(IDE0, 2, (uint32_t)(((i * 7) & 0xFF) << 8) | ((i * 3) & 0xFF));
        if (i == 510) {
            pass();
            CHECK(interrupt(IRQ_IDE0) && ide(7) == 0x58);
        }
    }
    pass();
    CHECK(interrupt(IRQ_IDE0) && ide(7) == 0x50);
    CHECK(disk[100 * 512] == 0 && disk[100 * 512 + 2] == 14 && disk[100 * 512 + 3] == 6);
    CHECK(disk[101 * 512 + 510] == ((1022 * 7) & 0xFF));

    command(0xC4, 8, 6);                        // READ MULTIPLE before SET MULTIPLE MODE
    CHECK(ide(0x16) & 0x01);
    pass();
    ide(7);
    command(0xC6, 0, 4);
    pass();
    CHECK(ide(7) == 0x50);
    command(0xC4, 8, 6);
    int interrupts = 0;
    for (int i = 0; i < 512 * 6; i += 2) {
        pass();
        if (interrupt(IRQ_IDE0)) {
            interrupts++;
            ide(7);
        }
        const uint32_t word = rd(IDE0, 2);
        data[i] = (uint8_t)(word >> 8);
        data[i + 1] = (uint8_t)word;
    }
    CHECK(interrupts == 2);                     // four blocks, then two
    CHECK(memcmp(data, disk + 8 * 512, sizeof(data)) == 0);

    // Cylinder, head and sector, in the translation INITIALIZE DEVICE PARAMETERS sets: 4 heads, 17 sectors
    ide(6, 0xA3);
    ide(2, 17);
    ide(7, 0x91);
    pass();
    CHECK(ide(7) == 0x50);
    ide(6, 0xA2);                               // head 2
    ide(2, 1);
    ide(3, 5);                                  // sector 5
    ide(4, 3);                                  // cylinder 3
    ide(5, 0);
    ide(7, 0x20);
    pass();
    CHECK(ide(7) == 0x58);
    const uint32_t block = (3 * 4 + 2) * 17 + 4;
    CHECK(rd(IDE0, 2) == (uint32_t)((disk[block * 512] << 8) | disk[block * 512 + 1]));
    ide(0x16, 0x04);
    ide(0x16, 0x00);

    command(0x20, DISK_BLOCKS - 1, 2);          // runs off the end
    CHECK((ide(0x16) & 0x09) == 0x01 && (ide(1) & 0x10));
    pass();
    ide(7);
    ide(0x16, 0x02);                            // interrupts off
    command(0x20, 0, 1);
    pass();
    CHECK(!interrupt(IRQ_IDE0) && ide(0x16) == 0x58);
    ide(0x16, 0x00);
    CHECK(interrupt(IRQ_IDE0));
    ide(0x16, 0x04);
    ide(0x16, 0x00);
}

void testDma()
{
    constexpr uint32_t RUN = 0x8000;
    constexpr uint32_t FLUSH = 0x2000;
    constexpr uint32_t WAKE = 0x1000;
    constexpr uint32_t ACTIVE = 0x0400;
    constexpr uint32_t INTERRUPT_ALWAYS = 0x30;
    constexpr uint32_t BRANCH_ALWAYS = 0x0C;

    // Reading three blocks into two stretches of memory; the channel is started before the command
    descriptor(0, 2, 0, 1000, BUFFER_A);
    descriptor(1, 3, INTERRUPT_ALWAYS, 536, BUFFER_B);
    descriptor(2, 7, 0, 0, 0);
    dma(0x0C, PROGRAM);
    CHECK(dma(0x0C) == PROGRAM);
    dma(0x00, (RUN << 16) | RUN);
    CHECK((dma(0x04) & (RUN | ACTIVE)) == (RUN | ACTIVE));
    CHECK(residual(0) == 0xFFFF);               // nothing has happened yet
    command(0xC8, 40, 3);
    CHECK(memcmp(ram + BUFFER_A, disk + 40 * 512, 1000) == 0);
    CHECK(memcmp(ram + BUFFER_B, disk + 40 * 512 + 1000, 536) == 0);
    CHECK(residual(0) == 0 && residual(1) == 0 && (transferStatus(1) & (RUN | ACTIVE)) == (RUN | ACTIVE));
    CHECK((dma(0x04) & (RUN | ACTIVE)) == RUN); // stopped by its STOP command
    CHECK(dma(0x0C) == PROGRAM + 32);
    CHECK(!interrupt(IRQ_DMA_IDE0));            // the channel's interrupt waits for the drive's
    pass();
    CHECK(interrupt(IRQ_DMA_IDE0) && interrupt(IRQ_IDE0) && ide(7) == 0x50);
    dma(0x00, RUN << 16);
    CHECK(dma(0x04) == 0);
    machine.heathrow.irq_levels = 0;

    // Writing two blocks; the command comes first
    for (int i = 0; i < 1024; i++) {
        ram[BUFFER_A + i] = (uint8_t)(i * 11);
    }
    descriptor(0, 0, 0, 512, BUFFER_A);
    descriptor(1, 1, 0, 512, BUFFER_A + 512);
    descriptor(2, 7, 0, 0, 0);
    dma(0x0C, PROGRAM);
    command(0xCA, 200, 2);
    CHECK(ide(0x16) == 0x58);
    CHECK(disk[200 * 512 + 1] != 11);
    dma(0x00, (RUN << 16) | RUN);
    CHECK(memcmp(ram + BUFFER_A, disk + 200 * 512, 1024) == 0);
    CHECK(!interrupt(IRQ_DMA_IDE0));            // no command asked for one
    pass();
    CHECK(interrupt(IRQ_IDE0) && ide(7) == 0x50);
    dma(0x00, RUN << 16);

    // The program asks for more than the drive has: the channel stays in the command, and FLUSH puts
    // what has been moved into the descriptor
    descriptor(0, 3, 0, 2048, BUFFER_A);
    descriptor(1, 7, 0, 0, 0);
    dma(0x0C, PROGRAM);
    dma(0x00, (RUN << 16) | RUN);
    command(0xC8, 300, 2);
    pass();
    CHECK(ide(7) == 0x50);
    CHECK((dma(0x04) & ACTIVE) && dma(0x0C) == PROGRAM);
    dma(0x00, (FLUSH << 16) | FLUSH);
    CHECK(residual(0) == 1024 && !(dma(0x04) & FLUSH));
    CHECK(memcmp(ram + BUFFER_A, disk + 300 * 512, 1024) == 0);
    dma(0x00, RUN << 16);
    CHECK(dma(0x04) == 0);

    // A branch over a command, a STOP, and WAKE to go on from it
    descriptor(0, 6, BRANCH_ALWAYS, 0, 0, PROGRAM + 32);
    descriptor(1, 2, 0, 512, BUFFER_B);         // jumped over
    descriptor(2, 7, 0, 0, 0);
    descriptor(3, 2, 0, 512, BUFFER_A);
    descriptor(4, 7, 0, 0, 0);
    memset(ram + BUFFER_A, 0, 512);
    memset(ram + BUFFER_B, 0, 512);
    dma(0x0C, PROGRAM);
    dma(0x00, (RUN << 16) | RUN);
    CHECK(dma(0x0C) == PROGRAM + 32 && !(dma(0x04) & ACTIVE));
    command(0xC8, 77, 1);
    CHECK(ram[BUFFER_A + 3] == 0);              // the channel is not active
    dma(0x0C, PROGRAM + 48);
    dma(0x00, (WAKE << 16) | WAKE);
    CHECK(memcmp(ram + BUFFER_A, disk + 77 * 512, 512) == 0 && ram[BUFFER_B + 3] == 0);
    CHECK(dma(0x0C) == PROGRAM + 64 && !(dma(0x04) & (ACTIVE | WAKE)));
    dma(0x00, RUN << 16);
    pass();
    ide(7);

    // A channel with no device behind it keeps its registers and shows no status (channel 1, the floppy's:
    // channel 0 is the SCSI cell's since mesh.cpp has a bus behind it)
    wr(BASE + 0x8100 + 0x0C, 4, 0x78563412);
    wr(BASE + 0x8100, 4, __builtin_bswap32((RUN << 16) | RUN));
    CHECK(rd(BASE + 0x8100 + 0x0C, 4) == 0x78563412 && rd(BASE + 0x8104, 4) == 0);
}

// ---- The CD-ROM drive ----

uint8_t cd(uint32_t reg)
{
    return (uint8_t)rd(IDE1 + reg * 16, 1);
}

void cd(uint32_t reg, uint8_t value)
{
    wr(IDE1 + reg * 16, 1, value);
}

uint32_t cdDma(uint32_t reg)
{
    return __builtin_bswap32(rd(DMA1 + reg, 4));
}

void cdDma(uint32_t reg, uint32_t value)
{
    wr(DMA1 + reg, 4, __builtin_bswap32(value));
}

uint32_t byteCount()
{
    return (uint32_t)(cd(4) | (cd(5) << 8));
}

// PACKET with the byte count limit, then the twelve bytes
void packet(const uint8_t* bytes, uint32_t limit, bool dma = false)
{
    cd(6, 0xA0);
    cd(1, dma ? 1 : 0);
    cd(4, (uint8_t)limit);
    cd(5, (uint8_t)(limit >> 8));
    cd(7, 0xA0);
    for (int i = 0; i < 12; i += 2) {
        wr(IDE1, 2, (uint32_t)(bytes[i] << 8) | bytes[i + 1]);
    }
}

// A whole command with data towards the host through the data register: the bytes moved, or -1 when it
// ended with CHECK CONDITION. `interrupts` counts the interrupts, the final one included.
int packetIn(const uint8_t* bytes, uint32_t limit, uint8_t* data, uint32_t room, int* interrupts = nullptr)
{
    uint32_t moved = 0;
    int count = 0;
    packet(bytes, limit);
    for (;;) {
        pass();
        if (interrupt(IRQ_IDE1)) {
            count++;
        }
        const uint8_t status = cd(7);
        if (!(status & 0x08)) {
            if (interrupts != nullptr) {
                *interrupts = count;
            }
            return (status & 0x01) ? -1 : (int)moved;
        }
        const uint32_t chunk = byteCount();
        for (uint32_t i = 0; i < chunk; i += 2) {
            const uint32_t word = rd(IDE1, 2);
            if (moved < room) {
                data[moved] = (uint8_t)(word >> 8);
            }
            if (moved + 1 < room && i + 1 < chunk) {
                data[moved + 1] = (uint8_t)word;
            }
            moved += i + 1 < chunk ? 2 : 1;
        }
    }
}

// The sense key, code and qualifier of the last error, as one number
uint32_t sense()
{
    const uint8_t request[12] = {0x03, 0, 0, 0, 18};
    uint8_t data[18] = {};
    if (packetIn(request, 18, data, sizeof(data)) != 18 || data[0] != 0x70) {
        return 0xFFFFFFFF;
    }
    return (uint32_t)((data[2] << 16) | (data[12] << 8) | data[13]);
}

void testPacketProtocol()
{
    CHECK(ide(7) == 0x50);                      // the hard disk on the first channel is as it was
    // After a reset: the packet signature, and not ready
    CHECK(cd(7) == 0x00 && cd(2) == 0x01 && cd(3) == 0x01 && cd(4) == 0x14 && cd(5) == 0xEB);
    cd(6, 0xB0);                                // the drive that is not there
    CHECK(cd(7) == 0 && cd(4) == 0 && cd(5) == 0);
    cd(6, 0xA0);
    CHECK(cd(4) == 0x14 && cd(5) == 0xEB);
    cd(7, 0xEC);                                // IDENTIFY DEVICE is refused, with the signature
    CHECK((cd(0x16) & 0x89) == 0x01 && (cd(1) & 0x04) && cd(4) == 0x14 && cd(5) == 0xEB);
    pass();
    CHECK(interrupt(IRQ_IDE1));
    cd(7);
    CHECK(!interrupt(IRQ_IDE1));
    cd(7, 0xA1);                                // IDENTIFY PACKET DEVICE
    CHECK(cd(0x16) == 0x58);
    pass();
    CHECK(interrupt(IRQ_IDE1) && cd(7) == 0x58);
    uint8_t data[512];
    for (int i = 0; i < 512; i += 2) {
        const uint32_t word = rd(IDE1, 2);
        data[i] = (uint8_t)(word >> 8);
        data[i + 1] = (uint8_t)word;
    }
    CHECK(cd(7) == 0x50);
    CHECK(data[0] == 0xC0 && data[1] == 0x85);  // a packet device, CD-ROM, removable, 12-byte packets
    CHECK(data[55] == 'A' && data[54] == 'u' && (data[99] & 0x03) == 0x03);
    cd(7, 0x08);                                // DEVICE RESET: the signature again, no interrupt
    pass();
    CHECK(cd(0x16) == 0x00 && cd(4) == 0x14 && cd(5) == 0xEB && !interrupt(IRQ_IDE1));
    cd(0x16, 0x04);                             // and the same after a software reset
    CHECK(cd(0x16) == 0x80);
    cd(0x16, 0x00);
    CHECK(cd(7) == 0x00 && cd(2) == 0x01 && cd(4) == 0x14 && cd(5) == 0xEB);
    cd(7, 0x20);                                // READ SECTORS is not for a packet device
    CHECK((cd(0x16) & 0x01) && (cd(1) & 0x04));
    pass();
    cd(7);

    // A command without data: data request for the packet without an interrupt, then status with one
    const uint8_t test_unit_ready[12] = {0x00};
    cd(6, 0xA0);
    cd(1, 0);
    cd(7, 0xA0);
    CHECK(cd(0x16) == 0x58 && cd(2) == 0x01);
    pass();
    CHECK(!interrupt(IRQ_IDE1));
    for (int i = 0; i < 12; i += 2) {
        CHECK(cd(0x16) == 0x58);
        wr(IDE1, 2, (uint32_t)(test_unit_ready[i] << 8) | test_unit_ready[i + 1]);
    }
    CHECK(cd(0x16) == 0x50 && cd(2) == 0x03 && !interrupt(IRQ_IDE1));
    pass();
    CHECK(interrupt(IRQ_IDE1) && cd(7) == 0x50 && !interrupt(IRQ_IDE1));

    // Data towards the host: the byte count, the reason, an interrupt for the data and one for the end
    const uint8_t inquiry[12] = {0x12, 0, 0, 0, 36};
    packet(inquiry, 0xFFFF);
    CHECK(cd(0x16) == 0x58 && cd(2) == 0x02 && byteCount() == 36);
    pass();
    CHECK(interrupt(IRQ_IDE1));
    cd(7);
    for (int i = 0; i < 36; i += 2) {
        const uint32_t word = rd(IDE1, 2);
        data[i] = (uint8_t)(word >> 8);
        data[i + 1] = (uint8_t)word;
    }
    CHECK(cd(0x16) == 0x50 && cd(2) == 0x03);
    pass();
    CHECK(interrupt(IRQ_IDE1) && cd(7) == 0x50);
    CHECK(data[0] == 0x05 && data[1] == 0x80 && data[4] == 31 && memcmp(data + 16, "CD-ROM", 6) == 0);
    int interrupts = 0;
    const uint8_t short_inquiry[12] = {0x12, 0, 0, 0, 5};
    CHECK(packetIn(short_inquiry, 0xFFFF, data, sizeof(data), &interrupts) == 5 && interrupts == 2);
    // The host's limit splits the data: 36 bytes, 16 at a time
    CHECK(packetIn(inquiry, 16, data, sizeof(data), &interrupts) == 36 && interrupts == 4);
    CHECK(memcmp(data + 16, "CD-ROM", 6) == 0);

    // With interrupts off nothing is raised, and the status still moves on
    cd(0x16, 0x02);
    packet(test_unit_ready, 0);
    pass();
    CHECK(!interrupt(IRQ_IDE1) && cd(0x16) == 0x50);
    cd(0x16, 0x00);
    cd(7);
}

void testPacketCommands()
{
    uint8_t data[2352 * 2];
    int interrupts = 0;
    const uint8_t capacity[12] = {0x25};
    CHECK(packetIn(capacity, 0xFFFF, data, sizeof(data)) == 8);
    CHECK(data[2] == ((CD_SECTORS - 1) >> 8) && data[3] == ((CD_SECTORS - 1) & 0xFF) && data[6] == 8 && data[7] == 0);

    // READ(10): three sectors, a sector to an interrupt, then all at once, then READ(12)
    static uint8_t sectors[3 * 2048];
    const uint8_t read_10[12] = {0x28, 0, 0, 0, 0, 7, 0, 0, 3};
    CHECK(packetIn(read_10, 2048, sectors, sizeof(sectors), &interrupts) == 3 * 2048 && interrupts == 4);
    CHECK(memcmp(sectors, disc + 7 * 2048, sizeof(sectors)) == 0);
    memset(sectors, 0, sizeof(sectors));
    CHECK(packetIn(read_10, 0xFFFF, sectors, sizeof(sectors), &interrupts) == 3 * 2048 && interrupts == 2);
    CHECK(memcmp(sectors, disc + 7 * 2048, sizeof(sectors)) == 0);
    const uint8_t read_12[12] = {0xA8, 0, 0, 0, 2, 0x57, 0, 0, 0, 1};
    CHECK(packetIn(read_12, 0xFFFE, sectors, sizeof(sectors)) == 2048);
    CHECK(memcmp(sectors, disc + (CD_SECTORS - 1) * 2048, 2048) == 0);
    const uint8_t read_none[12] = {0x28, 0, 0, 0, 0, 7};
    CHECK(packetIn(read_none, 2048, sectors, sizeof(sectors)) == 0);
    const uint8_t read_past[12] = {0x28, 0, 0, 0, 2, 0x57, 0, 0, 2};
    CHECK(packetIn(read_past, 2048, sectors, sizeof(sectors)) == -1);
    CHECK((cd(1) & 0xF0) == 0x50 && cd(2) == 0x03);
    CHECK(sense() == 0x052100);
    CHECK(sense() == 0);                        // the sense is given once

    // The table of contents: one data track, then the lead-out
    const uint8_t toc[12] = {0x43, 0, 0, 0, 0, 0, 0, 0, 100};
    CHECK(packetIn(toc, 0xFFFF, data, sizeof(data)) == 20);
    CHECK(data[1] == 18 && data[2] == 1 && data[3] == 1 && data[5] == 0x14 && data[6] == 1 && data[11] == 0);
    CHECK(data[14] == 0xAA && data[18] == (CD_SECTORS >> 8) && data[19] == (CD_SECTORS & 0xFF));
    const uint8_t toc_msf[12] = {0x43, 2, 0, 0, 0, 0, 0, 0, 100};
    CHECK(packetIn(toc_msf, 0xFFFF, data, sizeof(data)) == 20);
    CHECK(data[9] == 0 && data[10] == 2 && data[11] == 0);                  // sector 0 is at 00:02:00
    CHECK(data[17] == 0 && data[18] == 10 && data[19] == 0);                // 600 sectors more: 00:10:00
    const uint8_t toc_lead_out[12] = {0x43, 0, 0, 0, 0, 0, 0xAA, 0, 100};
    CHECK(packetIn(toc_lead_out, 0xFFFF, data, sizeof(data)) == 12 && data[6] == 0xAA);
    const uint8_t toc_sessions[12] = {0x43, 0, 1, 0, 0, 0, 0, 0, 100};
    CHECK(packetIn(toc_sessions, 0xFFFF, data, sizeof(data)) == 12 && data[1] == 10 && data[6] == 1);
    const uint8_t toc_old_sessions[12] = {0x43, 0, 0, 0, 0, 0, 0, 0, 100, 0x40};       // the format as SFF-8020i has it
    CHECK(packetIn(toc_old_sessions, 0xFFFF, data, sizeof(data)) == 12);
    const uint8_t toc_full[12] = {0x43, 2, 2, 0, 0, 0, 0, 0, 100};
    CHECK(packetIn(toc_full, 0xFFFF, data, sizeof(data)) == 48 && data[1] == 46);
    CHECK(data[7] == 0xA0 && data[12] == 1 && data[18] == 0xA1 && data[29] == 0xA2 && data[35] == 10);
    CHECK(data[40] == 1 && data[46] == 2);
    const uint8_t toc_short[12] = {0x43, 0, 0, 0, 0, 0, 0, 0, 4};
    CHECK(packetIn(toc_short, 0xFFFF, data, sizeof(data)) == 4 && data[1] == 18);
    const uint8_t toc_bad[12] = {0x43, 0, 5, 0, 0, 0, 0, 0, 100};
    CHECK(packetIn(toc_bad, 0xFFFF, data, sizeof(data)) == -1 && sense() == 0x052400);

    // The head's position after the last read, with and without the Q channel's data
    CHECK(packetIn(read_10, 0xFFFF, sectors, sizeof(sectors)) == 3 * 2048);
    const uint8_t position[12] = {0x42, 2, 0x40, 1, 0, 0, 0, 0, 16};
    CHECK(packetIn(position, 0xFFFF, data, sizeof(data)) == 16);
    CHECK(data[1] == 0x15 && data[3] == 12 && data[4] == 1 && data[6] == 1 && data[10] == 2 && data[11] == 9);
    const uint8_t audio_status[12] = {0x42, 0, 0, 1, 0, 0, 0, 0, 16};
    CHECK(packetIn(audio_status, 0xFFFF, data, sizeof(data)) == 4 && data[1] == 0x15 && data[3] == 0);

    // MODE SENSE: the capabilities page by itself, all pages, the short form, a page there is not
    const uint8_t capabilities[12] = {0x5A, 0, 0x2A, 0, 0, 0, 0, 0, 255};
    CHECK(packetIn(capabilities, 0xFFFF, data, sizeof(data)) == 28);
    CHECK(data[1] == 26 && data[2] == 0x01 && data[8] == 0x2A && data[9] == 18 && (data[14] & 0x08));
    const uint8_t all_pages[12] = {0x5A, 0, 0x3F, 0, 0, 0, 0, 0, 255};
    CHECK(packetIn(all_pages, 0xFFFF, data, sizeof(data)) == 8 + 8 + 8 + 16 + 20);
    CHECK(data[8] == 0x01 && data[16] == 0x0D && data[24] == 0x0E && data[40] == 0x2A);
    const uint8_t audio_page_6[12] = {0x1A, 0, 0x0E, 0, 255};
    CHECK(packetIn(audio_page_6, 0xFFFF, data, sizeof(data)) == 20 && data[0] == 19 && data[4] == 0x0E);
    const uint8_t no_page[12] = {0x5A, 0, 0x05, 0, 0, 0, 0, 0, 255};
    CHECK(packetIn(no_page, 0xFFFF, data, sizeof(data)) == -1 && sense() == 0x052400);
    const uint8_t saved_page[12] = {0x5A, 0, 0xC1, 0, 0, 0, 0, 0, 255};
    CHECK(packetIn(saved_page, 0xFFFF, data, sizeof(data)) == -1 && sense() == 0x053900);

    // MODE SELECT: sixteen bytes go the other way, with the reason register saying so
    const uint8_t mode_select[12] = {0x55, 0x10, 0, 0, 0, 0, 0, 0, 16};
    packet(mode_select, 0xFFFF);
    CHECK(cd(0x16) == 0x58 && cd(2) == 0x00 && byteCount() == 16);
    pass();
    CHECK(interrupt(IRQ_IDE1));
    cd(7);
    for (int i = 0; i < 16; i += 2) {
        CHECK(cd(0x16) == 0x58);
        wr(IDE1, 2, 0);
    }
    CHECK(cd(0x16) == 0x50 && cd(2) == 0x03);
    pass();
    CHECK(interrupt(IRQ_IDE1) && cd(7) == 0x50);

    // READ CD: the whole raw sector (check bytes are zeros), and the user data alone
    const uint8_t read_raw[12] = {0xBE, 0, 0, 0, 0, 80, 0, 0, 1, 0xF8};
    CHECK(packetIn(read_raw, 0xFFFE, data, sizeof(data)) == 2352);
    CHECK(data[0] == 0 && data[1] == 0xFF && data[11] == 0);
    CHECK(data[12] == 0x00 && data[13] == 0x03 && data[14] == 0x05 && data[15] == 1);  // 230 frames: 00:03:05
    CHECK(memcmp(data + 16, disc + 80 * 2048, 2048) == 0);
    const uint8_t read_cooked[12] = {0xBE, 0x08, 0, 0, 0, 80, 0, 0, 2, 0x10};
    CHECK(packetIn(read_cooked, 0xFFFE, data, sizeof(data)) == 4096);
    CHECK(memcmp(data, disc + 80 * 2048, 4096) == 0);
    const uint8_t read_audio[12] = {0xBE, 0x04, 0, 0, 0, 80, 0, 0, 1, 0x10};
    CHECK(packetIn(read_audio, 0xFFFE, data, sizeof(data)) == -1 && sense() == 0x056400);
    const uint8_t read_msf[12] = {0xB9, 0, 0, 0, 3, 5, 0, 3, 6, 0x10};
    CHECK(packetIn(read_msf, 0xFFFE, data, sizeof(data)) == 2048 && memcmp(data, disc + 80 * 2048, 2048) == 0);
    const uint8_t header[12] = {0x44, 0, 0, 0, 0, 80, 0, 0, 8};
    CHECK(packetIn(header, 0xFFFE, data, sizeof(data)) == 8 && data[0] == 1 && data[7] == 80);

    const uint8_t mechanism[12] = {0xBD, 0, 0, 0, 0, 0, 0, 0, 0, 8};
    CHECK(packetIn(mechanism, 0xFFFE, data, sizeof(data)) == 8 && data[4] == 80 && data[7] == 0);
    const uint8_t configuration[12] = {0x46, 0, 0, 0, 0, 0, 0, 0, 64};
    CHECK(packetIn(configuration, 0xFFFE, data, sizeof(data)) == 24 && data[3] == 20 && data[7] == 8);

    // The door: locked, an eject is refused; unlocked it is accepted (and the disc stays)
    const uint8_t prevent[12] = {0x1E, 0, 0, 0, 1};
    const uint8_t allow[12] = {0x1E};
    const uint8_t eject[12] = {0x1B, 0, 0, 0, 2};
    const uint8_t start[12] = {0x1B, 0, 0, 0, 1};
    CHECK(packetIn(prevent, 0, data, sizeof(data)) == 0);
    CHECK(packetIn(capabilities, 0xFFFF, data, sizeof(data)) == 28 && (data[14] & 0x02));
    CHECK(packetIn(eject, 0, data, sizeof(data)) == -1 && sense() == 0x055302);
    CHECK(packetIn(allow, 0, data, sizeof(data)) == 0 && packetIn(start, 0, data, sizeof(data)) == 0);
    log_lines = 0;
    CHECK(packetIn(eject, 0, data, sizeof(data)) == 0 && log_lines == 1);

    // Commands that are not modelled: ILLEGAL REQUEST each time, a line in the log the first time
    const uint8_t vendor[12] = {0xD8, 1, 2, 3};
    log_lines = 0;
    CHECK(packetIn(vendor, 0xFFFE, data, sizeof(data)) == -1 && sense() == 0x052000);
    CHECK(packetIn(vendor, 0xFFFE, data, sizeof(data)) == -1 && log_lines == 1);
    const uint8_t play[12] = {0x47, 0, 0, 0, 2, 0, 0, 3, 0};
    CHECK(packetIn(play, 0, data, sizeof(data)) == -1 && sense() == 0x056400 && log_lines == 1);
}

void testPacketDma()
{
    constexpr uint32_t RUN = 0x8000;
    constexpr uint32_t ACTIVE = 0x0400;
    constexpr uint32_t INTERRUPT_ALWAYS = 0x30;
    machine.heathrow.irq_levels = 0;

    // Four sectors into two stretches of memory; the channel is started before the command
    const uint8_t read_10[12] = {0x28, 0, 0, 0, 0, 33, 0, 0, 4};
    descriptor(0, 2, 0, 5000, BUFFER_A);
    descriptor(1, 3, INTERRUPT_ALWAYS, 4 * 2048 - 5000, BUFFER_B);
    descriptor(2, 7, 0, 0, 0);
    cdDma(0x0C, PROGRAM);
    cdDma(0x00, (RUN << 16) | RUN);
    CHECK((cdDma(0x04) & (RUN | ACTIVE)) == (RUN | ACTIVE) && residual(0) == 0xFFFF);
    packet(read_10, 0, true);
    CHECK(memcmp(ram + BUFFER_A, disc + 33 * 2048, 5000) == 0);
    CHECK(memcmp(ram + BUFFER_B, disc + 33 * 2048 + 5000, 4 * 2048 - 5000) == 0);
    CHECK(residual(0) == 0 && residual(1) == 0 && (cdDma(0x04) & (RUN | ACTIVE)) == RUN);
    CHECK(!interrupt(IRQ_DMA_IDE1) && !interrupt(IRQ_DMA_IDE0));
    CHECK(cd(0x16) == 0x50 && cd(2) == 0x03);
    pass();
    CHECK(interrupt(IRQ_IDE1) && interrupt(IRQ_DMA_IDE1) && !interrupt(IRQ_DMA_IDE0) && cd(7) == 0x50);
    cdDma(0x00, RUN << 16);
    machine.heathrow.irq_levels = 0;

    // The command first, then the channel; the program has room for more than the answer
    const uint8_t inquiry[12] = {0x12, 0, 0, 0, 36};
    memset(ram + BUFFER_A, 0, 64);
    descriptor(0, 3, 0, 64, BUFFER_A);
    descriptor(1, 7, 0, 0, 0);
    cdDma(0x0C, PROGRAM);
    packet(inquiry, 0, true);
    CHECK(cd(0x16) == 0x58 && cd(2) == 0x02);
    cdDma(0x00, (RUN << 16) | RUN);
    CHECK(ram[BUFFER_A] == 0x05 && memcmp(ram + BUFFER_A + 16, "CD-ROM", 6) == 0);
    CHECK(cd(0x16) == 0x50 && (cdDma(0x04) & ACTIVE));
    pass();
    CHECK(interrupt(IRQ_IDE1) && cd(7) == 0x50);
    cdDma(0x00, RUN << 16);

    // An error ends a DMA command without any data
    const uint8_t read_past[12] = {0x28, 0, 0, 0, 2, 0x58, 0, 0, 1};
    packet(read_past, 0, true);
    CHECK(cd(0x16) == 0x51 && cd(2) == 0x03);
    pass();
    cd(7);
    CHECK(sense() == 0x052100);
}

void testDiscChange()
{
    uint8_t data[64];
    const uint8_t test_unit_ready[12] = {0x00};
    const uint8_t capacity[12] = {0x25};
    const uint8_t inquiry[12] = {0x12, 0, 0, 0, 36};
    const uint8_t events[12] = {0x4A, 1, 0, 0, 0x10, 0, 0, 0, 8};
    CHECK(packetIn(events, 0xFFFE, data, sizeof(data)) == 8 && data[2] == 4 && data[4] == 0 && data[5] == 2);

    // The disc is taken out: the next command is told that something changed, the one after that there
    // is no disc; INQUIRY answers throughout
    disc_sectors = 0;
    gossamerDiskChanged(&machine, 2);
    CHECK(packetIn(inquiry, 0xFFFE, data, sizeof(data)) == 36);
    CHECK(packetIn(test_unit_ready, 0, data, sizeof(data)) == -1 && (cd(1) & 0xF0) == 0x60);
    CHECK(sense() == 0x062800);
    CHECK(packetIn(test_unit_ready, 0, data, sizeof(data)) == -1 && sense() == 0x023A00);
    CHECK(packetIn(capacity, 0xFFFE, data, sizeof(data)) == -1 && sense() == 0x023A00);
    CHECK(packetIn(events, 0xFFFE, data, sizeof(data)) == 8 && data[4] == 3 && data[5] == 0);
    CHECK(packetIn(events, 0xFFFE, data, sizeof(data)) == 8 && data[4] == 0);

    // Another, smaller disc goes in; here the host learns of it by asking for the sense
    disc_sectors = 300;
    gossamerDiskChanged(&machine, 2);
    CHECK(sense() == 0x062800);
    CHECK(packetIn(test_unit_ready, 0, data, sizeof(data)) == 0);
    CHECK(packetIn(capacity, 0xFFFE, data, sizeof(data)) == 8 && data[2] == 1 && data[3] == 0x2B);
    CHECK(packetIn(events, 0xFFFE, data, sizeof(data)) == 8 && data[4] == 2 && data[5] == 2);
    gossamerDiskChanged(&machine, 0);           // a hard disk is not a thing that changes
    CHECK(ide(7) == 0x50);
}

}  // namespace

int main()
{
    ram = (uint8_t*)calloc(1, RAM_SIZE);
    static uint8_t rom[ROM_SIZE];
    for (uint32_t i = 0; i < sizeof(disk); i++) {
        disk[i] = (uint8_t)((i * 2654435761u) >> 13);
    }
    GossamerHost host = {};
    host.disk_blocks = diskBlocks;
    host.disk_read = diskRead;
    host.disk_write = diskWrite;
    host.disk_kind = diskKind;
    host.log = logLine;
    if (!gossamerInit(&machine, &host, ram, RAM_SIZE, rom)) {
        printf("the machine could not be set up\n");
        return 2;
    }
    machine.heathrow.base = BASE;               // where the ROM would have put it
    testRegisters();
    testIdleChannel();
    testIdentify();
    testPio();
    testDma();

    // The same machine with a CD-ROM drive on the second channel
    for (uint32_t i = 0; i < sizeof(disc); i++) {
        disc[i] = (uint8_t)((i * 2246822519u) >> 11);
    }
    cd_drive = true;
    disc_sectors = CD_SECTORS;
    gossamerReset(&machine);
    machine.heathrow.base = BASE;
    testPacketProtocol();
    testPacketCommands();
    testPacketDma();
    testDiscChange();
    printf("disk: %d of %d checks passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
