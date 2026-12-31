/* MPL-2.0. CR89 Pi 4 Solo. Pin write rights to a particular file,
 * never to the volume. No allocation or recovery writes on this path. */
static unsigned owned88[8], armed88;
static uint32_t sector88;
static int solo88(void){
    const char *cpu=psmac_option("mac.cpu"),*board=psmac_option("mac.board");
    return sd85 && cpu && name_eq(cpu,"ppc") && board && name_eq(board,"solo");
}
static uint32_t low89[8],size89[8];
static int validate89(int h,const struct cfile *f){
    if(h<0 || h>=8 || !mounted85 || !fs.ok || !f->size || (f->size&511))return -2;
    if(fs.nfats<1 || fs.nfats>2)return -2;
    uint8_t dir[512] __attribute__((aligned(16)));
    if(f->dir_off>480 || sd_read(f->dir_lba,dir) || (dir[f->dir_off+11]&(auto89?0x1f:0x19)))return -2;
    const uint8_t *entry=dir+f->dir_off;
    uint32_t start=(fs.fat32 ? (uint32_t)le16(entry+20)<<16 : 0)|le16(entry+26);
    if(!entry[0] || entry[0]==0xe5 || start!=f->clus || le32(entry+28)!=f->size)return -2;
    struct img *m=&imgs[h];
    /* Check the contiguous runs already built by file_extents against
       each FAT independently. Reject short/overlong chains and overlaps. */
    uint8_t fat[2][512] __attribute__((aligned(16)));
    uint32_t pos=~0u,width=fs.fat32?4:2,count=0;
    for(int j=0;j<m->next;j++){
        const struct ext *x=m->ext+j;
        if(!x->n || x->first!=count || x->clus<2 || x->clus>=fs.clusters+2 ||
           x->n>fs.clusters+2-x->clus)return -3;
        for(int i=0;i<nimg;i++)if(i!=h)for(int a=0;a<imgs[i].next;a++){
            const struct ext *y=imgs[i].ext+a;
            if(x->clus<y->clus+y->n && y->clus<x->clus+x->n)return -4;
        }
        for(uint32_t i=0;i<x->n;i++){
            uint32_t c=x->clus+i,off=c*width;
            if(fs.fat32 && c==fs.root_clus)return -5;
            if(pos!=off/512u){
                pos=off/512u;
                for(uint32_t k=0;k<fs.nfats;k++)
                    if(sd_read(fs.fat_lba+k*fs.fatsz+pos,fat[k]))return -6;
            }
            for(uint32_t k=0;k<fs.nfats;k++){
                uint8_t *b=fat[k]+off%512u;
                uint32_t v=fs.fat32?le32(b)&0xfffffff:le16(b);
                if(i+1<x->n ? v!=c+1 : j+1<m->next ? v!=m->ext[j+1].clus : !eoc(v))return -7;
            }
            count++;
        }
    }
    if(!count || count!=((uint64_t)f->size+fs.spc*512-1)/(fs.spc*512))return -8;
    return 1;
}
static int claim88(int h,const char *name,const struct cfile *f){
    const char *opt=psmac_option("mac.card");
    if(!name || !solo88() || !board85() || !mounted85 || !fs.ok || h<0 || h>=8 ||
       (opt && !name_eq(opt,"auto") && !name_eq(opt,"on")) ||
       psmac_option("mac.sdsys") || psmac_option("mac.sdapps") || psmac_option("mac.sdwork") ||
       pinned85 || (f->size&511u))return 0;
    const char *hd=psmac_option("mac.hd");
    int nv=name_eq(name,"aurorappc-nvram.bin") && f->size==16384;
    if(!nv && ((hd && !name_eq(name,hd)) || !is_image_name(name,f->size) ||
       kind85(f->clus,f->size)!=2))return -1;
    int ok=validate89(h,f);
    if(ok==1){owned88[h]=1;size89[h]=f->size/512u;imgs[h].ok=1;}
    return ok;
}
static int allow_ppc88(uint64_t a){
    return armed88 && armed88<=8 && owned88[armed88-1] && a==sector88 &&
        sd85 && mounted85 && !offline85 && !pinned85 && !logging85 &&
        !selected37 && !emmc_selected && a>=fs.data_lba && a<end85 && a<work36_capacity;
}
static int store88(int mi,uint32_t q,const uint8_t *src){
    static uint8_t copy[512] __attribute__((aligned(16))),check[512] __attribute__((aligned(16)));
    struct img *m=imgs+mi;
    if(armed88 || !owned88[mi] || !m->ok || m->wfail || q>=m->file_len/512u || q-low89[mi]>=size89[mi] ||
       !fs.ok || emmc_write_pending || medium36.state!=1 || offline85)return -1;
    uint32_t run=0,lba=file_lba(m,q*512u,&run);
    if(!lba || !run)return -1;
    memcpy(copy,src,512);
    sector88=lba;armed88=mi+1;
    int rc=allow_ppc88(lba)?emmc_write_start(lba,copy,512,work36_capacity):-1;
    armed88=0;sector88=0;
    if(!rc){
        do{pump();rc=emmc_write_poll();}while(!rc);
        if(rc==1 && !emmc_read(lba,check) && !__builtin_memcmp(check,copy,512)){
            sd.writes++;return 0;
        }
    }
    m->wfail=1;offline85=1;sd.errors++;
    kprintf("[SD89] %s stopped on write/readback error at sector %u lba %u rc=%d\n",m->name,q,lba,rc);
    return -1;
}
