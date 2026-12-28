/* MPL-2.0. Pi 4 external SWIM, HD MFM read-only. The external IWM owner
 * handles the motor, homing and stepping. Never enable ISM write mode.
 * The raw port reader is permitted only while ISM mode is confirmed. */
static struct { unsigned active,changed,limit,saveSetup; } ism77;
static int swout77(unsigned reg,unsigned byte){
    if(!R41(pi)||!goal49.managed||!se07_ready||DGET(dbus.fault)||
       reg<3 || reg>7 || (reg==7 && (byte&~0x8du)))return 0;
#ifdef IWM_FAST61
    if(ism77.active && ((reg==6 && (byte==24 || byte==1)) ||
                        (reg==7 && (byte==1 || byte==8))))
        return port62(reg,1,&byte,2);
#endif
    return io(IWM44+reg*512u,1,0,&byte);
}
static int swin77(unsigned reg,unsigned *v){
    if(!se07_ready||DGET(dbus.fault)||reg<8||reg>15)return 0;
    *v=0;
#ifdef IWM_FAST61
    if(ism77.active && reg==10)return port62(10,0,v,2);
    if(ism77.active && (reg==8||reg==9||reg==15))
        return port62(reg,0,v,1);
#endif
    return io(IWM44+reg*512u,1,1,v);
}
static int format77(unsigned ca){
    if((ca!=1 && ca!=5)||!select44(15,disk46.latch|32u)||!line46(6)||!ca46(ca))return 0;
    delay(5);
    unsigned v=0;
    if(!io(IWM44+7*512,1,1,&v))return 0;
    delay(5);
    if(!line46(6))return 0;
    delay(10);return 1;
}
static int restore77(void){
    if(!ism77.changed)return 1;
    if(ism77.active){
        if(!swout77(6,24)||!swout77(4,0xf3)||!swout77(6,0x86)||
           !swout77(5,ism77.saveSetup)||!swout77(6,64))return 0;
        ism77.active=0;
    }
    if(!line46(14)||!line46(12)||!line46(6)||!line46(11)||!line46(9)||
       !format77(5))return 0;
    ism77.changed=0;return 1;
}
/* CR82. One service turn still captures at most one data field.
 * Only the controller owner touches the staging mask. Storage publishes
 * the slots after controller restore and a final media/generation check. */
static struct { unsigned base,want,have,target,start; } batch81;
static struct { unsigned epoch,next,at; } seq81;
static void begin81(void){
    unsigned l=tracks50.lba,bit=1u<<goal49.sector;
    batch81=(__typeof__(batch81)){.base=l-goal49.sector,.target=bit,.want=bit,.start=now()};
    if(goal49.detect || tracks50.write61 || l>=2880)return;
    unsigned count=R41(st.offered51);
    /* Cover a run of single-block calls too. Never speculate on a
       standalone single-sector miss, a probe or across a side change. */
    if(count>1 || (seq81.epoch==R41(st.epoch) && seq81.next==l &&
                   now()-seq81.at<250000u)){
        for(unsigned i=goal49.sector+1;i<18;i++)
            if(!tracks50.valid[batch81.base+i])batch81.want|=1u<<i;
    }
    if(batch81.want!=bit)I41(f77.batches81);
}
static int finish81(void){
    __builtin_memcpy(field46.plain+12,tracks50.data[tracks50.lba],512);
    W41(fd.signature,sig46(field46.plain+12));W41(fd.crc,crc46(field46.plain+12));
    W41(fd.format,0x4d);return 1;
}
static int enter77(void){
    unsigned v;
    if(!R41(pi)||!R41(f77.hd)||tracks50.write61||!disk46.enabled||!disk46.motor)return 0;
    ism77.changed=1;
    if(!format77(1)||!line46(14)||!line46(12)||!line46(8)||!line46(13))return 0;
    delay(12);
    if(!sw46(14,&v)||(v&0x60))return 0;
    for(unsigned i=0;i<4;i++){
        unsigned x=i==1?0x17:0x57;
        if(!io(IWM44+15*512,1,0,&x))return 0;
    }
    /* These low-strobe phase writes are no-ops for the media on IWM.
       Fail closed if any phase loopback fails. */
    for(unsigned x=0xf5;x<=0xf7;x++){
        if(!swout77(4,x)||!swin77(12,&v)||v!=x){
            if(se07_ready && !DGET(dbus.fault))swout77(6,0x40);
            return 0;
        }
    }
    ism77.active=1;
    if(!swin77(13,&ism77.saveSetup)||!swout77(6,0xbe)||!swout77(5,0x20)||!swout77(6,0))return 0;
    /* SWIM 15.6672 MHz HD decoder timing parameters. */
    static const unsigned char param[16]={24,65,46,46,24,24,27,27,47,47,25,25,151,27,87,59};
    for(unsigned i=0;i<16;i++)if(!swout77(3,param[i]))return 0;
    if(!swout77(4,0xf3)||!select44(15,disk46.latch|(goal49.side?32u:0u))||
       !swout77(7,0x84)||!swout77(4,0xf4))return 0;
    begin81();I41(f77.enters);delay(10);return 1;
}
static unsigned crc77(unsigned crc,unsigned x){
    crc^=x<<8;
    for(int j=0;j<8;j++)crc=((crc<<1)^((crc&32768)?0x1021u:0))&65535;
    return crc;
}
/* SE FDHD ROM B306E171, offsets 35dc2/35e6c: separate ACTIONs,
 * reset FIFO and clear errors before each, use rMark through both CRCs.
 * The ROM uses a long initial poll then short per-byte waits. Bound the
 * first A1 to this sector and reserve 517 byte periods + service margin.
 * Never borrow time from the next slice or skip a non-FB field. */
static unsigned idEnd79, scanEnd79;
static int field77(unsigned mark,unsigned char *dst,unsigned len){
    unsigned v=0,c=0xffff,hs=0,err=0,last=0,peak=0,paired=0;
    int data=len==512;
    unsigned until=scanEnd79;
    if(data){
        unsigned latest=ism77.limit-8550u;
        until=idEnd79+4000u;
        if((int)(until-latest)>0)until=latest;
        if((int)(now()-until)>=0){I41(f77.noRoom);return 0;}
        W41(f77.budgetUs,until-idEnd79);
    }
    if(!swin77(10,&v)||!swout77(6,24)||!swout77(7,1)||!swout77(6,1)||
       !swin77(10,&v)||!swout77(7,8))return -1;
    if(data){
        unsigned arm=now()-idEnd79;
        W41(f77.armUs,arm);
        if(arm>R41(f77.maxArmUs))W41(f77.maxArmUs,arm);
    }
    for(unsigned j=0;j<len+6;j++){
        unsigned polls=0;
        do{
            unsigned t=now();
            if((int)(t-until)>=0 || (int)(t-ism77.limit)>=0 || ++polls>32768){
                if(j || data)I41(f77.shortField);
                if(data){
                    if(!swin77(10,&err))return -1;
                    if(j)I41(f77.partial);else I41(f77.noMark);
                    W41(f77.stopAt,j);W41(f77.stopHs,hs);W41(f77.stopErr,err);
                    W41(f77.stopUs,t-idEnd79);
                    if(err&7u)I41(f77.fifo);else if(err)I41(f77.signal);
                }
                return 0;
            }
            if(!swin77(15,&hs))return -1;
        }while(!(hs&128u));
        if(!swin77(9,&v))return -1;
        unsigned stamp=now();
        if(data){
            if(!j){
                if((int)(stamp-until)>=0){I41(f77.noMark);I41(f77.shortField);return 0;}
                W41(f77.markUs,stamp-idEnd79);
                if(stamp-idEnd79>=2300u)I41(f77.lateA1);
            }else if(stamp-last>peak)peak=stamp-last;
        }else if(j==len+5)idEnd79=stamp;
        last=stamp;
        until=stamp+(data?160u:80u);
        if(j<4){
            if(v!=(j<3?161:mark)){
                if(data){I41(f77.wrongMark);W41(f77.markByte,(j<<8)|v);}
                return 0;
            }
            if(!j && (hs&32u)){
                if(!swin77(10,&err))return -1;
                W41(f77.lastErr,err);
                if(err&7u){I41(f77.fifo);return 0;}
                if(err)I41(f77.acq);
            }
        }else if(j<len+4)dst[j-4]=v;
        c=crc77(c,v);
        /* Handshake D6 guarantees a second byte. Only drain pairs in
           the payload. Both CRC bytes always have fresh handshakes. */
        if(data && j>=4 && j+1<len+4 && (hs&0x60u)==0x40u){
            if(!swin77(9,&v))return -1;
            last=now();until=last+160u;
            dst[++j-4]=v;c=crc77(c,v);paired++;
        }
    }
    if(!swin77(10,&err)||!swout77(6,24))return -1;
    if(data){
        W41(f77.peakUs,peak);W41(f77.pairs,paired);
        W41(f77.fieldUs,now()-idEnd79);
    }
    if(err){
        W41(f77.lastErr,err);
        if(err&7u)I41(f77.fifo);else I41(f77.signal);
    }
    if(c){I41(f77.crcBad);if(len==512)I41(f77.dataCrc);else I41(f77.idCrc);}
    if(hs&2u)I41(f77.hwCrc);
    if(hs&32u)I41(f77.finalFault);
    if(c || (hs&0x22u) || err)return 0;
    return 1;
}
static int readHD77(void){
    unsigned char id[4];
    /* 500 kbit/s, about 8.2 ms per data field. Stop between fields
       for normal service. Do not enter the write state on any path. */
    unsigned start=now();ism77.limit=start+16400;
    /* A fixed scan period can repeatedly miss the same ID at 300 rpm.
       Predict only when to yield early. This is never a substitute for
       validating the next ID, so interleave and speed drift are safe. */
    static unsigned generation,expected,known;
    if(generation!=disk46.generation){generation=disk46.generation;known=0;}
    unsigned span=4900u+((start>>3)&511u);
    if((batch81.have&batch81.target) && start-batch81.start>=235000u){
        I41(f77.cut81);return finish81();
    }
    if(known){
        int left=(int)(expected-start);
        if(left<0){expected+=200000u;left=(int)(expected-start);}
        if(left>4500 && left<9400)span=(unsigned)left-4100u;
    }
    scanEnd79=start+span;
    for(unsigned i=0;i<64 && (int)(now()-scanEnd79)<0;i++){
        int rc=field77(254,id,4);
        if(rc<0)return -1;
        if(!rc)continue;
        I41(fd.headers);
        W41(fd.track,id[0]);W41(fd.side,id[1]);W41(fd.sector,id[2]);
        if(id[0]!=goal49.track||id[1]!=goal49.side||id[3]!=2||
           !id[2]||id[2]>18)continue;
        unsigned delta=(goal49.sector+19u-id[2])%18u;
        expected=idEnd79+(delta?delta*200000u/18u:200000u)-144u;
        known=1;
        unsigned bit=1u<<(id[2]-1u);
        if(!(bit&batch81.want) || (bit&batch81.have))continue;
        I41(fd.attempts);
        rc=field77(251,field46.plain+12,512);
        if(rc<0)return -1;
        if(!rc)break;
        I41(f77.mfmRead);
        if(batch81.want==batch81.target){
            W41(fd.signature,sig46(field46.plain+12));W41(fd.crc,crc46(field46.plain+12));
            W41(fd.format,0x4d);return 1;
        }
        unsigned k=batch81.base+id[2]-1u;
        if(k>=2880 || tracks50.valid[k])return -1;
        __builtin_memcpy(tracks50.data[k],field46.plain+12,512);
        batch81.have|=bit;
        if(batch81.have==batch81.want)return finish81();
        return 0;
    }
    return swout77(6,24)?0:-1;
}
