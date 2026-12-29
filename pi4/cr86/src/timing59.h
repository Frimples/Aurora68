/* MPL-2.0. One writer per bank. Only the Pi 4 socket path arms these. */
#define CRT59 1
static unsigned armed59 __attribute__((aligned(128)));
struct queue59 {uint64_t n,total,peak,aborted;};
static struct queue59 q59 __attribute__((aligned(128)));
struct wire59 {uint64_t n,setup,poll,post,high,gmax,bmax;};
static struct wire59 w59[2] __attribute__((aligned(128)));
static unsigned skip59,seed59=431;
#ifdef __aarch64__
static inline uint64_t mark59(void){
    uint64_t t;
    __asm__ volatile("isb\n\tmrs %0,cntvct_el0":"=r"(t)::"memory");
    return t;
}
static unsigned freq59(void){
    uint64_t f;
    __asm__ volatile("mrs %0,cntfrq_el0":"=r"(f));
    return (unsigned)f;
}
#elif !defined(TEST59)
static inline uint64_t mark59(void){return 0;}
static unsigned freq59(void){return 0;}
#endif
static inline void arm59(void){
    extern const char *psmac_option(const char *);
    const char *s=psmac_option("mac.crtprof");
    DSET(armed59,!(s && s[0]=='o' && s[1]=='f' && s[2]=='f'));
}
static inline int take59(void){
    if(!DGET(armed59))return 0;
    if(skip59){--skip59;return 0;}
    seed59=1664525u*seed59+1013904223u;
    skip59=95u+(seed59>>26); /* 96..159 eligible CRT words between samples */
    return 1;
}
#define ADD59(x,y) DSET(x,DGET(x)+(y))
static inline void waited59(uint64_t dt,unsigned fail){
    ADD59(q59.total,dt);
    if(dt>DGET(q59.peak))DSET(q59.peak,dt);
    if(fail)ADD59(q59.aborted,1);
    ADD59(q59.n,1);
}
static inline void done59(unsigned reuse,uint64_t a,uint64_t b,uint64_t c,uint64_t d,unsigned high){
    struct wire59 *w=&w59[!!reuse];
    uint64_t g=(b-a)+(d-c),busy=c-b;
    ADD59(w->setup,b-a); ADD59(w->poll,busy); ADD59(w->post,d-c);
    if(high)ADD59(w->high,1);
    if(g>DGET(w->gmax))DSET(w->gmax,g);
    if(busy>DGET(w->bmax))DSET(w->bmax,busy);
    ADD59(w->n,1);
}
#undef ADD59
#ifndef LIVE_FIXTURE
#define HEX59(x) (unsigned)((x)>>32),(unsigned)(x)
static void report59(void){
    static unsigned id;
    unsigned j=++id;
    uint64_t n=DGET(q59.n),total=DGET(q59.total),peak=DGET(q59.peak),ab=DGET(q59.aborted);
    kprintf("[Q59] id=%u on=%u hz=%u n=%08x%08x wait=%08x%08x max=%08x%08x abort=%08x%08x\n",
        j,DGET(armed59),freq59(),HEX59(n),HEX59(total),HEX59(peak),HEX59(ab));
    for(unsigned i=0;i<2;i++){
        struct wire59 *w=&w59[i];
        n=DGET(w->n);
        uint64_t a=DGET(w->setup),b=DGET(w->poll),c=DGET(w->post),hi=DGET(w->high),
            gm=DGET(w->gmax),bm=DGET(w->bmax);
        kprintf("[GPIO59] id=%u reuse=%u n=%08x%08x setup=%08x%08x poll=%08x%08x post=%08x%08x high=%08x%08x gmax=%08x%08x bmax=%08x%08x\n",
          j,i,HEX59(n),HEX59(a),HEX59(b),HEX59(c),HEX59(hi),HEX59(gm),HEX59(bm));
    }
}
#undef HEX59
#endif
