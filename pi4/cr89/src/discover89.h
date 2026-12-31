/* SPDX-License-Identifier: MPL-2.0
 * The block writer is the Pi 4 sector writer from CR88. Never allocate
 * clusters, change the partition map or flush an unverified dirty slot. */
static int hide89(const char *name){
    const char *hide=psmac_option("mac.hidework");
    return hide && name_eq(hide,"1") && name_eq(name,"SEWORK.DSK");
}
struct check89 {const struct cfile *file;const struct img *img;uint32_t budget,found;};
static int contains89(const struct img *m,uint32_t c){
    for(int j=0;j<m->next;j++)if(c-m->ext[j].clus<m->ext[j].n)return 1;
    return 0;
}
/* Reject another root file sharing any part of this image. FAT traversal
 * uses a separate cache from the directory sector. Bound damaged chains. */
static int sibling89(uint32_t lba,void *ctx){
    struct check89 *x=ctx;
    uint8_t b[512] __attribute__((aligned(16)));
    if(sd_read(lba,b))return -1;
    if(fs.fat32 && contains89(x->img,2+(lba-fs.data_lba)/fs.spc))return -1;
    for(int off=0;off<512;off+=32){
        uint8_t *e=b+off;
        if(!e[0])return 1;
        if(e[0]==0xe5 || (e[11]&8))continue;
        if(x->file->dir_lba==lba && x->file->dir_off==(unsigned)off){x->found++;continue;}
        uint32_t c=le16(e+26)|(fs.fat32?(uint32_t)le16(e+20)<<16:0);
        while(c && !eoc(c)){
            if(!x->budget-- || c<2 || c>=fs.clusters+2 || contains89(x->img,c))return -1;
            uint32_t prior=sd.errors;
            c=fat_get(c);
            if(sd.errors!=prior)return -1;
            if(!c || c==0xffffffffu)return -1;
        }
    }
    return 0;
}
static int hfs89(int h,const struct cfile *f,uint32_t start,uint32_t n){
    uint8_t b[512] __attribute__((aligned(16)));
    if(n<5 || start>f->size/512u || n>f->size/512u-start)return -9;
    int valid=validate89(h,f);
    if(valid!=1)return valid;
    const struct img *m=&imgs[h];
    struct check89 x={f,m,fs.clusters,0};
    uint32_t err=sd.errors;
    if(root_walk(sibling89,&x)<0 || x.found!=1 || sd.errors!=err)return -10;
    for(unsigned i=0;i<2;i++){
        uint32_t q=start+(i?n-2:2);
        uint32_t lba=file_lba(m,q*512u,0);
        if(!lba || sd_read(lba,b) || b[0]!='B' || b[1]!='D')return -11;
        if(!i){
            if((b[10]&0x80) || (b[11]&0x80))return -12;
            uint32_t count=(b[18]<<8)|b[19],first=(b[28]<<8)|b[29];
            uint32_t size=((uint32_t)b[20]<<24)|(b[21]<<16)|(b[22]<<8)|b[23];
            if(!count || !size || size%512 || first<3 || first+(uint64_t)count*(size/512)>n-2)return -13;
        }
    }
    return 1;
}
static int mount89(int h,const char *name,const struct cfile *f,uint32_t start,uint32_t n){
    if(auto89!=1 || !sd85 || !board85() || !mounted85 || offline85 || pinned85 ||
       fs.nfats!=2 || !is_image_name(name,f->size) || aurora_image(name))return 0;
    int why=hfs89(h,f,start,n);
    if(why!=1){kprintf("[SD89] %s locked validation=%d\n",name,why);return 0;}
    low89[h]=start;size89[h]=n;owned88[h]=1;imgs[h].ok=1;count89++;
    kprintf("[SD89] %s RW first_lba=%u extents=%u offset=%u blocks=%u verify=readback\n",
            name,file_lba(&imgs[h],0,0),imgs[h].next,start,n);
    return 1;
}
