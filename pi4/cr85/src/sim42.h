/* D23_SIM only. Virtual H4 controller, actual bt_init/tx/rx/poll. */
#include "rts43.h"
static struct bt_host mock42;
static unsigned ms42, op42, last42, first42, reset42, nv42, pos42, bad42;
static uint32_t tick42(void *ctx){(void)ctx;return ms42;}
static void baud42(void *ctx,uint32_t b){(void)ctx;(void)b;}
static void send42(void *ctx,const uint8_t *p,unsigned n){
    (void)ctx;
    if(n<4 || p[0]!=1 || (unsigned)p[3]+4!=n || op42){bad42=1;return;}
    op42=p[1]+256u*p[2];
    if (R41(pi)) {
        unsigned ctrl=control43(R41(pi),0xc301,op42);
        if (ctrl != ((op42==0xc03 || op42==0x1001) ? 0xb01u : 0xc301u)) bad42=1;
    }
    if(op42==0xc03){reset42=ms42;nv42=0;}
    if(op42==0x1001){
        if(!nv42++)first42=ms42;
        last42=ms42;
    }
    if(op42==0xfc4c || op42==0xfc4e){
        if(pos42+n-1>sizeof fw42){bad42=1;return;}
        for(unsigned i=1;i<n;i++)if(fw42[pos42++]!=p[i])bad42=1;
    }
}
static struct bt_io io42={.ms=tick42,.send=send42,.set_baud=baud42,.fw_baud=921600};
static int exercise42(unsigned mode){
    struct bt_host *h=&mock42;
    unsigned retries=R41(versionRetries),dropped=0;
    ms42=0xffffff00u; op42=nv42=pos42=bad42=0;
    bt_init(h,&io42,fw42,sizeof fw42);
    for(unsigned i=0;i<2100;i++){
        if(bad42)return 0;
        if(h->state==BT_FAILED)return (mode==2 || mode==4) && !pos42 &&
            R41(versionRetries)-retries==(mode==2) && nv42==(mode==2?2u:1u);
        if(h->state==BT_READY)return pos42==sizeof fw42 && h->fwrec==323 &&
            R41(versionRetries)-retries==(mode==1 || mode==5) && dropped==(mode==1 || mode==3 || mode==5);
        if(!op42){ms42+=10;bt_poll(h);continue;}
        unsigned op=op42;op42=0;
        uint8_t ev[32]={4,14,4,1,(uint8_t)op,(uint8_t)(op>>8),0};
        if(op==0x1001){
            if(nv42==1 && first42-reset42!=350)return 0;
            if(nv42>2 || (nv42==2 && last42-first42!=(pos42?3500u:1500u)))return 0;
            if((mode==2 || (mode==1 && !pos42 && nv42==1) || (mode==5 && pos42 && nv42==1))){
                dropped++;continue;
            }
            if(mode==3 && !pos42){
                ms42+=1000;bt_poll(h);ms42+=490;bt_poll(h);
                if(op42)return 0;
                dropped++;
            }
            if(mode!=4)ev[2]=12;
        }else if(op==0xc14){
            ev[2]=14;
            for(int k=0;k<9;k++)ev[k+7]="BCM4345C0"[k];
        }else if(op==0x1009)ev[2]=10;
        else if(op==0x1005)ev[2]=11;
        else if(op==0x2002)ev[2]=7;
        bt_rx(h,ev,3);bt_rx(h,ev+3,ev[2]);
    }
    return 0;
}
static int peer42(void){
    static int result;
    if(!result){
        result=-1;
        if (!R41(pi) || control43(0,0x301,0x1001)!=0x301 || control43(0,0xc301,0xc03)!=0xc301
            || control43(0,0x4b01,0xc03)!=0x4b01) return 0;
        for(unsigned m=0;m<6;m++){
            if(!exercise42(m)){
                kprintf("SIM HCI42 FAIL case=%u state=%u pos=%u n=%u time=%u op=%x bad=%u rec=%u\n",
                    m,mock42.state,pos42,nv42,ms42,mock42.pending_op,bad42,mock42.fwrec);
                return 0;
            }
        }

        kprintf("SIM RTS43 PASS manual b01 reset/version, c301 for patch, legacy controls unchanged\n");
        kprintf("SIM HCI42 PASS 323 records, nominal/drop/silent/late/short/post-patch, retries=%u\n",R41(versionRetries));
        result=1;
    }
    return result>0;
}
