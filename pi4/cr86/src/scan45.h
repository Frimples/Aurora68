/* MPL-2.0. Pi 4B SE-07 sole wire owner. No guest/HTTP command bytes.
 * Independent of the passive register sampler. Initiator 7, LUN 0.
 * PIO discovery and control phases, Pi 4 managed block data via pseudo-DMA.
 * A cancellation finishes an already selected command before retiring. */
enum { FREE45, ARB45, SELECT45, REQ45, ACK45, RELEASE45 };
enum { OK45=1, CANCEL45, BUSY45, WIRE45, TIME45, PROTOCOL45, LOST45 };
static struct engine45 {
    unsigned req,state,id,capacity,cmd,n,phase,last,begin,since,poll,own;
    unsigned status,msg,validStatus,validMsg,again;
    unsigned block,mdb,reading,job;
    /* 2 DATA OUT, 3 cache sync, 4 uncached verification. */
    unsigned observed69,clear69;
    unsigned start68,lastCbsr68,lastBasr68,delta68,expect68,got68;
    unsigned dma66,stage61,span50,cached50,phaseValid51; unsigned char data[64*512];
} scan45;
static struct {unsigned tag[7][128];unsigned char bytes[7][128][512];} scache50;
static unsigned getreq45(void){return __atomic_load_n(&d41.scanReq,__ATOMIC_ACQUIRE);}
static int rd45(unsigned r,unsigned *v){
    if(r>5)return 0;
    *v=0;
    if(!io(NCR44+16*r,1,1,v))return 0;
    if(scan45.stage61 && R41(stream67)){
        if(r==4)scan45.lastCbsr68=*v;
        if(r==5)scan45.lastBasr68=*v;
    }
    I41(scanReads);
    return 1;
}
static int wr45(unsigned r,unsigned v){
    /* Only ODR, ICR, MR and TCR. No reset, DMA, target mode or ATN. */
    if(r>3 || v>255 || (r==1 && (v&~0x1du)) || (r==2 && v>1) || (r==3 && v>7))return 0;
    if(!io(NCR44+1+16*r,1,0,&v))return 0;
    I41(scanWrites);
    return 1;
}
static int idle45(void){
    if(!scan45.own)return 1;
    scan45.own=0;
    return wr45(1,0)&&wr45(2,0)&&wr45(3,0)&&wr45(0,0);
}
/* Only allow writes on a volume that passed MODE SENSE and cache sync. */
static const unsigned char *payload61(unsigned j){
    return j?d41.st.more51[j-1]:d41.sc.data;
}
#include "policy72.h"
static unsigned budget75[7];
#include "pdma66.h"
/* Single bus owner publishes only one failed write per boot. Nothing
 * printed on the wire path. A release/acquire handoff freezes the record
 * before any subsequent write-protection rejection or status poll. */
static struct {
    unsigned ready,id,lba,blocks,stage,why,site,state,phase,cmd,n,dma;
    unsigned status,msg,cbsr,bsr,wire,offset,elapsed,stageUs,waitUs;
    unsigned mismatch,expected,actual;
} first68;
static unsigned total68[5],calls68[5],long68[5];
static void account68(unsigned end){
    unsigned st=scan45.stage61,d=end-scan45.start68;
    if(!R41(stream67) || !scan45.job || st>4)return;
    __atomic_store_n(&total68[st],__atomic_load_n(&total68[st],__ATOMIC_RELAXED)+d,__ATOMIC_RELAXED);
    __atomic_store_n(&calls68[st],__atomic_load_n(&calls68[st],__ATOMIC_RELAXED)+1,__ATOMIC_RELAXED);
    if(d>__atomic_load_n(&long68[st],__ATOMIC_RELAXED))
        __atomic_store_n(&long68[st],d,__ATOMIC_RELAXED);
}
static void latch68(unsigned why,unsigned site,unsigned dma,unsigned end){
    if(!scan45.stage61 || !R41(stream67) ||
       __atomic_load_n(&first68.ready,__ATOMIC_RELAXED))return;
    first68.id=scan45.id;first68.lba=scan45.block;first68.blocks=scan45.span50;
    first68.stage=scan45.stage61;first68.why=why;first68.site=site;
    first68.state=scan45.state;first68.phase=scan45.phase;first68.dma=dma;
    first68.cmd=scan45.cmd;first68.n=scan45.n;
    first68.status=scan45.validStatus?scan45.status:256u;
    first68.msg=scan45.validMsg?scan45.msg:256u;
    first68.cbsr=scan45.lastCbsr68;first68.bsr=scan45.lastBasr68;
    first68.wire=R41(errors67);first68.offset=R41(fault67);
    first68.elapsed=end-scan45.begin;first68.stageUs=end-scan45.start68;
    first68.waitUs=end-scan45.since;
    first68.mismatch=scan45.delta68;first68.expected=scan45.expect68;first68.actual=scan45.got68;
    __atomic_store_n(&first68.ready,1,__ATOMIC_RELEASE);
}
#define finish45(why) finish_at68((why),__LINE__)
static void finish_at68(unsigned why,unsigned site){
    unsigned dma=scan45.dma66;
    if(scan45.dma66){
        I41(bad66);W41(offset66,scan45.n);W41(step66,scan45.dma66);
        if(why!=WIRE45 && !stop66())why=WIRE45;
        scan45.dma66=0;
    }
    if(why!=WIRE45 && !idle45())why=WIRE45;
    if(scan45.job){
        unsigned end=now(),elapsed=end-scan45.begin;
        if(R41(stream67)){
            account68(end);
            if(why!=OK45)latch68(why,site,dma,end);
        }
        W41(sc.us,elapsed);if(elapsed>R41(sc.peak))W41(sc.peak,elapsed);
        /* Keep invalidated tags cold after an unverified write. scan45.data
         * contains no fresh disk data unless this is READ or readback. */
        if(why==OK45 && R41(st.managed) && !scan45.cached50 &&
           (!scan45.stage61 || scan45.stage61==4)){
            for(unsigned j=0;j<scan45.span50;j++){
                unsigned k=scan45.block+j,i=k&127,id=scan45.id;
                __builtin_memcpy(scache50.bytes[id][i],scan45.data+512*j,512);
                scache50.tag[id][i]=k+1;I41(st.scFill50);
            }
        }
        if(why==OK45){
            unsigned id=scan45.id,n=scan45.span50;
            if(scan45.stage61){
                if(scan45.stage61==4)W41(verified61[id],R41(verified61[id])+n);
                if(fast72()){
                    W41(wrote72,R41(wrote72)+n);
                    if(scan45.stage61==2)I41(skips72);
                }
            }else{
                if(R41(st.managed)){
                    W41(st.readCount[id],R41(st.readCount[id])+n);
                    W41(st.group51,n);
                    W41(scBatch61,R41(scBatch61)+n-1);
                    for(unsigned j=1;j<n;j++)__builtin_memcpy(d41.st.more51[j-1],scan45.data+512*j,512);
                }
                __builtin_memcpy(d41.sc.data,scan45.data,512);
                W41(sc.reads,R41(sc.reads)+n);
            }
        }else{
            if(scan45.stage61){
                I41(failed61);W41(scOpen61,0);
                __builtin_memset(scache50.tag[scan45.id],0,sizeof scache50.tag[0]);
            }
            I41(sc.errors);
        }
        W41(sc.status,why);
#ifdef TRACE70
    finish70(why,elapsed,(why==OK45 && scan45.stage61==4)?scan45.span50:0);
#endif

        unsigned job=scan45.job;scan45.job=0;
        __atomic_store_n(&d41.sc.done,job,__ATOMIC_RELEASE);return;
    }
    W41(scanState,scan45.state);
    W41(scanUs,now()-scan45.begin);
    W41(scanResult,why);
    __atomic_store_n(&d41.scanDone,scan45.req,__ATOMIC_RELEASE);
}
static void enter45(unsigned state){
    scan45.state=state;scan45.since=now();W41(scanState,state);
}
static void next45(void){
    if(scan45.job){finish45(TIME45);return;}
    scan45.id++;scan45.capacity=scan45.again=0;
    if(scan45.id==7)finish45(OK45);
    else enter45(FREE45);
}
static unsigned be45(const unsigned char *v){
    return ((unsigned)v[0]<<24)|((unsigned)v[1]<<16)|((unsigned)v[2]<<8)|v[3];
}
#include "disk46.h"
static void complete45(void){
    unsigned id=scan45.id,bit=1u<<id;
    unsigned char *b=scan45.data;
    if(!idle45()){finish45(WIRE45);return;}
    if(!scan45.validMsg || scan45.msg || !scan45.validStatus){finish45(PROTOCOL45);return;}
    if(scan45.job){
        unsigned st=scan45.stage61;
        if(scan45.status || scan45.n!=((st&1)?0u:512u*scan45.span50)){finish45(PROTOCOL45);return;}
        /* This path has already observed bus free, exact transfer length,
         * GOOD status and COMMAND COMPLETE. Never acknowledge dirty data. */
        if(normal72() && (st==3 || (st==2 && (R41(through72)&bit)))){
            finish45(OK45);return;
        }
        if(st && st<4){
            if(R41(stream67)){
                unsigned end=now();account68(end);scan45.start68=end;
                scan45.cmd=scan45.n=scan45.validStatus=scan45.validMsg=0;
                scan45.phase=scan45.lastCbsr68=scan45.lastBasr68=256u;
            }
            scan45.stage61++;enter45(FREE45);return;
        }
        if(st==4)for(unsigned j=0;j<scan45.span50;j++)
            if(__builtin_memcmp(payload61(j),scan45.data+512*j,512)){
                if(R41(stream67))for(unsigned k=0;k<512;k++){
                    unsigned a=payload61(j)[k],b=scan45.data[512*j+k];
                    if(a!=b){scan45.delta68=512*j+k;scan45.expect68=a;scan45.got68=b;break;}
                }
                finish45(PROTOCOL45);return;
            }
        finish45(OK45);return;
    }
    if(!scan45.capacity){
        W41(target[id].inqStatus,scan45.status);
        if(scan45.status || scan45.n<5 || (b[0]&224) || (b[0]&31)==31){next45();return;}
        unsigned type=b[0]&31;
        W41(target[id].type,type);
        unsigned len=scan45.n;
        if(len>5u+b[4])len=5u+b[4];
        for(unsigned j=0;j<28;j++){
            unsigned ch=j+8<len?b[j+8]:32;
            if(ch<32 || ch>126 || ch==34 || ch==92)ch=46;
            W41(target[id].text[j],ch);
        }
        W41(identified,R41(identified)|bit);
        if(type!=0){next45();return;}
        scan45.capacity=1;enter45(FREE45);return;
    }
    if(scan45.capacity==2){
        if(block46())enter45(FREE45);
        else if(R41(st.managed) && (R41(mask61)&bit) && R41(vol[id].valid) &&
                R41(vol[id].signature)==0x4244){
            scan45.capacity=3;enter45(FREE45);
        }else next45();
        return;
    }
    if(scan45.capacity==3){
        if(!scan45.status && (scan45.n==4 || (normal72() && scan45.n>4)) && b[0]>=3 && !(b[2]&128)){
            if(normal72() && through72(b,scan45.n))W41(through72,R41(through72)|bit);
            scan45.capacity=4;enter45(FREE45);
        }else next45();
        return;
    }
    if(scan45.capacity==4){
        if(!scan45.status && scan45.n==0)W41(scOpen61,bit);
        next45();
        return;
    }
    W41(target[id].capStatus,scan45.status);
    if(scan45.status==2 && !scan45.again){
        scan45.again=1;enter45(FREE45);return;
    }
    if(!scan45.status && scan45.n==8 && be45(b+4)>0){
        W41(target[id].lastLba,be45(b));
        W41(target[id].blockSize,be45(b+4));
        W41(sized,R41(sized)|bit);
        if(scan45.reading && be45(b+4)==512 && be45(b)>=2){
            scan45.capacity=2;scan45.block=scan45.mdb=0;enter45(FREE45);return;
        }
    }
    next45();
}
/* CR70. Only a full SE-10 WRITE with GOOD and COMMAND COMPLETE
 * qualifies for the extended bus-free wait. No new CDB or ACK assertion.
 * CBSR has no ACK bit. Sample both ICR and BASR here, after the final
 * REQ drop, instead of inferring ACK from the last DMA snapshot. */
static int release69(void){
    return scan45.state==RELEASE45 && scan45.job && scan45.stage61==2 &&
        R41(stream67) && R41(st.managed) && scan45.validMsg && !scan45.msg &&
        scan45.validStatus && !scan45.status && scan45.phase==7 &&
        !scan45.dma66 && scan45.span50 && scan45.n==512u*scan45.span50;
}
static struct {unsigned busy,clears,late,timeouts,peak,icr,basr,sr,lba;} rel69;
#define GET69(k) __atomic_load_n(&rel69.k,__ATOMIC_RELAXED)
#define SET69(k,x) __atomic_store_n(&rel69.k,(x),__ATOMIC_RELAXED)
#define INC69(k) SET69(k,GET69(k)+1u)
static unsigned inspect69(unsigned t,unsigned sr){
    unsigned icr,basr,check;
    if(!rd45(1,&icr) || !rd45(5,&basr) || !rd45(4,&check))return WIRE45;
    SET69(icr,icr);SET69(basr,basr);SET69(sr,check);SET69(lba,scan45.block);
    if(!scan45.observed69){INC69(busy);scan45.observed69=1;}
    if(((sr|check)&0xa2u) || (basr&0x22u) || (icr&0x8fu))return PROTOCOL45;
    if(icr&0x10u){
        /* Re-read before repeating only the idempotent ICR=0. Never
         * drive ACK high or touch a new phase. Ignore the parity line. */
        if(scan45.clear69 || (sr&0xfe)!=0x5c || (check&0xfe)!=0x5c)return PROTOCOL45;
        if(!rd45(1,&icr) || !rd45(4,&check))return WIRE45;
        if((icr&0x9f)!=0x10 || (check&0xfe)!=0x5c)return PROTOCOL45;
        scan45.clear69=1;INC69(clears);
        if(!wr45(1,0) || !rd45(1,&icr) || !rd45(5,&basr))return WIRE45;
        if((icr&0x9f) || (basr&0x22))return PROTOCOL45;
    }
    /* External ACK still present after the original deadline is a fault.
     * Completion always needs a fresh bus-free sample in RELEASE45. */
    if(t-scan45.since>=600000u && (basr&1))return PROTOCOL45;
    if(t-scan45.since>=600000u)scan45.observed69=2;
    return 0;
}
static void step45(void){
    /* SCSI-1 style selection, no disconnect privilege. Restrict commands
       to discovery, partition-bounded READ/WRITE(10) and SYNCHRONIZE CACHE. */
    static const unsigned char inquiry[]={0x12,0,0,0,36,0};
    static const unsigned char capacity[]={0x25,0,0,0,0,0,0,0,0,0};
    if(!R41(pi)||!DGET(dbus.ready)||!se07_ready||DGET(dbus.fault)||row26)return;
    unsigned req=getreq45(),t=now(),r=0,s=0;
    if(req==R41(scanDone)){
        unsigned job=__atomic_load_n(&d41.sc.req,__ATOMIC_ACQUIRE);
        if(job==R41(sc.done) || (R41(st.managed)&&R41(st.job)==8))return;
        if(!scan45.job){
            unsigned id=(R41(st.managed)?R41(st.job):R41(sc.active))-1,l=R41(sc.lba);
            scan45=(struct engine45){.req=req,.job=job,.id=id,.reading=1,.capacity=2,
                .block=l,.begin=t,.since=t,.poll=t-1000u,.start68=t,
                .lastCbsr68=256u,.lastBasr68=256u,.delta68=~0u};
#ifdef TRACE70
    begin70(id,l);
#endif

            if(id>=7 || !R41(vol[id].valid) || R41(vol[id].signature)!=0x4244 ||
               l<R41(vol[id].start) || l-R41(vol[id].start)>=R41(vol[id].length)){
                finish45(PROTOCOL45);return;
            }
            W41(sc.last,l);
            scan45.span50=1;
            if(R41(st.managed)){
                if(R41(op61)){
                    unsigned m=R41(st.group51);
                    if(!(R41(scOpen61)&R41(mask61)&(1u<<id)) || !(R41(st.desired)&(1u<<id)) ||
                       !m || m>(R41(stream67)?64u:4u) || m>R41(vol[id].length)-(l-R41(vol[id].start)) ||
                       l>R41(target[id].lastLba) || m-1>R41(target[id].lastLba)-l){
                        finish45(PROTOCOL45);return;
                    }
                    scan45.span50=m;
                    for(unsigned j=0;j<m;j++)scache50.tag[id][(l+j)&127]=0;
                    scan45.stage61=2;if(R41(stream67))scan45.phase=256u;
                }else if(scache50.tag[id][l&127] && scache50.tag[id][l&127]==l+1){
                    scan45.cached50=1;I41(st.scHit50);
                    __builtin_memcpy(scan45.data,scache50.bytes[id][l&127],512);
                    while(scan45.span50<(R41(stream67)?64u:4u) && scan45.span50<R41(st.ahead50)){
                        unsigned j=scan45.span50,k=l+j;
                        if(k<l || k==~0u || k-R41(vol[id].start)>=R41(vol[id].length) ||
                            scache50.tag[id][k&127]!=k+1)break;
                        __builtin_memcpy(scan45.data+512*j,scache50.bytes[id][k&127],512);
                        I41(st.scHit50);scan45.span50++;
                    }
                    finish45(OK45);return;
                }
                unsigned n=R41(st.ahead50);
                if(!scan45.stage61 && n>=2 && n<=(R41(stream67)?64u:4u) && n<=R41(vol[id].length)-(l-R41(vol[id].start)) && l<=~0u-n)scan45.span50=n;
                I41(st.scCmd50);
            }
        }
    }
    if(req!=scan45.req){
        W41(scOpen61,0);W41(through72,0);__builtin_memset(scache50.tag,0,sizeof scache50.tag);
        scan45=(struct engine45){.req=req,.reading=R41(readReq)==req,.begin=t,.since=t,.poll=t-1000u};
        W41(selected,0);W41(identified,0);W41(sized,0);W41(scanResult,0);
        W41(scanReads,0);W41(scanWrites,0);W41(scanUs,0);W41(scanLast,0);
        W41(scanState,FREE45);W41(scanId,0);W41(scanOp,0);
        for(unsigned i=0;i<7;i++){
            W41(vol[i].status,255);W41(vol[i].bytes,0);W41(vol[i].blocks,0);
            W41(vol[i].first,0);W41(vol[i].map,0);W41(vol[i].valid,0);W41(vol[i].signature,0);
            W41(vol[i].start,0);W41(vol[i].length,0);W41(vol[i].crc,0);W41(vol[i].lba,0);
            W41(target[i].inqStatus,255);W41(target[i].capStatus,255);
            W41(target[i].lastLba,0);W41(target[i].blockSize,0);W41(target[i].type,255);
            for(unsigned j=0;j<28;j++)W41(target[i].text[j],32);
        }
    }
    unsigned wait69=t-scan45.since;
    int releasing=release69();
    if((scan45.job && t-scan45.begin>(scan45.span50>1?7000000u:3000000u)) ||
       t-scan45.begin>(scan45.reading?45000000u:12000000u) ||
       wait69>(releasing?1500000u:600000u)){
        if(releasing)INC69(timeouts);
        finish45(TIME45);return;
    }
    /* Leave the rest of the system runnable during slow target release. */
    if(releasing && scan45.observed69 && t-scan45.poll<100u)return;
    if(scan45.dma66){
        unsigned rc=pump66(t);
        if(rc)finish45(rc);
        return;
    }
    if(t-scan45.poll<(scan45.capacity==2?5u:60u))return;
    scan45.poll=t;if(scan45.job && R41(st.managed))I41(st.scPhase50);
    unsigned id=scan45.id,cap=scan45.capacity,ncmd=cap && cap!=3?10:6;
    unsigned l=scan45.block;
    unsigned char read10[10]={0x28,0,l>>24,l>>16,l>>8,l,0,0,scan45.job?scan45.span50:1,0};
    unsigned out=scan45.stage61==2,flush=cap==4 || (scan45.stage61&1);
    const unsigned char mode6[6]={0x1a,0,0x3f,0,cap==3 && normal72()?255:4,0};
    static const unsigned char sync10[10]={0x35};
    if(out)read10[0]=0x2a;
    const unsigned char *cdb=flush?sync10:cap==3?mode6:cap==2?read10:cap?capacity:inquiry;
#define X45(call) do{if(!(call)){finish45(WIRE45);return;}}while(0)
    switch(scan45.state){
    case FREE45:
        if(!scan45.job && R41(scanStop)==req){finish45(CANCEL45);return;}
        if(cap==2){
            if(!scan45.reading || R41(target[id].blockSize)!=512 || l>R41(target[id].lastLba) || (scan45.job && scan45.span50-1>R41(target[id].lastLba)-l)){
                finish45(PROTOCOL45);return;
            }
            if(!scan45.job){W41(vol[id].lba,l);W41(vol[id].status,255);W41(vol[id].bytes,0);}
        }
        W41(scanId,id);W41(scanOp,cdb[0]);
        X45(rd45(4,&s));W41(scanLast,s);
        if(s&0xe2){if(t-scan45.since>250000u)finish45(BUSY45);return;}
        X45(rd45(2,&r));if(r){finish45(BUSY45);return;}
        X45(rd45(1,&r));if(r&0x9f){finish45(BUSY45);return;}
        X45(rd45(3,&r));if(r&15){finish45(BUSY45);return;}
        scan45.cmd=scan45.n=scan45.validMsg=scan45.validStatus=0;
        scan45.phaseValid51=0;
        scan45.own=1;
        X45(wr45(0,0x80));X45(wr45(2,1));enter45(ARB45);break;
    case ARB45:
        X45(rd45(1,&r));
        if(r&32){finish45(LOST45);return;}
        if(!(r&64)){if(t-scan45.since>10000u)finish45(LOST45);return;}
        if(!scan45.job && R41(scanStop)==req){finish45(CANCEL45);return;}
        X45(wr45(1,12));X45(wr45(0,128u|(1u<<id)));X45(wr45(1,13));
        X45(wr45(2,0));X45(wr45(1,5));enter45(SELECT45);
        /* Poll once promptly even if the last selection was recent. */
        if(scan45.job && fast72())scan45.last=scan45.since-500u;
        break;
    case SELECT45:
        if(t-scan45.since<250000u && t-scan45.last<500u)return;
        scan45.last=t;
        X45(rd45(4,&s));W41(scanLast,s);
        if(s&128){finish45(PROTOCOL45);return;}
        if(s&64){
            X45(wr45(1,0));W41(selected,R41(selected)|(1u<<id));
            enter45(REQ45);
        }else if(t-scan45.since>=250000u){
            X45(idle45());next45();
        }
        break;
    case REQ45:
        X45(rd45(4,&s));W41(scanLast,s);
        if((s&0xc2)!=64){finish45(PROTOCOL45);return;}
        if(!(s&32))return;
        scan45.phase=(s>>2)&7;
        if(scan45.job && R41(st.managed) && cap==2 && !flush &&
           scan45.cmd==ncmd && scan45.phase<=1){
            if(scan45.n || scan45.validStatus || scan45.validMsg ||
               scan45.phase!=!out || !scan45.span50 || scan45.span50>(R41(stream67)?64u:4u)){
                finish45(PROTOCOL45);return;
            }
            scan45.dma66=1;scan45.since=now();
            X45(start66(out));return;
        }
        if(scan45.phase==2 && scan45.cmd<ncmd){
            /* With one owner, TCR stays at COMMAND between successive
             * CDB bytes. Check live phase on every REQ as before. */
            if(!scan45.cmd || !scan45.job || !fast72()){X45(wr45(3,2));}
            X45(wr45(0,cdb[scan45.cmd++]));
            X45(wr45(1,1));X45(wr45(1,17));
        }else if(scan45.phase==0 && out && scan45.cmd==ncmd &&
                 !scan45.validStatus && !scan45.validMsg && scan45.n<512u*scan45.span50){
            if(!scan45.n)X45(wr45(3,0));
            unsigned offset=scan45.n++;
            X45(wr45(0,payload61(offset/512)[offset%512]));
            X45(wr45(1,1));X45(wr45(1,17));
        }else{
            if(scan45.cmd!=ncmd || scan45.validMsg ||
               !((scan45.phase==1 && !out && !flush && !scan45.validStatus && scan45.n<(cap==2?(scan45.job?scan45.span50:1)*512u:cap==3?mode6[4]:cap?8u:36u)) ||
                 (scan45.phase==3 && !scan45.validStatus) ||
                 (scan45.phase==7 && scan45.validStatus))){
                finish45(PROTOCOL45);return;
            }
            /* TCR stays latched for the data phase. Keep reading CBSR for
             * every REQ and ACK, and reprogram TCR for status and message. */
            if(scan45.job && R41(st.managed) && scan45.phase==1 && scan45.phaseValid51){
                I41(st.phaseSaved51);
            }else{
                X45(wr45(3,scan45.phase));
                scan45.phaseValid51=(scan45.phase==1);
            }
            X45(rd45(0,&r));
            if(scan45.phase==1)scan45.data[scan45.n++]=r;
            else if(scan45.phase==3){
#ifdef TRACE70
    if(tr70.on && scan45.stage61==2)tr70.status=now();
#endif
scan45.status=r;scan45.validStatus=1;}
            else {
#ifdef TRACE70
    if(tr70.on && scan45.stage61==2)tr70.msg=now();
#endif
scan45.msg=r;scan45.validMsg=1;}
            X45(wr45(1,16));
        }
        enter45(ACK45);break;
    case ACK45:
        X45(rd45(4,&s));W41(scanLast,s);
        if(s&128){finish45(PROTOCOL45);return;}
        if(s&32)return;
        X45(wr45(1,0));
        
#ifdef TRACE70
    if(scan45.validMsg && scan45.stage61==2 && scan45.n==512u*scan45.span50)ack70(scan45.span50);
#endif
        enter45(scan45.validMsg?RELEASE45:REQ45);break;
    case RELEASE45:
        X45(rd45(4,&s));W41(scanLast,s);
        
#ifdef TRACE70
    poll70();
#endif
        if(!releasing){if(!(s&0xe2))complete45();break;}
        if(s&0xa2u){finish45(PROTOCOL45);return;}
        if(!(s&0x40u)){
            if(scan45.observed69 || wait69>=600000u){
                X45(rd45(5,&r));
                if(r&0x23u){finish45(PROTOCOL45);return;}
                X45(rd45(4,&s));
                if(s&0xe2u){finish45(PROTOCOL45);return;}
            }
            
#ifdef TRACE70
    free70(OK45);
#endif
            if(wait69>GET69(peak))SET69(peak,wait69);
            if(wait69>=600000u)INC69(late);
            complete45();
        }else if((wait69>=50 && !scan45.observed69) ||
                 (wait69>=600000u && scan45.observed69==1)){
            unsigned rc=inspect69(t,s);
            if(rc)finish45(rc);
        }
        break;
    default:finish45(PROTOCOL45);break;
    }
#undef X45
}


#undef finish45
