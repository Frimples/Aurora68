/* MPL-2.0. CR28. Native mono steps and antialiased HDMI edge, no guest writes. */
#ifndef CR27_GLASS_H
#define CR27_GLASS_H
#include <stdint.h>
static inline unsigned inset27(unsigned y,unsigned h){
 static const unsigned char edge[]={5,3,2,1,1};
 if(h<20 || y>=h)return 0;
 unsigned d=y<h-1-y?y:h-1-y;
 return d<sizeof(edge)?edge[d]:0;
}
static inline unsigned mask27(unsigned y,unsigned word){
 unsigned n=inset27(y,342);
 return word==0 ? ((0xffffu<<(16-n))&65535u) : (word==31 ? (1u<<n)-1u : 0);
}
/* Quarter circle, 10 px radius. Entries are the covered fraction of
   a pixel in 1/255 units, integrated on a 64x64 grid at build time. */
static const unsigned char aa28[10][10]={
 {0,0,0,0,0,8,92,173,225,251},
 {0,0,0,0,88,228,255,255,255,255},
 {0,0,3,150,255,255,255,255,255,255},
 {0,0,150,255,255,255,255,255,255,255},
 {0,88,255,255,255,255,255,255,255,255},
 {8,228,255,255,255,255,255,255,255,255},
 {92,255,255,255,255,255,255,255,255,255},
 {173,255,255,255,255,255,255,255,255,255},
 {225,255,255,255,255,255,255,255,255,255},
 {251,255,255,255,255,255,255,255,255,255},
};
static inline unsigned shade28(unsigned c,unsigned a){return (c*a+127)/255;}
static inline void blend28(unsigned char *p,unsigned b,unsigned a){
 if(a==255)return;
 /* The physical scanout is little endian even in a big-endian kernel.
    Byte addressing preserves X and works for RGB and BGR. */
 if(b==4){
  for(unsigned k=0;k<3;k++)p[k]=(unsigned char)shade28(p[k],a);
 }else{
  unsigned n=p[0]|(p[1]<<8);
  n=(shade28(n>>11,a)<<11)|(shade28((n>>5)&63,a)<<5)|shade28(n&31,a);
  p[0]=(unsigned char)n;p[1]=(unsigned char)(n>>8);
 }
}
/* Only touch the region just converted. Processing old bands again
   would progressively darken their edge on rotated displays. */
static inline void hdspan28(unsigned char *row,unsigned w,unsigned h,unsigned y,unsigned b,unsigned start,unsigned end){
 if(w<20 || h<20 || y>=h || (b!=2 && b!=4))return;
 unsigned dy=y<h-1-y?y:h-1-y;
 if(dy>=10)return;
 for(unsigned i=0;i<10;i++){
  unsigned a=aa28[dy][i],right=w-1-i;
  if(i>=start && i<end)blend28(row+i*b,b,a);
  if(right>=start && right<end)blend28(row+right*b,b,a);
 }
}
static inline void hdrow27(unsigned char *row,unsigned w,unsigned h,unsigned y,unsigned b){
 hdspan28(row,w,h,y,b,0,w);
}
/* 60.15 = 1203/20. Preserve the fractional counter cycles over time. */
static inline uint64_t step27(uint64_t hz,unsigned *carry){
 uint64_t n=hz*20+*carry;
 *carry=(unsigned)(n%1203u);return n/1203u;
}
#endif
