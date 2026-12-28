/* MPL-2.0. Only live_poll owns either physical controller. The mailbox
 * uses sc.req/done. Default remains read-only. */
static struct {
    unsigned checking,job,lba,sense,scanning,tried,begin,started;

} media49;
static void desired49(unsigned mask){
    __atomic_store_n(&d41.st.desired,mask,__ATOMIC_RELEASE);
}
static void invalidate49(void){
    /* A software rescan cannot clear a failed-write interlock. */
    unsigned old=R41(st.epoch);
    int locked=old && (R41(f77.lock)==old || R41(f77.timeout)==old);
    desired49(R41(st.desired)&127);
    __builtin_memset(tracks50.valid,0,sizeof tracks50.valid);
    seq81.epoch=0;tracks50.have77=0;W41(f77.hd,0);
    goal49.known=0;I41(st.epoch);I41(st.changes);W41(st.failed,0);
    if(locked)W41(f77.lock,R41(st.epoch));
    W41(st.sides,0);media49.tried=0;
}
static void job49(unsigned req,unsigned code){
    if(code!=1 && R41(op61)){
        W41(f77.lock,R41(st.jobGen));
        if(!R41(f77.first)){
            W41(f77.failedEpoch,R41(st.jobGen));W41(f77.failedLba,R41(sc.lba)+(batch82.count && R41(f77.sector)>=batch82.first && R41(f77.sector)-batch82.first<batch82.count?R41(f77.sector)-batch82.first:0));
            W41(f77.failedTrack,R41(f77.track));W41(f77.failedSide,R41(f77.side));W41(f77.failedSector,R41(f77.sector));
            W41(f77.failedPhase,R41(f77.phase));
            __atomic_store_n(&d41.f77.first,code,__ATOMIC_RELEASE);
        }
    }
    if(code==1){
        if(R41(op61))W41(verified61[7],R41(verified61[7])+R41(st.group51));else I41(st.readCount[7]);
    }else {I41(st.errors);if(R41(op61))I41(failed61);}
    if(R41(op61) && (code!=1 || R41(verified61[7])<=3)){
        kprintf("[FD62] lba=%u track=%u side=%u sector=%u code=%u phase=%u under=%u byte=%u handshake=%x wait_us=%u timeout=%u peak_gap_us=%u polls=%u\n",
          R41(sc.lba),goal49.track,goal49.side,goal49.sector,code,tracks50.phase61,R41(under61),
          fd62.index,fd62.status,fd62.wait,fd62.timeout,fd62.peak,fd62.polls);
    }
    if(code==1 && R41(f77.hd) && !R41(op61)){
        seq81.epoch=R41(st.epoch);
        seq81.next=R41(sc.lba)+R41(st.group51);
        seq81.at=now();
    }else seq81.epoch=0;
    W41(sc.status,code);
    __atomic_store_n(&d41.sc.done,req,__ATOMIC_RELEASE);
}
static int sense49(void){
    struct run44 sample={.n=6};
    for(;sample.n<=8;sample.n++){
        int ok=sense44(&sample);
        if(ok!=1){if(!ok)d_fail(D_PAGE);return -1;}
    }
    if(sample.noisy)return -1;
    return !!(sample.media&4);
}
static void insert49(int in){
    if(in<0 || (unsigned)in==R41(st.present))return;
    invalidate49();W41(f77.lock,0);W41(st.present,in);
    __atomic_fetch_and(&d41.st.ejected,127u,__ATOMIC_RELEASE);
    kprintf("[CR84] external media=%d epoch=%u\n",in,R41(st.epoch));
}
static void start49(unsigned l,unsigned job){
    unsigned t,h,s,heads=job?R41(st.sides):1;
    if(job && R41(f77.hd) && l<2880){t=l/36;h=(l/18)%2;s=l%18;}
    else if(!map49(l,heads,&t,&h,&s)){if(job)job49(job,6);return;}
    tracks50.write61=job && R41(op61);
    W41(f77.track,t);W41(f77.side,h);W41(f77.sector,s);W41(f77.phase,0);
    if(tracks50.write61 && (!R41(f77.chunk) || tracks50.seq77!=R41(f77.seq) ||
          l-tracks50.base77>=16)){
        tracks50.seq77=R41(f77.seq);tracks50.have77=0;tracks50.base77=l;
    }
    if(tracks50.write61)fd62=(__typeof__(fd62)){0};
    tracks50.lba=l;goal49.managed=1;goal49.track=t;goal49.side=h;goal49.sector=s;
    goal49.sides=heads;goal49.detect=!job;goal49.retry=0;
    batch81.have=0;
    batch82.count=0;
    if(tracks50.write61 && R41(st.group51)>1){
        unsigned n=R41(st.group51);
        if(R41(f77.hd) || n>12 || n!=span82(l,heads,n) || n>R41(st.offered51)){
            job49(job,6);return;
        }
        tracks50.have77=0;
        batch82.first=s;batch82.count=n;batch82.pending=(1u<<n)-1;
        batch82.ticket=job;batch82.changed=batch82.check=batch82.index=0;
        __builtin_memset(tracks50.valid+l,0,n);
        I41(f77.groups82);W41(f77.window82,n);
    }
    media49.job=job;media49.checking=1;media49.lba=l;
    unsigned old=R41(fdDone);
    W41(fdStop,old);W41(fdReq,old+1);
}
static int group61(unsigned l){
    /* Snapshot only consecutive, validated cache entries of THIS request.
     * No time-based trust across requests or through media changes. */
    unsigned n=1,limit=R41(st.offered51);
    while(n<limit && n<16 && l+n<(R41(f77.hd)?2880:800*R41(st.sides)) &&
          l+n<2880 && tracks50.valid[l+n]){
        __builtin_memcpy(d41.st.more51[n-1],tracks50.data[l+n],512);
        n++;
    }
    if(tracks50.coast && n==limit && !stop50()){d_fail(D_PAGE);return 0;}
    W41(st.group51,n);
    W41(st.saved51,R41(st.saved51)+n-1);
    W41(st.hits,R41(st.hits)+n-1);
    W41(st.readCount[7],R41(st.readCount[7])+n-1);
    return 1;
}
static void end49(void){
    unsigned job=media49.job,l=media49.lba,idx=l;
    media49.checking=0;goal49.managed=0;
    unsigned code=R41(fd.result);
    if(code==8)insert49(0);
    if(code==1){
        if(!job){
            unsigned sig=R41(fd.signature);
            if(sig!=0x4244 && sig!=0xd2d7){code=12;}
            else W41(st.sides,R41(f77.hd)?2:1+(R41(fd.format)>>5));
        }else if(R41(st.jobGen)!=R41(st.epoch))code=8;
    }
    if(job && batch82.count){
        unsigned n=batch82.count;
        if(code==1){
            int in=sense49();
            if(tracks50.coast && (in!=1 || R41(st.offered51)==n) && !stop50()){d_fail(D_PAGE);code=4;}
            insert49(in);
            if(in!=1 || R41(st.jobGen)!=R41(st.epoch) || !(R41(st.desired)&128u)
               || (R41(st.ejected)&128u) || R41(sc.req)!=job || R41(st.group51)!=n ||
               !R41(op61) || batch82.pending || batch82.ticket!=job)code=8;
            if(__atomic_load_n(&d41.f77.cancelled,__ATOMIC_ACQUIRE)==job)code=2;
        }
        if(code==1){
            for(unsigned j=0;j<n;j++){
                __builtin_memcpy(tracks50.data[l+j],source82(j),512);
                tracks50.valid[l+j]=1;
            }
        }else{
            I41(f77.errors82);goal49.known=0;
            __builtin_memset(tracks50.valid+l,0,n);
        }
        job49(job,code);batch82.count=0;return;
    }
    if(code==1 && job && batch81.have){
        int in=sense49();
        if(tracks50.coast && in!=1 && !stop50()){d_fail(D_PAGE);code=4;}
        insert49(in);
        if(in!=1 || R41(st.jobGen)!=R41(st.epoch) || !R41(f77.hd) ||
           !(R41(st.desired)&128) || R41(op61) || job!=R41(sc.req) ||
           !(batch81.have&batch81.target))code=8;
        else if(__atomic_load_n(&d41.f77.cancelled,__ATOMIC_ACQUIRE)==job)code=2;
        else for(unsigned i=0;i<18;i++)if(batch81.have&(1u<<i)){
            tracks50.valid[batch81.base+i]=1;
            if(batch81.base+i!=idx)I41(f77.extra81);
        }
    }
    if(code==1){
        __builtin_memcpy(tracks50.data[idx],field46.plain+12,512);
        tracks50.valid[idx]=1;
        if(job){
            __builtin_memcpy(d41.sc.data,tracks50.data[idx],512);
            if(!R41(op61) && !group61(l))code=4;
        }
        else{
            desired49(R41(st.desired)|128);
            kprintf("[CR84] disk ready sides=%u signature=%x\n",R41(st.sides),R41(fd.signature));
        }
    }else{
        goal49.known=0;
        if(!job){I41(st.errors);W41(st.failed,code);
            kprintf("[FD77] probe failed code=%u hd=%u headers=%u crcBad=%u\n",code,R41(f77.hd),R41(fd.headers),R41(f77.crcBad));}
    }
    if(job)job49(job,code);
}
static void control49(void){
    unsigned op=__atomic_exchange_n(&d41.st.control,0,__ATOMIC_ACQUIRE);
    unsigned e=R41(st.enable);
    /* An insertion may have completed after the HTTP owner queued a request. */
    if(!op || ((R41(st.desired)|R41(st.attached)) & (op<=3?128u:127u)))return;
    if(op==1 || op==3){
        e|=1;media49.tried=0;media49.sense=now()-1000001;
        if(!(R41(st.attached)&128)){
            invalidate49();W41(st.failed,0);
            __atomic_fetch_and(&d41.st.ejected,127u,__ATOMIC_RELEASE);
        }
    }
    if(op==2){e&=~1u;invalidate49();}
    if(op==4 || op==6){
        e|=2;W41(st.rescan,1);
        __atomic_fetch_and(&d41.st.ejected,128u,__ATOMIC_RELEASE);
    }
    if(op==5){e&=~2u;desired49(R41(st.desired)&128);W41(st.rescan,0);}
    W41(st.enable,e);
}
#include "eject78.h"
static void storage49(void){
    if(!R41(pi)||row26||DGET(dbus.fault)||!DGET(dbus.ready)||!se07_ready)return;
    unsigned t=now();
    if(!media49.started){
        media49.started=1;media49.begin=t;
        extern unsigned slots49;
        extern const char *psmac_option(const char *);
        const char *o=psmac_option("mac.storage49");
        if(slots49!=12 || (o && !__builtin_strcmp(o,"off")))return;
        /* One SCSI ID, no wildcard or raw device controls. */
        const char *f=psmac_option("mac.fdrw");
        unsigned allowed=f && f[0]=='1' && !f[1]?128:0;
        const char *s=psmac_option("mac.scsirw");
        if(s && s[0]=='i' && s[1]=='d' && s[2]>='0' && s[2]<='6' && !s[3])allowed|=1u<<(s[2]-'0');
        W41(mask61,allowed);
        /* 0 legacy, 1 normal, 2 verify. No new writable media. */
        const char *v72=psmac_option("mac.scsi72");
        if(R41(stream67))W41(policy72,!v72 || !__builtin_strcmp(v72,"fast")?1:
            !__builtin_strcmp(v72,"verify")?2:0);
        /* Default for an exact Pi 4 driver match. Explicit off retains CR48 controls. */
        W41(st.enable,3);W41(st.rescan,1);
        __atomic_store_n(&d41.st.managed,1,__ATOMIC_RELEASE);
    }
    if(!R41(st.managed))return;
    if(!R41(st.ready)){
        if(t-media49.begin<8000000)return;
        W41(st.ready,1);
    }
    if(media49.checking){
        if(R41(fdReq)==R41(fdDone))end49();
        return;
    }
    if(tracks50.coast && (t-tracks50.started>=180000u || R41(st.ejected)&128u || R41(st.control))){
        if(!stop50()){d_fail(D_PAGE);return;}
    }
    if(media49.scanning && R41(scanDone)==R41(scanReq)){
        unsigned mask=0;
        if(R41(scanResult)==1)for(unsigned i=0;i<7;i++){
            unsigned a=R41(vol[i].start),n=R41(vol[i].length),end=R41(target[i].lastLba);
            if((R41(sized)&(1u<<i)) && R41(target[i].blockSize)==512 &&
               R41(vol[i].valid) && R41(vol[i].signature)==0x4244 &&
               n>=3 && a<=end && n-1<=end-a)mask|=1u<<i;
        }
        desired49((R41(st.desired)&128)|mask);
        kprintf("[CR84] scan result=%u targets=%x\n",R41(scanResult),mask);
        media49.scanning=0;I41(st.scans);
    }
    unsigned req=__atomic_load_n(&d41.sc.req,__ATOMIC_ACQUIRE);
    if(req!=R41(sc.done)){
        if(R41(st.job)!=8)return;
        if(R41(f77.eTicket)==req){eject78(req);return;}
        W41(f77.track,255);W41(f77.side,255);W41(f77.sector,255);W41(f77.phase,0);
        if(__atomic_load_n(&d41.f77.cancelled,__ATOMIC_ACQUIRE)==req){job49(req,2);return;}
        unsigned begin51=now();
        int in=sense49();
        I41(st.sense51);W41(st.senseUs51,R41(st.senseUs51)+(now()-begin51));
        if(tracks50.coast && in!=1 && !stop50()){d_fail(D_PAGE);return;}
        insert49(in);
        if(in!=1 || !(R41(st.desired)&128) || R41(st.jobGen)!=R41(st.epoch)){
            job49(req,8);return;
        }
        unsigned l=R41(sc.lba),idx=l;
        W41(f77.phase,0);
        if(l>=(R41(f77.hd)?2880:800*R41(st.sides))){job49(req,6);return;}
        if(R41(op61)){
            if(R41(f77.hd) || !(R41(mask61)&128u) || R41(protect61)){job49(req,13);return;}
            tracks50.valid[idx]=0;
            start49(l,req);return;
        }
        if(tracks50.valid[idx]){
            __builtin_memcpy(d41.sc.data,tracks50.data[idx],512);
            if(!group61(l)){job49(req,4);return;}
            I41(st.hits);job49(req,1);
        }else{I41(st.miss);start49(l,req);}
        return;
    }
    if(R41(st.ejected)&R41(st.desired)){
        desired49(R41(st.desired)&~R41(st.ejected));
        if(R41(st.ejected)&128)invalidate49();
    }
    if(R41(st.control) && (!media49.scanning || R41(st.control)<=3))control49();
    unsigned e=R41(st.enable);
    if((e&1) && t-media49.sense>=750000){
        media49.sense=t;
        int in=sense49();
        if(tracks50.coast && in!=1 && !stop50()){d_fail(D_PAGE);return;}
        insert49(in);
        if(in==1 && !media49.tried && !(R41(st.ejected)&128) && !(R41(st.attached)&128)){
            media49.tried=1;start49(2,0);return;
        }
    }
    if((e&2) && R41(st.rescan) && !(R41(st.attached)&127) && !media49.scanning){
        unsigned n=R41(scanDone);W41(scanStop,n);W41(readReq,n+1);
        W41(st.rescan,0);media49.scanning=1;
        __atomic_store_n(&d41.scanReq,n+1,__ATOMIC_RELEASE);
    }
}
