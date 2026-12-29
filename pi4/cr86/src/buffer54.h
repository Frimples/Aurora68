/* CR54. Only the Pi 4 SE VCHIQ path advertises this protocol.
 * Shared 32-bit words in the existing sound ABI. The kernel owns the hint,
 * PiSound owns the acknowledgment. No change to the ring, clocks or PB7. */
_Static_assert(__builtin_offsetof(struct psmb_sound,pad0)==40,"PiSound hint");
_Static_assert(__builtin_offsetof(struct psmb_sound,head)==48,"PiSound head");
enum { NORMAL54=2816, HIGH54=4224, LOW54=1536, HINT54=0x41360000u };
_Static_assert(HIGH54<PSMB_SND_FRAMES,"headroom");
static struct {
    unsigned enabled,goal,hold,was_active,boosts,relaxes;
    unsigned feeds,head,armed,events,run,maxrun,maxfeed_us,maxhead_us;
    uint64_t lastfeed,lasthead;
    int32_t left,right,anchor_l,anchor_r;
    unsigned ramp;
} a54;
static void start54(int enabled){
    a54.enabled=enabled;
    if(!enabled)return;
    a54.goal=HIGH54;
    card->pad0[0]=HINT54+HIGH54;
}
static inline void elapsed54(uint64_t current,uint64_t *last,unsigned *maximum){
    if(*last){
        uint64_t us=(current-*last)*1000000ull/hz();
        if(us>*maximum)*maximum=us>0xffffffffull?0xffffffffu:(unsigned)us;
    }
    *last=current;
}
/* Observe updates in the service loop, rather than timestamping individual samples.
 * The maximum is an observed inter-update gap, not a measurement inside the guest. */
static inline void observe54(void){
    if(!a54.enabled)return;
    if(!card->state){a54.armed=0;return;}
    unsigned f=card->feeds,h=card->head;
    if(a54.armed && f==a54.feeds && h==a54.head)return;
    uint64_t t=now();
    if(!a54.armed){
        a54.lastfeed=a54.lasthead=t;
        a54.armed=1;
    }else{
        if(f!=a54.feeds)elapsed54(t,&a54.lastfeed,&a54.maxfeed_us);
        if(h!=a54.head)elapsed54(t,&a54.lasthead,&a54.maxhead_us);
    }
    a54.head=h;a54.feeds=f;
}
/* Called before each 384-frame output block (8 ms). Keep high reserve
 * for one second after pressure. Lower the requested fill by 8 frames
 * per block for 1.408 s without skipping a single queued frame. */
static inline void block54(void){
    if(!a54.enabled)return;
    unsigned active=card->state, goal=a54.goal;
    unsigned queued=card->head-card->tail;
    if(!active){
        a54.hold=0;goal=HIGH54;
    }else if(!a54.was_active || queued<LOW54 || a54.run){
        if(goal<HIGH54 || !a54.was_active)a54.boosts++;
        goal=HIGH54;a54.hold=125;
    }else if(a54.hold)a54.hold--;
    else if(goal>NORMAL54){
        goal-=8;
        if(goal==NORMAL54)a54.relaxes++;
    }
    a54.was_active=active;
    if(goal!=a54.goal){
        a54.goal=goal;card->pad0[0]=HINT54+goal;
    }
}
/* On actual starvation only, bridge the last sample to zero over 88
 * frames (~2 ms). Blend from the current level when fresh PCM returns.
 * The counters and read pointer always describe genuine source frames. */
static inline void empty54(int playing,int32_t *l,int32_t *r){
    if(!playing){
        a54.run=a54.ramp=0;a54.left=a54.right=0;return;
    }
    if(!a54.run){
        a54.events++;a54.anchor_l=a54.left;a54.anchor_r=a54.right;
    }
    if(a54.run!=0xffffffffu)a54.run++;
    if(a54.run>a54.maxrun)a54.maxrun=a54.run;
    int n=a54.run<88?88-(int)a54.run:0;
    *l=a54.left=a54.anchor_l*n/88;
    *r=a54.right=a54.anchor_r*n/88;
}
static inline void got54(int32_t *l,int32_t *r){
    if(a54.run){
        a54.run=0;a54.ramp=88;
        a54.anchor_l=a54.left;a54.anchor_r=a54.right;
    }
    if(a54.ramp){
        int n=(int)--a54.ramp;
        *l=(*l*(88-n)+a54.anchor_l*n)/88;
        *r=(*r*(88-n)+a54.anchor_r*n)/88;
    }
    a54.left=*l;a54.right=*r;
}
