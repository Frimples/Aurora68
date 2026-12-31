#include "d23.h"
/* MPL-2.0. SE07 bench transport, single owner. Not for guest boot. */
static int scratch_enabled;
#ifdef SE07_MAP52
/* Reset maps RAM at $6xxxxx/$7xxxxx. The first AS in $4xxxxx/$5xxxxx
 * removes that overlay, including an ordinary NCR5380 access. */
static unsigned trigger52;
static inline unsigned physical52(unsigned a){
    if(a>=0x7f2700u && a<0x7fffe4u && DGET(trigger52))return a-0x400000u;
    return a;
}
#endif
static unsigned last_ipl,se07_claimed,se07_ready,se07_errors;
/* Derived from Aurora68 psmac_gpio.c (MPL-2.0), Pi 4 only. Longer
 * register strobes; do not change select while RD or WR is asserted. */
static void direction(int drive)
{
    gpio_write(0,drive?GPFSEL0_OUTPUT:GPFSEL0_INPUT);
    gpio_write(1,drive?GPFSEL1_OUTPUT:GPFSEL1_INPUT);
    gpio_write(2,(gpio_read(2)&~4095u)|(drive?0x249:0));
}
/* Pi 4 register holds from v0.23, only for checked SE07 CRT redraws.
 * Keep independent deselect, ordering and direction checks. */
/* Caller owns GPIO8..23 until all three register strobes are low.
 * GPIO0 and GPIO5 stay inputs. Never sample RD while driving. */
#ifndef CRT_PUT
#define CRT_PUT gpio_write
#endif
/* Only in an exclusive Pi 4 SE-09 CRT slice, RD and WR both low.
 * FSEL0/1 use ordered writes to the same Device GPIO bank. FSEL2 still
 * uses a fresh read-modify-write and gpio_write's completion barrier
 * before either driving the strobe train or sampling the released bus.
 * The other paths retain per-register barriers. */
static inline void crt_direction60(int drive,unsigned crt){
    if(!crt){direction(drive);return;}
    CRT_PUT(0,drive?GPFSEL0_OUTPUT:GPFSEL0_INPUT);
    CRT_PUT(1,drive?GPFSEL1_OUTPUT:GPFSEL1_INPUT);
    gpio_write(2,(gpio_read(2)&~4095u)|(drive?0x249:0));
}
static void drive_reg(unsigned reg,unsigned data){
    CRT_PUT(7,(data<<8)|(reg<<2));
    CRT_PUT(7,128);CRT_PUT(7,128);CRT_PUT(7,128);
    CRT_PUT(10,128);CRT_PUT(10,128);
    gpio_write(10,0xffff0c);
}
static void reg_write(unsigned reg,unsigned data){
    direction(1);
    gpio_write(7,(data<<8)|(reg<<2));
    delay(1);gpio_write(7,128);delay(1);gpio_write(10,128);delay(1);
    gpio_write(10,0xffff0c);direction(0);
}
static unsigned reg_read_guard(unsigned reg,int redraw)
{
    gpio_write(7,reg<<2);
    if(redraw){
        CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);
        CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);
    }else{
        delay(1);gpio_write(7,64);delay(1);
    }
    unsigned value=(gpio_read(13)>>8)&65535;
    gpio_write(10,64);if(!redraw)delay(1);
    gpio_write(10,12);return value;
}
static unsigned reg_read(unsigned reg){return reg_read_guard(reg,0);}
static struct {
    unsigned ipl,completed,stores;
    unsigned dir_n,dir_bad,status_n,status_low;
} stats;
static int input_ok(void)
{
    unsigned f=gpio_read(0);
    stats.dir_n++;
    if(f==GPFSEL0_INPUT)return 1;
    stats.dir_bad++;
    d_fail(D_DIR);report("FSEL0 FAULT",f);
    return 0;
}
/* Reuse the existing pin samples. Freeze before reset/parking can mask the cause. */
static unsigned d_pins(void){
    unsigned v=gpio_read(13)&33;
    if(!DGET(dbus.fault))DSET(dbus.pins,v|64u);
    return v;
}
static int status_guard(const char *label,int redraw)
{
    if(!input_ok())return 0;
    unsigned st=reg_read_guard(REG_STATUS,redraw), pins=d_pins();
    if(!DGET(dbus.fault))DSET(dbus.st,65536u|st);
    if(!label)stats.ipl|=1u<<(st>>13);
    last_ipl=st>>13;
    stats.status_n++;stats.status_low|=st&3;
    int ok=(st&0x1ff0)==0x17a0 && !(st&15) && pins==32;
    if (!ok) d_fail(D_POST);
    if (label || !ok) report(label?label:"BEFORE READ",(pins<<16)|st);
    return ok;
}

static int status(const char *label){return status_guard(label,0);}

// Only even-address upper-byte status/config reads. No DMA, ports, data or floppy switches.
static const unsigned ports[]={0xefe5fe,0xefe7fe,0xeffdfe,0xeffbfe,0x9ffff8,0x9ffffa,0x580020,0x580040};
/* Full PLL check at service boundaries. Keep GPCLK source, DIV and
 * enable checks per launch. An isolated transfer defaults to full checks. */
static int row26;
static unsigned cap55,page55,short55,prime55;
static int quick26(void){
#ifdef CRT_FAST_CLOCK
    if(row26)return (cm(0x74)&0xffffff)==0x5000 && (cm(0x70)&0x7ff)==0x95;
#endif
    return running();
}
static void ncr_put50(unsigned r,unsigned v){
    direction(1);drive_reg(r,v);direction(0);
}
static unsigned fastIfr72;
static int cycle(unsigned a,unsigned width,int read_op,unsigned *value,int redraw)
{
    redraw=redraw && width==2 && !read_op && !(a&1) && ((a>=0x7fa700u && a<0x7ffc80u) || (a>=0x7f2700u && a<0x7f7c80u));
    /* CR32 sound bytes share the RAM strobe train. Begin each audio slice
       independently and check completion of every byte. */
    int ncr50=0;
#if (defined(CRT_FAST_CLOCK) || defined(D23_SIM)) && defined(CR41_H)
    ncr50=R41(pi) && R41(st.managed) && width==1 && a>=0x5ff000 && a<=0x5ff050 &&
        (a&15)==(read_op?0:1) && !row26;
#endif
    /* Always even, upper data lane. Preserve BUSY-high proof, full
     * first-poll delay and three data samples. Never use on VIA writes. */
    int ifr72=fastIfr72 && read_op && width==1 && a==0xeffbfeu && !row26;
    ncr50|=ifr72;
    int sndbyte=width==1 && !read_op && !(a&1) && a>=0x7ffd00u && a<0x7fffe4u;
    redraw=redraw||sndbyte;
#ifdef SE07_MAP52
    /* Classification and allow-list use the original panel addresses. */
    a=physical52(a);
#endif
    /* Data first for setup. On a continuation put the low address
       first, then DATA to launch. U2 retains A16..A23. Do not carry
       state between slices, mapping changes or non-display cycles. */
    unsigned crt55=cap55 && redraw && !sndbyte && row26 &&
        ((a>>16)==0x3f || (a>>16)==0x7f) &&
        (a&32767u)>=0x2700 && (a&32767u)<0x7c80;
    unsigned reuse55=crt55 && row26==2 && page55==(a>>16);
    page55=0;
    int burst51=ncr50 && ((read_op && (a==0x5ff040u || a==0x5ff000u || ifr72
#if defined(CR41_H)
        || (a==0x5ff050u && R41(policy72) && R41(stream67))
#endif
        )) ||
                 (!read_op && a==0x5ff011u && (*value==0 || *value==16)));
    /* A checked post-status is also the pre-status of the immediately
       following CRT word in this exclusive slice. Still re-read pin
       direction, RESET and BUSY before driving, and status after every
       transfer. No reuse across a return to the service loop. */
#ifdef CRT59
    unsigned trace59=redraw && !sndbyte && row26 && take59(),high59=0;
    uint64_t a59=trace59?mark59():0;
#endif
    if(redraw && row26==2){
        if(!input_ok() || d_pins()!=32){d_fail(D_POST);return 0;}
    }else{
        if(((!redraw || !row26) && !running()) || !status_guard(0,redraw||ncr50) || ((!redraw || !row26) && !running())){d_fail(D_CLOCK);return 0;}
    }
    if(redraw){
        /* No other owner, no RD, no status writes. Even failures must
         * release the pins before stop_link can read status or park. */
        unsigned why=0;
        crt_direction60(1,crt55);
        if(!reuse55)drive_reg(REG_DATA,sndbyte?(*value&255u)*257u:*value&65535);
        if(!quick26())why=D_CLOCK;
        else if(gpio_read(0)!=GPFSEL0_OUTPUT)why=D_DIR;
        else if(d_pins()!=32)why=D_DATA;
        else{
            drive_reg(REG_ADDR_LO,a&65535);
            if(d_pins()!=33 || !quick26())why=D_ADDRESS;
            else if(reuse55)drive_reg(REG_DATA,*value&65535);
            else drive_reg(REG_ADDR_HI,((a>>16)&255u)|(sndbyte?256u:0)|(crt55?0xa400:0));
        }
        crt_direction60(0,crt55);
        if(why){d_fail(why);return 0;}
    }else{
        if(burst51){
            /* Guarded NCR register cycle. Same selected-device strobes and
             * BUSY contract as CR48. Never drive the Pi while sampling. */
            int why=0;
            direction(1);
            if(gpio_read(0)!=GPFSEL0_OUTPUT || d_pins()!=32)why=D_DIR;
            else{
                if(!read_op)drive_reg(REG_DATA,(*value&255u)*257u);
                drive_reg(REG_ADDR_LO,a&65535u);
                if(d_pins()!=33)why=D_ADDRESS;
                else if(!running())why=D_CLOCK;
                else drive_reg(REG_ADDR_HI,(read_op?512:0)|256|(a>>16));
            }
            direction(0);
            if(why){d_fail(why);return 0;}
        }else{
        if(ncr50)ncr_put50(REG_STATUS,2);else reg_write(REG_STATUS,2);
        if(!running() || !status_guard(0,ncr50) || !running()){d_fail(D_CLOCK);return 0;}
        if(!read_op){
            unsigned bits=width==1?(*value&255)*257:*value&65535;
            if(ncr50)ncr_put50(REG_DATA,bits);else reg_write(REG_DATA,bits);
            if(!running() || !status_guard(0,ncr50) || !running()){d_fail(D_CLOCK);return 0;}
        }
        if(ncr50)ncr_put50(REG_ADDR_LO,a&65535);else reg_write(REG_ADDR_LO,a&65535);
        if(d_pins()!=33 || !running()){d_fail(D_ADDRESS);report("BUSY / RESET / CLOCK",a);return 0;}
        if(ncr50)ncr_put50(REG_ADDR_HI,(read_op?512:0)|256|(a>>16));else reg_write(REG_ADDR_HI,(read_op?512:0)|(width==1?256:0)|(a>>16));
        }
    }
    unsigned start=now();
    // Allow a full VIA E-clock handshake before the first BUSY poll.
    if(!redraw)delay(3); /* ADDR_LO has already been checked BUSY high. */
#ifdef CRT59
    uint64_t b59=trace59?mark59():0;
#endif
    unsigned busy_sample;
    while((busy_sample=gpio_read(13))&1){
#ifdef CRT59
        high59=1;
#endif
        if(now()-start>=300000){DSET(dbus.pins,64u|(busy_sample&33));d_fail(D_BUSY);report("BUSY TIMEOUT",a);return 0;}
    }
#ifdef CRT59
    uint64_t c59=trace59?mark59():0;
#endif
    if(((!redraw || !row26) && !running()) || !status_guard(0,redraw||ncr50)){d_fail(D_CLOCK);return 0;}
#ifdef CRT59
    if(trace59)done59(reuse55,a59,b59,c59,mark59(),high59);
#endif
    if(crt55){
        page55=a>>16;
        if(reuse55)DINC(short55);else DINC(prime55);
    }
    if(!read_op){if(redraw && row26)row26=2;stats.stores++;return 1;}
    if(burst51){
        if(!input_ok() || d_pins()!=32){d_fail(D_DATA);return 0;}
        gpio_write(7,REG_DATA<<2);
        CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);
        CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);
        unsigned x=gpio_read(13),y=gpio_read(13),z=gpio_read(13);
        gpio_write(10,64);gpio_write(10,12);
        if(((x^y)|(x^z))&0xff0000u){d_fail(D_UNSTABLE);return 0;}
        if((x&33)!=32 || (y&33)!=32 || (z&33)!=32 ||
           !running() || !status_guard(0,1)){d_fail(D_POST);return 0;}
        *value=(x>>16)&255u;stats.completed++;return 1;
    }
    unsigned first=0;
    for(unsigned i=0;i<3;i++){
        if(!running()){d_fail(D_CLOCK);return 0;}
            if(!input_ok() || d_pins()!=32){d_fail(D_DATA);return 0;}
        unsigned v=ncr50?reg_read_guard(REG_DATA,1):reg_read(REG_DATA);
        if(width==1)v=(a&1)?v&255:v>>8;
        if(i && v!=first){d_fail(D_UNSTABLE);report("UNSTABLE AT",a);return 0;}
        first=v;
    }
    if(!running() || !status_guard(0,redraw||ncr50)){d_fail(D_CLOCK);return 0;}
    *value=first;
    stats.completed++;
    return 1;
}

static int park(void)
{
    scratch_enabled=0;
    se07_ready=0;
    if(!running()){
        gpio_write(0,GPFSEL0_INPUT&~(7u<<12));
        return 0;
    }
    int clean=status("BEFORE RESET");
    if(!running())return 0;
    reg_write(REG_STATUS,0);delay(100);
#ifdef SE07_MAP52
    DSET(trigger52,0);
#endif
    return status("AFTER RESET") && clean && running();
}
static void stop_link(void)
{
    se07_errors++;
    if(se07_ready)park();
}
void psmac_gpio_init(void)
{
    if(se07_claimed)return;
    se07_claimed=1;
    if(!se07_board() || (gpio_read(0)&(7u<<12)))return;
    if(!setup_gpclk()){d_fail(D_CLOCK);return;}
    gpio_write(10,0xffffcc); /* preload low before connecting strobes */
    gpio_write(0,GPFSEL0_INPUT&~(7u<<12));
    gpio_write(1,0);gpio_write(2,gpio_read(2)&~4095u);
    if (!running()) return;
    direction(0);delay(30000);
    if (gpio_read(0)!=GPFSEL0_INPUT || !running() || !status("HELD") ||
        !status("CONFIRM") || !running()) return;
    reg_write(REG_STATUS,2); /* release only; never clear sticky evidence */
    delay(10000);

    se07_ready=1;
    if(!running() || !status("RELEASE")){stop_link();return;}
#ifdef SE07_MAP52
    /* SE07/08 ignore reserved status bits. Verify a two-read response
       and the restored ordinary signature before using any shortcut. */
    reg_write(REG_STATUS,0x5502);
    unsigned sigA=reg_read(REG_STATUS)&0x1fff;
    unsigned sigB=reg_read(REG_STATUS)&0x1fff;
    reg_write(REG_STATUS,2);
    if(!running() || !status("NORMAL55")){stop_link();return;}
    cap55=(sigA==0x17c0 && sigB==0x17c0);
    report("SE09 CRT capability",cap55);
#ifdef PD_STREAM67
    // Older devices ignore the reserved upper bits. Always restore status.
    unsigned stream=0;
    if(cap55 && se07_board()){
        reg_write(REG_STATUS,0x6702);
        unsigned a=reg_read(REG_STATUS)&0x1fff;
        unsigned b=reg_read(REG_STATUS)&0x1fff;
        reg_write(REG_STATUS,2);
        if(!running() || !status("NORMAL67")){stop_link();return;}
        stream=(a==0x17e0 && b==0x17e0);
    }
    W41(stream67,stream);
    unsigned held=0;
    if(stream && R41(pi)){
        reg_write(REG_STATUS,0x7302);
        unsigned a=reg_read(REG_STATUS)&0x1fff;
        unsigned b=reg_read(REG_STATUS)&0x1fff;
        reg_write(REG_STATUS,2);
        if(!running() || !status("NORMAL73")){stop_link();return;}
        held=(a==0x1780 && b==0x1780);
    }
    W41(stream73,held);
    report("SE11 held read",held);
    report("SE10 SCSI capability",stream);
#endif
#endif
}
int psmac_gpio_active(void){return se07_claimed;}
int psmac_gpio_reset_asserted(void){return !se07_ready || !(gpio_read(13)&32);}
uint32_t psmac_gpio_timeouts(void){return se07_errors;}
int psmac_se07_failed(void){return !se07_ready;}
unsigned psmac_gpio_ipl(void)
{
    if(!se07_ready)return 0;
    if(!running() || !status(0)){stop_link();return 0;}
    return last_ipl;
}
int psmac_gpio_ipl_zero(void){return se07_ready && !!(gpio_read(13)&2);}
void psmac_gpio_pulse_reset(void)
{
    if(!se07_ready || !park()){se07_errors++;return;}
    delay(30000);
    if(!running() || !status("HELD")){se07_errors++;return;}
    reg_write(REG_STATUS,2);delay(10000);se07_ready=1;
    if(!running() || !status("RELEASE"))stop_link();
}
