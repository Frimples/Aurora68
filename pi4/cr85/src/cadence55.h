/* MPL-2.0. One mouse and one keyboard opportunity per native frame.
 * Half of 704 * 370 / 15667200 seconds = 8312 + 139/153 us.
 * Recover up to 312 us of loop jitter. Never issue catch-up bursts.
 * Caller still enforces refill exclusions and ADB quiet time. */
struct cadence55 { unsigned deadline, residue, active; };
static inline int due55(struct cadence55 *q,unsigned t,unsigned last){
    if(!q->active)return t-last>=8313;
    return (int)(t-q->deadline)>=0 && t-last>=8000;
}
static inline void advance55(struct cadence55 *q,unsigned t){
    if(!q->active || t-q->deadline>312)q->deadline=t;
    q->active=1;
    q->residue+=139;
    q->deadline+=8312+(q->residue>=153);
    if(q->residue>=153)q->residue-=153;
}
