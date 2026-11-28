/* Runs on the Bluetooth service core. Return 0 when queued, -1 when
   unsupported/disconnected, or -2 if the link cannot accept a write now. */
int bt_xbox_rumble(struct bt_host *h,int slot,uint32_t motors,unsigned ticks)
{
    if (slot<0 || slot>=BT_MAXCONN) return -1;
    struct bt_conn *c=&h->conn[slot];
    if (!c->used || !c->hid_up) return -1;
    if (h->aq_tail-h->aq_head>=BT_ACLQ) return -2;
    uint8_t body[8]={15,0,0,0,0,0,0,0};
    for (unsigned i=0;i<4;i++) {
        unsigned v=(motors>>(24-8*i))&255u;
        body[1+i]=(uint8_t)(v>100?100:v);
    }
    body[5]=(uint8_t)(ticks>100?100:ticks);
    if (!ticks) for (int i=1;i<=4;i++) body[i]=0;
    if (c->le) {
        struct bt_le *l=&c->l;
        if (!l->pad_map.rumble || l->g!=G_UP) return -1;
        for (unsigned i=0;i<l->nchr;i++) {
            if (l->chr_uuid[i]!=U_REPORT || l->rep_id[i]!=3 || l->rep_type[i]!=2) continue;
            unsigned prop=l->chr_props[i];
            if (!(prop&12)) return -1;
            if (l->pad_write_pending) return -2;
            uint8_t cmd[11];
            cmd[0]=(prop&4)?0x52:0x12;
            put16(cmd+1,l->chr_vh[i]); mcpy(cmd+3,body,8);
            l->pad_write_pending=cmd[0]==0x12;
            att_send(h,c,cmd,sizeof cmd);
            return 0;
        }
        return -1;
    }
    if (!c->l.classic_pad || c->ch[1].state!=CH_OPEN) return -1;
    uint8_t hid[10]={0xa2,3};
    mcpy(hid+2,body,8); l2_send(h,c,c->ch[1].rcid,hid,sizeof hid);
    return 0;
}
