#include "diag41.h"
/* SPDX-License-Identifier: GPL-2.0-only
 *
 * Alice68 Pi 4 VL805 host, adapted for Aurora68 CR39.
 * Only the internal hub and HID boot keyboard/mouse interfaces are used.
 * Command/event rings are uncached and controller pointers are physical.
 */
#include <stdint.h>
#include <stddef.h>
#include "devicetree.h"
#include "support.h"
#include <stdarg.h>
#include "boards.h"

/* every [FRF-XHCI] line: the boot log (screen, serial); kprintf also puts
   every line in the pass-through board's log ring (Alice68-USBLog, Alice68-Monitor) */
typedef void (*xlog_putc_t)(void *data, char c);
extern void vkprintf_pc(xlog_putc_t putc_f, void *putc_data, const char *format, va_list args);
struct xlog_buf { char s[240]; unsigned n; };
static void xlog_c(void *d, char c) { struct xlog_buf *b = d; if (b->n < sizeof b->s - 1) b->s[b->n++] = c; }
static void xlog(const char *fmt, ...)
{
    struct xlog_buf b; b.n = 0;
    va_list ap; va_start(ap, fmt); vkprintf_pc(xlog_c, &b, fmt, ap); va_end(ap);
    b.s[b.n] = 0;
    kprintf("%s", b.s);                     /* kprintf puts it in the ring too (alice_klog_putc) */
}

#define LE32(x) __builtin_bswap32((uint32_t)(x))
#ifdef PSMAC
#include "alice_psmac.h"
#endif

extern uintptr_t frf_dma_phys;
extern volatile uint8_t frf_usb_boot_ready;
extern void frf_boot_stage(unsigned stage);
extern void frf_post_usb_devices(unsigned kb, unsigned ms, unsigned gp, unsigned msc);
extern void frf_native_usb_keyboard_boot_report(const uint8_t report[8]);
extern void frf_native_usb_keyboard_force_release(void);
extern int  frf_native_usb_reboot_requested(void);
extern int  frf_native_usb_amiga_reset_requested(void);
extern void aga_virtual_mouse_update(int dx, int dy, unsigned buttons);
extern void aga_reboot(int tryboot);
extern volatile uint8_t frf_usb_mouse_seen, frf_usb_mouse_buttons;

/* ---- time ------------------------------------------------------------------ */
static inline uint64_t now_ticks(void) { uint64_t v; __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(v)); return v; }
static inline uint64_t tick_hz(void)   { uint64_t v; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(v)); return v; }
#include "spinlock.h"
#include "mmu.h"
#include "A64.h"
extern spinlock_t vc_mbox_lock;
extern uintptr_t mmu_virt2phys(uintptr_t);
extern int psmac_audio_poll(void);
extern void psmac_input_from(int,const uint8_t *);
static uint8_t pages39[2u<<20] __attribute__((aligned(8192)));
#define VA39 0xffffffe500000000ull
static int alloc39(void){
    uintptr_t orig=(uintptr_t)pages39,pa=mmu_virt2phys(orig);
    if(!pa || pa>0x40000000u-sizeof pages39 || (pa&8191))return -1;
    for(unsigned i=0;i<sizeof pages39;i+=4096)
        if(mmu_virt2phys(orig+i)!=pa+i || mmu_virt2phys(VA39+i)!=~(uintptr_t)0)return -2;
    arm_flush_cache(orig,sizeof pages39);arm_dcache_invalidate(orig,sizeof pages39);
    mmu_map(pa,VA39,sizeof pages39,MMU_ISHARE|MMU_ACCESS|MMU_ATTR_UNCACHED,0x60);
    for(unsigned i=0;i<sizeof pages39;i+=4096)if(mmu_virt2phys(VA39+i)!=pa+i)return -3;
    frf_dma_phys=pa;
    return 0;
}
static inline uint32_t dma39(uintptr_t a){return (uint32_t)(frf_dma_phys+(a-VA39));}
static void pump39(void){
    static uint64_t next;
    uint64_t t=now_ticks();
    if((int64_t)(t-next)>=0){next=t+tick_hz()/5000;psmac_audio_poll();}
}

/* Core 1 owns all xHCI state. Only core 3 touches the Mac input merger. */
extern void crt57_motion(void);
static unsigned early57,peak57;
struct packet39 { unsigned kind,tick; int dx,dy; unsigned b; uint8_t keys[8]; };
#define COUNT39 256u
static struct packet39 queue39[COUNT39];
static unsigned put39,get39,dropped39,reset39,keys39,mice39,active39;
static void push39(struct packet39 v){
    unsigned t=__atomic_load_n(&put39,__ATOMIC_RELAXED);
    if(__atomic_load_n(&reset39,__ATOMIC_ACQUIRE))return;
    if(t-__atomic_load_n(&get39,__ATOMIC_ACQUIRE)>=COUNT39){
        __atomic_add_fetch(&dropped39,1,__ATOMIC_RELAXED);
        __atomic_store_n(&reset39,1,__ATOMIC_RELEASE);
        return;
    }
    v.tick=(unsigned)now_ticks();
    queue39[t%COUNT39]=v;
    __atomic_store_n(&put39,t+1,__ATOMIC_RELEASE);
}
static void key39(const uint8_t *rep){
    struct packet39 v={.kind=1};
    for(unsigned j=0;j<8;j++)v.keys[j]=rep[j];
    push39(v);
}
static void mouse39(int x,int y,unsigned b){push39((struct packet39){.kind=2,.dx=x,.dy=y,.b=b});}
static void release39(unsigned kind){
    if(kind==1){uint8_t none[8]={0};key39(none);}
    if(kind==2)mouse39(0,0,0);
}
void usb39_input(void){
    unsigned g=__atomic_load_n(&get39,__ATOMIC_RELAXED);
    unsigned overflow=__atomic_load_n(&reset39,__ATOMIC_ACQUIRE);
    unsigned end=__atomic_load_n(&put39,__ATOMIC_ACQUIRE);
    if(g==end && !overflow)return;
    psmac_input_from(ALICE_SRC_USB,0);
    if(overflow){
        frf_native_usb_keyboard_force_release();
        __atomic_store_n(&get39,end,__ATOMIC_RELEASE);
        __atomic_store_n(&reset39,0,__ATOMIC_RELEASE);
        return;
    }
    for(unsigned i=0;i<16 && g!=end;i++,g++){
        struct packet39 v=queue39[g%COUNT39];
        if(v.kind==1){
            frf_native_usb_keyboard_boot_report(v.keys);
            if(!keys39++)kprintf("[USB39] first keyboard report delivered\n");
        }else{
            unsigned wait=(unsigned)now_ticks()-v.tick;
            if(wait>peak57)peak57=wait;
            aga_virtual_mouse_update(v.dx,v.dy,v.b);
            crt57_motion();
            if(!mice39++)kprintf("[USB39] first mouse report delivered\n");
        }
    }
    __atomic_store_n(&get39,g,__ATOMIC_RELEASE);
}
/* Called only by the existing service-core consumer. Keep keyboard,
 * motion and button transitions in arrival order. */
void usb57_early(void){
    if(__atomic_load_n(&put39,__ATOMIC_ACQUIRE)!=__atomic_load_n(&get39,__ATOMIC_RELAXED)){
        early57++;usb39_input();
    }
}
void usb39_report(void){
    static unsigned last;
    if(last==keys39+mice39)return;
    last=keys39+mice39;
    kprintf("[USB57] early=%u peak_queue_us=%u\n",early57,(unsigned)(((uint64_t)peak57*1000000u)/tick_hz()));
    kprintf("[USB39] delivered keyboard=%u mouse=%u overflows=%u\n",keys39,mice39,__atomic_load_n(&dropped39,__ATOMIC_RELAXED));
}


static void udelay(uint32_t us)
{
    uint64_t end = now_ticks() + tick_hz() * us / 1000000u;
    while ((int64_t)(now_ticks() - end) < 0) { pump39(); __asm__ volatile("yield"); }
}
static void mdelay(uint32_t ms) { udelay(ms * 1000u); }

/* ---- MMIO (little-endian devices) ------------------------------------------ */
static inline uint32_t rd32(uintptr_t a) { uint32_t v = *(volatile uint32_t *)a; __asm__ volatile("dmb oshld" ::: "memory"); return LE32(v); }
static inline void wr32(uintptr_t a, uint32_t v) { __asm__ volatile("dmb oshst" ::: "memory"); *(volatile uint32_t *)a = LE32(v); __asm__ volatile("dsb oshst" ::: "memory"); }
static inline uint16_t rd16(uintptr_t a) { uint16_t v = *(volatile uint16_t *)a; __asm__ volatile("dmb oshld" ::: "memory"); return __builtin_bswap16(v); }
static inline void wr64(uintptr_t a, uint64_t v) { wr32(a, (uint32_t)v); wr32(a + 4, (uint32_t)(v >> 32)); }

/* ==== PCIe root complex (BCM2711 brcmstb) ==================================== */
#define PCIE_RC_CFG_VENDOR_SPECIFIC_REG1   0x0188
#define PCIE_RC_CFG_PRIV1_ID_VAL3          0x043c
#define PCIE_RC_CFG_PRIV1_LINK_CAPABILITY  0x04dc
#define PCIE_MISC_MISC_CTRL                0x4008
#define PCIE_MEM_WIN0_LO                   0x400c
#define PCIE_MEM_WIN0_HI                   0x4010
#define PCIE_MISC_RC_BAR1_CONFIG_LO        0x402c
#define PCIE_MISC_RC_BAR2_CONFIG_LO        0x4034
#define PCIE_MISC_RC_BAR2_CONFIG_HI        0x4038
#define PCIE_MISC_RC_BAR3_CONFIG_LO        0x403c
#define PCIE_MISC_PCIE_STATUS              0x4068
#define PCIE_MISC_REVISION                 0x406c
#define PCIE_MEM_WIN0_BASE_LIMIT           0x4070
#define PCIE_MEM_WIN0_BASE_HI              0x4080
#define PCIE_MEM_WIN0_LIMIT_HI             0x4084
#define PCIE_MISC_HARD_PCIE_HARD_DEBUG     0x4204
#define PCIE_MSI_INTR2_CLR                 0x4508
#define PCIE_MSI_INTR2_MASK_SET            0x4510
#define PCIE_EXT_CFG_DATA                  0x8000
#define PCIE_EXT_CFG_INDEX                 0x9000
#define PCIE_RGR1_SW_INIT_1                0x9210

static uintptr_t rc;          /* RC registers, kernel virtual */
static uintptr_t mmio_virt;   /* outbound window, kernel virtual */
static uint32_t  mmio_pci;    /* ...its PCI bus address */
static uint64_t  mmio_cpu;    /* ...its CPU physical address */
static uint32_t  mmio_size;

static int link_up(void)
{
    uint32_t v = rd32(rc + PCIE_MISC_PCIE_STATUS);
    return (v & (1u << 5)) && (v & (1u << 4));      /* DL active, PHY link up */
}

static uintptr_t cfg_addr(int bus, int dev, int off)
{
    if (bus == 0) return rc + off;
    wr32(rc + PCIE_EXT_CFG_INDEX, ((uint32_t)bus << 20) | ((uint32_t)dev << 15));
    return rc + PCIE_EXT_CFG_DATA + off;
}
static uint32_t cfg_rd(int bus, int off)              { return rd32(cfg_addr(bus, 0, off)); }
static void     cfg_wr(int bus, int off, uint32_t v)  { wr32(cfg_addr(bus, 0, off), v); }

/* /scb child bus address -> kernel virtual (Emu68 rewrote /scb ranges to its
   0xF2xxxxxx mappings, start_rpi64.c map_peripheral_ranges) */
static uintptr_t scb_virt(uint32_t bus)
{
    of_node_t *e = dt_find_node("/scb");
    of_property_t *p = e ? dt_find_property(e, "ranges") : 0;
    if (!p) return 0;
    int ac = (int)dt_get_property_value_u32(e->on_parent, "#address-cells", 1, 0);
    int ab = (int)dt_get_property_value_u32(e, "#address-cells", 1, 1);
    int sb = (int)dt_get_property_value_u32(e, "#size-cells", 1, 1);
    int n = ab + ac + sb;
    uint32_t *r = p->op_value;
    for (int32_t len = (int32_t)p->op_length; len >= n * 4; len -= n * 4, r += n) {
        uint32_t b = r[ab - 1], c = r[ab + ac - 1], l = r[n - 1];   /* big-endian cells, read natively */
        if (b == c) continue;
        if (bus - b < l) return (uintptr_t)c + (bus - b);
    }
    return 0;
}

static of_node_t *pcie_node(void)
{
    of_node_t *al = dt_find_node("/aliases");
    of_property_t *ap = al ? dt_find_property(al, "pcie0") : 0;
    return (ap && ap->op_value) ? dt_find_node((char *)ap->op_value) : 0;
}

static int pcie_find(void)
{
    of_node_t *n = pcie_node();
    if (!n) { xlog("[FRF-XHCI] no pcie0 in the device tree - not a Pi 4/CM4?\n"); return -1; }
    of_property_t *reg = dt_find_property(n, "reg");
    of_property_t *pv  = dt_find_property(n, "emu68,pci-mmio-virt");
    of_property_t *rg  = dt_find_property(n, "ranges");
    if (!reg || !pv || !rg || reg->op_length<8 || pv->op_length!=4 || rg->op_length<28) { xlog("[FRF-XHCI] pcie0: reg/ranges/emu68,pci-mmio-virt missing\n"); return -1; }
    int ac = (int)dt_get_property_value_u32(n->on_parent, "#address-cells", 2, 0);
    uint32_t *r = reg->op_value;
    if(ac!=2)return -1;
    rc = scb_virt(r[ac - 1]);
    mmio_virt = ((uint32_t *)pv->op_value)[0];
#ifdef PSMAC
    rc = alice_periph_hi(rc); mmio_virt = alice_periph_hi(mmio_virt);   /* the mapping no Mac MMU switch unmaps */
#endif
    uint32_t *g = rg->op_value;               /* first range: <space pci_hi pci_lo> <cpu..> <size..> */
    int cpu_cells = (int)dt_get_property_value_u32(n->on_parent, "#address-cells", 2, 0);
    mmio_pci = g[2];
    mmio_cpu = cpu_cells >= 2 ? (((uint64_t)g[3] << 32) | g[4]) : g[3];
    mmio_size = 0x04000000u;                  /* Emu68 clamps the window to 64 MB */
    xlog("[FRF-XHCI] pcie0: RC regs virt %p, MMIO pci %08x cpu %08x%08x virt %08x\n",
            (void *)rc, mmio_pci, (uint32_t)(mmio_cpu >> 32), (uint32_t)mmio_cpu, (uint32_t)mmio_virt);
    if(rc<ALICE_PERI || rc>=ALICE_PERI+0x10000000ull || mmio_virt<ALICE_PERI || mmio_virt>=ALICE_PERI+0x10000000ull ||
       mmu_virt2phys(rc)!=0xfd500000u || mmu_virt2phys(mmio_virt)!=mmio_cpu)return -1;
    return 0;
}

static int pcie_bringup(void)
{
    uint32_t v;
    /* bridge + fundamental reset, then bridge out of reset, SerDes on */
    wr32(rc + PCIE_RGR1_SW_INIT_1, rd32(rc + PCIE_RGR1_SW_INIT_1) | 3u);
    udelay(100);
    wr32(rc + PCIE_RGR1_SW_INIT_1, rd32(rc + PCIE_RGR1_SW_INIT_1) & ~2u);
    wr32(rc + PCIE_MISC_HARD_PCIE_HARD_DEBUG, rd32(rc + PCIE_MISC_HARD_PCIE_HARD_DEBUG) & ~(1u << 27));
    udelay(100);
    /* SCB access, CFG read UR mode, 128-byte bursts, RCB modes */
    v = rd32(rc + PCIE_MISC_MISC_CTRL);
    v &= ~0x300000u;
    v |= (1u << 12) | (1u << 13) | (1u << 10) | (1u << 7);
    wr32(rc + PCIE_MISC_MISC_CTRL, v);
    /* inbound: PCI address == CPU address, 2 GB (RC_BAR2), SCB0 size to match */
    wr32(rc + PCIE_MISC_RC_BAR2_CONFIG_LO, 16u);     /* offset 0, size code 31-15 */
    wr32(rc + PCIE_MISC_RC_BAR2_CONFIG_HI, 0);
    v = rd32(rc + PCIE_MISC_MISC_CTRL);
    v = (v & ~0xf8000000u) | (16u << 27);
    wr32(rc + PCIE_MISC_MISC_CTRL, v);
    wr32(rc + PCIE_MISC_RC_BAR1_CONFIG_LO, rd32(rc + PCIE_MISC_RC_BAR1_CONFIG_LO) & ~0x1fu);
    wr32(rc + PCIE_MISC_RC_BAR3_CONFIG_LO, rd32(rc + PCIE_MISC_RC_BAR3_CONFIG_LO) & ~0x1fu);
    wr32(rc + PCIE_MSI_INTR2_MASK_SET, 0xffffffffu);
    wr32(rc + PCIE_MSI_INTR2_CLR, 0xffffffffu);
    /* PERST# off, 100 ms per the CEM spec, then up to 100 ms more for the link */
    wr32(rc + PCIE_RGR1_SW_INIT_1, rd32(rc + PCIE_RGR1_SW_INIT_1) & ~1u);
    mdelay(100);
    for (int i = 0; i < 20 && !link_up(); i++) mdelay(5);
    if (!link_up()) {
        xlog("[FRF-XHCI] FAIL: PCIe link down (status %08x)\n", rd32(rc + PCIE_MISC_PCIE_STATUS));
        return -1;
    }
    if (!(rd32(rc + PCIE_MISC_PCIE_STATUS) & (1u << 7))) {
        xlog("[FRF-XHCI] FAIL: PCIe controller is in endpoint mode\n");
        return -1;
    }
    /* outbound window 0: CPU mmio_cpu -> PCI mmio_pci */
    wr32(rc + PCIE_MEM_WIN0_LO, mmio_pci);
    wr32(rc + PCIE_MEM_WIN0_HI, 0);
    uint32_t base_mb = (uint32_t)(mmio_cpu >> 20), limit_mb = (uint32_t)((mmio_cpu + mmio_size - 1) >> 20);
    v = rd32(rc + PCIE_MEM_WIN0_BASE_LIMIT);
    v = (v & ~0xfff0u) | ((base_mb << 4) & 0xfff0u);
    v = (v & ~0xfff00000u) | ((limit_mb << 20) & 0xfff00000u);
    wr32(rc + PCIE_MEM_WIN0_BASE_LIMIT, v);
    wr32(rc + PCIE_MEM_WIN0_BASE_HI,  (rd32(rc + PCIE_MEM_WIN0_BASE_HI)  & ~0xffu) | ((base_mb  >> 12) & 0xffu));
    wr32(rc + PCIE_MEM_WIN0_LIMIT_HI, (rd32(rc + PCIE_MEM_WIN0_LIMIT_HI) & ~0xffu) | ((limit_mb >> 12) & 0xffu));
    /* show the RC as a PCI-PCI bridge, BAR2 little-endian, no ASPM */
    wr32(rc + PCIE_RC_CFG_PRIV1_ID_VAL3, (rd32(rc + PCIE_RC_CFG_PRIV1_ID_VAL3) & ~0xffffffu) | 0x060400u);
    wr32(rc + PCIE_RC_CFG_VENDOR_SPECIFIC_REG1, rd32(rc + PCIE_RC_CFG_VENDOR_SPECIFIC_REG1) & ~0xcu);
    wr32(rc + PCIE_RC_CFG_PRIV1_LINK_CAPABILITY, rd32(rc + PCIE_RC_CFG_PRIV1_LINK_CAPABILITY) & ~0xc00u);
    xlog("[FRF-XHCI] PCIe link up (RC rev %04x, lnksta %04x)\n",
            rd32(rc + PCIE_MISC_REVISION) & 0xffffu, rd16(rc + 0x00ac + 0x12));
    return 0;
}

/* bus 0 = the RC bridge, bus 1 device 0 = the VL805 */
static int pcie_enumerate(void)
{
    cfg_wr(0, 0x18, (1u << 16) | (1u << 8) | 0u);                 /* primary 0, secondary 1, subordinate 1 */
    uint32_t mb = (mmio_pci >> 16) & 0xfff0u;
    cfg_wr(0, 0x20, (mb << 16) | mb);                              /* memory window: first MB of the outbound */
    cfg_wr(0, 0x24, 0x0000fff0u);                                  /* no prefetchable window */
    cfg_wr(0, 0x04, cfg_rd(0, 0x04) | 0x6u);                       /* memory + bus master */
    uint32_t id = cfg_rd(1, 0x00);
    xlog("[FRF-XHCI] bus 1 device 0: %04x:%04x class %06x\n", id & 0xffff, id >> 16, cfg_rd(1, 0x08) >> 8);
    if (id!=0x34831106u || (cfg_rd(1,0x08)>>8)!=0x0c0330u) { xlog("[FRF-XHCI] FAIL: no device behind the PCIe bridge\n"); return -1; }
    uint32_t bar = cfg_rd(1, 0x10);
    cfg_wr(1, 0x10, mmio_pci);
    if ((bar & 6u) == 4u) cfg_wr(1, 0x14, 0);                      /* 64-bit BAR: upper half 0 */
    cfg_wr(1, 0x04, (cfg_rd(1, 0x04) & ~0x400u) | 0x6u);           /* memory + bus master, INTx on (unused) */
    xlog("[FRF-XHCI] VL805 BAR0 = %08x (was %08x), fw %08x\n", cfg_rd(1, 0x10), bar, cfg_rd(1, 0x50));
    return 0;
}

/* ---- VideoCore mailbox: reload the VL805's firmware after the PCIe reset --- */
/* Use the Aurora68 high mapping and the same lock as audio and Wi-Fi.
   This is a volatile firmware notification, never an EEPROM write. */
static int vl805_reload(volatile uint32_t *req){
    uintptr_t base=ALICE_PERI+0xb880u;
    uint32_t msg=dma39((uintptr_t)req)|0xc0000008u;
    req[0]=LE32(28);req[1]=0;req[2]=LE32(0x30058u);
    req[3]=LE32(4);req[4]=LE32(4);req[5]=LE32(0x00100000u);req[6]=0;
    __asm__ volatile("dsb sy" ::: "memory");
    uint64_t start=now_ticks(),limit=tick_hz()/2;
    while(!spinlock_try_acquire(&vc_mbox_lock)){
        if(now_ticks()-start>=limit)return -1;
    }
    int result=-2;
    while(rd32(base+0x38)&0x80000000u)if(now_ticks()-start>=limit)goto out;
    wr32(base+0x20,msg);
    while(now_ticks()-start<limit){
        if(!(rd32(base+0x18)&0x40000000u) && rd32(base)==msg){
            result=LE32(req[1])==0x80000000u && (LE32(req[4])&0x80000000u)?0:-3;
            break;
        }
    }
out:
    spinlock_release(&vc_mbox_lock);
    return result;
}


/* ==== xHCI ====================================================================== */
#define NTRB_CMD   64
#define NTRB_EVT   256
#define NTRB_XFER  64
#define MAX_SLOTS  32
#define MAX_HID    3

/* pool layout (offsets in the 2 MB pool) */
#define P_DCBAA    0x000000u    /* 256 * 8 */
#define P_ERST     0x000800u
#define P_MBOX     0x000900u
#define P_SPARR    0x001000u    /* scratchpad pointer array */
#define P_CMD      0x002000u
#define P_EVT      0x004000u    /* 256 TRBs = 4 KB */
#define P_SPPAGES  0x010000u    /* scratchpad pages, up to 0x40000 */
#define P_SLOTS    0x040000u    /* VL805 overfetch: put every ring in a zeroed, aligned
                                      8 KiB area. Keep the ERST in a single 4 KiB page.
                                      See rondoval/emu68-xhci-driver xhci-ring.c. */
#define SLOT39 0xc000
_Static_assert(P_SLOTS+(MAX_SLOTS+1)*SLOT39<=sizeof pages39,"xHCI slots");
_Static_assert(0x6000+MAX_HID*0x2000<=SLOT39,"HID rings");
_Static_assert((P_ERST&4095)+16<=4096,"ERST boundary");
_Static_assert(NTRB_XFER*16<=4096 && NTRB_CMD*16<=4096 && NTRB_EVT*16<=4096,"TRB page");

struct ring { volatile uint32_t *t; uint32_t phys; int n, enq, cyc; };

#include "hid39.h"            /* a mouse's report layout, for its wheel */

struct hid_ep {
    int dci, kind, mps, ival;    /* kind: 1 keyboard, 2 mouse */
    int rp;                      /* mouse in report protocol: hm says where its fields are */
    struct hid_mouse hm;
    struct ring r;
    volatile uint8_t *buf;
    int dead;
};

/* Port recovery before a device is claimed. Never replay a storage I/O.
   One initial attempt and at most two retries, with no spin between them. */
struct retry76 { uint64_t due; unsigned failures; };
static struct retry76 root76[256];
static int eligible76(const struct retry76 *r,uint64_t t){
    return !r->failures || (r->failures<3 && (int64_t)(t-r->due)>=0);
}
static void outcome76(struct retry76 *r,int ok,int hub,int port){
    if(ok){
        if(r->failures)xlog("[USB76] hub %d port %d recovered after %u failures\n",hub,port,r->failures);
        *r=(struct retry76){0};
    }else if(r->failures<3){
        unsigned attempt=++r->failures;
        r->due=now_ticks()+tick_hz()/(attempt==1?4:1);
        xlog("[USB76] hub %d port %d failure %u of 3\n",hub,port,attempt);
    }
}
struct dev {
    int used, port, speed, mps0, nhid;
    int pt;                                /* handed to Neptune (frf_xhci_pt.c) */
    int numcfg;                            /* bNumConfigurations */
    uint32_t route;
    int tt_slot, tt_port;
    int is_hub, nports;
    int child[16];                         /* hub: slot on each port */
    struct retry76 retry[16];
    volatile uint32_t *in, *out;          /* input / output device contexts */
    struct ring ep0;
    volatile uint8_t *ctl;                 /* 512-byte control buffer */
    struct hid_ep hid[MAX_HID];
};

static uintptr_t xb, op, rt, db;    /* capability, operational, runtime, doorbell bases */
static uintptr_t pool;
static int ctx_sz, max_slots, max_ports;
static uint8_t port_usb3[256];       /* from the supported-protocol capabilities */
static int port_slot[256];
static struct dev devs[MAX_SLOTS + 1];
static struct ring cmd;
static volatile uint32_t *evt;
static int evt_deq, evt_ccs = 1;
static unsigned n_kbd, n_mouse;

static void ring_init(struct ring *r, uintptr_t mem, int n)
{
    r->t = (volatile uint32_t *)mem; r->phys = dma39(mem); r->n = n; r->enq = 0; r->cyc = 1;
    for (int i = 0; i < n * 4; i++) r->t[i] = 0;
    volatile uint32_t *l = r->t + (n - 1) * 4;     /* link back to the start, toggle cycle */
    l[0] = LE32(r->phys); l[1] = 0; l[2] = 0; l[3] = LE32((6u << 10) | 2u);
}
static uint32_t ring_put(struct ring *r, uint32_t p0, uint32_t p1, uint32_t st, uint32_t ctl)
{
    volatile uint32_t *t = r->t + r->enq * 4;
    uint32_t at = r->phys + r->enq * 16;
    t[0] = LE32(p0); t[1] = LE32(p1); t[2] = LE32(st);
    __asm__ volatile("dmb oshst" ::: "memory");
    t[3] = LE32(ctl | (uint32_t)r->cyc);
    if (++r->enq == r->n - 1) {
        volatile uint32_t *l = r->t + (r->n - 1) * 4;
        __asm__ volatile("dmb oshst" ::: "memory");
        l[3] = LE32((6u << 10) | 2u | (uint32_t)r->cyc);
        r->cyc ^= 1; r->enq = 0;
    }
    __asm__ volatile("dsb oshst" ::: "memory");
    return at;
}
static inline void ring_db(int slot, int target) { wr32(db + 4u * (uint32_t)slot, (uint32_t)target); }

/* ---- events -------------------------------------------------------------------- */
struct evt { uint32_t p0, p1, st, ctl; };
static int evt_get(struct evt *e)
{
    volatile uint32_t *t = evt + evt_deq * 4;
    uint32_t c = LE32(t[3]);
    if ((c & 1u) != (uint32_t)evt_ccs) return 0;
    __asm__ volatile("dmb oshld" ::: "memory");
    e->p0 = LE32(t[0]); e->p1 = LE32(t[1]); e->st = LE32(t[2]); e->ctl = c;
    if (++evt_deq == NTRB_EVT) { evt_deq = 0; evt_ccs ^= 1; }
    wr64(rt + 0x38, (uint64_t)(dma39((uintptr_t)evt) + evt_deq * 16) | 8u);   /* ERDP, EHB cleared */
    return 1;
}

static void on_transfer(const struct evt *e);
static volatile uint8_t port_pending[256];

/* Wait for a command completion / a transfer on (slot, dci); everything else
   met on the way is handled as it comes. */
static int wait_event(int want_type, uint32_t want_ptr, int slot, int dci, struct evt *out, uint32_t ms)
{
    uint64_t end = now_ticks() + tick_hz() * ms / 1000u;
    struct evt e;
    while ((int64_t)(now_ticks() - end) < 0) {
        pump39(); if (!evt_get(&e)) { __asm__ volatile("yield"); continue; }
        int type = (int)((e.ctl >> 10) & 63u);
        if (type == want_type) {
            if (type == 33 && e.p0 == want_ptr) { *out = e; return (int)(e.st >> 24); }
            if (type == 32 && (int)(e.ctl >> 24) == slot && (int)((e.ctl >> 16) & 31u) == dci) { *out = e; return (int)(e.st >> 24); }
        }
        if (type == 32) on_transfer(&e);
        else if (type == 34 && (e.p0 >> 24) < 256) port_pending[e.p0 >> 24] = 1;   /* the main loop's */
    }
    return -1;
}

#ifdef D23_SIM
/* Simulated completions and descriptors. No PCIe, device or mailbox access. */
static uint32_t bells39[64];
volatile uint8_t sim39[16] __attribute__((aligned(64)));
static unsigned connected39=7,short76=1;
static int reply39(int slot,uint8_t rt_,uint8_t rq,uint16_t val,uint16_t idx,uint16_t len){
    struct dev *d=&devs[slot];
    unsigned route=d->route;
    uint8_t device[]={18,1,0,2,route?0:9,0,0,route?8:64,0x34,0x12,route,0,0,1,0,0,0,1};
    uint8_t config[]={9,2,25,0,1,1,0,0x80,25,9,4,0,0,1,route==3?8:3,1,route,0,7,5,129,3,8,0,10};
    uint8_t msc[]={9,2,32,0,1,1,0,128,25,9,4,0,0,2,8,6,80,0,7,5,129,2,64,0,0,7,5,2,2,64,0,0};
    uint8_t hub[]={9,0x29,4,0,0,5,0,0,0};
    uint8_t status[]={3,3,16,0};
    if(!len)return 0;
    if(route==3 && rq==6 && val==0x100 && len==18 && short76){short76--;return 8;}
    const uint8_t *s=0;unsigned n=0;
    if(rt_==0xa3 && !rq && idx>=1 && idx<=4){
        if(!(connected39&(1u<<(idx-1))))status[0]=0;
        if(idx==3)status[1]=1;
        s=status;n=4;
    }else if(rq==6 && val==0x100){s=device;n=sizeof device;}
    else if(rq==6 && val==0x200){s=route==3?msc:config;n=route==3?sizeof msc:sizeof config;}
    else if(rq==6 && val==0x2900){s=hub;n=sizeof hub;}
    else return -1;
    if(n>len)n=len;
    for(unsigned i=0;i<n;i++)d->ctl[i]=s[i];
    return (int)n;
}
#endif


static int command(uint32_t p0, uint32_t p1, uint32_t ctl, int *slot_out)
{
#ifdef D23_SIM
    if(slot_out){
        int i=1;while(i<=MAX_SLOTS && devs[i].used)i++;
        *slot_out=i;
    }
    return 1;
#endif
    uint32_t at = ring_put(&cmd, p0, p1, 0, ctl);
    ring_db(0, 0);
    struct evt e = { 0, 0, 0, 0 };
    int cc = wait_event(33, at, 0, 0, &e, 2000);
    if (slot_out) *slot_out = (int)(e.ctl >> 24);
    return cc;
}

/* ---- contexts ------------------------------------------------------------------ */
static inline volatile uint32_t *ictx(struct dev *d, int idx) { return d->in + idx * (ctx_sz / 4); }   /* 0 control, 1 slot, 2.. EPs */
static void ctx_clear(volatile uint32_t *c, int bytes) { for (int i = 0; i < bytes / 4; i++) c[i] = 0; }

static int control(int slot, uint8_t rt_, uint8_t rq, uint16_t val, uint16_t idx, uint16_t len)
{
    struct dev *d = &devs[slot];
    if(len>512)return -1;
#ifdef D23_SIM
    return reply39(slot,rt_,rq,val,idx,len);
#endif
    int in = (rt_ & 0x80) != 0;
    uint32_t trt = len ? (in ? 3u : 2u) : 0u;
    ring_put(&d->ep0, (uint32_t)rt_ | ((uint32_t)rq << 8) | ((uint32_t)val << 16), (uint32_t)idx | ((uint32_t)len << 16),
             8, (2u << 10) | (1u << 6) | (trt << 16));
    if (len) ring_put(&d->ep0, dma39((uintptr_t)d->ctl), 0, len, (3u << 10) | (in ? 1u << 16 : 0));
    ring_put(&d->ep0, 0, 0, 0, (4u << 10) | (1u << 5) | ((len && in) ? 0 : 1u << 16));
    ring_db(slot, 1);
    struct evt e = { 0, 0, 0, 0 };
    int cc = wait_event(32, 0, slot, 1, &e, 1000);
    return (cc == 1 || cc == 13) ? (int)(len - (e.st & 0xffffffu)) : -(cc < 0 ? 999 : cc);
}

static int ep_interval(int speed, int binterval)
{
    if (speed == 1 || speed == 2) {           /* FS/LS: frames -> 2^n * 125 us */
        int n = 3; while (n < 10 && (1 << (n + 1)) <= binterval * 8) n++;
        return n;
    }
    if (binterval < 1) binterval = 1;
    if (binterval > 16) binterval = 16;
    return binterval - 1;
}



/* ---- devices: root ports and the hub behind them --------------------------
   On a Pi 4 every USB 2 device - keyboards and mice included - sits behind
   the VL805's built-in hub (2109:3431) on root port 1; only SuperSpeed
   devices reach the root ports directly. So a hub is followed one level
   deep: its ports are powered, polled every 50 ms with GET_STATUS, reset
   when something connects, and the device is addressed through the hub's
   transaction translator. Hubs behind hubs are not followed. */

#include "bot41.h"
static void forget_slot(int s);
static void hub_forget_children(struct dev *h)
{
    for (int p = 1; p <= h->nports && p < 16; p++)
        if (h->child[p]) { int c = h->child[p]; h->child[p] = 0; forget_slot(c); }
}
static void forget_slot(int s)
{
    if (s <= 0 || s > MAX_SLOTS || !devs[s].used) return;
    struct dev *d = &devs[s];
    if (d->is_hub) hub_forget_children(d);
    if(disks41[s].ep[0]){
        detach41(s);disks41[s].ep[0]=disks41[s].ep[1]=0;W41(claimed,R41(claimed)-1);
    }
    int had_kbd = 0,had_mouse = 0;
    for (int i = 0; i < d->nhid; i++) {
        if (d->hid[i].kind == 1) { had_kbd = 1; if (n_kbd) n_kbd--; }
        if (d->hid[i].kind == 2 && n_mouse){n_mouse--;had_mouse=1;}
    }
    if (had_kbd) release39(1);
    if (had_mouse) release39(2);
    
    d->used = 0; d->nhid = 0; d->is_hub = 0;
    (void)command(0, 0, (10u << 10) | ((uint32_t)s << 24), 0);     /* Disable Slot */
    xlog("[FRF-XHCI] slot %d: device gone\n", s);
    frf_post_usb_devices(n_kbd, n_mouse, 0, 0);
}

static int port_reset(int port, uint32_t *psc)
{
    uintptr_t pr = op + 0x400u + 0x10u * (uint32_t)(port - 1);
    uint32_t v = rd32(pr);
    const uint32_t keep = (1u << 9) | (3u << 14) | (7u << 25);   /* PP, PIC, wake bits */
    if (!(v & 1u)) return -1;
    if (!port_usb3[port] || !(v & 2u)) {
        wr32(pr, (v & keep) | (1u << 4));                        /* PR */
        for (int i = 0; i < 100 && !(rd32(pr) & (1u << 21)); i++) mdelay(1);
        mdelay(10);
    } else {
        mdelay(20);                                              /* SuperSpeed trains by itself */
    }
    v = rd32(pr);
    wr32(pr, (v & keep) | (v & (0x7fu << 17)));                  /* clear the change bits */
    *psc = rd32(pr);
    return (*psc & 2u) ? 0 : -2;
}

static void hub_setup(int slot);

/* Address and configure one device. root: its root port; route: the hub port
   path; tt_slot/tt_port: the high-speed hub whose TT a LS/FS device uses. */

static int enumerate(int root, uint32_t route, int speed, int tt_slot, int tt_port, const char *where)
{
    int slot = 0;
    int cc = command(0, 0, 9u << 10, &slot);                      /* Enable Slot */
    if (cc != 1 || slot <= 0 || slot > MAX_SLOTS) { xlog("[FRF-XHCI] %s: Enable Slot failed (cc %d slot %d)\n", where, cc, slot); return 0; }
    struct dev *d = &devs[slot];
    uintptr_t area = pool + P_SLOTS + (uint32_t)slot * SLOT39;
    for (int i = 0; i < SLOT39 / 4; i++) ((volatile uint32_t *)area)[i] = 0;
    for (unsigned i = 0; i < sizeof *d; i++) ((uint8_t *)d)[i] = 0;
    d->used = 1; d->port = root; d->speed = speed; d->route = route;
    d->tt_slot = tt_slot; d->tt_port = tt_port;
    d->out = (volatile uint32_t *)area;
    d->in  = (volatile uint32_t *)(area + 0x800);
    ring_init(&d->ep0, area + 0x4000, NTRB_XFER);       /* after the input context (up to 33 x 64 bytes) */
    d->ctl = (volatile uint8_t *)(area + 0x2000);
    d->mps0 = speed == 4 ? 512 : speed == 2 ? 8 : 64;
    ((volatile uint64_t *)(pool + P_DCBAA))[slot] = __builtin_bswap64((uint64_t)dma39((uintptr_t)d->out));

    /* Address Device: slot context + EP0 */
    ctx_clear(d->in, 0x800);
    ictx(d, 0)[1] = LE32(3u);                                     /* add slot + EP0 */
    ictx(d, 1)[0] = LE32((1u << 27) | ((uint32_t)speed << 20) | (route & 0xfffffu));
    ictx(d, 1)[1] = LE32((uint32_t)root << 16);
    if (tt_slot) ictx(d, 1)[2] = LE32((uint32_t)tt_slot | ((uint32_t)tt_port << 8));
    volatile uint32_t *e0 = ictx(d, 2);
    e0[1] = LE32((3u << 1) | (4u << 3) | ((uint32_t)d->mps0 << 16));   /* CErr 3, control */
    e0[2] = LE32(d->ep0.phys | 1u);
    e0[4] = LE32(8u);
    cc = command(dma39((uintptr_t)d->in), 0, (11u << 10) | ((uint32_t)slot << 24), 0);
    if (cc != 1) { xlog("[FRF-XHCI] %s: Address Device failed (cc %d)\n", where, cc); forget_slot(slot); return 0; }
    mdelay(2);

    /* device descriptor: 8 bytes first, fix EP0's packet size if needed */
    int n = control(slot, 0x80, 6, 0x0100, 0, 8);
    if (n < 8 || d->ctl[0]!=18 || d->ctl[1]!=1) { xlog("[FRF-XHCI] %s: no device descriptor (%d)\n", where, n); forget_slot(slot); return 0; }
    int mps = speed == 4 ? 512 : d->ctl[7];
    if (mps && mps != d->mps0) {
        d->mps0 = mps;
        ctx_clear(d->in, 0x800);
        ictx(d, 0)[1] = LE32(2u);                                 /* evaluate EP0 */
        ictx(d, 2)[1] = LE32((3u << 1) | (4u << 3) | ((uint32_t)mps << 16));
        (void)command(dma39((uintptr_t)d->in), 0, (13u << 10) | ((uint32_t)slot << 24), 0);
    }
    n = control(slot, 0x80, 6, 0x0100, 0, 18);
    if(n<18 || d->ctl[0]!=18 || d->ctl[1]!=1){forget_slot(slot);return 0;}
    uint16_t vid = (uint16_t)(d->ctl[8] | (d->ctl[9] << 8)), pid = (uint16_t)(d->ctl[10] | (d->ctl[11] << 8));
    uint8_t dclass = d->ctl[4];
    d->numcfg = n >= 18 && d->ctl[17] ? d->ctl[17] : 1;        /* before the config descriptor reuses ctl */
    static const char *const sp[] = { "?", "full", "low", "high", "super", "super+" };
    xlog("[FRF-XHCI] %s: %04x:%04x, %s speed, class %02x, slot %d\n", where, vid, pid, sp[speed < 6 ? speed : 0], dclass, slot);

    /* configuration descriptor */
    n = control(slot, 0x80, 6, 0x0200, 0, 9);
    if (n < 9 || d->ctl[0]!=9 || d->ctl[1]!=2) { xlog("[FRF-XHCI] %s: no configuration descriptor\n", where); forget_slot(slot);return 0; }
    int total = d->ctl[2] | (d->ctl[3] << 8);
    if(total<9){forget_slot(slot);return 0;}
    if (total > 512) total = 512;
    n = control(slot, 0x80, 6, 0x0200, 0, (uint16_t)total);
    if(n<total || d->ctl[0]!=9 || d->ctl[1]!=2){forget_slot(slot);return 0;}
    uint8_t cfgval = d->ctl[5];
    uint8_t desc[512];
    for (int i = 0; i < n; i++) desc[i] = d->ctl[i];

    if (dclass == 9) {                                            /* a hub */
        if (route || speed!=3) { xlog("[FRF-XHCI] %s: a hub behind a hub - not followed\n", where); return slot; }
        if (control(slot, 0x00, 9, cfgval, 0, 0) < 0) { xlog("[FRF-XHCI] %s: hub SET_CONFIGURATION failed\n", where); d->nhid=0;forget_slot(slot);return 0; }
        hub_setup(slot);
        if(!d->is_hub){forget_slot(slot);return 0;}
        return slot;
    }
    

    int cur_if = -1, cur_kind = 0, max_dci = 1, cur_rdlen = 0;
    int ifnum[MAX_HID], rdlen[MAX_HID];
    for (int i = 0; i + 2 <= n && desc[i] >= 2; i += desc[i]) {
        if (desc[i + 1] == 4 && i + 9 <= n) {                    /* interface */
            cur_if = desc[i + 2];
            cur_kind = (desc[i + 5] == 3 && desc[i + 6] == 1) ? (desc[i + 7] == 1 ? 1 : desc[i + 7] == 2 ? 2 : 0) : 0;
            cur_rdlen = 0;
            if (desc[i+5]!=8 && (desc[i + 5] != 3 || desc[i + 6] != 1))
                xlog("[FRF-XHCI] %s: interface %d class %02x/%02x/%02x - left alone\n", where, cur_if, desc[i + 5], desc[i + 6], desc[i + 7]);
        } else if (desc[i + 1] == 0x21 && i + 9 <= n && desc[i + 6] == 0x22) {          /* HID: report descriptor length */
            cur_rdlen = desc[i + 7] | (desc[i + 8] << 8);
        } else if (desc[i + 1] == 5 && i + 7 <= n && cur_kind && d->nhid < MAX_HID) {   /* endpoint */
            uint8_t ea = desc[i + 2], at = desc[i + 3];
            if ((ea & 0x80) && (ea&15) && (at & 3) == 3 && desc[i+6]) {
                struct hid_ep *h = &d->hid[d->nhid];
                h->kind = cur_kind;
                h->dci = 2 * (ea & 15) + 1;
                h->mps = (desc[i + 4] | (desc[i + 5] << 8)) & 0x7ff;
                if (h->mps > 64 || h->mps < (cur_kind==1?8:3)) continue;
                h->dead = 0;
                h->rp = 0;
                rdlen[d->nhid] = cur_rdlen;
                ring_init(&h->r, area + 0x6000 + (uint32_t)d->nhid * 0x2000, NTRB_XFER);
                h->buf = (volatile uint8_t *)(area + 0x3000 + (uint32_t)d->nhid * 0x100);
                h->ival = ep_interval(speed, desc[i + 6]);
                ifnum[d->nhid] = cur_if;
                if (h->dci > max_dci) max_dci = h->dci;
                d->nhid++;
                cur_kind = 0;
            }
        }
    }
    if (!d->nhid) {
        extern int admission41(void);
        if(admission41())setup41(slot,area,desc,n,vid,pid);
        return slot;
    }
    if (control(slot, 0x00, 9, cfgval, 0, 0) < 0) { xlog("[FRF-XHCI] %s: SET_CONFIGURATION failed\n", where); d->nhid=0;forget_slot(slot);return 0; }
    for (int k = 0; k < d->nhid; k++) {
        struct hid_ep *h = &d->hid[k];
        /* a mouse with a wheel: report protocol, laid out as its report descriptor says. Any
           other mouse, or one whose descriptor cannot be read or understood, and every
           keyboard: boot protocol (buttons, X, Y) as before */
        if (h->kind == 2 && rdlen[k] > 0 && rdlen[k] <= 512) {
            int got = control(slot, 0x81, 6, 0x2200, (uint16_t)ifnum[k], (uint16_t)rdlen[k]);
            if (got > 0) {
                uint8_t rd[512];
                for (int i = 0; i < got; i++) rd[i] = d->ctl[i];
                if (hid_mouse_parse(rd, got, &h->hm) && (h->hm.wheel.size || h->hm.pan.size)
                    && control(slot, 0x21, 0x0b, 1, (uint16_t)ifnum[k], 0) >= 0)          /* SET_PROTOCOL report */
                    h->rp = 1;
            }
        }
        if (!h->rp)
            (void)control(slot, 0x21, 0x0b, 0, (uint16_t)ifnum[k], 0);     /* SET_PROTOCOL boot */
        (void)control(slot, 0x21, 0x0a, 0, (uint16_t)ifnum[k], 0);     /* SET_IDLE 0 (stall is fine) */
    }

    /* Configure Endpoint: the interrupt IN endpoints */
    ctx_clear(d->in, 0x800);
    uint32_t add = 1u;
    for (int k = 0; k < d->nhid; k++) {
        struct hid_ep *h = &d->hid[k];
        add |= 1u << h->dci;
        volatile uint32_t *ep = ictx(d, h->dci + 1);
        ep[0] = LE32((uint32_t)h->ival << 16);
        ep[1] = LE32((3u << 1) | (7u << 3) | ((uint32_t)h->mps << 16));   /* CErr 3, interrupt IN */
        ep[2] = LE32(h->r.phys | 1u);
        ep[4] = LE32(((uint32_t)h->mps << 16) | (uint32_t)h->mps);       /* max ESIT payload, average TRB length */
    }
    ictx(d, 0)[1] = LE32(add);
    ictx(d, 1)[0] = LE32(((uint32_t)max_dci << 27) | ((uint32_t)speed << 20) | (route & 0xfffffu));
    ictx(d, 1)[1] = LE32((uint32_t)root << 16);
    if (tt_slot) ictx(d, 1)[2] = LE32((uint32_t)tt_slot | ((uint32_t)tt_port << 8));
    cc = command(dma39((uintptr_t)d->in), 0, (12u << 10) | ((uint32_t)slot << 24), 0);
    if (cc != 1) { xlog("[FRF-XHCI] %s: Configure Endpoint failed (cc %d)\n", where, cc); d->nhid = 0; forget_slot(slot);return 0; }

    for (int k = 0; k < d->nhid; k++) {
        struct hid_ep *h = &d->hid[k];
        ring_put(&h->r, dma39((uintptr_t)h->buf), 0, (uint32_t)h->mps, (1u << 10) | (1u << 5) | (1u << 2));   /* Normal, IOC, ISP */
        ring_db(slot, h->dci);
        if (h->kind == 1) n_kbd++; else n_mouse++;
        xlog("[FRF-XHCI] %s: %s ready (endpoint %d, %d bytes) -> Mac %s%s\n", where,
                h->kind == 1 ? "keyboard" : "mouse", (h->dci - 1) / 2, h->mps, h->kind == 1 ? "keyboard" : "mouse port",
                h->rp ? (h->hm.pan.size ? ", report protocol" : ", report protocol") : "");
    }
    frf_post_usb_devices(n_kbd, n_mouse, 0, 0);
    return slot;
}

/* ---- the hub ---------------------------------------------------------------- */
static void hub_setup(int slot)
{
    struct dev *h = &devs[slot];
    int n = control(slot, 0xa0, 6, 0x2900, 0, 9);                 /* hub descriptor */
    if (n < 7) { xlog("[FRF-XHCI] hub slot %d: no hub descriptor\n", slot); return; }
    h->nports = h->ctl[2] > 15 ? 15 : h->ctl[2];
    uint16_t chr = (uint16_t)(h->ctl[3] | (h->ctl[4] << 8));
    int pgood = h->ctl[5] * 2;
    int ttt = (chr >> 5) & 3;
    /* tell the xHC this slot is a hub: Configure Endpoint with only the slot context */
    ctx_clear(h->in, 0x800);
    ictx(h, 0)[1] = LE32(1u);
    ictx(h, 1)[0] = LE32((1u << 27) | (1u << 26) | ((uint32_t)h->speed << 20) | (h->route & 0xfffffu));
    ictx(h, 1)[1] = LE32(((uint32_t)h->nports << 24) | ((uint32_t)h->port << 16));
    ictx(h, 1)[2] = LE32((uint32_t)ttt << 16);
    /* as Linux's xhci_update_hub_device on an xHCI 1.0: Evaluate Context,
       Configure Endpoint if that is refused */
    int cc = command(dma39((uintptr_t)h->in), 0, (13u << 10) | ((uint32_t)slot << 24), 0);
    if (cc != 1) cc = command(dma39((uintptr_t)h->in), 0, (12u << 10) | ((uint32_t)slot << 24), 0);
    if (cc != 1) {xlog("[FRF-XHCI] hub slot %d: hub context not taken (cc %d)\n", slot, cc);h->nports=0;return;}
    for (int p = 1; p <= h->nports; p++)
        (void)control(slot, 0x23, 3, 8, (uint16_t)p, 0);         /* SET_FEATURE PORT_POWER */
    mdelay(pgood > 100 ? pgood : 100);
    h->is_hub = 1;
    xlog("[FRF-XHCI] hub slot %d: %d ports powered - following them\n", slot, h->nports);
}

static void hub_poll(int slot)
{
    struct dev *h = &devs[slot];
    for (int p = 1; p <= h->nports; p++) {
        if (control(slot, 0xa3, 0, 0, (uint16_t)p, 4) < 4) continue;   /* GET_STATUS port */
        uint16_t st = (uint16_t)(h->ctl[0] | (h->ctl[1] << 8)), ch = (uint16_t)(h->ctl[2] | (h->ctl[3] << 8));
        if (ch & 1u) (void)control(slot, 0x23, 1, 16, (uint16_t)p, 0);   /* clear C_PORT_CONNECTION */
        if (ch & 2u) (void)control(slot, 0x23, 1, 17, (uint16_t)p, 0);   /* clear C_PORT_ENABLE */
        if (ch & 8u) (void)control(slot, 0x23, 1, 19, (uint16_t)p, 0);   /* clear C_PORT_OVER_CURRENT */
        int connected = st & 1u;
        struct retry76 *retry=&h->retry[p];
        if(!connected)*retry=(struct retry76){0};
        if (!connected && h->child[p]) {
            int c = h->child[p]; h->child[p] = 0;
            xlog("[FRF-XHCI] hub %d port %d: unplugged\n", slot, p);
            forget_slot(c);
        } else if (connected && !h->child[p] && eligible76(retry,now_ticks())) {
            mdelay(100);                                          /* debounce */
            (void)control(slot, 0x23, 3, 4, (uint16_t)p, 0);     /* SET_FEATURE PORT_RESET */
            int ok = 0;
            for (int i = 0; i < 50; i++) {
                mdelay(5);
                if (control(slot, 0xa3, 0, 0, (uint16_t)p, 4) < 4) continue;
                if (h->ctl[2] & 0x10u) { ok = 1; break; }        /* C_PORT_RESET */
            }
            st = (uint16_t)(h->ctl[0] | (h->ctl[1] << 8));
            (void)control(slot, 0x23, 1, 20, (uint16_t)p, 0);    /* clear C_PORT_RESET */
            mdelay(10);
            if (!ok || !(st & 2u)) { xlog("[FRF-XHCI] hub %d port %d: reset failed (status %04x)\n", slot, p, st); outcome76(retry,0,slot,p);continue; }
            int speed = (st & 0x200u) ? 2 : (st & 0x400u) ? 3 : 1;   /* LS / HS / FS */
            char where[24];
            where[0] = 0;
            {   /* "hub N port M" */
                const char *a = "hub "; int k = 0;
                while (*a) where[k++] = *a++;
                where[k++] = (char)('0' + slot / 10 % 10); where[k++] = (char)('0' + slot % 10);
                a = " port "; while (*a) where[k++] = *a++;
                where[k++] = (char)('0' + p % 10); where[k] = 0;
            }
            int tt = (speed != 3 && h->speed == 3);
            int c = enumerate(h->port, (uint32_t)p, speed, tt ? slot : 0, tt ? p : 0, where);
            if(c)h->child[p]=c;
            outcome76(retry,c!=0,slot,p);
        }
    }
}

/* ---- root ports ------------------------------------------------------------- */
static void root_attach(int port)
{
    uint32_t psc;
    struct retry76 *retry=&root76[port];
    if (port_slot[port] || !eligible76(retry,now_ticks()))return;
    if (port_reset(port, &psc) != 0) { xlog("[FRF-XHCI] port %d: reset failed (PORTSC %08x)\n", port, rd32(op + 0x400u + 0x10u * (uint32_t)(port - 1))); outcome76(retry,0,0,port);return; }
    char where[8] = "port ?";
    where[5] = (char)('0' + port % 10);
    int s = enumerate(port, 0, (int)((psc >> 10) & 15u), 0, 0, where);
    port_slot[port] = s;outcome76(retry,s!=0,0,port);
}

static void root_change(int port)
{
    uintptr_t pr = op + 0x400u + 0x10u * (uint32_t)(port - 1);
    uint32_t v = rd32(pr);
    const uint32_t keep = (1u << 9) | (3u << 14) | (7u << 25);
    wr32(pr, (v & keep) | (v & (0x7fu << 17)));
    if(!(v&1u))root76[port]=(struct retry76){0};
    if ((v & 1u) && !port_slot[port] && eligible76(&root76[port],now_ticks())) {
        if(!root76[port].failures)mdelay(100);
        root_attach(port);
    }
    else if (!(v & 1u) && port_slot[port]) { int s = port_slot[port]; port_slot[port] = 0; xlog("[FRF-XHCI] port %d: unplugged\n", port); forget_slot(s); }
}

/* ---- reports ---------------------------------------------------------------- */
static void on_transfer(const struct evt *e)
{
    int slot = (int)(e->ctl >> 24), dci = (int)((e->ctl >> 16) & 31u), cc = (int)(e->st >> 24);
    if (slot <= 0 || slot > MAX_SLOTS || !devs[slot].used) return;
    
    struct dev *d = &devs[slot];
    for (int k = 0; k < d->nhid; k++) {
        struct hid_ep *h = &d->hid[k];
        if (h->dci != dci || h->dead) continue;
        if (cc == 1 || cc == 13) {
            int len = h->mps - (int)(e->st & 0xffffffu);
            uint8_t rep[64];
            for (int i = 0; i < len && i < 64; i++) rep[i] = h->buf[i];
            if (h->kind == 1 && len >= 8) {
                key39(rep);
            } else if (h->kind == 2 && h->rp) {
                struct hid_mouse_report r;
                if (len > 0 && hid_mouse_decode(&h->hm, rep, len < 64 ? len : 64, &r)) {
                    /* the Amiga reads its counters once a frame: keep each step in a byte */
                    int dx = r.dx < -127 ? -127 : r.dx > 127 ? 127 : r.dx;
                    int dy = r.dy < -127 ? -127 : r.dy > 127 ? 127 : r.dy;
                    mouse39(dx, dy, r.buttons & 7u);
                    frf_usb_mouse_seen = 1; frf_usb_mouse_buttons = (uint8_t)r.buttons;
                    
                }
            } else if (h->kind == 2 && len >= 3) {
                mouse39((int)(int8_t)rep[1], (int)(int8_t)rep[2], rep[0] & 7u);
                frf_usb_mouse_seen = 1; frf_usb_mouse_buttons = rep[0];
            }
            ring_put(&h->r, dma39((uintptr_t)h->buf), 0, (uint32_t)h->mps, (1u << 10) | (1u << 5) | (1u << 2));
            ring_db(slot, dci);
        } else {
            h->dead = 1;
            xlog("[FRF-XHCI] port %d: %s endpoint stopped (completion %d) - replug it\n", d->port, h->kind == 1 ? "keyboard" : "mouse", cc);
        }
        return;
    }
}

/* ---- controller ------------------------------------------------------------- */
static int xhci_start(void)
{
    xb = mmio_virt;
    uint32_t cap0 = rd32(xb);
    if (cap0 == 0xffffffffu) { xlog("[FRF-XHCI] FAIL: xHCI registers read as all ones\n"); return -1; }
    if((cap0&0xffu)<0x20u)return -1;
    op = xb + (cap0 & 0xffu);
    uint32_t hcs1 = rd32(xb + 4), hcs2 = rd32(xb + 8), hcc1 = rd32(xb + 0x10);
    if(rd32(xb+0x14)>=0x100000 || rd32(xb+0x18)>=0x100000)return -1;
    db = xb + (rd32(xb + 0x14) & ~3u);
    rt = xb + (rd32(xb + 0x18) & ~31u);
    max_slots = (int)(hcs1 & 0xffu); if (max_slots > MAX_SLOTS) max_slots = MAX_SLOTS;
    max_ports = (int)(hcs1 >> 24);
    ctx_sz = (hcc1 & 4u) ? 64 : 32;
    int nsp = (int)(((hcs2 >> 21) & 0x1fu) << 5 | ((hcs2 >> 27) & 0x1fu));
    xlog("[FRF-XHCI] xHCI %x.%02x: %d slots, %d ports, %d-byte contexts, %d scratchpads\n",
            cap0 >> 24, (cap0 >> 16) & 0xffu, (int)(hcs1 & 0xffu), max_ports, ctx_sz, nsp);

    /* which ports are USB 3 (supported-protocol capabilities) */
    for (uint32_t x = (hcc1 >> 16) << 2, steps=0; x && x<0x10000u && steps++<128; ) {
        uint32_t c = rd32(xb + x);
        if ((c & 0xffu) == 2u) {
            uint32_t pc = rd32(xb + x + 8);
            int first = (int)(pc & 0xffu), cnt = (int)((pc >> 8) & 0xffu), major = (int)(c >> 24);
            for (int p = first; p < first + cnt && p < 256; p++) port_usb3[p] = major >= 3;
        }
        uint32_t nx = (c >> 8) & 0xffu;
        x = nx ? x + (nx << 2) : 0;
    }

    /* halt + reset */
    for (int i = 0; i < 200 && (rd32(op + 4) & (1u << 11)); i++) mdelay(1);     /* CNR */
    wr32(op, rd32(op) & ~1u);
    for (int i = 0; i < 100 && !(rd32(op + 4) & 1u); i++) mdelay(1);            /* HCH */
    wr32(op, rd32(op) | 2u);                                                       /* HCRST */
    for (int i = 0; i < 500 && (rd32(op) & 2u); i++) mdelay(1);
    for (int i = 0; i < 500 && (rd32(op + 4) & (1u << 11)); i++) mdelay(1);
    if (rd32(op) & 2u || rd32(op + 4) & (1u << 11)) { xlog("[FRF-XHCI] FAIL: controller reset timed out (USBSTS %08x)\n", rd32(op + 4)); return -1; }

    /* memory */
    for (uint32_t i = 0; i < 0x40000u / 4; i++) ((volatile uint32_t *)pool)[i] = 0;
    if (nsp > 48) { xlog("[FRF-XHCI] FAIL: %d scratchpads is more than the pool holds\n", nsp); return -1; }
    volatile uint64_t *sp = (volatile uint64_t *)(pool + P_SPARR);
    for (int i = 0; i < nsp; i++) sp[i] = __builtin_bswap64((uint64_t)dma39(pool + P_SPPAGES + (uint32_t)i * 4096u));
    ((volatile uint64_t *)(pool + P_DCBAA))[0] = nsp ? __builtin_bswap64((uint64_t)dma39(pool + P_SPARR)) : 0;
    ring_init(&cmd, pool + P_CMD, NTRB_CMD);
    evt = (volatile uint32_t *)(pool + P_EVT);
    evt_deq = 0; evt_ccs = 1;
    volatile uint32_t *erst = (volatile uint32_t *)(pool + P_ERST);
    erst[0] = LE32(dma39(pool + P_EVT)); erst[1] = 0; erst[2] = LE32(NTRB_EVT); erst[3] = 0;
    __asm__ volatile("dsb sy" ::: "memory");

    wr32(op + 0x38, (uint32_t)max_slots);                                          /* CONFIG */
    wr64(op + 0x30, (uint64_t)dma39(pool + P_DCBAA));                                   /* DCBAAP */
    wr64(op + 0x18, (uint64_t)dma39(pool + P_CMD) | 1u);                                /* CRCR, RCS */
    wr32(rt + 0x28, 1);                                                            /* ERSTSZ */
    wr64(rt + 0x38, (uint64_t)dma39(pool + P_EVT));                                     /* ERDP */
    wr64(rt + 0x30, (uint64_t)dma39(pool + P_ERST));                                    /* ERSTBA */
    wr32(rt + 0x20, 0);                                                            /* IMAN: polled */
    wr32(op, rd32(op) | 1u);                                                       /* Run */
    for (int i = 0; i < 100 && (rd32(op + 4) & 1u); i++) mdelay(1);
    if (rd32(op + 4) & 1u) { xlog("[FRF-XHCI] FAIL: controller would not run (USBSTS %08x)\n", rd32(op + 4)); return -1; }

    /* power every port */
    for (int p = 1; p <= max_ports; p++) {
        uintptr_t pr = op + 0x400u + 0x10u * (uint32_t)(p - 1);
        uint32_t v = rd32(pr);
        if (!(v & (1u << 9))) wr32(pr, (v & ((3u << 14) | (7u << 25))) | (1u << 9));
    }
    int cc = command(0, 0, 23u << 10, 0);                                          /* No-Op: the rings work */
    xlog("[FRF-XHCI] controller running, command ring %s\n", cc == 1 ? "OK" : "NOT answering");
    return cc == 1 ? 0 : -1;
}

/* Entry points in psmac_usb.c. One owner of all xHCI operations, bounded
   queue to the existing core 3 input path. The classic ADB ports stay live. */
extern int psmac_board_se,psmac_board_solo;
extern uint32_t psmac_board_revision(void);
extern int alice_pi_is_2711(void);
static int gate39(int soc,unsigned rev,int se,int solo){
    return soc && (rev&0x80fff0u)==0x803110u && se && solo;
}
int gate49(void){return gate39(alice_pi_is_2711(),psmac_board_revision(),psmac_board_se,psmac_board_solo);}
static uint64_t next_hub39;
static int bringup39(void){
    int result=alloc39();
    if(result){xlog("[USB39] DMA allocation failed %d\n",result);return -1;}
    pool=VA39;
    xlog("[USB39] Pi 4B keyboard and mouse DMA=%08x\n",(unsigned)frf_dma_phys);
#ifdef D23_SIM
    (void)pcie_find;(void)pcie_bringup;(void)pcie_enumerate;(void)vl805_reload;(void)root_change;(void)xhci_start;
    db=(uintptr_t)bells39;ctx_sz=64;
    int hub=enumerate(1,0,3,0,0,"simulated hub");
    if(hub!=1 || !devs[hub].is_hub)return -1;
    hub_poll(hub);
    if(short76 || devs[hub].retry[3].failures!=1 || devs[hub].child[3] || R41(claimed))return -1;
    hub_poll(hub);
    if(devs[hub].retry[3].failures!=1 || devs[hub].child[3])return -1;
    devs[hub].retry[3].due=now_ticks();
    hub_poll(hub);
    if(devs[hub].retry[3].failures || !devs[hub].child[3])return -1;
    xlog("[USB76] SIM short descriptor recovery passed\n");
    if(n_kbd!=1 || n_mouse!=1 || devs[4].nhid)return -1;
    for(int i=2;i<=3;i++){
        struct dev *d=&devs[i];
        if(d->tt_slot!=1 || d->tt_port!=i-1 || d->route!=(unsigned)i-1 ||
           (d->ep0.phys&8191) || (d->hid[0].r.phys&8191) ||
           mmu_virt2phys((uintptr_t)d->hid[0].r.t)!=d->hid[0].r.phys)return -1;
    }
    if(R41(claimed)!=1)return -1;
    connected39=0;hub_poll(hub);
    if(n_kbd || n_mouse)return -1;
    if(R41(claimed))return -1;
    connected39=7;hub_poll(hub);
    if(R41(claimed)!=1)return -1;
    if(n_kbd!=1 || n_mouse!=1)return -1;
    xlog("[USB39] SIM hub attach, BOT storage, unplug, replug passed\n");
#else
    if(pcie_find() || pcie_bringup() || pcie_enumerate())return -1;
    int reply=vl805_reload((volatile uint32_t *)(pool+P_MBOX));
    mdelay(10);
    /* One notification only. Some controllers need longer to relink.
       Do not touch config space until PCIe reports an active link. */
    uint32_t fw=0xffffffffu;
    for(unsigned poll=0;poll<=20;poll++){
        if(link_up()){
            fw=cfg_rd(1,0x50);
            if(fw!=0xffffffffu && (!reply || fw))break;
        }else fw=0xffffffffu;
        if(poll!=20)mdelay(5);
    }
    xlog("[USB39] VL805 notification=%d firmware=%08x\n",reply,fw);
    if(fw==0xffffffffu || (reply && !fw))return -1;
    if(xhci_start())return -1;
    mdelay(100);
    for(int p=1;p<=max_ports;p++){
        port_pending[p]=0;
        if(rd32(op+0x400u+0x10u*(p-1))&1u)root_attach(p);
    }
    for(int s=1;s<=MAX_SLOTS;s++)if(devs[s].is_hub)hub_poll(s);
#endif
    next_hub39=now_ticks()+tick_hz()/20;
    xlog("[USB39] scan complete keyboards=%u mice=%u\n",n_kbd,n_mouse);
    return 0;
}
int usb39_start(void){
    if(!gate39(alice_pi_is_2711(),psmac_board_revision(),psmac_board_se,psmac_board_solo))return 0;
    W41(pi,1);
    active39=bringup39()==0;
    W41(active,active39);
    if(!active39)kprintf("[USB39] controller unavailable, continuing without USB-A\n");
    __atomic_store_n(&frf_usb_boot_ready,1,__ATOMIC_RELEASE);
    return 1;
}
void usb39_poll(void){
    if(!active39)return;
    W41(keyboard,n_kbd);W41(mouse,n_mouse);W41(drops,__atomic_load_n(&dropped39,__ATOMIC_RELAXED));
#ifdef D23_SIM
    if (__atomic_load_n(&sim39[15],__ATOMIC_ACQUIRE)==3) {
        connected39=3;hub_poll(1);
        connected39=7;hub_poll(1);
        __atomic_store_n(&sim39[15],4,__ATOMIC_RELEASE);
    }
    unsigned kind=__atomic_load_n(&sim39[0],__ATOMIC_ACQUIRE);
    if(kind==1 || kind==2){
        int slot=devs[1].child[kind];
        struct hid_ep *ep=&devs[slot].hid[0];
        for(unsigned i=0;i<8;i++)ep->buf[i]=sim39[i+1];
        struct evt e={0,0,kind==1?(1u<<24):((13u<<24)|5u),((unsigned)slot<<24)|((unsigned)ep->dci<<16)|(32u<<10)};
        on_transfer(&e);
        __atomic_store_n(&sim39[0],0,__ATOMIC_RELEASE);
    }
#else
    struct evt e;
    for(int i=0;i<32 && evt_get(&e);i++){
        unsigned type=(e.ctl>>10)&63u;
        if(type==32)on_transfer(&e);
        if(type==34)port_pending[e.p0>>24]=1;
    }
    for(int p=1;p<=max_ports;p++)if(port_pending[p]){
        port_pending[p]=0;root_change(p);break;
    }
    if((int64_t)(now_ticks()-next_hub39)>=0){
        /* At most one root retry per maintenance pass. */
        for(int p=1;p<=max_ports;p++)if(!port_slot[p] && root76[p].failures && eligible76(&root76[p],now_ticks())){
            if(rd32(op+0x400u+0x10u*(p-1))&1u)root_attach(p);
            else root76[p]=(struct retry76){0};
            break;
        }
        for(int s=1;s<=MAX_SLOTS;s++)if(devs[s].is_hub)hub_poll(s);
        next_hub39=now_ticks()+tick_hz()/20;
    }
#endif
}

