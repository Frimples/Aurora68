/* Exercise real HTTP handling and both queues with the existing socket-free peer. */
static void sim44(void){
    static unsigned step;
    if(R41(st.managed)){
        static unsigned sent49;
        if(!sent49 && R41(st.attached)==188 && R41(st.readCount[7])>=5){
            __builtin_memcpy(token,"sim-only",9);token_len=8;
            unsigned a=request41("POST","/cr49/floppy/off",0);
            unsigned b=request41("GET","/cr49/scsi/off",1);
            unsigned c=request41("POST","/cr49/scsi/write",1);
            unsigned d=request41("POST","/cr49/scsi/off",1);
            unsigned e=request41("POST","/cr49/floppy/off",1);
            unsigned f=request41("GET","/cr49",1);
            unsigned g=request41("POST","/cr49/jack/test",0);
            unsigned h=request41("POST","/cr49/jack/test",1);
            kprintf("SIM50 jack auth=%u request=%u\n",g,h);
            kprintf("SIM49 gates %u %u %u %u %u %u\n",a,b,c,d,e,f);
            token_len=0;__builtin_memset(token,0,sizeof token);sent49=1;
        }
        return;
    }
    if(step>=9 || !DGET(dbus.ready))return;
    __builtin_memcpy(token,"sim-only",9);token_len=8;
    if(!step){
        unsigned a=request41("POST","/cr44/floppy/on",0);
        unsigned b=request41("GET","/cr44/scsi/on",1);
        unsigned c=request41("POST","/cr44/scsi/write",1);
        unsigned before=R41(ro[0].request)|R41(ro[1].request);
        unsigned d=request41("POST","/cr44/floppy/on",1);
        unsigned e=request41("POST","/cr44/scsi/on",1);
        kprintf("SIM44 gated=%u,%u,%u before=%u on=%u,%u\n",a,b,c,before,d,e);
        step=1;
    }else if(step==1 && R41(ro[0].done)==3 && R41(ro[1].done)==3){
        char b[1024];json44(b);kprintf("SIM44 results %s",b);
        unsigned a=request41("POST","/cr44/floppy/off",1);
        unsigned keep=R41(ro[1].request);
        unsigned c=request41("POST","/cr44/scsi/on",1);
        kprintf("SIM44 independent=%u,%u,%u\n",a,keep,c);
        step=2;
    }else if(step==2 && R41(ro[0].done)==4 && R41(ro[1].done)==5){
        unsigned a=request41("POST","/cr44/scsi/off",1);
        unsigned b=request41("GET","/cr44",1);
        kprintf("SIM44 off=%u get=%u reads=%u,%u fault=%u\n",a,b,R41(ro[0].reads),R41(ro[1].reads),DGET(dbus.fault));
        step=3;
    }else if(step==3 && R41(ro[1].done)==6){
        unsigned a=request41("POST","/cr45/scan",0);
        unsigned b=request41("GET","/cr45/scan",1);
        unsigned c=request41("POST","/cr45/write",1);
        unsigned d=request41("POST","/cr45/scan",1);
        unsigned e=request41("POST","/cr44/floppy/on",1);
        kprintf("SIM45 gates=%u,%u,%u scan=%u conflict=%u\n",a,b,c,d,e);
        step=4;
    }else if(step==4 && R41(scanDone)==1){
        unsigned a=request41("GET","/cr45",1);
        kprintf("SIM45 get=%u result=%u selected=%u identified=%u sized=%u lba=%u size=%u writes=%u\n",
          a,R41(scanResult),R41(selected),R41(identified),R41(sized),R41(target[2].lastLba),R41(target[2].blockSize),R41(scanWrites));
        unsigned f=request41("POST","/cr46/floppy",1);
        unsigned g=request41("POST","/cr46/scsi",1);
        unsigned h=request41("POST","/cr46/write",1);
        unsigned i=request41("POST","/cr46/scsi",0);
        kprintf("SIM46 gates %u %u %u %u\n",f,g,h,i);
        step=5;
    }else if(step==5 && R41(fdDone)==1){
        unsigned a=request41("POST","/cr46/scsi",1);
        unsigned b=request41("POST","/cr46/floppy",1);
        kprintf("SIM46 scsi %u %u\n",a,b);
        step=6;
    }else if(step==6 && R41(scanDone)==2){
        unsigned a=request41("GET","/cr46",1);
        char data46[2048];json46(data46);kprintf("SIM46 get=%u %s",a,data46);
        char out[2048];json47(out);kprintf("SIM47 raw %s",out);
        unsigned bad=request41("POST","/cr47/mount/2",0);
        unsigned wrong=request41("POST","/cr47/mount/7",1);
        unsigned absent=request41("POST","/cr47/mount/1",1);
        kprintf("SIM47 gate=%u,%u,%u\n",bad,wrong,absent);
        step=7;
    }else if(step==7){
        extern volatile unsigned char sim39[];
        if(__atomic_load_n(&sim39[15],__ATOMIC_ACQUIRE)==5){
            unsigned a=request41("POST","/cr47/mount/2",1);
            unsigned b=request41("POST","/cr46/scsi",1);
            kprintf("SIM47 mount=%u conflict=%u\n",a,b);step=8;
        }
    }else if(step==8 && R41(sc.reads)>3){
        char msg[2048];json47(msg);kprintf("SIM47 done %s",msg);step=9;
    }
    token_len=0;__builtin_memset(token,0,sizeof token);
}

