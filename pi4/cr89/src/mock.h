/* QEMU only. Device model at the I/O boundary of the real SE07 scheduler.
 * Never link this file into a hardware image. */
static unsigned untilA,shiftA;
static unsigned mode,started,test_start,acted,cmd,ddr,acr,orb,phase;
static unsigned short mockram[2][10944];
static unsigned char ram32[370];
static unsigned gatecount32,speakerwrites32,clash32;
static unsigned stores,pa,da,cleared26,visible_writes,flips26,late26;
static unsigned mockframe(void){return (unsigned)(((uint64_t)LE32(stmr[1])*1203u)/20000000u);}
static unsigned now(void){return LE32(stmr[1]);}
static void report(const char *msg,unsigned value){kprintf("[D23TEST] %s %u\n",msg,value);}
static void setup_mock(void){
 extern const char *psmac_option(const char *);
 const char *o=psmac_option("mac.d23test");unsigned v=o?(unsigned)*o:0;
 if(v=='b' && o[1]=='a')v='x';
 if(v=='s' && o[1]=='v')v='v';
 if(v=='t' && o[1]=='i')v='i';
 const char *trial=psmac_option("mac.shift71");shiftA=trial && *trial==49;
 report("mode",v);DSET(mode,v);
}
static void media_mock49(void);
static void sim_poll(void){
 media_mock49();
 if(!DGET(started)){DSET(test_start,now());DSET(started,1);}
}
static int window(unsigned us){
 return DGET(started) && (unsigned)(now()-DGET(test_start)-18000000u)<us;
}
void sim_service(void){
 if(DGET(mode)=='v' && window(3000000u)){
    while(window(3000000u))__asm__ volatile("yield");
 }
}
void sim_guest(uint64_t *ins,unsigned *ticks){
 static uint64_t prior;static unsigned last;
 if((DGET(mode)=='c' || DGET(mode)=='i') && window(4600000u)){
    if(DGET(mode)=='c')*ins=prior;
    *ticks=last;
 }else{prior=*ins;last=*ticks;}
}
#include "mock44.h"
static void media_mock49(void){
    extern volatile unsigned char sim39[];
    unsigned v=__atomic_load_n(&sim39[15],__ATOMIC_ACQUIRE);
    if(v==7)mockDisk49=0;
    if(v==8)mockDisk49=1;
}
/* Independent of the driver: decode the address actually on the pins.
 * Fail the test on stale aliases instead of returning floating data. */
static unsigned nativeRam52,crtNative52,jackNative52,readNative52;
static int mock_target(unsigned a,unsigned width,int read,unsigned *value,int redraw){
 (void)redraw;
 if((a>>20)==4 || (a>>20)==5)nativeRam52=1;
 if(a>=0x400000 && a<0x440000 && width==2 && read){
    /* 131070 words of value 1, with a real BE checksum header. */
    *value=a==0x400002u?0xfffe:1;
    if(mode=='z' && a==0x400800u)*value=2;
    return 1;
 }
 if(a<0x400000u){
    if(!nativeRam52)return 0;
    if(width==2)crtNative52++;
    else if(read)readNative52++;
    else jackNative52++;
    a+=0x400000u;
 }else if(a>=0x600000u && a<0x800000u && nativeRam52)return 0;
 if((a>=0xc00000 && a<0xe00000)||(a>=0x580000 && a<0x600000))
    return target44(a,width,read,value);
 if(width==2){
   unsigned bank=a<0x7fa700u;
   if(bank)a+=0x8000u;
   if(a<0x7fa700u || a>=0x7ffc80u || (a&1))return 0;
   if(bank || (da && !pa))return 0;
   if(!read && stores>=10944)visible_writes++;
   unsigned i=(a-0x7fa700u)/2;
   if(read)*value=mockram[bank][i]^((mode=='x' && i==20)?1:0);
   else mockram[bank][i]=*value;
   return 1;
 }
 if(width==1 && read && a>=0x7ffd00u && a<0x7fffe4u && !(a&1)){
   *value=ram32[(a-0x7ffd00u)/2];return 1;
 }
 if(width==1 && !read && a>=0x7ffd00u && a<0x7fffe4u && !(a&1)){
   unsigned i=(a-0x7ffd00u)/2;
   unsigned h=(((uint64_t)now()*1203u)%20000000u)>=10000000u;
   if((i>=185)==h)clash32++;
   ram32[i]=*value;speakerwrites32++;return 1;
 }
 if(width!=1 || a<0xefe1fe || (a-0xefe1fe)%512)return 0;
 unsigned r=(a-0xefe1fe)/512;
 if(r==13 && mode=='b' && !acted && window(3000000u)){
   acted=1;while(window(3000000u))__asm__ volatile("yield");
 }
 if(read){
   switch(r){
   case 2:*value=ddr;break;
   case 11:*value=acr;break;
   case 3:*value=da;break;
   case 12:*value=0;break;
   case 15:*value=pa;break;
   case 13:if(shiftA && (int)(now()-untilA)<0){*value=mockframe()!=cleared26?2:0;break;} *value=mode=='t' && window(3000000u)?0:4|(mockframe()!=cleared26?2:0);break;
   case 0:*value=orb|((phase==3 || (phase==1 && (now()>>16)%5==0))?0:8);break;
   case 10:*value=phase==1?(cmd==44?0:0x81):255;break;
   default:return 0;
   }
 }else if(r==3)da=*value;
 else if(r==13 && *value==2)cleared26=mockframe();
 else if(r==15){
   if(da && ((*value^pa)&64)){flips26++;if(((uint64_t)now()*1203u)%20000000u>=1250*1203u)late26++;}
   pa=*value;
 }else if(r==2)ddr=*value;
 else if(r==11)acr=*value;
 else if(r==10)cmd=*value;
 else if(!r){if((ddr&128) && (orb&128) && !(*value&128))gatecount32++;
   if(shiftA && (*value&48)!=48)untilA=now()+((*value&48)?700:1300);
   orb=*value;if(!(orb&48))phase=0;else if((orb&48)!=48)phase++;}
 else return 0;
 return 1;
}

/* Model only the register contract. Verilog separately checks the bus waveforms. */
#include "panel/pins.h"
static unsigned probe55,primed55;
static unsigned held73,probe73,probe67,in67,out67,ack67;
static unsigned regdir[3],lev,lowword,wd,rddata,busy_count,regfault,regpolls;
static void delay(unsigned us){unsigned t=now();while(now()-t<=us){}}
static int se07_board(void){setup_mock();return 1;}
static int setup_gpclk(void){return 1;}
static int running(void){return 1;}
static void gpio_write(unsigned i,unsigned v){
 if(i<3){regdir[i]=v;return;}
 if(held73 && (lev&64) && (v&4) && (i==10||i==7) && (!!(lev&4)!=(i==7))){
    unsigned data=0;
    if(busy_count || regdir[0]!=GPFSEL0_INPUT || !mock_target(0x5ff260,1,1,&data,0))regfault=1;
    rddata=data<<8;busy_count=4;
 }
 if(i==10){
    unsigned pop=!held73 && in67 && (lev&64) && (v&64) && ((lev>>2)&3)==1;
    lev&=~v;
    if(pop){
        unsigned data=0;
        if(busy_count || regdir[0]!=GPFSEL0_INPUT || !mock_target(0x5ff260,1,1,&data,0))regfault=1;
        rddata=data<<8;busy_count=4;
    }
    return;
 }
 if(i!=7){regfault=1;return;}
 unsigned was=lev;lev|=v;
 if(!(v&128)||(was&128))return;
 unsigned val=(lev>>8)&65535u;
 switch((lev>>2)&3){
 case 3:
    held73=0;probe73=val==0x7302 && mode!='8' && mode!='9' && mode!='x';
    probe67=val==0x6702 && mode!='8' && mode!='9';
    in67=out67=ack67=0;probe55=(val==0x5502 && mode!='8');primed55=0;busy_count=0;if(!(val&2))nativeRam52=0;break;
 case 0:
    wd=val;
    if(out67){
        unsigned data=val&255;
        if(busy_count || regdir[0]!=GPFSEL0_OUTPUT || !mock_target(0x5ff201,1,0,&data,0))regfault=1;
        busy_count=4;break;
    }
    if(!busy_count)break;
    if(!primed55 || busy_count!=1 || (lowword&1) ||
       (lowword&32767)<0x2700 || (lowword&32767)>=0x7c80){regfault=1;break;}
    val=primed55;
    goto transfer55;
 case 1:held73=in67=out67=ack67=0;lowword=val;busy_count=1;break;
 case 2:
    held73=lowword==0xf260 && val==0xb75f && mode!='8' && mode!='9' && mode!='x';
    in67=held73 || (lowword==0xf260 && val==0xb35f && mode!='8' && mode!='9');
    out67=lowword==0xf201 && val==0xb15f && mode!='8' && mode!='9';
    primed55=(val==0xa43f || val==0xa47f)?val&255:0;
 transfer55: {
    unsigned a=lowword|((val&255)<<16);
    int rd=!!(val&512);
    unsigned w=val&256?1:2;
    unsigned x=w==1?wd&255:wd;
    if(!busy_count || !mock_target(a,w,rd,&x,0))regfault=1;
    rddata=w==1 && !(a&1)?x<<8:x;
    busy_count=4;
    if(!rd && w==2 && (++stores==10944 || stores==12000 || stores==20000)){
       report("word writes",stores);report("BUSY high polls",regpolls);
    }
    break;
 }
 }
}
static unsigned gpio_read(unsigned i){
 if(i<3)return regdir[i];
 unsigned x=32;
 if(busy_count){x|=1;if(busy_count>1){busy_count--;regpolls++;if(busy_count==1){busy_count=0;if((in67||out67)&&!regfault)ack67^=2;}}}
 x|=ack67;
 if(lev&64)x|=(((lev>>2)&3)==3?((probe73?0x1780u:(probe67||in67||out67)?0x17e0u:probe55?0x17c0u:0x17a0u)|regfault):rddata)<<8;
 return x;
}

void sim_stats26(void){
 kprintf("[SIM52] normal=%u video=%u writes=%u reads=%u\n",nativeRam52,crtNative52,jackNative52,readNative52);
 kprintf("SIM44 wire=%u,%u invalid=%u lines=%u\n",reads44[0],reads44[1],invalid44,lines44);
 kprintf("[SIM32] unmute=%u written=%u active_half_writes=%u ddr=%u da=%u pa=%u\n",gatecount32,speakerwrites32,clash32,ddr,da,pa);
 kprintf("[SIM27] flips=%u visible_writes=%u late=%u\n",flips26,visible_writes,late26);
}
