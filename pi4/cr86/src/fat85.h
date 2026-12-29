/* SPDX-License-Identifier: MPL-2.0 */
static int valid_fat85(uint32_t part,const uint8_t *b){
    uint32_t count=le16(b+19)?le16(b+19):le32(b+32);
    uint32_t spc=b[13], reserved=le16(b+14), copies=b[16];
    uint32_t entries=le16(b+17), len=le16(b+22)?le16(b+22):le32(b+36);
    uint64_t overhead=reserved+(uint64_t)copies*len+entries/16;
    if(!spc || spc>128 || (spc&(spc-1)) || !reserved || !copies || copies>2 ||
       !len || overhead>=count || entries%16 ||
       (uint64_t)part+count>work36_capacity || (uint64_t)part+count>0xffffffffu)return 0;
    uint32_t n=(count-overhead)/spc;
    int fat32=n>=65525;
    if(n<4085 || n>0x0fffffee || (uint64_t)(n+2)*(fat32?4:2)>(uint64_t)len*512)return 0;
    if(fat32){
        if(entries || le16(b+22) || (b[40]&128) || le32(b+44)<2 || le32(b+44)>=n+2)return 0;
    }else if(!entries || !le16(b+22))return 0;
    end85=(uint64_t)part+count;
    return 1;
}
/* Preserve the pinned image guard even during FAT allocation. The log
 * writer runs under card_lock and issues one synchronous verified write. */
static int write_log85(uint32_t lba,const uint8_t *p){
    static uint8_t check[512] __attribute__((aligned(16)));
    if(!logging85 || !mounted85 || !fs.ok || lba<fs.part+1 || lba>=end85 ||
       (lba<fs.fat_lba && lba!=fs.fsinfo) || selected37 || emmc_write_pending)return -1;
    selected_log85=lba;
    if(!allow_log85(lba) || emmc_write_start(lba,p,512,work36_capacity))goto error;
    int rc;
    do {pump();rc=emmc_write_poll();}while(!rc);
    if(rc!=1 || emmc_read(lba,check) || __builtin_memcmp(check,p,512))goto error;
    selected_log85=0;
    return 0;
error:
    selected_log85=0;offline85=1;
    if(medium36.state<0 || emmc_write_pending){online37=0;work36_bad=1;}
    kprintf("[SD85] log write or verification failed at %u\n",lba);
    return -1;
}
/* Only offer recognized Macintosh media. Exclude renamed Pi kernels,
 * backup images and zero-filled placeholders before ranking the disks. */
static int kind85(uint32_t c,uint32_t bytes){
    static uint8_t b[512] __attribute__((aligned(16)));
    if(c<2 || c>=fs.clusters+2 || bytes<1024 || (bytes&511))return 0;
    if(sd_read(clus_lba(c),b))return 0;
    if(b[0]=='E' && b[1]=='R')return 2;
    int boot=b[0]=='L' && b[1]=='K';
    if(bytes<1536)return 0;
    uint32_t k=2;
    while(k>=fs.spc){k-=fs.spc;c=fat_get(c);if(c<2 || c>=fs.clusters+2)return 0;}
    if(sd_read(clus_lba(c)+k,b))return 0;
    if((b[0]=='B' && b[1]=='D') || (b[0]=='H' && (b[1]=='+' || b[1]=='X')) ||
       (b[0]==0xd2 && b[1]==0xd7))return boot?3:1;
    return 0;
}
static int mirrored85(uint32_t c,uint32_t *value){
    uint8_t block[512] __attribute__((aligned(16)));
    uint32_t off=c*(fs.fat32?4u:2u);
    if(c<2 || c>=fs.clusters+2)return 0;
    for(uint32_t k=0;k<fs.nfats;k++){
        if(sd_read(fs.fat_lba+k*fs.fatsz+off/512u,block))return 0;
        uint32_t v=fs.fat32?(le32(block+off%512)&0xfffffff):le16(block+off%512);
        if(k && *value!=v)return 0;
        *value=v;
    }
    return 1;
}
