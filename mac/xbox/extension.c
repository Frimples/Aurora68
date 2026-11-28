#include "profile.h"

static volatile WindowData *window_address(void)
{
    return (volatile WindowData *)(*(volatile uint8_t *)0xcb2 ? 0xf9051800UL : 0x00951800UL);
}
static void boot_note(const char *s)
{
    unsigned long base=*(volatile uint8_t *)0xcb2?0xf9000000UL:0x00900000UL;
    if (*(volatile uint32_t *)base!='PSMB') return;
    volatile uint32_t *m=(volatile uint32_t *)(base+0x1000);
    if (m[0]!=m[1]) return;
    unsigned n=0; while (s[n]) n++;
    *(volatile uint16_t *)(m+2)=2; m[7]=(uint32_t)s; m[8]=n;
    uint32_t seq=m[0]+1; m[0]=seq;
    for (unsigned i=0;i<200000 && m[1]!=seq;i++) {}
}
void XboxInit(void)
{
    INTEGER ref;
    if (OpenDriver((const unsigned char *)"\010.PiInput",&ref)) return;
    volatile WindowData *w=window_address();
    if (w->state.magic!='XPAD' || w->state.version!=1) { boot_note("Xbox Input: controller firmware missing"); return; }
    Profile p;
    defaults(&p); profile_io(&p,0); apply_profile(w,&p);
    ((volatile uint32_t *)w)[49]='XINI';
    boot_note("Xbox Input: ready");
}
