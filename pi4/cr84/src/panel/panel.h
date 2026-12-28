#include "d23.h"
/* SE reset overlay retained. Main video only; sound buffer starts beyond the last row. */
#define VIDEO 0x7fa700u
#define ALT26 (VIDEO-0x8000u)
#define VIA 0xefe1feu
static unsigned mute32;
/* Count successful PB7 transitions at the shared VIA port, including ADB. */
static unsigned armed53,lastPB53,mutes35;
static int allowed(unsigned a,int width,int read,unsigned v){
 if(width==2)return !(a&1) && ((a>=VIDEO && a<VIDEO+342*64));
 if(width==1 && !(a&1) && a>=0x7ffd00u && a<0x7fffe4u && (read || v<=255))return 1;
 if(width!=1 || a<VIA || (a-VIA)%512)return 0;
 switch((a-VIA)/512){
 case 0:return read || !(v&~176u);
 case 2:return read || v==48 || v==176;
 case 10:return read || v==44 || v==60;
 case 11:return read || v==12 || v==28;
 case 3:return read || v==64 || v==71; /* video and optionally volume */
 case 12:return read; /* PCR */
 case 13:return read || v==2; /* clear only CA1 */
 case 15:return read || v==64 || v==67; /* ORA without handshake */
 default:return 0;
 }
}
static int access_panel(unsigned a,int w,int r,unsigned *v){return allowed(a,w,r,*v) && io(a,w,r,v);}
static inline int screen(void){
 for(unsigned pass=0;pass<2;pass++)for(unsigned y=0;y<342;y++)for(unsigned x=0;x<32;x++){
  unsigned want=(y<6 || y>=336 || x==0 || x==31 || y%48<2)?65535:
      (x==15 || x==16 || (y>=165 && y<177))?0:((x/4+y/48)&1)?0xffff:0x8000;
  unsigned v=pass?0:want;
  if(!access_panel(VIDEO+64*y+2*x,2,pass,&v) || v!=want)return 0;
 }
 return 1;
}
static int get(unsigned r,unsigned *v){*v=0;return access_panel(VIA+512*r,1,1,v);}
static int set(unsigned r,unsigned v){
 if(!r)v|=mute32;
 if(!access_panel(VIA+512*r,1,0,&v))return 0;
 if(!r){
    unsigned bit=v&128;
    if(armed53 && bit && !lastPB53)DINC(mutes35);
    lastPB53=bit;
 }
 return 1;
}
static int begin_adb(void){
 unsigned v;
 return get(2,&v) && !v && get(11,&v) && !v && set(0,48) && set(2,48) && get(2,&v) && v==48 && set(11,12) && get(10,&v);
}
static unsigned stage;
static int shifted(unsigned *b){
 unsigned t=now(),f;
 do{
#ifdef CRT_WAIT56
  unsigned before=now();
#endif
  if(!get(13,&f))return 0;
#ifdef CRT_WAIT56
  if(!(f&2))low56(before);
#endif
  if(f&4)return get(0,b);
#ifdef CRT_WAIT56
  /* Only between completed VIA polls. Never touch an unconsumed byte. */
  if(!CRT_WAIT56())return 0;
#endif
 }while(now()-t<12000);
 return 0;
}
/* Drain timeout and autopoll packets, never attribute a collision to the requested device. */
static int talk(unsigned command,unsigned *out){
 unsigned b,x,packet=0;
 stage=0;
 if(!set(11,28)||!set(10,command)||!set(0,0)||!shifted(&b)||!set(11,12)||!get(10,&x))return -1;
 int discard=!(b&8);
 for(stage=1;stage<=9;stage++){
  DSET(dbus.phase,stage);
  if(!set(0,stage%2?16:32)||!shifted(&b)||!get(10,&x))return -1;
  if(stage==1 && !(b&8))discard=1;
  if(stage>=3 && !(b&8)){
   if(!set(0,48))return -1;
   if(discard || stage!=3)return 0;
   *out=packet;return 1;
  }
  packet=(packet<<8)|x;
 }
 return -1;
}
