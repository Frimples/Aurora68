#include <stdint.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "apm86.h"
static uint8_t disk[512][512];
static int fault=-1,reads,runs;
static int rd(int handle,uint32_t n,uint8_t *out){
    assert(handle==8 && n<512); reads++;assert(reads<=1+3*256);
    if(n==(unsigned)fault)return 0;
    memcpy(out,disk[n],512);return 1;
}
static void be(uint8_t*p,uint32_t v){
    p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;
}
static void map(int n){
    memset(disk,0,sizeof disk);fault=-1;
    memcpy(disk[0],"ER",2);disk[0][2]=2;be(disk[0]+4,512);
    for(int i=1;i<=n;i++){
        memcpy(disk[i],"PM",2);be(disk[i]+4,n);
        memcpy(disk[i]+48,"Apple_Free",11);
    }
}
static void add(int i,int start,int n,int boot){
    uint8_t *p=disk[i];be(p+8,start);be(p+12,n);memcpy(p+48,"Apple_HFS",10);
    if(boot)memcpy(disk[start],"LK",2);
    memcpy(disk[start+2],"BD",2);
}
static void check(int img,int route,unsigned start,unsigned count,int boot){
    struct part86 v;reads=0;
    assert(scan86(rd,8,512,img,&v)==route);
    assert(v.start==start && v.count==count && v.boot==boot);runs++;
}
#define bad() check(0,R86_BAD,0,0,0)
int main(void){
    map(2);add(2,64,448,1);check(0,1,64,448,1);
    disk[0][17]=1;check(0,R86_DRIVER,0,0,0);check(1,1,64,448,1);
    disk[0][17]=0;
    int faults[]={0,1,2,64,66};
    for(unsigned i=0;i<5;i++){fault=faults[i];bad();}
    map(3);add(2,32,32,0);check(0,1,32,32,0);
    add(3,64,448,1);check(0,1,64,448,1);
    disk[3][57]='X';check(0,1,32,32,0);
    disk[34][0]=0;check(0,0,0,0,0);
    map(100);add(95,150,362,1);check(0,1,150,362,1);
    map(256);add(256,257,255,1);check(0,1,257,255,1);
    map(257);bad();
    map(2);add(2,64,449,1);bad();be(disk[2]+12,0);bad();
    be(disk[2]+12,2);bad();be(disk[2]+12,0xfffffffeu);bad();
    be(disk[2]+8,0xfffffff0u);be(disk[2]+12,100);bad();
    be(disk[2]+8,2);bad();
    map(2);add(2,64,448,1);disk[2][0]=0;bad();
    disk[2][0]='P';be(disk[2]+4,3);bad();
    map(2);add(2,64,448,1);be(disk[0]+4,513);bad();
    be(disk[0]+4,500);bad();be(disk[0]+4,0);check(0,1,64,448,1);
    disk[0][2]=4;bad();disk[0][2]=2;disk[0][0]=0;bad();
    printf("PASS %d checks for APM, drivers, partition choices, bounds, read failures\n",runs);
}
