/* System 7 game interface. Call XboxInput() at use time if the application
   changes Macintosh addressing mode. Buttons 0..19 are ordered as in pad.h. */
#ifndef SYSTEM7_XBOX_INPUT
#define SYSTEM7_XBOX_INPUT
#include <Multiverse.h>
#include <stdint.h>
typedef struct { uint32_t magic, version, sequence, connected, buttons;
                 int32_t axis[6]; } XboxState;
static inline volatile XboxState *XboxInput(void)
{
    INTEGER ref;
    if (OpenDriver((const unsigned char *)"\010.PiInput",&ref)) return 0;
    volatile uint32_t *w=(volatile uint32_t *)(*(volatile uint8_t *)0xcb2 ? 0xf9051800UL : 0x00951800UL);
    return w[0]=='XPAD' && w[1]==1 && w[49]=='XINI' ? (volatile XboxState *)w : 0;
}
static inline int XboxRead(volatile XboxState *w, XboxState *out)
{
    if (!w || !out) return 0;
    for (int tries=0;tries<4;tries++) {
        uint32_t before=w->sequence;
        if (before&1) continue;
        XboxState v=*w;
        if (w->sequence==before) { *out=v; return v.connected!=0; }
    }
    return 0;
}
/* Four motor strengths from 0 to 100. Duration is in 10 ms units (max 100).
   Returns a request token. Result is 0 when queued by the radio, -1 for
   unsupported/disconnected, -2 when busy. A request is not a motor acknowledgement. */
typedef struct { uint32_t request,done,motors,duration; int32_t result; } XboxOutput;
static inline volatile XboxOutput *XboxOutputPort(volatile XboxState *w)
{
    return (volatile XboxOutput *)((volatile uint32_t *)w+44);
}
static inline uint32_t XboxRumble(volatile XboxState *w,uint8_t lt,uint8_t rt,uint8_t low,uint8_t high,unsigned ticks)
{
    if (!w || !w->connected) return 0;
    volatile XboxOutput *o=XboxOutputPort(w);
    if (o->request!=o->done) return 0;
    uint32_t token=o->request+1;
    if (!token) token=1;
    o->motors=((uint32_t)lt<<24)|((uint32_t)rt<<16)|((uint32_t)low<<8)|high;
    o->duration=ticks>100?100:ticks; o->request=token;
    return token;
}
#endif
