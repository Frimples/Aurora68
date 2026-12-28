/* MPL-2.0. Called only inside the existing authenticated handler. */
static int support70(void){
    return R41(pi) && R41(st.managed) && R41(stream67) && DGET(dbus.ready) && !DGET(dbus.fault);
}
static int json70(char *b){
    struct bank70 a[2];
    unsigned seq,n;
    for(n=0;n<4;n++){
        seq=__atomic_load_n(&d41.seq70,__ATOMIC_ACQUIRE);
        if(seq&1)continue;
        for(unsigned m=0;m<2;m++){
#define SNAP70(k) a[m].k=R41(bank70[m].k);
            ALL70(SNAP70)
#undef SNAP70
        }
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if(seq==R41(seq70))break;
    }
    if(n==4)return 0;
    sprintf(b,"{\"kernel\":\"CR85\",\"supported\":%u,\"requested\":%u,\"active\":%u,\"inflight\":%u,\"changes\":%u,\"seq\":%u",
        support70(),R41(wanted70),R41(mode70),R41(inflight70),R41(changes70),seq);
    char *p=b;while(*p)p++;
    for(unsigned m=0;m<2;m++){
        sprintf(p,",\"%s\":{",m?"adaptive":"baseline");while(*p)p++;
#define OUT70(k) sprintf(p,"\"" #k "\":%u,",a[m].k);while(*p)p++;
        ALL70(OUT70)
#undef OUT70
        p[-1]='}';
    }
    *p++='}';*p=0;return 1;
}

