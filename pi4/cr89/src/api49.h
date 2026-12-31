/* MPL-2.0. HTTP owner queues a fixed action. Eject in Finder first. */
static int action49(const char *path){
    if(!__builtin_strcmp(path,"/cr49/jack/test")){
        if(!R41(st.managed)||!R41(st.ready)||DGET(dbus.fault)||!R41(st.live50)||
           R41(st.ping50)!=R41(st.ack50))return -1;
        I41(st.ping50);return 1;
    }
    static const char *const ops[]={"/cr49/floppy/on","/cr49/floppy/off","/cr49/floppy/probe",
        "/cr49/scsi/on","/cr49/scsi/off","/cr49/scsi/scan"};
    for(unsigned i=0;i<6;i++)if(!__builtin_strcmp(path,ops[i])){
        if(!R41(st.managed)||!R41(st.ready)||DGET(dbus.fault)||R41(st.control))return -1;
        unsigned mask=i<3?128:127;
        if(((R41(st.attached)|R41(st.desired))&mask)||
           (i<3?R41(fdReq)!=R41(fdDone):R41(scanReq)!=R41(scanDone)))return -1;
        __atomic_store_n(&d41.st.control,i+1,__ATOMIC_RELEASE);return 1;
    }
    return 0;
}
static void json49(char *b){
    sprintf(b,"{\"kernel\":\"CR89\",\"readOnly\":%s,\"allowMask\":%u,\"usbWriteOptIn\":%u,\"scsiOpenMask\":%u,\"usbVerified\":%u,\"usbWritten\":%u,\"usbSync\":%u,\"writeFailures\":%u,\"underruns\":%u,\"scBatchSaved\":%u,\"verifiedByIdThenFloppy\":[%u,%u,%u,%u,%u,%u,%u,%u],\"fault\":%u,\"managed\":%u,\"ready\":%u,\"command\":%u,"
        "\"enabled\":%u,\"desiredMask\":%u,\"mountedMask\":%u,\"ejectedMask\":%u,\"blockedMask\":%u,"
        "\"floppy\":{\"present\":%u,\"generation\":%u,\"heads\":%u,\"track\":%u,\"steps\":%u,\"hits\":%u,"
        "\"misses\":%u,\"retries\":%u,\"errors\":%u,\"probeFailure\":%u,\"motor\":%u,\"result\":%u},"
        "\"scsi\":{\"scans\":%u,\"result\":%u,\"errors\":%u},\"writesDenied\":%u,"
        "\"jack\":{\"on\":%u,\"request\":%u,\"accepted\":%u,\"frames\":%u,\"nonzero\":%u,\"missed\":%u,\"dropped\":%u},\"scsiHits\":%u,\"batchBlocks\":%u,\"extraGCR\":%u,\"readsByIdThenFloppy\":[%u,%u,%u,%u,%u,%u,%u,%u]}\n",
        (R41(mask61)||R41(usb61))?"false":"true",R41(mask61),R41(usb61),R41(scOpen61),R41(usbVerified61),R41(usbWrites61),R41(usbSync61),
        R41(failed61),R41(under61),R41(scBatch61),R41(verified61[0]),R41(verified61[1]),R41(verified61[2]),
        R41(verified61[3]),R41(verified61[4]),R41(verified61[5]),R41(verified61[6]),R41(verified61[7]),
        DGET(dbus.fault),R41(st.managed),R41(st.ready),R41(st.control),R41(st.enable),
        R41(st.desired),R41(st.attached),R41(st.ejected),R41(st.blocked),
        R41(st.present),R41(st.epoch),R41(st.sides),R41(st.position),R41(st.steps),
        R41(st.hits),R41(st.miss),R41(st.retries),R41(st.errors),R41(st.failed),R41(fd.motor),R41(fd.result),
        R41(st.scans),R41(scanResult),R41(sc.errors),R41(st.denied),
        R41(st.live50),R41(st.ping50),R41(st.ack50),R41(st.frames50),R41(st.audible50),R41(st.late50),R41(st.audiodrop50),
        R41(st.scHit50),R41(st.scFill50),R41(st.fdExtra50),
        R41(st.readCount[0]),R41(st.readCount[1]),R41(st.readCount[2]),R41(st.readCount[3]),
        R41(st.readCount[4]),R41(st.readCount[5]),R41(st.readCount[6]),R41(st.readCount[7]));
}
