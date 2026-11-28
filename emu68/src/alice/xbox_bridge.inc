/* Included by alice_psmac.c, beside the existing keyboard-source merger.
   The slot window uses native big-endian 32-bit words on both processors. */
struct xbox_window {
    uint32_t magic, version, sequence, connected, buttons;
    int32_t axis[6];
    uint32_t revision, enabled, threshold, binding[PAD_COUNT];
    uint32_t rumble_seq,rumble_done,motors,duration,rumble_result,extension_ready;
};
static volatile struct xbox_window *xwin;
static struct pad_state xs;
static int xbox_owner=-1;
static uint32_t xbox_revision;

static void xbox_keys(void)
{
    uint8_t report[8]={0};
    unsigned count=2;
    if (xwin->enabled==1 && xbox_owner>=0) {
        unsigned z=xwin->threshold;
        if (z<5 || z>90) z=35;
        int bound=(int)(z*32768/100);
        uint32_t down=xs.buttons;
        for (unsigned i=0;i<2;i++) {
            unsigned base=i?PAD_RUP:PAD_LUP;
            int x=xs.axis[2*i], y=xs.axis[2*i+1];
            pad_bit(&down,base,y < -bound); pad_bit(&down,base+1,x > bound);
            pad_bit(&down,base+2,y > bound); pad_bit(&down,base+3,x < -bound);
        }
        pad_bit(&down,PAD_LT,xs.axis[AX_LT]>=512);
        pad_bit(&down,PAD_RT,xs.axis[AX_RT]>=512);
        for (unsigned i=0;i<PAD_COUNT;i++) {
            unsigned key=xwin->binding[i];
            if (!(down&(1u<<i)) || key<4 || key>231) continue;
            if (key>=224) { report[0]|=1u<<(key-224); continue; }
            unsigned j=2;
            while (j<count && report[j]!=key) j++;
            if (j==count && count<8) report[count++]=(uint8_t)key;
        }
    }
    inm_kb_set(kb_src[ALICE_SRC_PAD], report);
    kb_merge_apply();
}

void psmac_xbox_report(int slot, const struct pad_state *state)
{
    if (!xwin || (xbox_owner>=0 && xbox_owner!=slot) || (!state && xbox_owner!=slot)) return;
    xbox_owner=state?slot:-1;
    xs=state?*state:(struct pad_state){0};
    xwin->sequence++;
    __asm__ volatile("dmb ish" ::: "memory");
    xwin->connected=state!=0;
    xwin->buttons=xs.buttons;
    for (unsigned i=0;i<6;i++) xwin->axis[i]=xs.axis[i];
    __asm__ volatile("dmb ish" ::: "memory");
    xwin->sequence++;
    if (!(xwin->revision&1u)) xbox_keys();
}

void psmac_xbox_poll(void)
{
    if (!xwin) return;
    uint32_t rev=xwin->revision;
    if (!(rev&1u) && rev!=xbox_revision) {
        __asm__ volatile("dmb ish" ::: "memory");
        xbox_revision=rev;
        xbox_keys();
    }
    uint32_t request=xwin->rumble_seq;
    if (request!=xwin->rumble_done) {
        extern int psmac_bt_xbox_rumble(int,uint32_t,unsigned);
        __asm__ volatile("dmb ish" ::: "memory");
        int result=xbox_owner<0 ? -1 : psmac_bt_xbox_rumble(xbox_owner,xwin->motors,xwin->duration);
        xwin->rumble_result=(uint32_t)result;
        __asm__ volatile("dmb ish" ::: "memory");
        xwin->rumble_done=request;
    }
}
