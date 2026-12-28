/* One LUN. Private per-slot bounce area avoids stale DMA between devices.
   Only the USB owner advances rings. Retire a failed endpoint until unplug. */
struct bot41 {struct ring r[2]; unsigned ep[2],failed;};
static struct bot41 disks41[MAX_SLOTS+1];
#ifdef D23_SIM
#include "usbimage41.h"
/* Sparse volatile USB backing for the emulator only. */
static unsigned char usbTest61[256][512];
static unsigned usbTag61[256],usbUsed61;
/* Simulate Transfer's unsupported whole and bounded flush, plus an
   8-byte descriptor with no cache page. Keep the range-capable fixture. */
static unsigned reject63;
static int simulated41(int in,volatile uint8_t *buf,unsigned len,unsigned done,unsigned total){
 static unsigned op,block,count; static uint8_t tag[4];
 if(!in){
    if(op==0x2a && total!=31){
        if(total!=count*512 || block>=81920 || count>81920-block || (len&511))return -1;
        for(unsigned j=0;j<len;j+=512){
            unsigned l=block+(done+j)/512,i=0;
            while(i<usbUsed61 && usbTag61[i]!=l)i++;
            if(i>=256)return -1;
            if(i==usbUsed61)usbTag61[usbUsed61++]=l;
            for(unsigned k=0;k<512;k++)usbTest61[i][k]=buf[j+k];
        }
        return len;
    }
    if(len!=31||buf[0]!='U'||buf[1]!='S'||buf[2]!='B'||buf[3]!='C')return -1;
    for(int i=0;i<4;i++)tag[i]=buf[4+i];
    op=buf[15];block=0;
    for(int i=17;i<=20;i++)block=(block<<8)|buf[i];
    count=(buf[22]<<8)|buf[23];
    reject63=(op==0x35 && !count);
#ifndef TEST_RANGE63
    if(op==0x35)reject63=1;
#endif
    return 31;
 }
 for(unsigned i=0;i<len;i++)buf[i]=0;
 if(total==13){
    buf[0]='U';buf[1]='S';buf[2]='B';buf[3]='S';
    for(int i=0;i<4;i++)buf[4+i]=tag[i];
    if(reject63)buf[12]=1;
 }else if(op==3 && len==18){
    buf[0]=0x70;buf[2]=5;buf[7]=10;buf[12]=0x24;
 }else if(op==0x1a && (len==7 || len==12)){
    /* CR64 recorded a failed recheck. Fail the simulator request if
       the kernel repeats it. The raw failure mechanism was not logged. */
    if(len==12)return -1;
    buf[0]=11;buf[3]=8;
 }else if(op==0x1a && len==4){
    buf[0]=3;
 }else if(op==0x12&&len==36){
    buf[1]=128;buf[4]=31;
    for(unsigned i=0;i<24;i++)buf[i+8]="CR41    QEMU USB DISK   "[i];
 }else if(op==0x25&&len==8){
    buf[1]=1;buf[2]=63;buf[3]=255;buf[6]=2;
 }else if(op==0x28&&block<81920&&count<=81920-block&&total==count*512){
    for(unsigned j=0;j<len;j+=512){
        unsigned l=block+(done+j)/512,i=0;
        while(i<usbUsed61 && usbTag61[i]!=l)i++;
        for(unsigned k=0;k<512;k++)buf[j+k]=i==usbUsed61?byte42(l*512+k):usbTest61[i][k];
    }
 }else return -1;
 return (int)len;
}
#endif
int bulk41(unsigned slot,int in,uint8_t *buf,unsigned len,unsigned ms){
 if(!slot||slot>MAX_SLOTS||!len||len>65536||!buf||(unsigned)in>1)return -1;
 struct bot41 *d=&disks41[slot];
 if(!d->ep[in]||d->failed||!devs[slot].used)return -1;
 uintptr_t a=pool+P_SLOTS+slot*SLOT39+0xa000;
 volatile uint8_t *b=(volatile uint8_t *)a;
 uint64_t deadline=now_ticks()+tick_hz()*(ms>2000?2000:ms)/1000;
 unsigned done=0;
 while(done<len){
    unsigned n=len-done;if(n>8192)n=8192;
    /* Slot bounce is 8 KiB aligned. Keep byte tails for CBW/CSW. */
    if(!in){
        unsigned j=0;
        for(;j+4<=n;j+=4){
            uint32_t word;__builtin_memcpy(&word,buf+done+j,4);
            *(volatile uint32_t *)(a+j)=word;
        }
        for(;j<n;j++)b[j]=buf[done+j];
    }
    uint32_t ptr=ring_put(&d->r[in],dma39(a),0,n,(1u<<10)|(1u<<5)|(in?4u:0u));
    ring_db(slot,d->ep[in]);
    struct evt e={0};
    int64_t left=(int64_t)(deadline-now_ticks());
#ifdef D23_SIM
    int cc=left>0 && simulated41(in,b,n,done,len)==(int)n?1:-1;
    e.p0=ptr;
#else
    int cc=left>0?wait_event(32,ptr,slot,d->ep[in],&e,1+(uint64_t)left*1000/tick_hz()):-1;
#endif
    unsigned rem=e.st&0xffffffu;
    if((cc!=1 && !(in&&cc==13))||e.p0!=ptr||e.p1||rem>n||(!in&&rem)){
        d->failed=1;W41(cc,cc<0?255:cc);return -1;
    }
    __asm__ volatile("dmb oshld":::"memory");
    if(in){
        unsigned j=0;
        for(;j+4<=n-rem;j+=4){
            uint32_t word=*(volatile uint32_t *)(a+j);
            __builtin_memcpy(buf+done+j,&word,4);
        }
        for(;j<n-rem;j++)buf[done+j]=b[j];
    }
    done+=n-rem;if(rem)return (int)done;
 }
 return (int)done;
}
static int parse41(const uint8_t *s,int n,int speed,unsigned ep[2]){
 if(n<32||s[0]!=9||s[1]!=2||(s[2]+256*s[3])!=n||s[4]!=1||!s[5]||speed==2||speed<1||speed>4)return 0;
 unsigned m=0;int found=0;
 ep[0]=ep[1]=0;
 for(int i=9;i<n;i+=s[i]){
    if(n-i<2||s[i]<2||s[i]>n-i)return 0;
    if(s[i+1]==4){
        if(s[i]<9)return 0;
        if(found&&s[i+3])break;
        if(found||s[i+3]||s[i+4]!=2||s[i+5]!=8||s[i+6]!=6||s[i+7]!=0x50)return 0;
        found=1;
    }else if(s[i+1]==5){
        if(!found||s[i]<7||(s[i+3]&3)!=2)return 0;
        unsigned a=s[i+2],dir=a>>7,p=s[i+4]+256u*s[i+5];
        if(!(a&15)||(a&112)||ep[dir]||(m&&m!=p))return 0;
        if(speed==4?p!=1024:speed==3?p!=512:(p!=8&&p!=16&&p!=32&&p!=64))return 0;
        m=p;ep[dir]=2*(a&15)+dir;
    }
 }
 return ep[0]&&ep[1]?(int)m:0;
}
static void setup41(int slot,uintptr_t area,const uint8_t *s,int n,unsigned vid,unsigned pid){
 struct dev *d=&devs[slot];struct bot41 *t=&disks41[slot];
 unsigned ep[2];
 int m=parse41(s,n,d->speed,ep);
 if(!m||R41(noattach))return;
 if(control(slot,0,9,s[5],0,0)<0){I41(errors);return;}
 ctx_clear(d->in,0x800);
 unsigned mx=ep[1]>ep[0]?ep[1]:ep[0];
 ictx(d,0)[1]=LE32(1u|(1u<<ep[0])|(1u<<ep[1]));
 ictx(d,1)[0]=LE32((mx<<27)|((unsigned)d->speed<<20)|d->route);
 ictx(d,1)[1]=LE32((unsigned)d->port<<16);
 if(d->tt_slot)ictx(d,1)[2]=LE32((unsigned)d->tt_slot|((unsigned)d->tt_port<<8));
 for(unsigned i=0;i<2;i++){
    ring_init(&t->r[i],area+0x6000+i*0x2000,NTRB_XFER);
    volatile uint32_t *e=ictx(d,1+ep[i]);
    e[1]=LE32(6u|((i?6u:2u)<<3)|((unsigned)m<<16));
    e[2]=LE32(t->r[i].phys|1u);e[4]=LE32(512u);
 }
 if(command(dma39((uintptr_t)d->in),0,(12u<<10)|((unsigned)slot<<24),0)!=1){I41(errors);return;}
 t->failed=0;
 if(attach41(slot,m,vid,pid)){t->ep[0]=ep[0];t->ep[1]=ep[1];I41(claimed);}
}
