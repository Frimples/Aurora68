/* CR43. PL011: manually assert active-low nRTS for short, serialized
   Reset and Read Local Version exchanges only. Leave pin routing alone.
   Restore both hardware handshake bits before longer events/patch data. */
#ifndef RTS43_H
#define RTS43_H
static inline unsigned control43(unsigned gated, unsigned original, unsigned op)
{
    if (!gated) return original;
    return op == 0x0c03 || op == 0x1001 ? 0x0b01u : 0xc301u;
}
#endif
