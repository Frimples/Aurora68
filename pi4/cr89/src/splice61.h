/* MPL-2.0. Pi 4, one external GCR field. Header stays on disk.
 * Preserve tags, prepare the entire field before the next address mark.
 * A write is never retried after the gate opens. */
static struct { unsigned char bytes[717],tag[12]; } splice61;
static void encode82(unsigned char *p,unsigned sector,const unsigned char *src,unsigned char *tag){
    unsigned char code[64];
    for(unsigned j=0;j<256;j++)if(field46.lut[j]<64)code[field46.lut[j]]=j;
    const unsigned char sync[]={255,63,207,243,252,255,213,170,173};
    __builtin_memcpy(p,sync,sizeof sync);p+=sizeof sync;
    *p++=code[sector];
    __builtin_memcpy(tag,field46.plain,12);
    __builtin_memcpy(field46.plain+12,src,512);
    unsigned a=0,b=0,c=0;
    for(unsigned j=0;j<524;){
        unsigned x=field46.plain[j++],y=field46.plain[j++],z=0,third=j<524;
        c=((c<<1)|(c>>7))&255;
        a+=x+(c&1);x^=c;
        b+=y+(a>>8);a&=255;y^=a;
        if(third){
            z=field46.plain[j++];c=(c+z+(b>>8))&255;z^=b&255;
        }
        b&=255;
        *p++=code[((x>>6)<<4)|((y>>6)<<2)|(z>>6)];
        *p++=code[x&63];*p++=code[y&63];if(third)*p++=code[z&63];
    }
    *p++=code[((a>>6)<<4)|((b>>6)<<2)|(c>>6)];
    *p++=code[a&63];*p++=code[b&63];*p++=code[c&63];
    *p++=222;*p++=170;*p++=255;*p++=255;
}
static void prepare61(void){
    encode82(splice61.bytes,goal49.sector,d41.sc.data,splice61.tag);
}
#ifndef IWM_FAST61
static int port61(unsigned n,int write,unsigned *v){return io(IWM44+512*n,1,!write,v);}
#endif
/* No console or shared counter updates between a ready poll and a byte.
   Distinguish D6 loss from a stalled D7, including during the tail drain. */
static struct {unsigned index,status,wait,peak,polls,timeout;} fd62;
static inline unsigned write_clock62(void){
#ifdef D23_SIM
    return gateTick62;
#else
    return now();
#endif
}
static unsigned emitField82(const unsigned char *bytes){
    fd62=(__typeof__(fd62)){0};
    unsigned v=0,rc=1;
    if(!disk46.motor || !disk46.enabled || !goal49.managed || goal49.detect ||
       !(R41(mask61)&128) || R41(protect61) || !R41(op61) || R41(st.job)!=8 ||
       R41(st.jobGen)!=R41(st.epoch) || R41(fdStop)==disk46.generation)return 13;
    if(!port61(13,0,&v))return 4;
    v=bytes[0];
    if(!port61(15,1,&v)){rc=4;goto close;}
    unsigned begin=write_clock62(),peak=0,polls=0;
    for(unsigned j=1;;j++){
        for(;;){
            if(!port61(12,0,&v)){rc=4;goto close;}
            polls++;
            if((v&192)==192)break;
            unsigned elapsed=write_clock62()-begin;
            if(!(v&64) || elapsed>=48u){
                fd62.peak=peak;fd62.polls=polls;
                fd62.index=j;fd62.status=v;fd62.wait=elapsed;
                fd62.timeout=(v&64)!=0;
                if(!fd62.timeout)I41(under61);
                rc=fd62.timeout?16:14;goto close;
            }
        }
        /* The final ready event means the trailing pad has entered
           the shifter. Both bytes of the epilogue have gone out now. */
        if(j==sizeof splice61.bytes)break;
        v=bytes[j];
        if(!port61(13,1,&v)){rc=4;goto close;}
        unsigned t=write_clock62(),gap=t-begin;
        if(gap>peak)peak=gap;
        begin=t;
    }
    fd62.peak=peak;fd62.polls=polls;
close:
    /* Always release Q7 first, even on a short write. A disconnected bus
       is parked by the wire layer. Never resume a partially written field. */
    if(!se07_ready || DGET(dbus.fault) || !port61(14,0,&v) || !port61(12,0,&v))return 4;
    return rc;
}
