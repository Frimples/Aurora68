/* MPL-2.0. CR70. Pi 4 single bus owner only. Keep discovery, messages,
 * command and status in PIO. A job owns the controller across service slices.
 * Transfer exactly the entire data phase with one DMA start, never restart
 * DMA mid-block and never repeat a failed write. */
static int start66(unsigned out){
    unsigned z=0,mr=2;
    if(!wr45(3,!out) || !io(NCR44+0x21u,1,0,&mr) || !wr45(1,out))return 0;
    I41(scanWrites);
    if(!io(NCR44+(out?0x51u:0x71u),1,0,&z))return 0;
    I41(scanWrites);
    return 1;
}
static int stop66(void){
    unsigned irq=0;
    if(!wr45(2,0) || !wr45(1,0) || !io(NCR44+0x70u,1,1,&irq))return 0;
    I41(scanReads);return 1;
}
#ifdef TEST49
static int byte66(unsigned out,unsigned *v){
    return io(out?0x5ff201u:0x5ff260u,1,!out,v);
}
#else
/* SE BBU gates /DTACK and /DACK on DRQ. Only issue the fixed data ports.
 * Keep GPIO strobe widths and BUSY-high proof. This is not a VIA cycle.
 * Each completed cycle checks /BERR via the CPLD status before proceeding. */
static inline int byte66(unsigned out,unsigned *v){
    unsigned why=D_POST,pins;
    const unsigned a=out?0x5ff201u:0x5ff260u;
    DSET(dbus.active,a|(out?0x02000000u:0x03000000u));
    if(d_pins()!=32)goto bad;
    crt_direction60(1,1);
    if(gpio_read(0)!=GPFSEL0_OUTPUT)why=D_DIR;
    else if(d_pins()!=32)why=D_ADDRESS;
    else{
        if(out)drive_reg(REG_DATA,(*v&255u)*257u);
        drive_reg(REG_ADDR_LO,a&65535u);
        if(d_pins()!=33)why=D_ADDRESS;
        else{drive_reg(REG_ADDR_HI,out?0x15fu:0x35fu);why=0;}
    }
    crt_direction60(0,1);
    if(why)goto bad;
    pins=gpio_read(13);
    if(pins&1){
        unsigned start=now();
        do{
            if(now()-start>=300000u){why=D_BUSY;goto bad;}
            pins=gpio_read(13);
        }while(pins&1);
    }
    if(!(pins&32) || !status_guard(0,1)){why=D_POST;goto bad;}
    if(!out){
        gpio_write(7,REG_DATA<<2);
        CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);
        CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);
        unsigned x=gpio_read(13),y=gpio_read(13),z=gpio_read(13);
        gpio_write(10,64);gpio_write(10,12);
        if(((x^y)|(x^z))&0xff0000u){why=D_UNSTABLE;goto bad;}
        if((x&33)!=32 || (y&33)!=32 || (z&33)!=32){why=D_DATA;goto bad;}
        *v=(x>>16)&255u;stats.completed++;
    }else stats.stores++;
    wire41(a,!out);DSET(dbus.last,a|(out?0x02000000u:0x03000000u));
    DSET(dbus.active,0);return 1;
bad:
    d_fail(why);stop_link();return 0;
}
#endif
#if defined(PD_STREAM67) && !defined(TEST49)
#include "stream67.h"
#endif
/* No fixed polling interval. Wait for the first DRQ and for boundary DRQs
 * before potentially slow sectors. Between them, let the BBU do the wait. */
static unsigned pump66(unsigned t){
    const unsigned out=scan45.stage61==2,limit=scan45.span50*512u;
    unsigned b=0,s=0;
    if(!R41(pi)||!R41(st.managed)||!scan45.job||row26||!se07_ready ||
        !DGET(dbus.ready)||DGET(dbus.fault))return WIRE45;
    if(scan45.dma66==1){
        if(!rd45(5,&b))return WIRE45;
        if((b&0x34u) || !(b&8u)){W41(bsr66,b);return PROTOCOL45;}
        
#ifdef TRACE70
    drq70(b&64);
#endif
        if(!(b&64)){I41(wait66);return 0;}
        scan45.dma66=2;
    }
    if(scan45.dma66==2){
#ifndef TEST49
        if(!running() || !status_guard(0,1)){d_fail(D_POST);stop_link();return WIRE45;}
#endif
        do{
            unsigned i=scan45.n;
            if(i>=limit || i>=sizeof scan45.data)return PROTOCOL45;
#if defined(PD_STREAM67) && !defined(TEST49)
            if(R41(stream67)){
                unsigned count=512u-(i&511u);
                /* Amortize tag, address and direction changes. Still yield
                 * with the bus disarmed, never span a sector or skip DRQ. */
                unsigned window=fast72()?96u:64u;
                if(count>window)count=window;
                if(count>limit-i || count>sizeof scan45.data-i)return PROTOCOL45;
                unsigned stamp75=(!out && fast72() && count>=64 && scan45.id<7)?now():0;
                if(!burst67(out,i,count))return WIRE45;
                if(stamp75){
                    unsigned max75=29u*count/(now()-stamp75+1u);
                    if(max75<1)max75=1;
                    if(max75>36)max75=36;
                    if(!budget75[scan45.id] || max75<budget75[scan45.id])budget75[scan45.id]=max75;
                }
                scan45.n+=count;W41(bytes66[out],R41(bytes66[out])+count);
                if((scan45.n&511u)==0)scan45.dma66=scan45.n==limit?3:1;
                // Release the wire owner after each bounded window.
                scan45.since=now();return 0;
            }
#endif
            unsigned v=out?payload61(i>>9)[i&511]:0;
            if(!byte66(out,&v))return WIRE45;
            if(!out)scan45.data[i]=v;
            scan45.n++;I41(bytes66[out]);
            if((scan45.n&511u)==0){
                scan45.dma66=scan45.n==limit?3:1;break;
            }
        }while(now()-t<96u);
        scan45.since=now();return 0;
    }
    /* On the original 5380 there is no last-byte-sent bit. For a send,
     * wait for the next DRQ with REQ released or a switch to status.
     * A receive read the final input latch via DACK. Never clock padding. */
    if(!rd45(5,&b) || !rd45(4,&s))return WIRE45;
    if((s&0xc2)!=64 || (b&0x24u)){W41(bsr66,b);return PROTOCOL45;}
    if((s&32) && ((s>>2)&7)!=3){
        if(!out || (s&28)){W41(bsr66,b);return PROTOCOL45;}
        I41(wait66);return 0;
    }
    if(out && !(s&32) && !(b&64)){I41(wait66);return 0;}
    if(!stop66())return WIRE45;
    I41(jobs66[out]);scan45.dma66=0;scan45.since=now();
    return 0;
}

