/* MPL-2.0. External Sony drive. 16 cylinders per speed zone.
 * Select and step with Q7 low. Physical eject remains disabled. */
struct goal49 {unsigned managed,detect,track,side,sector,sides,cylinder,known,steps,last,retry;};
static struct {
    unsigned char valid[2880],data[2880][512];
    /* Only retained within a single multi-sector write command. */
    unsigned seq77,base77,have77;
    unsigned char tags77[16][12];
    unsigned write61,phase61,lba,seen,coast,started;
    unsigned matched51,decoded51,cut51,skipped51,search51,fail51,extra51;
    unsigned failLba51,failGoal51,failHeaders51,failData51,failBad51,failCode51;
} tracks50;
static struct goal49 goal49={.sector=2,.sides=2};
#include "zone82.h"
/* Only the drive owner touches this state. Bits index sectors relative to
   the first requested sector on ONE side of ONE track. */
static struct {
    unsigned count,first,pending,changed,index,ticket,check;
    unsigned char fields[12][717],tags[12][12];
} batch82;
static inline unsigned char *source82(unsigned j){
    return j?d41.st.more51[j-1]:d41.sc.data;
}
