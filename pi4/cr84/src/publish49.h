/* MPL-2.0. The mailbox owner alone modifies bdev. A token retains its slot
 * across insertions. Writes require explicit per-device permission. */
static void publish49(void){
    extern int psmac_card_scanned(void);
    if(ur.active || !psmac_card_scanned() || R41(sc.req)!=R41(sc.done))return;
    unsigned want=__atomic_load_n(&d41.st.desired,__ATOMIC_ACQUIRE);
    want&=~R41(st.ejected);
    unsigned live=R41(st.attached);
    if(want==live)return;
    for(unsigned i=0;i<8;i++){
        unsigned bit=1u<<i,token=i+1;
        if(!((want^live)&bit))continue;
        int slot=-1;
        for(int k=0;k<nbdev;k++)if(bdev[k].scsi47==token){slot=k;break;}
        if(!(want&bit)){
            if(slot>=0){bdev[slot].present=0;bdev[slot].blocks=0;}
            live&=~bit;
            continue;
        }
        if(slot<0 && nbdev<(int)slots49)slot=nbdev++;
        if(slot<0){W41(st.blocked,R41(st.blocked)|bit);continue;}
        struct blkdev *b=&bdev[slot];
        unsigned gen=b->media+1;
        *b=(struct blkdev){.fd=-1,.scsi47=token,.media=gen,.present=1,.writable=!!(R41(mask61)&bit) && (i==7 ? (!R41(protect61) && !R41(f77.hd) && R41(f77.lock)!=R41(st.epoch) && R41(f77.timeout)!=R41(st.epoch)) : !!(R41(scOpen61)&bit)),
            .first=i==7?0:R41(vol[i].start),.blocks=i==7?(R41(f77.hd)?2880:800*R41(st.sides)):R41(vol[i].length)};
        if(i==7){
            __builtin_memcpy(b->name,"Floppy RO",10);
            b->umedia=R41(st.epoch);
        }else{
            __builtin_memcpy(b->name,"SCSI 0 RO",10);b->name[5]='0'+i;
            if(!(live&127)){
                W41(sc.active,token);W41(sc.unit,slot);W41(sc.start,b->first);W41(sc.length,b->blocks);
            }
        }
        if(b->writable){b->name[8]='W';}
        W41(st.blocked,R41(st.blocked)&~bit);live|=bit;
        kprintf("[CR84] token=%u unit=%d first=%u blocks=%u generation=%u rw=%u\n",token,slot,b->first,b->blocks,gen,b->writable);
    }
    if(!(live&127))W41(sc.active,0);
    blk_publish();
    __atomic_store_n(&d41.st.attached,live,__ATOMIC_RELEASE);
}
