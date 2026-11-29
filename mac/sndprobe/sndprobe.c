// SPDX-License-Identifier: MPL-2.0
//
// mac/sndprobe/sndprobe.c - "Aurora68 Sound Probe", a test program (not in the release). It does what the
// owner's SE did when MacMAME 0.28 started its sound (docs/08 item 152): a channel plays (Open, InitOutputDevice,
// AddSource, PlaySourceBuffer on the output device), GetDefaultOutputVolume asks it the volume, a second
// instance of the device is opened and closed (OpenDefaultComponent, CloseComponent: the owner's log had Open,
// GetInfo 'hvol', Close there), then a second channel is made (AddSource) and plays. With
// an output device whose Close takes it down for every instance, the second AddSource fails and nothing plays.
// The Pi's log shows the device's calls ("sound component:"); the probe's own results go there too, through
// the INFO service, as "[MAC] Sound Probe: ...".
#include "toolbox.h"

short probe_getvol(long *level);
short probe_newchan(void **chan);
short probe_docmd(void *chan, void *cmd);
short probe_dispose(void *chan);
long probe_openclose(long subtype);
int probe_get_sr(void);
void probe_set_sr(int sr);

// the Pi's log: the card's INFO service, as Aurora68 IO Test writes it (mac/iotest)
static void info_log(const char *s)
{
    volatile unsigned char *win = (volatile unsigned char *)(LM_MMU32BIT ? 0xF9000000UL : 0x00900000UL);
    volatile unsigned char *c = win + 0x1000;
    volatile unsigned long *rq = (volatile unsigned long *)c, *dn = (volatile unsigned long *)(c + 4);
    unsigned long k, req, n = 0;
    while (s[n]) n++;
    if (*(volatile unsigned long *)win != 0x50534D42UL) return;  /* 'PSMB': not an Aurora68 Mac */
    int sr = probe_get_sr();
    probe_set_sr(sr | 0x0700);
    req = *rq;
    for (k = 0; *dn != req && k < 2000000; k++) ;
    *(volatile unsigned short *)(c + 8) = 2;                    /* PSMB_INFO_LOG */
    *(volatile unsigned long *)(c + 28) = (unsigned long)s;
    *(volatile unsigned long *)(c + 32) = n;
    *rq = req + 1;
    for (k = 0; *dn != req + 1 && k < 4000000; k++) ;
    probe_set_sr(sr);
}

struct SndCommand {
    unsigned short cmd;
    short param1;
    long param2;
} __attribute__((packed));

// a standard sound header (stdSH) and its samples: 8-bit offset binary, 22254.545 Hz, half a second of 440 Hz
#define NSAMP 11127
static struct {
    long sample_ptr, length, rate, loop_start, loop_end;
    unsigned char encode, base;
    unsigned char data[NSAMP];
} __attribute__((packed)) snd;

static char line[96];
static void say(const char *what, short err)
{
    char *p = line;
    const char *q = "Sound Probe: ";
    while (*q) *p++ = *q++;
    while (*what) *p++ = *what++;
    *p++ = ' ';
    if (err < 0) { *p++ = '-'; err = (short)-err; }
    char d[6]; int n = 0;
    do { d[n++] = (char)('0' + err % 10); err = (short)(err / 10); } while (err);
    while (n) *p++ = d[--n];
    *p = 0;
    info_log(line);
}

int main(void)
{
    void *c1 = 0, *c2 = 0;
    long level = 0;
    struct SndCommand cmd;
    snd.sample_ptr = 0;
    snd.length = NSAMP;
    snd.rate = 0x56EE8BA3;                  // 22254.545 in 16.16
    snd.loop_start = snd.loop_end = 0;
    snd.encode = 0;
    snd.base = 60;
    for (int i = 0; i < NSAMP; i++) {
        snd.data[i] = (unsigned char)(((i / 25) & 1) ? 0xA0 : 0x60);
    }
    say("channel 1:", probe_newchan(&c1));
    cmd.cmd = 81; cmd.param1 = 0; cmd.param2 = (long)&snd;     // bufferCmd
    say("channel 1 plays:", probe_docmd(c1, &cmd));
    say("GetDefaultOutputVolume:", probe_getvol(&level));
    say("a second instance opened and closed:", probe_openclose(0x70697374) ? 0 : -1);      // 'pist'
    say("channel 2:", probe_newchan(&c2));
    say("channel 2 plays:", probe_docmd(c2, &cmd));
    if (c2) say("channel 2 disposed:", probe_dispose(c2));
    if (c1) say("channel 1 disposed:", probe_dispose(c1));
    return 0;
}
