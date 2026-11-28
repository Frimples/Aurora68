/* Replay only synthetic key material, including an early and duplicate peer packet. */
#define main old_suite_main
#include "bt_report_test.c"
#undef main
#include <assert.h>

static const uint8_t fixture[16] = "bench test only";
const uint8_t *psmac_bt_host_irk(void) { return fixture; }

static void exchange(int xbox, int accepted)
{
    memset(&H, 0, sizeof H);
    H.io = &io;
    H.state = BT_READY;
    H.nfound = 1;
    strcpy(H.found[0].name, xbox ? "Xbox Wireless Controller" : "Test Mouse");
    H.found[0].le = 1;
    H.found[0].addr[0] = 5;
    H.bdaddr[0] = 6;
    struct bt_conn *c = &H.conn[0];
    c->le = c->used = c->pairing = 1;
    c->addr[0] = 5;
    smp_start(&H,c);
    assert(c->l.preq[5] == (xbox ? 2 : 0));
    unsigned q = H.aq_tail;
    assert(bt_pair(&H,c->addr) == 0 && H.aq_tail == q && c->l.smp == SM_REQ);
    c->l.pres[5] = accepted ? 2 : 0;
    c->l.rdist = 3;
    uint8_t enc[17] = {6}, master[11] = {7}, identity[17] = {8}, addr[8] = {9,0,5};
    smp_in(&H,c,enc,sizeof enc);
    assert(c->l.got == 0 && H.aq_tail == q);
    c->l.smp = SM_KEYS;
    c->encrypted = 1;
    smp_in(&H,c,enc,sizeof enc); smp_in(&H,c,master,sizeof master);
    smp_in(&H,c,identity,sizeof identity);
    assert(H.aq_tail == q && c->l.smp == SM_KEYS);
    smp_in(&H,c,addr,sizeof addr);
    assert(c->l.smp == SM_DONE && c->l.g == G_MTU);
    if (xbox && accepted) {
        const uint8_t *key = H.aclq[q++ % BT_ACLQ], *id = H.aclq[q++ % BT_ACLQ];
        assert(le16(key+7)==CID_SMP && key[9]==8 && !memcmp(key+10,fixture,16));
        assert(le16(id+7)==CID_SMP && id[9]==9 && id[10]==0 && !memcmp(id+11,H.bdaddr,6));
    }
    assert(H.aq_tail == q+1 && le16(H.aclq[q%BT_ACLQ]+7)==CID_ATT);
    smp_in(&H,c,addr,sizeof addr);
    assert(H.aq_tail == q+1);
}
int main(void)
{
    exchange(1,1); exchange(1,0); exchange(0,1);
    puts("PASS encrypted negotiated identity, peer decline, ordinary mouse, duplicate pairing and packet ordering");
}
