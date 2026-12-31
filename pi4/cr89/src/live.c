#include "mode89.h"
#include "diag41.h"
#include "d23.h"
/* MPL-2.0. SE07 single-owner diagnostic; no guest addresses or commands. */
#include <stdint.h>
#include "support.h"
#include "psmac.h"

#define PERI            PSMAC_PERIPH_HI
#if !defined(LIVE_FIXTURE) && !defined(D23_SIM)
static volatile uint32_t *const gpio  = (volatile uint32_t *)(PERI + 0x200000);
static volatile uint32_t *const gpclk = (volatile uint32_t *)(PERI + 0x101000);
#endif
static volatile uint32_t *const stmr  = (volatile uint32_t *)(PERI + 0x003000);   /* system timer: CLO at +4, CHI at +8 */
#define CRT_TIME() LE32(stmr[1])
#include "timing59.h"
#include "native.h"
extern void live_input(unsigned device,unsigned packet);
struct d_bus dbus __attribute__((aligned(128)));
static unsigned state,mature;
/* A missing screen pointer alone can also mean early boot or Solo. */
unsigned hdmi_only87;
char live_status(void){
    unsigned s=__atomic_load_n(&state,__ATOMIC_ACQUIRE);
    return s==1 && __atomic_load_n(&mature,__ATOMIC_ACQUIRE)?'S':"-+!"[s];
}
void live_frame(const unsigned char *base,unsigned pitch){
    native_frame(base,pitch);
}
#ifdef LIVE_FIXTURE
int live_pending71(void){return 0;}
int live_priority83(void){return 0;}
unsigned live_metric(unsigned i){(void)i;return 0;}
void live_poll(void){
    static unsigned start,step;
    if(!__atomic_load_n(&frame29,__ATOMIC_ACQUIRE))return;
    unsigned t=LE32(stmr[1]);
    if(!start)start=t;
    if(step<5 && t-start>24000000u+step*650000u){
        static const unsigned packets[]={0x9890,0x37ff,0x22ff,0xa2ff,0xb7ff};
        live_input(step==0?3:2,packets[step]);
        kprintf("[LIVE] fixture step %u\n",step);step++;
    }
}
#else
#ifdef D23_SIM
#include "mock.h"
#else
#include "panel/pins.h"
static unsigned gpio_read(unsigned i){return LE32(gpio[i]);}
static void gpio_write(unsigned i,unsigned v){gpio[i]=LE32(v);__asm__ volatile("dsb sy" ::: "memory");}
/* GPIO is Device-nGnRE. Keep the final DSB at deselect and direction
 * transitions. No full-system fence between repeated same-device strobes. */
#define CRT_PUT(i,v) do { gpio[(i)]=LE32(v); } while(0)
#define CRT_FAST_CLOCK 1
static unsigned cm(unsigned o){return LE32(gpclk[o/4]);}
static void setcm(unsigned o,unsigned v){gpclk[o/4]=LE32(v);__asm__ volatile("dsb sy" ::: "memory");}
static unsigned now(void){return LE32(stmr[1]);}
static void delay(unsigned us){unsigned t=now();while(now()-t<=us){} }
static int se07_board(void){extern int psmac_board_type(void);return psmac_board_type()==0x11;}
static void report(const char *s,unsigned value){kprintf("[SE07] %s %08x\n",s,value);}
#include "panel/clock.h"
#endif
#define psmac_gpio_init live_init
#define psmac_gpio_active live_active
#define psmac_gpio_reset_asserted live_reset_asserted
#define psmac_gpio_timeouts live_timeouts
#define psmac_gpio_ipl live_ipl
#define psmac_gpio_ipl_zero live_ipl_zero
#define psmac_gpio_pulse_reset live_pulse_reset
/* Only SE-07's physical owner can touch the BBU, including SCSI.
 * Keep validated panel offsets stable. Translate at the wire boundary. */
#define SE07_MAP52 1
#define PD_STREAM67 1
#include "panel/wire.h"
#define TRACE70 1
#include "timing70.h"
static unsigned filled;
static int io(unsigned a,int width,int read,unsigned *v){
    unsigned watch70=tr70.on && a>=0x580000u && a<0x600000u;
    unsigned at70=watch70?now():0;
    int redraw=filled==342*32 && width==2 && !read;
    unsigned op=physical52(a)|(read?0x01000000u:0u)|(width==1?0x02000000u:0u);
    DSET(dbus.active,op);
    if(!se07_ready || !cycle(a,width,read,v,redraw)){d_fail(D_INIT);stop_link();return 0;}
    /* Completed AS is sufficient. Failed cycles already park the bus. */
    if((a&0xe00000u)==0x400000u && !DGET(trigger52) && R41(pi))DSET(trigger52,a);
    if(width==1 && a<0xe00000)wire41(a,read);
    DSET(dbus.last,op);
    if(width==1){if(a>=0xefe1feu)DINC(dbus.via);}else if(read)DINC(dbus.rd);else DINC(dbus.wr);
    DSET(dbus.active,0);
    if(watch70){T70.regOps++;T70.regUs+=now()-at70;}
    return 1;
}
static int wait56(void);
static void low56(unsigned);
#define CRT_WAIT56 wait56
#include "panel/panel.h"
#undef CRT_WAIT56
#include "mirror32.h"
#include "probe44.h"
#include "scan45.h"
#include "capture48.h"
#define CAPTURE_AUDIO51 1
#include "floppy46.h"
#include "storage49.h"
/* One fixed displayed page. Only this core touches SE GPIO. */
static unsigned short sent29[WORDS29];
static unsigned metrics[4];
unsigned live_metric(unsigned i){return __atomic_load_n(metrics+i,__ATOMIC_RELAXED);}
static void count_event(unsigned i){__atomic_store_n(metrics+i,live_metric(i)+1,__ATOMIC_RELAXED);}
#include "cadence55.h"
static struct cadence55 cadence;
static unsigned start_time,last_poll,device=3;
static void finish(unsigned reason){
    __atomic_store_n(&online29,0,__ATOMIC_RELEASE);
    if(se07_ready && !park())reason=2;
    __atomic_store_n(&state,reason,__ATOMIC_RELEASE);
    report("stopped",reason);
    if(se89() && !request89)__atomic_store_n(&report89,1,__ATOMIC_RELEASE);
    if(se89())kprintf("[ADB89] SE link stopped fault=%u last=%08x dev=%u phase=%u\n",DGET(dbus.fault),DGET(dbus.bad),DGET(dbus.atdev),DGET(dbus.atphase));
}
static unsigned scan29,seen29;
/* A null screen restricts this slice to ordered entries, never a repair scan. */
static inline void drain56(const unsigned char *p,unsigned limit,unsigned budget) {
    unsigned start=now();
    for(unsigned step=0;step<limit;step++){
        unsigned tail=DGET(tail29),h=__atomic_load_n(&head29,__ATOMIC_ACQUIRE);
        unsigned w,v,stamp=0,post=h!=tail;
        if(post){
            struct posted29 *e=&fifo29[tail&(CAP29-1)];
            w=e->w;stamp=e->t;
            v=__atomic_exchange_n(&e->payload,0,__ATOMIC_ACQ_REL)&65535u;
        }else{
            /* Only for writes outside the guest MMU and startup recovery.
               Never allow a sweep to overtake a store in flight. */
            if(!p || (!scan29 && seen29==DGET(frame29)))break;
            unsigned seq=__atomic_load_n(&seq29,__ATOMIC_ACQUIRE);
            if(seq&1)break;
            w=scan29;v=word29(p,w);
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if(seq!=DGET(seq29) || tail!=DGET(head29))break;
            if(!scan29)seen29=DGET(frame29);
            if(++scan29==WORDS29)scan29=0;
        }
        if(v!=sent29[w]){
            if(!row26){
                if(!running()){d_fail(D_CLOCK);finish(2);return;}
                row26=1;
            }
            if(!access_panel(VIDEO+2*w,2,0,&v)){row26=0;finish(2);return;}
            sent29[w]=v;count_event(3);if(!post)DINC(dbus.repair29);
        }else if(post)DINC(dbus.same29);
        if(post){
            unsigned us=now()-stamp;
            DSET(dbus.elapsed,us);
            if(us>DGET(dbus.slowest))DSET(dbus.slowest,us);
            if(us>16625)DINC(dbus.slow29);
            __atomic_store_n(&tail29,tail+1,__ATOMIC_RELEASE);
            DSET(dbus.deliver29,tail+1);
        }
        if(now()-start>=budget)break;
    }
    if(row26){
        row26=0;
        if(!running()){d_fail(D_CLOCK);finish(2);return;}
    }
}
static int audio70(void){
    if(!tr70.on)return service32();
    unsigned t=now();int ok=service32();T70.audioUs+=now()-t;return ok;
}
static void drain70(const unsigned char *p,unsigned words,unsigned us){
    if(!p && !DGET(online29))return;
    if(!tr70.on){drain56(p,words,us);return;}
    unsigned t=now();drain56(p,words,us);T70.crtUs+=now()-t;
}
static void drain29(const unsigned char *p){drain70(p,128,160);}
static unsigned slices56,words56,maxSlice56,mouseOver56,mouseN56,mouseSum56;
/* The same VIA IFR read checks both SR and CA1. Only a clear CA1
 * is evidence for a more recent lower bound on the next sound edge.
 * Timestamp before reading. Never acknowledge or predict an edge here. */
static void low56(unsigned before){
    if(sp32.setup && (!sp32.locked || before-sp32.edge>=11700u) &&
       before-sp32.poll>=300u){
        sp32.poll=before;
        sp32.low=1;
    }
}
static int wait56(void){
    unsigned before=DGET(tail29);
    if(before==__atomic_load_n(&head29,__ATOMIC_ACQUIRE) || !DGET(online29) ||
       filled<WORDS29 || row26 || !se07_ready)return 1;
    unsigned start=now();
    drain56(0,4,8);
    unsigned cost=now()-start;
    if(cost>DGET(maxSlice56))DSET(maxSlice56,cost);
    DINC(slices56);DSET(words56,DGET(words56)+(DGET(tail29)-before));
    return !row26 && DGET(online29) && se07_ready;
}
#include "async71.h"
/* MPL-2.0. SE-10 only. Defer new Talks during active I/O; never
 * interrupt a shift. All decisions use unsigned elapsed microseconds.
 * Long idle target waits give normal input opportunities. */
static unsigned held75,opportunities75;
static int defer75(unsigned t,unsigned elapsed){
    if(!fast72() || !DGET(dbus.ready) || R41(st.control) || R41(st.job)==8 ||
       R41(fdReq)!=R41(fdDone) ||
       getreq45()!=R41(scanDone) || mon71.block72 || mon71.configured==1)
        return 0;
    unsigned pending=R41(sc.req)!=R41(sc.done);
    if(!pending && elapsed<22500u)return 0;
    unsigned active=pending && scan45.job && scan45.job==R41(sc.req);
    unsigned wait=active && (t-scan45.since>=1500u ||
         (scan45.state==RELEASE45 && t-scan45.since>=100u));
    unsigned gap=(!pending || wait)?0u:(active && scan45.span50<8u?15000u:32000u);
    if(elapsed<gap){DINC(held75);return 1;}
    /* Keep overdue launches off the edges of the two refill windows.
     * A missed edge cannot indefinitely postpone input. */
    if(sp32.setup && sp32.locked && elapsed<50000u){
        unsigned f=t-sp32.edge;
        if(f<18600u && !((f>=1050u && f<2000u)||(f>=9450u && f<10300u)))return 1;
    }
    if(pending)DINC(opportunities75);
    return 0;
}
static unsigned last_start29,last29[2];
static unsigned priority_turn83;
int live_priority83(void){
    unsigned turn=priority_turn83;
    priority_turn83=0;
    return turn && DGET(state)==1 && se07_ready && !DGET(dbus.fault);
}
#include "bus89.h"
void live_poll(void){
    if(host89==2)return;
    if(request89 && se89()){check89bus();return;}
    if(DGET(state)>=2)return;
    const unsigned char *p=__atomic_load_n(&screen29,__ATOMIC_ACQUIRE);
    unsigned packet=0,t;
    int result;
    if(adb71.active){
        t=adb71.start;DSET(dbus.work,5);
        result=advance71(&packet);
        if(result==PENDING71)return;
        goto completed71;
    }
    unsigned no_panel=!p && __atomic_load_n(&hdmi_only87,__ATOMIC_ACQUIRE);
    if(!p && !__atomic_load_n(&enabled32,__ATOMIC_ACQUIRE) && !no_panel)return;
    if(no_panel && !R41(pi))return;
    if(!se07_claimed){
        DSET(dbus.work,4);live_init();
        if(se89())kprintf("[SE89] CPLD handshake=%s clock_regs=%s target=129.6 MHz cap09=%u cap10=%u\n",se07_ready?"OK":"FAIL",running()?"match":"FAIL",cap55,R41(stream67));
        if(!se07_ready || !begin_adb()){d_fail(D_START);finish(2);return;}
        unsigned x=0;
        if(!(get(3,&x)&& x==0 && get(12,&x)&& !(x&1) &&
             set(15,64)&&set(3,64)&&get(3,&x)&&x==64&&get(15,&x)&&(x&64))){
             d_fail(D_PAGE);finish(2);return;
        }
        start_time=last_start29=last_poll=now();
        __atomic_store_n(&state,1,__ATOMIC_RELEASE);
    }
#ifdef D23_SIM
    sim_poll();
#endif
    if(!audio70()){finish(2);return;}
    if(!p){
        if(!no_panel)return;
        /* Only after the normal link, VIA and audio checks succeed.
         * Never arm framebuffer stores, declare a fake frame or write VRAM. */
        if(!DGET(dbus.ready)){
            if(!se07_ready || DGET(dbus.fault)){finish(2);return;}
            __atomic_store_n(&dbus.ready,1u,__ATOMIC_RELEASE);
            kprintf("[SE87] HDMI only: ADB and storage ready, no CRT transfers\n");
        }
    }
    t=now();
    if(t-start_time>=600000000u && !DGET(mature))DSET(mature,1);
    /* A Talk can occupy most of the CA1 observation window. Prefer to
       launch it after a refill, never inside the final 5 ms before VBL.
       Cap deferral for input even if the clock is intermittent. */
    int waiting32=sp32.setup && t-last_start29<22500 &&
         ((!sp32.locked) ||
          (sp32.locked && t-sp32.edge>=10600 && t-sp32.edge<18600));
    if(sp32.setup && sp32.locked && t-last_start29<22500){
        unsigned phase=t-sp32.edge;
        if(phase>=2400 && phase<8400)waiting32=1;
    }
    if(due55(&cadence,t,last_start29) && t-last_poll>=1800 && !waiting32 && (!sp32.setup || sp32.pos>=HALF32) && !defer75(t,t-last_start29)){
        advance55(&cadence,t);
        /* Anchor the next slot to the observed SE edge. Avoid walking
         * past the speaker-safe window when a poll was a little late.
         * due55 still enforces 8ms between starts; never replay slots. */
        if(sp32.setup && sp32.locked){
            unsigned phase=t-sp32.edge;
            if(phase<10600u)
                cadence.deadline=sp32.edge+(phase<8313u?9513u:17826u);
        }
        last_start29=t;
        if(last29[device-2]){
            unsigned delta=t-last29[device-2];
            DSET(dbus.lastgap29,delta);
            if(device==3){
                DINC(mouseN56);DSET(mouseSum56,DGET(mouseSum56)+delta);
                if(delta>20000u)DINC(mouseOver56);
            }
            if(device==3 && delta>DGET(dbus.mousegap29))DSET(dbus.mousegap29,delta);
            if(device==2 && delta>DGET(dbus.keygap29))DSET(dbus.keygap29,delta);
        }
        last29[device-2]=t;
        DSET(dbus.dev,device);DSET(dbus.phase,0);DSET(dbus.work,5);
        if(enabled71()){
            result=launch71(t,device==2?44:60);
            if(result==PENDING71)return;
        }else result=talk(device==2?44:60,&packet);
completed71:
        adb71.active=0;
        unsigned elapsed=now()-t;
        if(tr70.on)T70.adbUs+=elapsed; /* inclusive for CR70 comparisons */
        if(mon71.configured && elapsed>mon71.maxTalk)DSET(mon71.maxTalk,elapsed);
        if(elapsed>live_metric(0))__atomic_store_n(metrics,elapsed,__ATOMIC_RELAXED);
        if(elapsed>=5000)count_event(1);
        if(result<0){d_fail(D_TALK);finish(2);return;}
        if(device==2)DINC(dbus.keys);else DINC(dbus.mice);
        if(result){DINC(dbus.packets);DINC(recv89[device-2]);}
        else DINC(blank89[device-2]);
        if(elapsed>DGET(dbus.peak))DSET(dbus.peak,elapsed);
        DSET(dbus.work,6);
        if(result && device==3)count_event(2);
#ifndef D23_SIM
        if(result)live_input(device,packet);
#else
        /* Input harness for the model only. No mock packets in a release. */
        static unsigned sent89;
        if(result && now()-start_time>42000000u && sent89<3 &&
           device==(sent89?2:3)){
            static const unsigned samples89[]={0x8182,0x38ff,0xb8ff};
            live_input(device,samples89[sent89++]);
        }
#endif
        device=5-device;
        /* Leave service time for CRT and guest work even after a slow Talk. */
        last_poll=now();
        if(!p && !__atomic_load_n(&hdmi_only87,__ATOMIC_ACQUIRE))return;
    }
    if(p && filled<WORDS29){
        unsigned i=filled,v=word29(p,i),check=0,a=VIDEO+2*i;
        DSET(dbus.work,7);
        if(!access_panel(a,2,0,&v)){finish(2);return;}
        count_event(3);
        if(!access_panel(a,2,1,&check)||check!=v){d_fail(D_COMPARE);finish(2);return;}
        sent29[i]=v;
        if(++filled==WORDS29){
            DSET(dbus.ready,1);
#ifdef CRT59
            DSET(fast60,!!cap55);
            arm59();
#endif
            __atomic_store_n(&online29,1,__ATOMIC_RELEASE);
        }
        return;
    }
    /* An ADB transaction may have straddled a refill. */
    if(R41(st.managed) && sp32.setup){
        if(!audio70()){finish(2);return;}
        if(sp32.pos<HALF32){drain29(p);return;}
    }
    if(sp32.setup && sp32.locked && R41(st.managed)){
        unsigned phase=now()-sp32.edge;
        /* A single storage slice must not begin just ahead of a refill. */
        if((phase>=7950 && phase<8400) || (phase>=15700 && phase<17500)){
            drain29(p);return;
        }
    }
    /* Early ordered drain ahead of storage for a USB motion burst.
     * Limit extra work to one short slice per ms for one display tick.
     * Keep the normal audio guard above, and never bypass older pulses. */
    static unsigned observed57,burst57,last57,armed57;
    unsigned report57=DGET(usb57);
    if(report57!=observed57){
        observed57=report57;burst57=now();armed57=1;
    }
    if(armed57){
        unsigned u=now();
        if(u-burst57>=16625u)armed57=0;
        else if(u-last57>=1000u && DGET(head29)!=DGET(tail29)){
            last57=u;drain70(0,32,40);DINC(boost57);
            if(!se07_ready || DGET(dbus.fault))return;
        }
    }
    idle70();
    unsigned resume70=0;
    storage49();
    if(!se07_ready || DGET(dbus.fault)){finish(2);return;}
    if(R41(pi) && (R41(ro[0].request)!=R41(ro[0].done)||R41(ro[1].request)!=R41(ro[1].done))){
        poll44();
        if(!se07_ready || DGET(dbus.fault)){finish(2);return;}
    }
    if(R41(pi) && getreq45()!=R41(scanDone)){
        step45();
        if(R41(st.managed)){
            unsigned start49us=now();
            for(unsigned j=0;j<80 && now()-start49us<240 && getreq45()!=R41(scanDone) && !DGET(dbus.fault);j++)step45();
        }
        if(!se07_ready || DGET(dbus.fault)){finish(2);return;}
    }else if(R41(pi) && R41(sc.req)!=R41(sc.done) && (!R41(st.managed)||R41(st.job)!=8)){
        /* Same SE-07 owner, bounded slice. Retain every NCR handshake and delay. */
        unsigned from47=now();
        if(R41(stream67) && R41(st.managed))slice70(from47);
        for(unsigned j=0;j<128 && now()-from47<240 && se07_ready && !DGET(dbus.fault);j++){
            /* Leave room inside the same 240 us slice for one bounded
             * burst. Never delay an in-flight byte or bypass a guard. */
            if(j && scan45.dma66 && R41(stream67) && now()-from47>=(fast72()?48u:120u))break;
            step45();
            if(R41(sc.req)==R41(sc.done))break;
        }
        if(tr70.inside)stopSlice70(now());
        resume70=tr70.on && tr70.mode && scan45.dma66==2 && (scan45.n&511u);
        if(!se07_ready || DGET(dbus.fault)){finish(2);return;}
    }
    if(R41(pi) && R41(fdReq)!=R41(fdDone)){
        floppy46();
        if(!se07_ready || DGET(dbus.fault)){finish(2);return;}
        /* One field per poll. Every priority turn still passes through the
         * normal VIA, input, USB boost, PCM and storage service above. */
        if(take83()){
            drain70(p,64,80);
            priority_turn83=1;
            return;
        }
    }
    drain29(p);
    /* Adaptive only. Re-enter once after servicing the display, never
     * across a sector, discovery, peripheral request or a due deadline. */
    if(resume70 && se07_ready && DGET(dbus.ready) && !DGET(dbus.fault) &&
       !row26 && R41(stream67) && R41(st.managed) && scan45.job &&
       R41(sc.req)==scan45.job && R41(sc.done)!=scan45.job){
        T70.candidates++;
        unsigned stamp=now();
        if(spare70(stamp-tr70.last,due55(&cadence,stamp+200,last_start29),
            DGET(head29)!=DGET(tail29) || DGET(usb57)!=observed57,
            R41(st.control)||R41(st.job)==8||R41(fdReq)!=R41(fdDone)||
            getreq45()!=R41(scanDone)||R41(ro[0].request)!=R41(ro[0].done)||
            R41(ro[1].request)!=R41(ro[1].done)||R41(st.ping50)!=R41(st.ack50),
            sp32.setup,sp32.locked,sp32.pos>=HALF32,stamp-sp32.edge)){
            slice70(stamp);T70.extra++;
            step45();stopSlice70(now());
            if(!se07_ready || DGET(dbus.fault)){finish(2);return;}
        }
    }
}
#endif
void wt29_report(void){
#ifndef LIVE_FIXTURE
    kprintf("[CRT55] se09=%u prime=%u short=%u\n",DGET(cap55),DGET(prime55),DGET(short55));
#ifdef CRT59
    report59();
    kprintf("[CRT60] fast=%u early=%u\n",DGET(fast60),DGET(early60));
#endif
    mirror_report32();report71();
    if(R41(policy72))kprintf("[S72] policy=%u throughMask=%x writtenSectors=%u noSyncGroups=%u longTurns=%u overlapBlocked=%u\n",
        R41(policy72),R41(through72),R41(wrote72),R41(skips72),DGET(mon71.overrun),DGET(mon71.block72));
    if(R41(pi)){
        unsigned t52=DGET(trigger52);
        kprintf("[MAP52] first=%06x sound=%06x crt=%06x\n",t52,
            t52?0x3ffd00u:0x7ffd00u,t52?0x3fa700u:0x7fa700u);
    }
    if(R41(st.managed)){
        if(R41(mask61)||R41(usb61))
            kprintf("[RW66] mask=%x fd=%u under=%u failed=%u sc=%u saved=%u usb=%u sync=%u checked=%u\n",
                R41(mask61),R41(verified61[7]),R41(under61),R41(failed61),
                R41(verified61[0])+R41(verified61[1])+R41(verified61[2])+R41(verified61[3])+
                R41(verified61[4])+R41(verified61[5])+R41(verified61[6]),R41(scBatch61),R41(usbWrites61),R41(usbSync61),R41(usbVerified61));
        kprintf("[PD67] stream=%u bursts=%u/%u active_us=%u/%u peak_us=%u errors=%u offset=%u\n",
          R41(stream67),R41(bursts67[0]),R41(bursts67[1]),R41(us67[0]),R41(us67[1]),R41(peak67),R41(errors67),R41(fault67));
        kprintf("[PD66] read=%u write=%u in=%u out=%u wait=%u errors=%u state=%u basr=%x offset=%u\n",
          R41(bytes66[0]),R41(bytes66[1]),R41(jobs66[0]),R41(jobs66[1]),R41(wait66),R41(bad66),R41(step66),R41(bsr66),R41(offset66));
        if(R41(stream67)){
            unsigned m=R41(mode70);
#define V70(k) R41(bank70[m].k)
            kprintf("[S70] mode=%u want=%u busy=%u groups=%u bad=%u verified=%u wall=%u reg=%u drq=%u R/W/V=%u/%u/%u gap=%u max=%u adb/audio/crt=%u/%u/%u extra=%u/%u\n",
                m,R41(wanted70),R41(inflight70),V70(groups),V70(failed),V70(verified),V70(wallUs),V70(regUs),V70(drqUs),V70(readUs),V70(writeUs),V70(verifyUs),V70(gapUs),V70(maxGap),V70(adbUs),V70(audioUs),V70(crtUs),V70(extra),V70(candidates));
            if(V70(slow))kprintf("[TAIL70] mode=%u slow=%u id=%u lba=%u blocks=%u data-status=%u status-msg=%u msg-ack=%u ack-free=%u polls=%u maxGap=%u result=%u\n",m,V70(slow),V70(target),V70(lba),V70(sectors),V70(dataStatus),V70(statusMsg),V70(msgAck),V70(ackFree),V70(polls),V70(pollGap),V70(outcome));
#undef V70
#define A68(a,i) __atomic_load_n(&(a)[i],__ATOMIC_RELAXED)
#define FOUR68(a) A68(a,0),A68(a,2),A68(a,3),A68(a,4)
            kprintf("[SC68] read/write/sync/verify jobs=%u/%u/%u/%u us=%u/%u/%u/%u max=%u/%u/%u/%u\n",
                FOUR68(calls68),FOUR68(total68),FOUR68(long68));
#undef FOUR68
#undef A68
            kprintf("[REL69] busy=%u clears=%u late=%u timeouts=%u peak_us=%u sampled_lba=%u icr=%x basr=%x cbsr=%x\n",
                GET69(busy),GET69(clears),GET69(late),GET69(timeouts),GET69(peak),
                GET69(lba),GET69(icr),GET69(basr),GET69(sr));
            if(__atomic_load_n(&first68.ready,__ATOMIC_ACQUIRE)){
                kprintf("[FAIL68] id=%u lba=%u blocks=%u stage=%u reason=%u site=%u state=%u phase=%u cmd=%u bytes=%u dma=%u\n",
                    first68.id,first68.lba,first68.blocks,first68.stage,first68.why,first68.site,first68.state,
                    first68.phase,first68.cmd,first68.n,first68.dma);
                kprintf("[FAIL68] status=%x msg=%x cbsr=%x basr=%x wire=%u offset=%u job_us=%u stage_us=%u state_us=%u\n",
                    first68.status,first68.msg,first68.cbsr,first68.bsr,first68.wire,first68.offset,
                    first68.elapsed,first68.stageUs,first68.waitUs);
                if(first68.mismatch!=~0u)kprintf("[DIFF68] byte=%u expected=%x actual=%x\n",
                    first68.mismatch,first68.expected,first68.actual);
            }else kprintf("[FAIL68] none\n");
        }
        kprintf("[IO51] fdSense=%u senseUs=%u saved=%u skip=%u cuts=%u tcrSaved=%u\n",
            R41(st.sense51),R41(st.senseUs51),R41(st.saved51),DGET(tracks50.skipped51),DGET(tracks50.cut51),R41(st.phaseSaved51));
        if(DGET(tracks50.fail51)){
            unsigned g=DGET(tracks50.failGoal51);
            kprintf("[FD51] first lba=%u requested=%u/%u/%u headers=%x decoded=%x bad=%u result=%u\n",
               DGET(tracks50.failLba51),g>>16,(g>>8)&255,g&255,DGET(tracks50.failHeaders51),DGET(tracks50.failData51),DGET(tracks50.failBad51),DGET(tracks50.failCode51));
        }
    }
    if(R41(st.managed))kprintf("[IO50] scsi commands=%u filled=%u hits=%u ticks=%u floppy extra=%u holds=%u\n",
      R41(st.scCmd50),R41(st.scFill50),R41(st.scHit50),R41(st.scPhase50),R41(st.fdExtra50),R41(st.hold50));
#ifdef D23_SIM
    sim_stats26();
    if(R41(st.managed))kprintf("SIM50 jack frames=%u gate=%u\n",R41(st.frames50),R41(st.live50));
    if(R41(st.managed))kprintf("SIM49 mask=%u seen=%u sides=%u reads=%u/%u/%u/%u/%u err=%u/%u hit=%u motor=%u\n",
        R41(st.attached),R41(st.present),R41(st.sides),R41(st.readCount[2]),R41(st.readCount[3]),
        R41(st.readCount[4]),R41(st.readCount[5]),R41(st.readCount[7]),R41(st.errors),R41(sc.errors),R41(st.hits),R41(fd.motor));
#endif
#endif
    unsigned t=DGET(tail29),h=DGET(head29);
    kprintf("[WT29] on=%u traps=%u posted=%u delivered=%u pending=%u peak=%u repeat=%u same=%u repair=%u full=%u fallback=%u last_us=%u max_us=%u slow=%u\n",
        DGET(online29),DGET(dbus.traps29),h,t,h-t,DGET(dbus.maxwords),DGET(dbus.unchanged29),DGET(dbus.same29),DGET(dbus.repair29),DGET(dbus.back29),DGET(dbus.fallback29),DGET(dbus.elapsed),DGET(dbus.slowest),DGET(dbus.slow29));
    kprintf("[CRT57] combined=%u skipped=%u usb=%u boost=%u\n",DGET(combined57),DGET(avoided57),DGET(usb57),DGET(boost57));
    kprintf("[CRT56] slices=%u entries=%u max_us=%u mouse_n=%u mouse_sum_us=%u over20ms=%u\n",
        DGET(slices56),DGET(words56),DGET(maxSlice56),DGET(mouseN56),DGET(mouseSum56),DGET(mouseOver56));
    if(se89() && !request89){
        kprintf("[ADB89] ready=%u fault=%u phase=%u polls_k_m=%u/%u packets_k_m=%u/%u empty_or_discard_k_m=%u/%u guest_k_m=%u/%u overflow_k_m=%u/%u\n",
            DGET(dbus.ready),DGET(dbus.fault),DGET(dbus.atphase),DGET(dbus.keys),DGET(dbus.mice),
            DGET(recv89[0]),DGET(recv89[1]),DGET(blank89[0]),DGET(blank89[1]),
            DGET(reply89[0]),DGET(reply89[1]),DGET(drop89[0]),DGET(drop89[1]));
        static unsigned sampled;
        if(!sampled && DGET(dbus.mice)>0 && DGET(dbus.keys)>0){
            sampled=1;__atomic_store_n(&report89,1,__ATOMIC_RELEASE);
        }
    }
    kprintf("[INPUT29] keys=%u mice=%u packets=%u max_key_us=%u max_mouse_us=%u last_us=%u ticks=%u\n",
        DGET(dbus.keys),DGET(dbus.mice),DGET(dbus.packets),DGET(dbus.keygap29),DGET(dbus.mousegap29),DGET(dbus.lastgap29),DGET(frame29));
}
