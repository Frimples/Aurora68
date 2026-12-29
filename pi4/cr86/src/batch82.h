/* MPL-2.0. Three passes over the requested GCR sectors. No guest
 * acknowledgement or cache publication until the final comparison.
 * Each successful step yields to live_poll after at most one field. */
static int ready82(void){
    unsigned x=0;
    if(!R41(pi) || !goal49.managed || !tracks50.write61 || R41(f77.hd) ||
       R41(st.jobGen)!=R41(st.epoch) || !(R41(st.desired)&128u) ||
       R41(sc.req)!=batch82.ticket || R41(st.ejected)&128u)return 8;
    if(R41(fdStop)==disk46.generation || R41(f77.cancelled)==batch82.ticket)return 2;
    if(status46(8,&x)!=1 || x)return 8;
    if(status46(9,&x)!=1 || !x){W41(protect61,1);return 13;}
    if(status46(14,&x)!=1 || x)return 11;
    if(!select44(15,disk46.latch|(goal49.side?32u:0u)) || !ca46(4) || !line46(12))return 4;
    delay(5);
    return 1;
}
static void advance82(unsigned field){
    unsigned j=batch82.index,bit=1u<<j;
    if(j>=batch82.count || !(batch82.pending&bit)){done46(15);return;}
    unsigned phase=tracks50.phase61;
    W41(f77.sector,batch82.first+j);
    if(phase==1){
        if(field!=2 || __atomic_load_n(&d41.f77.cancelled,__ATOMIC_ACQUIRE)==batch82.ticket ||
           R41(sc.req)!=batch82.ticket || !(R41(st.desired)&128u) ||
           (R41(st.ejected)&128u) || R41(f77.hd)){done46(2);return;}
        unsigned code=emitField82(batch82.fields[j]);
        if(code!=1){done46(code);return;}
        I41(f77.fields82);
        batch82.check=1;
    }else if(field!=1 || tracks50.seen!=batch82.first+j){done46(15);return;}
    else if(phase==0){
        if(!__builtin_memcmp(field46.plain+12,source82(j),512))I41(f77.skips);
        else{
            encode82(batch82.fields[j],batch82.first+j,source82(j),batch82.tags[j]);
            batch82.changed|=bit;
        }
    }else{
        if(phase!=2 || __builtin_memcmp(batch82.tags[j],field46.plain,12) ||
           __builtin_memcmp(source82(j),field46.plain+12,512)){done46(15);return;}
        I41(f77.checks82);
    }
    batch82.pending&=~bit;
    if(!batch82.pending){
        if(!batch82.changed || phase==2){done46(1);return;}
        batch82.pending=batch82.changed;
        tracks50.phase61=phase+1;W41(f77.phase,phase+1);batch82.check=1;
    }
    field83();
    /* Reset search timer only on new progress. Hard 6.2 s limit unchanged. */
    goal49.retry=0;tracks50.matched51=0;disk46.since=now();
    for(j=0;!(batch82.pending&(1u<<j));j++){}
    W41(f77.sector,batch82.first+j);
}
