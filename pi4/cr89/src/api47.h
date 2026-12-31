/* MPL-2.0. Serialize the controller test and PiDisk publication. */
static int action47(const char *path){
    if(R41(st.managed))return -1;
    if(!R41(pi)||!starts(path,"/cr47/mount/"))return 0;
    const char *p=path+12;
    if(*p<'0'||*p>'6'||p[1])return 0;
    unsigned id=*p-'0',seq=__atomic_load_n(&d41.scanDone,__ATOMIC_ACQUIRE);
    if(!DGET(dbus.ready)||DGET(dbus.fault)||!seq||seq!=R41(scanReq)||seq!=R41(readReq)||
       R41(scanResult)!=1||R41(fdReq)!=R41(fdDone)||R41(sc.mount)||R41(sc.active)||
       R41(sc.req)!=R41(sc.done)||R41(sc.used)==seq||!(R41(sized)&(1u<<id))||
       R41(target[id].blockSize)!=512||!R41(vol[id].valid)||R41(vol[id].signature)!=0x4244||
       R41(vol[id].length)<3||R41(vol[id].start)>R41(target[id].lastLba)||
       R41(vol[id].length)-1>R41(target[id].lastLba)-R41(vol[id].start))return -1;
    for(unsigned i=0;i<2;i++)
        if((R41(ro[i].request)&1)||R41(ro[i].request)!=R41(ro[i].done))return -1;
    W41(sc.fail,0);
    __atomic_store_n(&d41.sc.mount,id+1,__ATOMIC_RELEASE);return 1;
}
static void json47(char *b){
    unsigned n=R41(iw.n);if(n>64)n=64;
    sprintf(b,"{\"kernel\":\"CR89\",\"fault\":%u,\"fdDone\":%u,\"readyBeforeAfter\":[%u,%u],"
        "\"spinUs\":%u,\"firstUs\":%u,\"polls\":%u,\"high\":%u,\"ff\":%u,\"zero\":%u,"
        "\"minUs\":%u,\"maxUs\":%u,\"gapUs\":%u,\"windows\":%u,\"within\":%u,\"ge16us\":%u,\"raw\":\"",
        DGET(dbus.fault),__atomic_load_n(&d41.fdDone,__ATOMIC_ACQUIRE),R41(iw.ready[0]),R41(iw.ready[1]),
        R41(iw.spin),R41(iw.first),R41(iw.polls),R41(iw.high),R41(iw.ff),R41(iw.z),
        R41(iw.min),R41(iw.max),R41(iw.gap),R41(iw.windows),R41(iw.within48),R41(iw.slow48));
    while(*b)b++;
    const char *hex="0123456789ABCDEF";
    for(unsigned i=0;i<n;i++){
        unsigned x=R41(iw.raw[i]);*b++=hex[(x>>4)&15];*b++=hex[x&15];
    }
    sprintf(b,"\",\"deltaUs\":[");while(*b)b++;
    for(unsigned i=0;i<n;i++){sprintf(b,"%s%u",i?",":"",R41(iw.dt[i]));while(*b)b++;}
    sprintf(b,"],\"scsi\":{\"pendingPlus1\":%u,\"idPlus1\":%u,\"slot\":%u,\"start\":%u,\"blocks\":%u,"
       "\"readOnly\":%s,\"mountError\":%u,\"reads\":%u,\"denied\":%u,\"errors\":%u,\"lastLba\":%u,"
       "\"lastUs\":%u,\"maxUs\":%u,\"status\":%u}}\n",
       R41(sc.mount),R41(sc.active),R41(sc.unit),R41(sc.start),R41(sc.length),(R41(scOpen61)&127)?"false":"true",R41(sc.fail),
       R41(sc.reads),R41(sc.denied),R41(sc.errors),R41(sc.last),R41(sc.us),R41(sc.peak),R41(sc.status));
}
