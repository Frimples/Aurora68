#include "XboxInput.h"
#include "pad.h"

/* Two alternating records. A failed save leaves the preceding profile usable. */
typedef struct { uint32_t magic, generation; uint8_t enabled, threshold;
                 uint8_t key[PAD_COUNT]; uint32_t checksum; } Profile;
typedef struct { XboxState state; uint32_t revision,enabled,threshold,key[PAD_COUNT]; } WindowData;
_Static_assert(sizeof(XboxState)==44 && sizeof(Profile)==44,"wire layout");
static uint32_t fingerprint(const Profile *p)
{
    const uint8_t *s=(const uint8_t *)p;
    uint32_t h=2166136261u;
    for (unsigned i=0;i<sizeof(Profile)-4;i++) h=(h^s[i])*16777619u;
    return h;
}
static void defaults(Profile *p)
{
    *p=(Profile){.magic='Xpf1',.enabled=1,.threshold=35};
    p->key[PAD_A]=44; p->key[PAD_B]=41; p->key[PAD_MENU]=40;
    for (unsigned i=0;i<4;i++) {
        const uint8_t arrows[4]={82,79,81,80};
        p->key[PAD_UP+i]=p->key[PAD_LUP+i]=arrows[i];
    }
}
static int profile_io(Profile *p,int save)
{
    static const unsigned char name[]="\020Xbox Input Prefs";
    INTEGER vol,file;
    int32_t dir;
    if (FindFolder(-1,'pref',save,&vol,&dir)) return 0;
    OSErr err=HOpen(vol,dir,name,save?3:1,&file);
    if (save && err==-43 && !HCreate(vol,dir,name,'Xpad','pref')) err=HOpen(vol,dir,name,3,&file);
    if (err) return 0;
    Profile slot; int latest=-1; uint32_t gen=0;
    for (int i=0;i<2;i++) {
        LONGINT size=sizeof slot;
        if (SetFPos(file,1,i*sizeof slot) || FSRead(file,&size,&slot) || size!=sizeof slot) continue;
        if (slot.magic!='Xpf1' || slot.enabled>1 || slot.threshold<5 || slot.threshold>90 ||
            slot.checksum!=fingerprint(&slot)) continue;
        if (latest<0 || (int32_t)(slot.generation-gen)>0) {
            latest=i; gen=slot.generation; if (!save) *p=slot;
        }
    }
    if (save) {
        p->generation=gen+1; p->checksum=fingerprint(p);
        LONGINT size=sizeof *p;
        err=SetFPos(file,1,(latest==0?1:0)*sizeof *p);
        if (!err) err=FSWrite(file,&size,p);
        if (size!=sizeof *p) err=-36;
    }
    OSErr closed=FSClose(file);
    return save ? !err && !closed : latest>=0;
}
static void apply_profile(volatile WindowData *w,const Profile *p)
{
    uint32_t rev=w->revision&~1u;
    w->revision=rev+1;
    w->enabled=p->enabled; w->threshold=p->threshold;
    for (unsigned i=0;i<PAD_COUNT;i++) w->key[i]=p->key[i];
    w->revision=rev+2;
}
