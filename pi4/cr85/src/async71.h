/* MPL-2.0. Pi 4/SE-10. The service core remains the only GPIO owner.
 * Return at a completed VIA cycle. Never return between recognizing SR-ready
 * and consuming that byte, or between reading it and launching the next phase. */
enum { PENDING71=2 };
static struct {
    unsigned active,start,since,discard,data,skip;
} adb71;
static struct {
    unsigned configured,started,done,empty,flags,yields,timeouts,overrun;
    unsigned win73[2],good73[2],slow73[2],cuts73,grows73,block72,control,bytes,checks,notReady,overlap,maxWork,maxTalk,groupTalks;
} mon71;
int live_pending71(void){return adb71.active && DGET(state)==1;}
static int enabled71(void){
    if(!R41(pi)||!R41(stream67)||!R41(st.managed)||!DGET(online29))return 0;
    if(!mon71.configured){
        extern const char *psmac_option(const char *);
        const char *v=psmac_option("mac.adb71");
        DSET(mon71.configured,v && !__builtin_strcmp(v,"off")?1:
              v && !__builtin_strcmp(v,"control")?2:3);
    }
    return mon71.configured!=1;
}
/* During an outstanding shift allow one command handshake OR one confirmed
 * data window. No sector crossings, release processing,
 * new operations, cursor bypass, or retries. Slow turns suspend lending.
 * A hardware bus fault is still fatal, as on the normal transport. */
static unsigned deferredWrites74;
static int lend71(void){
    if(adb71.skip || mon71.block72 || !tr70.on || tr70.inside || !scan45.job ||
       !se07_ready || row26 || DGET(dbus.fault) || !DGET(dbus.ready) ||
       !R41(pi) || !R41(stream67) || !R41(st.managed) || !DGET(online29) ||
       R41(sc.req)!=scan45.job || R41(sc.done)==scan45.job ||
       R41(st.job)!=scan45.id+1 || R41(st.control) || scan45.capacity!=2 ||
       getreq45()!=R41(scanDone) || R41(fdReq)!=R41(fdDone) ||
       R41(st.ping50)!=R41(st.ack50) || R41(ro[0].request)!=R41(ro[0].done) ||
       R41(ro[1].request)!=R41(ro[1].done) ||
       DGET(head29)!=DGET(tail29))return 1;
    unsigned pos=scan45.n,lim=scan45.span50*512u,out=scan45.stage61==2;
    /* CR74: DRQ only covers the first byte. A later write may hold
     * DACK for longer than a VIA shift deadline. Leave the entire WRITE
     * stage to the ordinary pump after Talk, before any status read,
     * command step or GPIO transfer. No partial retry. skip expires at
     * the next Talk, and wait56 still takes priority over lending. */
    if(out){
        adb71.skip=1;
        DINC(deferredWrites74);
        return 1;
    }
    if(scan45.stage61!=0 && scan45.stage61!=4)return 1;
    if(scan45.dma66){
        if(mon71.configured!=3 || pos>=lim || lim>sizeof scan45.data)return 1;
        if(fast72()){
            /* Poll DRQ on every window including the first after a sector.
             * Only pump66 may retire DMA or enter the status phase. */
            if(scan45.dma66!=2 && !(scan45.dma66==1 && !(pos&511u)))return 1;
        }else if(scan45.dma66!=2 || !(pos&511u) || (pos&511u)==511u)return 1;
    }else if((fast72() && mon71.configured==3) || pos || scan45.validMsg || scan45.validStatus ||
         !((scan45.state==REQ45 && scan45.cmd<10) || (scan45.state==ACK45 && scan45.cmd<=10)))return 1;
    unsigned lent73=0;
    unsigned t=now(),phase=t-sp32.edge;
    if(t-adb71.start>=4800u || (sp32.setup && (!sp32.locked || sp32.pos<HALF32 ||
       (phase>=7650u && phase<8400u) || phase>=15400u)) ||
       t-scan45.since>=599000u || t-scan45.begin>=(scan45.span50>1?6999000u:2999000u))return 1;
    slice70(t);
    if(!scan45.dma66){
        step45();DINC(mon71.control);
    }else{
        unsigned b=0;
        DINC(mon71.checks);
        if(!rd45(5,&b))goto bad;
        if(fast72() && ((b&0x34u) || !(b&8u))){
            W41(bsr66,b);finish_at68(PROTOCOL45,__LINE__);adb71.skip=1;
            return se07_ready && !DGET(dbus.fault);
        }
        if((b&0x7cu)!=0x48u){
            DINC(mon71.notReady);adb71.skip=1;
        }else if(now()-t<=12u && DGET(head29)==DGET(tail29)){
            /* One bounded segment, with a fresh first DRQ. BBU
             * gates DACK for every byte. No window crosses a sector. */
            unsigned take=512u-(pos&511u);
            if(!fast72())take=1;
            else{
                if(!mon71.win73[out])DSET(mon71.win73[out],12);
                if(take>mon71.win73[out])take=mon71.win73[out];
                /* Bound borrowed reads using ordinary reads of this target. */
                unsigned budget=scan45.id<7?budget75[scan45.id]:0;
                if(!budget)budget=6;
                if(take>budget)take=budget;
                lent73=take;
            }
            if(!burst67(out,pos,take))goto bad;
            scan45.n=pos+take;
            scan45.dma66=(scan45.n&511u)?2:(scan45.n==lim?3:1);
            W41(bytes66[out],R41(bytes66[out])+take);
            scan45.since=now();DSET(mon71.bytes,mon71.bytes+take);
        }else adb71.skip=1;
    }
    unsigned end=now(),cost=end-t;
    if(tr70.inside)stopSlice70(end);
    DSET(mon71.overlap,mon71.overlap+cost);
    if(cost>mon71.maxWork)DSET(mon71.maxWork,cost);
    // Tune reads and writes independently. Only full windows can grow.
    if(lent73){
        unsigned w=mon71.win73[out];
        // Small overshoots trim one byte. A large one halves the window.
        if(cost>46u){
            mon71.good73[out]=0;
            if(w>1){
                DSET(mon71.win73[out],cost>60u?(w+1)/2:w-1);DINC(mon71.cuts73);
                mon71.slow73[out]=0;
            }else if(cost>48u && ++mon71.slow73[out]>=3u)DSET(mon71.block72,1);
        }else if(cost<36u && lent73==w && w<36 && ++mon71.good73[out]>=32u){
            DSET(mon71.win73[out],w+1);DINC(mon71.grows73);mon71.good73[out]=0;
        }else if(cost>=36u)mon71.good73[out]=0;
        if(cost<=48u)mon71.slow73[out]=0;
    }
    if(cost>48u){
        DINC(mon71.overrun);adb71.skip=1;
        /* Recheck VIA immediately, then wait for the next Talk.
         * A severe outlier or repeated overruns retain a hard cutoff. */
        if(!fast72() || cost>=240u || (!lent73 && mon71.overrun>=32u))DSET(mon71.block72,1);
    }
    return se07_ready && !DGET(dbus.fault);
bad:
    finish_at68(WIRE45,__LINE__);
    return 0;
}
static int launch71(unsigned t,unsigned cmd71){
    adb71=(__typeof__(adb71)){.active=1,.start=t};
    stage=0;DINC(mon71.started);
    if(tr70.on)DINC(mon71.groupTalks);
    if(!set(11,28)||!set(10,cmd71)||!set(0,0))return -1;
    adb71.since=now();
    return PENDING71;
}
static int advance71(unsigned *packet){
    unsigned f,b,x,before=now();
    if(before-adb71.since>=12000u){DINC(mon71.timeouts);return -1;}
    /* Same byte-wide VIA read and full E-clock handshake, with the
     * guarded high-lane sampling sequence only for IFR during disk I/O. */
    fastIfr72=tr70.on && fast72() && mon71.configured==3;
    int ok=get(13,&f);
    fastIfr72=0;
    if(!ok)return -1;
    DINC(mon71.flags);
    if(!(f&2))low56(before);
    if(!(f&4)){
        DINC(mon71.yields);
        if(DGET(tail29)!=__atomic_load_n(&head29,__ATOMIC_ACQUIRE)){
            if(!wait56())return -1;
        }else if(!lend71())return -1;
        return PENDING71;
    }
    if(!get(0,&b))return -1;
    if(!stage){
        if(!set(11,12)||!get(10,&x))return -1;
        adb71.discard=!(b&8);
    }else{
        if(!get(10,&x))return -1;
        if(stage==1 && !(b&8))adb71.discard=1;
        if(stage>=3 && !(b&8)){
            if(!set(0,48))return -1;
            DINC(mon71.done);
            if(adb71.discard || stage!=3){DINC(mon71.empty);return 0;}
            *packet=adb71.data;return 1;
        }
        if(stage>=9)return -1;
        adb71.data=(adb71.data<<8)|x;
    }
    stage++;DSET(dbus.phase,stage);
    if(!set(0,stage%2?16:32))return -1;
    adb71.since=now();
    return PENDING71;
}
static void report71(void){
    if(!DGET(mon71.configured))return;
    if(R41(pi) && R41(stream67))kprintf("[S74] writeDeferrals=%u\n",DGET(deferredWrites74));
    if(R41(policy72))kprintf("[S73] held=%u rw=%u/%u cuts=%u grows=%u\n",R41(stream73),DGET(mon71.win73[0]),DGET(mon71.win73[1]),DGET(mon71.cuts73),DGET(mon71.grows73));
    kprintf("[ADB71] policy=%u starts=%u done=%u discard=%u ifr=%u waits=%u timeout=%u peak_us=%u groupTalks=%u ctl=%u readyChecks=%u notReady=%u bytes=%u overlap_us=%u max_us=%u trip=%u\n",
        DGET(mon71.configured),DGET(mon71.started),DGET(mon71.done),DGET(mon71.empty),
        DGET(mon71.flags),DGET(mon71.yields),DGET(mon71.timeouts),DGET(mon71.maxTalk),
        DGET(mon71.groupTalks),DGET(mon71.control),DGET(mon71.checks),DGET(mon71.notReady),
        DGET(mon71.bytes),DGET(mon71.overlap),DGET(mon71.maxWork),DGET(mon71.block72));
}
