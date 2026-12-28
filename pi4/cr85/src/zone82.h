/* MPL-2.0. Request boundaries are the same on both mailbox cores. */
#ifndef SE_ZONE82_H
#define SE_ZONE82_H
static inline int map49(unsigned l,unsigned sides,unsigned *track,unsigned *head,unsigned *sec){
    if((sides!=1 && sides!=2)||l>=800*sides)return 0;
    for(unsigned z=0;z<5;z++){
        unsigned n=12-z,span=16*n*sides;
        if(l<span){*track=z*16+l/(n*sides);*head=(l/n)%sides;*sec=l%n;return 1;}
        l-=span;
    }
    return 0;
}

static inline unsigned span82(unsigned l,unsigned sides,unsigned left){
    unsigned t,h,k;
    if(!map49(l,sides,&t,&h,&k))return 0;
    unsigned room=12-t/16-k;
    return left<room?left:room;
}
#endif
