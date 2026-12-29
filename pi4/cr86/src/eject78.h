/* MPL-2.0. Single SE bus owner. Hold the external Sony eject latch across
 * service turns. Never spin for the mechanical interval or re-pulse on error. */
static struct {unsigned start,stamp,poll,empty,dir,latch;} ej78;
static int presence78(void){
    struct run44 sample={.n=6};
    for(;sample.n<=8;sample.n++){
        int rc=sense44(&sample);
        if(rc!=1){if(!rc)d_fail(D_PAGE);return -1;}
    }
    if(sample.noisy || !(sample.present&4))return -1;
    return !!(sample.media&4);
}
static int release78(void){
    unsigned v;
    if(!line46(6))return 0;
    delay(10);
    return line46(8)&&line46(12)&&line46(10)&&ca46(0)&&
        set(3,ej78.dir)&&set(15,ej78.latch)&&get(3,&v)&&v==ej78.dir&&
        get(15,&v)&&(v&ej78.dir)==ej78.latch;
}
static int pulse78(void){
    unsigned v,d;
    if(!get(3,&d)||!get(15,&v))return 0;
    unsigned latch=d==71?67:64;
    if((d!=71&&d!=64)||(v&d)!=latch)return 0;
    ej78.dir=d;ej78.latch=latch;
    if(!line46(6)||!line46(8)||!line46(14)||!line46(12)||
       !select44(15,latch)||!select44(3,d|48u)||!ca46(7)||
       !line46(11)||!line46(9))return 0;
    delay(5);
    if(!io(IWM44+7*512u,1,1,&v))return 0;
    ej78.stamp=now();I41(f77.pulses);W41(f77.eState,1);
    return 1;
}
static void finish78(unsigned req,unsigned code){
    if(code==1){
        insert49(0);I41(f77.removed);
    }else{
        /* A disk left in the drive must not be offered again automatically. */
        __atomic_fetch_or(&d41.st.ejected,128u,__ATOMIC_RELEASE);
        if(R41(st.jobGen)==R41(st.epoch))invalidate49();
        I41(f77.eFail);
    }
    W41(f77.eState,0);W41(f77.eResult,code);
    kprintf("[EJ78] req=%u result=%u pulses=%u hold_us=%u confirmed=%u failed=%u\n",
       req,code,R41(f77.pulses),R41(f77.holdUs),R41(f77.removed),R41(f77.eFail));
    W41(sc.status,code);
    __atomic_store_n(&d41.sc.done,req,__ATOMIC_RELEASE);
}
static void eject78(unsigned req){
    unsigned t=now(),phase=R41(f77.eState);
    int cancelled=__atomic_load_n(&d41.f77.cancelled,__ATOMIC_ACQUIRE)==req;
    if(!phase){
        W41(f77.eResult,0);W41(f77.holdUs,0);
        if(cancelled || !R41(st.present) || R41(st.epoch)!=R41(st.jobGen) ||
           R41(f77.lock)==R41(st.epoch) || R41(f77.timeout)==R41(st.epoch) ||
           !(R41(st.desired)&128) || R41(fdReq)!=R41(fdDone) || ism77.changed){
            finish78(req,20);return;
        }
        if(tracks50.coast && !stop50()){d_fail(D_PAGE);finish78(req,4);return;}
        int in=presence78();
        if(in<0){finish78(req,21);return;}
        ej78.start=t;ej78.empty=0;ej78.poll=t;
        if(!in){W41(f77.eState,2);return;}
        if(!pulse78()){d_fail(D_PAGE);finish78(req,4);}
        return;
    }
    if(phase==1){
        if(t-ej78.stamp<750000u)return;
        if(!release78()){d_fail(D_PAGE);finish78(req,4);return;}
        W41(f77.holdUs,t-ej78.stamp);
        W41(f77.eState,2);ej78.poll=now();return;
    }
    if(cancelled || t-ej78.start>=2000000u){finish78(req,22);return;}
    if(t-ej78.poll<20000u)return;
    ej78.poll=t;
    int in=presence78();
    if(in!=0)ej78.empty=0;
    else if(++ej78.empty==2)finish78(req,1);
}
