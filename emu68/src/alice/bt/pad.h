/* Xbox controller input for Aurora68. SPDX-License-Identifier: GPL-2.0-only */
#ifndef AURORA_XBOX_PAD_H
#define AURORA_XBOX_PAD_H
#include <stdint.h>

enum { PAD_A, PAD_B, PAD_X, PAD_Y, PAD_LB, PAD_RB, PAD_VIEW, PAD_MENU,
       PAD_LS, PAD_RS, PAD_GUIDE, PAD_SHARE, PAD_P1, PAD_P2, PAD_P3, PAD_P4,
       PAD_UP, PAD_RIGHT, PAD_DOWN, PAD_LEFT, PAD_LUP, PAD_LRIGHT, PAD_LDOWN,
       PAD_LLEFT, PAD_RUP, PAD_RRIGHT, PAD_RDOWN, PAD_RLEFT, PAD_LT, PAD_RT, PAD_COUNT };
enum { AX_LX, AX_LY, AX_RX, AX_RY, AX_LT, AX_RT, AX_COUNT };
struct pad_state { uint32_t buttons; int32_t axis[AX_COUNT]; };
struct pad_field { uint16_t bit; uint8_t width, id, dest; int32_t lo, hi; };
struct pad_layout { unsigned n,rumble; uint64_t held; struct pad_field field[64]; };
enum { FIELD_AXIS=32, FIELD_HAT=40, FIELD_PADDLES=41 };

static inline void pad_bit(uint32_t *mask, unsigned b, int on)
{
    if (on) *mask |= 1u << b;
    else *mask &= ~(1u << b);
}

static inline void pad_hat(struct pad_state *s, unsigned hat)
{
    static const uint8_t dirs[] = {1,3,2,6,4,12,8,9};
    s->buttons &= ~(15u << PAD_UP);
    if (hat < 8) s->buttons |= (uint32_t)dirs[hat] << PAD_UP;
}

/* Bluetooth LE report maps use Desktop axes and often Simulation-page pedals.
   Each report ID has a separate bit cursor. Fields from other reports retain
   their last value, including Guide and Share. */
static inline int pad_field_dest(uint32_t usage)
{
    static const signed char buttons[] = {-1,PAD_A,PAD_B,-1,PAD_X,PAD_Y,-1,PAD_LB,PAD_RB,-1,-1,
                                          PAD_VIEW,PAD_MENU,PAD_GUIDE,PAD_LS,PAD_RS,PAD_SHARE};
    if ((usage >> 16) == 9 && (usage & 65535u) < sizeof buttons)
        return buttons[usage & 65535u];
    if (usage>=0x90015 && usage<=0x90018) return PAD_P1+usage-0x90015;
    switch (usage) {
    case 0x10030: return FIELD_AXIS+AX_LX;
    case 0x10031: return FIELD_AXIS+AX_LY;
    case 0x10032: return FIELD_AXIS+AX_RX;
    case 0x10035: return FIELD_AXIS+AX_RY;
    case 0x200c5: return FIELD_AXIS+AX_LT;
    case 0x200c4: return FIELD_AXIS+AX_RT;
    case 0x10039: return FIELD_HAT;
    case 0xc0224: return PAD_VIEW;
    case 0xc00b2: return PAD_SHARE;
    case 0xc0223: return PAD_GUIDE;
    case 0xc0081: return FIELD_PADDLES;
    default: return -1;
    }
}

static inline int pad_parse(struct pad_layout *out, const uint8_t *d, unsigned len)
{
    struct globals { uint32_t page, size, count; int32_t lo, hi; uint8_t id; } g={0}, stack[8];
    unsigned depth=0, game=0, consumer=0, saw_game=0, sp=0, used=0;
    unsigned force=0, output_bits=0, magnitude_bits=0;
    uint32_t usage[64], first=0, last=0;
    unsigned offset[256]={0};
    out->n=0; out->held=0; out->rumble=0;
    for (unsigned i=0; i<len;) {
        unsigned p=d[i++], n=p&3, type=(p>>2)&3, tag=p>>4;
        if (p==0xfe) { if (len-i<2 || d[i]>len-i-2) goto bad; i+=2+d[i]; continue; }
        if (n==3) n=4;
        if (len-i<n) goto bad;
        uint32_t v=0;
        for (unsigned b=0;b<n;b++) v|=(uint32_t)d[i++]<<(8*b);
        int32_t sv=(n==1)?(int8_t)v:(n==2)?(int16_t)v:(int32_t)v;
        if (type==1) {
            switch (tag) {
            case 0:g.page=v;break; case 1:g.lo=sv;break; case 2:g.hi=g.lo<0?sv:(int32_t)v;break;
            case 7:g.size=v;break; case 8:if (!v || v>255) goto bad; g.id=(uint8_t)v;break;
            case 9:g.count=v;break;
            case 10:if (sp==8) goto bad;stack[sp++]=g;break;
            case 11:if (!sp) goto bad;g=stack[--sp];break;
            }
        } else if (type==2) {
            uint32_t u=n==4?v:(g.page<<16)|v;
            if (tag==0) { if (used==64) goto bad; usage[used++]=u; }
            if (tag==1) first=u;
            if (tag==2) last=u;
        } else if (type==0) {
            if (tag==10) {
                depth++;
                if (!game && v==1 && used && (usage[0]==0x10005 || usage[0]==0x10004)) {
                    game=depth; saw_game=1;
                }
                if (!consumer && v==1 && used && usage[0]==0xc0001) consumer=depth;
                if (game && used && usage[0]==0xf0021 && g.id==3) force=depth;
            }
            if (tag==12) { if (!depth) goto bad; if (game==depth) game=0; if (consumer==depth) consumer=0; if (force==depth) force=0; depth--; }
            if (tag==9 && g.id==3) {
                if (g.size>32 || g.count>512 || output_bits>4096) goto bad;
                if (force && used && usage[0]==0xf0070 && output_bits==8 && g.size==8 && g.count==4 && g.hi==100) magnitude_bits=32;
                output_bits+=g.count*g.size;
            }
            if (tag==8) {
                if (g.count>4096 || g.size>32 || offset[g.id]+g.size*g.count>65535) goto bad;
                for (unsigned j=0;(game || consumer) && (v&7)==2 && j<g.count;j++) {
                    uint32_t u=j<used?usage[j]:(first && last>=first && j-used<=last-first)?first+j-used:used?usage[used-1]:0;
                    int dest=pad_field_dest(u);
                    if (!game && (u>>16)!=12) continue;
                    if (dest==FIELD_PADDLES && (!game || g.size!=4)) continue;
                    if (dest<0 || !g.size || g.size>16 || g.hi<=g.lo) continue;
                    if (out->n==64) goto bad;
                    out->field[out->n++]=(struct pad_field){offset[g.id]+j*g.size,g.size,g.id,dest,g.lo,g.hi};
                }
                offset[g.id]+=g.count*g.size;
            }
            used=0; first=last=0;
        }
    }
    if (saw_game && !depth && !sp) { out->rumble=output_bits==64 && magnitude_bits==32; return out->n!=0; }
bad:
    out->n=0;
    return 0;
}

static inline int pad_le(struct pad_layout *map, struct pad_state *s, unsigned id,
                  const uint8_t *d, unsigned len)
{
    struct pad_state next=*s;
    uint64_t held=map->held;
    unsigned matched=0;
    for (unsigned i=0;i<map->n;i++) {
        const struct pad_field *f=&map->field[i];
        if (f->id!=id) continue;
        if ((unsigned)f->bit+f->width>len*8) return 0;
        matched++;
        unsigned raw=0;
        for (unsigned j=0;j<f->width;j++) {
            unsigned b=f->bit+j;
            raw|=((d[b/8]>>(b%8))&1u)<<j;
        }
        int32_t value=(int32_t)raw;
        if (f->lo<0 && (raw & (1u<<(f->width-1)))) value-=(int32_t)(1u<<f->width);
        if (f->dest==FIELD_HAT) pad_hat(&next,(unsigned)(value-f->lo));
        else if (f->dest==FIELD_PADDLES) {
            for (unsigned j=0;j<4;j++) pad_bit(&next.buttons,PAD_P1+j,raw&(1u<<j));
        }
        else if (f->dest<FIELD_AXIS) {
            if (value) held|=UINT64_C(1)<<i;
            else held&=~(UINT64_C(1)<<i);
        }
        else {
            if (value<f->lo) value=f->lo;
            if (value>f->hi) value=f->hi;
            unsigned axis=f->dest-FIELD_AXIS;
            int32_t range=axis<4?65535:1023;
            next.axis[axis]=(int32_t)(((int64_t)value-f->lo)*range/((int64_t)f->hi-f->lo))-(axis<4?32768:0);
        }
    }
    if (matched) {
        uint32_t assigned=0, pressed=0;
        for (unsigned i=0;i<map->n;i++) if (map->field[i].dest<FIELD_AXIS) {
            uint32_t mask=1u<<map->field[i].dest;
            assigned|=mask;
            if ((held>>i)&1u) pressed|=mask;
        }
        next.buttons=(next.buttons&~assigned)|pressed;
        map->held=held; *s=next;
    }
    return matched!=0;
}

/* Classic HIDP Xbox One S and Elite input reports. len excludes report ID. */
static inline int pad_classic(struct pad_state *s, unsigned id, const uint8_t *p, unsigned n, int *guide_report)
{
    if (id==2 && n>=1) { *guide_report=1; pad_bit(&s->buttons,PAD_GUIDE,p[0]&1); return 1; }
    if (id!=1 || (n!=15 && n!=16 && n!=18 && n!=19 && n!=32 && n!=38 && n!=54)) return 0;
    for (unsigned i=0;i<6;i++) {
        int v=p[2*i]|(p[2*i+1]<<8);
        s->axis[i]=i<4?v-32768:v>1023?1023:v;
    }
    pad_hat(s,(unsigned)p[12]-1);
    unsigned a=p[13], b=p[14];
    static const uint8_t old[]={PAD_A,PAD_B,PAD_X,PAD_Y,PAD_LB,PAD_RB,PAD_VIEW,PAD_MENU};
    if (n==15) {
        for (unsigned i=0;i<8;i++) pad_bit(&s->buttons,old[i],a&(1u<<i));
        pad_bit(&s->buttons,PAD_LS,b&1); pad_bit(&s->buttons,PAD_RS,b&2);
    } else {
        static const uint8_t mask[]={1,2,8,16,64,128};
        for (unsigned i=0;i<6;i++) pad_bit(&s->buttons,old[i],a&mask[i]);
        pad_bit(&s->buttons,PAD_VIEW,(b&4)||(p[15]&1)); pad_bit(&s->buttons,PAD_MENU,b&8);
        if (!*guide_report) pad_bit(&s->buttons,PAD_GUIDE,b&16);
        pad_bit(&s->buttons,PAD_LS,b&32); pad_bit(&s->buttons,PAD_RS,b&64);
        unsigned idx=n==54?32:n==38?16:n==19?18:0;
        unsigned profile=n==54?34:n==38?18:16;
        if (idx) for (unsigned i=0;i<4;i++) pad_bit(&s->buttons,PAD_P1+i,!p[profile] && (p[idx]&(1u<<i)));
    }
    return 1;
}
#endif
