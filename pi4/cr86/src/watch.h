/* MPL-2.0. Core 1 only. No logger, network, mailbox calls or GPIO accesses.
 * The first event is published to the report core. No HDMI overlay.
 * A sample is observational, not a transaction across the other cores. */
#include "diag41.h"
struct sample23 {
    unsigned obs,ms,bus,svc,pc,tick,irq,valid,fatal,work,op,last,wr,rd,via,keys,mice,packets,dev,phase,peak,bad,why;
    uint64_t ins;
    const char *step,*where;
};
static const char *dwhy(unsigned w){
 static const char *const a[]={"ok","cycle","addr","busy","status","data","unstable","compare","talk","start","clock","dir","page","vblank"};
 return w<14?a[w]:"?";
}
static struct sample23 first23,prev23;
static const char *trigger23;
static unsigned aged[4],ready23;
static unsigned delta23(unsigned a,unsigned b){return a-b;}
static void observe23(struct sample23 *t){
    struct sample23 *p=&prev23;
    unsigned span=delta23(t->ms,p->ms);
    int moved[]={p->bus!=t->bus,p->svc!=t->svc,p->ins!=t->ins,p->tick!=t->tick};
    for(unsigned i=0;i<4;i++){
      if(p->obs && moved[i])ready23|=1u<<i;
      if(!p->obs || moved[i])aged[i]=0;
      else if(aged[i]<3600000)aged[i]+=span;
    }
    const char *why=0;
    if(t->why)why=dwhy(t->why);
    else if(t->fatal)why="FATAL";
    else if((ready23&1) && aged[0]>=1000)why="BUS";
    else if((ready23&2) && aged[1]>=1000)why="SVC";
    else if((ready23&12)==12 && aged[2]>=2000 && aged[3]>=2000)why="CPU";
    else if((ready23&8) && t->valid && aged[3]>=3000)why="TICK";
    if(!__atomic_load_n(&trigger23,__ATOMIC_ACQUIRE) && why){
      if(R41(pi) && R41(st.managed)){
          W41(f77.watchPc,t->pc);W41(f77.watchOp,t->op);W41(f77.watchBus,t->bus);
          W41(f77.watchSvc,t->svc);W41(f77.watchLba,R41(sc.lba));
          W41(f77.watchReq,R41(sc.req));W41(f77.watchDone,R41(sc.done));
          W41(f77.watchPhase,R41(f77.phase));
          __atomic_store_n(&d41.f77.watch,t->obs,__ATOMIC_RELEASE);
      }
      first23=*t;__atomic_store_n(&trigger23,why,__ATOMIC_RELEASE);

    }
    *p=*t;
}
static void report_first27(void){
 const char *why=__atomic_load_n(&trigger23,__ATOMIC_ACQUIRE);
 if(why)kprintf("[FIRST27] %s at %u ms pc=%08x op=%08x bad=%08x dev=%u phase=%u\n",
   why,first23.ms,first23.pc,first23.op,first23.bad,first23.dev,first23.phase);
 else kprintf("[FIRST27] none\n");
 if(R41(pi)&&R41(st.managed)&&(R41(f77.seq)||R41(f77.first)||R41(f77.watch)||R41(st.present))){
   kprintf("[FD84] scans=%u late=%u ready_max_us=%u post_us=%u pending=%x seen=%x\n",
            R41(scans84),R41(late84),R41(readyMax84),R41(post84),R41(pending84),R41(seen84));
   kprintf("[FD83] priority=%u yield=%u gaps=%u sum_us=%u max_us=%u over625=%u groups=%u fields=%u checks=%u errors=%u\n",
                R41(priority83),R41(yield83),R41(gaps83),R41(sum83),R41(max83),R41(over83),
                R41(f77.groups82),R41(f77.fields82),R41(f77.checks82),R41(f77.errors82));
   kprintf("[FD77] hd=%u mfm=%u crcBad=%u tagReuse=%u unchanged=%u req=%u done=%u job=%u lba=%u phase=%u progress=%u flush=%u eject=%u unsafe=%u busy=%u timeoutEpoch=%u\n",
      R41(f77.hd),R41(f77.mfmRead),R41(f77.crcBad),R41(f77.tags),R41(f77.skips),R41(sc.req),R41(sc.done),R41(st.job),R41(sc.lba),R41(f77.phase),R41(f77.progress),R41(f77.flush),R41(f77.eject),R41(f77.unsafe),R41(f77.busy),R41(f77.timeout));
   kprintf("[SW78] pulse=%u removed=%u fail=%u state=%u result=%u hold=%u acq=%u fifo=%u signal=%u err=%x short=%u idCRC=%u dataCRC=%u hwCRC=%u\n",
      R41(f77.pulses),R41(f77.removed),R41(f77.eFail),R41(f77.eState),R41(f77.eResult),R41(f77.holdUs),
      R41(f77.acq),R41(f77.fifo),R41(f77.signal),R41(f77.lastErr),R41(f77.shortField),R41(f77.idCrc),R41(f77.dataCrc),R41(f77.hwCrc));
   if(R41(f77.enters))kprintf("[MF79] miss=%u partial=%u at=%u hs=%x err=%x elapsed=%u wrong=%u byte=%x firstUs=%u peakUs=%u totalUs=%u pairs=%u\n",
      R41(f77.noMark),R41(f77.partial),R41(f77.stopAt),R41(f77.stopHs),R41(f77.stopErr),R41(f77.stopUs),R41(f77.wrongMark),R41(f77.markByte),R41(f77.markUs),R41(f77.peakUs),R41(f77.fieldUs),R41(f77.pairs));
   if(R41(f77.batches81))kprintf("[MF81] batches=%u extra=%u cut=%u\n",R41(f77.batches81),R41(f77.extra81),R41(f77.cut81));
   if(R41(f77.enters))kprintf("[MF80] armUs=%u maxArmUs=%u budgetUs=%u lateA1=%u noRoom=%u finalFault=%u\n",
      R41(f77.armUs),R41(f77.maxArmUs),R41(f77.budgetUs),R41(f77.lateA1),R41(f77.noRoom),R41(f77.finalFault));
   if(R41(f77.first))kprintf("[FD77] first=%u epoch=%u lba=%u track=%u side=%u sector=%u phase=%u\n",
     R41(f77.first),R41(f77.failedEpoch),R41(f77.failedLba),R41(f77.failedTrack),R41(f77.failedSide),R41(f77.failedSector),R41(f77.failedPhase));
 }
}
void d_watch(void){
    static uint64_t next,start,rate;
    static unsigned obs;
    uint64_t stamp;
    __asm__ volatile("mrs %0, cntpct_el0":"=r"(stamp));
    if(stamp<next)return;
    if(!rate){__asm__ volatile("mrs %0, cntfrq_el0":"=r"(rate));if(!rate)return;}
    next=stamp+rate/5;
    if(!__atomic_load_n(&d_rows,__ATOMIC_ACQUIRE))return;
    if(!obs)start=stamp;
    struct sample23 t={0};
    t.ms=(unsigned)(((stamp-start)*1000)/rate);t.obs=++obs;
    t.svc=DGET(dsvc.loops);t.step=DGET(dsvc.step);
    t.bus=DGET(dbus.loops);t.work=DGET(dbus.work);
    t.why=__atomic_load_n(&dbus.fault,__ATOMIC_ACQUIRE);
    t.bad=DGET(dbus.bad);t.op=DGET(dbus.active);t.last=DGET(dbus.last);
    t.wr=DGET(dbus.wr);t.rd=DGET(dbus.rd);t.via=DGET(dbus.via);
    t.keys=DGET(dbus.keys);t.mice=DGET(dbus.mice);t.packets=DGET(dbus.packets);
    t.dev=t.why?DGET(dbus.atdev):DGET(dbus.dev);t.phase=t.why?DGET(dbus.atphase):DGET(dbus.phase);
    t.peak=DGET(dbus.peak);
    struct d_cpu c={0};d_guest(&c);
    t.ins=c.ins;t.pc=c.pc;t.tick=c.tick;t.valid=c.valid;t.irq=c.irq;t.fatal=c.fatal;t.where=c.where;
#ifdef D23_SIM
    extern void sim_guest(uint64_t *,unsigned *);
    sim_guest(&t.ins,&t.tick);
#endif
    observe23(&t);
}
