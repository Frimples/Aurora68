/* Synthetic physical NCR5380 peer below the SE-07 register interface.
 * Host tests separately use the v0.23 NCR5380 and SCSI disk model. */
#include "fixture47.h"
#if defined(D23_SIM) || defined(TEST49)
static unsigned scLocked61,mockSync61,failSync61,failRead61;
static unsigned char simSc61[7][1600][512],simValid61[7][1600];
#endif
static struct {
    unsigned dma,irq,icr,mr,odr,tcr,busy,req,phase,n,op,pos,len,completed,lba,id;
} chip45;
static int ncr45(unsigned a,int read,unsigned *v){
    /* Model a DACK byte, independently checking port, direction, phase and mode.
       One transaction is one automatic REQ/ACK pair. No host writes to ICR. */
    if(a==0x5ff260 || a==0x5ff201){
        if(a!=(read?0x5ff260u:0x5ff201u) || !chip45.dma || !chip45.busy ||
           !chip45.req || chip45.mr!=2 || chip45.phase!=(unsigned)read ||
           chip45.tcr!=(unsigned)read || chip45.icr!=(unsigned)!read ||
           chip45.pos>=chip45.len)return 0;
        unsigned k=chip45.lba+chip45.pos/512,i=chip45.pos%512;
        if(k<64 || k>=1664 || chip45.op!=(read?40u:42u))return 0;
        if(read){
            *v=chip45.id>2?payload49(chip45.id,k-64,i):fixture47(k-64,i);
            if(simValid61[chip45.id][k-64])*v=simSc61[chip45.id][k-64][i]^(failRead61 && i==511);
        }else{
            simSc61[chip45.id][k-64][i]=*v;
            if(i==511)simValid61[chip45.id][k-64]=1;
        }
        if(++chip45.pos==chip45.len){chip45.phase=3;chip45.irq=1;}
        return 1;
    }
    if((a&15)!=(read?0u:1u)||a<0x5ff000||a>0x5ff071)return 0;
    unsigned r=(a>>4)&7;
#define C45 chip45
    if(read){
        if(r==4)*v=C45.busy?(64|C45.req*32|C45.phase*4):0;
        else if(r==5)*v=C45.dma?(C45.irq?16:(C45.req?72:8)):8;
        else if(r==7){*v=0;C45.irq=0;}
        else if(r==3)*v=C45.tcr;
        else if(r==2)*v=C45.mr;
        else if(r==1)*v=C45.icr|(C45.mr?64:0);
        else if(r==0 && C45.busy && C45.req){
            static const unsigned char disk[37]="\000\000\002\002\037\000\000\000SCSI2SD MODEL DISK      1.00";
            static const unsigned char size[]={0,0x1f,0xff,0xff,0,0,2,0};
            if(C45.phase==1 && C45.op==40){
                unsigned i=C45.pos%512,block50=C45.lba+C45.pos/512;
                static const unsigned char apm[512]={[0]='P',[1]='M',[7]=1,[11]=64,[14]=6,[15]=64,[48]='A',[49]='p',[50]='p',[51]='l',[52]='e',[53]='_',[54]='H',[55]='F',[56]='S'};
                *v=block50==1?apm[i]:block50>=64?fixture47(block50-64,i):0;
#if defined(D23_SIM) || defined(TEST49)
                if(C45.id>2 && block50>=64)*v=payload49(C45.id,block50-64,i);
#endif
#if defined(D23_SIM) || defined(TEST49)
                if(block50>=64 && block50<1664 && simValid61[C45.id][block50-64])
                    *v=simSc61[C45.id][block50-64][i]^(failRead61 && i==511);
            }else if(C45.phase==1 && C45.op==26){
                *v=C45.pos==0?3:(C45.pos==2 && scLocked61?128:0);
            }else if(C45.phase==3 && C45.op==53){*v=failSync61?2:0;mockSync61++;}
            else *v=C45.phase==1?
#else
            }else *v=C45.phase==1?
#endif
            (C45.op==18?disk[C45.pos]:size[C45.pos]):0;
        }else return 0;
        return 1;
    }
    if(r==0)C45.odr=*v;
    else if(r==2 && *v<=2){C45.mr=*v;if(!*v)C45.dma=0;}
    else if((r==7 || r==5) && !*v && C45.mr==2 && C45.busy && C45.req &&
            C45.phase==(r==7) && C45.tcr==C45.phase && C45.icr==(r==5)) C45.dma=1;
    else if(r==3 && *v<=7)C45.tcr=*v;
    else if(r==1 && !(*v&~29u)){
        unsigned x=*v;
        if(x==5 && (C45.odr==132
#if defined(D23_SIM) || defined(TEST49)
             || (R41(st.managed) && (C45.odr==136||C45.odr==144||C45.odr==160))
#endif
             )){
            C45.id=C45.odr==132?2:C45.odr==136?3:C45.odr==144?4:5;
            C45.busy=1;C45.phase=2;C45.n=C45.pos=0;
        }else if(C45.busy && C45.icr==5 && !x)C45.req=1;
        else if(x&16){
            if(!C45.req || C45.phase!=C45.tcr || (x&1)!=(C45.phase==2 || C45.phase==0))return 0;
            if(C45.phase==0){
#if defined(D23_SIM) || defined(TEST49)
                unsigned k=C45.lba+C45.pos/512;
                if(C45.op!=42 || k<64 || k>=1664)return 0;
                simSc61[C45.id][k-64][C45.pos%512]=C45.odr;
                if(C45.pos%512==511)simValid61[C45.id][k-64]=1;
#else
                return 0;
#endif
            }else if(C45.phase==2){
                if(!C45.n){
                    C45.op=C45.odr;if(C45.op!=18 && C45.op!=37 && C45.op!=40 && C45.op!=42 && C45.op!=26 && C45.op!=53)return 0;
                    C45.len=C45.op==26?4:C45.op==18?36:C45.op==40?512:8;C45.lba=0;
                }else if(C45.op==26){
                    if(!(C45.n==4 && C45.odr==255) && C45.odr!=(C45.n==2?63u:C45.n==4?4u:0u))return 0;
                }else if(C45.op==40 || C45.op==42){
                    if(C45.n>=2 && C45.n<=5){
                        C45.lba=(C45.lba<<8)|C45.odr;
                        if(C45.n==5 && C45.lba>1 && (C45.lba<64 || C45.lba>=1664))return 0;
                    }else if(C45.n==8){
                        if(!C45.odr || C45.odr>64 || C45.lba+C45.odr>1664)return 0;
                        C45.len=C45.odr*512;
                    }else if(C45.odr)return 0;
                }else if(C45.odr!=(C45.n==4 && C45.op==18?36u:0u))return 0;
                C45.n++;
            }
            C45.req=0;
        }else if(C45.icr&16){
            if(C45.phase==7){C45.completed++;C45.busy=0;}
            else if(C45.phase==3)C45.phase=7;
            else if(C45.phase==1 || C45.phase==0){if(++C45.pos==C45.len)C45.phase=3;}
            else if(C45.n==((C45.op==18||C45.op==26)?6u:10u))C45.phase=C45.op==42?0:C45.op==53?3:1;
            C45.req=C45.busy;
        }
        C45.icr=x;
    }else return 0;
    return 1;
#undef C45
}

