/* MPL-2.0. QEMU-only loopback, without external network or real tokens. */
static void sim70(void){
    static unsigned step;
    if(step==3 || !R41(st.managed) || !R41(st.ready))return;
    if(!step && !psmac_option("mac.test70")){step=3;return;}
    if(step==1 && !(R41(mode70) && R41(verified61[2])))return;
    if(step==2 && R41(mode70))return;
    __builtin_memcpy(token,"sim-only",9);token_len=8;
    if(!step){
        unsigned a=request41("POST","/cr70/adaptive",0);
        unsigned b=request41("GET","/cr70/adaptive",1);
        unsigned c=request41("GET","/cr70",1),d=R41(wanted70);
        unsigned e=request41("POST","/cr70/adaptive",1);
        kprintf("[SIM70] denied=%u badmethod=%u get=%u prior=%u post=%u stream=%u\n",a,b,c,d,e,R41(stream67));
        step=e==200?1:3;
    }else if(step==1){
        unsigned s=request41("POST","/cr70/baseline",1);
        kprintf("[SIM70] baseline=%u verified=%u groups=%u extra=%u active=%u\n",s,R41(bank70[1].verified),R41(bank70[1].groups),R41(bank70[1].extra),R41(mode70));step=2;
    }else{
        unsigned s=request41("GET","/cr70",1);
        kprintf("[SIM70] restored=%u changes=%u snapshot=%u verified=%u errors=%u slow=%u free=%u gap=%u polls=%u\n",R41(mode70),R41(changes70),s,R41(bank70[1].verified),R41(bank70[1].failed),R41(bank70[1].slow),R41(bank70[1].ackFree),R41(bank70[1].pollGap),R41(bank70[1].polls));step=3;
    }
    token_len=0;__builtin_memset(token,0,sizeof token);
}
