/*
    Copyright © 2026 The AuroraPPC contributors

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

// What the Power Macintosh keeps and where: its NVRAM, the Cuda's parameter RAM and the clock in one
// small file, and its hard disk in a disk image. On the Pi both are files in the SD card's root, read
// and written in place, block by block, through the card's cache (psmac_card.c): nothing is loaded
// into memory, so a 2 GB disk image works on a Pi with 512 MB. In the testbed (mac.semihost=1) they
// are files of the host. Without either the settings live in memory until the Pi stops.
// docs/ppc/05-kernel.md, sections 6 and 7.

#include <stdint.h>

#include "support.h"

#include "psmac_ppc.hpp"

namespace Emu68::PPC {

namespace {

// The settings file: the NVRAM's 8 KB, then one block with the parameter RAM, a mark, which of the two
// have been saved, and the clock as it was at the last save
constexpr char SETTINGS_NAME[] = "aurorappc-nvram.bin";
constexpr uint32_t BLOCK = 512;
constexpr uint32_t SETTINGS_BLOCKS = NVRAM_SIZE / BLOCK + 1;
constexpr uint32_t SETTINGS_SIZE = SETTINGS_BLOCKS * BLOCK;
constexpr uint32_t EXTRA = NVRAM_SIZE;              // the last block's offset
constexpr uint32_t EXTRA_MARK = EXTRA + 256;
constexpr uint32_t EXTRA_FLAGS = EXTRA + 264;
constexpr uint32_t EXTRA_CLOCK = EXTRA + 268;
constexpr uint8_t MARK[8] = {'A', 'P', 'P', 'C', 'N', 'V', '0', '1'};
constexpr uint8_t FLAG_NVRAM = 1;
constexpr uint8_t FLAG_PRAM = 2;

// 4 December 2026, 12:00, in the Macintosh's seconds since 1904: the clock when nothing better is known
constexpr uint32_t UNIX_TO_MAC = 2082844800u;
constexpr uint32_t DEFAULT_CLOCK = 20791u * 86400u + 43200u + UNIX_TO_MAC;

constexpr uint32_t SEMIHOST_TIME = 0x11;
constexpr uint64_t SEMIHOST_READ = 1;               // "rb"
constexpr uint64_t SEMIHOST_UPDATE = 3;             // "r+b"
constexpr uint64_t SEMIHOST_WRITE = 5;              // "wb"

enum Backend {
    BACKEND_NONE,
    BACKEND_CARD,
    BACKEND_HOST,
};

uint8_t settings[SETTINGS_SIZE] __attribute__((aligned(16)));
Backend settings_backend;
int settings_handle;
char settings_path[128];
bool settings_dirty;
uint64_t settings_changed_at;
uint64_t clock_saved_at;
bool hold;

// The machine's four disks: 0 and 1 are the first IDE channel's drives, 2 and 3 the second channel's.
// Disk 0 is the hard disk (mac.hd=); disk 2 is kept for a CD-ROM image (mac.cd=), read only.
constexpr int DISKS = 4;
constexpr int HARD_DISK = 0;
constexpr int CD_DRIVE = 2;

struct Disk {
    Backend backend;
    int handle;                     // the card's
    int64_t file;                   // the host's
    uint32_t blocks;
    bool writable;
    char name[128];
};

Disk disks[DISKS];
uint32_t log_reads;                 // mac.hdlog=N: the next N disk accesses in the log
bool cd_drive_off;                  // mac.cd=off: no CD-ROM drive at all

StorageCounters counters;

void copyText(char* to, uint32_t size, const char* from)
{
    uint32_t i = 0;
    while (from[i] != 0 && i + 1 < size) {
        to[i] = from[i];
        i++;
    }
    to[i] = 0;
}

bool settingsMarked()
{
    return memcmp(settings + EXTRA_MARK, MARK, sizeof(MARK)) == 0;
}

uint32_t savedClock()
{
    const uint8_t* p = settings + EXTRA_CLOCK;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

// The Cuda's clock now: what it was given at reset, what the Macintosh moved it by, and the machine time since
uint32_t machineClock(const Gossamer* machine)
{
    const Cuda* cuda = &machine->cuda;
    const uint64_t elapsed = machine->cpu.insn_count - cuda->time_started;
    const uint64_t second = (uint64_t)machine->instructions_per_microsecond * 1000000u;
    return cuda->time_base + cuda->time_offset + (uint32_t)(elapsed / second);
}

void settingsWrite()
{
    if (settings_backend == BACKEND_CARD) {
        if (psmac_card_img_io(settings_handle, 1, 0, SETTINGS_BLOCKS, settings, 1) != (int)SETTINGS_BLOCKS) {
            kprintf("[PPC] %s: the card did not take the settings; they stay in memory\n", SETTINGS_NAME);
            settings_backend = BACKEND_NONE;
        }
    } else if (settings_backend == BACKEND_HOST) {
        const int64_t file = psmac_sh_open(settings_path, SEMIHOST_WRITE);
        if (file < 0 || !psmac_sh_write(file, settings, SETTINGS_SIZE)) {
            kprintf("[PPC] %s: cannot be written; the settings stay in memory\n", settings_path);
            settings_backend = BACKEND_NONE;
        }
    }
    counters.nvram_saves++;
}

void settingsOpen()
{
    const char* path = psmac_option("mac.nvram");
    memset(settings, 0, sizeof(settings));
    if (path != nullptr && textEqual(path, "off")) {
        kprintf("[PPC] settings: kept in memory only (mac.nvram=off)\n");
        return;
    }
    if (path != nullptr && psmac_sh_available()) {
        // The testbed: a file of the host, made at the first save
        copyText(settings_path, sizeof(settings_path), path);
        settings_backend = BACKEND_HOST;
        const int64_t file = psmac_sh_open(settings_path, SEMIHOST_READ);
        const bool read = file >= 0 && psmac_sh_flen(file) == (int64_t)SETTINGS_SIZE &&
                          psmac_sh_read(file, settings, SETTINGS_SIZE);
        if (!read) {
            memset(settings, 0, sizeof(settings));
        }
        kprintf("[PPC] settings: the host's file %s (%s)\n", settings_path, read ? "read" : "new");
        return;
    }
    uint32_t size = 0;
    settings_handle = psmac_card_ppc_file(path != nullptr ? path : SETTINGS_NAME, 1, &size, nullptr, 0);
    if (settings_handle < 0 || size < SETTINGS_SIZE) {
        kprintf("[PPC] settings: no %s of %u bytes or more in the card's root (or no card): NVRAM, parameter RAM and "
                "clock are kept in memory only\n", path != nullptr ? path : SETTINGS_NAME, SETTINGS_SIZE);
        return;
    }
    if (psmac_card_img_io(settings_handle, 0, 0, SETTINGS_BLOCKS, settings, 1) != (int)SETTINGS_BLOCKS) {
        memset(settings, 0, sizeof(settings));
        kprintf("[PPC] settings: %s could not be read; kept in memory only\n", SETTINGS_NAME);
        return;
    }
    settings_backend = BACKEND_CARD;
    kprintf("[PPC] settings: %s on the card (%s)\n", path != nullptr ? path : SETTINGS_NAME,
            settingsMarked() ? "read" : "empty: Open Firmware will write its defaults");
}

// One disk: `name` is mac.hd= or mac.cd= (null: the first disk image, or the first CD image, in the card's root)
void diskOpen(int index, const char* what, const char* name, bool writable, bool find_first)
{
    Disk* disk = &disks[index];
    disk->file = -1;
    if (name != nullptr && textEqual(name, "off")) {
        kprintf("[PPC] %s: none (off)\n", what);
        return;
    }
    if (name == nullptr && !find_first) {
        return;
    }
    if (name != nullptr && psmac_sh_available()) {
        // The testbed: a file of the host, read and written in place
        disk->writable = writable;
        disk->file = writable ? psmac_sh_open(name, SEMIHOST_UPDATE) : -1;
        if (disk->file < 0) {
            disk->writable = false;
            disk->file = psmac_sh_open(name, SEMIHOST_READ);
        }
        const int64_t length = disk->file >= 0 ? psmac_sh_flen(disk->file) : -1;
        if (length < (int64_t)BLOCK) {
            kprintf("[PPC] %s: the host's file %s cannot be opened\n", what, name);
            disk->file = -1;
            return;
        }
        disk->backend = BACKEND_HOST;
        disk->blocks = (uint32_t)(length / BLOCK);
        copyText(disk->name, sizeof(disk->name), name);
        kprintf("[PPC] %s: the host's file %s, %u MB%s\n", what, disk->name, disk->blocks >> 11,
                disk->writable ? "" : ", read only");
        return;
    }
    uint32_t size = 0;
    const bool cd = index == CD_DRIVE;
    // Without a name the card's root is searched: "*cd" asks psmac_card.c for the first CD image there
    disk->handle = psmac_card_ppc_file(name == nullptr && cd ? "*cd" : name, writable, &size, disk->name,
                                       sizeof(disk->name));
    if (disk->handle < 0) {
        if (name == nullptr && cd) {
            kprintf("[PPC] %s: no CD image (.iso, .toast, .cdr of 1 MB or more) in the card's root: the drive is "
                    "empty (mac.cd=NAME names one, mac.cd=off takes the drive away)\n", what);
        } else if (name != nullptr) {
            kprintf("[PPC] %s: no %s in the card's root (or no card)\n", what, name);
        } else {
            kprintf("[PPC] %s: no disk image (.img, .hda, .image, .hfv, .dsk of 1 MB or more) in the card's root, or "
                    "no card: the Macintosh has no disk (mac.hd=NAME names one)\n", what);
        }
        return;
    }
    disk->backend = BACKEND_CARD;
    disk->writable = writable;      // the card refuses each write itself when it is read only (mac.card=ro)
    disk->blocks = size / BLOCK;
    kprintf("[PPC] %s: %s on the card, %u MB, served from the card block by block%s%s\n", what, disk->name,
            disk->blocks >> 11, writable ? "" : ", read only", name == nullptr ? " (found by itself)" : "");
}

void logAccess(const char* what, int index, uint32_t block, uint32_t count, bool ok)
{
    if (log_reads != 0) {
        log_reads--;
        kprintf("[PPC] disk %d: %s block %u (%u)%s\n", index, what, block, count, ok ? "" : " FAILED");
    }
}

// ---- Open Firmware's configuration variables (mac.of=NAME=VALUE) ----
//
// Open Firmware 1.x and 2.x keep them in the last 2 KB of the NVRAM: a header (signature 1275, version,
// pages, checksum, the bounds of the free space), a byte of flags, the integer variables, and for each
// string variable its address and length; the strings are packed downward from the end. The checksum
// makes the 16-bit one's complement sum of the partition FFFF.

constexpr uint32_t OF_PARTITION = 0x1800;
constexpr uint32_t OF_PARTITION_SIZE = 0x800;
constexpr uint32_t OF_FLAGS_OFFSET = 0x0C;
constexpr uint32_t OF_INTEGERS_OFFSET = 0x10;
constexpr uint32_t OF_STRINGS_OFFSET = 0x34;
constexpr int OF_FLAG_COUNT = 8;
constexpr int OF_INTEGER_COUNT = 9;
constexpr int OF_STRING_COUNT = 10;

const char* const OF_FLAGS[OF_FLAG_COUNT] = {"little-endian?", "real-mode?",  "auto-boot?", "diag-switch?",
                                             "fcode-debug?",   "oem-banner?", "oem-logo?",  "use-nvramrc?"};
const char* const OF_INTEGERS[OF_INTEGER_COUNT] = {"real-base",      "real-size",       "virt-base",
                                                   "virt-size",      "load-base",       "pci-probe-list",
                                                   "screen-#columns", "screen-#rows",    "selftest-#megs"};
const char* const OF_STRINGS[OF_STRING_COUNT] = {"boot-device",  "boot-file",     "diag-device", "diag-file",
                                                 "input-device", "output-device", "oem-banner",  "oem-logo",
                                                 "nvramrc",      "boot-command"};

uint32_t get16(const uint8_t* p)
{
    return ((uint32_t)p[0] << 8) | p[1];
}

void put16(uint8_t* p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

uint32_t ofChecksum(const uint8_t* partition)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < OF_PARTITION_SIZE; i += 2) {
        sum += get16(partition + i);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return sum;
}

bool ofValid(const uint8_t* nvram)
{
    const uint8_t* partition = nvram + OF_PARTITION;
    return get16(partition) == 0x1275 && partition[3] * 256u == OF_PARTITION_SIZE && ofChecksum(partition) == 0xFFFF;
}

uint32_t textLength(const char* text)
{
    uint32_t length = 0;
    while (text[length] != 0) {
        length++;
    }
    return length;
}

uint32_t parseHex(const char* text)
{
    uint32_t value = 0;
    for (;; text++) {
        const char c = *text;
        if (c >= '0' && c <= '9') {
            value = value * 16 + (uint32_t)(c - '0');
        } else if ((c | 32) >= 'a' && (c | 32) <= 'f') {
            value = value * 16 + (uint32_t)((c | 32) - 'a' + 10);
        } else {
            return value;
        }
    }
}

// Sets one variable as setenv would; false when it is not one or has no room
bool ofSetVariable(uint8_t* nvram, const char* name, const char* value)
{
    uint8_t* partition = nvram + OF_PARTITION;
    const uint32_t length = textLength(value);
    bool found = false;
    for (int i = 0; i < OF_FLAG_COUNT; i++) {
        if (textEqual(name, OF_FLAGS[i])) {
            const uint8_t bit = (uint8_t)(0x80 >> i);
            const uint8_t flags = (uint8_t)(partition[OF_FLAGS_OFFSET] & ~bit);
            partition[OF_FLAGS_OFFSET] = (uint8_t)(flags | (textEqual(value, "true") ? bit : 0));
            found = true;
        }
    }
    for (int i = 0; i < OF_INTEGER_COUNT; i++) {
        if (textEqual(name, OF_INTEGERS[i])) {
            const uint32_t number = parseHex(value);
            put16(partition + OF_INTEGERS_OFFSET + i * 4, number >> 16);
            put16(partition + OF_INTEGERS_OFFSET + i * 4 + 2, number & 0xFFFF);
            found = true;
        }
    }
    for (int i = 0; i < OF_STRING_COUNT; i++) {
        if (!textEqual(name, OF_STRINGS[i])) {
            continue;
        }
        // The old string comes out by moving the strings below it up; the new one goes to the bottom
        uint8_t* entry = partition + OF_STRINGS_OFFSET + i * 4;
        const uint32_t old_address = get16(entry);
        const uint32_t old_length = get16(entry + 2);
        const uint32_t here = get16(partition + 6);
        uint32_t top = get16(partition + 8);
        if (top + old_length < here + length || old_address < top || old_address + old_length > NVRAM_SIZE) {
            return false;
        }
        memmove(nvram + top + old_length, nvram + top, old_address - top);
        for (int j = 0; j < OF_STRING_COUNT; j++) {
            uint8_t* other = partition + OF_STRINGS_OFFSET + j * 4;
            if (get16(other) < old_address) {
                put16(other, get16(other) + old_length);
            }
        }
        top = top + old_length - length;
        memcpy(nvram + top, value, length);
        put16(entry, top);
        put16(entry + 2, length);
        put16(partition + 8, top);
        found = true;
    }
    if (!found) {
        return false;
    }
    put16(partition + 4, 0);
    put16(partition + 4, ~ofChecksum(partition) & 0xFFFF);
    return true;
}

int64_t semihostTime()
{
    register uint64_t x0 __asm__("x0") = SEMIHOST_TIME;
    register uint64_t x1 __asm__("x1") = 0;
    __asm__ volatile("hlt #0xf000" : "+r"(x0) : "r"(x1) : "memory");
    return (int64_t)x0;
}

}  // namespace

void storageOpen()
{
    const char* log = psmac_option("mac.hdlog");
    log_reads = log != nullptr ? parseNumber(log) : 0;
    settingsOpen();
    diskOpen(HARD_DISK, "hard disk (IDE 0, drive 0)", psmac_option("mac.hd"), true, true);
    cd_drive_off = optionIs("mac.cd", "off");
    diskOpen(CD_DRIVE, "CD-ROM drive (IDE 1, drive 0)", psmac_option("mac.cd"), false, !psmac_sh_available());
}

void storageHold(bool on)
{
    hold = on;
}

bool storageLoad(void*, StorageKind kind, uint8_t* data, uint32_t size)
{
    if (!settingsMarked()) {
        return false;
    }
    const uint8_t flags = settings[EXTRA_FLAGS];
    if (kind == STORAGE_NVRAM && (flags & FLAG_NVRAM) && size == NVRAM_SIZE) {
        memcpy(data, settings, NVRAM_SIZE);
        return true;
    }
    if (kind == STORAGE_PRAM && (flags & FLAG_PRAM) && size == 256) {
        memcpy(data, settings + EXTRA, 256);
        return true;
    }
    return false;
}

void storageSave(void*, StorageKind kind, const uint8_t* data, uint32_t size)
{
    if (hold) {
        return;
    }
    memcpy(settings + EXTRA_MARK, MARK, sizeof(MARK));
    if (kind == STORAGE_NVRAM && size == NVRAM_SIZE) {
        memcpy(settings, data, NVRAM_SIZE);
        settings[EXTRA_FLAGS] |= FLAG_NVRAM;
    } else if (kind == STORAGE_PRAM && size == 256) {
        memcpy(settings + EXTRA, data, 256);
        settings[EXTRA_FLAGS] |= FLAG_PRAM;
    }
    settings_dirty = true;
    settings_changed_at = COUNTER();
}

// The time of day for the Cuda, asked at every reset. In order: mac.clock=SECONDS (since 1904), the host's
// clock in the testbed (plus mac.tz=MINUTES, since the Macintosh keeps local time), the clock as the
// settings file last saw it, and the day this was written. The Pi has no clock of its own.
uint32_t storageTimeOfDay(void*)
{
    const char* option = psmac_option("mac.clock");
    if (option != nullptr && parseNumber(option) != 0) {
        return parseNumber(option);
    }
    if (psmac_sh_available()) {
        const int64_t unix_time = semihostTime();
        if (unix_time > 0) {
            const char* zone = psmac_option("mac.tz");
            int32_t minutes = 0;
            if (zone != nullptr) {
                minutes = zone[0] == '-' ? -(int32_t)parseNumber(zone + 1) : (int32_t)parseNumber(zone);
            }
            return (uint32_t)unix_time + UNIX_TO_MAC + (uint32_t)(minutes * 60);
        }
    }
    if (settingsMarked() && savedClock() > DEFAULT_CLOCK) {
        return savedClock();
    }
    return DEFAULT_CLOCK;
}

void storagePoll(Gossamer* machine, bool now)
{
    const uint64_t counter = COUNTER();
    const uint64_t second = COUNTER_FREQUENCY();
    if (hold) {
        return;
    }
    // The clock alone every ten minutes, so that the next start begins near where this one stopped
    if (clock_saved_at == 0) {
        clock_saved_at = counter;
    }
    if (settings_backend != BACKEND_NONE && settingsMarked() && counter - clock_saved_at > second * 600) {
        settings_dirty = true;
        settings_changed_at = counter - second;
    }
    if (!settings_dirty || (!now && counter - settings_changed_at < second)) {
        return;
    }
    settings_dirty = false;
    clock_saved_at = counter;
    const uint32_t clock = machineClock(machine);
    settings[EXTRA_CLOCK] = (uint8_t)(clock >> 24);
    settings[EXTRA_CLOCK + 1] = (uint8_t)(clock >> 16);
    settings[EXTRA_CLOCK + 2] = (uint8_t)(clock >> 8);
    settings[EXTRA_CLOCK + 3] = (uint8_t)clock;
    if (settings_backend != BACKEND_NONE) {
        settingsWrite();
    }
}

int storageApplyOpenFirmware(Gossamer* machine)
{
    if (psmac_option("mac.of") == nullptr) {
        return 0;
    }
    if (!ofValid(machine->nvram.data)) {
        return -1;
    }
    for (int n = 0;; n++) {
        const char* setting = psmac_option_nth("mac.of", n);
        if (setting == nullptr) {
            break;
        }
        char name[32];
        uint32_t i = 0;
        while (setting[i] != 0 && setting[i] != '=' && i + 1 < sizeof(name)) {
            name[i] = setting[i];
            i++;
        }
        name[i] = 0;
        const char* value = setting[i] == '=' ? setting + i + 1 : "";
        if (ofSetVariable(machine->nvram.data, name, value)) {
            kprintf("[PPC] Open Firmware: %s set to %s (mac.of)\n", name, value);
            machine->nvram.dirty = true;
        } else {
            kprintf("[PPC] Open Firmware: %s is not a configuration variable, or the NVRAM has no room for it\n", name);
        }
    }
    return 1;
}

uint32_t diskBlocks(void*, int index)
{
    return index >= 0 && index < DISKS && disks[index].backend != BACKEND_NONE ? disks[index].blocks : 0;
}

// The second channel's drive 0 is a CD-ROM drive, with or without a disc, unless mac.cd=off took it away
DiskKind diskKind(void*, int index)
{
    return index == CD_DRIVE && !cd_drive_off ? DISK_CDROM : DISK_HARD;
}

bool diskRead(void*, int index, uint32_t block, uint32_t count, uint8_t* data)
{
    bool ok = false;
    if (index >= 0 && index < DISKS && block < disks[index].blocks && count <= disks[index].blocks - block) {
        const Disk* disk = &disks[index];
        if (disk->backend == BACKEND_CARD) {
            ok = psmac_card_img_io(disk->handle, 0, block, count, data, 1) == (int)count;
        } else if (disk->backend == BACKEND_HOST) {
            ok = psmac_sh_seek(disk->file, (uint64_t)block * BLOCK) >= 0 &&
                 psmac_sh_read(disk->file, data, (uint64_t)count * BLOCK);
        }
    }
    counters.disk_reads += ok ? count : 0;
    counters.disk_errors += ok ? 0 : 1;
    logAccess("read", index, block, count, ok);
    return ok;
}

bool diskWrite(void*, int index, uint32_t block, uint32_t count, const uint8_t* data)
{
    bool ok = false;
    if (index >= 0 && index < DISKS && disks[index].writable && !hold && block < disks[index].blocks &&
        count <= disks[index].blocks - block) {
        const Disk* disk = &disks[index];
        if (disk->backend == BACKEND_CARD) {
            ok = psmac_card_img_io(disk->handle, 1, block, count, (void*)data, 1) == (int)count;
        } else if (disk->backend == BACKEND_HOST) {
            ok = psmac_sh_seek(disk->file, (uint64_t)block * BLOCK) >= 0 &&
                 psmac_sh_write(disk->file, data, (uint64_t)count * BLOCK);
        }
    }
    counters.disk_writes += ok ? count : 0;
    counters.disk_errors += ok ? 0 : 1;
    logAccess("write", index, block, count, ok);
    return ok;
}

const StorageCounters* storageCounters()
{
    return &counters;
}

}  // namespace Emu68::PPC
