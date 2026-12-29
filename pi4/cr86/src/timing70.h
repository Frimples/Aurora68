/* MPL-2.0. Private to the only wire owner. Timestamps in wrapping us.
 * Sample only outside bus primitives. No log or allocation in a transfer. */
static struct {
    struct bank70 d;
    unsigned on,mode,gap,last,miss,drq,data,status,msg,ack,waiting,poll,inside,start;
} tr70;
#define T70 tr70.d
static void max70(unsigned *x,unsigned n){if(n>*x)*x=n;}
static void idle70(void){
    if(!R41(pi)||!R41(stream67)||!R41(st.managed)||tr70.on||
       R41(wanted70)==R41(mode70)||!se07_ready||DGET(dbus.fault)||!DGET(dbus.ready)||
       R41(sc.req)!=R41(sc.done)||R41(fdReq)!=R41(fdDone)||
       R41(st.control)||R41(scanReq)!=R41(scanDone))return;
    unsigned w=R41(wanted70);
    if(w<=1 && w!=R41(mode70)){W41(mode70,w);I41(changes70);}
}
static void begin70(unsigned id,unsigned lba){
    if(!R41(stream67)||!R41(st.managed)||!R41(pi))return;
    tr70.d=(struct bank70){.target=id,.lba=lba};
    tr70.mode=R41(mode70);tr70.on=1;
    tr70.gap=tr70.miss=tr70.waiting=0;
    W41(inflight70,1);
}
static void slice70(unsigned t){
    tr70.start=t;tr70.inside=1;
    if(tr70.on && tr70.gap){
        unsigned n=t-tr70.last;
        T70.gaps++;T70.gapUs+=n;max70(&T70.maxGap,n);tr70.gap=0;
    }
}
static void stopSlice70(unsigned t){
    if(tr70.inside && tr70.on){
        unsigned n=t-tr70.start;
        T70.slices++;T70.over240+=n>240;max70(&T70.maxSlice,n);
        tr70.gap=1;tr70.last=t;
    }
    tr70.inside=0;
}
static void drq70(unsigned ready){
    if(!tr70.on)return;
    if(!ready){
        T70.drqMiss++;
        if(!tr70.miss){tr70.drq=now();tr70.miss=1;}
    }else if(tr70.miss){T70.drqUs+=now()-tr70.drq;tr70.miss=0;}
}
static void burstTime70(unsigned stage,unsigned n,unsigned us,unsigned last){
    if(!tr70.on)return;
    if(stage==2){T70.writeBytes+=n;T70.writeUs+=us;if(last)tr70.data=now();}
    else if(stage==4){T70.verifyBytes+=n;T70.verifyUs+=us;}
    else {T70.readBytes+=n;T70.readUs+=us;}
}
static void ack70(unsigned span){
    if(!tr70.on)return;
    tr70.ack=tr70.poll=now();tr70.waiting=1;
    T70.sectors=span;T70.dataStatus=tr70.status-tr70.data;
    T70.statusMsg=tr70.msg-tr70.status;T70.msgAck=tr70.ack-tr70.msg;
}
static void poll70(void){
    if(!tr70.waiting || !tr70.on)return;
    unsigned t=now();max70(&T70.pollGap,t-tr70.poll);tr70.poll=t;T70.polls++;
}
static void free70(unsigned outcome){
    if(!tr70.on||!tr70.waiting)return;
    tr70.waiting=0;T70.ackFree=tr70.poll-tr70.ack;
    if(outcome!=1)T70.ackFree=now()-tr70.ack;
    T70.outcome=outcome;T70.maxPoll=T70.pollGap;
    if(outcome==1){T70.releases++;T70.releaseUs=T70.maxRelease=T70.ackFree;}
    if(outcome!=1||T70.ackFree>=1000){T70.slow=1;}
}
static void finish70(unsigned result,unsigned elapsed,unsigned verified){
    if(!tr70.on)return;
    free70(result);stopSlice70(now());
    if(tr70.miss)T70.drqUs+=now()-tr70.drq;
    T70.groups=1;T70.failed=result!=1;T70.verified=verified;T70.wallUs=elapsed;
    unsigned m=tr70.mode;
    __atomic_fetch_add(&d41.seq70,1,__ATOMIC_ACQ_REL);
#define ADD70(k) W41(bank70[m].k,R41(bank70[m].k)+T70.k);
    SUM70(ADD70)
#undef ADD70
#define PEAK70(k) if(T70.k>R41(bank70[m].k))W41(bank70[m].k,T70.k);
    MAX70(PEAK70)
#undef PEAK70
#define KEEP70(k) W41(bank70[m].k,T70.k);
    if(T70.slow){TAIL70(KEEP70)}
#undef KEEP70
    tr70.on=0;W41(inflight70,0);
    __atomic_fetch_add(&d41.seq70,1,__ATOMIC_RELEASE);
}
/* One optional extension only inside a sector, with fresh service checks.
 * After the ordinary CRT drain. No hard time bound on hardware DRQ. */
static int spare70(unsigned elapsed,int adb,int crt,int work,int speaker,int locked,int filled,unsigned phase){
    if(elapsed>=240 || adb || crt || work)return 0;
    return !speaker || (locked && filled && (phase<7750 || (phase>=8400 && phase<15500)));
}

