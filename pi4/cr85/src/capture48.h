/* MPL-2.0. Called only by the Pi 4 SE-07 owner during a bounded external
 * floppy window. Q6/Q7 or explicitly gated ISM read sequencing.
 * GPIO register strobes match the existing drive_reg/reg_read_guard burst.
 * The SE bus clock and the CPLD's PIO handshake are unchanged. */
static unsigned completed48;
static inline void settle48(void){
    /* Account for time already spent checking the latched byte. Allow
       at least two complete microseconds after BUSY before the next read. */
    while(now()-completed48<=2u){}
}
#define IWM_FAST61 1
static inline int clock62(unsigned stream){
    (void)stream;
#ifdef CRT_FAST_CLOCK
    if(stream)return (cm(0x74)&0xffffff)==0x5000 && (cm(0x70)&0x7ff)==0x95;
#endif
    return running();
}
static inline int port62(unsigned port,int write,unsigned *byte,unsigned stream){
    /* CR82. The exclusive ISM caller has already verified SWIM mode.
       No phase, select, media write, or write-mode command is legal. */
    if(stream==2){
        if(!R41(f77.hd) || (write ? !((port==6 && (*byte==24 || *byte==1)) ||
           (port==7 && (*byte==1 || *byte==8))) : port!=10))return 0;
    }else if((write && port!=13 && port!=15) || (!write && (port<12 || port>14) && !(stream && R41(f77.hd) && (port==8 || port==9 || port==15))))return 0;
    const unsigned addr=IWM44+port*512u;
    unsigned op=addr|(write?0x02000000u:0x03000000u);
    unsigned why=D_CLOCK;
    if(!R41(pi)||!se07_ready||row26||DGET(dbus.fault)||!DGET(dbus.ready))return 0;
    DSET(dbus.active,op);
    /* Each call verifies the clock and direction. The previous transfer's
       final status is reusable only inside this uninterrupted window. */
    if(!clock62(stream))goto bad;
    if(!input_ok() || d_pins()!=32){why=D_POST;goto bad;}
    crt_direction60(1,stream);
    if(gpio_read(0)!=GPFSEL0_OUTPUT)why=D_DIR;
    else if(d_pins()!=32)why=D_ADDRESS;
    else{
        if(write)drive_reg(REG_DATA,(*byte&255u)*257u);
        drive_reg(REG_ADDR_LO,addr&65535u);
        if(d_pins()!=33)why=D_ADDRESS;
        else if(!clock62(stream))why=D_CLOCK;
        else{
            drive_reg(REG_ADDR_HI,(write?0x100u:0x300u)|(addr>>16));
            why=0;
        }
    }
    crt_direction60(0,stream);
    if(why)goto bad;
    unsigned start=now();
    /* BUSY has already been observed high at ADDR_LO. Only the
       Q7 write stream can skip the VIA guard. Still wait for completion
       on every transfer, before touching the data latch. */
    if(!stream)delay(3);
    unsigned pins;
    while((pins=gpio_read(13))&1){
        if(now()-start>=300000u){DSET(dbus.pins,64u|(pins&33));why=D_BUSY;goto bad;}
    }
    if(!(pins&32) || !input_ok()){why=D_DATA;goto bad;}
    completed48=now();
    if(write){
        if(!status_guard(0,1) || !running()){why=D_POST;goto bad;}
        stats.stores++;wire41(addr,0);DSET(dbus.last,op);DSET(dbus.active,0);return 1;
    }
    /* Three independent samples of the same latched LDS byte. There is
       only one Mac bus access, even when D7 is low. */
    gpio_write(7,REG_DATA<<2);
    CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);
    CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);CRT_PUT(7,64);
    unsigned a=(gpio_read(13)>>8)&255u;
    unsigned b=(gpio_read(13)>>8)&255u;
    unsigned c=(gpio_read(13)>>8)&255u;
    gpio_write(10,64);gpio_write(10,12);
    if(a!=b || a!=c){why=D_UNSTABLE;goto bad;}
    if(!status_guard(0,1)){why=D_POST;goto bad;}
    if(!running()){why=D_CLOCK;goto bad;}
    *byte=a;stats.completed++;
    wire41(addr,1);DSET(dbus.last,addr|0x03000000u);DSET(dbus.active,0);
    return 1;
bad:
    d_fail(why);stop_link();return 0;
}
static inline int port61(unsigned n,int w,unsigned *v){return port62(n,w,v,1);}
static inline int capture48(unsigned *byte){return port62(12,0,byte,0);}
static inline int begin48(void){
    if(!R41(pi)||!se07_ready||row26||DGET(dbus.fault)||!DGET(dbus.ready))return 0;
    if(running() && status_guard(0,1))return 1;
    d_fail(D_CLOCK);stop_link();return 0;
}
