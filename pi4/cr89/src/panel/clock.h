/* BCM2711 only. Linux clk-bcm2835 register definitions. No ANA1 doubling.
 * 648/54 is integral, so any nonzero 20-bit fraction is inexact. */
static int exact(void)
{
    unsigned c=cm(0x1120), d=cm(0x1520), n=c&1023, p=(c>>12)&7, k=d&255;
    return (cm(0x114)&1024) && !(cm(0x108)&0xc0) && (c&0x30000)==0x20000 &&
           !(d&256) && p && k && !(cm(0x1220)&0xfffff) && n==12*p*k;
}
static int running(void)
{
    return exact() && (cm(0x74)&0xffffff)==0x5000 && (cm(0x70)&0x7ff)==0x95;
}
static int setup_gpclk(void)
{
    if (!exact()) return 0;
    setcm(0x70,0x5a000020); delay(100);
    if (cm(0x70)&0x90) return 0;
    setcm(0x74,0x5a005000); delay(10);
    if ((cm(0x74)&0xffffff)!=0x5000 || !exact()) return 0;
    setcm(0x70,0x5a000015); delay(100);
    return running();
}
