/* MPL-2.0. Pi 4 only. Single-owner hints for a completed GCR batch
 * field. Never change the transfer state, acceptance or deadlines. */
static struct {unsigned armed,stamp,measure,chain,first;} next83;
static void clear83(void){next83=(__typeof__(next83)){0};}
static void field83(void){
    if(!R41(pi) || !batch82.count || !batch82.pending)return;
    next83.armed=1;
    next83.measure=1;
    next83.stamp=now();
}
static int take83(void){
    if(!next83.armed){next83.chain=0;return 0;}
    next83.armed=0;
    unsigned job=batch82.ticket;
    if(!R41(pi) || !job || !batch82.count || !batch82.pending ||
       !tracks50.write61 || !R41(op61) || !goal49.managed ||
       !R41(st.managed) || R41(st.job)!=8 || R41(f77.hd) ||
       R41(sc.req)!=job || R41(sc.done)==job || R41(st.control) ||
       R41(fdReq)!=disk46.generation || R41(fdDone)==disk46.generation ||
       R41(fdStop)==disk46.generation || R41(f77.cancelled)==job ||
       R41(st.jobGen)!=R41(st.epoch) || !(R41(st.desired)&128u) ||
       (R41(st.ejected)&128u) || !se07_ready || DGET(dbus.fault)){
        clear83();return 0;
    }
    unsigned t=now();
    if(next83.chain>=11 || (next83.chain && t-next83.first>=140000u)){
        next83.chain=0;I41(yield83);return 0;
    }
    if(!next83.chain)next83.first=t;
    next83.chain++;
    I41(priority83);
    return 1;
}
/* Includes time in other services and drive-ready checks. 625 us is
 * the reference gap on the test track, not a hardware error threshold. */
static void resume83(void){
    if(!next83.measure)return;
    unsigned gap=now()-next83.stamp;
    next83.measure=0;
    I41(gaps83);W41(sum83,R41(sum83)+gap);
    if(gap>R41(max83))W41(max83,gap);
    if(gap>625u)I41(over83);
}
