/* QEMU-only target. Decode the address and byte lanes, not the request.
 * Empty upper connector, lower drive with no disk, external with media. */
#if defined(D23_SIM) || defined(TEST49)
#include "model49.h"
#endif
#include "mock45.h"
#include "vector46.h"
static unsigned wait62,stall62,drain62;
#ifdef D23_SIM
/* QEMU host scheduling is unrelated to the virtual IWM byte clock.
   One switch access = 4 us on the model, one byte = 16 us. */
static unsigned gateTick62,gateNext62;
#endif
static unsigned ejPulses78,ejStuck78;
static unsigned motorMock,modeMock,vectorPos;
static unsigned lines44,invalid44,reads44[2];
static int target44(unsigned a,unsigned width,int read,unsigned *v){
    if(width==1 && a>=0x5ff000 && a<=0x5ff260){
        if(!ncr45(a,read,v))goto bad;
        if(read)reads44[1]++;
        return 1;
    }
    if(width==1 && !read && a==0xdfffff && *v==23 && (lines44&0xd0)==64){
        lines44|=128;modeMock=*v;return 1;
    }
#if defined(D23_SIM) || defined(TEST49)
    if(width==1 && R41(st.managed) && (lines44&63)==52 && motorMock){
        if(!read && a==0xdfffff && (lines44&192)==64 && !lock61){
#ifdef D23_SIM
            gateTick62=0;gateNext62=1;
#endif
            wait62=drain62=0;gatePos61=0;gateOn61=1;lines44|=128;gateBytes61[gatePos61++]=*v;return 1;
        }
        if(gateOn61){
            if(read && a==0xdff9ff){
                lines44&=~64u;
#ifdef D23_SIM
                gateTick62+=4;
                if(gateTick62>=gateNext62+16){*v=191;return 1;}
                wait62=gateTick62<gateNext62;
#endif
                if(wait62 || (stall62 && gatePos61==80)){
                    if(wait62)wait62--;
                    *v=127;return 1;
                }
                if(gatePos61==717)drain62=1;
                *v=(short61 && gatePos61==80)?191:255;return 1;
            }
            if(!read && a==0xdffbff && !(lines44&64) && gatePos61<717 && !wait62){
#ifdef D23_SIM
                gateTick62+=4;
                if(gateTick62<gateNext62 || gateTick62>=gateNext62+16)goto bad;
                gateNext62+=16;
#else
                wait62=1+(gatePos61%3);
#endif
                gateBytes61[gatePos61++]=*v;lines44|=64;return 1;
            }
            if(read && a==0xdffdff){
                if(drain62 && gatePos61==717 && gateBlock61<1600 && gateBytes61[6]==213 &&
                   gateBytes61[7]==170 && gateBytes61[8]==173 &&
                   gateBytes61[713]==222 && gateBytes61[714]==170){
                    __builtin_memcpy(simFd61[gateBlock61],gateBytes61+10,703);
                    simPresent61[gateBlock61]=1;
                }
                gateOn61=0;lines44&=~128u;*v=0;return 1;
            }
            goto bad;
        }
    }
#endif
    if(width!=1 || !read)goto bad;
    if(a>=0xdfe1ffu && a<=0xdfffffu && !((a-0xdfe1ffu)&511)){
        unsigned n=(a-0xdfe1ffu)>>9;
        if(n==15)goto bad;
        #if defined(D23_SIM) || defined(TEST49)
        if(n==6 && (lines44&255)==63 && !(pa&32) && R41(st.managed)){
            if(motorMock || gateOn61)goto bad;
            ejPulses78++;
            if(!ejStuck78)mockDisk49=0;
        }
#endif
        unsigned mask=1u<<(n/2);
        lines44=(lines44&~mask)|((n&1)?mask:0);
        unsigned slot=(lines44&32)?2:!!(pa&16);
        unsigned field=(lines44&7)|((pa&32)?8:0);
        unsigned high=!slot || (field==14 && !motorMock) || field==6 || (field==8 && slot==1);
#if defined(D23_SIM) || defined(TEST49)
        if(R41(st.managed) && slot==2){
            if(field==9)high=!lock61;
            if(field==10)high=mockTrack49!=0;
            if(field==8)high=!mockDisk49;
            if(field==1)high=1;
            if(n==7){
                if(!(lines44&16) || (lines44&128))goto bad;
                if(field==0||field==4)mockDir49=field==4;
                else if(field==1){
                    if(mockDir49 && mockTrack49)mockTrack49--;
                    else if(!mockDir49 && mockTrack49<79)mockTrack49++;
                    else goto bad;
                }else if(field==2||field==6)motorMock=field==2;
                else if(field!=7 || motorMock || (lines44&192))goto bad;
            }
            if(n==12 && (lines44&255)==52 && motorMock){
                *v=stream49(!!(pa&32));reads44[0]++;return 1;
            }
        }else
#endif
        if(n==7){
            if(slot!=2 || !(lines44&16) || (field!=2 && field!=6))goto bad;
            motorMock=field==2;
        }
        *v=(n&1)?255:((lines44&64)?((high?128:0)|(lines44&16?32:0)|modeMock):255);
        if(n==12 && (lines44&0xff)==52 && field==4 && motorMock){
#ifdef D23_SIM
            /* Entry to data mode consumes no payload. Thereafter D7
               stays clear on alternating polls. Host timing tests also
               model loss for delayed reads using an independent clock. */
            static unsigned sub48;
            if(vectorPos && (++sub48&1u)){*v=0;reads44[0]++;return 1;}
#endif
            *v=vectorPos ? vector46[(vectorPos-1)%sizeof vector46] : 255;vectorPos++;
        }
        reads44[0]++;
        return 1;
    }
bad:invalid44++;return 0;
}

