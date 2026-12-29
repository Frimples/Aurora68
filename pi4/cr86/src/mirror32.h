/* MPL-2.0. CR32. The mixer never waits for the bus. The single SE07 owner
 * writes only upper bytes in the half the BBU is not currently reading. */
#define BASE32 0x7ffd00u
#define HALF32 185u
#define CAP32 8192u
static int16_t mono32[CAP32];
static unsigned head32 __attribute__((aligned(128)));
static unsigned tail32 __attribute__((aligned(128)));
static unsigned enabled32,drop32,peak32;
static struct {
 unsigned setup,edge,poll,low,discard,locked,second,offset,begin,until,pos,mask;
 unsigned fraction,play,run,edges,halves,late,miss,underrun,trim;
 unsigned bytes,nonzero,silent,high,peak_us,wait;
 unsigned char samples[HALF32],shadow[HALF32*2],known[HALF32*2];
} sp32;
/* Called only by the Pi 4 Solo SE VCHIQ backend after explicit opt-in. */
void live_pcm32(const int16_t *pcm,unsigned count){
    if(!__atomic_load_n(&enabled32,__ATOMIC_ACQUIRE))
        __atomic_store_n(&enabled32,1,__ATOMIC_RELEASE);
    unsigned h=DGET(head32),n=h-__atomic_load_n(&tail32,__ATOMIC_ACQUIRE);
    if(count>CAP32 || n>CAP32-count){DSET(drop32,DGET(drop32)+count);return;}
    for(unsigned i=0;i<count;i++){
        int l=(int16_t)__builtin_bswap16((uint16_t)pcm[i*2]);
        int r=(int16_t)__builtin_bswap16((uint16_t)pcm[i*2+1]);
        mono32[(h+i)&(CAP32-1)]=(int16_t)((l+r)/2);
    }
    if(n+count>DGET(peak32))DSET(peak32,n+count);
    __atomic_store_n(&head32,h+count,__ATOMIC_RELEASE);
}
void live_start32(void){__atomic_store_n(&enabled32,1,__ATOMIC_RELEASE);}
/* CR53. PB7 resets the SE sound circuit. Release it once, after
 * priming both halves. The mixer supplies volume and intentional mute. */
static unsigned opens35,held35,active53,edgeGaps50,partial50,missSecond50;
static int enable53(void){
    if(sp32.play || sp32.mask!=3)return 1;
    mute32=0;
    if(!set(0,48))return 0;
    armed53=1;
    DINC(opens35);
    DSET(sp32.play,1);
    return 1;
}
static int quiet32(void){
    /* Abandon the expired write window. Keep the last samples playing
     * and the resampler running. Resume only inside a fresh safe window. */
    sp32.pos=HALF32;
    if(!sp32.play){
        sp32.mask=0;
        return 1;
    }
    unsigned i=0;
    while(i<2*HALF32 && sp32.shadow[i]==128)i++;
    if(i==2*HALF32)DINC(held35);else DINC(active53);
    return 1;
}
static int init32(void){
    unsigned d;
    /* Drive PB7 high before switching it to output. Keep PA6 high, only
       add PA0..2 (moderate volume) to DDRA. Leave all other bits alone. */
    mute32=128;
    if(!set(0,48) || !set(2,176) || !get(2,&d) || d!=176 ||
       !set(15,67) || !set(3,71) || !get(3,&d) || d!=71 ||
       !get(15,&d) || (d&71)!=67 || !set(13,2))return 0;
    sp32.poll=now();sp32.pos=HALF32;sp32.setup=1;
    return 1;
}
/* 48,000 / (2 * 60.15) = 160000/401 input frames per half.
 * Integrate piecewise-constant samples over each output interval. Slowly
 * steer around the nominal rate for independent HDMI and SE clocks. */
#ifdef CR41_H
/* Explicit remote check only. A short triangle at the final mono stage.
 * No PCM, volume, or gate changes upstream. Expire even on a sync fault. */
static unsigned testStart50,testPosition50,testActive50;
/* No remote bus addresses. Sample only the just-completed inactive half
 * during an explicit test and check VIA without acknowledging CA1. */
static struct {
    unsigned id,rendered,complete,checked,nonzero,bad,first,want,got;
    unsigned controls,ctrlBad,port,dirs,acr,muted,late;
} audit51;
static int readback51(void){
    if(!audit51.rendered)return 1;
    audit51.rendered=0;DINC(audit51.complete);
    if(!sp32.play){DINC(audit51.muted);return 1;}
    if((int32_t)(sp32.until-now())<2100){DINC(audit51.late);return 1;}
    unsigned pb,pa,db,da,a;
    if(!get(0,&pb)||!get(15,&pa)||!get(2,&db)||!get(3,&da)||!get(11,&a))return 0;
    DSET(audit51.port,(pb<<8)|pa);DSET(audit51.dirs,(db<<8)|da);DSET(audit51.acr,a);
    DINC(audit51.controls);
    /* A floppy job may temporarily drive PA4 and PA5. */
    if((pb&128)||(pa&71)!=67||db!=176||(da!=71 && da!=119)||(a&128))DINC(audit51.ctrlBad);
    for(unsigned n=0;n<4 && (int32_t)(sp32.until-now())>1100;n++){
        unsigned j=(DGET(audit51.complete)*17u+n*46u)%HALF32;
        unsigned v=0,addr=BASE32+2*(sp32.offset+j),want=sp32.samples[j];
        if(!access_panel(addr,1,1,&v))return 0;
#ifdef SE07_MAP52
        addr=physical52(addr);
#endif
        if(v!=want){
            if(!DGET(audit51.bad)){DSET(audit51.first,addr);DSET(audit51.want,want);DSET(audit51.got,v);}
            DINC(audit51.bad);sp32.known[sp32.offset+j]=0;
        }
        if(v!=128)DINC(audit51.nonzero);
        DINC(audit51.checked);
    }
    return 1;
}
static void checkJack50(unsigned t){
    W41(st.live50,sp32.play);W41(st.audible50,sp32.nonzero);W41(st.late50,sp32.miss);
    W41(st.audiodrop50,DGET(drop32));
    if(testActive50 && (t-testStart50>=3000000u || testPosition50==6660))testActive50=0;
    if(R41(st.ping50)!=R41(st.ack50)){
        DSET(audit51.id,0);
        DSET(audit51.complete,0);DSET(audit51.checked,0);DSET(audit51.nonzero,0);
        DSET(audit51.bad,0);DSET(audit51.first,0);DSET(audit51.want,0);DSET(audit51.got,0);
        DSET(audit51.controls,0);DSET(audit51.ctrlBad,0);DSET(audit51.muted,0);DSET(audit51.late,0);
        DSET(audit51.port,0);DSET(audit51.dirs,0);DSET(audit51.acr,0);
        audit51.rendered=0;DSET(audit51.id,R41(st.ping50));
        testActive50=1;
        testPosition50=0;testStart50=t;W41(st.frames50,0);
        W41(st.ack50,R41(st.ping50));
    }
}
#endif
static void render32(void){
    unsigned t=DGET(tail32),n=__atomic_load_n(&head32,__ATOMIC_ACQUIRE)-t;
    if(n>3648){unsigned x=n-2112;t+=x;n-=x;DSET(sp32.trim,DGET(sp32.trim)+x);}
    if(sp32.mask==3 && !sp32.run && n>=1536)sp32.run=1;
    sp32.fraction+=160000;
    unsigned use=sp32.fraction/401;sp32.fraction%=401;
    /* Normal 384-frame packet jitter must not modulate the pitch. */
    if(n>2944)use++;else if(n<1024)use--;
    if(sp32.run && n<use){DINC(sp32.underrun);sp32.run=0;}
    unsigned used=0,amp=0;
    for(unsigned j=0;j<HALF32;j++){
        int sum=0;
        if(sp32.run){
            unsigned end=(j+1)*use;
            while(used<end){
                unsigned i=used/HALF32,stop=(i+1)*HALF32;
                if(stop>end)stop=end;
                sum+=mono32[(t+i)&(CAP32-1)]*(int)(stop-used);
                used=stop;
            }
        }
        int x=sum/(int)use;
        unsigned y=(unsigned)(x+32896)>>8;
        if(y>255)y=255;
        sp32.samples[j]=(unsigned char)y;
        if(y!=128){amp++;unsigned a=y>128?y-128:128-y;if(a>sp32.high)DSET(sp32.high,a);}
    }
    __atomic_store_n(&tail32,t+(sp32.run?use:0),__ATOMIC_RELEASE);
#ifdef CR41_H
    audit51.rendered=0;
    if(R41(st.ping50) && sp32.play && sp32.mask==3 &&
       testActive50 && testPosition50<6660){
        for(unsigned j=0;j<HALF32;j++){
            unsigned p=testPosition50++,u=p%50;
            int w=(int)(u<25?u:50-u)*2-25;
            unsigned a=p<370?p:(p>6289?6659-p:370);
            sp32.samples[j]=(unsigned char)(128+w*(int)a/370);
        }
        audit51.rendered=1;
        W41(st.frames50,testPosition50);
    }
#endif
    if(amp){DSET(sp32.nonzero,DGET(sp32.nonzero)+amp);sp32.silent=0;}
    else if(sp32.silent<8)sp32.silent++;
}
static int half32(unsigned dst,unsigned until){
    if(sp32.pos<HALF32){DINC(partial50);DINC(sp32.miss);if(!quiet32())return 0;}
    unsigned t=now();
    if((int32_t)(until-t)<2800){DINC(sp32.late);return quiet32();}
    sp32.offset=dst;sp32.pos=0;sp32.begin=t;sp32.until=until;
    render32();
    return 1;
}
static int service32(void){
    if(!__atomic_load_n(&enabled32,__ATOMIC_ACQUIRE))return 1;
    if(!sp32.setup)return init32();
    unsigned t=now();
#ifdef CR41_H
    if(R41(st.managed))checkJack50(t);
#endif
    /* Observe CA1 before using it. Do not extrapolate through a lost
       edge. Low is a lower bound on the latest edge, used for deadlines. */
    if((!sp32.locked || t-sp32.edge>=11700u) && t-sp32.poll>=300){
        unsigned f,prev=sp32.poll;sp32.poll=t;
        if(!get(13,&f))return 0;
        if(f&2){
            if(!set(13,2))return 0;
            /* A latched CA1 revealed after a clock outage can be stale.
               Clear it and require a new observed edge before writing. */
            unsigned valid=!sp32.discard && sp32.low && t-prev<3000 && now()-prev<3000;
            sp32.discard=0;
            sp32.low=0;DINC(sp32.edges);
            if(!valid || (sp32.locked && !sp32.second)){
                if(!valid)DINC(edgeGaps50);else DINC(missSecond50);
                sp32.locked=0;DINC(sp32.miss);return quiet32();
            }
            sp32.locked=1;sp32.second=0;sp32.edge=now();sp32.wait=sp32.edge-prev;
            if(!half32(HALF32,prev+7100u))return 0;
        }else sp32.low=1;
    }
    if(!sp32.locked)return 1;
    t=now();
    if(t-sp32.edge>18600u){
        sp32.discard=1;
        sp32.locked=0;DINC(sp32.miss);return quiet32();
    }
    if(!sp32.second && t-sp32.edge>=8400u){
        sp32.second=1;
        if(!half32(0,sp32.edge-sp32.wait+15400u))return 0;
    }
    if(sp32.pos>=HALF32)return 1;
    unsigned began=now(),writes=0;
    while(sp32.pos<HALF32){
        unsigned i=sp32.offset+sp32.pos,v=sp32.samples[sp32.pos];
        /* Only the mirror owns sound RAM. Preserve individual completed bytes
         * across a missed deadline. Only startup needs two primed halves. */
        if(!sp32.known[i] || sp32.shadow[i]!=v){
            t=now();
            if((int32_t)(sp32.until-t)<=0 || (writes && t-began>=350))break;
            if(!row26){
                if(!running()){d_fail(D_CLOCK);return 0;}
                row26=1;
            }
            if(!access_panel(BASE32+2*i,1,0,&v)){row26=0;return 0;}
            sp32.shadow[i]=(unsigned char)v;sp32.known[i]=1;DINC(sp32.bytes);writes++;
        }
        sp32.pos++;
        if(writes>=64)break;
    }
    if(row26){
        row26=0;
        if(!running()){d_fail(D_CLOCK);return 0;}
    }
    if(sp32.pos<HALF32 && (int32_t)(sp32.until-now())<=0){DINC(sp32.late);return quiet32();}
    if(sp32.pos==HALF32){
        unsigned us=now()-sp32.begin;
        if(us>sp32.peak_us)DSET(sp32.peak_us,us);
        sp32.mask|=sp32.offset?2:1;
        DINC(sp32.halves);
        if(!enable53())return 0;
#ifdef CR41_H
        if(!readback51())return 0;
#endif
    }
    return 1;
}
static void mirror_report32(void){
    if(!DGET(enabled32))return;
#ifdef CR41_H
    if(DGET(audit51.id)){
        kprintf("[JACK51] request=%u halves=%u checked=%u nonzero=%u bad=%u addr=%x want=%x got=%x muted=%u late=%u\n",
            DGET(audit51.id),DGET(audit51.complete),DGET(audit51.checked),DGET(audit51.nonzero),DGET(audit51.bad),
            DGET(audit51.first),DGET(audit51.want),DGET(audit51.got),DGET(audit51.muted),DGET(audit51.late));
        kprintf("[VIA51] checks=%u bad=%u PBPA=%04x DDR=%04x ACR=%02x\n",
            DGET(audit51.controls),DGET(audit51.ctrlBad),DGET(audit51.port),DGET(audit51.dirs),DGET(audit51.acr));
    }
#endif
    unsigned t=DGET(tail32),h=DGET(head32);
    kprintf("[A50] invalidEdge=%u partial=%u second=%u run=%u lock=%u\n",DGET(edgeGaps50),DGET(partial50),DGET(missSecond50),DGET(sp32.run),DGET(sp32.locked));
    kprintf("[GATE35] opens=%u fault_mutes=%u held_idle=%u\n",DGET(opens35),DGET(mutes35),DGET(held35));
    kprintf("[HOLD53] active=%u run=%u\n",DGET(active53),DGET(sp32.run));
    kprintf("[SE32] on=%u edges=%u halves=%u writes=%u nz=%u peak=%u queued=%u high=%u dropped=%u trimmed=%u dry=%u late=%u missed=%u max_us=%u\n",
            DGET(sp32.play),DGET(sp32.edges),DGET(sp32.halves),DGET(sp32.bytes),
            DGET(sp32.nonzero),DGET(sp32.high),h-t,DGET(peak32),DGET(drop32),DGET(sp32.trim),
            DGET(sp32.underrun),DGET(sp32.late),DGET(sp32.miss),DGET(sp32.peak_us));
}

