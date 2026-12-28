/* MPL-2.0. Pi 4B only. Preallocated flat HFS images on a verified FAT volume. */
#define HANDLE37 3700
struct volume37 {
    const char *file,*shortname;
    uint32_t blocks,pin,reads,writes;
};
static struct volume37 volumes37[3]={
    {"SYSTEM71.DSK","SYSTEM71DSK",507904,0,0,0},
    {"A68APPS.DSK","A68APPS DSK",32768,0,0,0},
    {"SEWORK.DSK","SEWORK  DSK",32768,0,0,0}
};
static unsigned first37=3,online37,work36_bad;
static const struct volume37 *selected37;
static uint64_t work36_capacity;
static uint8_t work36_buf[512] __attribute__((aligned(16)));
static uint32_t field36(const uint8_t *p,unsigned n){
    uint32_t v=0;
    while(n)v=(v<<8)|p[--n];
    return v;
}
static int match36(const uint8_t *p,const char *s){
    while(*s)if(*p++!=(unsigned char)*s++)return 0;
    return 1;
}
static int read36(uint64_t a){
    return a<work36_capacity && !read_sector36((uint32_t)a,work36_buf);
}
static uint32_t fat36(uint32_t fat,uint32_t cluster,unsigned width,uint32_t *last){
    uint32_t per=512/width,sector=fat+cluster/per;
    if(*last!=sector){
        if(!read36(sector))return 0;
        *last=sector;
    }
    return field36(work36_buf+(cluster%per)*width,width)&0x0fffffff;
}
/* FAT16/32, 512 byte sectors, MBR partition 1 or superfloppy.
 * Require a short name, matching location from the host, both FAT copies,
 * a contiguous exact chain and classic HFS signatures. */
static int map37(const struct volume37 *vol){
    const uint32_t pin=vol->pin, blocks=vol->blocks;
    uint8_t *b=work36_buf;
    uint32_t start=0;
    uint64_t limit=work36_capacity;
    if(!pin || !read36(0) || field36(b+510,2)!=0xaa55)return 1;
    if(field36(b+11,2)!=512 || (b[0]!=0xeb && b[0]!=0xe9)){
        unsigned type=b[450];
        if(type!=4 && type!=6 && type!=14 && type!=11 && type!=12)return 2;
        start=field36(b+454,4);
        limit=(uint64_t)start+field36(b+458,4);
        if(!start || limit>work36_capacity || !read36(start))return 3;
    }
    uint32_t spc=b[13],res=field36(b+14,2),entries=field36(b+17,2);
    uint32_t total=field36(b+19,2),sz=field36(b+22,2);
    if(!total)total=field36(b+32,4);
    unsigned width=sz?2:4;
    if(!sz)sz=field36(b+36,4);
    if(b[16]!=2 || !res || !sz || !spc || spc>128 || (spc&(spc-1)) ||
       field36(b+11,2)!=512 || field36(b+510,2)!=0xaa55 ||
       (uint64_t)start+total>limit || (width==4 && (entries || (b[40]&128))) ||
       (width==2 && (!entries || entries%16)))return 4;
    uint64_t fat=(uint64_t)start+res,root=fat+2ull*sz,data=root+entries/16;
    if(data>=(uint64_t)start+total)return 5;
    uint32_t clusters=((uint64_t)start+total-data)/spc;
    if(clusters<4085 || (width==2)!=(clusters<65525) ||
       clusters>0x0fffffee || (uint64_t)(clusters+2)*width>(uint64_t)sz*512)return 6;
    uint32_t rc=width==4?field36(b+44,4):0,first=0;
    unsigned end=0,steps=0;
    while(!end){
        if(++steps>32 || (width==4 && (rc<2 || rc>=clusters+2)))return 7;
        uint64_t ra=width==4?data+(uint64_t)(rc-2)*spc:root;
        if(ra<(uint64_t)pin+blocks && ra+(width==4?spc:entries/16)>pin)return 8;
        for(unsigned j=0;j<(width==4?spc:entries/16) && !end;j++){
            if(!read36(ra+j))return 9;
            for(unsigned k=0;k<512;k+=32){
                uint8_t *e=b+k;
                if(!*e){end=1;break;}
                if(!match36(e,vol->shortname))continue;
                if(first || (e[11]&0x1f) || field36(e+28,4)!=blocks*512u)return 10;
                first=field36(e+26,2);
                if(width==4)first|=field36(e+20,2)<<16;
                if(first<2)return 11;
            }
        }
        if(end || width==2)break;
        uint32_t last=0;
        rc=fat36(fat,rc,4,&last);
        if(rc>=0xffffff8)break;
    }
    if(first<2 || first>=clusters+2 || blocks/spc>clusters+2-first ||
       data+(uint64_t)(first-2)*spc!=pin)return 12;
    for(unsigned copy=0;copy<2;copy++){
        uint32_t last=0;
        for(unsigned i=0;i<blocks/spc;i++){
            uint32_t next=fat36(fat+copy*sz,first+i,width,&last);
            if(i+1==blocks/spc ? next<(width==4?0xffffff8u:0xfff8u) : next!=first+i+1)return 13;
        }
    }
    /* Reject partitioned images. Only expose the flat HFS volume. */
    if(!read36(pin) || match36(b,"ER") || !read36((uint64_t)pin+1) || match36(b,"PM"))return 15;
    if(!read36((uint64_t)pin+2) || !match36(b,"BD") ||
       !read36((uint64_t)pin+blocks-2) || !match36(b,"BD"))return 14;
    if(vol==&volumes37[0] && (!read36(pin) || !match36(b,"LK")))return 16;
    return 0;
}
static int bind37(void){
    online37=0;
    if(work36_bad || (first37!=0 && first37!=2))return -1;
    for(unsigned i=first37;i<3;i++){
        const struct volume37 *v=&volumes37[i];
        if(!v->pin || (uint64_t)v->pin+v->blocks>work36_capacity)return -2;
        for(unsigned j=first37;j<i;j++){
            const struct volume37 *o=&volumes37[j];
            if((uint64_t)v->pin+v->blocks>o->pin && (uint64_t)o->pin+o->blocks>v->pin)return -3;
        }
        int rc=map37(v);
        if(rc){kprintf("[SD37] %s refused map=%d\n",v->file,rc);return rc;}
    }
    online37=1;
    return 0;
}
/* Only the transfer currently serviced on core 3 can issue a CMD24. */
static int allow36(uint64_t a){
    return online37 && !work36_bad && selected37 && a>=selected37->pin &&
           a-selected37->pin<selected37->blocks && a<work36_capacity;
}
static int transfer37(unsigned index,int write,uint32_t lba,uint32_t n,void *buf,int wait){
    if(index>=3 || index<first37 || !online37 || work36_bad || !buf || selected37)return -1;
    struct volume37 *v=&volumes37[index];
    if(lba>=v->blocks || n>v->blocks-lba)return -1;
    selected37=v;
    if(!wait && n>1)n=1;
    for(unsigned i=0;i<n;i++){
        uint64_t sector=(uint64_t)v->pin+lba+i;
        uint8_t *p=(uint8_t*)buf+512*i;
        if(!allow36(sector))goto fail;
        if(write && write_sector36(sector,p))goto fail;
        /* A short or stale read must fail even for repeated identical writes. */
        if(write)for(unsigned j=0;j<512;j++)work36_buf[j]=(uint8_t)~p[j];
        if(read_sector36(sector,write?work36_buf:p))goto fail;
        if(write)for(unsigned j=0;j<512;j++)if(p[j]!=work36_buf[j])goto fail;
        unsigned *counter=write?&v->writes:&v->reads;
        if(++*counter==1)kprintf("[SD37] %s first %s block=%u\n",v->file,write?"verified write":"read",lba+i);
        continue;
fail:
        work36_bad=1;online37=0;selected37=0;
        kprintf("[SD37] offline %s op=%u block=%u\n",v->file,write,lba+i);
        return -1;
    }
    selected37=0;return (int)n;
}
