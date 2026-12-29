/* MPL-2.0. One writer per line of counters. No lock or console calls in a sampler. */
#ifndef D23_H
#define D23_H
#include <stdint.h>
#define DGET(x) __atomic_load_n(&(x),__ATOMIC_RELAXED)
#define DSET(x,v) __atomic_store_n(&(x),(v),__ATOMIC_RELAXED)
#define DINC(x) DSET(x,DGET(x)+1u)
struct d_bus { unsigned loops,work,active,last,wr,rd,via,keys,mice,packets,dev,phase,peak,qrows,qwords,maxrows,elapsed,slowest,age,done,merged,skipped,dirtyframes,fault,bad,atdev,atphase,st,pins,front,ready,edge_late,stage_us,slow,fast,stage_max,flashes,flip_us,queue,delayed,published27,wait27,waitmax27,slowwait27,steady27,period27,windows27,same29,repair29,mousegap29,keygap29,deliver29,slow29,lastgap29;
 /* Keep guest-side counters off the service core's write-hot lines. */
 unsigned traps29 __attribute__((aligned(128)));
 unsigned back29,post29,fallback29,unchanged29,maxwords;
};
struct d_svc { unsigned loops; const char *step; };
struct d_cpu { uint64_t ins; unsigned pc,tick,fatal,irq,valid; const char *where; };
extern struct d_bus dbus;
extern struct d_svc dsvc;
void d_guest(struct d_cpu *);
void d_watch(void);
enum {D_INIT=1,D_ADDRESS,D_BUSY,D_POST,D_DATA,D_UNSTABLE,D_COMPARE,D_TALK,D_START,D_CLOCK,D_DIR,D_PAGE,D_VBL};
static inline void d_fail(unsigned why) {
 if(DGET(dbus.fault))return;
 DSET(dbus.bad,DGET(dbus.active)?DGET(dbus.active):DGET(dbus.last));
 DSET(dbus.atdev,DGET(dbus.dev));DSET(dbus.atphase,DGET(dbus.phase));
 __atomic_store_n(&dbus.fault,why,__ATOMIC_RELEASE);
}
#endif
