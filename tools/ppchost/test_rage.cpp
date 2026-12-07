// SPDX-License-Identifier: MPL-2.0
//
// The ATI Rage's drawing engine (emu68/src/ppcsys/ati_rage.cpp) without a guest. Mac OS 9's ATI
// acceleration extensions draw nearly everything through the engine, and a fault there shows on the screen
// only as a missing button or a black rectangle somewhere in a long run; here each operation the extensions
// were seen to use (docs/ppc/04-display.md section 8) and the ones a driver may use next are drawn into a
// small surface at the start of the video RAM and compared with the pixels they must give. The test plays
// the driver through the registers of the 16 MB aperture, as the extension does. testCardCursor checks the
// display card's pointer (display_card.cpp, docs/ppc/09-display-card.md section 4) the same way.
//
//   test_rage        prints each failed check and a count; exit status 0 when all passed

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "emu68/ppc/cpu.hpp"
#include "emu68/ppc/gossamer.hpp"
#include "emu68/ppc/memory.hpp"

using namespace Emu68::PPC;

namespace {

constexpr uint32_t RAM_SIZE = 8 * 0x100000;
constexpr uint32_t VRAM_SIZE = 0x100000;
constexpr uint32_t APERTURE = 0x82000000;
constexpr uint32_t BLOCK_0 = APERTURE + 0x7FFC00;
constexpr uint32_t BLOCK_1 = APERTURE + 0x7FF800;
constexpr int PITCH = 64;                       // pixels; the surfaces are 64 by 64

// The engine's registers
constexpr uint32_t DST_OFF_PITCH = 0x100;
constexpr uint32_t DST_Y_X = 0x10C;
constexpr uint32_t DST_HEIGHT_WIDTH = 0x118;
constexpr uint32_t DST_BRES_LNTH = 0x120;
constexpr uint32_t DST_BRES_ERR = 0x124;
constexpr uint32_t DST_BRES_INC = 0x128;
constexpr uint32_t DST_BRES_DEC = 0x12C;
constexpr uint32_t SRC_OFF_PITCH = 0x180;
constexpr uint32_t SRC_Y_X = 0x18C;
constexpr uint32_t SRC_HEIGHT1_WIDTH1 = 0x198;
constexpr uint32_t SRC_Y_X_START = 0x1A4;
constexpr uint32_t SRC_HEIGHT2_WIDTH2 = 0x1B0;
constexpr uint32_t HOST_DATA0 = 0x200;
constexpr uint32_t HOST_CNTL = 0x240;
constexpr uint32_t PAT_REG0 = 0x280;
constexpr uint32_t PAT_REG1 = 0x284;
constexpr uint32_t SC_LEFT_RIGHT = 0x2A8;
constexpr uint32_t SC_TOP_BOTTOM = 0x2B4;
constexpr uint32_t DP_BKGD_CLR = 0x2C0;
constexpr uint32_t DP_FRGD_CLR = 0x2C4;
constexpr uint32_t DP_WRITE_MASK = 0x2C8;
constexpr uint32_t DP_PIX_WIDTH = 0x2D0;
constexpr uint32_t DP_MIX = 0x2D4;
constexpr uint32_t DP_SRC = 0x2D8;
constexpr uint32_t CLR_CMP_CLR = 0x300;
constexpr uint32_t CLR_CMP_MASK = 0x304;
constexpr uint32_t CLR_CMP_CNTL = 0x308;
constexpr uint32_t FIFO_STAT = 0x310;
constexpr uint32_t GUI_TRAJ_CNTL = 0x330;
constexpr uint32_t GUI_STAT = 0x338;

// Values of DP_PIX_WIDTH: the destination, source and host widths alike
constexpr uint32_t WIDTH_8 = 0x00020202;
constexpr uint32_t WIDTH_16 = 0x00030303;
constexpr uint32_t WIDTH_32 = 0x00060606;
constexpr uint32_t LEFT_TO_RIGHT_TOP_TO_BOTTOM = 3;

Gossamer machine;
uint8_t* ram;
uint8_t* vram;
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

void logLine(void*, const char*)
{
}

// A register, written as the extension writes it: a little-endian value through a big-endian bus
void reg(uint32_t offset, uint32_t value)
{
    const uint32_t block = offset >= 0x400 ? BLOCK_1 + offset - 0x400 : BLOCK_0 + offset;
    rageWrite(&machine, block, 4, __builtin_bswap32(value));
}

uint32_t regRead(uint32_t offset)
{
    uint32_t value = 0;
    rageRead(&machine, BLOCK_0 + offset, 4, &value);
    return __builtin_bswap32(value);
}

// Host data as the Macintosh has it in memory: bytes in order, written a word at a time
void hostBytes(const uint8_t* bytes, int count)
{
    for (int i = 0; i < count; i += 4) {
        uint32_t word = 0;
        for (int j = 0; j < 4; j++) {
            word = (word << 8) | (i + j < count ? bytes[i + j] : 0);
        }
        rageWrite(&machine, BLOCK_0 + HOST_DATA0 + (i / 4 % 16) * 4, 4, word);
    }
}

uint32_t pixel(int bits, int x, int y)
{
    const uint32_t bytes = bits / 8;
    const uint8_t* at = vram + ((size_t)y * PITCH + x) * bytes;
    uint32_t value = 0;
    for (uint32_t i = 0; i < bytes; i++) {
        value = (value << 8) | at[i];
    }
    return value;
}

void setPixel(int bits, int x, int y, uint32_t value)
{
    const uint32_t bytes = bits / 8;
    uint8_t* at = vram + ((size_t)y * PITCH + x) * bytes;
    for (uint32_t i = 0; i < bytes; i++) {
        at[i] = (uint8_t)(value >> ((bytes - 1 - i) * 8));
    }
}

// The engine set to a plain state: both surfaces at the start of the video RAM, the scissors open, copy mixes,
// all planes written, no colour compare, drawing to the right and down
void engineReset(uint32_t pixel_width)
{
    memset(vram, 0, VRAM_SIZE);
    reg(DST_OFF_PITCH, (PITCH / 8) << 22);
    reg(SRC_OFF_PITCH, (PITCH / 8) << 22);
    reg(SC_LEFT_RIGHT, 0x1FFF0000);
    reg(SC_TOP_BOTTOM, 0x7FFF0000);
    reg(DP_PIX_WIDTH, pixel_width);
    reg(DP_MIX, 0x00070007);
    reg(DP_WRITE_MASK, 0xFFFFFFFF);
    reg(CLR_CMP_CNTL, 0);
    reg(GUI_TRAJ_CNTL, LEFT_TO_RIGHT_TOP_TO_BOTTOM);
    reg(HOST_CNTL, 0);
}

void rectangle(int x, int y, int width, int height)
{
    reg(DST_Y_X, ((uint32_t)x << 16) | (uint32_t)y);
    reg(DST_HEIGHT_WIDTH, ((uint32_t)width << 16) | (uint32_t)height);
}

// How many pixels of the 64 by 64 surface have `value` inside the rectangle and something else outside it
bool onlyRectangle(int bits, int left, int top, int right, int bottom, uint32_t value)
{
    for (int y = 0; y < PITCH; y++) {
        for (int x = 0; x < PITCH; x++) {
            const bool inside = x >= left && x < right && y >= top && y < bottom;
            if ((pixel(bits, x, y) == value) != inside) {
                printf("  pixel %d, %d is %x\n", x, y, pixel(bits, x, y));
                return false;
            }
        }
    }
    return true;
}

void testStatus()
{
    // The driver waits on these before every operation: the engine idle, and as many free entries in the command
    // queue (GUI_STAT bits 16 to 23) as the registers it is about to write
    CHECK((regRead(GUI_STAT) & 1) == 0);
    CHECK(((regRead(GUI_STAT) >> 16) & 0xFF) >= 16);
    CHECK(regRead(FIFO_STAT) == 0);
}

void testFill()
{
    // A solid rectangle at each depth, from the foreground colour
    const uint32_t widths[3] = {WIDTH_8, WIDTH_16, WIDTH_32};
    const int bits[3] = {8, 16, 32};
    const uint32_t colours[3] = {0x5A, 0x7C1F, 0x00336699};
    for (int i = 0; i < 3; i++) {
        engineReset(widths[i]);
        reg(DP_SRC, 0x100);
        reg(DP_FRGD_CLR, colours[i]);
        rectangle(3, 5, 10, 7);
        CHECK(onlyRectangle(bits[i], 3, 5, 13, 12, colours[i]));
    }
    // DP_SRC 1, the extension's way of filling with the background colour: the foreground (every pixel, with no
    // monochrome source) takes its colour from DP_BKGD_CLR
    engineReset(WIDTH_16);
    reg(DP_SRC, 0x001);
    reg(DP_BKGD_CLR, 0x1234);
    reg(DP_FRGD_CLR, 0x4321);
    rectangle(0, 0, 4, 4);
    CHECK(onlyRectangle(16, 0, 0, 4, 4, 0x1234));
    // The scissors: inclusive edges
    engineReset(WIDTH_8);
    reg(DP_SRC, 0x100);
    reg(DP_FRGD_CLR, 0xFF);
    reg(SC_LEFT_RIGHT, (20u << 16) | 10);
    reg(SC_TOP_BOTTOM, (30u << 16) | 25);
    rectangle(0, 0, 64, 64);
    CHECK(onlyRectangle(8, 10, 25, 21, 31, 0xFF));
}

void testMixes()
{
    // Each logical mix on a destination of 0xC and a source of 0xA (16 bits)
    const uint32_t expected[16] = {0xFFF3, 0x0000, 0xFFFF, 0x000C, 0xFFF5, 0x0006, 0xFFF9, 0x000A,
                                   0xFFF7, 0xFFFD, 0xFFFB, 0x000E, 0x0008, 0x0002, 0x0004, 0xFFF1};
    for (uint32_t function = 0; function < 16; function++) {
        engineReset(WIDTH_16);
        reg(DP_SRC, 0x100);
        reg(DP_FRGD_CLR, 0xC);
        rectangle(0, 0, 2, 1);
        reg(DP_FRGD_CLR, 0xA);
        reg(DP_MIX, function << 16);
        rectangle(0, 0, 2, 1);
        CHECK(pixel(16, 0, 0) == expected[function] && pixel(16, 1, 0) == expected[function]);
    }
    // The write mask keeps the destination's bits where it is 0
    engineReset(WIDTH_32);
    reg(DP_SRC, 0x100);
    reg(DP_FRGD_CLR, 0x11223344);
    rectangle(0, 0, 1, 1);
    reg(DP_WRITE_MASK, 0x00FF00FF);
    reg(DP_FRGD_CLR, 0xAABBCCDD);
    rectangle(0, 0, 1, 1);
    CHECK(pixel(32, 0, 0) == 0x11BB33DD);
}

void testBlits()
{
    // A copy to the right over itself: drawn from the right, as the driver asks, it keeps the picture
    engineReset(WIDTH_32);
    for (int x = 0; x < 16; x++) {
        setPixel(32, x, 0, 0x100 + x);
    }
    reg(DP_SRC, 0x300);
    reg(GUI_TRAJ_CNTL, 2);                      // right to left, top to bottom
    reg(SRC_Y_X, (15u << 16) | 0);
    reg(DST_Y_X, (19u << 16) | 0);
    reg(DST_HEIGHT_WIDTH, (16u << 16) | 1);
    bool right = true;
    for (int x = 0; x < 16; x++) {
        right = right && pixel(32, x + 4, 0) == 0x100u + x;
    }
    CHECK(right);
    // Up over itself, drawn from the bottom
    engineReset(WIDTH_16);
    for (int y = 0; y < 10; y++) {
        setPixel(16, 2, y, 0x50 + y);
    }
    reg(DP_SRC, 0x300);
    reg(GUI_TRAJ_CNTL, 1);                      // left to right, bottom to top
    reg(SRC_Y_X, (2u << 16) | 9);
    reg(DST_Y_X, (2u << 16) | 12);
    reg(DST_HEIGHT_WIDTH, (1u << 16) | 10);
    bool down = true;
    for (int y = 0; y < 10; y++) {
        down = down && pixel(16, 2, y + 3) == 0x50u + y;
    }
    CHECK(down);
    // To the left and up, drawn from the top left
    engineReset(WIDTH_8);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            setPixel(8, 10 + x, 10 + y, (uint32_t)(y * 8 + x));
        }
    }
    reg(DP_SRC, 0x300);
    reg(SRC_Y_X, (10u << 16) | 10);
    reg(DST_Y_X, (7u << 16) | 8);
    reg(DST_HEIGHT_WIDTH, (8u << 16) | 8);
    bool up_left = true;
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            up_left = up_left && pixel(8, 7 + x, 8 + y) == (uint32_t)(y * 8 + x);
        }
    }
    CHECK(up_left);
}

void testTile()
{
    // The desktop picture: a 4 by 3 tile, its rows numbered in the high nibble and columns in the low,
    // repeated from column 1 and row 2 of the tile (SRC_WIDTH1 3 = 4 - 1, SRC_HEIGHT1 1 = 3 - 2)
    engineReset(WIDTH_16);
    for (int y = 0; y < 3; y++) {
        for (int x = 0; x < 4; x++) {
            setPixel(16, 40 + x, 40 + y, (uint32_t)(0x100 + y * 16 + x));
        }
    }
    reg(DP_SRC, 0x300);
    reg(GUI_TRAJ_CNTL, 0x00030003);             // SRC_CNTL: repeat across and down
    reg(SRC_Y_X_START, (40u << 16) | 40);
    reg(SRC_HEIGHT2_WIDTH2, (4u << 16) | 3);
    reg(SRC_Y_X, (41u << 16) | 42);
    reg(SRC_HEIGHT1_WIDTH1, (3u << 16) | 1);
    rectangle(0, 0, 10, 7);
    bool tiled = true;
    for (int y = 0; y < 7; y++) {
        for (int x = 0; x < 10; x++) {
            const int tile_x = (x + 1) % 4;
            const int tile_y = (y + 2) % 3;
            tiled = tiled && pixel(16, x, y) == (uint32_t)(0x100 + tile_y * 16 + tile_x);
        }
    }
    CHECK(tiled);
}

void testHostColour()
{
    // 16-bit pixels from the host, as the extension sends an icon: 3 wide, rows packed, the rest of the group of
    // sixteen registers padded; the host's byte order flag set as the extension sets it
    engineReset(WIDTH_16);
    reg(DP_SRC, 0x200);
    reg(HOST_CNTL, 2);
    rectangle(5, 6, 3, 2);
    const uint8_t data[12] = {0x11, 0x01, 0x11, 0x02, 0x11, 0x03, 0x22, 0x01, 0x22, 0x02, 0x22, 0x03};
    hostBytes(data, 12);
    const uint8_t padding[52] = {0xEE};
    hostBytes(padding, 52);
    CHECK(pixel(16, 5, 6) == 0x1101 && pixel(16, 6, 6) == 0x1102 && pixel(16, 7, 6) == 0x1103);
    CHECK(pixel(16, 5, 7) == 0x2201 && pixel(16, 6, 7) == 0x2202 && pixel(16, 7, 7) == 0x2203);
    CHECK(pixel(16, 8, 6) == 0 && pixel(16, 5, 8) == 0);
    // 32 bits, clipped on the left by the scissors as the extension clips an icon that starts at an odd pixel
    engineReset(WIDTH_32);
    reg(DP_SRC, 0x200);
    reg(SC_LEFT_RIGHT, (63u << 16) | 1);
    rectangle(0, 0, 2, 1);
    const uint8_t pair[8] = {0, 0xAA, 0xAA, 0xAA, 0, 0x12, 0x34, 0x56};
    hostBytes(pair, 8);
    CHECK(pixel(32, 0, 0) == 0 && pixel(32, 1, 0) == 0x123456);
}

void testHostMono()
{
    // Text: one bit a pixel from the host, foreground where 1, background where 0, the leftmost pixel in the most
    // significant bit, rows packed without a gap (10 pixels a row)
    engineReset(WIDTH_8);
    reg(DP_PIX_WIDTH, 0x00000202);              // host data 1 bit
    reg(DP_SRC, 0x00020100);                    // the bit from the host; foreground and background colours
    reg(DP_FRGD_CLR, 0xFF);
    reg(DP_BKGD_CLR, 0x11);
    rectangle(0, 0, 10, 2);
    const uint8_t rows[4] = {0xC0, 0x7F, 0x80, 0x00};      // 1100000001 1111111000 (and padding)
    hostBytes(rows, 4);
    const char* expected[2] = {"1100000001", "1111111000"};
    bool text = true;
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 10; x++) {
            text = text && pixel(8, x, y) == (expected[y][x] == '1' ? 0xFFu : 0x11u);
        }
    }
    CHECK(text);
    // The same with a transparent background (its mix is the destination) and each row from a new byte
    engineReset(WIDTH_16);
    reg(DP_PIX_WIDTH, 0x00000303);
    reg(DP_SRC, 0x00020100);
    reg(DP_MIX, 0x00070003);
    reg(DP_FRGD_CLR, 0x7FFF);
    reg(HOST_CNTL, 1);
    for (int x = 0; x < 12; x++) {
        setPixel(16, x, 1, 0x0055);
    }
    rectangle(0, 0, 12, 2);
    const uint8_t aligned[4] = {0xF0, 0x10, 0x81, 0x80};   // 111100000001, 100000011000
    hostBytes(aligned, 4);
    const char* transparent[2] = {"111100000001", "100000011000"};
    bool kept = true;
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 12; x++) {
            const uint32_t behind = y == 1 ? 0x0055 : 0;
            kept = kept && pixel(16, x, y) == (transparent[y][x] == '1' ? 0x7FFFu : behind);
        }
    }
    CHECK(kept);
    // Least significant bit first, when DP_PIX_WIDTH says so
    engineReset(WIDTH_8);
    reg(DP_PIX_WIDTH, 0x01000202);
    reg(DP_SRC, 0x00020100);
    reg(DP_FRGD_CLR, 0xFF);
    reg(DP_BKGD_CLR, 0x00);
    rectangle(0, 0, 8, 1);
    const uint8_t reversed[4] = {0x03, 0, 0, 0};
    hostBytes(reversed, 4);
    CHECK(pixel(8, 0, 0) == 0xFF && pixel(8, 1, 0) == 0xFF && pixel(8, 2, 0) == 0 && pixel(8, 7, 0) == 0);
}

void testPatterns()
{
    // The 8x8 monochrome pattern: a checkerboard in row 0 and a solid row 1, the rest empty
    engineReset(WIDTH_8);
    reg(DP_SRC, 0x00010100);                    // the bit from the pattern
    reg(GUI_TRAJ_CNTL, 0x01000003);             // PAT_CNTL: the monochrome pattern
    reg(PAT_REG0, 0x0000FFAA);
    reg(PAT_REG1, 0);
    reg(DP_FRGD_CLR, 0x80);
    reg(DP_BKGD_CLR, 0x01);
    rectangle(0, 0, 16, 9);
    CHECK(pixel(8, 0, 0) == 0x80 && pixel(8, 1, 0) == 0x01 && pixel(8, 8, 0) == 0x80 && pixel(8, 9, 0) == 0x01);
    CHECK(pixel(8, 3, 1) == 0x80 && pixel(8, 3, 2) == 0x01 && pixel(8, 0, 8) == 0x80);
    // The 8x1 colour pattern
    engineReset(WIDTH_8);
    reg(DP_SRC, 0x400);
    reg(GUI_TRAJ_CNTL, 0x04000003);
    reg(PAT_REG0, 0x04030201);
    reg(PAT_REG1, 0x08070605);
    rectangle(0, 0, 16, 2);
    CHECK(pixel(8, 0, 0) == 1 && pixel(8, 7, 0) == 8 && pixel(8, 9, 1) == 2);
}

void testCompare()
{
    // A copy that leaves the destination alone where the source is the transparent colour
    engineReset(WIDTH_16);
    setPixel(16, 0, 10, 0x1111);
    setPixel(16, 1, 10, 0x2222);
    setPixel(16, 2, 10, 0x1111);
    for (int x = 0; x < 3; x++) {
        setPixel(16, x, 0, 0x7777);
    }
    reg(DP_SRC, 0x300);
    reg(CLR_CMP_CLR, 0x1111);
    reg(CLR_CMP_MASK, 0xFFFF);
    reg(CLR_CMP_CNTL, 0x01000005);              // the source pixel, equal
    reg(SRC_Y_X, 10);
    rectangle(0, 0, 3, 1);
    CHECK(pixel(16, 0, 0) == 0x7777 && pixel(16, 1, 0) == 0x2222 && pixel(16, 2, 0) == 0x7777);
}

void testLine()
{
    // From 2, 3 to the right, one step down every second pixel: 8 pixels with the last
    engineReset(WIDTH_8);
    reg(DP_SRC, 0x100);
    reg(DP_FRGD_CLR, 0x99);
    reg(GUI_TRAJ_CNTL, 0x23);                   // to the right and down, X major, the last pixel drawn
    reg(DST_Y_X, (2u << 16) | 3);
    // dx 8, dy 4: error 2dy - dx = 0, increment 2dy = 8, decrement 2(dy - dx) = -8
    reg(DST_BRES_ERR, 0);
    reg(DST_BRES_INC, 8);
    reg(DST_BRES_DEC, (uint32_t)-8 & 0x3FFFF);
    reg(DST_BRES_LNTH, 8);
    const int expected_y[8] = {3, 4, 4, 5, 5, 6, 6, 7};
    bool line = true;
    for (int i = 0; i < 8; i++) {
        line = line && pixel(8, 2 + i, expected_y[i]) == 0x99;
    }
    CHECK(line);
}

void testDcbz()
{
    // The extension's way of sending host data: dcbz on HOST_DATA0, eight words stored, dcbst. A 750 keeps the
    // dcbz's zeros in its cache, so the core must not send them to the chip, where they would become pixels.
    engineReset(WIDTH_16);
    reg(DP_SRC, 0x200);
    reg(HOST_CNTL, 2);
    rectangle(0, 0, 2, 1);
    constexpr uint32_t CODE = 0x1000;
    physicalWrite(&machine.cpu, CODE, 4, 0x7C0027EC);       // dcbz r0, r4
    Cpu* cpu = &machine.cpu;
    const uint32_t saved_pc = cpu->pc;
    const uint32_t saved_msr = cpu->msr;
    const uint32_t saved_r4 = cpu->gpr[4];
    cpuSetMsr(cpu, 0);                                      // translation off: addresses are physical
    cpu->pc = CODE;
    cpu->gpr[4] = BLOCK_0 + HOST_DATA0;
    cpuRun(cpu, 1);
    const uint8_t data[4] = {0x12, 0x34, 0x56, 0x78};
    hostBytes(data, 4);
    cpu->gpr[4] = saved_r4;
    cpu->pc = saved_pc;
    cpuSetMsr(cpu, saved_msr);
    CHECK(pixel(16, 0, 0) == 0x1234 && pixel(16, 1, 0) == 0x5678);
}

}  // namespace

// The display card's pointer: drawn over the rows by gossamerCardRow where the mode says it is, clipped at the
// picture's edges, without marking the picture changed
uint32_t card_vram[64 * 64];
constexpr uint32_t CARD_REGISTERS = 0x81000000;
constexpr uint32_t CARD_FRAME = 0x84000000;

void cardReg(uint32_t offset, uint32_t value)
{
    cardWrite(&machine, CARD_REGISTERS + offset, 4, value);
}

void cardBar(uint32_t reg_number, uint32_t address)
{
    for (uint32_t i = 0; i < 4; i++) {
        cardConfigWrite(&machine, 0, reg_number + i, (uint8_t)(address >> (i * 8)));
    }
}

void testCardCursor()
{
    static uint8_t card_rom[16];
    CHECK(gossamerAttachCard(&machine, 0, (uint8_t*)card_vram, sizeof(card_vram), card_rom, sizeof(card_rom)));
    gossamerCardAddMode(&machine, 0, 64, 64, CARD_DEPTH_32);
    cardBar(0x10, CARD_FRAME);
    cardBar(0x14, CARD_REGISTERS);
    cardReg(0x20, 64);
    cardReg(0x24, 64);
    cardReg(0x28, 32);
    cardReg(0x30, 1);
    for (int i = 0; i < 64 * 64; i++) {
        card_vram[i] = __builtin_bswap32(0x00112233);   // x R G B in memory
    }
    uint32_t value = 0;
    CHECK(cardRead(&machine, CARD_REGISTERS + 0x04, 4, &value) && value == 2);
    gossamerCardChanged(&machine, 0);
    const uint32_t moves = machine.cards[0].cursor_moves;
    // A 2 x 2 pointer: a colour and an inverting pixel above, nothing and the colour below
    cardReg(0x6C, 2 | (2 << 16));
    cardReg(0x400, 0x00FEFFFF);
    cardReg(0x420, 0xFF00FFFF);
    cardReg(0x70, 0);
    cardReg(0x74, 0x00ABCDEF);
    cardReg(0x60, 10);
    cardReg(0x64, 5);
    cardReg(0x68, 1);
    CHECK(!gossamerCardChanged(&machine, 0));
    CHECK(machine.cards[0].cursor_moves != moves);
    DisplayMode mode;
    uint32_t row[64];
    CHECK(gossamerCardMode(&machine, 0, &mode) && mode.card_cursor && mode.cursor_x == 10 && mode.cursor_y == 5);
    gossamerCardRow(&machine, 0, &mode, 5, row);
    CHECK(row[9] == 0x112233 && row[10] == 0xABCDEF && row[11] == 0xEEDDCC && row[12] == 0x112233);
    gossamerCardRow(&machine, 0, &mode, 6, row);
    CHECK(row[10] == 0x112233 && row[11] == 0xABCDEF);
    gossamerCardRow(&machine, 0, &mode, 7, row);
    CHECK(row[10] == 0x112233 && row[11] == 0x112233);
    // Half off the left edge, then the right
    cardReg(0x60, (uint32_t)-1);
    CHECK(cardRead(&machine, CARD_REGISTERS + 0x60, 4, &value) && value == 0xFFFFFFFF);
    CHECK(gossamerCardMode(&machine, 0, &mode));
    gossamerCardRow(&machine, 0, &mode, 5, row);
    CHECK(row[0] == 0xEEDDCC && row[1] == 0x112233);
    cardReg(0x60, 63);
    CHECK(gossamerCardMode(&machine, 0, &mode));
    gossamerCardRow(&machine, 0, &mode, 5, row);
    CHECK(row[62] == 0x112233 && row[63] == 0xABCDEF);
    // Hidden: the picture alone
    cardReg(0x68, 0);
    CHECK(gossamerCardMode(&machine, 0, &mode) && !mode.card_cursor);
    gossamerCardRow(&machine, 0, &mode, 5, row);
    CHECK(row[63] == 0x112233);
}

// The pages of the card's frame buffer the guest wrote to, as the write TLB shows them (after testCardCursor)
void testCardPages()
{
    for (int mode = 0; mode < TLB_MODES; mode++) {
        for (int i = 0; i < TLB_SIZE; i++) {
            machine.cpu.tlb_write_all[mode][i].tag = TLB_INVALID;
        }
    }
    uint32_t pages[1] = {};
    bool whole = true;
    machine.cards[0].changed = false;
    CHECK(!gossamerCardDirty(&machine, 0, pages, 32, &whole) && !whole && pages[0] == 0);
    // Pages 1 and 3 written (in two of the modes), and a page beyond the frame buffer
    machine.cpu.tlb_write_all[0][5] = {0x10005000, CARD_FRAME + 0x1000, 0};
    machine.cpu.tlb_write_all[1][9] = {0x20009000, CARD_FRAME + 0x3000, 0};
    machine.cpu.tlb_write_all[0][7] = {0x10007000, CARD_FRAME + 0x10000, 0};
    CHECK(gossamerCardDirty(&machine, 0, pages, 32, &whole) && !whole && pages[0] == 0x0A);
    CHECK(machine.cpu.tlb_write_all[0][5].tag == TLB_INVALID && machine.cpu.tlb_write_all[1][9].tag == TLB_INVALID);
    CHECK(machine.cpu.tlb_write_all[0][7].tag != TLB_INVALID);         // not the card's: left alone
    // Seen once: the next write is a new entry
    pages[0] = 0;
    CHECK(!gossamerCardDirty(&machine, 0, pages, 32, &whole) && pages[0] == 0);
    // A page past what the caller keeps: the whole picture
    machine.cpu.tlb_write_all[2][3] = {0x30003000, CARD_FRAME + 0x3000, 0};
    CHECK(gossamerCardDirty(&machine, 0, pages, 2, &whole) && whole && pages[0] == 0);
    // A register's change: the whole picture
    machine.cards[0].changed = true;
    CHECK(gossamerCardDirty(&machine, 0, pages, 32, &whole) && whole);
    machine.cpu.tlb_write_all[0][7].tag = TLB_INVALID;
}

int main()
{
    ram = (uint8_t*)calloc(1, RAM_SIZE);
    vram = (uint8_t*)calloc(1, VRAM_SIZE);
    static uint8_t rom[ROM_SIZE];
    GossamerHost host = {};
    host.log = logLine;
    if (!gossamerInit(&machine, &host, ram, RAM_SIZE, rom) || !gossamerAttachDisplay(&machine, vram, VRAM_SIZE)) {
        printf("the machine could not be set up\n");
        return 2;
    }
    // The 16 MB aperture where Open Firmware puts it, memory decoding on
    rageConfigWrite(&machine, 0x13, APERTURE >> 24);
    rageConfigWrite(&machine, 0x04, 0x03);
    testStatus();
    testFill();
    testMixes();
    testBlits();
    testTile();
    testHostColour();
    testHostMono();
    testPatterns();
    testCompare();
    testLine();
    testDcbz();
    testCardCursor();
    testCardPages();
    printf("rage: %d of %d checks passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
