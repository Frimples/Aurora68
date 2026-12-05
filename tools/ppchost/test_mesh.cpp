// SPDX-License-Identifier: MPL-2.0
//
// MESH, the SCSI cell (emu68/src/ppcsys/mesh.cpp), without a guest: the test plays the driver through
// the same bus functions the core calls, and a SCSI target written here plays the bus behind the cell
// (the ScsiBus back end of gossamer.hpp). It exists because no Mac OS has reached its SCSI driver on this
// machine yet: the sequencer's commands, the FIFO, the DBDMA channel, the exceptions and the two things
// the cell does to messages (docs/ppc/06-se.md section 5) would otherwise wait for it to find their
// faults. The target is a disk of 64 blocks at ID 3 that knows TEST UNIT READY, INQUIRY, READ(6),
// WRITE(6) and answers anything else with CHECK CONDITION; it is this test's own model, not a drive.
//
//   test_mesh        prints each failed check and a count; exit status 0 when all passed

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
constexpr uint32_t MESH = BASE + 0x10000;
constexpr uint32_t DMA = BASE + 0x8000;          // DBDMA channel 0
constexpr uint32_t RAM_SIZE = 8 * 0x100000;
constexpr uint32_t PROGRAM = 0x1000;
constexpr uint32_t BUFFER = 0x10000;
constexpr uint32_t TARGET_ID = 3;
constexpr uint32_t BLOCKS = 64;

// MESH's registers and bits, as the driver knows them
enum { COUNT_LOW, COUNT_HIGH, FIFO, SEQUENCE, BUS_STATUS_0, BUS_STATUS_1, FIFO_COUNT, EXCEPTION, ERROR,
       INTERRUPT_MASK, INTERRUPT, SOURCE_ID, DESTINATION_ID, SYNC, MESH_ID, SELECTION_TIMEOUT };
enum { ARBITRATE = 1, SELECT, COMMAND, STATUS, DATA_OUT, DATA_IN, MESSAGE_OUT, MESSAGE_IN, BUS_FREE };
constexpr uint8_t WITH_DMA = 0x80;
constexpr uint8_t WITH_ATTENTION = 0x20;
constexpr uint8_t DONE = 1;
constexpr uint8_t EXCEPTED = 2;
constexpr uint8_t FAILED = 4;

Gossamer machine;
uint8_t* ram;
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

// ---- The target ----

struct Target {
    ScsiPhase phase;
    bool attention;
    uint8_t command[12];
    uint32_t command_count;
    uint8_t messages[16];           // what came in the message out phase
    uint32_t message_count;
    uint8_t data[512 * 4];
    uint32_t data_count;
    uint32_t data_position;
    uint32_t write_block;
    uint8_t status;
    uint8_t disk[BLOCKS * 512];
    int selections;
    int resets;
};

Target target;

void targetExecute()
{
    const uint8_t* c = target.command;
    target.status = 0;
    target.data_position = 0;
    target.data_count = 0;
    switch (c[0]) {
        case 0x00:
            target.phase = SCSI_STATUS;
            break;
        case 0x12:
            memset(target.data, 0, 36);
            memcpy(target.data + 8, "TEST    DISK            1.0 ", 28);
            target.data_count = c[4] < 36 ? c[4] : 36;
            target.phase = SCSI_DATA_IN;
            break;
        case 0x08: {
            const uint32_t block = ((c[1] & 0x1F) << 16) | (c[2] << 8) | c[3];
            memcpy(target.data, target.disk + block * 512, c[4] * 512);
            target.data_count = c[4] * 512;
            target.phase = SCSI_DATA_IN;
            break;
        }
        case 0x0A:
            target.write_block = ((c[1] & 0x1F) << 16) | (c[2] << 8) | c[3];
            target.data_count = c[4] * 512;
            target.phase = SCSI_DATA_OUT;
            break;
        default:
            target.status = 2;
            target.phase = SCSI_STATUS;
            break;
    }
}

bool targetSelect(void*, uint8_t, uint8_t id, bool attention)
{
    if (id != TARGET_ID) {
        return false;
    }
    target.selections++;
    target.attention = attention;
    target.command_count = 0;
    target.message_count = 0;
    target.phase = attention ? SCSI_MESSAGE_OUT : SCSI_COMMAND;
    return true;
}

ScsiPhase targetPhase(void*)
{
    return target.phase;
}

uint32_t targetRead(void*, ScsiPhase phase, uint8_t* data, uint32_t count)
{
    uint32_t moved = 0;
    while (moved < count && target.phase == phase) {
        if (phase == SCSI_DATA_IN) {
            data[moved++] = target.data[target.data_position++];
            if (target.data_position == target.data_count) {
                target.phase = SCSI_STATUS;
            }
        } else if (phase == SCSI_STATUS) {
            data[moved++] = target.status;
            target.phase = SCSI_MESSAGE_IN;
        } else if (phase == SCSI_MESSAGE_IN) {
            data[moved++] = 0;                  // COMMAND COMPLETE
            target.phase = SCSI_BUS_FREE;
        } else {
            break;
        }
    }
    return moved;
}

uint32_t targetWrite(void*, ScsiPhase phase, const uint8_t* data, uint32_t count)
{
    uint32_t moved = 0;
    while (moved < count && target.phase == phase) {
        if (phase == SCSI_MESSAGE_OUT) {
            target.messages[target.message_count++ & 15] = data[moved++];
            if (moved == count) {
                target.phase = SCSI_COMMAND;    // the initiator lets attention go with the last byte
            }
        } else if (phase == SCSI_COMMAND) {
            target.command[target.command_count++] = data[moved++];
            if (target.command_count == 6) {
                targetExecute();
            }
        } else if (phase == SCSI_DATA_OUT) {
            target.data[target.data_position++] = data[moved++];
            if (target.data_position == target.data_count) {
                memcpy(target.disk + target.write_block * 512, target.data, target.data_count);
                target.phase = SCSI_STATUS;
            }
        } else {
            break;
        }
    }
    return moved;
}

void targetAttention(void*, bool asserted)
{
    target.attention = asserted;
}

void targetReset(void*)
{
    target.resets++;
    target.phase = SCSI_BUS_FREE;
}

// ---- The driver ----

uint32_t rd(uint32_t address, int size)
{
    return machine.cpu.bus.read(machine.cpu.bus.opaque, address, size);
}

void wr(uint32_t address, int size, uint32_t value)
{
    machine.cpu.bus.write(machine.cpu.bus.opaque, address, size, value);
}

uint8_t mesh(uint32_t reg)
{
    return (uint8_t)rd(MESH + reg * 16, 1);
}

void mesh(uint32_t reg, uint8_t value)
{
    wr(MESH + reg * 16, 1, value);
}

void put32(uint32_t address, uint32_t value)
{
    ram[address] = (uint8_t)value;
    ram[address + 1] = (uint8_t)(value >> 8);
    ram[address + 2] = (uint8_t)(value >> 16);
    ram[address + 3] = (uint8_t)(value >> 24);
}

// A sequencer command with its count; the interrupt register afterwards, which is then cleared
uint8_t step(uint8_t command, uint16_t count)
{
    mesh(COUNT_LOW, (uint8_t)count);
    mesh(COUNT_HIGH, (uint8_t)(count >> 8));
    mesh(SEQUENCE, command);
    return mesh(INTERRUPT);
}

uint8_t take()
{
    const uint8_t value = mesh(INTERRUPT);
    mesh(INTERRUPT, value);
    return value;
}

// Arbitration, selection with attention, IDENTIFY and a six-byte command
void begin(const uint8_t* command, uint8_t identify = 0xC0)
{
    mesh(DESTINATION_ID, TARGET_ID);
    CHECK(step(ARBITRATE, 0) == DONE);
    take();
    CHECK(step(SELECT | WITH_ATTENTION, 0) == DONE);
    take();
    CHECK((mesh(BUS_STATUS_0) & 0x27) == 0x26);         // REQ and phase 6: message out
    CHECK(mesh(BUS_STATUS_1) & 0x40);
    CHECK(step(MESSAGE_OUT, 1) == 0);
    mesh(FIFO, identify);
    CHECK(take() == DONE);
    CHECK((mesh(BUS_STATUS_0) & 0x27) == 0x22);         // command
    CHECK(step(COMMAND, 6) == 0);
    for (int i = 0; i < 6; i++) {
        mesh(FIFO, command[i]);
    }
    CHECK(take() == DONE);
}

// Status, the message, and the bus free again
void finish(uint8_t expected_status)
{
    // The target asks for the status byte; after an incoming phase the cell still holds its acknowledge
    // and shows that phase without a request until the next command
    const uint8_t lines = mesh(BUS_STATUS_0);
    CHECK((lines & 0x27) == 0x23 || (lines & 0x30) == 0x10);
    CHECK(step(STATUS, 1) == DONE);
    take();
    CHECK(mesh(FIFO_COUNT) == 1);
    CHECK(mesh(FIFO) == expected_status);
    CHECK(step(MESSAGE_IN, 1) == DONE);
    take();
    CHECK(mesh(FIFO) == 0);
    CHECK(step(BUS_FREE, 0) == DONE);
    take();
    CHECK(mesh(BUS_STATUS_0) == 0 && !(mesh(BUS_STATUS_1) & 0x40));
}

void testEmptyBus()
{
    mesh(DESTINATION_ID, 5);
    CHECK(step(ARBITRATE, 0) == DONE);
    take();
    CHECK(step(SELECT | WITH_ATTENTION, 0) == 0);
    gossamerRun(&machine, 200000);                      // the selection timeout, in machine time
    CHECK(mesh(INTERRUPT) == (DONE | EXCEPTED));
    CHECK(mesh(EXCEPTION) == 0x01);
    take();
    CHECK(mesh(EXCEPTION) == 0);
    CHECK(step(COMMAND, 6) == EXCEPTED);                // nothing drives the bus
    take();
}

void testInquiry()
{
    static const uint8_t INQUIRY[6] = {0x12, 0, 0, 0, 36, 0};
    begin(INQUIRY);
    CHECK(target.messages[0] == 0x80);                  // IDENTIFY without the disconnect privilege
    CHECK((mesh(BUS_STATUS_0) & 0x27) == 0x21);         // data in
    // "Bus free" while the target asks for a byte: a phase mismatch, not a wait
    CHECK(step(BUS_FREE, 0) == EXCEPTED);
    CHECK(mesh(EXCEPTION) == 0x02);
    take();
    // Through the FIFO, more than it holds at once
    CHECK(step(DATA_IN, 36) == 0);
    uint8_t data[36];
    for (int i = 0; i < 36; i++) {
        data[i] = mesh(FIFO);
    }
    CHECK(take() == DONE);
    CHECK(memcmp(data + 8, "TEST    DISK", 12) == 0);
    CHECK((mesh(BUS_STATUS_0) & 0x37) == 0x11);         // data in, acknowledge held, no request
    CHECK(mesh(COUNT_LOW) == 0);
    finish(0);
}

void testPhaseMismatch()
{
    // The driver asks for 255 bytes of an answer that has 36: the target goes on to status
    static const uint8_t INQUIRY[6] = {0x12, 0, 0, 0, 36, 0};
    begin(INQUIRY);
    step(DATA_IN, 255);
    for (int i = 0; i < 36; i++) {
        mesh(FIFO);
    }
    CHECK(mesh(INTERRUPT) == EXCEPTED);
    CHECK(mesh(EXCEPTION) == 0x02);
    CHECK(mesh(COUNT_LOW) == 255 - 36);
    take();
    finish(0);
    // A command for the wrong phase from the start
    static const uint8_t READY[6] = {0, 0, 0, 0, 0, 0};
    begin(READY);
    CHECK(step(DATA_IN, 1) == EXCEPTED);
    CHECK(mesh(EXCEPTION) == 0x02);
    take();
    finish(0);
    // An unknown command: CHECK CONDITION
    static const uint8_t UNKNOWN[6] = {0x1B, 0, 0, 0, 0, 0};
    begin(UNKNOWN);
    finish(2);
}

void dmaProgram(bool input, uint32_t count)
{
    // One INPUT_LAST or OUTPUT_LAST, then STOP
    put32(PROGRAM, ((input ? 0x3000u : 0x1000u) << 16) | count);
    put32(PROGRAM + 4, BUFFER);
    put32(PROGRAM + 8, 0);
    put32(PROGRAM + 12, 0);
    put32(PROGRAM + 16, 0x70000000);
    put32(PROGRAM + 20, 0);
    put32(PROGRAM + 24, 0);
    put32(PROGRAM + 28, 0);
    wr(DMA + 0x0C, 4, __builtin_bswap32(PROGRAM));
    wr(DMA + 0x00, 4, __builtin_bswap32(0x80008000));   // RUN
}

void testReadWrite()
{
    for (uint32_t i = 0; i < sizeof(target.disk); i++) {
        target.disk[i] = (uint8_t)(i * 7 + (i >> 9));
    }
    // READ(6) of two blocks through the DBDMA channel, the channel started before the command
    static const uint8_t READ[6] = {0x08, 0, 0, 5, 2, 0};
    begin(READ);
    dmaProgram(true, 1024);
    CHECK(step(DATA_IN | WITH_DMA, 1024) == DONE);
    take();
    CHECK(memcmp(ram + BUFFER, target.disk + 5 * 512, 1024) == 0);
    wr(DMA + 0x00, 4, __builtin_bswap32(0x80000000));   // stop
    finish(0);
    // WRITE(6) of one block, the command given first and the channel started afterwards
    static const uint8_t WRITE[6] = {0x0A, 0, 0, 9, 1, 0};
    for (uint32_t i = 0; i < 512; i++) {
        ram[BUFFER + i] = (uint8_t)(0xA5 ^ i);
    }
    begin(WRITE);
    CHECK(step(DATA_OUT | WITH_DMA, 512) == 0);
    dmaProgram(false, 512);
    CHECK(take() == DONE);
    CHECK(memcmp(ram + BUFFER, target.disk + 9 * 512, 512) == 0);
    wr(DMA + 0x00, 4, __builtin_bswap32(0x80000000));
    finish(0);
    // WRITE(6) through the FIFO
    static const uint8_t WRITE_2[6] = {0x0A, 0, 0, 10, 1, 0};
    begin(WRITE_2);
    CHECK(step(DATA_OUT, 512) == 0);
    for (uint32_t i = 0; i < 512; i++) {
        mesh(FIFO, (uint8_t)(i * 3));
    }
    CHECK(take() == DONE);
    CHECK(target.disk[10 * 512 + 100] == (uint8_t)(100 * 3));
    finish(0);
}

void testMessages()
{
    // IDENTIFY and a synchronous transfer request in one message: the target gets the IDENTIFY alone, and
    // the driver is told MESSAGE REJECT before the target's own phase is seen
    static const uint8_t READY[6] = {0, 0, 0, 0, 0, 0};
    mesh(DESTINATION_ID, TARGET_ID);
    step(ARBITRATE, 0);
    take();
    CHECK(step(SELECT | WITH_ATTENTION, 0) == DONE);
    take();
    static const uint8_t MESSAGE[6] = {0xC0, 0x01, 0x03, 0x01, 0x19, 0x0F};
    CHECK(step(MESSAGE_OUT | WITH_ATTENTION, 6) == 0);
    for (int i = 0; i < 6; i++) {
        mesh(FIFO, MESSAGE[i]);
    }
    CHECK(take() == DONE);
    CHECK(target.message_count == 1 && target.messages[0] == 0x80);
    CHECK((mesh(BUS_STATUS_0) & 0x27) == 0x27);         // message in
    CHECK(step(MESSAGE_IN, 1) == DONE);
    take();
    CHECK(mesh(FIFO) == 0x07);
    CHECK((mesh(BUS_STATUS_0) & 0x37) == 0x17);         // the acknowledge of that byte is held: no request yet
    step(COMMAND, 6);
    for (int i = 0; i < 6; i++) {
        mesh(FIFO, READY[i]);
    }
    CHECK(take() == DONE);
    finish(0);
}

void testReset()
{
    static const uint8_t READY[6] = {0, 0, 0, 0, 0, 0};
    begin(READY);
    const int resets = target.resets;
    mesh(BUS_STATUS_1, 0x80);
    CHECK(target.resets == resets + 1);
    CHECK(mesh(INTERRUPT) == FAILED);
    CHECK(mesh(ERROR) == 0x20);
    mesh(BUS_STATUS_1, 0);
    take();
    CHECK(mesh(ERROR) == 0);
    CHECK(!(mesh(BUS_STATUS_1) & 0x40));
    // The target lets go in the middle of a connection: the next phase command reports it
    begin(READY);
    target.phase = SCSI_BUS_FREE;
    CHECK(step(STATUS, 1) == FAILED);
    CHECK(mesh(ERROR) == 0x40);
    take();
}

}  // namespace

int main()
{
    ram = (uint8_t*)calloc(1, RAM_SIZE);
    uint8_t* rom = (uint8_t*)calloc(1, ROM_SIZE);
    GossamerHost host = {};
    if (!gossamerInit(&machine, &host, ram, RAM_SIZE, rom)) {
        printf("the machine could not be set up\n");
        return 2;
    }
    machine.instructions_per_microsecond = 10;
    gossamerReset(&machine);
    // Heathrow's registers where Open Firmware puts them
    machine.heathrow.base = BASE;
    CHECK(mesh(MESH_ID) == 4);

    testEmptyBus();
    ScsiBus bus = {};
    bus.select = targetSelect;
    bus.phase = targetPhase;
    bus.read = targetRead;
    bus.write = targetWrite;
    bus.attention = targetAttention;
    bus.reset = targetReset;
    gossamerAttachScsi(&machine, &bus);
    testInquiry();
    testPhaseMismatch();
    testReadWrite();
    testMessages();
    testReset();
    mesh(DESTINATION_ID, 5);                            // an ID nobody has, with a bus attached
    step(ARBITRATE, 0);
    take();
    CHECK(step(SELECT, 0) == 0);
    gossamerRun(&machine, 200000);
    CHECK(mesh(EXCEPTION) == 0x01);

    printf("test_mesh: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
