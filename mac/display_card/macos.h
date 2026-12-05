/* SPDX-License-Identifier: MPL-2.0
 *
 * macos.h: the parts of Mac OS's native driver interface the display card's driver uses, written for this
 * project from Apple's documentation (Designing PCI Cards and Drivers for Power Macintosh Computers; Inside
 * Macintosh: Devices; the Display Device Driver Guide). No Apple header is used. Mac OS lays these records out
 * with 68k alignment (two-byte), hence the packed attribute.
 */
#ifndef MACOS_H
#define MACOS_H

typedef unsigned char UInt8;
typedef unsigned short UInt16;
typedef unsigned long UInt32;
typedef signed char SInt8;
typedef signed short SInt16;
typedef signed long SInt32;
typedef SInt32 OSStatus;
typedef SInt16 OSErr;
typedef UInt32 OSType;
typedef SInt32 Fixed;
typedef char* Ptr;

#define PACKED __attribute__((packed, aligned(2)))

/* Errors */
enum {
    noErr = 0,
    controlErr = -17,
    statusErr = -18,
    paramErr = -50,
    nsDrvErr = -56
};

/* DoDriverIO's command codes and kinds */
enum {
    kOpenCommand = 0,
    kCloseCommand = 1,
    kReadCommand = 2,
    kWriteCommand = 3,
    kControlCommand = 4,
    kStatusCommand = 5,
    kKillIOCommand = 6,
    kInitializeCommand = 7,
    kFinalizeCommand = 8,
    kReplaceCommand = 9,
    kSupersededCommand = 10
};
enum {
    kSynchronousIOCommandKind = 1,
    kAsynchronousIOCommandKind = 2,
    kImmediateIOCommandKind = 4
};

/* The Name Registry's entry of a device: four longs */
typedef struct {
    UInt32 contents[4];
} RegEntryID;

typedef struct PACKED {
    SInt16 refNum;
    RegEntryID deviceEntry;
} DriverInitInfo;

/* The Device Manager's parameter block for Control and Status: csCode at 26, csParam at 28 */
typedef struct PACKED {
    Ptr qLink;
    SInt16 qType;
    SInt16 ioTrap;
    Ptr ioCmdAddr;
    Ptr ioCompletion;
    OSErr ioResult;
    Ptr ioNamePtr;
    SInt16 ioVRefNum;
    SInt16 ioCRefNum;
    SInt16 csCode;
    Ptr csParam;               /* video calls: a pointer to the call's record */
} CntrlParam;

/* The driver's description, exported as TheDriverDescription */
typedef struct PACKED {
    OSType serviceCategory;
    OSType serviceType;
    UInt32 serviceVersion;
} DriverServiceInfo;

typedef struct PACKED {
    OSType driverDescSignature;        /* 'mtej' */
    UInt32 driverDescVersion;          /* 0 */
    UInt8 nameInfoStr[32];             /* a Pascal string: the device's name it matches */
    UInt32 version;                    /* NumVersion */
    UInt32 driverRuntime;
    UInt8 driverName[32];              /* a Pascal string: the Device Manager's name of the driver */
    UInt32 driverDescReserved[8];
    UInt32 nServices;
    DriverServiceInfo service[1];
} DriverDescription;

enum {
    kDriverIsLoadedUponDiscovery = 0x00000001,
    kDriverIsOpenedUponLoad = 0x00000002
};

/* Video Control and Status calls (csCode) */
enum {
    cscReset = 0,
    cscKillIO = 1,
    cscSetMode = 2,
    cscSetEntries = 3,
    cscSetGamma = 4,
    cscGrayPage = 5,
    cscSetGray = 6,
    cscSetInterrupt = 7,
    cscDirectSetEntries = 8,
    cscSetDefaultMode = 9,
    cscSwitchMode = 10,
    cscSetSync = 11,
    cscSavePreferredConfiguration = 16
};
enum {
    cscGetMode = 2,
    cscGetEntries = 3,
    cscGetPages = 4,
    cscGetBaseAddr = 5,
    cscGetGray = 6,
    cscGetInterrupt = 7,
    cscGetGamma = 8,
    cscGetDefaultMode = 9,
    cscGetCurMode = 10,
    cscGetSync = 11,
    cscGetConnection = 12,
    cscGetModeTiming = 13,
    cscGetModeBaseAddress = 14,
    cscGetPreferredConfiguration = 16,
    cscGetNextResolution = 17,
    cscGetVideoParameters = 18,
    cscSupportsHardwareCursor = 22
};

enum {
    kDisplayModeIDCurrent = 0x00000000,
    kDisplayModeIDInvalid = 0xFFFFFFFF,
    kDisplayModeIDFindFirstResolution = 0xFFFFFFFE,
    kDisplayModeIDNoMoreResolutions = 0xFFFFFFFD
};

enum {
    kDepthMode1 = 128      /* the first depth a mode has; the next 129 and so on */
};

/* Device types of cscGetVideoParameters */
enum {
    clutType = 0,
    fixedType = 1,
    directType = 2
};

/* cscGetModeTiming's flags and format */
enum {
    kModeValid = 0,
    kModeSafe = 1,
    kModeDefault = 2,
    kModeShowNow = 3
};
#define kDeclROMtables 0x6465636C   /* 'decl' */
enum {
    timingInvalid = 0
};

/* cscGetConnection */
enum {
    kMultiModeCRT3Connect = 6
};
enum {
    kAllModesValid = 0,
    kAllModesSafe = 1
};

typedef struct PACKED {
    SInt16 csMode;
    SInt32 csData;
    SInt16 csPage;
    Ptr csBaseAddr;
} VDPageInfo;

typedef struct PACKED {
    UInt16 csMode;
    UInt32 csData;
    UInt16 csPage;
    Ptr csBaseAddr;
    UInt32 csReserved;
} VDSwitchInfoRec;

typedef struct PACKED {
    SInt16 value;
    UInt16 red;
    UInt16 green;
    UInt16 blue;
} ColorSpec;

typedef struct PACKED {
    ColorSpec* csTable;
    SInt16 csStart;
    SInt16 csCount;
} VDSetEntryRecord;

typedef struct PACKED {
    SInt16 csMode;
} VDGrayRecord;

typedef struct PACKED {
    SInt8 csMode;
    SInt8 filler;
} VDFlagRecord;

typedef struct PACKED {
    UInt32 csPreviousDisplayModeID;
    UInt32 csDisplayModeID;
    UInt32 csHorizontalPixels;
    UInt32 csVerticalLines;
    Fixed csRefreshRate;
    UInt16 csMaxDepthMode;
    UInt32 csResolutionFlags;
    UInt32 csReserved;
} VDResolutionInfoRec;

typedef struct PACKED {
    SInt16 top;
    SInt16 left;
    SInt16 bottom;
    SInt16 right;
} Rect;

typedef struct PACKED {
    SInt32 vpBaseOffset;
    SInt16 vpRowBytes;
    Rect vpBounds;
    SInt16 vpVersion;
    SInt16 vpPackType;
    SInt32 vpPackSize;
    Fixed vpHRes;
    Fixed vpVRes;
    SInt16 vpPixelType;
    SInt16 vpPixelSize;
    SInt16 vpCmpCount;
    SInt16 vpCmpSize;
    SInt32 vpPlaneBytes;
} VPBlock;

typedef struct PACKED {
    UInt32 csDisplayModeID;
    UInt16 csDepthMode;
    VPBlock* csVPBlockPtr;
    UInt32 csPageCount;
    UInt32 csDeviceType;
    UInt32 csDepthFlags;
} VDVideoParametersInfoRec;

typedef struct PACKED {
    UInt32 csTimingMode;
    UInt32 csTimingReserved;
    UInt32 csTimingFormat;
    UInt32 csTimingData;
    UInt32 csTimingFlags;
} VDTimingInfoRec;

typedef struct PACKED {
    UInt16 csDisplayType;
    UInt8 csConnectTaggedType;
    UInt8 csConnectTaggedData;
    UInt32 csConnectFlags;
    UInt32 csDisplayComponent;
    UInt32 csConnectReserved;
} VDDisplayConnectInfoRec;

typedef struct PACKED {
    UInt32 csDisplayModeID;
    UInt16 csDepthMode;
    UInt32 csReserved;
} VDPreferredConfigRec;

/* Time and the vertical blanking interrupt the cursor is drawn by (Display Device Driver Guide, Driver Services) */
typedef struct {
    UInt32 hi;
    UInt32 lo;
} AbsoluteTime;
typedef SInt32 Duration;                    /* positive: milliseconds */
typedef UInt32 TimerID;
typedef UInt32 InterruptServiceIDType;
typedef OSStatus (*SecondaryInterruptHandler2)(void* p1, void* p2);
#define kVBLInterruptServiceType 0x76626C20 /* 'vbl ' */

/* Imported from Mac OS (glue.S calls them through their transition vectors) */
OSStatus IOCommandIsComplete(UInt32 commandID, OSStatus result);
OSStatus RegistryPropertyGetSize(const RegEntryID* entry, const char* name, UInt32* size);
OSStatus RegistryPropertyGet(const RegEntryID* entry, const char* name, void* value, UInt32* size);

typedef struct {
    void* set_id;
    UInt32 member;
} InterruptSetMember;
enum {
    kIsrIsComplete = 0,
    kIsrIsNotComplete = -1
};
OSStatus GetInterruptFunctions(void* set_id, UInt32 member, void** ref_con, void** handler, void** enabler,
                               void** disabler);
OSStatus InstallInterruptFunctions(void* set_id, UInt32 member, void* ref_con, void* handler, void* enabler,
                                   void* disabler);
AbsoluteTime UpTime(void);
AbsoluteTime DurationToAbsolute(Duration duration);
OSStatus SetInterruptTimer(const AbsoluteTime* expiration, SecondaryInterruptHandler2 handler, void* p1,
                           TimerID* timer);
OSStatus VSLNewInterruptService(const RegEntryID* device, UInt32 service_type, InterruptServiceIDType* service);
OSStatus VSLDoInterruptService(InterruptServiceIDType service);

#endif
