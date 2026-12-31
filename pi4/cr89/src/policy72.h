/* MPL-2.0. Sole owner. Use normal completion only on managed Pi 4 SE-10. */
static inline int fast72(void){
    return R41(policy72) && R41(pi) && R41(stream67) && R41(st.managed);
}
static inline int normal72(void){return R41(policy72)==1 && fast72();}
/* Current MODE SENSE(6) page 08. Unknown, truncated, multiple, or
 * subpage responses cannot prove write-through. Keep explicit sync. */
static int through72(const unsigned char *p,unsigned n){
    if(n<4 || n>255 || p[0]+1u!=n || p[1] || (p[2]&128) ||
       (p[3]!=0 && p[3]!=8) || p[3]>n-4)return 0;
    unsigned seen=0;
    for(unsigned j=4+p[3];j<n;){
        if(n-j<2 || (p[j]&64))return 0;
        unsigned size=2u+p[j+1];
        if(size>n-j || size==2)return 0;
        if((p[j]&63)==8){
            if(seen || size<12 || (p[j+2]&4))return 0;
            seen=1;
        }
        j+=size;
    }
    return seen;
}
