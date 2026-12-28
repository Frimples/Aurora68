/* MPL-2.0. CR29. Guest store producer, SE-07 service consumer. No page swaps. */
#include "glass.h"
#define WORDS29 10944u
#define CAP29 256u
static const unsigned char *screen29;
static unsigned frame29,online29;
/* CR57, one guest producer and one socket consumer. Payload is consumed
 * exactly once by an atomic exchange. A zero upper mask seals the entry.
 * No queue entry can be reused until tail is released by the consumer. */
struct posted29 { unsigned w,payload,t,frame; };
static unsigned recent57[WORDS29],combined57,avoided57,usb57,boost57;
void crt57_motion(void){DINC(usb57);}
static struct posted29 fifo29[CAP29];
static unsigned head29 __attribute__((aligned(128)));
static unsigned tail29 __attribute__((aligned(128)));
static unsigned seq29 __attribute__((aligned(128)));
static unsigned early60,fast60;
/* Only combine disjoint pixel transitions of the same word within one
 * frame. A pulse followed by its inverse must retain both bus writes. */
static inline int join57(unsigned w,unsigned val,unsigned change,unsigned h,unsigned frame){
    unsigned pos=recent57[w];
    if(!change || !((h-pos-1u)<CAP29))return 0;
    struct posted29 *e=&fifo29[pos&(CAP29-1)];
    if(e->w!=w || e->frame!=frame)return 0;
    unsigned old=__atomic_load_n(&e->payload,__ATOMIC_ACQUIRE);
    unsigned mask=old>>16;
    if(!mask || (mask&change) || ((old^val)&65535u)!=change)return 0;
    /* Retain the erase between two positions of a moving cursor, and
     * the plateau of a flash. Merge only all-set or all-clear pairs. */
    if(!(((old&mask)==mask && (val&change)==change) ||
         ((old&mask)==0 && (val&change)==0)))return 0;
    unsigned newer=((mask|change)<<16)|val;
    if(!__atomic_compare_exchange_n(&e->payload,&old,newer,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return 0;
    DINC(combined57);return 1;
}
static inline unsigned word29(const unsigned char *p,unsigned i){
    unsigned a=__atomic_load_n(p+2*i,__ATOMIC_RELAXED);
    unsigned b=__atomic_load_n(p+2*i+1,__ATOMIC_RELAXED);
    return (a<<8)|b|mask27(i>>5,i&31);
}
static inline void native_frame(const unsigned char *p,unsigned pitch){
    if(!p || pitch!=64)return;
    __atomic_store_n(&screen29,p,__ATOMIC_RELEASE);
    DINC(frame29);
}
/* Keep all stores, including tail padding, in the Pi's actual slot RAM.
   The ARM guest is big endian. Paired 64-bit stores arrive in address order. */
int wt29_store(unsigned char *p,unsigned off,int size,uint64_t a,uint64_t b){
    if(size!=1 && size!=2 && size!=4 && size!=8 && size!=16)return 0;
    if(off>=24576u)return 0;
    unsigned end=off+(unsigned)size;
    unsigned lo=off>>1,hi=(end+1)>>1;
    if(hi>WORDS29)hi=WORDS29;
    unsigned n=lo<hi?hi-lo:0;
    unsigned active=n && __atomic_load_n(&online29,__ATOMIC_ACQUIRE) &&
       p==__atomic_load_n(&screen29,__ATOMIC_ACQUIRE);
    unsigned t=0,h=0;
    /* Suppress only a byte-for-byte repeat of the current Pi value.
       A -> B -> A is still two writes even if neither has drained yet. */
    unsigned char bytes[16];
    unsigned different=0,change[9]={0};
    DINC(dbus.traps29);
    for(unsigned j=0;j<(unsigned)size;j++){
        unsigned k=size<8?(unsigned)size:8;
        bytes[j]=(unsigned char)((j<8?a:b)>>(8*(k-1-(j&7))));
        if(active){
            unsigned diff=bytes[j]^__atomic_load_n(p+off+j,__ATOMIC_RELAXED);
            different|=diff;
            change[((off+j)>>1)-lo]|=diff<<(((off+j)&1)^1)*8;
        }
    }
    if(active && !different){DINC(dbus.unchanged29);return 1;}
    /* Bound pressure. No waiting on an uninitialized or stopped link.
       If the consumer stalls, preserve local RAM and request reconciliation. */
    if(active){
        t=CRT_TIME();h=DGET(head29);
        unsigned needed=0;
        for(unsigned i=0;i<n;i++)needed+=change[i]!=0;
        /* A full ring can still accept a disjoint update to a pending
         * word. Try the unmodified join57 test before waiting for room.
         * One word only. seq29 excludes the repair scanner until the
         * actual slot bytes agree with the merged value. If the consumer
         * has sealed it, or a bit changes twice, take the normal path. */
        if(n==1 && needed && DGET(fast60) &&
           h-__atomic_load_n(&tail29,__ATOMIC_ACQUIRE)==CAP29){
            unsigned frame=DGET(frame29);
            __atomic_add_fetch(&seq29,1,__ATOMIC_ACQ_REL);
            unsigned val=word29(p,lo)^(change[0]&~mask27(lo>>5,lo&31));
            if(join57(lo,val,change[0],h,frame)){
                for(unsigned j=0;j<(unsigned)size;j++)
                    __atomic_store_n(p+off+j,bytes[j],__ATOMIC_RELAXED);
                __atomic_add_fetch(&seq29,1,__ATOMIC_RELEASE);
                DINC(early60);return 1;
            }
            __atomic_add_fetch(&seq29,1,__ATOMIC_RELEASE);
        }
        unsigned loops=0,near60=0;
#ifdef CRT59
        uint64_t qstart59=0;
        unsigned blocked59=0;
#endif
        while(h-__atomic_load_n(&tail29,__ATOMIC_ACQUIRE)>CAP29-needed){
#ifdef CRT59
            if(!loops && DGET(armed59)){blocked59=1;qstart59=mark59();}
#endif
            if(!loops++)DINC(dbus.back29);
            /* Keep polling tail and link on every pass. Thin the much
             * slower peripheral timer reads while the SE-09 ring is full.
             * Check every pass again near the original timeout. */
            if(!DGET(fast60) || (loops&7u)==1 || near60>=99000u)
                near60=CRT_TIME()-t;
            if(!DGET(online29) || near60>100000u){
                DINC(dbus.fallback29);active=0;break;
            }
            __asm__ volatile("yield");
        }
#ifdef CRT59
        if(blocked59)waited59(mark59()-qstart59,!active);
#endif
    }
    __atomic_add_fetch(&seq29,1,__ATOMIC_ACQ_REL);
    for(unsigned j=0;j<(unsigned)size;j++)
        __atomic_store_n(p+off+j,bytes[j],__ATOMIC_RELAXED);
    if(active){
        unsigned frame=DGET(frame29);
        for(unsigned i=lo;i<hi;i++){
            unsigned mask=change[i-lo];
            if(!mask){DINC(avoided57);continue;}
            unsigned val=word29(p,i);
            if(join57(i,val,mask,h,frame))continue;
            recent57[i]=h;
            struct posted29 *e=&fifo29[h++&(CAP29-1)];
            e->w=i;e->t=t;e->frame=frame;
            __atomic_store_n(&e->payload,(mask<<16)|val,__ATOMIC_RELAXED);
        }
        __atomic_store_n(&head29,h,__ATOMIC_RELEASE);
        DSET(dbus.post29,h);
        unsigned used=h-__atomic_load_n(&tail29,__ATOMIC_ACQUIRE);
        if(used>DGET(dbus.maxwords))DSET(dbus.maxwords,used);
    }
    __atomic_add_fetch(&seq29,1,__ATOMIC_RELEASE);
    return 1;
}
