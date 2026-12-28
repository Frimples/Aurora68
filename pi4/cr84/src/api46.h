/* MPL-2.0. No arbitrary address, target, opcode or length from the client. */
static int action46(const char *path){
    if(R41(st.managed))return -1;
    if(!R41(pi))return 0;
    if(R41(sc.mount)||R41(sc.active)||R41(sc.req)!=R41(sc.done))return -1;
    if(!__builtin_strcmp(path,"/cr46/scsi"))return action45(path);
    if(!__builtin_strcmp(path,"/cr46/cancel")){
        W41(fdStop,R41(fdReq));W41(scanStop,R41(scanReq));return 1;
    }
    if(__builtin_strcmp(path,"/cr46/floppy"))return 0;
    unsigned req=R41(fdReq);
    if(req!=R41(fdDone)||R41(scanReq)!=R41(scanDone)||!DGET(dbus.ready)||DGET(dbus.fault))return -1;
    for(unsigned i=0;i<2;i++)
        if((R41(ro[i].request)&1)||R41(ro[i].request)!=R41(ro[i].done))return -1;
    W41(fdStop,req);__atomic_store_n(&d41.fdReq,req+1,__ATOMIC_RELEASE);
    return 1;
}
static void json46(char *b){
    unsigned fd=__atomic_load_n(&d41.fdDone,__ATOMIC_ACQUIRE);
    unsigned sd=__atomic_load_n(&d41.scanDone,__ATOMIC_ACQUIRE);
    sprintf(b,"{\"kernel\":\"CR84\",\"fault\":%u,\"floppy\":{\"request\":%u,\"done\":%u,\"result\":%u,\"us\":%u,"
        "\"reads\":%u,\"nibbles\":%u,\"motor\":%u,\"mode\":%u,\"marks\":%u,\"headers\":%u,\"attempts\":%u,"
        "\"bad\":%u,\"track\":%u,\"side\":%u,\"sector\":%u,\"format\":%u,\"signature\":%u,\"crc32\":%u},"
        "\"scsi\":{\"request\":%u,\"done\":%u,\"result\":%u,\"readRequest\":%u,\"capacity\":%u,\"targets\":[",
        DGET(dbus.fault),R41(fdReq),fd,R41(fd.result),R41(fd.us),R41(fd.reads),R41(fd.nibs),
        R41(fd.motor),R41(fd.mode),R41(fd.marks),R41(fd.headers),R41(fd.attempts),R41(fd.bad),
        R41(fd.track),R41(fd.side),R41(fd.sector),R41(fd.format),R41(fd.signature),R41(fd.crc),
        R41(scanReq),sd,R41(scanResult),R41(readReq),R41(sized));
    for(unsigned i=0;i<7;i++){
        while(*b)b++;
        sprintf(b,"%s[%u,%u,%u,%u,%u,%u,%u,%u,%u,%u]",i?",":"",i,R41(vol[i].status),R41(vol[i].bytes),
            R41(vol[i].blocks),R41(vol[i].first),R41(vol[i].map),R41(vol[i].lba),R41(vol[i].valid),
            R41(vol[i].signature),R41(vol[i].crc));
    }
    while(*b)b++;
    sprintf(b,"]}}\n");
}
