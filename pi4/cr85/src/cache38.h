/* MPL-2.0. CR38: sector cache for the validated Pi 4B three-image path.
 * Core 3 owns all mappings, data and card commands. Other cores only
 * post a flush ticket and observe its completion. No DMA into guest RAM. */
#define Q38 512u
static unsigned back50,savePeak50;
static struct drive38 {
    uint8_t *data,*valid,*dirty;
    unsigned scan,hits,misses,fill,accepted,saved;
} drives38[3];
static struct entry38 { unsigned unit,lba; } queue38[Q38];
static unsigned head38,pending38,peak38,next38,active38,request38,ack38,failed38;
static unsigned fences38,last38,tick38,report38,filled38;
static int bit38(const uint8_t *p,unsigned n){return (p[n>>3]>>(n&7))&1;}
static void mark38(uint8_t *p,unsigned n){p[n>>3]|=1u<<(n&7);}
static void cache38_start(void){
    const char *opt=psmac_option("mac.sdcache");
    if(opt && opt[0]=='o' && opt[1]=='f' && opt[2]=='f'){
        kprintf("[C38] direct selected\n");return;
    }
    uint64_t size=0;
    for(unsigned i=0;i<3;i++){
        uint64_t n=volumes37[i].blocks;
        size+=n*512+2*((n+7)/8);
    }
    uint8_t *p=size<=0xffffffffu?take_memory((uint32_t)size):0;
    if(!p){
        kprintf("[C38] direct fallback free=%u MiB\n",memory_left_mb());return;
    }
    for(unsigned i=0;i<3;i++){
        struct drive38 *d=&drives38[i];
        unsigned n=volumes37[i].blocks,b=(n+7)/8;
        d->data=p;p+=n*512;
        d->valid=p;d->dirty=p+b;
        for(unsigned j=0;j<2*b;j++)p[j]=0;
        p+=2*b;
    }
    report38=tick38=last38=ms();
    __atomic_store_n(&active38,1,__ATOMIC_RELEASE);
    kprintf("[C38] write-back bytes=%u free=%u MiB queue=%u\n",(unsigned)size,memory_left_mb(),Q38);
}
static void stats38(const char *why){
    kprintf("[C38] %s pending=%u peak=%u fences=%u offline=%u\n",why,pending38,peak38,fences38,!online37);
    for(unsigned i=0;i<3;i++){
        struct drive38 *d=&drives38[i];
        kprintf("[C38] %s hit=%u miss=%u fill=%u accepted=%u verified=%u\n",
            volumes37[i].file,d->hits,d->misses,d->fill,d->accepted,d->saved);
    }
    kprintf("[SD50] pressure=%u verifyPeakMs=%u queue=%u\n",back50,savePeak50,Q38);
    report38=ms();
}
static int fault38(void){
    online37=0;work36_bad=1;
    __atomic_store_n(&failed38,1,__ATOMIC_RELEASE);
    stats38("I/O-ERROR");return -1;
}
static int save38(void){
    if(!pending38)return 0;
    struct entry38 e=queue38[head38];
    struct drive38 *d=&drives38[e.unit];
    unsigned t50=ms();
    if(transfer37(e.unit,1,e.lba,1,d->data+512*e.lba,1)!=1)return fault38();
    unsigned took50=ms()-t50;if(took50>savePeak50)savePeak50=took50;
    d->dirty[e.lba>>3]&=~(1u<<(e.lba&7));
    d->saved++;head38=(head38+1)%Q38;pending38--;
    return 0;
}
static int io38(unsigned u,int write,uint32_t lba,uint32_t n,void *buf,int wait){
    if(u>=3 || !online37 || work36_bad || !buf || lba>=volumes37[u].blocks ||
       n>volumes37[u].blocks-lba)return -1;
    struct drive38 *d=&drives38[u];
    last38=ms();
    int cold=0;
    for(unsigned i=0;i<n;i++){
        unsigned k=lba+i;
        uint8_t *ram=d->data+512*k,*guest=(uint8_t*)buf+512*i;
        if(write){
            if(!bit38(d->dirty,k)){
                /* Short completions let the mailbox yield on backpressure. */
                if(pending38==Q38){
                    back50++;
                    if(!wait)return (int)i;
                    if(save38())return -1;
                }
                queue38[(head38+pending38)%Q38]=(struct entry38){u,k};
                mark38(d->dirty,k);
                if(++pending38>peak38)peak38=pending38;
            }
            memcpy(ram,guest,512);mark38(d->valid,k);d->accepted++;
        }else{
            if(!bit38(d->valid,k)){
                if(!wait && cold)return (int)i;
                if(transfer37(u,0,k,1,ram,1)!=1)return fault38();
                mark38(d->valid,k);d->misses++;cold=1;
            }else d->hits++;
            memcpy(guest,ram,512);
        }
    }
    return (int)n;
}
/* Called from the mailbox on core 3 for explicit guest flush and eject. */
int psmac_cache38_fence(void){
    if(!__atomic_load_n(&active38,__ATOMIC_ACQUIRE))return 0;
    if(!online37 || work36_bad)return -1;
    while(pending38)if(save38())return -1;
    fences38++;return 0;
}
static void soon38(void){
    if(__atomic_load_n(&active38,__ATOMIC_ACQUIRE))
        __atomic_add_fetch(&request38,1,__ATOMIC_RELEASE);
}
/* Called from the JIT core before the shutdown alert can be drawn. */
int psmac_cache38_shutdown(void){
    if(!__atomic_load_n(&active38,__ATOMIC_ACQUIRE))return 0;
    unsigned ticket=__atomic_add_fetch(&request38,1,__ATOMIC_RELEASE),start=ms();
    while((int32_t)(__atomic_load_n(&ack38,__ATOMIC_ACQUIRE)-ticket)<0){
        if(__atomic_load_n(&failed38,__ATOMIC_ACQUIRE) || ms()-start>=15000)return -1;
    }
    return 0;
}
static void service38(void){
    if(!__atomic_load_n(&active38,__ATOMIC_ACQUIRE) || !online37)return;
    unsigned ticket=__atomic_load_n(&request38,__ATOMIC_ACQUIRE);
    if(ticket!=__atomic_load_n(&ack38,__ATOMIC_RELAXED)){
        if(!psmac_cache38_fence()){
            stats38("drained");
            __atomic_store_n(&ack38,ticket,__ATOMIC_RELEASE);
        }
        return;
    }
    /* One verified write per service pass. Give the other devices a turn.
     * Idle warming is throttled to one sector per millisecond at most. */
    if(pending38){
        /* Above 75%, drain one additional verified sector only when the first
         * finished within the same millisecond. Preserve the prior dirty limit. */
        unsigned t50=ms();
        if(!save38() && pending38>=3*Q38/4 && ms()==t50)save38();
        return;
    }
    unsigned now=ms();
    if(now-report38>=15000)stats38("progress");
    if(filled38 || now==tick38 || now-last38<25)return;
    tick38=now;
    for(unsigned i=0;i<3;i++){
        unsigned u=next38;next38=(next38+1)%3;
        struct drive38 *d=&drives38[u];
        if(d->scan>=volumes37[u].blocks)continue;
        unsigned k=d->scan++;
        if(!bit38(d->valid,k)){
            if(transfer37(u,0,k,1,d->data+512*k,1)!=1){fault38();return;}
            mark38(d->valid,k);d->fill++;
        }
        return;
    }
    filled38=1;stats38("warm");
}

