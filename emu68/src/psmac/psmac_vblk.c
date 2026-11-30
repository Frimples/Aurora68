// SPDX-License-Identifier: MPL-2.0
//
// psmac_vblk.c - Linux's fast disk: a virtio block device (virtio-mmio, version 2) in slot $B's space, served from
// the disk image the virtual SCSI disk would serve (psmac_scsidev.c), for mac.linux= only (docs/27-linux.md).
//
// Why (28 November 2026). Through the SE's 5380 every long of every sector is one trap of the 68k's (the pseudo-DMA
// window, docs/27 section 6), and the owner found Debian's disk slow. Linux has a driver for a disk that needs no
// chip at all: virtio_blk, over virtio_mmio, whose device the kernel's command line can name
// (virtio_mmio.device=SIZE@BASE:IRQ, CONFIG_VIRTIO_MMIO_CMDLINE_DEVICES). The driver puts a request's buffers in a
// ring in its own memory and writes one register; this file then copies the whole request between the image and
// the 68k's memory and raises the slot's interrupt. A request of 128 KiB costs a handful of traps instead of 32,768.
//
// The device. Registers at $FB000000 (VBLK_BASE), 512 bytes: the virtio-mmio layout of the virtio 1.x
// specification, section 4.2.2, little-endian as Linux's readl and writel are on m68k (in_le32, out_le32): the
// bytes of a register lie in address order, lowest first, so a long the 68k reads holds them byte-swapped, which
// in_le32 swaps back. One virtqueue of VBLK_QMAX entries, the split ring of section 2.7, little-endian as well
// (VIRTIO_F_VERSION_1). Features: VERSION_1, SEG_MAX (126 segments a request), INDIRECT_DESC, and RO for an image
// that may not be written, TOPOLOGY (an optimal I/O size, for Linux's readahead, below). Requests: IN, OUT, FLUSH
// (nothing to do: the card's cache writes back on its own, as for the SCSI disk's SYNCHRONIZE CACHE) and GET_ID;
// anything else is answered UNSUPP. The work is done at once on the write of QueueNotify, on the 68k's core: Linux
// waits for the interrupt, which is pending when the write returns. The interrupt is slot $B's line in the RBV's slot
// register (psmac_board_se.c own_slot_irq), Linux's IRQ_NUBUS_B (58).
//
// Readahead. Linux marks a virtio disk rotational, and for a rotational disk with no optimal I/O size it takes the
// largest request (BLK_DEF_MAX_SECTORS_CAP, 4 MiB, as the device sets no limit of its own) for that size and reads
// ahead twice it, 8 MiB (blk_apply_bdi_limits). A buffered read of 16 MiB moved 55 MB from the image, in requests of
// up to 3 MB. VIRTIO_BLK_F_TOPOLOGY's opt_io_size of 128 KiB brings the window to 256 KiB; requests themselves stay as
// large as Linux makes them, which costs nothing here (one trap a request).
//
// Slot $B is free on every board Linux starts on: 9 is the Pi's card, $A the HDMI card, $C the video card, $D the
// A/UX network card (or the PC card), $E the Apple II card. A IIci has no slot $B, so nothing else ever looks
// there; Linux's NuBus scan reads the slot's top bytes for a declaration ROM, which stay as they were (no card).
//
// Options: mac.linuxdisk=NAME (the image; by default the first scsi.disk= image), mac.linuxdisk=off (none: the
// SCSI disk as before), mac.vblktrace=N (the first N requests in the log). With the device offered, psmac_linux.c
// adds virtio_mmio.device= to Linux's command line and turns root=/dev/sdX into root=/dev/vda, and the image is not
// answered as a SCSI target as well.

#include <stdint.h>
#include "support.h"
#include "psmac.h"
#include "psmac_scsidev.h"

#define VBLK_BASE 0xFB000000u
#define VBLK_SIZE 0x200u
#define VBLK_IRQ 58u                            // Linux's IRQ_NUBUS_B (arch/m68k/include/asm/macints.h)
#define VBLK_SLOT_BIT (1u << (0xB - 9))         // its bit in the RBV's slot registers (bit 0 is slot 9)
#define VBLK_QMAX 256u
#define VBLK_SEG_MAX 126u
#define VBLK_OPT_IO 256u                        // the optimal I/O size, 512-byte blocks: 128 KiB, so Linux reads ahead 256 KiB
#define VBLK_VENDOR 0x38364141u                 // "AA68" in address order: a vendor number of Aurora68's own

// virtio feature bits
#define F_RO 5u
#define F_SEG_MAX 2u
#define F_TOPOLOGY 10u
#define F_INDIRECT 28u
#define F_VERSION_1 32u

// descriptor flags, request types, status
#define D_NEXT 1u
#define D_WRITE 2u
#define D_INDIRECT 4u
#define T_IN 0u
#define T_OUT 1u
#define T_FLUSH 4u
#define T_GET_ID 8u
#define S_OK 0u
#define S_IOERR 1u
#define S_UNSUPP 2u

uint8_t *psmac_mac_ram_ptr(void);
uint32_t psmac_ram_size(void);
const char *psmac_option(const char *key);
const char *psmac_option_nth(const char *key, int n);

static struct {
    int on;                                     // offered to Linux (psmac_vblk_linux)
    int bound;                                  // 0 not yet, 1 the image found, -1 not found
    int id;                                     // the SCSI device whose image this is
    uint64_t secs;
    int ro;
    char name[128];
    uint32_t dev_sel, drv_sel, status, isr, qsel, qnum, qready;
    uint32_t drv_feat[2];
    uint32_t desc, avail, used;                 // the ring's three parts (68k physical; the high halves must be 0)
    uint16_t last_avail, used_idx;
    uint32_t reqs, rd_secs, wr_secs, errs, notifies;
    int said_ring, said_err;
    uint32_t trace;                             // mac.vblktrace=N: the first N requests in the log
} vb = { .id = -1 };

// ---- the 68k's memory, little-endian as the ring is ----
static uint8_t *ram;
static uint32_t ram_len;
static int mem_ok(uint32_t pa, uint32_t len) { return pa < ram_len && len <= ram_len - pa; }
static uint16_t g16(uint32_t pa) { return (uint16_t)(ram[pa] | ram[pa + 1] << 8); }
static uint32_t g32(uint32_t pa) { return (uint32_t)ram[pa] | (uint32_t)ram[pa + 1] << 8 | (uint32_t)ram[pa + 2] << 16 | (uint32_t)ram[pa + 3] << 24; }
static void p16(uint32_t pa, uint16_t v) { ram[pa] = (uint8_t)v; ram[pa + 1] = (uint8_t)(v >> 8); }
static void p32(uint32_t pa, uint32_t v) { ram[pa] = (uint8_t)v; ram[pa + 1] = (uint8_t)(v >> 8); ram[pa + 2] = (uint8_t)(v >> 16); ram[pa + 3] = (uint8_t)(v >> 24); }

static void scopy(char *d, const char *s, unsigned max) { unsigned k = 0; while (s && s[k] && s[k] != ',' && s[k] != ':' && k + 1 < max) { d[k] = s[k]; k++; } d[k] = 0; }

// psmac_linux.c, while the command line is made: 1 when the disk is offered (and its virtio_mmio.device= word)
int psmac_vblk_linux(char *word, unsigned max)
{
    const char *o = psmac_option("mac.linuxdisk");
    if (o && (o[0] | 32) == 'o' && (o[1] | 32) == 'f') {
        kprintf("[VBLK] mac.linuxdisk=off: no virtio disk, Linux's disk is the SCSI disk\n");
        return 0;
    }
    if (o && o[0]) {
        scopy(vb.name, o, sizeof vb.name);
    } else {
        const char *d = psmac_option_nth("scsi.disk", 0);
        if (!d || !d[0]) {
            kprintf("[VBLK] no scsi.disk= image (and no mac.linuxdisk=): no virtio disk for Linux\n");
            return 0;
        }
        scopy(vb.name, d, sizeof vb.name);      // the first image of the first scsi.disk= (NAME:ID, NAME,NAME...)
        // a name with a ':' that is not the ID's (a host path has none in the testbed) is cut at its first ':'
    }
    vb.on = 1;
    for (const char *t = psmac_option("mac.vblktrace"); t && *t >= '0' && *t <= '9'; t++) {
        vb.trace = vb.trace * 10 + (uint32_t)(*t - '0');
    }
    psmac_scsidev_hide(vb.name);
    const char *f = "virtio_mmio.device=512@0xfb000000:58";
    unsigned k = 0;
    for (; f[k] && k + 1 < max; k++) {
        word[k] = f[k];
    }
    word[k] = 0;
    kprintf("[VBLK] %s for Linux as a virtio disk (/dev/vda) at $%08x, interrupt slot $B (Linux's %u); not a SCSI target "
            "this session (mac.linuxdisk=off for the SCSI disk)\n", vb.name, VBLK_BASE, VBLK_IRQ);
    return 1;
}

// psmac_board_se.c own_slot_irq: slot $B's bit while a used buffer waits to be acknowledged
unsigned psmac_vblk_slot_irq(void)
{
    return vb.on && (vb.isr & 1u) ? VBLK_SLOT_BIT : 0;
}

static void bind(void)
{
    if (vb.bound) {
        return;
    }
    ram = psmac_mac_ram_ptr();
    ram_len = psmac_ram_size();
    uint64_t bytes = 0;
    int w = 0;
    vb.id = psmac_scsidev_disk_find(vb.name, &bytes, &w);
    if (vb.id < 0) {
        vb.bound = -1;
        kprintf("[VBLK] Linux looks for its virtio disk and %s is not there (not in scsi.disk=, or not on the card): no "
                "disk, Linux will not find root=/dev/vda\n", vb.name);
        return;
    }
    vb.secs = bytes / 512u;
    vb.ro = !w;
    vb.bound = 1;
    kprintf("[VBLK] Linux found its virtio disk: %s, %u MB%s\n", vb.name, (uint32_t)(bytes >> 20), vb.ro ? ", read only" : "");
}

static void reset(void)
{
    vb.status = 0; vb.isr = 0; vb.qsel = 0; vb.qnum = 0; vb.qready = 0;
    vb.drv_feat[0] = vb.drv_feat[1] = 0; vb.dev_sel = vb.drv_sel = 0;
    vb.desc = vb.avail = vb.used = 0;
    vb.last_avail = 0; vb.used_idx = 0;
}

static uint32_t dev_features(uint32_t sel)
{
    if (sel == 1) {
        return 1u << (F_VERSION_1 - 32);
    }
    if (sel == 0) {
        return 1u << F_SEG_MAX | 1u << F_TOPOLOGY | 1u << F_INDIRECT | (vb.ro ? 1u << F_RO : 0);
    }
    return 0;
}

// a register's value (offset a multiple of 4), little-endian meaning
static uint32_t reg_read(uint32_t off)
{
    if (off >= 0x100) {                         // struct virtio_blk_config
        uint32_t c = off - 0x100;
        switch (c) {
        case 0x00: return (uint32_t)vb.secs;                 // capacity, 512-byte sectors
        case 0x04: return (uint32_t)(vb.secs >> 32);
        case 0x08: return 0;                                 // size_max (not offered)
        case 0x0c: return VBLK_SEG_MAX;                      // seg_max
        case 0x18: return 8u << 16;                          // physical_block_exp 0, alignment_offset 0, min_io_size 4 KiB
        case 0x1c: return VBLK_OPT_IO;                       // opt_io_size (see "Readahead" above)
        default: return 0;
        }
    }
    switch (off) {
    case 0x000: return 0x74726976u;             // "virt"
    case 0x004: return 2;                       // version 2: virtio 1.x
    case 0x008: bind(); return vb.bound > 0 ? 2 : 0;   // block device; 0 is no device (the driver then leaves it)
    case 0x00c: return VBLK_VENDOR;
    case 0x010: return dev_features(vb.dev_sel);
    case 0x034: return vb.qsel == 0 ? VBLK_QMAX : 0;
    case 0x044: return vb.qsel == 0 ? vb.qready : 0;
    case 0x060: return vb.isr;
    case 0x070: return vb.status;
    case 0x0fc: return 0;                       // config generation: the configuration never changes
    default: return 0;
    }
}

static void process(void);

static void reg_write(uint32_t off, uint32_t v)
{
    switch (off) {
    case 0x014: vb.dev_sel = v; break;
    case 0x020: if (vb.drv_sel < 2) vb.drv_feat[vb.drv_sel] = v; break;
    case 0x024: vb.drv_sel = v; break;
    case 0x030: vb.qsel = v; break;
    case 0x038: if (vb.qsel == 0) vb.qnum = v; break;
    case 0x044: if (vb.qsel == 0) { vb.qready = v & 1; if (v & 1) { vb.last_avail = 0; vb.used_idx = 0; } } break;
    case 0x050: if (v == 0) process(); break;
    case 0x064: vb.isr &= ~v; break;
    case 0x070:
        if (v == 0) {
            reset();
        } else {
            vb.status = v;
        }
        break;
    case 0x080: if (vb.qsel == 0) vb.desc = v; break;
    case 0x090: if (vb.qsel == 0) vb.avail = v; break;
    case 0x0a0: if (vb.qsel == 0) vb.used = v; break;
    case 0x084: case 0x094: case 0x0a4:
        if (v && !vb.said_ring) { vb.said_ring = 1; kprintf("[VBLK] a ring above 4 GB ($%08x...): not possible on a 68030\n", v); }
        break;
    default: break;
    }
}

// psmac_bus.c psmac_io_read and psmac_io_write: 1 when the access was the device's
int psmac_vblk_access(uint32_t addr, int size, int write, uint32_t data, uint32_t *val)
{
    if (!vb.on || addr < VBLK_BASE || addr >= VBLK_BASE + VBLK_SIZE) {
        return 0;
    }
    uint32_t off = addr - VBLK_BASE;
    if (write) {
        if (size == 4 && !(off & 3)) {
            reg_write(off, __builtin_bswap32(data));   // the bytes in address order, the lowest the least significant
        }
        return 1;
    }
    uint32_t r = 0;
    for (int i = 0; i < size; i++) {
        uint32_t o = off + (uint32_t)i;
        r = r << 8 | ((reg_read(o & ~3u) >> (8 * (o & 3))) & 0xffu);
    }
    *val = r;
    return 1;
}

// ---- the requests ----
struct seg { uint32_t addr, len; uint16_t flags; };

static void complain(const char *what, uint32_t a, uint32_t b)
{
    vb.errs++;
    if (vb.said_err < 8) {
        vb.said_err++;
        kprintf("[VBLK] %s (%08x, %08x)\n", what, a, b);
    }
}

// one request's descriptors, in order (an indirect table followed); their number, or -1
static int chain(uint16_t head, struct seg *s, int max)
{
    uint32_t num = vb.qnum, table = vb.desc, tn = num;
    uint16_t i = head;
    int n = 0, indirect = 0;
    for (int guard = 0; guard < (int)VBLK_QMAX + 4; guard++) {
        if (i >= tn || !mem_ok(table + i * 16u, 16)) {
            complain("a descriptor outside its table", i, tn);
            return -1;
        }
        uint32_t d = table + i * 16u;
        uint32_t addr = g32(d), hi = g32(d + 4), len = g32(d + 8);
        uint16_t fl = g16(d + 12), next = g16(d + 14);
        if (hi) {
            complain("a buffer above 4 GB", hi, addr);
            return -1;
        }
        if ((fl & D_INDIRECT) && !indirect) {
            if (len < 16 || (len & 15) || !mem_ok(addr, len)) {
                complain("a bad indirect table", addr, len);
                return -1;
            }
            table = addr; tn = len / 16u; i = 0; indirect = 1;
            continue;
        }
        if (n >= max || !mem_ok(addr, len)) {
            complain("a buffer outside the 68k's memory, or too many", addr, len);
            return -1;
        }
        s[n].addr = addr; s[n].len = len; s[n].flags = fl;
        n++;
        if (!(fl & D_NEXT)) {
            return n;
        }
        i = next;
    }
    complain("a descriptor chain that does not end", head, 0);
    return -1;
}

static uint32_t one(uint16_t head)
{
    static struct seg s[VBLK_SEG_MAX + 4];
    int n = chain(head, s, (int)(sizeof s / sizeof s[0]));
    if (n < 2 || s[0].len < 16 || (s[n - 1].flags & D_WRITE) == 0 || s[n - 1].len < 1) {
        if (n >= 0) complain("a request without its header or status byte", (uint32_t)n, head);
        return 0;
    }
    uint32_t type = g32(s[0].addr);
    uint64_t sec = (uint64_t)g32(s[0].addr + 8) | (uint64_t)g32(s[0].addr + 12) << 32;
    uint32_t st = S_OK, written = 1;            // the status byte is written in any case
    vb.reqs++;
    if (vb.trace) {
        vb.trace--;
        uint32_t bytes = 0;
        for (int k = 1; k < n - 1; k++) {
            bytes += s[k].len;
        }
        kprintf("[VBLK] request %u: type %u, sector %u, %u bytes in %d buffers%s\n", vb.reqs, type, (uint32_t)sec, bytes,
                n - 2, n > 2 && s[1].len > 4096 ? " (the first longer than a page)" : "");
    }
    if (type == T_IN || type == T_OUT) {
        int wr = type == T_OUT;
        for (int k = 1; k < n - 1 && st == S_OK; k++) {
            uint32_t len = s[k].len;
            if ((len & 511) || (!wr) != !!(s[k].flags & D_WRITE)) {
                complain(wr ? "a write's buffer of a part sector, or one to be written" : "a read's buffer of a part sector, or read only", len, s[k].flags);
                st = S_IOERR;
                break;
            }
            uint32_t ns = len / 512u;
            if (sec + ns > vb.secs || (wr && vb.ro) || !psmac_scsidev_disk_rw(vb.id, wr, sec, ns, ram + s[k].addr)) {
                complain(wr ? "a write the image refused" : "a read the image refused", (uint32_t)sec, ns);
                st = S_IOERR;
                break;
            }
            if (!wr) {
                arm_flush_cache((uintptr_t)(ram + s[k].addr), len);
                written += len;
                vb.rd_secs += ns;
            } else {
                vb.wr_secs += ns;
            }
            sec += ns;
        }
    } else if (type == T_FLUSH) {
        // nothing waits here: the card's cache writes its changes back on its own (psmac_card.c), as after the SCSI
        // disk's SYNCHRONIZE CACHE
    } else if (type == T_GET_ID) {
        static const char id[20] = "aurora68-linux-disk";
        if (n >= 3 && (s[1].flags & D_WRITE)) {
            uint32_t l = s[1].len < 20 ? s[1].len : 20;
            for (uint32_t k = 0; k < l; k++) {
                ram[s[1].addr + k] = (uint8_t)id[k];
            }
            written += l;
        }
    } else {
        st = S_UNSUPP;
    }
    ram[s[n - 1].addr] = (uint8_t)st;
    return written;
}

static void process(void)
{
    vb.notifies++;
    if (vb.bound <= 0 || !vb.qready || !vb.qnum || vb.qnum > VBLK_QMAX || !(vb.status & 4) ||
        !mem_ok(vb.avail, 4 + 2 * vb.qnum) || !mem_ok(vb.used, 4 + 8 * vb.qnum)) {
        complain("QueueNotify before the queue is set up", vb.qnum, vb.status);
        return;
    }
    uint16_t avail_idx = g16(vb.avail + 2);
    int any = 0;
    while (vb.last_avail != avail_idx) {
        uint16_t head = g16(vb.avail + 4 + 2u * (vb.last_avail % vb.qnum));
        uint32_t len = one(head);
        uint32_t u = vb.used + 4 + 8u * (vb.used_idx % vb.qnum);
        p32(u, head);
        p32(u + 4, len);
        vb.used_idx++;
        vb.last_avail++;
        any = 1;
        avail_idx = g16(vb.avail + 2);          // Linux may have added more while this ran (it cannot: one 68k, waiting)
    }
    if (any) {
        p16(vb.used + 2, vb.used_idx);
        arm_flush_cache((uintptr_t)(ram + vb.used), 4 + 8 * vb.qnum);
        vb.isr |= 1;                            // a used buffer: the slot's line stays up until InterruptACK
    }
}

void psmac_vblk_report(void)
{
    if (!vb.on) {
        return;
    }
    kprintf("[VBLK] %s: %s, %u requests, %u sectors read, %u written, %u errors, %u notifies%s\n", vb.name,
            vb.bound > 0 ? "found" : vb.bound < 0 ? "NOT FOUND" : "not looked at yet", vb.reqs, vb.rd_secs, vb.wr_secs,
            vb.errs, vb.notifies, vb.isr & 1 ? ", interrupt pending" : "");
}
