/* SPDX-License-Identifier: MPL-2.0
 *
 * driver.c: the native display driver (ndrv) of AuroraPPC's display card (docs/ppc/09-display-card.md).
 *
 * Backstory. The card (emu68/src/ppcsys/display_card.cpp) is a frame buffer in the Pi's memory with a page of
 * registers: how many modes it has, each one's width, height and depths, and the mode to show. Its expansion
 * ROM gives Mac OS this driver as the property driver,AAPL,MacOS,PowerPC. The Display Manager asks the driver
 * which resolutions there are (cscGetNextResolution), what each looks like at each depth
 * (cscGetVideoParameters), and switches between them (cscSwitchMode, cscSetMode); QuickDraw draws into the
 * frame buffer directly. The card's pointer (cscSetHardwareCursor, cscDrawHardwareCursor) is drawn over the picture
 * by the host, so that moving it rewrites no pixel of the frame buffer (docs/ppc/09-display-card.md section 4).
 * Written from Apple's Designing PCI Cards and Drivers for Power Macintosh Computers and
 * the Display Device Driver Guide; built with powerpc-linux-gnu-gcc in small-data mode and made a PEF
 * container by tools/mac/elf2pef.py (the reasons are in glue.S).
 */
#include "macos.h"

/* The card's registers (display_card.cpp), as 32-bit words */
enum {
    REG_MAGIC = 0x00 / 4,
    REG_VERSION = 0x04 / 4,
    REG_MODE_COUNT = 0x08 / 4,
    REG_MODE_SELECT = 0x0C / 4,
    REG_MODE_WIDTH = 0x10 / 4,
    REG_MODE_HEIGHT = 0x14 / 4,
    REG_MODE_DEPTHS = 0x18 / 4,
    REG_WIDTH = 0x20 / 4,
    REG_HEIGHT = 0x24 / 4,
    REG_DEPTH = 0x28 / 4,
    REG_ROW_BYTES = 0x2C / 4,
    REG_COMMIT = 0x30 / 4,
    REG_BLANK = 0x34 / 4,
    REG_PALETTE_INDEX = 0x40 / 4,
    REG_PALETTE_DATA = 0x44 / 4,
    REG_CURSOR_X = 0x60 / 4,
    REG_CURSOR_Y = 0x64 / 4,
    REG_CURSOR_VISIBLE = 0x68 / 4,
    REG_CURSOR_SIZE = 0x6C / 4,
    REG_CURSOR_COLOR_INDEX = 0x70 / 4,
    REG_CURSOR_COLOR_DATA = 0x74 / 4,
    REG_CURSOR_IMAGE = 0x400 / 4    /* 32 rows of 32 bytes */
};
#define CARD_MAGIC 0x41363844       /* 'A68D' */
#define MAX_MODES 16

typedef struct {
    UInt32 width;
    UInt32 height;
    UInt32 depths;          /* bit 0 1 bit, 1 2, 2 4, 3 8, 4 16, 5 32 */
} Mode;

static volatile UInt32* registers;
static UInt8* frame;
static Mode modes[MAX_MODES];
static UInt32 mode_count;
static UInt32 current_mode;         /* a display mode ID: 1 to mode_count */
static UInt32 current_depth_mode;   /* kDepthMode1 and up */
static UInt32 preferred_mode = 1;
static UInt32 preferred_depth_mode = kDepthMode1;
static UInt8 default_mode;
static SInt16 gray;
static UInt8 palette[256 * 3];

/* The pointer: up to 32 x 32, a byte a pixel; values 0 to 253 are colours, 254 inverts, 255 is clear (the card's
 * CARD_CURSOR_INVERT and CARD_CURSOR_CLEAR) */
#define CURSOR_SIZE 32
#define CURSOR_COLORS 254
#define CURSOR_INVERT 254
#define CURSOR_CLEAR 255
static int has_cursor;              /* the card draws a pointer (its version 2) */
static UInt32 cursor_encodings[CURSOR_COLORS];
static UInt8 cursor_pixels[CURSOR_SIZE * CURSOR_SIZE];
static UInt8 cursor_table[8 + CURSOR_COLORS * 8];       /* a ColorTable of CURSOR_COLORS entries */
static UInt32 cursor_set;           /* the last cscSetHardwareCursor worked */
static UInt8 told[8];               /* the card's log lines of each kind so far (tell) */
static UInt32 cursor_visible;
static SInt32 cursor_x;
static SInt32 cursor_y;

/* The vertical blanking interrupt: Mac OS moves and draws the cursor in its VBL tasks, run by
 * VSLDoInterruptService. The card has no interrupt line; a Driver Services timer at 60 Hz stands in for it. */
static InterruptServiceIDType vbl_service;
static UInt32 vbl_enabled = 1;
static AbsoluteTime vbl_period;
static AbsoluteTime vbl_next;
static TimerID vbl_timer;
static RegEntryID card_entry;      /* the card's entry, kept from Initialize for Open */
extern UInt32 IrqHandler[2];       /* glue.S: the transition vector of irqBody */
void callVector2(void* vector, void* a, UInt32 b, void* c);   /* glue.S: a Mac OS function by its vector */
extern UInt32 TimerHandler[2];     /* glue.S: the transition vector of timerBody (sized, so it is small data) */
// Named, so that they are small data too: a string literal would be reached by an absolute address (glue.S)
static const char ASSIGNED_ADDRESSES[] = "assigned-addresses";
static const char LOGICAL_ADDRESSES[] = "AAPL,address";

const DriverDescription TheDriverDescription = {
    0x6D74656A,                                     /* 'mtej' */
    0,
    "\021AuroraPPC,display",
    0x01008000,                                     /* 1.0 final */
    kDriverIsLoadedUponDiscovery | kDriverIsOpenedUponLoad,
    "\022.Display_AuroraPPC",
    {0, 0, 0, 0, 0, 0, 0, 0},
    1,
    {{0x6E647276, 0x7669646F, 0x01008000}}          /* 'ndrv' (a native driver), 'vido' (video) */
};

/* ---- The modes and their depths ---- */

static UInt32 depthCount(const Mode* mode)
{
    UInt32 n = 0;
    for (UInt32 bit = 0; bit < 6; bit++) {
        n += (mode->depths >> bit) & 1;
    }
    return n;
}

/* The depth in bits of a mode's depth mode (kDepthMode1 its smallest), 0 if it has none such */
static UInt32 depthOf(const Mode* mode, UInt32 depth_mode)
{
    UInt32 n = kDepthMode1;
    for (UInt32 bit = 0; bit < 6; bit++) {
        if ((mode->depths >> bit) & 1) {
            if (n == depth_mode) {
                return 1u << bit;
            }
            n++;
        }
    }
    return 0;
}

static const Mode* modeOf(UInt32 id)
{
    return id >= 1 && id <= mode_count ? &modes[id - 1] : 0;
}

static UInt32 rowBytes(UInt32 width, UInt32 depth)
{
    return (width * depth / 8 + 31) & ~31u;
}

/* The card shows the mode; false if it has no such mode or depth */
static int setMode(UInt32 id, UInt32 depth_mode)
{
    const Mode* mode = modeOf(id);
    const UInt32 depth = mode ? depthOf(mode, depth_mode) : 0;
    if (depth == 0) {
        return 0;
    }
    registers[REG_WIDTH] = mode->width;
    registers[REG_HEIGHT] = mode->height;
    registers[REG_DEPTH] = depth;
    registers[REG_COMMIT] = 1;
    if (registers[REG_COMMIT] != 1) {
        return 0;
    }
    current_mode = id;
    current_depth_mode = depth_mode;
    /* After a mode change the pointer is hidden until Mac OS draws it again; its image stays */
    cursor_visible = 0;
    if (has_cursor) {
        registers[REG_CURSOR_VISIBLE] = 0;
    }
    return 1;
}

/* ---- Finding the card ---- */

/* The card's registers and frame buffer: assigned-addresses says which range each BAR got, AAPL,address the
   logical address Mac OS gave each range, in the same order */
static OSStatus findCard(const RegEntryID* entry)
{
    UInt32 assigned[5 * 8];
    UInt32 logical[8];
    UInt32 size = sizeof(assigned);
    if (RegistryPropertyGet(entry, ASSIGNED_ADDRESSES, assigned, &size) != noErr) {
        return nsDrvErr;
    }
    const UInt32 count = size / 20;
    // AAPL,address when Mac OS made it; otherwise the physical address, PCI memory being mapped one to one
    size = sizeof(logical);
    const int have_logical = RegistryPropertyGet(entry, LOGICAL_ADDRESSES, logical, &size) == noErr &&
                             size / 4 >= count;
    for (UInt32 i = 0; i < count; i++) {
        const UInt32 bar = assigned[i * 5] & 0xFF;
        const UInt32 address = have_logical ? logical[i] : assigned[i * 5 + 2];
        if (bar == 0x10) {
            frame = (UInt8*)address;
        } else if (bar == 0x14) {
            registers = (volatile UInt32*)address;
        }
    }
    if (frame == 0 || registers == 0 || registers[REG_MAGIC] != CARD_MAGIC) {
        return nsDrvErr;
    }
    has_cursor = registers[REG_VERSION] >= 2;
    /* The table's address through a register: as a loop's pointer gcc would make it absolute (glue.S) */
    UInt32* encodings = cursor_encodings;
    __asm__("" : "+r"(encodings));
    for (UInt32 i = 0; i < CURSOR_COLORS; i++) {
        encodings[i] = i;
    }
    mode_count = registers[REG_MODE_COUNT];
    if (mode_count > MAX_MODES) {
        mode_count = MAX_MODES;
    }
    for (UInt32 i = 0; i < mode_count; i++) {
        registers[REG_MODE_SELECT] = i;
        modes[i].width = registers[REG_MODE_WIDTH];
        modes[i].height = registers[REG_MODE_HEIGHT];
        modes[i].depths = registers[REG_MODE_DEPTHS];
    }
    if (mode_count == 0 || !setMode(preferred_mode, preferred_depth_mode)) {
        return nsDrvErr;
    }
    return noErr;
}

/* ---- Control ---- */

static void setEntries(const VDSetEntryRecord* record)
{
    const ColorSpec* table = record->csTable;
    for (SInt32 i = 0; i <= record->csCount; i++) {
        const UInt32 index = (record->csStart == -1 ? (UInt32)table[i].value : (UInt32)(record->csStart + i)) & 255;
        UInt8* entry = &palette[index * 3];
        entry[0] = (UInt8)(table[i].red >> 8);
        entry[1] = (UInt8)(table[i].green >> 8);
        entry[2] = (UInt8)(table[i].blue >> 8);
        registers[REG_PALETTE_INDEX] = index;
        registers[REG_PALETTE_DATA] = ((UInt32)entry[0] << 16) | ((UInt32)entry[1] << 8) | entry[2];
    }
}

/* The screen grey: in one bit the classic checkerboard, at other depths a middle grey */
static void grayPage(void)
{
    const Mode* mode = modeOf(current_mode);
    const UInt32 depth = depthOf(mode, current_depth_mode);
    const UInt32 row_bytes = rowBytes(mode->width, depth);
    for (UInt32 y = 0; y < mode->height; y++) {
        UInt8* row = frame + y * row_bytes;
        for (UInt32 x = 0; x < row_bytes; x++) {
            row[x] = depth == 1 ? ((y & 1) ? 0xAA : 0x55) : (depth == 8 ? 0x7F : 0x80);
        }
    }
}

/* ---- The pointer ---- */

/* A line in the kernel's log ("card: the driver says"), the first four of each `kind`: the pointer's calls, so
 * that a log shows how far Mac OS went with it. `value` is 0x7k000000 and what the call carried. */
static void tell(UInt32 kind, UInt32 value)
{
    if (told[kind] < 4) {
        told[kind]++;
        registers[0x54 / 4] = 0x70000000 | (kind << 24) | (value & 0x00FFFFFF);
    }
}

/* Mac OS's cursor in the card's format through VSLPrepareCursorForHardwareCursor, then into the card: its colours
 * and its rows. False when it cannot be (too big, too many colours): Mac OS then draws it itself. */
static int setCursor(void* cursor_ref)
{
    HardwareCursorDescriptorRec descriptor;
    HardwareCursorInfoRec info;
    UInt8* bytes = (UInt8*)&descriptor;
    for (UInt32 i = 0; i < sizeof(descriptor); i++) {
        bytes[i] = 0;
    }
    bytes = (UInt8*)&info;
    for (UInt32 i = 0; i < sizeof(info); i++) {
        bytes[i] = 0;
    }
    descriptor.majorVersion = 1;
    descriptor.height = CURSOR_SIZE;
    descriptor.width = CURSOR_SIZE;
    descriptor.bitDepth = 8;
    descriptor.numColors = CURSOR_COLORS;
    descriptor.colorEncodings = cursor_encodings;
    descriptor.supportedSpecialEncodings = kTransparentEncodedPixel | kInvertingEncodedPixel;
    descriptor.specialEncodings[kTransparentEncoding] = CURSOR_CLEAR;
    descriptor.specialEncodings[kInvertingEncoding] = CURSOR_INVERT;
    info.majorVersion = 1;
    info.colorMap = (ColorTable*)cursor_table;
    info.hardwareCursor = cursor_pixels;
    const UInt32 prepared = VSLPrepareCursorForHardwareCursor(cursor_ref, &descriptor, &info) != 0;
    /* 0x72PWWHH: prepared, the width and height it gave */
    tell(2, (prepared << 16) | ((info.cursorWidth & 0xFF) << 8) | (info.cursorHeight & 0xFF));
    if (!prepared || info.cursorWidth == 0 || info.cursorWidth > CURSOR_SIZE || info.cursorHeight == 0 ||
        info.cursorHeight > CURSOR_SIZE) {
        return 0;
    }
    const ColorTable* table = (const ColorTable*)cursor_table;
    UInt32 colors = (UInt32)table->ctSize + 1;
    if (table->ctSize < 0 || colors > CURSOR_COLORS) {
        colors = table->ctSize < 0 ? 0 : CURSOR_COLORS;
    }
    registers[REG_CURSOR_COLOR_INDEX] = 0;
    for (UInt32 i = 0; i < colors; i++) {
        const ColorSpec* color = &table->ctTable[i];
        registers[REG_CURSOR_COLOR_DATA] = ((UInt32)(color->red >> 8) << 16) | ((UInt32)(color->green >> 8) << 8) |
                                           (color->blue >> 8);
    }
    /* The image's rows are cursorWidth bytes long; the card's are 32, four pixels to a word, clear beyond */
    const UInt32 width = info.cursorWidth;
    for (UInt32 y = 0; y < info.cursorHeight; y++) {
        for (UInt32 x = 0; x < width; x += 4) {
            UInt32 word = 0;
            for (UInt32 i = 0; i < 4; i++) {
                word = (word << 8) | (x + i < width ? cursor_pixels[y * width + x + i] : CURSOR_CLEAR);
            }
            registers[REG_CURSOR_IMAGE + y * (CURSOR_SIZE / 4) + x / 4] = word;
        }
    }
    registers[REG_CURSOR_SIZE] = width | (info.cursorHeight << 16);
    return 1;
}

static OSStatus control(SInt16 code, void* param)
{
    switch (code) {
        case cscReset:
            return setMode(current_mode, kDepthMode1) ? noErr : controlErr;
        case cscKillIO:
        case cscSetGamma:
        case cscSetInterrupt:
            /* Mac OS turns the interrupt off early in its start and never back on; the cursor is moved in the
             * VBL tasks, so they keep running whatever this says (docs/ppc/09-display-card.md) */
            vbl_enabled = ((VDFlagRecord*)param)->csMode == 0;      /* 0 enables, 1 disables */
            return noErr;
        case cscSetSync:
            return noErr;
        case cscSetMode: {
            VDPageInfo* page = (VDPageInfo*)param;
            if (page->csPage != 0 || !setMode(current_mode, (UInt32)page->csMode)) {
                return controlErr;
            }
            page->csBaseAddr = (Ptr)frame;
            return noErr;
        }
        case cscSwitchMode: {
            VDSwitchInfoRec* info = (VDSwitchInfoRec*)param;
            if (info->csPage != 0 || !setMode(info->csData, info->csMode)) {
                return controlErr;
            }
            info->csBaseAddr = (Ptr)frame;
            return noErr;
        }
        case cscSetEntries:
        case cscDirectSetEntries:
            setEntries((const VDSetEntryRecord*)param);
            return noErr;
        case cscGrayPage:
            grayPage();
            return noErr;
        case cscSetGray:
            gray = ((VDGrayRecord*)param)->csMode;
            return noErr;
        case cscSetDefaultMode:
            default_mode = *(UInt8*)param;
            return noErr;
        case cscSetHardwareCursor:
            /* The place and the visibility stay as they are */
            cursor_set = has_cursor && setCursor(((VDSetHardwareCursorRec*)param)->csCursorRef);
            tell(3, cursor_set);
            return cursor_set ? noErr : controlErr;
        case cscDrawHardwareCursor: {
            const VDDrawHardwareCursorRec* draw = (const VDDrawHardwareCursorRec*)param;
            tell(4, (cursor_set << 16) | (draw->csCursorVisible != 0));
            if (!cursor_set) {
                return controlErr;
            }
            cursor_x = draw->csCursorX;
            cursor_y = draw->csCursorY;
            cursor_visible = draw->csCursorVisible != 0;
            registers[REG_CURSOR_X] = (UInt32)cursor_x;
            registers[REG_CURSOR_Y] = (UInt32)cursor_y;
            registers[REG_CURSOR_VISIBLE] = cursor_visible;
            return noErr;
        }
        case cscSavePreferredConfiguration: {
            const VDPreferredConfigRec* config = (const VDPreferredConfigRec*)param;
            preferred_mode = config->csDisplayModeID;
            preferred_depth_mode = config->csDepthMode;
            return noErr;
        }
        default:
            tell(5, (UInt16)code);
            return controlErr;
    }
}

/* ---- Status ---- */

static void videoParameters(VDVideoParametersInfoRec* info)
{
    const Mode* mode = modeOf(info->csDisplayModeID == kDisplayModeIDCurrent ? current_mode : info->csDisplayModeID);
    const UInt32 depth = depthOf(mode, info->csDepthMode);
    VPBlock* block = info->csVPBlockPtr;
    block->vpBaseOffset = 0;
    block->vpRowBytes = (SInt16)rowBytes(mode->width, depth);
    block->vpBounds.top = 0;
    block->vpBounds.left = 0;
    block->vpBounds.bottom = (SInt16)mode->height;
    block->vpBounds.right = (SInt16)mode->width;
    block->vpVersion = 0;
    block->vpPackType = 0;
    block->vpPackSize = 0;
    block->vpHRes = 72 << 16;
    block->vpVRes = 72 << 16;
    block->vpPixelType = depth <= 8 ? 0 : 16;       /* chunky indexed, or RGB direct */
    block->vpPixelSize = (SInt16)depth;
    block->vpCmpCount = depth <= 8 ? 1 : 3;
    block->vpCmpSize = depth <= 8 ? (SInt16)depth : (depth == 16 ? 5 : 8);
    block->vpPlaneBytes = 0;
    info->csPageCount = 1;
    info->csDeviceType = depth <= 8 ? clutType : directType;
    info->csDepthFlags = 0;
}

static OSStatus status(SInt16 code, void* param)
{
    switch (code) {
        case cscGetMode: {
            VDPageInfo* page = (VDPageInfo*)param;
            page->csMode = (SInt16)current_depth_mode;
            page->csPage = 0;
            page->csBaseAddr = (Ptr)frame;
            return noErr;
        }
        case cscGetEntries: {
            VDSetEntryRecord* record = (VDSetEntryRecord*)param;
            ColorSpec* table = record->csTable;
            for (SInt32 i = 0; i <= record->csCount; i++) {
                const UInt32 index = (record->csStart == -1 ? (UInt32)table[i].value
                                                            : (UInt32)(record->csStart + i)) & 255;
                table[i].red = (UInt16)(palette[index * 3] * 0x101);
                table[i].green = (UInt16)(palette[index * 3 + 1] * 0x101);
                table[i].blue = (UInt16)(palette[index * 3 + 2] * 0x101);
            }
            return noErr;
        }
        case cscGetPages:
            ((VDPageInfo*)param)->csPage = 1;
            return noErr;
        case cscGetBaseAddr:
            ((VDPageInfo*)param)->csBaseAddr = (Ptr)frame;
            return noErr;
        case cscGetGray:
            ((VDGrayRecord*)param)->csMode = gray;
            return noErr;
        case cscGetInterrupt:
            ((VDFlagRecord*)param)->csMode = vbl_enabled ? 0 : 1;     /* 0: the VBL interrupt is on */
            return noErr;
        case cscGetSync:
            ((VDFlagRecord*)param)->csMode = 0;
            return noErr;
        case cscGetDefaultMode:
            *(UInt8*)param = default_mode;
            return noErr;
        case cscGetCurMode: {
            VDSwitchInfoRec* info = (VDSwitchInfoRec*)param;
            info->csMode = (UInt16)current_depth_mode;
            info->csData = current_mode;
            info->csPage = 0;
            info->csBaseAddr = (Ptr)frame;
            return noErr;
        }
        case cscGetConnection: {
            VDDisplayConnectInfoRec* info = (VDDisplayConnectInfoRec*)param;
            info->csDisplayType = kMultiModeCRT3Connect;
            info->csConnectTaggedType = 0;
            info->csConnectTaggedData = 0;
            info->csConnectFlags = (1u << kAllModesValid) | (1u << kAllModesSafe);
            info->csDisplayComponent = 0;
            info->csConnectReserved = 0;
            return noErr;
        }
        case cscGetModeTiming: {
            VDTimingInfoRec* info = (VDTimingInfoRec*)param;
            info->csTimingFormat = kDeclROMtables;
            info->csTimingData = timingInvalid;
            info->csTimingFlags = modeOf(info->csTimingMode)
                ? (1u << kModeValid) | (1u << kModeSafe) | (info->csTimingMode == preferred_mode ? 1u << kModeDefault : 0)
                : 0;
            return noErr;
        }
        case cscGetPreferredConfiguration: {
            VDPreferredConfigRec* config = (VDPreferredConfigRec*)param;
            config->csDisplayModeID = preferred_mode;
            config->csDepthMode = (UInt16)preferred_depth_mode;
            return noErr;
        }
        case cscGetNextResolution: {
            VDResolutionInfoRec* info = (VDResolutionInfoRec*)param;
            UInt32 next;
            if (info->csPreviousDisplayModeID == kDisplayModeIDFindFirstResolution) {
                next = 1;
            } else if (info->csPreviousDisplayModeID == kDisplayModeIDCurrent) {
                next = current_mode;
            } else {
                next = info->csPreviousDisplayModeID + 1;
            }
            const Mode* mode = modeOf(next);
            if (mode == 0) {
                info->csDisplayModeID = kDisplayModeIDNoMoreResolutions;
                return noErr;
            }
            info->csDisplayModeID = next;
            info->csHorizontalPixels = mode->width;
            info->csVerticalLines = mode->height;
            info->csRefreshRate = 60 << 16;
            info->csMaxDepthMode = (UInt16)(kDepthMode1 + depthCount(mode) - 1);
            info->csResolutionFlags = 0;
            return noErr;
        }
        case cscSupportsHardwareCursor:
            ((VDSupportsHardwareCursorRec*)param)->csSupportsHardwareCursor = has_cursor ? 1 : 0;
            tell(1, has_cursor);
            return noErr;
        case cscGetHardwareCursorDrawState: {
            tell(7, cursor_set);
            VDHardwareCursorDrawStateRec* state = (VDHardwareCursorDrawStateRec*)param;
            state->csCursorX = cursor_x;
            state->csCursorY = cursor_y;
            state->csCursorVisible = cursor_visible;
            state->csCursorSet = cursor_set;
            return noErr;
        }
        case cscGetVideoParameters: {
            VDVideoParametersInfoRec* info = (VDVideoParametersInfoRec*)param;
            const Mode* mode = modeOf(info->csDisplayModeID == kDisplayModeIDCurrent ? current_mode
                                                                                     : info->csDisplayModeID);
            if (mode == 0 || depthOf(mode, info->csDepthMode) == 0) {
                return paramErr;
            }
            videoParameters(info);
            return noErr;
        }
        default:
            tell(6, (UInt16)code);
            return statusErr;
    }
}

/* ---- The vertical blanking timer ---- */

static void addTime(AbsoluteTime* time, const AbsoluteTime* more)
{
    const UInt32 lo = time->lo + more->lo;
    time->hi += more->hi + (lo < time->lo ? 1 : 0);
    time->lo = lo;
}

/* The next tick 1/60 second after the last one, or after now if the timer fell behind */
static void armTimer(void)
{
    addTime(&vbl_next, &vbl_period);
    const AbsoluteTime now = UpTime();
    if (vbl_next.hi < now.hi || (vbl_next.hi == now.hi && vbl_next.lo < now.lo)) {
        vbl_next = now;
        addTime(&vbl_next, &vbl_period);
    }
    SetInterruptTimer(&vbl_next, (SecondaryInterruptHandler2)TimerHandler, 0, &vbl_timer);
}

OSStatus timerBody(void* p1, void* p2)
{
    (void)p1;
    (void)p2;
    if (vbl_service != 0) {
        VSLDoInterruptService(vbl_service);
    }
    armTimer();
    return noErr;
}

static const char DRIVER_IST[] = "driver-ist";

/* The card's interrupt, at primary interrupt level: acknowledged at the card, then Mac OS's VBL tasks */
SInt32 irqBody(void* set_id, UInt32 member, void* ref_con, UInt32 count)
{
    (void)set_id;
    (void)member;
    (void)ref_con;
    (void)count;
    if (registers[0x54 / 4] == 0) {
        return kIsrIsNotComplete;          /* not ours */
    }
    registers[0x54 / 4] = 1;               /* REG_VBL_STATUS: acknowledged */
    if (vbl_service != 0) {
        VSLDoInterruptService(vbl_service);
    }
    return kIsrIsComplete;
}

/* The VBL service, and the card's interrupt (its member of Mac OS's interrupt tree, "driver-ist") taken over
 * with irqBody; the card's own enable bit (REG_VBL_ENABLE) on. Without an interrupt the timer stands in. */
static void startVbl(const RegEntryID* entry)
{
    if (VSLNewInterruptService(entry, kVBLInterruptServiceType, &vbl_service) != noErr) {
        vbl_service = 0;
        return;
    }
    InterruptSetMember ist[3];
    UInt32 size = sizeof(ist);
    void* ref_con = 0;
    void* handler = 0;
    void* enabler = 0;
    void* disabler = 0;
    if (RegistryPropertyGet(entry, DRIVER_IST, ist, &size) == noErr &&
        GetInterruptFunctions(ist[0].set_id, ist[0].member, &ref_con, &handler, &enabler, &disabler) == noErr &&
        InstallInterruptFunctions(ist[0].set_id, ist[0].member, 0, IrqHandler, 0, 0) == noErr) {
        registers[0x50 / 4] = 1;           /* REG_VBL_ENABLE */
        if (enabler != 0) {
            callVector2(enabler, ist[0].set_id, ist[0].member, ref_con);
        }
        registers[0x54 / 4] = 0x7000 + ist[0].member;     /* the card's log: the interrupt is ours */
        return;
    }
    vbl_period = DurationToAbsolute(16);
    vbl_next = UpTime();
    armTimer();
    registers[0x54 / 4] = 0x3000;          /* the card's log: the timer instead */
}

/* ---- The entry ---- */

OSStatus DoDriverIOBody(UInt32 space, UInt32 command_id, void* contents, UInt32 code, UInt32 kind)
{
    (void)space;
    OSStatus result = noErr;
    switch (code) {
        case kInitializeCommand: {
            // The entry is at offset 2 of DriverInitInfo (68k alignment); the Name Registry takes it as it is
            const RegEntryID* entry = (const RegEntryID*)((const UInt8*)contents + 2);
            result = findCard(entry);
            card_entry = *entry;
            break;
        }
        case kOpenCommand:
            // The VBL service once the driver is open: Mac OS has tied it to its slot by then
            if (vbl_service == 0 && registers != 0) {
                startVbl(&card_entry);
            }
            break;
        case kCloseCommand:
        case kFinalizeCommand:
        case kReplaceCommand:
        case kSupersededCommand:
        case kKillIOCommand:
            break;
        case kControlCommand:
            result = control(((CntrlParam*)contents)->csCode, ((CntrlParam*)contents)->csParam);
            break;
        case kStatusCommand:
            result = status(((CntrlParam*)contents)->csCode, ((CntrlParam*)contents)->csParam);
            break;
        default:
            result = paramErr;
            break;
    }
    if (kind & kImmediateIOCommandKind) {
        return result;
    }
    return IOCommandIsComplete(command_id, result);
}
