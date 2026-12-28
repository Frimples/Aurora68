/* MPL-2.0. External double-sided drive only. Write opt-in, bounded seek, no eject. */
#include "gcr46.h"
static struct {unsigned generation,begin,step,since,dir,latch,via,enabled,motor,reads,nibs,previous,wrote84;} disk46;
#include "splice61.h"
static int sw46(unsigned n,unsigned *v){
    if(n>14 || n==7)return 0;
    disk46.reads++;*v=0;
    return io(IWM44+512*n,1,1,v);
}
static int line46(unsigned n){unsigned v;return sw46(n,&v);}
static int ca46(unsigned r){
    return line46(r&1)&&line46(2+((r>>1)&1))&&line46(4+((r>>2)&1));
}
static int command49(unsigned r){
    unsigned tmp=0;
    if((r!=2 && r!=6 && r!=0 && r!=4 && r!=1)||!disk46.enabled || !select44(15,disk46.latch) ||
       !line46(6)|| !ca46(r))return 0;
    delay(5);
    if(!io(IWM44+7*512,1,1,&tmp))return 0;
    disk46.reads++;delay(5);
    if(!line46(6))return 0;
    delay(10);if(r==2||r==6)disk46.motor=r==2;
    return 1;
}
static int motor46(unsigned r){return (r==2 || r==6) && command49(r);}
static int status46(unsigned r,unsigned *high){
    if(!select44(15,disk46.latch|((r&8)?32u:0u))||!ca46(r)||!line46(13))return 0;
    delay(20);
    unsigned v,n=0;
    for(unsigned i=0;i<5;i++){
        if(!sw46(14,&v))return 0;
        if((v&127)!=0x37)return 2;
        n+=(v>>7)&1;delay(5);
    }
    if(n&&n!=5)return 2;
    *high=n!=0;return 1;
}
static int leave46(int coast){
    unsigned v;
    if(disk46.motor && !coast && !motor46(6))return 0;
    tracks50.coast=coast;tracks50.started=now();
    if(coast)I41(st.hold50);
    if(disk46.enabled && (!line46(8)||!line46(12)||!line46(10)||!ca46(0)))return 0;
    if(disk46.via){
        if(!set(3,disk46.dir)||!set(15,disk46.latch)||!get(3,&v)||v!=disk46.dir||
           !get(15,&v)||(v&disk46.dir)!=disk46.latch)return 0;
    }
    return 1;
}
/* The drive's motor latch is distinct from IWM enable. Always release
 * IWM and restore the VIA before any service turn, even during a burst. */
static int stop50(void){
    if(!tracks50.coast)return 1;
    if(!select44(15,disk46.latch)||!select44(3,disk46.dir|48u) ||
       !line46(6)||!line46(14)||!line46(11)||!line46(9)||!leave46(0))return 0;
    W41(fd.motor,0);return 1;
}
#include "mfm77.h"
static void done46(unsigned code){
    if(ism77.changed && se07_ready && !DGET(dbus.fault) && !restore77()){d_fail(D_PAGE);code=4;}
    if(goal49.managed)W41(f77.phase,tracks50.phase61);
    if(goal49.managed && (code==9 || code==10) && !tracks50.fail51){
        DSET(tracks50.failLba51,tracks50.lba);
        DSET(tracks50.failGoal51,(goal49.track<<16)|(goal49.side<<8)|goal49.sector);
        DSET(tracks50.failHeaders51,tracks50.matched51);
        DSET(tracks50.failData51,tracks50.decoded51);
        DSET(tracks50.failBad51,R41(fd.bad));DSET(tracks50.failCode51,code);
        DSET(tracks50.fail51,1);
    }
    if(se07_ready && !DGET(dbus.fault) && !leave46(code==1 && goal49.managed && !goal49.detect && R41(st.ahead50)>1)){d_fail(D_PAGE);code=4;}
    if(!se07_ready||DGET(dbus.fault))code=4;
    W41(fd.result,code);W41(fd.us,now()-disk46.begin);W41(fd.reads,disk46.reads);
    W41(fd.nibs,disk46.nibs);W41(fd.motor,disk46.motor);
    __atomic_store_n(&d41.fdDone,disk46.generation,__ATOMIC_RELEASE);
}
#include "next83.h"
#include "batch82.h"
static void floppy46(void){
    unsigned req=__atomic_load_n(&d41.fdReq,__ATOMIC_ACQUIRE);
    if(!R41(pi)||req==R41(fdDone)||!se07_ready||DGET(dbus.fault)||!DGET(dbus.ready)||row26)return;
    unsigned t=now(),v,d;
    if(disk46.generation!=req){
        clear83();
        tracks50.phase61=0;
        if(!batch82.count && goal49.managed && tracks50.write61 && !R41(f77.hd)){
            unsigned a=tracks50.lba-tracks50.base77;
            if(a<16 && (tracks50.have77&(1u<<a))){
                __builtin_memcpy(field46.plain,tracks50.tags77[a],12);
                prepare61();tracks50.phase61=1;I41(f77.tags);
            }
        }
        if(!goal49.managed)tracks50.write61=0;
        if(!goal49.managed)goal49=(struct goal49){.sector=2,.sides=2};
        disk46=(__typeof__(disk46)){.generation=req,.begin=t};
        W41(iw.ready[0],3);W41(iw.ready[1],3);W41(iw.spin,0);W41(iw.first,0);
        W41(iw.slow48,0);W41(iw.within48,0);W41(iw.n,0);W41(iw.polls,0);W41(iw.z,0);W41(iw.ff,0);W41(iw.high,0);
        W41(iw.min,~0u);W41(iw.max,0);W41(iw.gap,0);W41(iw.windows,0);
        tracks50.matched51=tracks50.decoded51=tracks50.search51=0;
        field46.part=field46.sync=field46.n=0;prep46();
        W41(fd.result,0);W41(fd.us,0);W41(fd.reads,0);W41(fd.nibs,0);W41(fd.motor,0);
        W41(fd.marks,0);W41(fd.headers,0);W41(fd.attempts,0);W41(fd.bad,0);
        W41(fd.signature,0);W41(fd.crc,0);W41(fd.track,255);W41(fd.side,255);
        W41(fd.sector,255);W41(fd.format,255);W41(fd.mode,255);
    }
    if(goal49.managed){I41(f77.progress);W41(f77.phase,tracks50.phase61);}
    if(R41(fdStop)==req || (goal49.managed && !goal49.detect &&
        __atomic_load_n(&d41.f77.cancelled,__ATOMIC_ACQUIRE)==R41(sc.req))){done46(2);return;}
    if(t-disk46.begin>=(goal49.managed?6200000u:4000000u)){done46(5);return;}
#define F46(x) do{if(!(x)){done46(4);return;}}while(0)
    if(!disk46.step){
        if(t-disk46.since<10000u && disk46.since)return;
        disk46.since=t;
        F46(get(3,&d)&&get(15,&v));
        disk46.dir=d;disk46.latch=d==71?67:64;
        if((d!=71 && d!=64)||(v&d)!=disk46.latch){done46(3);return;}
        F46(line46(6)&&line46(8)&&line46(14)&&line46(13)&&sw46(14,&v));
        if(v&96){F46(line46(12));return;}
        /* A single controller mode write allowed only with both enables off.
           Check the motor-off bit twice before raising Q7. */
        if((v&31)!=23){
            delay(10);F46(sw46(14,&v));
            if(v&96){F46(line46(12));done46(6);return;}
            unsigned modeByte=0x17;
            F46(io(IWM44+15*512,1,0,&modeByte));
            F46(sw46(14,&v));
        }
        W41(fd.mode,v&31);
        if((v&127)!=23){F46(line46(12));done46(6);return;}
        disk46.via=1;F46(select44(15,disk46.latch)&&select44(3,d|48));
        disk46.enabled=1;F46(line46(11)&&line46(9));
        unsigned fields[]={7,6,8};
        for(unsigned i=0;i<3;i++){
            unsigned high=0;int ok=status46(fields[i],&high);
            if(ok!=1 || high!=(i==1)){done46(!ok?4:ok==2?6:i==2?8:7);return;}
        }
        if(goal49.managed){
            unsigned drv=0,dd=1;
            int a=status46(5,&drv),b=status46(15,&dd);
            if(!a||!b){done46(4);return;}
            W41(f77.drive,a==1?drv:2);W41(f77.density,b==1?dd:2);
            unsigned high=a==1 && b==1 && drv && !dd;
            if(goal49.detect)W41(f77.hd,high);
            else if(high!=R41(f77.hd)){done46(8);return;}
            if(R41(f77.hd)){W41(protect61,1);if(tracks50.write61){done46(13);return;}}
        }
        if(!R41(f77.hd) && goal49.managed && (R41(mask61)&128) && (goal49.detect||tracks50.write61)){
            unsigned open=0;int ok=status46(9,&open);F46(ok);
            W41(protect61,ok!=1 || !open);
            if(tracks50.write61 && R41(protect61)){done46(13);return;}
        }
        unsigned h=0;int ready=status46(14,&h);F46(ready);
        W41(iw.ready[0],ready==1?!h:2);
        if(tracks50.coast && ready==1 && !h){disk46.motor=1;tracks50.coast=0;}
        else {tracks50.coast=0;F46(motor46(2));}
        W41(fd.motor,1);
        disk46.since=now()-((ready==1 && !h && goal49.managed && !goal49.detect)?24000u:0u);disk46.step=1;return;
    }
    if(disk46.step==1){
        /* Keep the proven half-second insertion check. On an already identified
           disk, proceed earlier only after an asserted drive-ready signal. */
        if(t-disk46.since<(goal49.managed && !goal49.detect?25000u:500000u))return;
        if(goal49.managed && t-goal49.last<5000u)return;
        goal49.last=t;
        unsigned h=0;int ready=status46(14,&h);F46(ready);
        W41(iw.ready[1],ready==1?!h:2);W41(iw.spin,now()-disk46.since);
        if(goal49.managed){
            if(ready!=1||h){if(t-disk46.since>1200000u)done46(11);return;}
            goal49.steps=0;goal49.last=t-20000;disk46.step=3;return;
        }
        F46(select44(15,disk46.latch));
    }
    if(disk46.step==3){
        if(t-goal49.last<18000u)return;
        unsigned h=0;
        if(status46(8,&h)!=1||h){done46(8);return;}
        if(status46(10,&h)!=1){done46(11);return;}
        if(!h){goal49.known=1;goal49.cylinder=0;}
        else if(goal49.known && !goal49.cylinder)goal49.known=0;
        if(!goal49.known || goal49.cylinder!=goal49.track){
            if(++goal49.steps>160){done46(11);return;}
            unsigned out=!goal49.known || goal49.cylinder>goal49.track;
            if(status46(1,&h)!=1||!h){goal49.last=now();return;}
            F46(command49(out?4:0));delay(20);F46(command49(1));
            if(goal49.known)goal49.cylinder=out?goal49.cylinder-1:goal49.cylinder+1;
            I41(st.steps);goal49.last=now();return;
        }
        if(status46(14,&h)!=1||h){goal49.last=now();return;}
        W41(st.position,goal49.cylinder);
        F46(select44(15,disk46.latch|(goal49.side?32u:0u)));
    }
    if(goal49.managed && R41(f77.hd)){
        if(disk46.step!=4){
            if(!enter77()){done46(17);return;}
            disk46.since=now();disk46.step=4;return;
        }
        if(t-disk46.since>=1250000u){done46(18);return;}
        int result=readHD77();
        if(result)done46(result>0?1:19);
        return;
    }
    if(disk46.step==1 || disk46.step==3){
        F46(ca46(4)&&line46(12));delay(5);
        disk46.step=2;disk46.since=now();return;
    }
    if(t-disk46.since>1250000u){
        if(goal49.managed && !goal49.retry){
            goal49.retry=1;I41(st.retries);
            /* Two distinct checked headers on this track and side establish
             * head position. Do not home and seek back to the same track. */
            unsigned h51=tracks50.matched51;
            if(h51 && (h51&(h51-1u))){
                disk46.since=t;return;
            }
            goal49.known=0;
            goal49.steps=0;goal49.last=t;disk46.step=3;return;
        }
        done46(R41(fd.bad)?10:9);return;
    }
    /* An enabled Pi 4 batch is the only caller allowed a longer search.
       Keep all three fresh drive checks on every write search. */
    unsigned write84=batch82.count && tracks50.phase61==1;
    if(batch82.count && (batch82.check || tracks50.phase61==1)){
        int ok=ready82();
        if(ok!=1){done46(ok);return;}
        batch82.check=0;
    }
    /* Yield between search windows. Once a candidate header appears,
       capture its field without an intervening ADB transaction. */
    unsigned window51=2500;
    if(goal49.managed && !goal49.detect){
        /* Vary search window phase. Never join partial fields across gaps. */
        window51=1650u+((++tracks50.search51*613u)%1451u);
        tracks50.extra51=!goal49.retry && t-disk46.since<185000u;
#ifdef CAPTURE_AUDIO51
        if(sp32.setup && (sp32.silent<3 || testActive50))tracks50.extra51=0;
#endif
        /* During sequential reads keep looking up to 5 ms for a header.
           Leave room in the existing 18 ms budget for one whole field.
           Under PCM load retain the original window. */
        if(tracks50.write61){
            tracks50.extra51=0;
            /* Readback only. Reserve at least 13.5 ms for the GCR field,
               preserve the 18 ms service cap, and vary phase on each pass. */
            if(tracks50.phase61==2)window51+=1400u;
            if(write84){
                /* The timer includes status reads and head reselect. In
                   CR83 these could consume most of a 1.65-3.10 ms window.
                   Vary the end phase against a rotating disk. Keep at
                   least 12.5 ms for the uninterrupted 717-byte field.
                   No change to pre-read, verify, retry or job deadlines. */
                window51=4700u+(((tracks50.search51*613u)^(t>>3))%701u);
                /* Break rotation lock on the existing retry. A shorter
                   turn every eighth scan late in the retry moves the following search
                   away from a repeatedly missed sector boundary. */
                if(goal49.retry && t-disk46.since>=1000000u && !(tracks50.search51&7u))
                    window51-=2000u;
                unsigned readyUs=now()-t;
                if(readyUs>R41(readyMax84))W41(readyMax84,readyUs);
                I41(scans84);
                W41(pending84,batch82.pending<<batch82.first);
                W41(seen84,tracks50.matched51);
            }
        }
        if(tracks50.extra51 && R41(st.ahead50)>1)window51+=1900;
    }else tracks50.extra51=0;
    field46.sync=field46.part=field46.n=0;
    if(disk46.wrote84 && next83.measure){
        W41(post84,now()-next83.stamp);
        disk46.wrote84=0;
    }
    resume83();
    F46(begin48());
    for(unsigned loops=0;loops<32000;loops++){
#ifdef D23_SIM
        /* Two polls per byte in the virtual-time peripheral. */
        unsigned elapsed=8u*loops;
#else
        unsigned elapsed=now()-t;
#endif
        if(elapsed>=18000u || (elapsed>=window51 && !field46.part)){
            if(field46.part)tracks50.cut51++;
            break;
        }
        if(!(loops&63)&&R41(fdStop)==req){done46(2);return;}
        disk46.reads++;F46(capture48(&v));
        /* Record data before the high-bit filter. Separate scheduler gaps. */
        unsigned stamp=now(),dt=stamp-disk46.previous;
        if(!R41(iw.polls)){W41(iw.first,stamp-disk46.since);dt=0;}
        disk46.previous=stamp;
        if(!loops){I41(iw.windows);if(dt>R41(iw.gap))W41(iw.gap,dt);}
        else {I41(iw.within48);if(dt>=16u)I41(iw.slow48);if(dt<R41(iw.min))W41(iw.min,dt);if(dt>R41(iw.max))W41(iw.max,dt);}
        unsigned ix=R41(iw.n);
        if(ix<64){W41(iw.raw[ix],v&255);W41(iw.dt[ix],dt);W41(iw.n,ix+1);}
        I41(iw.polls);
        if(!(v&255))I41(iw.z);
        if((v&255)==255)I41(iw.ff);
        if(!(v&128))continue;
        I41(iw.high);
        disk46.nibs++;settle48();
        int field=nib46(v&255);
        if(field && batch82.count){
            /* A header may begin just inside the search limit. If it
               finishes late, leave the sector pending with Q7 closed. */
            if(field==2 && elapsed>=5500u){I41(late84);return;}
            advance82(field);
            if(field==2 && next83.measure)disk46.wrote84=1;
            return;
        }
        if(field==2){
            if(__atomic_load_n(&d41.f77.cancelled,__ATOMIC_ACQUIRE)==R41(sc.req)){
                done46(2);return;
            }
            unsigned code=emitField82(splice61.bytes);
            if(code!=1){done46(code);return;}
            /* A retry spent finding the original field must not exhaust
               the readback search. Phase 2 cannot call emit61. Maintain
               the same absolute operation timeout, epoch and stop checks. */
            tracks50.phase61=2;W41(f77.phase,2);goal49.retry=0;tracks50.matched51=0;
            disk46.since=now();return;
        }
        if(field){
            if(tracks50.write61){
                if(!tracks50.phase61){
                    /* The complete, fresh field has just passed GCR and checksum. */
                    if(!__builtin_memcmp(field46.plain+12,d41.sc.data,512)){
                        I41(f77.skips);done46(1);return;
                    }
                    prepare61();tracks50.phase61=1;disk46.since=now();return;
                }
                if(tracks50.phase61!=2 || __builtin_memcmp(splice61.tag,field46.plain,12) ||
                   __builtin_memcmp(d41.sc.data,field46.plain+12,512)){done46(15);return;}
            }
            done46(1);return;
        }
    }
#undef F46
}
