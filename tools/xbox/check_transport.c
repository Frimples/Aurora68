/* Build with -I<checkout>/tools -I<checkout>/emu68/src/alice/bt. */
#define main baseline_suite
#include "bt_report_test.c"
#undef main
#include <assert.h>
static int linked=-1, released;
static struct pad_state delivered;
static void observe(int slot,const struct pad_state *v)
{
    linked=slot;
    if (v) delivered=*v; else released++;
}
int main(void)
{
    assert(baseline_suite()==0);
    memset(&H,0,sizeof H); H.io=&io; io.pad=observe;
    struct bt_conn *c=&H.conn[1];
    c->used=1;c->handle=0x72;c->hid_up=1;c->l.classic_pad=1;
    c->ch[1].state=CH_OPEN;c->ch[1].rcid=0x45;
    uint8_t msg[17]={0xa1,1}; msg[15]=1;
    nkb=nms=0; hid_in(&H,c,msg,sizeof msg);
    assert(linked==1 && (delivered.buttons&1) && nkb==0 && nms==0);
    assert(bt_xbox_rumble(&H,1,0x01020304u,25)==0);
    assert(!memcmp(H.aclq[0]+9,(uint8_t[]){0xa2,3,15,1,2,3,4,25,0,0},10));
    disconnect(0x72); assert(released==1 && !c->used);
    c->used=1;c->hid_up=1;c->le=1;c->l.g=G_UP;c->l.nchr=1;
    c->l.chr_uuid[0]=U_REPORT;c->l.chr_vh[0]=0x35;c->l.rep_id[0]=3;
    c->l.rep_type[0]=2;c->l.chr_props[0]=8;c->l.pad_map.rumble=1;
    H.aq_head=H.aq_tail=0;
    assert(bt_xbox_rumble(&H,1,0x00ffff01,255)==0 && c->l.pad_write_pending);
    assert(!memcmp(H.aclq[0]+9,(uint8_t[]){0x12,0x35,0,15,0,100,100,1,100,0,0},11));
    assert(bt_xbox_rumble(&H,1,0,0)==-2);
    c->l.chr_props[0]=0;c->l.pad_write_pending=0;
    assert(bt_xbox_rumble(&H,1,0,0)==-1);
    puts("PASS controller routing, disconnect, Classic/LE rumble lengths, bounds and busy handling");
}
