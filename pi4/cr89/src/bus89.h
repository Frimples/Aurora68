/* SPDX-License-Identifier: MPL-2.0
 * Core 2 owns the wire. Core 0 holds the guest before its first
 * instruction. No concurrent normal polling or disk/CRT traffic here.
 * Only ROM and RAM reads, VIA configuration and normal ADB Talks. */
#include "mode89.h"
extern void sprintf(char *,const char *,...);
extern void psmac_console_page(const char (*)[65],int);
static unsigned round89,finished89,last89bus;
static char result89[13][65];
static void check89bus(void){
    if(!__atomic_load_n(&go89,__ATOMIC_ACQUIRE) || finished89 ||
       (round89 && now()-last89bus<10000000u))return;
    ++round89;
    unsigned start=now(),sum=0,want=0,v=0,w=0,rom=0,ram=0,bad=0;
    unsigned keyboard89=0,mouse89=0,via=0,talks=0;
    const char *phase="link";
    int ok=0;
    kprintf("[BUS89] run %u physical SE test starting, guest held\n",round89);
    if(!se07_claimed)live_init();
    if(!se07_ready || !running() || !status("CHECK89"))goto out;
    phase="VIA";
    if(round89==1 && !begin_adb())goto out;
    if(!get(2,&v) || v!=48 || !get(11,&v) || v!=12)goto out;
    via=1;
    /* The first ROM access clears overlay. io() records this transition
       for the same native RAM mapping used by normal SE services. */
    phase="ROM";
    for(unsigned off=0;off<0x40000;off+=2){
        if(!io(0x400000u+off,2,1,&v))goto out;
        rom++;
        if(off<4)want=(want<<16)|v;else sum+=v;
        if(!(off&511u)){
            if(!io(0x400000u+off,2,1,&w))goto out;
            if(v!=w)bad++;
        }
    }
    phase="RAM";
    for(unsigned i=0;i<512;i++){
        unsigned a=VIDEO+2*((i*157u)%10944u);
        if(!access_panel(a,2,1,&v)||!access_panel(a,2,1,&w))goto out;
        ram++;if(v!=w)bad++;
    }
    phase="ADB";
    for(unsigned i=0;i<16;i++){
        unsigned key=i&1;
        DSET(dbus.dev, key?2:3);
        int r=talk(key?44:60,&v);
        if(r<0){d_fail(D_TALK);goto out;}
        talks++;
        if(r){if(key)keyboard89++;else mouse89++;}
        delay(2000);
    }
    phase="checksum";
    if(!want || want!=sum || bad)goto out;
    phase="complete";ok=1;
out:
    if(!ok && !DGET(dbus.fault))d_fail(D_COMPARE);
    unsigned elapsed=now()-start;
    if(!ok && se07_ready)stop_link();
    char (*l)[65]=result89;
#ifdef D23_SIM
    sprintf(l[0],"CR89 MODEL SE bus check %u (emulated)",round89);
#else
    sprintf(l[0],"CR89 Macintosh SE physical bus check %u",round89);
#endif
    sprintf(l[1],"Link %s  SE09 CRT %u  SE10 SCSI %u",via?"ready":"check",cap55,R41(stream67));
    sprintf(l[2],"GPCLK target 129.6 MHz, registers %s",running()?"match":"FAIL");
    sprintf(l[3],"ROM words %u/131072  sum %08x vs %08x",rom,sum,want);
    sprintf(l[4],"RAM pairs %u/512  ROM+RAM repeat errors %u",ram,bad);
    sprintf(l[5],"VIA config readback %s  ADB polls %u/16",via?"OK":"FAIL",talks);
    sprintf(l[6],"Valid ADB packets: keyboard %u  mouse %u",keyboard89,mouse89);
    sprintf(l[7],"No packets can mean idle or absent. Move mouse for loop.");
    sprintf(l[8],"%s stage=%s fault=%u elapsed=%u us",ok?"PASS":"FAIL",phase,DGET(dbus.fault),elapsed);
    sprintf(l[9],"Guest held. Remove buscheck from cmdline.txt to boot.");
    for(int i=0;i<10;i++)kprintf("[BUS89] %s\n",l[i]);
    psmac_console_page((const char (*)[65])l,10);
    if(round89==1)__atomic_store_n(&report89,1,__ATOMIC_RELEASE);
    last89bus=now();
    finished89=!ok || request89!=2;
}
