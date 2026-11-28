#include "profile.h"
#include "keytable.h"
typedef struct { Profile profile; unsigned control; short learning,lastConnection; uint32_t rumble; volatile XboxState *window; } Panel;

static const char controls[PAD_COUNT][17]={
 "A","B","X","Y","Left bumper","Right bumper","View","Menu","Left stick click","Right stick click",
 "Xbox Guide","Share","Paddle 1","Paddle 2","Paddle 3","Paddle 4","D-pad up","D-pad right","D-pad down","D-pad left",
 "Left stick up","Left stick right","Left stick down","Left stick left","Right stick up","Right stick right",
 "Right stick down","Right stick left","Left trigger","Right trigger"};
static void append(unsigned char *s,const char *text)
{
    while (*text && s[0]<100) { s[0]++; s[s[0]]=(unsigned char)*text++; }
}
static void number(unsigned char *s,unsigned n)
{
    if (n>=10) number(s,n/10);
    s[++s[0]]=(unsigned char)('0'+n%10);
}
static Handle itemhandle(DialogPtr d,short item)
{
    Rect r; INTEGER t; Handle h;
    GetDialogItem(d,item,&t,&h,&r);
    return h;
}
static void label(DialogPtr d,int item,const char *text)
{
    unsigned char s[110]={0};
    append(s,text); SetDialogItemText(itemhandle(d,item),s);
}
static void refresh(DialogPtr d,int base,Panel *p)
{
    unsigned char s[110]={0}; append(s,controls[p->control]); append(s,"  -  ");
    unsigned key=p->profile.key[p->control];
    if (p->learning) append(s,"press a key");
    else if (!key) append(s,"unassigned");
    else if (key>=4 && key<=29) { s[++s[0]]='A'+key-4; }
    else if (key==44) append(s,"Space");
    else if (key==40) append(s,"Return");
    else if (key==41) append(s,"Escape");
    else if (key>=79 && key<=82) { static const char a[4][6]={"Right","Left","Down","Up"}; append(s,a[key-79]); }
    else if (key>=89 && key<=98) { append(s,"Keypad "); number(s,(key-88)%10); }
    else { append(s,"HID key "); number(s,key); }
    SetDialogItemText(itemhandle(d,base+2),s);
    s[0]=0; append(s,"Stick threshold  "); number(s,p->profile.threshold); append(s,"%");
    SetDialogItemText(itemhandle(d,base+8),s);
    SetControlValue((ControlHandle)itemhandle(d,base+7),p->profile.enabled);
}
pascal Handle XboxPanel(INTEGER msg,INTEGER item,INTEGER base,INTEGER id,EventRecord *event,Handle mem,DialogPtr d)
{
    (void)id;
    if (msg==8) return (Handle)1;
    if (msg==0) {
        mem=NewHandleClear(sizeof(Panel));
        if (!mem) return (Handle)-1;
        HLock(mem);
        Panel *p=(Panel *)*mem;
        defaults(&p->profile); profile_io(&p->profile,0); p->lastConnection=-2; p->window=XboxInput();
        refresh(d,base,p);
    }
    if (!mem || (long)mem<0) return mem;
    if (msg==2) { DisposeHandle(mem); return 0; }
    Panel *p=(Panel *)*mem;
    if (msg==0 || msg==3 || msg==4) {
        volatile XboxState *w=p->window;
        int connected=w?(w->connected!=0):-1;
        if (connected!=p->lastConnection) {
            label(d,base+1,connected<0?"Install Xbox Input and the controller kernel.":connected?"Controller connected":"Waiting for a controller. Pair in PiBlue.");
            p->lastConnection=connected;
        }
        if (w && p->rumble && XboxOutputPort(w)->done==p->rumble) {
            label(d,base+12,XboxOutputPort(w)->result==0?"Rumble command sent.":"Rumble unavailable on this connection.");
            p->rumble=0;
        }
    } else if (msg==1) {
        int n=item-base;
        if (n!=5) p->learning=0;
        switch (n) {
        case 3:p->control=(p->control+PAD_COUNT-1)%PAD_COUNT;break;
        case 4:p->control=(p->control+1)%PAD_COUNT;break;
        case 5:p->learning=1;break;
        case 6:p->profile.key[p->control]=0;break;
        case 7:p->profile.enabled=!p->profile.enabled;break;
        case 9:if (p->profile.threshold>5) p->profile.threshold-=5;break;
        case 10:if (p->profile.threshold<90) p->profile.threshold+=5;break;
        case 11:{
            volatile WindowData *w=(volatile WindowData *)p->window;
            if (!profile_io(&p->profile,1)) label(d,base+12,"Could not write Xbox Input Prefs.");
            else { if (w) apply_profile(w,&p->profile); label(d,base+12,w?"Saved and applied.":"Saved for the next controller boot."); }
            break;
        }
        case 13:defaults(&p->profile);break;
        case 14:{
            const uint8_t keypad[]={96,94,90,92};
            defaults(&p->profile);
            for (unsigned i=0;i<4;i++) p->profile.key[PAD_UP+i]=p->profile.key[PAD_LUP+i]=keypad[i];
            p->profile.key[PAD_A]=98;
            break;
        }
        case 15:p->rumble=XboxRumble(p->window,0,0,30,30,25);
                label(d,base+12,p->rumble?"Sending a short rumble.":"Connect a controller first.");break;
        }
        if (n!=11 && n!=3 && n!=4 && n!=5 && n!=15) label(d,base+12,"Click Save to apply your settings.");
        refresh(d,base,p);
    } else if (msg==7 && p->learning && event && event->what==keyDown) {
        unsigned vk=(event->message>>8)&127;
        for (unsigned i=4;i<sizeof usb_to_mac;i++) if (usb_to_mac[i]==vk) {
            p->profile.key[p->control]=i; p->learning=0; event->what=nullEvent;
            label(d,base+12,"Click Save to apply your settings."); refresh(d,base,p); break;
        }
    }
    return mem;
}
