/* Fixed operations only. Same authenticated source gate as /cr44. */
static int action45(const char *path){
    if(R41(st.managed))return -1;
    if(!R41(pi))return 0;
    if(R41(sc.mount)||R41(sc.active)||R41(sc.req)!=R41(sc.done))return -1;
    unsigned req=R41(scanReq);
    if(!__builtin_strcmp(path,"/cr45/cancel")){
        W41(scanStop,req);return 1;
    }
    int reading=!__builtin_strcmp(path,"/cr46/scsi");
    if(!reading && __builtin_strcmp(path,"/cr45/scan"))return 0;
    if(R41(fdReq)!=R41(fdDone))return -1;
    if(!DGET(dbus.ready)||DGET(dbus.fault)||req!=R41(scanDone))return -1;
    for(unsigned i=0;i<2;i++)
        if((R41(ro[i].request)&1)||R41(ro[i].request)!=R41(ro[i].done))return -1;
    W41(scanStop,req);W41(readReq,reading?req+1u:req);
    __atomic_store_n(&d41.scanReq,req+1u,__ATOMIC_RELEASE);
    return 1;
}
static void json45(char *b){
    unsigned done=__atomic_load_n(&d41.scanDone,__ATOMIC_ACQUIRE);
    sprintf(b,"{\"kernel\":\"CR89\",\"request\":%u,\"done\":%u,\"fault\":%u,\"result\":%u,"
        "\"state\":%u,\"id\":%u,\"opcode\":%u,\"bus\":%u,\"registerReads\":%u,\"registerWrites\":%u,"
        "\"us\":%u,\"selected\":%u,\"identified\":%u,\"capacity\":%u,\"targets\":[",
        R41(scanReq),done,DGET(dbus.fault),R41(scanResult),R41(scanState),R41(scanId),R41(scanOp),
        R41(scanLast),R41(scanReads),R41(scanWrites),R41(scanUs),R41(selected),R41(identified),R41(sized));
    for(unsigned i=0;i<7;i++){
        char text[29];
        for(unsigned j=0;j<28;j++){
            unsigned x=R41(target[i].text[j]);
            text[j]=x>=32 && x<127 && x!=34 && x!=92?(char)x:32;
        }
        text[28]=0;
        while(*b)b++;
        sprintf(b,"%s{\"id\":%u,\"type\":%u,\"identity\":\"%s\",\"inquiryStatus\":%u,"
          "\"capacityStatus\":%u,\"lastLba\":%u,\"blockSize\":%u}",i?",":"",i,R41(target[i].type),text,
          R41(target[i].inqStatus),R41(target[i].capStatus),R41(target[i].lastLba),R41(target[i].blockSize));
    }
    while(*b)b++;
    sprintf(b,"]}\n");
}

