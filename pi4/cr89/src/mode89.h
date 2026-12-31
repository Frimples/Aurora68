/* SPDX-License-Identifier: MPL-2.0 */
#ifndef MODES89
#define MODES89
extern unsigned host89,request89,go89,report89;
extern unsigned reply89[2],drop89[2],recv89[2],blank89[2];
/* Only Pi 4B 68k. 1 = physical SE services plus guest chipset, 2 = Solo. */
static inline int se89(void){return __atomic_load_n(&host89,__ATOMIC_ACQUIRE)==1;}
#endif
