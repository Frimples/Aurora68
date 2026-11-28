/* Replay real report maps and known input packets; no Bluetooth hardware needed. */
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "pad.h"
static void test_descriptor(const char *file,int elite,int series)
{
    FILE *f=fopen(file,"rb"); assert(f);
    uint8_t desc[1024]; size_t n=fread(desc,1,sizeof desc,f); fclose(f);
    struct pad_layout m={0}; struct pad_state s={0};
    assert(pad_parse(&m,desc,n));
    uint8_t body[64]={0};
    body[1]=128; body[3]=128; body[5]=128; body[7]=128; /* centered sticks */
    body[8]=255; body[9]=3; body[12]=2; body[13]=1; body[15]=1;
    assert(pad_le(&m,&s,1,body,sizeof body));
    assert(s.axis[0]==0 && s.axis[1]==0 && s.axis[2]==0 && s.axis[3]==0);
    assert(s.axis[4]==1023 && s.axis[5]==0);
    assert((s.buttons&((1u<<PAD_UP)|(1u<<PAD_RIGHT)|(1u<<PAD_A)))==((1u<<PAD_UP)|(1u<<PAD_RIGHT)|(1u<<PAD_A)));
    if (series) assert(s.buttons&(1u<<PAD_SHARE));
    if (elite) {
        body[18]=5;assert(pad_le(&m,&s,1,body,sizeof body));
        assert((s.buttons&(15u<<PAD_P1))==(5u<<PAD_P1));
    }
    assert(m.rumble); /* Four 0..100 motors, 64-bit PID report */
    struct pad_state before=s;
    assert(!pad_le(&m,&s,1,body,4) && !memcmp(&s,&before,sizeof s));
    memset(body,0,sizeof body);
    assert(pad_le(&m,&s,1,body,sizeof body));
    assert(s.buttons==0 && s.axis[0]==-32768 && s.axis[4]==0);
    printf("PASS %s, %u mapped fields\n",file,m.n);
}
int main(int argc,char **argv)
{
    assert(argc==4);
    test_descriptor(argv[1],0,1); test_descriptor(argv[2],1,0); test_descriptor(argv[3],0,0);
    uint8_t p[54]={0}; struct pad_state s={0}; int separate=0;
    p[13]=4; assert(pad_classic(&s,1,p,15,&separate) && (s.buttons&(1<<PAD_X)));
    p[13]=8; assert(pad_classic(&s,1,p,16,&separate) && (s.buttons&(1<<PAD_X)));
    p[0]=1; assert(pad_classic(&s,2,p,1,&separate));
    p[0]=0; pad_classic(&s,1,p,16,&separate); assert(s.buttons&(1<<PAD_GUIDE));
    assert(pad_classic(&s,2,p,1,&separate) && !(s.buttons&(1<<PAD_GUIDE)));
    p[32]=9; assert(pad_classic(&s,1,p,54,&separate) && ((s.buttons>>PAD_P1)&15)==9);
    assert(!pad_classic(&s,1,p,3,&separate));
    puts("PASS Classic compact, extended, Guide, Elite paddle and short packets");
}
