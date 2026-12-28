/* MPL-2.0. Only the mailbox owner may publish or detach the PiDisk.
 * sc.mount and sc.active hold target+1. sc.req/done transfer ownership of
 * bounded groups of sectors. The guest and HTTP handler never issue CDBs. */
static void publish47(void){
    unsigned token=__atomic_load_n(&d41.sc.mount,__ATOMIC_ACQUIRE);
    if(!token || ur.active)return;
    extern int psmac_card_scanned(void);
    if(!psmac_card_scanned())return;
    int slot=-1;
    for(int i=0;i<nbdev;i++)if(bdev[i].scsi47&&!bdev[i].present){slot=i;break;}
    if(slot<0 && nbdev<PSMB_MAX_BLKDEV)slot=nbdev++;
    if(slot<0){
        W41(sc.fail,1);
    }else{
        unsigned id=token-1,gen=bdev[slot].media+1;
        struct blkdev *b=&bdev[slot];
        *b=(struct blkdev){.fd=-1,.scsi47=token,.media=gen,.present=1,.writable=0,
             .first=R41(vol[id].start),.blocks=R41(vol[id].length)};
        __builtin_memcpy(b->name,"SCSI 0 RO",10);b->name[5]='0'+id;
        W41(sc.unit,slot);W41(sc.start,b->first);W41(sc.length,b->blocks);
        W41(sc.used,R41(scanDone));W41(sc.reads,0);W41(sc.errors,0);W41(sc.denied,0);
        W41(sc.peak,0);W41(sc.status,0);W41(sc.us,0);W41(sc.last,0);
        __atomic_store_n(&d41.sc.active,token,__ATOMIC_RELEASE);
        blk_publish();
        kprintf("[SCSI47] locked id=%u unit=%d first=%u blocks=%u\n",id,slot,b->first,b->blocks);
    }
    __atomic_store_n(&d41.sc.mount,0,__ATOMIC_RELEASE);
}
#include "publish49.h"
#include "zone82.h"
static int failed77(const struct blkdev *b){
    return b->scsi47==8 && R41(pi) && R41(st.managed) && b->umedia &&
        (R41(f77.lock)==b->umedia || R41(f77.timeout)==b->umedia);
}
static int post47(void){
    struct blkdev *b=&bdev[ur.bdev];
    unsigned req=R41(sc.req);
    if(R41(st.managed)){
        if(!b->scsi47 || b->scsi47>8 || !(R41(st.desired)&(1u<<(b->scsi47-1))) ||
           (b->scsi47==8 && b->umedia!=R41(st.epoch)))return PSMB_E_NODATA;
        if(req!=__atomic_load_n(&d41.sc.done,__ATOMIC_ACQUIRE))return PSMB_E_BUSY;
        W41(st.offered51,ur.left>16?16:ur.left);W41(st.group51,1);
        unsigned window=(b->scsi47!=8 && R41(pi) && R41(stream67))?64u:4u;
        W41(st.ahead50,ur.left>window?window:ur.left);W41(st.job,b->scsi47);W41(st.jobGen,b->umedia);
    }else if(b->scsi47!=R41(sc.active))return PSMB_E_IO;
    if(!b->present || (ur.op!=USBDISK_OP_READ && ur.op!=USBDISK_OP_WRITE) ||
       ur.lba>=b->blocks || req==~0u || req!=__atomic_load_n(&d41.sc.done,__ATOMIC_ACQUIRE))return PSMB_E_IO;
    unsigned write=ur.op==USBDISK_OP_WRITE;
    if(write){
        if(!R41(pi)||!R41(st.managed)||!b->writable||!(R41(mask61)&(1u<<(b->scsi47-1))))return PSMB_E_RO;
        if(b->scsi47==8 && (R41(f77.hd)||failed77(b)))return PSMB_E_IO;
        unsigned count=b->scsi47==8?span82(ur.lba,R41(st.sides),ur.left):R41(st.ahead50);
        if(!count||count>(b->scsi47==8?12u:(R41(stream67)?64u:4u))||count>b->blocks-ur.lba)return PSMB_E_RANGE;
        for(unsigned j=0;j<count;j++){
            int rc=mac_copy(ur.buf+j*512,j?d41.st.more51[j-1]:d41.sc.data,NULL,512,0);
            if(rc)return rc;
        }
        W41(st.group51,count);
    }
    if(b->scsi47==8){
        if(write && (failed77(b) || R41(f77.hd)))return PSMB_E_IO;
        if(!ur.done)I41(f77.seq);
        W41(f77.chunk,ur.done);
    }
    W41(op61,write);
    W41(sc.lba,b->first+ur.lba);ur.t0=cnt_now();
    __atomic_store_n(&d41.sc.req,req+1,__ATOMIC_RELEASE);return 0;
}
static int begin47(int bi,unsigned cmd,unsigned l,unsigned n,unsigned buf,unsigned req,int32_t *status){
    struct blkdev *b=&bdev[bi];
    *status=0;
    if(cmd==PSMB_BLK_WRITE && (!R41(st.managed)||!b->writable||!R41(pi))){if(R41(st.managed)){I41(st.denied);}else {I41(sc.denied);}*status=PSMB_E_RO;return 0;}
    if(b->scsi47==8 && R41(pi) && R41(st.managed)){
        if(cmd==PSMB_BLK_FLUSH || cmd==PSMB_BLK_EJECT){
            if(R41(sc.req)!=__atomic_load_n(&d41.sc.done,__ATOMIC_ACQUIRE)){
                I41(f77.busy);*status=PSMB_E_BUSY;return 0;
            }
            if(cmd==PSMB_BLK_FLUSH)I41(f77.flush);
            else if(b->present)I41(f77.eject);
            if(failed77(b)){
                *status=PSMB_E_IO;
                if(cmd==PSMB_BLK_EJECT && b->present)I41(f77.unsafe);
            }
            if(cmd==PSMB_BLK_FLUSH)return 0;
            /* PiDisk already cleared diskInPlace. A failed write still
               detaches logically below, but never strobes the eject line. */
            if(b->present && !*status){
                unsigned ticket=R41(sc.req)+1;
                if(!ticket || b->umedia!=R41(st.epoch) || !(R41(st.desired)&128u)){
                    *status=PSMB_E_IO;return 0;
                }
                ur.active=1;ur.bdev=bi;ur.op=-78;ur.abandoned=0;ur.req=req;
                ur.n=ur.done=ur.left=ur.waiting=0;ur.t0=cnt_now();
                ur.resets=__atomic_load_n(&mbox_resets,__ATOMIC_ACQUIRE);
                W41(st.job,8);W41(st.jobGen,b->umedia);W41(op61,0);
                W41(f77.eTicket,ticket);
                __atomic_store_n(&d41.sc.req,ticket,__ATOMIC_RELEASE);
                return 1;
            }
        }
        if(cmd==PSMB_BLK_WRITE && failed77(b)){*status=PSMB_E_IO;return 0;}
    }
    if(cmd==PSMB_BLK_FLUSH){
        if(R41(sc.req)!=R41(sc.done))*status=PSMB_E_BUSY;
        return 0;
    }
    if(cmd==PSMB_BLK_EJECT){
        if(R41(sc.req)!=R41(sc.done)){*status=PSMB_E_BUSY;return 0;}
        if(R41(st.managed)){
            if(b->present){
                unsigned bit=1u<<(b->scsi47-1);
                __atomic_fetch_or(&d41.st.ejected,bit,__ATOMIC_RELEASE);
                b->present=0;b->blocks=0;blk_publish();
                __atomic_fetch_and(&d41.st.attached,~bit,__ATOMIC_RELEASE);
                if(b->scsi47==R41(sc.active))W41(sc.active,0);
            }
            return 0;
        }
        if(b->present){b->present=0;b->blocks=0;blk_publish();
            if(bi==nbdev-1)nbdev--;
            __atomic_store_n(&d41.sc.active,0,__ATOMIC_RELEASE);
        }
        return 0;
    }
    if(!b->present || (cmd!=PSMB_BLK_READ && cmd!=PSMB_BLK_WRITE)){*status=PSMB_E_NODATA;return 0;}
    if((uint64_t)l+n>b->blocks || (uint64_t)buf+512ull*n>0x100000000ull){*status=PSMB_E_RANGE;return 0;}
    if(!n)return 0;
    ur.active=1;ur.bdev=bi;ur.op=cmd==PSMB_BLK_WRITE?USBDISK_OP_WRITE:USBDISK_OP_READ;ur.abandoned=0;ur.lba=l;
    ur.left=n;ur.buf=buf;ur.done=0;ur.req=req;ur.waiting=0;
    ur.resets=__atomic_load_n(&mbox_resets,__ATOMIC_ACQUIRE);
    *status=post47();if(*status)ur.active=0;return ur.active;
}
static void progress47(volatile uint8_t *c){
    if(ur.op==-78){
        unsigned ticket=R41(sc.req);
        int pending=__atomic_load_n(&d41.sc.done,__ATOMIC_ACQUIRE)!=ticket;
        if(pending){
            if(ur.abandoned || cnt_now()-ur.t0>3ull*cnt_frq())
                __atomic_store_n(&d41.f77.cancelled,ticket,__ATOMIC_RELEASE);
            if(cnt_now()-ur.t0<=3ull*cnt_frq())return;
            __atomic_fetch_or(&d41.st.ejected,128u,__ATOMIC_RELEASE);
        }
        struct blkdev *b=&bdev[ur.bdev];
        b->present=0;b->blocks=0;blk_publish();
        __atomic_fetch_and(&d41.st.attached,~128u,__ATOMIC_RELEASE);
        if(ur.abandoned)ur.active=0;
        else usb_finish(c,!pending && R41(sc.status)==1?0:PSMB_E_IO);
        return;
    }
    if(__atomic_load_n(&d41.sc.done,__ATOMIC_ACQUIRE)!=R41(sc.req)){
        if(ur.abandoned && R41(pi) && R41(st.managed) && R41(st.job)==8 && R41(op61))
            __atomic_store_n(&d41.f77.cancelled,R41(sc.req),__ATOMIC_RELEASE);
        if(cnt_now()-ur.t0>(R41(st.managed)?9ull:5ull)*cnt_frq()){
            if(R41(st.job)==8 && R41(pi) && R41(st.managed)){
                if(R41(op61))W41(f77.timeout,R41(st.jobGen));
                /* Only cancel this mailbox request. It may not have started,
                   and a separate probe could still own the controller. */
                __atomic_store_n(&d41.f77.cancelled,R41(sc.req),__ATOMIC_RELEASE);
            }
            if(ur.abandoned)ur.active=0;else usb_finish(c,PSMB_E_IO);
        }
        return;
    }
    if(ur.abandoned){ur.active=0;return;}
    if(R41(sc.status)!=1 || (R41(st.managed) && R41(st.job)==8 && R41(st.jobGen)!=R41(st.epoch))){usb_finish(c,PSMB_E_IO);return;}
    unsigned span=1;
    if(R41(st.managed))span=R41(st.group51);
    if(!span || span>(R41(st.job)==8?16u:(R41(stream67)?64u:4u)) || span>ur.left){usb_finish(c,PSMB_E_IO);return;}
    int err=0;
    for(unsigned i=0;i<span;i++){
        if(span>1 && R41(st.job)==8 && (R41(st.jobGen)!=R41(st.epoch) || !(R41(st.desired)&128u))){
            usb_finish(c,PSMB_E_NODATA);return;
        }
        if(ur.op==USBDISK_OP_READ)err=mac_copy(ur.buf,NULL,i?d41.st.more51[i-1]:d41.sc.data,512,1);
    if(err){usb_finish(c,err);return;}
#ifdef D23_SIM
    if(ur.op==USBDISK_OP_WRITE)kprintf("SIM61 %s token=%u block=%u\n",R41(st.job)!=8 && R41(policy72)==1?"completed":"verified",R41(st.job),ur.lba);
    else if(R41(st.managed))kprintf("SIM49 read token=%u block=%u sig=%u,%u\n",R41(st.job),ur.lba,d41.sc.data[0],d41.sc.data[1]);
    else if(R41(sc.reads)<12)kprintf("SIM47 guest block=%u LBA=%u sig=%u,%u\n",ur.lba,R41(sc.last),d41.sc.data[0],d41.sc.data[1]);
#endif
    ur.done++;ur.left--;ur.lba++;ur.buf+=512;
    }
    if(!ur.left){usb_finish(c,0);return;}
    err=post47();if(err)usb_finish(c,err);
}
