/* MPL-2.0. Report only metadata and a fingerprint, never sector contents. */
static unsigned sig46(const unsigned char *b){return ((unsigned)b[0]<<8)|b[1];}
static unsigned crc46(const unsigned char *b){
    unsigned c=~0u;
    for(unsigned i=0;i<512;i++){
        c^=b[i];
        for(unsigned j=0;j<8;j++)c=(c>>1)^((0u-(c&1))&0xedb88320u);
    }
    return ~c;
}
/* One more fixed-length READ(10) only after the preceding read completed.
   Use only the first eight map entries, never follow a partition chain. */
static int block46(void){
    unsigned i=scan45.id,l=scan45.block,end=R41(target[i].lastLba);
    const unsigned char *b=scan45.data;
    W41(vol[i].status,scan45.status);
    W41(vol[i].bytes,scan45.n);
    if(scan45.status||scan45.n!=512)return 0;
    I41(vol[i].blocks);
    unsigned sig=sig46(b);
    if(l==0){
        W41(vol[i].first,sig);
        if(sig==0x4552 && sig46(b+2)!=512)return 0;
        scan45.block=1;
    }else if(scan45.mdb){
        W41(vol[i].signature,sig);W41(vol[i].crc,crc46(b));
        W41(vol[i].valid,1);return 0;
    }else if(l==1 && sig!=0x504d){
        if(end==~0u)return 0;
        W41(vol[i].start,0);W41(vol[i].length,end+1);
        scan45.block=2;scan45.mdb=1;
    }else{
        unsigned count=be45(b+4),start=be45(b+8),size=be45(b+12);
        if(l==1)W41(vol[i].map,count);
        if(sig!=0x504d || count!=R41(vol[i].map) || count<l || count>end)return 0;
        if(!__builtin_memcmp(b+48,"Apple_HFS",10)){
            if(start<=count || start>end || size<3 || size-1>end-start)return 0;
            W41(vol[i].start,start);W41(vol[i].length,size);
            scan45.block=start+2;scan45.mdb=1;
        }else if(l<8 && l<count)scan45.block++;
        else return 0;
    }
    return scan45.block<=end;
}
