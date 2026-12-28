/* MPL-2.0. CR70, Pi 4 managed physical SCSI only.
 * GPIO1 is the SE-10 completion toggle, only while the stream owns the bus.
 * First completion high, alternate thereafter. Never infer acceptance from
 * BUSY low alone. Never retry an ambiguous beat or fall back mid-command. */
static inline int beat67(unsigned expected,unsigned *sample){
    unsigned start=0;
    for(unsigned polls=0;;polls++){
        unsigned v=gpio_read(13);
        if(!(v&32))return 0;
        if((v&3)==expected){*sample=v;return 1;}
        if(polls==8)start=now();
        if(polls>8 && !(polls&15) && now()-start>=300000u)return 0;
    }
}
static int burst67(unsigned out,unsigned pos,unsigned count){
    unsigned a=out?0x5ff201u:0x5ff260u,why=D_POST;
    unsigned active=a|(out?0x02000000u:0x03000000u);
    const unsigned char *src=out?payload61(pos>>9)+(pos&511u):0;
    unsigned char *dst=scan45.data+pos;
    unsigned begin=now(),j=0;
    DSET(dbus.active,active);
    unsigned fast=fast72(),stage73=fast && R41(stream73),held=stage73 && !out;
    if(!count || count>(fast?96u:64u) || count>512u-(pos&511u) || d_pins()!=32)goto fail;
    crt_direction60(1,1);
    if(gpio_read(0)!=GPFSEL0_OUTPUT){why=D_DIR;goto fail;}
    if(out)drive_reg(REG_DATA,src[0]*257u);
    drive_reg(REG_ADDR_LO,a&65535u);
    if(d_pins()!=33){why=D_ADDRESS;goto fail;}
    drive_reg(REG_ADDR_HI,out?0xb15fu:held?0xb75fu:0xb35fu);
    if(!out){
        crt_direction60(0,1);
        if(!input_ok()){why=D_DIR;goto fail;}
        if(held)gpio_write(7,64);
        else if(count>1)gpio_write(7,4);
    }
    for(;j<count;j++){
        if(out && j){
            if(!fast)drive_reg(REG_DATA,src[j]*257u);
            else{
                /* GPIO Device-nGnRE: same bank, ordered stores followed
                 * by a mandatory level read. No FSEL or address change.
                 * Hold DATA for the full original WR high and low times. */
                if(!stage73)CRT_PUT(7,(unsigned)src[j]*0x10100u);
                CRT_PUT(7,128);CRT_PUT(7,128);CRT_PUT(7,128);
                CRT_PUT(10,128);CRT_PUT(10,128);CRT_PUT(10,0xffff0c);
            }
        }
        unsigned ack=(j&1)?0u:2u;
        // Stage data on Pi pins only. Never clock WR before completion.
        if(stage73 && out && j+1<count)CRT_PUT(7,(unsigned)src[j+1]*0x10100u);
        unsigned sample;
        if(!beat67(ack,&sample)){if(held)gpio_write(10,64);why=D_BUSY;goto fail;}
        if(held){
            unsigned confirm=gpio_read(13);
            if((sample^confirm)&0xff0023u){gpio_write(10,64);why=D_UNSTABLE;goto fail;}
            dst[j]=(sample>>16)&255;
            if(j+1==count)gpio_write(10,64);
            else if(j&1){CRT_PUT(10,4);}
            else {CRT_PUT(7,4);}
            continue;
        }
        if(!out){
            // Last read uses plain DATA. Only an alias release asks for more.
            if(j+1==count)gpio_write(10,12);
            CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);
            if(!fast){CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);}
            unsigned x=gpio_read(13),y=gpio_read(13),z=fast?y:gpio_read(13);
            unsigned mismatch=((x^y)|(x^z))&0xff0023u;
            if(mismatch || (x&35)!=(32|ack)){
                // Keep select stable through RD release. An interior read may
                // have prefetched one in-range byte. Abort the entire job.
                gpio_write(10,64);
                why=D_UNSTABLE;goto fail;
            }
            if(fast && j+1<count){CRT_PUT(10,64);}
            else gpio_write(10,64);
            dst[j]=(x>>16)&255;
        }
    }
    if(held)gpio_write(10,12);
    if(!out)crt_direction60(1,1);
    drive_reg(REG_STATUS,2);
    crt_direction60(0,1);
    if(!status_guard(0,1))goto fail;
    unsigned elapsed=now()-begin;
    if(elapsed>R41(peak67))W41(peak67,elapsed);
    W41(us67[out],R41(us67[out])+elapsed);I41(bursts67[out]);
#ifdef TRACE70
    burstTime70(scan45.stage61,count,elapsed,pos+count==512u*scan45.span50);
#endif

    if(out)stats.stores+=count;else stats.completed+=count;
    if(!R41(quiet)){W41(ncr[out],R41(ncr[out])+count);W41(last[1],a);}
    DSET(dbus.last,active);DSET(dbus.active,0);
    return 1;
fail:
    W41(fault67,pos+j);I41(errors67);
    d_fail(why);
    gpio_write(10,0xffffcc);
    crt_direction60(0,1);
    // No other DATA writes. Park resets the bus and discards the stream.
    stop_link();return 0;
}

