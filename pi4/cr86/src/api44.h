/* MPL-2.0. Token and source checks precede dispatch. No free-form operations. */
static int action44(const char *path){
    if(R41(st.managed))return -1;
    if(!R41(pi))return 0;
    if(R41(sc.mount)||R41(sc.active)||R41(sc.req)!=R41(sc.done))return -1;
    unsigned k,on;
    if(!__builtin_strcmp(path,"/cr44/floppy/on")){k=0;on=1;}
    else if(!__builtin_strcmp(path,"/cr44/scsi/on")){k=1;on=1;}
    else if(!__builtin_strcmp(path,"/cr44/floppy/off")){k=0;on=0;}
    else if(!__builtin_strcmp(path,"/cr44/scsi/off")){k=1;on=0;}
    else return 0;
    if(on && (R41(fdReq)!=R41(fdDone)||R41(scanReq)!=R41(scanDone)||DGET(dbus.fault)||!DGET(dbus.ready)))return -1;
    unsigned old=R41(ro[k].request);
    if(on && (old&1) && old!=R41(ro[k].done))return -2;
    /* All remote handlers run serially. Repeated off is idempotent. */
    unsigned next=on?((old+2u)|1u):old+(old&1u);
    __atomic_store_n(&d41.ro[k].request,next,__ATOMIC_RELEASE);
    return 1;
}
static void json44(char *b){
    unsigned f=__atomic_load_n(&d41.ro[0].done,__ATOMIC_ACQUIRE);
    unsigned s=__atomic_load_n(&d41.ro[1].done,__ATOMIC_ACQUIRE);
#define SHOW44(k,d) (R41(ro[k].request)&1),R41(ro[k].request),d,R41(ro[k].result),R41(ro[k].samples),R41(ro[k].reads),R41(ro[k].addr),R41(ro[k].elapsed)
    sprintf(b,"{\"kernel\":\"CR86\",\"physical\":\"diagnostics-read-only\",\"guest\":\"solo\",\"ready\":%u,\"fault\":%u,"
        "\"floppy\":{\"enabled\":%u,\"request\":%u,\"done\":%u,\"result\":%u,\"groups\":%u,\"reads\":%u,\"addr\":%u,\"us\":%u,"
        "\"drives\":%u,\"disks\":%u,\"sense\":%u,\"mixed\":%u,\"wireWrites\":%u},"
        "\"scsi\":{\"enabled\":%u,\"request\":%u,\"done\":%u,\"result\":%u,\"groups\":%u,\"reads\":%u,\"addr\":%u,\"us\":%u,"
        "\"csbs\":%u,\"bas\":%u,\"mode\":%u,\"busOr\":%u,\"statusOr\":%u,\"nonidle\":%u,\"wireWrites\":%u}}\n",
        DGET(dbus.ready),DGET(dbus.fault),SHOW44(0,f),R41(drive),R41(disk),R41(sense),R41(mixed),R41(iwm[1]),
        SHOW44(1,s),R41(csbs),R41(bas),R41(mode44),R41(anyBus),R41(anyStatus),R41(nonidle),R41(ncr[1]));
#undef SHOW44
}

