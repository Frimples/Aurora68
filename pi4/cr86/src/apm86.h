/* SPDX-License-Identifier: MPL-2.0
 * CR86: only called for Pi 4B discovery, after validating the FAT extents.
 * The SD thread owns the scratch block. No guest-controlled allocation.
 */
struct part86 { uint32_t start, count; int boot; };
enum route86 { R86_BAD=-1, R86_DISK=0, R86_VOLUME=1, R86_DRIVER=2 };
typedef int (*reader86)(int handle,uint32_t block,uint8_t *out);
static uint32_t be32_86(const uint8_t *p)
{
    return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
}
static int hfs86(const uint8_t *p)
{
    const char type[]="Apple_HFS";
    for(unsigned i=0;i<sizeof type;i++) if(p[i]!=(uint8_t)type[i])return 0;
    return 1;
}
/* Prefer a startup volume over an earlier data partition. A driver
 * descriptor retains whole-disk boot unless the user requests PiDisk.
 * A valid driver can serve non-HFS formats as well. */
static int scan86(reader86 readblk,int h,uint32_t blocks,int image,
                  struct part86 *part)
{
    static uint8_t buf[512] __attribute__((aligned(16)));
    *part=(struct part86){0};
    if(blocks<3 || !readblk(h,0,buf) || buf[0]!='E'||buf[1]!='R')return R86_BAD;
    if(!image && (buf[16]||buf[17]))return R86_DRIVER;
    if(buf[2]!=2 || buf[3])return R86_BAD;
    uint32_t limit=be32_86(buf+4);
    if(!limit)limit=blocks;
    if(limit>blocks || limit<3)return R86_BAD;
    uint32_t n=1;
    struct part86 best={0};
    for(uint32_t i=1;i<=n;i++){
        if(!readblk(h,i,buf)||buf[0]!='P'||buf[1]!='M')return R86_BAD;
        if(i==1)n=be32_86(buf+4);
        if(!n||n>=limit||n>256||be32_86(buf+4)!=n)return R86_BAD;
        if(!hfs86(buf+48))continue;
        uint32_t st=be32_86(buf+8),ct=be32_86(buf+12);
        if(st<=n||st>=limit||ct<3||ct>limit-st)return R86_BAD;
        if(!readblk(h,st+2,buf))return R86_BAD;
        if(buf[0]!='B'||buf[1]!='D')continue;
        if(!readblk(h,st,buf))return R86_BAD;
        int boot=buf[0]=='L' && buf[1]=='K';
        if(!best.count || (boot && !best.boot))best=(struct part86){st,ct,boot};
    }
    if(!best.count)return R86_DISK;
    *part=best;
    return R86_VOLUME;
}
