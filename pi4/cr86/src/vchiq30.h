/* SPDX-License-Identifier: MPL-2.0
 * Pi 4 Solo only. Dedicated polled VCHIQ slave, AUDS v2 inline PCM.
 * Protocol references in NOTES.md. Core 1 is the only host writer.
 * Emu68 is big endian. All published fields and audio are little endian. */
#include "mmu.h"
#include "A64.h"

extern int psmac_board_type(void);
enum { QPAGE=4096, QSLOTS=65, QBYTES=BLK*4, QLIMIT=6*QBYTES,
       QCONNECT=1,QOPEN=2,QACK=3,QCLOSE=4,QDATA=5 };
enum { QOFF, QMASTER, QHELLO, QSERVICE, QCONTROL, QCONFIG, QPLAY, QDEAD, QCLOSING };
/* Slot-zero offsets in units of u32. Each shared side contains 93 words. */
enum { VC=8, ARM=101, TRIG=4, POS=7, REC=8, FREE=11, RING=18 };
#define QCOOKIE1 0x42434d41u
#define QCOOKIE2 0x44415441u
#define QSYNC() __asm__ volatile("dmb sy" ::: "memory")
#define QPUBLISH() __asm__ volatile("dsb sy" ::: "memory")
static uint32_t qpool[(QSLOTS+2)*1024] __attribute__((aligned(4096)));
static volatile uint32_t *const qmem=(volatile uint32_t *)0xffffffe600000000ull;
static struct {
    uint32_t phase,reason,route,port,tx,rx,recycled;
    uint32_t queued,high,issued,complete,empty,pressure,flags,errors;
    uint32_t service,rxmsgs,doorbells,peak_l,peak_r,nonzero,tone;
    uint64_t stamp,progress;
    uint32_t tries,discard,late,why,waiting,resumed,credited,markers;
    uint32_t last_raw,last_bad;
    /* First flagged completion, published once for the reporting core. */
    struct {
        uint32_t valid,id,len,rx,queued,sent,done,epoch,msg[5];
    } first;
} q30;
static inline unsigned qget(unsigned i){return LE32(qmem[i]);}
static inline void qput(unsigned i,unsigned x){qmem[i]=LE32(x);}
static int qstop(unsigned why){
    unsigned phase=q30.phase;
    if(phase==QDEAD)return 0;
    q30.reason=why;q30.errors++;
    q30.phase=QDEAD;
    out_kind=OUT_OFF;
    if(card){card->out_kind=0;card->out_rate=0;}
    if(str){str->out_kind=0;str->out_rate=0;}
    kprintf("[VC31] stopped stage=%u reason=%u outstanding=%u\n",phase,why,q30.queued);
    return 0;
}
static void qstage(unsigned s){q30.stamp=now();q30.phase=s;}
static void qsignal(unsigned event){
    QSYNC();qput(VC+event+1,1);QPUBLISH();
    if(qget(VC+event)){
        q30.doorbells++;
#ifndef D23_SIM
        wr(0x3f00b848u,0); /* VC doorbell 2 */
#endif
    }
}
#ifndef D23_SIM
/* Single property, private whole cache line. No peripheral writes in simulation. */
static uint32_t qbox[16] __attribute__((aligned(64)));
static int qmail(uint32_t busaddr){
    uintptr_t pa=mmu_virt2phys((uintptr_t)qbox);
    if(!pa || pa>=0x40000000u || (pa&63))return 0;
    unsigned msg=(uint32_t)pa|0xc0000008u;
    qbox[0]=LE32(28);qbox[1]=0;qbox[2]=LE32(0x48010);
    qbox[3]=LE32(4);qbox[4]=0;qbox[5]=LE32(busaddr);qbox[6]=0;
    arm_flush_cache((uintptr_t)qbox,sizeof qbox);
    uint64_t start=now(),limit=hz()/4;
    while(!spinlock_try_acquire(&vc_mbox_lock))
        if(now()-start>=limit)return 0;
    int got=0;
    while(rd(0x3f00b8b8u)&0x80000000u)
        if(now()-start>=limit)goto unlock;
    wr(0x3f00b8a0u,msg);
    while(now()-start<limit){
        if(!(rd(0x3f00b898u)&0x40000000u) && rd(0x3f00b880u)==msg){got=1;break;}
    }
unlock:
    spinlock_release(&vc_mbox_lock);
    arm_dcache_invalidate((uintptr_t)qbox,sizeof qbox);
    return got && LE32(qbox[0])==28 && LE32(qbox[1])==0x80000000u &&
        LE32(qbox[2])==0x48010 && LE32(qbox[4])==0x80000004u && !qbox[5];
}
#endif
extern void live_start32(void);
extern void live_pcm32(const int16_t *,unsigned);
static int mirror32;
static int qstart(void){
    const char *mirror=psmac_option("mac.semirror");
    mirror32=mirror && !__builtin_strcmp(mirror,"on");
    if(mirror32)live_start32();
    const char *port=psmac_option("mac.vchiqport");
    if(port && ((port[0]!='0' && port[0]!='1') || port[1]))return qstop(1);
    q30.route=port && *port=='1'?3:2;
    uintptr_t va=(uintptr_t)qpool,pa=mmu_virt2phys(va);
    if((va&4095) || (pa&4095) || !pa || pa>0x40000000u-sizeof qpool)return qstop(2);
    for(unsigned off=0;off<sizeof qpool;off+=4096)
        if(mmu_virt2phys(va+off)!=pa+off)return qstop(2);
    /* Dedicated whole pages. Do not invalidate cache lines shared with VC
       after registration. A dead channel keeps this reservation until power-off. */
    /* No cached references to the reserved backing pages after this point.
       Use a fresh TTBR1 range, never split a running kernel text mapping. */
    arm_flush_cache(va,sizeof qpool);
    arm_dcache_invalidate(va,sizeof qpool);
    va=(uintptr_t)qmem;
    for(unsigned off=0;off<sizeof qpool;off+=4096)
        if(mmu_virt2phys(va+off)!=~(uintptr_t)0)return qstop(22);
    mmu_map(pa,va,sizeof qpool,MMU_ISHARE|MMU_ACCESS|MMU_ATTR_UNCACHED,0x60);
    for(unsigned off=0;off<sizeof qpool;off+=4096)
        if(mmu_virt2phys(va+off)!=pa+off)return qstop(2);
    for(unsigned i=0;i<sizeof qpool/4;i++)qmem[i]=0;
    uint32_t base=(uint32_t)pa|0xc0000000u;
    qput(0,0x56434849);qput(1,0x00030008);qput(2,1288);
    qput(3,QPAGE);qput(4,128);qput(5,64);
    qput(6,base+QSLOTS*QPAGE);qput(7,64);
    qput(VC+1,2);qput(VC+2,32);qput(VC+3,1);
    qput(ARM+1,34);qput(ARM+2,64);qput(ARM+3,33);
    for(unsigned i=0;i<31;i++)qput(ARM+RING+i,i+34);
    qput(ARM+FREE,31);qput(ARM+16,1);qput(ARM+82,11);
    QSYNC();qput(ARM,1);QPUBLISH();
#ifdef D23_SIM
    kprintf("[VC31] SIM shared=%08x\n",(unsigned)pa);
#else
    if(!qmail(base))return qstop(3);
#endif
    qstage(QMASTER);
    kprintf("[VC31] waiting for firmware HDMI%u stereo 48000 tone=%u\n",q30.route-2,test_secs);
    return 1;
}
/* Reservation is ahead of the mixer. A stalled firmware consumes no new
   samples. tx and rx are modulo 2^32 byte positions, not ring indices. */
static unsigned qspan(unsigned pos,unsigned len){
    unsigned span=(len+15u)&~7u, room=4096-(pos&4095);
    return span<=room?span:room+span;
}
static int qroom(unsigned bytes){
    unsigned pos=q30.tx,idx=pos>>12,avail=(qget(ARM+FREE)-idx)&0xfffffu;
    QSYNC();
    if(avail>31)return qstop(4);
    unsigned need=((pos&4095)+bytes+4095)>>12;
    if(avail<need){q30.pressure++;return 0;}
    for(unsigned i=0;i<need;i++){
        unsigned page=qget(ARM+RING+((idx+i)&63));
        if(page<34 || page>64)return qstop(5);
    }
    return 1;
}
static void qsend(unsigned id,const uint32_t *payload,unsigned bytes){
    unsigned pos=q30.tx,slot=qget(ARM+RING+((pos>>12)&63));
    unsigned w=slot*1024+((pos&4095)>>2),span=(bytes+15u)&~7u;
    unsigned left=4096-(pos&4095);
    if(span>left){
        qput(w,0);qput(w+1,left-8);pos+=left;
        w=qget(ARM+RING+((pos>>12)&63))*1024;
    }
    qput(w,id);qput(w+1,bytes);
    for(unsigned i=0;i<bytes/4;i++)qmem[w+2+i]=payload[i];
    if(bytes&4)qmem[w+2+bytes/4]=0;
    q30.tx=pos+span;
}
static void qcommit(void){
    QSYNC();qput(ARM+POS,q30.tx);qsignal(TRIG);
}
static void qcmd(unsigned op,unsigned a,unsigned b,unsigned c,unsigned e){
    uint32_t w[]={LE32(op),LE32(a),LE32(b),LE32(c),LE32(e)};
    qsend((QDATA<<24)|(1u<<12)|q30.port,w,20);
}
/* Keep valid slots and the VCHIQ connection alive across AUDS restarts.
 * A new second cookie fences old completions. Never move either queue
 * cursor or infer playback from an unvalidated byte count. */
static unsigned qcookie(void){return QCOOKIE2+q30.tries;}
static void qcapture(unsigned id,unsigned w,unsigned bytes){
    if(__atomic_load_n(&q30.first.valid,__ATOMIC_RELAXED))return;
    q30.first.id=id;q30.first.len=bytes;q30.first.rx=q30.rx;
    q30.first.queued=q30.queued;q30.first.sent=q30.issued;
    q30.first.done=q30.complete;q30.first.epoch=q30.tries;
    for(unsigned i=0;i<5;i++)q30.first.msg[i]=bytes>=4*(i+1)?qget(w+i):0;
    __atomic_store_n(&q30.first.valid,1,__ATOMIC_RELEASE);
}
static int qrestart(unsigned why){
    if(q30.tries>=2)return qstop(why);
    if(!qroom(64))return qstop(6);
    q30.why=why;
    q30.tries++;
    q30.waiting=1;
    qcmd(7,0,0,0,0); /* STOP, no drain */
    qcmd(5,0,0,0,0); /* CLOSE, await RESULT before re-opening */
    qcommit();qstage(QCLOSING);
    return 1;
}
static int qopen_audio(void){
    if(!qroom(96))return qstop(6);
    qcmd(4,0,0,0,0);qcmd(3,0,q30.route,0,0);
    qcommit();qstage(QCONTROL);return 1;
}
static int qhandle(unsigned id,unsigned w,unsigned bytes){
    unsigned type=id>>24,src=(id>>12)&4095,dst=id&4095;
    if(type==0 || type==13 || type==14)return 1;
    if(type==12){
        if(!qroom(8))return qstop(6);
        qsend(14u<<24,0,0);qcommit();return 1;
    }
    if(type==QCLOSE)return qstop(7);
    if(type==QCONNECT && q30.phase==QHELLO){
        uint32_t req[]={LE32(0x41554453),LE32(1),LE32(0x00020002)};
        if(!qroom(24))return qstop(6);
        qsend((QOPEN<<24)|4096,req,12);qcommit();qstage(QSERVICE);return 1;
    }
    if(dst!=1)return qstop(8);
    if(type==QACK && q30.phase==QSERVICE){
        if(bytes<2 || (qget(w)&65535)<2)return qstop(9);
        q30.port=src;q30.service=qget(w)&65535;
        return qopen_audio();
    }
    if(type!=QDATA || src!=q30.port || bytes<8)return qstop(10);
    unsigned op=qget(w),n=qget(w+1);
    if(!op){
        if(n)return qstop(11);
        if(q30.phase==QCLOSING){
            /* Old outstanding bytes are discarded, never reported as played. */
            q30.discard+=q30.queued/4;q30.queued=0;
            return qopen_audio();
        }
        if(!qroom(64))return qstop(6);
        if(q30.phase==QCONTROL){
            qcmd(2,2,48000,16,0);qcommit();qstage(QCONFIG);return 1;
        }
        if(q30.phase==QCONFIG){
            qcmd(6,0,0,0,0);qcommit();qstage(QPLAY);q30.progress=now();
            /* Only advertise this device to Mac applications after CONFIG succeeds. */
            if(card){card->out_rate=48000;QSYNC();card->out_kind=PSMB_SND_OUT_HDMI;}
            if(str){str->out_rate=48000;QSYNC();str->out_kind=PSMB_SND_OUT_HDMI;}
            kprintf("[VC31] AUDS v%u HDMI%u started 48000 Hz s16le\n",q30.service,q30.route-2);
            return 1;
        }
        return qstop(12);
    }
    if(op!=1 || bytes<16)return qstop(13);
    if(n&0xc0000000u)qcapture(id,w,bytes);
    if(qget(w+2)!=QCOOKIE1)return qstop(13);
    unsigned epoch=qget(w+3)-QCOOKIE2;
    if(epoch<q30.tries){q30.late++;return 1;}
    if(epoch!=q30.tries || q30.phase!=QPLAY)return qstop(13);
    if(n&0xc0000000u){
        /* The top bits are unknown on the physical board. A bounded
           aligned low count is a candidate credit, not proof of output.
           A flag alone returns no credit and cannot extend the watchdog. */
        q30.flags++;q30.last_raw=n;q30.waiting=1;
        n&=0x3fffffffu;
        if(!n){q30.markers++;return 1;}
        if((n&3) || n>q30.queued){
            q30.last_bad=q30.last_raw;
            return qrestart(14);
        }
        q30.credited+=n/4;
    }else{
        if(!n || (n&3) || n>q30.queued)return qstop(15);
        if(q30.waiting){q30.resumed++;q30.waiting=0;}
    }
    q30.queued-=n;q30.complete+=n/4;q30.progress=now();
    if(!q30.queued)q30.empty++;
    if(test_secs && !q30.tone && q30.complete>=test_secs*48000u){
        q30.tone=1;
        kprintf("[VC31] tone completed frames=%u L440 R660\n",q30.complete);
    }
    return 1;
}
static int qreceive(void){
    qput(ARM+TRIG+1,0);qput(ARM+REC+1,0);QSYNC();
    unsigned end=qget(VC+POS);QSYNC();
    if(end-q30.rx>31*4096u)return qstop(16);
    for(unsigned step=0;step<16 && end!=q30.rx;step++){
        unsigned pos=q30.rx,slot=qget(VC+RING+((pos>>12)&63));
        if(slot<2 || slot>32 || end-pos<8)return qstop(17);
        unsigned h=slot*1024+((pos&4095)>>2);
        unsigned n=qget(h+1),span=(n+15u)&~7u;
        if(n>4088 || span>4096-(pos&4095) || span>end-pos)return qstop(18);
        q30.rxmsgs++;
        if(!qhandle(qget(h),h+2,n))return 0;
        q30.rx+=span;
        if(!(q30.rx&4095)){
            unsigned tail=qget(VC+FREE);
            QSYNC();qput(VC+RING+(tail&63),slot);
            QSYNC();qput(VC+FREE,tail+1);qsignal(REC);
            q30.recycled++;
        }
    }
    return 1;
}
static int qpoll(void){
    if(q30.phase==QMASTER){
        if(qget(VC)){
            QSYNC();
            if(qget(VC+1)!=2 || qget(VC+2)!=32 || qget(VC+3)!=1 ||
               (qget(1)&65535)<3 || qget(1)>>16>8 || !qroom(8))return qstop(19);
            qsend(QCONNECT<<24,0,0);qcommit();qstage(QHELLO);
        }
    }
    if(q30.phase>QMASTER && !qreceive())return 0;
    if(q30.phase!=QPLAY){
        if(now()-q30.stamp>hz()*2)return qstop(20);
        return 0;
    }
    if(now()-q30.progress>hz()/2)return qrestart(21);
    if(q30.queued>QLIMIT-QBYTES)return 0;
    unsigned l=qspan(q30.tx,20);
    if(!qroom(l+qspan(q30.tx+l,QBYTES)))return 0;
    static union {int16_t pcm[2*BLK];uint32_t words[BLK];} block;
    block54();
    fill(0,block.pcm);
    if(mirror32)live_pcm32(block.pcm,BLK);
    for(unsigned i=0;i<BLK;i++){
        int a=(int16_t)__builtin_bswap16((uint16_t)block.pcm[2*i]);
        int b=(int16_t)__builtin_bswap16((uint16_t)block.pcm[2*i+1]);
        unsigned x=a<0?-a:a,y=b<0?-b:b;
        if(x>q30.peak_l)q30.peak_l=x;
        if(y>q30.peak_r)q30.peak_r=y;
        if(x|y)q30.nonzero++;
    }
    qcmd(8,QBYTES,QCOOKIE1,qcookie(),4000u<<16);
    qsend((QDATA<<24)|4096u|q30.port,block.words,QBYTES);
    q30.queued+=QBYTES;q30.issued+=BLK;
    if(q30.queued>q30.high)q30.high=q30.queued;
    qcommit();return 1;
}
static void qreport(void){
    if(!q30.phase)return;
    kprintf("[VC31] stage=%u fail=%u HDMI%u sent=%u done=%u queued=%u peak=%u empty=%u blocked=%u flags=%u recycled=%u doorbells=%u L=%u R=%u active=%u tone=%u\n",
        q30.phase,q30.reason,q30.route-2,q30.issued,q30.complete,q30.queued/4,
        q30.high/4,q30.empty,q30.pressure,q30.flags,q30.recycled,q30.doorbells,
        q30.peak_l,q30.peak_r,q30.nonzero,q30.tone);
    if(__atomic_load_n(&q30.first.valid,__ATOMIC_ACQUIRE)){
        kprintf("[VC31-FIRST] id=%08x len=%u rx=%u epoch=%u op=%08x raw=%08x c1=%08x c2=%08x tail=%08x sent=%u done=%u queuedB=%u\n",
            q30.first.id,q30.first.len,q30.first.rx,q30.first.epoch,
            q30.first.msg[0],q30.first.msg[1],q30.first.msg[2],q30.first.msg[3],
            q30.first.msg[4],q30.first.sent,q30.first.done,q30.first.queued);
    }
    if(q30.flags || q30.tries)
        kprintf("[VC31-REC] last=%08x bad=%08x credited=%u markers=%u restarted=%u why=%u discarded=%u stale=%u waiting=%u resumed=%u\n",
            q30.last_raw,q30.last_bad,q30.credited,q30.markers,q30.tries,
            q30.why,q30.discard,q30.late,q30.waiting,q30.resumed);
}
