/* MPL-2.0. Called exclusively from the SE07 owner, outside CRT/sound bursts.
 * The two original probes only read the controllers. The guest still sees Solo devices.
 * Requests are generation counters: odd = sample once, even = disarm.
 * No per-sector, DMA, strobed drive command or guest-provided bus addresses. */
#define IWM44 0xdfe1ffu
#define NCR44 0x5ff000u
struct run44 {
    unsigned request,begin,last,n,raw,present,media,noisy,csbs,bas,mode,nonidle;
};
static struct run44 run44[2];

static int rd44(unsigned dev,unsigned reg,unsigned *value){
    unsigned a;
    if(dev==0){
        /* CA0..2, LSTRB low, enable off/on, drive select, Q6 low/high, Q7 low. */
        if(reg>14 || reg==7)return 0;
        a=IWM44+512u*reg;
    }else if(dev==1 && (reg==2 || reg==4 || reg==5)){
        a=NCR44+16u*reg;
    }else return 0;
    *value=0;
    if(!io(a,1,1,value))return 0;
    I41(ro[dev].reads);W41(ro[dev].addr,a);
    return 1;
}
/* The CR43 owner only has two legal Port A states. Preserve screen and volume,
 * never touch PA3. Change only drive select and SEL on PA4/5 through ORA
 * without handshake. The previous output latch for PA4/5 is always zero.
 * Restore DDRA and the latch before yielding to the audio owner. */
static int select44(unsigned reg,unsigned bits){
    if(reg==3){if(bits!=0x70 && bits!=0x77)return 0;}
    else if(reg==15){if((bits&~0x30u)!=64 && (bits&~0x30u)!=67)return 0;}
    else return 0;
    return io(VIA+512*reg,1,0,&bits);
}
static int sense44(struct run44 *p){
    static const unsigned sense[]={7,6,8};
    unsigned slot=p->n/3,reg=sense[p->n%3],d,latch,v;
    if(!get(3,&d)||!get(15,&v))return 0;
    latch=d==71?67:64;
    if((d!=71 && d!=64)||(v&d)!=latch)return 2;
    /* Sequence derived from v0.23 se_drive_sense. Switch 9 enables the
       interface only. Never assert LSTRB or Q7, even during cleanup. */
    if(!rd44(0,6,&v)||!rd44(0,8,&v)||!rd44(0,14,&v)||
       !select44(15,latch|(slot==1?16:0)|(reg&8?32:0))||
       !select44(3,d|48u))return 0;
    for(unsigned i=0;i<3;i++)if(!rd44(0,2*i+((reg>>i)&1),&v))return 0;
    if(!rd44(0,slot==2?11:10,&v)||!rd44(0,9,&v))return 0;
    /* IWM D is high impedance on switch 13. Set Q6 once and ignore its
       return byte. Sample on switch 14 with Q7 low and Q6 held high. */
    if(!rd44(0,13,&v))return 0;
    delay(20);
    unsigned ones=0;
    for(unsigned i=0;i<5;i++){
        if(!rd44(0,14,&v))return 0;
        if(!(v&32) || (v&64))p->noisy|=1u<<(p->n+9);
        ones+=(v>>7)&1;
        delay(5);
    }
    if(!rd44(0,8,&v)||!rd44(0,12,&v)||!rd44(0,10,&v)||
       !set(3,d)||!set(15,latch)||!get(3,&v))return 0;
    if(v!=d){d_fail(D_PAGE);return 0;}
    if(!get(15,&v))return 0;
    if((v&d)!=latch){d_fail(D_PAGE);return 0;}
    if(ones && ones!=5)p->noisy|=1u<<p->n;
    p->raw|=(ones>=3?1u:0u)<<p->n;
    if(p->n%3==2){
        unsigned code=(p->raw>>(3*slot))&7u;
        if((code&3u)==2u){
            p->present|=1u<<slot;
            if(!(code&4))p->media|=1u<<slot;
        }
    }
    return 1;
}
static int scsi44(struct run44 *p){
    unsigned s,b,m;
    /* Only mode, current bus status and bus-and-status. No reset-IRQ read,
       pseudo DMA, initiator request, target selection or data register. */
    if(!rd44(1,4,&s)||!rd44(1,5,&b)||!rd44(1,2,&m))return 0;
    p->csbs=s;p->bas=b;p->mode=m;p->raw|=s;p->noisy|=b;
    if(s&0xc2)p->nonidle++;
    return 1;
}
static void end44(unsigned k,unsigned result){
    struct run44 *p=&run44[k];
    W41(ro[k].result,result);W41(ro[k].samples,p->n);
    W41(ro[k].elapsed,now()-p->begin);
    if(!k){
        W41(drive,p->present);W41(disk,p->media);W41(sense,p->raw);W41(mixed,p->noisy);
    }else{
        W41(csbs,p->csbs);W41(bas,p->bas);W41(mode44,p->mode);
        W41(anyBus,p->raw);W41(anyStatus,p->noisy);W41(nonidle,p->nonidle);
    }
    __atomic_store_n(&d41.ro[k].done,p->request,__ATOMIC_RELEASE);
}
static void poll44(void){
    static unsigned turn;
    if(!R41(pi)||!DGET(dbus.ready)||DGET(dbus.fault)||!se07_ready||row26)return;
    for(unsigned i=0;i<2;i++){
        unsigned k=(turn+i)&1;
        struct run44 *p=&run44[k];
        unsigned req=__atomic_load_n(&d41.ro[k].request,__ATOMIC_ACQUIRE);
        if(req==R41(ro[k].done))continue;
        if(!(req&1)){
            /* A sense group never leaves a drive selected across calls. */
            __atomic_store_n(&d41.ro[k].done,req,__ATOMIC_RELEASE);
            continue;
        }
        unsigned t=now();
        if(p->request!=req)*p=(struct run44){.request=req,.begin=t};
        if(t-p->begin>=2000000u){end44(k,3);continue;}
        if(p->n && t-p->last<(k?250u:4000u))continue;
        /* Do not start a floppy batch in the refill or the CA1 watch window. */
        if(!k && sp32.setup && (sp32.pos<HALF32 ||
           (sp32.locked && (t-sp32.edge>11100u ||
            (!sp32.second && t-sp32.edge>5400u)))))continue;
        turn=k^1u;
        int ok=k?scsi44(p):sense44(p);
        p->last=now();
        if(ok!=1){end44(k,ok?2:4);return;}
        if(++p->n==(k?12u:9u))end44(k,1);
        return;
    }
}

