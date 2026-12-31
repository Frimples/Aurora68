/* MPL-2.0. EMMC2 is separate from all legacy card writers. */
#include "devicetree.h"
static int read_sector36(uint32_t a,uint8_t *p);
static int write_sector36(uint32_t a,const uint8_t *p);
#include "work36.h"
static struct { int state,ro;uint32_t rca,ccs,last_hsts,errors,reads,writes; } medium36;
static int emmc_selected;
static struct PsmacSdFailure {const char *stage;int code;uint32_t status;} card_first_failure;
extern uint32_t psmac_board_revision(void);
static int psmac_pi4b_sd_identity(uint32_t rev){return (rev&0x80fff0u)==0x803110u;}
static int psmac_card_pi4_opted_in(void){return first37<3;}
#define psmac_board_cached_revision psmac_board_revision
#define sd medium36
static int allow_log85(uint64_t);
static int allow_ppc88(uint64_t);
#include "emmc36.h"
#undef sd
#undef psmac_board_cached_revision
static int read_sector36(uint32_t a,uint8_t *p){
    return a<work36_capacity?emmc_read(a,p):-1;
}
static int write_sector36(uint32_t a,const uint8_t *p){
    if(!allow36(a) || emmc_write_start(a,p,512,work36_capacity))return -1;
    int rc;
    do {pump();rc=emmc_write_poll();}while(!rc);
    return rc==1?0:-1;
}
/* CR36 work mode is still available with the original RAM container. */
static int parse37(const char *s){
    static const char *keys[]={"mac.sdsys=","mac.sdapps=","mac.sdwork="};
    unsigned have=0,mode=0;
    uint32_t pins[3]={0};
    while(*s){
        if((unsigned char)*s<=32){s++;continue;}
        const char *end=s;while((unsigned char)*end>32)end++;
        if(!__builtin_strncmp(s,"mac.card=",9)){
            if(mode)return 0;
            if(end-s==15 && !__builtin_strncmp(s+9,"direct",6))mode=1;
            else if(end-s==13 && !__builtin_strncmp(s+9,"work",4))mode=2;
            else return 0;
        }
        for(unsigned i=0;i<3;i++){
            unsigned len=i?11:10;
            if(__builtin_strncmp(s,keys[i],len))continue;
            if(have&(1u<<i))return 0;
            uint64_t n=0;
            for(const char *p=s+len;p<end;p++){
                if(*p<'0' || *p>'9')return 0;
                n=n*10u+(*p-'0');if(n>UINT32_MAX)return 0;
            }
            if(!n)return 0;
            pins[i]=n;have|=1u<<i;
        }
        s=end;
    }
    if(!((mode==1 && have==7) || (mode==2 && have==4)))return 0;
    for(unsigned i=0;i<3;i++)volumes37[i].pin=pins[i];
    first37=(mode==1)?0:2;
    return 1;
}
static int options37(void){
    of_node_t *node=dt_find_node("/chosen");
    of_property_t *prop=node?dt_find_property(node,"bootargs"):0;
    if(!prop || !prop->op_value || !prop->op_length)return 0;
    const char *s=prop->op_value;
    return !s[prop->op_length-1] && parse37(s);
}
static void cache38_start(void);
static void start36(void){
    extern int psmac_board_se,psmac_board_solo;
    extern int psmac_image_count(void);
    extern void psmac_image_register37(const char *,int,uint32_t);
    extern void psmac_mbox_add_card_disk(const char *,int,uint32_t,int);
    if(!psmac_board_se || !psmac_board_solo || psmac_recovery_on() ||
       !psmac_pi4b_sd_identity(psmac_board_revision()) || !options37())return;
    const char *o=psmac_option("mac.disks");
    if((o && o[0]=='s') || (first37==0 && psmac_image_count())){
        kprintf("[SD37] refusing mixed RAM or SCSI and direct boot\n");return;
    }
    emmc_selected=1;medium36.ro=1;
    int err=medium36.state==1 ? 0 : emmc_init();
    if(err){kprintf("[SD37] init %s rc=%d irq=%08x\n",card_first_failure.stage?card_first_failure.stage:"?",err,medium36.last_hsts);return;}
    medium36.state=1;
    err=bind37();
    if(err){kprintf("[SD37] refused map=%d irq=%08x\n",err,medium36.last_hsts);return;}
    medium36.ro=0;
    if(!first37)cache38_start();
    for(unsigned i=first37;i<3 && online37;i++){
        const char *hide47=psmac_option("mac.hidework");
        if(!first37 && i==2 && hide47 && hide47[0]=='1' && !hide47[1]){
            kprintf("[SD47] SE Work hidden, image retained\n");continue;
        }
        struct volume37 *v=&volumes37[i];
        kprintf("[SD37] %s base=%u blocks=%u readback=1\n",v->file,v->pin,v->blocks);
        psmac_image_register37(v->file,HANDLE37+i,v->blocks);
        psmac_mbox_add_card_disk(v->file,HANDLE37+i,v->blocks,1);
    }
}
