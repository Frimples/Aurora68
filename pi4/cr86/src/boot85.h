/* SPDX-License-Identifier: MPL-2.0
 * The SDHCI path and the legacy SDHOST path are mutually exclusive.
 * Early reads run on the boot core. Only the card service may log. */
static int sd85, mounted85, pinned85, save85, logging85, offline85;
static uint32_t selected_log85;
static int allow_log85(uint64_t lba) {
    if (!logging85 || !save85 || offline85 || !mounted85 ||
        lba != selected_log85 || !lba || lba >= work36_capacity) return 0;
    for (unsigned i=first37;i<3;i++) {
        const struct volume37 *v=&volumes37[i];
        if (lba>=v->pin && lba-v->pin<v->blocks) return 0;
    }
    return 1;
}
static int board85(void){
    extern int psmac_board_se,psmac_board_solo;
    return alice_pi_is_2711() && psmac_pi4b_sd_identity(psmac_board_revision())
        && psmac_board_se && psmac_board_solo && !psmac_recovery_on();
}
static int init85(void){
    sd85=1;
    sd.ro=1;
    if(medium36.state==1)return 0;
    if(medium36.state<0 || emmc_write_pending)return -1;
    medium36.ro=1;
    int e=emmc_init();
    if(e){
        kprintf("[SD85] initialization failed %s rc=%d irq=%x\n",
                card_first_failure.stage?card_first_failure.stage:"?",e,medium36.last_hsts);
        return e;
    }
    medium36.state=1;
    sd.ccs=medium36.ccs;
    sd.rca=medium36.rca;
    return 0;
}
static int write_log85(uint32_t lba,const uint8_t *p);
static uint64_t end85;
