/*
 * psmac_crash.c — what the 68k was doing when the System's error dialog came up. MPL-2.0.
 *
 * "Sorry, a system error occurred" tells the user an error number and nothing else, and the Mac is
 * gone once they press Restart. The kernel outlives that restart, and so does its log (PiLog shows
 * the log's last 64 KB in the card window), so the kernel keeps the evidence: written 19 November
 * 2026, after Internet Explorer left idle for an hour on the user's Pi 3B came back to "bad F-Line
 * instruction", the error seen before in long sessions (docs/08 items 42 and 44).
 *
 * Two kinds of event are recorded, both from M68K_Exception (M68k_ExceptionEntry.c), where Emu68
 * raises every exception the translated code takes; the normal path of the JIT is not touched:
 *
 *  - an unexpected exception: bus and address errors, illegal instructions, zero divide, CHK,
 *    TRAPV, privilege violations, trace, F-line, coprocessor and format errors, uninitialised and
 *    spurious interrupts, the FPU's exceptions. Not interrupts and TRAP #n, which are normal, and
 *    not A-line, which is every Toolbox call. A normal boot and a normal session raise none of
 *    these, so each one gets a full block: what and where (ROM, system heap, the application's
 *    heap or stack, a card's space), the application (CurApName, $910) and its A5, the registers,
 *    the instruction words around the PC and the top of the stack, copied at once before the
 *    Mac's handler moves anything, and the last 68k PCs the service core sampled.
 *  - _SysError ($A9C9), recognised among the A-line traps by its trap word (one 16-bit read per
 *    Toolbox call, beside the exception entry's own cost), for the errors the System or a program
 *    raises itself: out of memory, the stack in the heap, a bad launch and so on. The ROM's own
 *    exception handlers reach the dialog without the trap (a CrashTest program's F-line showed
 *    no _SysError), which is why the exception itself is the record that matters. "Welcome to
 *    Macintosh" (40) and the shutdown and disk alerts (20000 up) are _SysError calls too and are
 *    left out, and so is 30 (dsReinsert): the File Manager's "Please insert the disk" for an offline
 *    volume, which a USB stick ejected or pulled out brings (psmac_usbdisk.c; a line of its own).
 *
 * The JIT core only fills the records and counts; all formatting and printing is on the service
 * core (psmac_crash_poll), so a crash costs the 68k a few dozen memory reads. At most eight blocks
 * are printed per power-on, then one-line notes for 40 more: a Mac that bombs in a loop must not
 * bury the first one.
 */
#include <stdint.h>
#include "support.h"

uint32_t psmac_mac_rd32(uint32_t logical, int *ok);     /* psmac_bus.c: RAM or ROM through the 68k's map */
void psmac_pcring_tail(unsigned n);                     /* psmac_bus.c: the last n sampled PCs */
void sprintf(char *buf, const char *format, ...);       /* support.c */

#define CRASH_BLOCKS_MAX 8
#define EXC_NOTES_MAX 40

struct crash_rec {
    uint32_t vec, pc, sr, ea, fault;
    uint32_t r[16];                         /* D0-D7, A0-A7; A7 as it was when the event came */
    uint32_t usp, isp;
    uint32_t code[12]; int code_ok;         /* PC-16 to PC+31: 24 instruction words */
    uint32_t stack[16]; int stack_ok;       /* the 16 longs at A7 */
};
static int shutdown38_error;
static struct crash_rec exc, syserr;        /* the last unexpected exception; the last _SysError */
static int before_valid;                    /* an exception came since the previous _SysError */
static volatile uint32_t exc_seq, sys_seq;  /* bumped by the JIT core after a record is complete */

static void copy_longs(uint32_t *dst, uint32_t from, int n, int *ok)
{
    *ok = 1;
    for (int i = 0; i < n; i++) {
        int k; dst[i] = psmac_mac_rd32(from + 4 * i, &k);
        if (!k) { dst[i] = 0; *ok = 0; }
    }
}

static void fill(struct crash_rec *c, uint32_t vec, uint32_t pc, uint32_t sr, const uint32_t *regs,
                 uint32_t usp, uint32_t isp, uint32_t ea, uint32_t fault)
{
    c->vec = vec; c->pc = pc; c->sr = sr; c->ea = ea; c->fault = fault;
    for (int i = 0; i < 16; i++) c->r[i] = regs[i];
    c->usp = usp; c->isp = isp;
    copy_longs(c->code, (pc & ~1u) - 16, 12, &c->code_ok);
    copy_longs(c->stack, regs[15] & ~1u, 16, &c->stack_ok);
}

/* the JIT core, from M68K_Exception (M68k_ExceptionEntry.c), which has already chosen the
   exceptions worth recording: the unexpected ones and _SysError. vec is the vector offset. */
struct psmac_crash_args { uint32_t vec, pc, sr, ea, fault, usp, isp, regs[16]; };
volatile uint32_t psmac_fpu_traps, psmac_fpu_trap_pc;   /* mac.fpu=none: FPU instructions trapped (M68k_ExceptionEntry.c) */

// The File Manager's calls on a floppy, as the Mac makes them (30 November 2026, docs/08 item 168): the Finder's copy
// onto a One-Sided (MFS) floppy failed where a file written through the Agent did not, and the Finder would not erase
// that disk for "open files". M68K_Exception hands over the A-line traps of the File Manager; those whose volume is
// in a floppy drive (the VCB's drive number 1 or 2) or whose file is on one are kept, each with its parameter
// block's fields, and its result is read from the block when the next one comes. Printed by the heartbeat,
// each call once. Off unless mac.fstrace=on (floppies) or mac.fstrace=all.
volatile int psmac_fstrace_on = 0, psmac_fstrace_pending;
#define FST_N 512
static struct { uint32_t pc, pb, d0, req, off, misc, act; uint16_t trap, mode; int16_t vref, ref, res; uint8_t done, drv;
                char name[20], app[8]; } fst[FST_N];
static volatile uint32_t fst_n;
static uint32_t fst_printed;
uint32_t psmac_mac_rd32(uint32_t logical, int *ok);
static uint32_t fst_w(uint32_t a) { int ok; return psmac_mac_rd32(a, &ok) >> 16; }
static uint32_t fst_l(uint32_t a) { int ok; return psmac_mac_rd32(a, &ok); }
static int fst_all;                              // mac.fstrace=all: every volume but the startup one (the testbed has no floppy)
static int fst_floppy_vcb(uint32_t vcb)
{
    if (!vcb) return 0;
    uint32_t d = fst_w(vcb + 72);                // vcbDrvNum; +74 is the driver's reference number (-5: .Sony)
    if (d == 1 || d == 2) return (int)d;
    if (fst_w(vcb + 74) == 0xfffb) return 1;     // a floppy's volume while its drive number is not set (off line)
    uint32_t fb = fst_l(0x34e), boot = fb ? fst_l(fb + 2 + 20) : 0;      // the System file's volume
    return fst_all && boot && vcb != boot ? (int)(d ? d : 9) : 0;
}
static void fst_record(const struct psmac_crash_args *a, uint16_t tw)
{
    uint32_t pb = a->regs[8], n = tw & 0xff, mask = (fst_l(0xcb0) >> 8 & 0xff) ? 0xffffffffu : 0x00ffffffu;
    static uint32_t close_q, close_left;         // the latest Close: its file's control block looked at for the next
    if (close_left) {                            // few traps (the first may come from inside the Close itself)
        uint32_t fb = fst_l(0x34e);
        close_left--;
        if (fb && fst[close_q].ref > 0 && !fst_l(fb + (uint32_t)fst[close_q].ref)) {
            fst[close_q].drv |= 0x40;            // seen free: closed
            close_left = 0;
        }
        if (close_left) psmac_fstrace_pending = 1;   // keep the traps coming
    }
    if (psmac_fstrace_pending && fst_n) {        // the call before: its result, once its block says it is over (the
        uint32_t q = (fst_n - 1) % FST_N;        // first trap after it, of any kind; a trap made inside the call finds
        int16_t res = (int16_t)fst_w(fst[q].pb + 16);   // ioResult still 1, "in progress", and the next one looks again)
        if (fst[q].done == 255) {
            psmac_fstrace_pending = close_left != 0;
        } else if (res <= 0 || ++fst[q].done > 40) {
            uint32_t t = fst[q].trap & 0xff;
            fst[q].res = res;
            fst[q].act = fst_l(fst[q].pb + 40);
            if (t == 0 || t == 0xa) fst[q].ref = (int16_t)fst_w(fst[q].pb + 24);   // the reference number Open gave
            fst[q].done = 255;
            psmac_fstrace_pending = close_left != 0;
        }
    }
    if ((tw & 0xf800) != 0xa000 || !psmac_fstrace_on) return;
    if (!(n < 0x20 && ((0x008fff3fu >> n) & 1)) && n != 0x44 && n != 0x60) return;
    if (n == 0x60 && (a->regs[0] & 0xffff) == 48) return;   // GetVolParms: the Finder asks every few seconds
    if (!pb || (pb & mask) >= 0x40000000u) return;
    pb &= mask;
    int16_t vref = (int16_t)fst_w(pb + 22), ref = (int16_t)fst_w(pb + 24);
    int by_ref = n == 1 || n == 2 || n == 3 || n == 0x10 || n == 0x11 || n == 0x12 || n == 0x44;
    int drv = 0, to_driver = 0;
    if (ref < 0 && n >= 2 && n <= 5) {           // a call to a driver: the floppy's (.Sony, -5), or with mac.fstrace=all
        to_driver = 1;                           // the driver of a volume that is not the startup one
        if (ref == -5) drv = vref == 2 ? 2 : 1;
        for (uint32_t v = fst_l(0x358) & mask, k = 0; fst_all && v && k < 16 && !drv; v = fst_l(v) & mask, k++) {
            if ((int16_t)fst_w(v + 74) == ref && fst_floppy_vcb(v)) drv = fst_floppy_vcb(v);
        }
    } else if (n == 4 || n == 5) {
        return;
    } else if (by_ref) {
        uint32_t fb = fst_l(0x34e) & mask;
        if (ref > 0 && fb) drv = fst_floppy_vcb(fst_l(fb + (uint32_t)ref + 20) & mask);
    } else {
        for (uint32_t v = fst_l(0x358) & mask, k = 0; v && k < 16 && !drv; v = fst_l(v) & mask, k++) {
            int d = fst_floppy_vcb(v);
            if (d && (vref == (int16_t)fst_w(v + 78) || vref == d)) drv = d;
        }
    }
    if (!drv) return;
    uint32_t q = fst_n % FST_N;
    fst[q].pc = a->pc; fst[q].pb = pb; fst[q].d0 = a->regs[0]; fst[q].trap = tw; fst[q].vref = vref; fst[q].ref = ref;
    fst[q].req = fst_l(pb + 36); fst[q].mode = (uint16_t)(n == 0 || n == 0xa ? fst_l(pb + 24) & 0xff : fst_w(pb + 44)); fst[q].off = fst_l(pb + 46);
    fst[q].misc = fst_l(pb + 28); fst[q].done = 0; fst[q].drv = (uint8_t)drv; fst[q].res = 0; fst[q].act = 0;
    if (n == 1 && !to_driver) {
        close_q = q;
        close_left = 600;
    }
    if (to_driver && n <= 3 && fst[q].off >= 0x02000000u) {
        // a read or write of the floppy at a position no floppy has (docs/08 item 168): the 68k's registers and the
        // top of its stack as the call is made, so the code that asked can be found
        static uint32_t wild;
        if (wild++ < 3) {
            kprintf("[MAC:FS] floppy %s at byte %u ($%08x), block %u: PB %08x, called from %08x, SR %04x | D0-D7",
                    n == 2 ? "read" : "write", fst[q].off, fst[q].off, fst[q].off >> 9, pb, a->pc, a->sr);
            for (int k = 0; k < 8; k++) kprintf(" %08x", a->regs[k]);
            kprintf(" | A0-A7");
            for (int k = 8; k < 16; k++) kprintf(" %08x", a->regs[k]);
            kprintf(" | stack");
            for (uint32_t k = 0; k < 24; k++) kprintf(" %08x", fst_l((a->regs[15] & mask) + 4 * k));
            kprintf(" | A6 stack");
            for (uint32_t k = 0; k < 16; k++) kprintf(" %08x", fst_l((a->regs[14] & mask) + 4 * k));
            kprintf(" | PB");
            for (uint32_t k = 0; k < 13; k++) kprintf(" %08x", fst_l(pb + 4 * k));
            kprintf("\n");
            // the code around the callers in RAM (the first return addresses on both stacks that are neither ROM nor
            // above the system heap's reach), so it can be matched against the extensions' own files
            for (int st = 0; st < 2; st++) {
                uint32_t sp = a->regs[st ? 14 : 15] & mask, shown = 0;
                for (uint32_t k = 0; k < 24 && shown < 3; k++) {
                    uint32_t ra = fst_l(sp + 4 * k);
                    if (ra < 0x2000 || ra >= 0x00400000u || (ra & 1)) continue;
                    shown++;
                    kprintf("[MAC:FS] code at %08x (%s stack +%u), from 320 bytes before:", ra, st ? "A6" : "A7", 4 * k);
                    for (uint32_t j = 0; j < 112; j++) kprintf(" %08x", fst_l((ra & ~3u) - 320 + 4 * j));
                    kprintf("\n");
                }
            }
        }
    }
    if (to_driver) {
        fst[q].drv |= 0x80;
        if (n >= 4) fst[q].mode = (uint16_t)fst_w(pb + 26);                 // csCode
        if (n >= 4) fst[q].off = fst_l(pb + 28);                            // the first long of csParam
    }
    {   // the application in front (CurApName, $910): whose call it is, when it is not an extension's
        uint32_t w0 = fst_l(0x910), w1 = fst_l(0x914), len = w0 >> 24, k;
        if (len > 7) len = 7;
        for (k = 0; k < len; k++) {
            uint32_t c = (k < 3 ? w0 >> (8 * (2 - k)) : w1 >> (8 * (6 - k))) & 0xff;
            fst[q].app[k] = c >= 32 && c < 127 ? (char)c : '?';
        }
        fst[q].app[k] = 0;
    }
    psmac_fstrace_pending = 1;
    fst[q].name[0] = 0;
    uint32_t np = fst_l(pb + 18) & mask;
    if (!by_ref && np && np < 0x40000000u) {
        uint32_t len = fst_l(np) >> 24, k;
        if (len > 19) len = 19;
        for (k = 0; k < len; k++) {
            uint32_t c = fst_l((np + 1 + k) & ~3u) >> (8 * (3 - ((np + 1 + k) & 3))) & 0xff;
            fst[q].name[k] = c >= 32 && c < 127 ? (char)c : '?';
        }
        fst[q].name[k] = 0;
    }
    __atomic_store_n(&fst_n, fst_n + 1, __ATOMIC_RELEASE);
}
// the heartbeat: the calls not yet printed, twelve to a line (the latest one's result may still be open: "..")
void psmac_fstrace_report(void)
{
    static const char *const nm[] = { [0] = "Open", [1] = "Close", [2] = "Read", [3] = "Write", [8] = "Create", [9] = "Delete",
        [0xa] = "OpenRF", [0xb] = "Rename", [0xc] = "GetFInfo", [0xd] = "SetFInfo", [0xe] = "Unmount", [0xf] = "Mount",
        [0x10] = "Allocate", [0x11] = "GetEOF", [0x12] = "SetEOF", [0x13] = "FlushVol", [0x17] = "Eject" };
    static int opt_read;
    if (!opt_read) {
        extern const char *psmac_option(const char *);
        const char *o = psmac_option("mac.fstrace");
        opt_read = 1;
        if (o && ((o[0] == 'o' && o[1] == 'n') || o[0] == 'a')) psmac_fstrace_on = 1;
        if (o && o[0] == 'a') fst_all = 1;
    }
    uint32_t n = __atomic_load_n(&fst_n, __ATOMIC_ACQUIRE);
    if (n == fst_printed) return;
    if (n - fst_printed > FST_N) fst_printed = n - FST_N;
    uint32_t last = n - 1;
    if (fst[last % FST_N].done != 255) {
        if (last == fst_printed) return;         // only the one still running: next time
        n = last;
    }
    for (uint32_t j = fst_printed, col = 0; j < n; j++, col++) {
        uint32_t q = j % FST_N, t = fst[q].trap & 0xff;
        if (col % 12 == 0) kprintf("%s[MAC:FS] floppy, File Manager calls %u-:", col ? "\n" : "", j + 1);
        if (fst[q].drv & 0x80) {                 // a call to the driver itself
            if (t <= 3) kprintf(" drv%s %u@%u m%x =%d act %u", t == 2 ? "Read" : "Write", fst[q].req, fst[q].off, fst[q].mode, fst[q].res, fst[q].act);
            else kprintf(" drv%s cs%d (%08x) =%d", t == 4 ? "Control" : "Status", (int16_t)fst[q].mode, fst[q].off, fst[q].res);
            if (fst[q].trap & 0x0400) kprintf(" async");
            if (fst[q].trap & 0x0200) kprintf(" immed");
            kprintf(" pc %08x;", fst[q].pc);
            continue;
        }
        if (t == 0x60) kprintf(" HFS#%u", fst[q].d0 & 0xffff);
        else if (t == 0x44) kprintf(" SetFPos");
        else kprintf(" %s", t < 0x18 && nm[t] ? nm[t] : "?");
        if (fst[q].trap & 0x0200) kprintf("(H)");
        if (t == 2 || t == 3) kprintf(" r%d %u@%u m%x", fst[q].ref, fst[q].req, fst[q].off, fst[q].mode);
        else if (t == 1 || t == 0x11) kprintf(" r%d", fst[q].ref);
        else if (t == 0x10) kprintf(" r%d %u", fst[q].ref, fst[q].req);
        else if (t == 0x12) kprintf(" r%d eof %u", fst[q].ref, fst[q].misc);
        else if (t == 0x44) kprintf(" r%d m%x @%u", fst[q].ref, fst[q].mode, fst[q].off);
        else kprintf(" v%d \"%s\"", fst[q].vref, fst[q].name);
        if (t == 0 || t == 0xa) kprintf(" perm %u", fst[q].mode);
        kprintf(" =%d", fst[q].res);
        if (t == 0 || t == 0xa) kprintf(" r%d", fst[q].ref);
        if (t == 2 || t == 3 || t == 0x10) kprintf(" act %u", fst[q].act);
        if (t == 1) kprintf(fst[q].drv & 0x40 ? " (closed)" : " STILL OPEN");
        kprintf(" pc %08x %s d%u;", fst[q].pc, fst[q].app, fst[q].drv & 0x3f);
    }
    kprintf("\n");
    fst_printed = n;
}

void psmac_crash_exception(const struct psmac_crash_args *a)
{
    if (a->vec == 0x28) {                   /* _SysError, or a File Manager trap for the floppy tracer */
        int ok;
        uint32_t w = psmac_mac_rd32(a->pc & ~3u, &ok);
        uint16_t tw = (uint16_t)(a->pc & 2 ? w : w >> 16);
        if (ok && (tw & ~0x0400) != 0xA9C9) {
            fst_record(a, tw);
            return;
        }
    }
    if (a->vec == 0x28) {                   /* _SysError */
        static uint32_t exc_seq_then;
        fill(&syserr, a->vec, a->pc, a->sr, a->regs, a->usp, a->isp, 0, 0);
        int16_t id38 = (int16_t)syserr.r[0];
        if (id38==42 || id38==20000 || id38==20001) {
            extern int psmac_cache38_shutdown(void);
            shutdown38_error=psmac_cache38_shutdown();
        }
        before_valid = exc_seq != exc_seq_then;
        exc_seq_then = exc_seq;
        __atomic_add_fetch(&sys_seq, 1, __ATOMIC_RELEASE);
        return;
    }
    fill(&exc, a->vec, a->pc, a->sr, a->regs, a->usp, a->isp, a->ea, a->fault);
    __atomic_add_fetch(&exc_seq, 1, __ATOMIC_RELEASE);
    extern volatile uint32_t psmac_exc_flag;    /* psmac_bus.c dumps the PC trail once, after the first */
    if (!psmac_exc_flag) psmac_exc_flag = a->vec | 0x10000;
}

static const char *vector_name(uint32_t vec)
{
    switch (vec) {
    case 0x08: return "bus error";
    case 0x0c: return "address error";
    case 0x10: return "illegal instruction";
    case 0x14: return "zero divide";
    case 0x18: return "CHK";
    case 0x1c: return "TRAPV";
    case 0x20: return "privilege violation";
    case 0x24: return "trace";
    case 0x28: return "A-line";
    case 0x2c: return "F-line";
    case 0x34: return "coprocessor protocol violation";
    case 0x38: return "format error";
    case 0x3c: return "uninitialised interrupt";
    case 0x60: return "spurious interrupt";
    default:   return vec >= 0xc0 && vec <= 0xd8 ? "FPU exception" : "exception";
    }
}

/* Inside Macintosh, "System Error Handler": the numbers the dialog shows */
static const char *syserr_name(int16_t id)
{
    switch (id) {
    case 1:  return "bus error";
    case 2:  return "address error";
    case 3:  return "illegal instruction";
    case 4:  return "zero divide";
    case 5:  return "CHK";
    case 6:  return "TRAPV";
    case 7:  return "privilege violation";
    case 8:  return "trace";
    case 9:  return "bad A-line instruction";
    case 10: return "bad F-line instruction";
    case 11: return "miscellaneous hardware exception";
    case 12: return "unimplemented trap";
    case 13: return "spurious interrupt";
    case 14: return "I/O system error";
    case 15: return "segment loader error";
    case 16: return "floating point error";
    case 25: return "out of memory";
    case 26: return "bad program launch";
    case 27: return "file system map trashed";
    case 28: return "stack has moved into application heap";
    case 51: return "unserviceable slot interrupt";
    default: return "";
    }
}

static uint32_t rd(uint32_t a, int *ok) { return psmac_mac_rd32(a, ok); }

/* for the remote's state (psmac_remote.c, docs/13): how many records came, and the last of each */
void psmac_crash_last(uint32_t *exc_n, uint32_t *exc_vec, uint32_t *exc_pc, const char **exc_what,
                      uint32_t *sys_n, int16_t *sys_id, const char **sys_what)
{
    *exc_n = __atomic_load_n(&exc_seq, __ATOMIC_ACQUIRE); *exc_vec = exc.vec; *exc_pc = exc.pc; *exc_what = vector_name(exc.vec);
    *sys_n = __atomic_load_n(&sys_seq, __ATOMIC_ACQUIRE); *sys_id = (int16_t)syserr.r[0]; *sys_what = syserr_name((int16_t)syserr.r[0]);
}
const char *psmac_crash_syserr_name(int16_t id) { return syserr_name(id); }


/* where an address lies, in the Macintosh's terms, from the Memory Manager's low-memory globals */
static const char *region(uint32_t a)
{
    int ok;
    if (a >= 0x40000000u && a < 0x50000000u) return "ROM";
    if (a >= 0x50000000u && a < 0x60000000u) return "I/O space";
    if (a >= 0xf0000000u) return "a NuBus card's space";
    if (a < 0x2800) return "low memory";
    uint32_t sz = rd(0x2a6, &ok), sz_end = ok ? rd(sz, &ok) : 0;
    if (ok && a >= sz && a < sz_end) return "the system heap";
    uint32_t az = rd(0x2aa, &ok), az_end = ok ? rd(az, &ok) : 0;
    if (ok && a >= az && a < az_end) return "the application's heap";
    uint32_t stack_base = rd(0x908, &ok);
    if (ok && az_end && a >= az_end && a < stack_base) return "the application's stack";
    uint32_t a5 = rd(0x904, &ok);
    if (ok && a >= stack_base && a < a5 + 0x8000) return "the application's A5 world";
    return "RAM outside the current application (another partition, or the Process Manager's heap)";
}

static void print_regs(const char *tag, const struct crash_rec *c)
{
    kprintf("[CRASH] %s D0-7 %08x %08x %08x %08x %08x %08x %08x %08x\n", tag,
            c->r[0], c->r[1], c->r[2], c->r[3], c->r[4], c->r[5], c->r[6], c->r[7]);
    kprintf("[CRASH] %s A0-7 %08x %08x %08x %08x %08x %08x %08x %08x\n", tag,
            c->r[8], c->r[9], c->r[10], c->r[11], c->r[12], c->r[13], c->r[14], c->r[15]);
    kprintf("[CRASH] %s SR %04x USP %08x SSP %08x\n", tag, c->sr & 0xffff, c->usp, (c->sr & 0x2000) ? c->r[15] : c->isp);
    if (c->code_ok) {
        kprintf("[CRASH] %s code at PC-16:", tag);
        for (int i = 0; i < 12; i++)
            kprintf("%s%04x %04x", i == 4 ? " |" : " ", c->code[i] >> 16, c->code[i] & 0xffff);
        kprintf("\n");
    } else kprintf("[CRASH] %s code at PC: not readable\n", tag);
    if (c->stack_ok) {
        kprintf("[CRASH] %s stack at A7:", tag);
        for (int i = 0; i < 16; i++) kprintf("%s %08x", i == 8 ? "\n[CRASH]                " : "", c->stack[i]);
        kprintf("\n");
    } else kprintf("[CRASH] %s stack at A7: not readable\n", tag);
}

/* the application's name (CurApName, a Pascal string at $910) and its A5, for a block's first line */
static void print_header(const char *what, unsigned n)
{
    int ok; char name[33]; uint32_t w[8];
    copy_longs(w, 0x910, 8, &ok);
    unsigned len = ok ? (w[0] >> 24) : 0;
    if (len > 31) len = 0;                      /* not set yet (early in the boot) */
    for (unsigned i = 0; i < len; i++) {
        char c = (char)(w[(i + 1) / 4] >> (24 - 8 * ((i + 1) % 4)));
        name[i] = c >= 0x20 && c < 0x7f ? c : '?';
    }
    name[len] = 0;
    uint32_t a5 = rd(0x904, &ok);
    kprintf("[CRASH] %s in \"%s\", A5 %08x (crash record %u of at most %u)\n", what, name, a5, n, CRASH_BLOCKS_MAX);
}

/* the record and what led to it onto the card (aurora68.log, psmac_card.c), so it outlives a power cut */
static void save_log(void)
{
    extern int psmac_card_save_log(int);
    if (psmac_card_save_log(1) == 0) kprintf("[CRASH] the log goes to aurora68.log on the SD card\n");
}

/* the service core, every turn of its loop */
void psmac_crash_poll(void)
{
    static uint32_t exc_seen, sys_seen, blocks, notes;
    char what[96];
    uint32_t e = __atomic_load_n(&exc_seq, __ATOMIC_ACQUIRE);
    if (e != exc_seen) {
        uint32_t more = e - exc_seen - 1;
        exc_seen = e;
        if (blocks < CRASH_BLOCKS_MAX) {
            blocks++;
            sprintf(what, "%s (vector %03x) at PC %08x", vector_name(exc.vec), exc.vec, exc.pc);
            print_header(what, blocks);
            kprintf("[CRASH] the PC is in %s%s\n", region(exc.pc), more ? "; other exceptions came since the last record" : "");
            if (exc.vec == 0x08 || exc.vec == 0x0c) kprintf("[CRASH] access address %08x (fault %08x)\n", exc.ea, exc.fault);
            print_regs(" ", &exc);
            kprintf("[CRASH] last 68k PCs the service core saw (oldest first):\n");
            psmac_pcring_tail(32);
            save_log();
        } else if (notes < EXC_NOTES_MAX) {
            notes++;
            kprintf("[PSMAC:EXC] vector %03x (%s) at PC %08x SR %04x ea %08x fault %08x\n", exc.vec, vector_name(exc.vec),
                    exc.pc, exc.sr & 0xffff, exc.ea, exc.fault);
        }
    }
    uint32_t s = __atomic_load_n(&sys_seq, __ATOMIC_ACQUIRE);
    if (s == sys_seen) return;
    sys_seen = s;
    int16_t id = (int16_t)syserr.r[0];
    if ((id==42 || id==20000 || id==20001) && shutdown38_error) {
        extern void psmac_splash_alert(int, const char *, ...);
        kprintf("[C38] shutdown flush failed, data may be unsaved\n");
        psmac_splash_alert(0,"SD flush failed. Unsaved disk changes.");
        return;
    }
    if (id == 20000 || id == 20001) {                    /* dsShutDownOrRestart, dsSwitchOffOrRestart: "you may now switch off" */
        extern void psmac_card_flush_soon(const char *);
        psmac_card_flush_soon("the Mac has shut down");  /* the disk images' last writes on the card before the power goes (psmac_card.c) */
    }
    if (id == 42) {
        // dsShutDownAlert: "You may now switch off your Macintosh", a Mac without soft power at the end of Shut Down
        // (the Finder: moveq #42,d0; _SysError). An event, not a crash: one line, and the log to the card (docs/08
        // item 155; until then it was saved as "after a crash record")
        extern void psmac_card_flush_soon(const char *);
        extern int psmac_card_save_log(int);
        kprintf("[MAC] Shut Down: the Mac may now be switched off\n");
        psmac_card_flush_soon("the Mac has shut down");
        psmac_card_save_log(4);
        return;
    }
    if (id <= 0 || id == 40 || id >= 20000) return;     /* "Welcome to Macintosh", the shutdown and disk alerts */
    if (id == 30) {                                      /* dsReinsert: the disk-switch dialog, not a crash */
        kprintf("[PSMAC:DISK] the Mac asks for a disk that is offline (\"Please insert the disk\", system error 30): put the USB stick back in, or press Command-period\n");
        return;
    }
    if (blocks >= CRASH_BLOCKS_MAX) return;
    blocks++;
    sprintf(what, "System error %d (%s) called at PC %08x", id, syserr_name(id), syserr.pc);
    { extern void psmac_splash_alert(int, const char *, ...); psmac_splash_alert(0, "The Mac stopped: system error %d (%s)", id, syserr_name(id)); }
    print_header(what, blocks);
    kprintf("[CRASH] the call is in %s; %s\n", region(syserr.pc), before_valid ? "the exception recorded before it came first"
            : "no unexpected exception came before it (the System or the program asked for the dialog)");
    print_regs("_SysError:", &syserr);
    kprintf("[CRASH] last 68k PCs the service core saw (oldest first):\n");
    psmac_pcring_tail(32);
    save_log();
}
