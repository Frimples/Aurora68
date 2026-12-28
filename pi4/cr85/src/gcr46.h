#include "goal49.h"
/* MPL-2.0. Accept only a matching track, side, sector and density. 12 tag bytes, 512 data
 * bytes, and three rolling sums. Validate the whole field before publishing. */
static struct {
    unsigned char lut[256],header[7],data[706],plain[524];
    unsigned sync,part,n,count;
} field46;
static void prep46(void){
    static const unsigned char table[64]={
    0x96, 0x97, 0x9a, 0x9b, 0x9d, 0x9e, 0x9f, 0xa6, 0xa7, 0xab, 0xac, 0xad, 0xae, 0xaf, 0xb2, 0xb3,
    0xb4, 0xb5, 0xb6, 0xb7, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf, 0xcb, 0xcd, 0xce, 0xcf, 0xd3,
    0xd6, 0xd7, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf, 0xe5, 0xe6, 0xe7, 0xe9, 0xea, 0xeb, 0xec,
    0xed, 0xee, 0xef, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};
    for(unsigned i=0;i<256;i++)field46.lut[i]=255;
    for(unsigned i=0;i<64;i++)field46.lut[table[i]]=i;
}
static int decode46(void){
    unsigned char *v=field46.data,*d=field46.plain;
    if(v[704]!=0xde||v[705]!=0xaa)return 0;
    for(unsigned j=0;j<704;j++){
        v[j]=field46.lut[v[j]];
        if(v[j]>63)return 0;
    }
    if(*v++!=tracks50.seen)return 0;
    unsigned a=0,b=0,c=0;
    for(unsigned j=0;j<524;){
        unsigned hi=*v++;
        c=((c<<1)|(c>>7))&255;
        unsigned x=(*v++|((hi<<2)&192))^c;
        *d++=x;j++;
        a+=x+(c&1);
        x=(*v++|((hi<<4)&192))^(a&255);
        *d++=x;j++;
        b+=x+(a>>8);a&=255;
        if(j<524){
            x=(*v++|((hi<<6)&192))^(b&255);
            *d++=x;j++;
            c=(c+x+(b>>8))&255;
        }
        b&=255;
    }
    return v==field46.data+700 && v[0]==((a>>6)<<4|((b>>6)<<2)|(c>>6)) &&
           v[1]==(a&63) && v[2]==(b&63) && v[3]==(c&63);
}
static int nib46(unsigned x){
    field46.sync=((field46.sync<<8)|x)&0xffffffu;
    if(field46.sync==0xd5aa96){
        field46.part=1;field46.n=0;I41(fd.marks);return 0;
    }
    switch(field46.part){
    case 1:{
        unsigned char *h=field46.header;
        h[field46.n++]=x;
        if(field46.n!=7)break;
        field46.part=0;
        for(unsigned j=0;j<5;j++){
            h[j]=field46.lut[h[j]];
            if(h[j]>63)return 0;
        }
        if(h[5]!=0xde||h[6]!=0xaa||(h[0]^h[1]^h[2]^h[3])!=h[4])return 0;
        W41(fd.track,h[0]|((h[2]&1)<<6));W41(fd.side,h[2]>>5);
        W41(fd.sector,h[1]);W41(fd.format,h[3]);I41(fd.headers);
        if(h[0]==(goal49.track&63) && h[2]==((goal49.side<<5)|(goal49.track>>6)) &&
           (h[1]==goal49.sector || (goal49.managed && !goal49.detect && h[1]<12u-goal49.track/16u)) && (goal49.detect || 1u+(h[3]>>5)==goal49.sides)){
            tracks50.matched51|=1u<<h[1];
            if(batch82.count){
                unsigned j=h[1]-batch82.first;
                if(j>=batch82.count || !(batch82.pending&(1u<<j)))return 0;
                batch82.index=j;
                if(tracks50.phase61==1)return 2;
                tracks50.seen=h[1];field46.part=2;field46.n=0;break;
            }
            if(h[1]!=goal49.sector){
                unsigned k=tracks50.lba-goal49.sector+h[1];
                /* Long non-target fields blind the search for ~11 ms each.
                 * Only spend time on new sectors during the initial pass. */
                unsigned ahead=k-tracks50.base77;
                int prefetch=tracks50.write61 && ahead<16 && k>tracks50.lba &&
                    k-tracks50.lba<R41(st.offered51) && !(tracks50.have77&(1u<<ahead)) &&
                    !goal49.retry && tracks50.phase61!=1;
                if(k>=1600 || (!prefetch && (tracks50.valid[k] || !tracks50.extra51))){
                    tracks50.skipped51++;return 0;
                }
            }
            if(tracks50.write61 && tracks50.phase61==1 && h[1]==goal49.sector)
                return 2; /* matching verified address, immediately splice data */
            tracks50.seen=h[1];field46.part=2;field46.n=0;
        }
        break;
    }
    case 2:
        if(field46.sync==0xd5aaad){field46.part=3;field46.n=0;I41(fd.attempts);}
        else if(++field46.n>64)field46.part=0;
        break;
    case 3:
        field46.data[field46.n++]=x;
        if(field46.n==706){
            field46.part=0;
            if(!decode46()){I41(fd.bad);if(goal49.managed)I41(st.retries);return 0;}
            tracks50.decoded51|=1u<<tracks50.seen;
            if(batch82.count)return 1;
            if(tracks50.seen!=goal49.sector){
                unsigned k=tracks50.lba-goal49.sector+tracks50.seen;
                if(goal49.managed && !goal49.detect && k<800*goal49.sides && k<1600){
                    if(tracks50.write61){
                        unsigned a=k-tracks50.base77;
                        if(a<16){__builtin_memcpy(tracks50.tags77[a],field46.plain,12);tracks50.have77|=1u<<a;}
                        return 0;
                    }
                    __builtin_memcpy(tracks50.data[k],field46.plain+12,512);
                    tracks50.valid[k]=1;I41(st.fdExtra50);
                }
                return 0;
            }
            W41(fd.signature,sig46(field46.plain+12));W41(fd.crc,crc46(field46.plain+12));
            return 1;
        }
    }
    return 0;
}
