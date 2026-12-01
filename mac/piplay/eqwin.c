/* SPDX-License-Identifier: MPL-2.0
 *
 * mac/piplay/eqwin.c - Aurora68 Play's Equaliser window (1 December 2026, the owner's wish for "a modern and
 * comprehensive graphic equaliser"; docs/09 "The equaliser").
 *
 * The sound card does the work: ten peaking filters an octave apart, 31 Hz to 16 kHz, each -12 to +12 dB, and a
 * preamp, on Play's stream and the video card's sound (emu68/src/psmac/psmac_eq.h, run on core 1 at the output's
 * rate; the 68k could not filter CD-quality sound in real time). This window is the panel for it: a slider for the
 * preamp and one per band, the curve through the bands drawn behind them, each band's level after the equaliser as a
 * meter beside its slider (measured by the card, PSMB_EQ_METERS, while the window is shown), an On box, the presets
 * of a music player of today in a pop-up menu (System 6's PopUpMenuSelect, drawn by hand: the pop-up control is
 * System 7's), and Flat. A drag is heard as it is made: each step goes to the card at once (eq_seq).
 * The keyboard: Left and Right choose a slider, Up and Down move it half a decibel, 0 puts it back to 0 dB;
 * a double-click on a slider does the same. The settings are kept in Play's preferences (piplay.c, the 1.9 tail).
 * The window is 470 x 222, so that it fits the SE's 512 x 342 screen with the menu bar and its title bar.
 */
#include "toolbox.h"
#include "psmb.h"
#include "radio.h"
#include "eqwin.h"

extern volatile struct psmb_stream *ps;
#define M_EQP 190                                /* the presets' pop-up menu, past the Radio submenus and Video Quality */

static void *ew;                                 /* the window, 0 before it is first shown */
static int colour, shown, active = 1;
static void *on_cb, *flat_btn, *m_eqp;
static int eq_on;                                /* the filters apply */
static int gain[11];                             /* tenths of a dB: [0] the preamp, [1..10] the bands */
static int preset;                               /* 1.. a preset's item in the pop-up, 0 Manual */
static int focus = 1;                            /* the slider the keyboard moves */
static unsigned char lvl[10], peak[10];          /* the card's meters as drawn; the peaks held */
static unsigned long peak_t[10], meter_t;
static Rect saved_r;
static int have_r;
static unsigned char pb[256];

#define EW_W 470
#define EW_H 222
#define G_TOP 44                                 /* the sliders' +12 dB */
#define G_BOT 164                                /* -12 dB: five pixels to the dB */
#define G_MID ((G_TOP + G_BOT) / 2)
#define X_PRE 46                                 /* the preamp's slider */
#define X_B0  100                                /* band 0's slider; the others BAND_DX apart */
#define BAND_DX 38
static short col_x(int k) { return (short)(k == 0 ? X_PRE : X_B0 + (k - 1) * BAND_DX); }
static short val_y(int g) { return (short)(G_MID - g / 2); }
static const char *const band_name[10] = { "32", "64", "125", "250", "500", "1K", "2K", "4K", "8K", "16K" };
static const char *const band_long[10] = { "32 Hz", "64 Hz", "125 Hz", "250 Hz", "500 Hz", "1 kHz", "2 kHz", "4 kHz", "8 kHz", "16 kHz" };

/* the presets: tenths of a dB for 32 Hz to 16 kHz, shapes of the usual kinds (Aurora68's own figures) */
static const struct { const char *name; signed char g[10]; } presets[] = {
	{ "Flat",           {   0,   0,   0,   0,   0,   0,   0,   0,   0,   0 } },
	{ "Acoustic",       {  45,  45,  35,  10,  15,  15,  30,  35,  30,  15 } },
	{ "Bass Booster",   {  55,  45,  35,  20,   5,   0,   0,   0,   0,   0 } },
	{ "Bass Reducer",   { -55, -45, -35, -20,  -5,   0,   0,   0,   0,   0 } },
	{ "Classical",      {  45,  35,  30,  25, -15, -15,   0,  20,  30,  35 } },
	{ "Dance",          {  35,  60,  45,   0,  15,  30,  45,  40,  30,   0 } },
	{ "Deep",           {  45,  35,  15,  10,  25,  20,  15, -20, -35, -45 } },
	{ "Electronic",     {  40,  35,  10,   0, -20,  20,  10,  15,  40,  45 } },
	{ "Hip-Hop",        {  50,  40,  15,  30, -10, -10,  15,  -5,  20,  30 } },
	{ "Jazz",           {  40,  30,  15,  20, -15, -15,   0,  15,  30,  35 } },
	{ "Latin",          {  45,  30,   0,   0, -15, -15, -15,   0,  30,  45 } },
	{ "Loudness",       {  55,  40,   0,   0, -20,   0, -10, -50,  50,  10 } },
	{ "Lounge",         { -30, -15,  -5,  15,  40,  25,   0, -15,  20,  10 } },
	{ "Piano",          {  30,  20,   0,  25,  30,  15,  35,  45,  30,  35 } },
	{ "Pop",            { -15, -10,   0,  20,  40,  40,  20,   0, -10, -15 } },
	{ "R&B",            {  25,  70,  55,  15, -20, -15,  20,  25,  30,  35 } },
	{ "Rock",           {  50,  40,  30,  15,  -5, -10,   5,  25,  35,  45 } },
	{ "Small Speakers", {  55,  40,  35,  25,  10,   0, -20, -30, -40, -45 } },
	{ "Spoken Word",    { -35,  -5,   0,   5,  35,  45,  45,  40,  20,   0 } },
	{ "Treble Booster", {   0,   0,   0,   0,   0,  10,  25,  40,  45,  55 } },
	{ "Treble Reducer", {   0,   0,   0,   0,   0, -10, -25, -40, -45, -55 } },
	{ "Vocal Booster",  { -15, -30, -30,  15,  35,  35,  30,  15,   0, -15 } },
};
#define NPRESETS ((int)(sizeof presets / sizeof presets[0]))

static int card_has_eq(void) { return ps && ps->magic == PSMB_STR_MAGIC && ps->version >= PSMB_STR_V_EQ; }
/* the settings to the card: the gains, the preamp, On, and whether the meters are wanted */
static void send(void)
{
	int i;
	if (!card_has_eq()) return;
	for (i = 0; i < 10; i++) ps->eq_gain[i] = (signed char)gain[i + 1];
	ps->eq_pre = gain[0];
	ps->eq_flags = (eq_on ? PSMB_EQ_ON : 0) | (shown ? PSMB_EQ_METERS : 0);
	ps->eq_seq = ps->eq_seq + 1;
}

/* ---- drawing ------------------------------------------------------------------------------------------- */
static const unsigned char gray_pat[8] = { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 };
static int deep;                                 /* the window is on a screen of 4 bits or more: colours and greys */
/* the depth where the window is (as library.c's depth_at): on the SE's one-bit screen Color QuickDraw makes every grey
   black, so there the window is drawn in black and white */
static void check_depth(void)
{
	void *port;
	Point a = { 0, 0 }, b = { EW_H, EW_W };
	deep = 0;
	if (!colour || !ew) return;
	GetPort(&port);
	SetPort(ew);
	LocalToGlobal(&a); LocalToGlobal(&b);
	SetPort(port);
	Rect g = { a.v, a.h, b.v, b.h };
	void **gd = (void **)GetMaxDevice(&g);
	if (!gd || !*gd) return;
	void **pm = *(void ***)((char *)*gd + 22);      /* gdPMap */
	if (!pm || !*pm) return;
	deep = *(short *)((char *)*pm + 32) >= 4;       /* pixelSize */
}
static void rgb(unsigned short r, unsigned short g, unsigned short b, long fallback)
{
	if (deep) { unsigned short c[3]; c[0] = r; c[1] = g; c[2] = b; RGBForeColor(c); }
	else ForeColor(fallback);
}
static void draw_str(const char *s, short x, short y) { MoveTo(x, y); DrawText(s, 0, (int)strlen(s)); }
static void draw_centred(const char *s, short x, short y) { int n = (int)strlen(s); MoveTo((short)(x - TextWidth(s, 0, n) / 2), y); DrawText(s, 0, n); }
static char *put_db(char *p, int g)              /* "+3.5 dB" */
{
	int a = g < 0 ? -g : g;
	*p++ = g < 0 ? '-' : g > 0 ? '+' : ' ';
	p = put_num(p, (unsigned long)(a / 10));
	*p++ = '.';
	*p++ = (char)('0' + a % 10);
	return put_str(p, " dB");
}
/* the curve through the bands: from each band's point to the next along a smoothstep, a pixel at a time */
static void draw_curve(void)
{
	int k;
	rgb(0x2222, 0x6666, 0xDDDD, 33);
	PenSize(2, 2);
	MoveTo((short)(col_x(1) - 12), (short)(val_y(gain[1]) - 1));
	for (k = 1; k < 10; k++) {
		short x0 = col_x(k), x1 = col_x(k + 1), y0 = val_y(gain[k]), y1 = val_y(gain[k + 1]), x;
		for (x = x0; x <= x1; x += 2) {
			long t = (long)(x - x0) * 256 / (x1 - x0), s = t * t * (768 - 2 * t) / 65536;   /* 0..256 */
			LineTo(x, (short)(y0 + (y1 - y0) * s / 256 - 1));
		}
	}
	LineTo((short)(col_x(10) + 12), (short)(val_y(gain[10]) - 1));
	PenSize(1, 1);
	ForeColor(33);
}
static void meter_rect(int b, int level, Rect *r)
{
	short x = (short)(col_x(b + 1) + 9);
	r->left = x; r->right = (short)(x + 5);
	r->bottom = G_BOT; r->top = (short)(G_BOT - level * (G_BOT - G_TOP) / 255);
}
static void draw_meter(int b)
{
	Rect all, on, pk;
	meter_rect(b, 255, &all);
	meter_rect(b, lvl[b], &on);
	rgb(0xEEEE, 0xEEEE, 0xEEEE, 30);
	PaintRect(&all);
	if (!deep) { PenPat(gray_pat); FrameRect(&all); PenNormal(); }
	if (on.top < on.bottom) {
		/* green, then yellow above -12 dB of full scale, red above -3 dB, as meters are */
		Rect seg = on;
		short y12 = (short)(G_BOT - 204 * (G_BOT - G_TOP) / 255), y3 = (short)(G_BOT - 242 * (G_BOT - G_TOP) / 255);
		if (!deep) { ForeColor(33); PaintRect(&on); }
		else {
			seg.top = on.top > y12 ? on.top : y12; rgb(0x2222, 0xBBBB, 0x4444, 33); PaintRect(&seg);
			if (on.top < y12) { seg.bottom = y12; seg.top = on.top > y3 ? on.top : y3; rgb(0xEEEE, 0xCCCC, 0x2222, 33); PaintRect(&seg); }
			if (on.top < y3) { seg.bottom = y3; seg.top = on.top; rgb(0xDDDD, 0x3333, 0x2222, 33); PaintRect(&seg); }
		}
	}
	if (peak[b] > 8) {                           /* the peak held, a line */
		meter_rect(b, peak[b], &pk);
		pk.bottom = (short)(pk.top + 1);
		rgb(0x4444, 0x4444, 0x4444, 33);
		PaintRect(&pk);
	}
	ForeColor(33);
}
static void draw_knob(int k)
{
	short x = col_x(k), y = val_y(gain[k]);
	Rect r = { (short)(y - 5), (short)(x - 9), (short)(y + 6), (short)(x + 9) };
	rgb(k == focus && active ? 0xFFFF : 0xF4F4, k == focus && active ? 0xFFFF : 0xF4F4, k == focus && active ? 0xFFFF : 0xF4F4, 30);
	PaintRoundRect(&r, 6, 6);
	ForeColor(33);
	if (k == focus && active) PenSize(2, 2);
	FrameRoundRect(&r, 6, 6);
	PenSize(1, 1);
	rgb(0x7777, 0x7777, 0x7777, 33);
	MoveTo((short)(x - 4), y); LineTo((short)(x + 4), y);
	ForeColor(33);
}
static void draw_graph(void)
{
	Rect g = { (short)(G_TOP - 8), 0, (short)(G_BOT + 9), EW_W };
	int k, d;
	EraseRect(&g);
	TextFont(3); TextSize(9); TextFace(0);
	/* the scale: +12, +6, 0, -6, -12 dB across the bands, 0 solid */
	for (d = -12; d <= 12; d += 6) {
		short y = val_y(d * 10);
		char t[8], *p = t;
		if (d > 0) *p++ = '+';
		if (d < 0) *p++ = '-';
		p = put_num(p, (unsigned long)(d < 0 ? -d : d));
		*p = 0;
		MoveTo((short)(X_B0 - 22 - TextWidth(t, 0, (int)strlen(t))), (short)(y + 3)); DrawText(t, 0, (int)strlen(t));
		rgb(0xBBBB, 0xBBBB, 0xBBBB, 33);
		if (d) PenPat(gray_pat);
		MoveTo((short)(X_B0 - 18), y); LineTo((short)(col_x(10) + 18), y);
		PenNormal();
		ForeColor(33);
	}
	/* the preamp's own scale line, and the line between it and the bands */
	rgb(0xBBBB, 0xBBBB, 0xBBBB, 33);
	PenPat(gray_pat);
	MoveTo((short)(X_PRE + 24), (short)(G_TOP - 4)); LineTo((short)(X_PRE + 24), (short)(G_BOT + 4));
	PenNormal();
	ForeColor(33);
	draw_curve();
	for (k = 0; k <= 10; k++) {                  /* the tracks */
		short x = col_x(k);
		Rect t = { G_TOP, (short)(x - 1), G_BOT, (short)(x + 2) };
		if (!deep) { t.left = x; t.right = (short)(x + 1); }   /* one bit: a thin black line, not a grey bar */
		rgb(0x9999, 0x9999, 0x9999, 33);
		PaintRect(&t);
		ForeColor(33);
	}
	for (k = 0; k < 10; k++) draw_meter(k);
	for (k = 0; k <= 10; k++) draw_knob(k);
}
static void draw_labels(void)
{
	Rect r = { (short)(G_BOT + 9), 0, (short)(G_BOT + 24), EW_W };
	int k;
	EraseRect(&r);
	TextFont(3); TextSize(9);
	for (k = 0; k <= 10; k++) {
		TextFace(k == focus && active ? 1 : 0);
		draw_centred(k ? band_name[k - 1] : "Pre", col_x(k), (short)(G_BOT + 20));
	}
	TextFace(0);
}
static void draw_readout(void)
{
	Rect r = { (short)(EW_H - 28), 8, (short)(EW_H - 8), 300 };
	char t[60], *p;
	EraseRect(&r);
	TextFont(3); TextSize(9); TextFace(0);
	p = put_str(t, focus ? band_long[focus - 1] : "Preamp");
	p = put_str(p, ": ");
	p = put_db(p, gain[focus]);
	*p = 0;
	draw_str(t, 10, (short)(EW_H - 14));
	if (!card_has_eq()) {
		rgb(0xCCCC, 0x2222, 0x2222, 33);
		draw_str("This kernel has no equaliser: put a newer kernel8.img on the SD card.", 10, (short)(EW_H - 2));
		ForeColor(33);
	}
}
/* the pop-up's box: "Preset:" and the name, a shadow and a triangle, as System 7's pop-up control draws it */
static Rect popup_rect(void) { Rect r = { 8, 160, 26, 320 }; return r; }
static void draw_popup(void)
{
	Rect r = popup_rect(), a = r;
	char t[40];
	a.left -= 50; a.right += 2; a.bottom += 2;
	EraseRect(&a);
	TextFont(0); TextSize(12); TextFace(0);
	draw_str("Preset:", (short)(r.left - 48), (short)(r.top + 13));
	FrameRect(&r);
	MoveTo((short)(r.left + 2), r.bottom); LineTo(r.right, r.bottom); LineTo(r.right, (short)(r.top + 2));
	put_str(t, preset ? presets[preset - 1].name : "Manual")[0] = 0;
	draw_str(t, (short)(r.left + 8), (short)(r.top + 13));
	{   /* the triangle */
		short x = (short)(r.right - 18), y = (short)(r.top + 7), i;
		for (i = 0; i < 6; i++) { MoveTo((short)(x + i), (short)(y + i)); LineTo((short)(x + 10 - i), (short)(y + i)); }
	}
}
static void draw_all(void)
{
	check_depth();
	TextFont(3); TextSize(9);
	draw_popup();
	draw_graph();
	draw_labels();
	draw_readout();
}

/* ---- changes --------------------------------------------------------------------------------------------- */
static void set_focus(int k)
{
	int old = focus;
	if (k < 0) k = 0;
	if (k > 10) k = 10;
	if (k == old) return;
	focus = k;
	SetPort(ew);
	draw_knob(old);
	draw_knob(k);
	draw_labels();
	draw_readout();
}
static void set_gain(int k, int g)
{
	if (g > 120) g = 120;
	if (g < -120) g = -120;
	if (gain[k] == g) return;
	gain[k] = g;
	if (k && preset) { preset = 0; draw_popup(); }
	send();
	draw_graph();
	draw_readout();
}
static void choose_preset(int item)
{
	int i, top = 0;
	if (item < 1 || item > NPRESETS) return;
	preset = item;
	for (i = 0; i < 10; i++) {
		gain[i + 1] = presets[item - 1].g[i];
		if (gain[i + 1] > top) top = gain[i + 1];
	}
	gain[0] = -(top / 2 / 5 * 5);                /* headroom for the boost: half the highest band's, in half dBs */
	if (!eq_on && item > 1) { eq_on = 1; if (on_cb) SetCtlValue(on_cb, 1); }
	send();
	if (ew && shown) { SetPort(ew); draw_all(); }
}

/* ---- the window ------------------------------------------------------------------------------------------- */
void eqw_init(int c)
{
	colour = c;
	m_eqp = NewMenu(M_EQP, pstr(pb, "Preset"));
	if (m_eqp) {
		int i;
		for (i = 0; i < NPRESETS; i++) {
			AppendMenu(m_eqp, pstr(pb, "x"));
			SetItem(m_eqp, i + 1, pstr(pb, presets[i].name));   /* SetItem takes a name as it is (AppendMenu reads its metacharacters) */
		}
	}
	send();                                      /* what the preferences said, to the card */
}
void *eqw_window(void) { return ew; }
int eqw_shown(void) { return shown; }
void eqw_show(void)
{
	if (!ew) {
		Rect b = { 60, 30, (short)(60 + EW_H), (short)(30 + EW_W) };
		Rect sc = *RGN_BBOX(LM_GRAYRGN);
		if (have_r && saved_r.top >= sc.top + 20 && saved_r.left >= sc.left - 200 && saved_r.top < sc.bottom - 20 &&
		    saved_r.left < sc.right - 40) {
			b.top = saved_r.top; b.left = saved_r.left; b.bottom = (short)(b.top + EW_H); b.right = (short)(b.left + EW_W);
		} else if (sc.bottom - sc.top < 400) {    /* the SE's screen: under the menu bar */
			b.top = 40; b.left = (short)(sc.left + (sc.right - sc.left - EW_W) / 2);
			b.bottom = (short)(b.top + EW_H); b.right = (short)(b.left + EW_W);
		}
		ew = colour ? (void *)NewCWindow(0, &b, pstr(pb, "Equaliser"), 0, 4 /* noGrowDocProc */, (void *)-1, 1, 0)
		            : (void *)NewWindow(0, &b, pstr(pb, "Equaliser"), 0, 4, (void *)-1, 1, 0);
		if (!ew) { SysBeep(1); return; }
		SetPort(ew);
		Rect r1 = { 8, 10, 26, 70 }, r2 = { (short)(EW_H - 30), (short)(EW_W - 80), (short)(EW_H - 10), (short)(EW_W - 10) };
		on_cb = NewControl(ew, &r1, pstr(pb, "On"), 1, eq_on, 0, 1, checkBoxProc, 0);
		flat_btn = NewControl(ew, &r2, pstr(pb, "Flat"), 1, 0, 0, 1, pushButProc, 0);
	}
	ShowWindow(ew);
	SelectWindow(ew);
	shown = 1;
	send();                                      /* the meters wanted */
	pi_log("equaliser: window shown");
}
void eqw_close(void)
{
	int i;
	if (!ew || !shown) return;
	HideWindow(ew);
	shown = 0;
	for (i = 0; i < 10; i++) lvl[i] = peak[i] = 0;
	send();                                      /* no meters */
}
void eqw_update(void)
{
	SetPort(ew);
	EraseRect(PORT_RECT(ew));
	draw_all();
	DrawControls(ew);
}
void eqw_activate(int on)
{
	active = on;
	if (!ew) return;
	SetPort(ew);
	HiliteControl(on_cb, on && card_has_eq() ? 0 : 255);
	HiliteControl(flat_btn, on && card_has_eq() ? 0 : 255);
	draw_graph();
	draw_labels();
}
/* a slider dragged: every step to the card as it is made */
static void drag(int k, Point p, long when)
{
	static unsigned long last_t;
	static int last_k = -1;
	short y0 = val_y(gain[k]);
	int grab = p.v >= y0 - 6 && p.v <= y0 + 6 ? p.v - y0 : 0;   /* a knob taken where it was held, not jumped to the pointer */
	if (k == last_k && (unsigned long)when - last_t <= *(volatile unsigned long *)0x2F0) {   /* DoubleTime: back to 0 dB */
		last_k = -1;
		set_focus(k);
		set_gain(k, 0);
		return;
	}
	last_k = k; last_t = (unsigned long)when;
	set_focus(k);
	do {
		Point m;
		int g;
		GetMouse(&m);
		g = (G_MID - (m.v - grab)) * 2;
		g = g >= 0 ? (g + 2) / 5 * 5 : -((-g + 2) / 5 * 5);     /* half dBs */
		set_gain(k, g);
	} while (StillDown());
}
void eqw_click(EventRecord *ev)
{
	Point p = ev->where;
	void *ctl = 0;
	Rect pr = popup_rect();
	SetPort(ew);
	GlobalToLocal(&p);
	int part = FindControl(pt_long(p), ew, &ctl);
	if (ctl && part) {
		if (!TrackControl(ctl, pt_long(p), 0)) return;
		if (ctl == on_cb) { eq_on = !eq_on; SetCtlValue(on_cb, eq_on); send(); pi_log(eq_on ? "equaliser: on" : "equaliser: off"); }
		else if (ctl == flat_btn) choose_preset(1);
		return;
	}
	if (PtInRect(pt_long(p), &pr)) {
		Point g = { pr.top, pr.left };
		long mr;
		if (!m_eqp) return;
		LocalToGlobal(&g);
		InsertMenu(m_eqp, -1);
		CheckItem(m_eqp, preset ? preset : 1, preset != 0);
		mr = PopUpMenuSelect(m_eqp, g.v, g.h, preset ? preset : 1);
		if (preset) CheckItem(m_eqp, preset, 0);
		DeleteMenu(M_EQP);
		if ((mr >> 16) == M_EQP) choose_preset((int)(mr & 0xFFFF));
		SetPort(ew);
		draw_popup();
		return;
	}
	if (p.v >= G_TOP - 8 && p.v <= G_BOT + 22 && card_has_eq()) {
		int k;
		for (k = 0; k <= 10; k++)
			if (p.h >= col_x(k) - 12 && p.h <= col_x(k) + 12) { drag(k, p, ev->when); return; }
	}
}
void eqw_key(EventRecord *ev)
{
	int c = (int)(ev->message & 0xFF);
	if (!ew) return;
	SetPort(ew);
	switch (c) {
	case 0x1C: set_focus(focus - 1); return;     /* left arrow */
	case 0x1D: set_focus(focus + 1); return;     /* right arrow */
	case 0x1E: set_gain(focus, gain[focus] + 5); return;   /* up: half a dB */
	case 0x1F: set_gain(focus, gain[focus] - 5); return;
	case '0': set_gain(focus, 0); return;
	case 0x09: set_focus(ev->modifiers & 0x0200 ? (focus + 10) % 11 : (focus + 1) % 11); return;   /* Tab, Shift-Tab */
	}
	SysBeep(1);
}
/* from the event loop: the meters, about 20 times a second while the window is shown */
void eqw_poll(void)
{
	int i;
	if (!ew || !shown || !card_has_eq() || LM_TICKS - meter_t < 3) return;
	meter_t = LM_TICKS;
	void *old;
	GetPort(&old);
	SetPort(ew);
	for (i = 0; i < 10; i++) {
		unsigned char v = ps->eq_level[i], pk = peak[i];
		if (v >= pk) { pk = v; peak_t[i] = LM_TICKS; }
		else if (LM_TICKS - peak_t[i] > 60) pk = pk > 6 ? (unsigned char)(pk - 6) : 0;   /* held a second, then falling */
		if (v != lvl[i] || pk != peak[i]) { lvl[i] = v; peak[i] = pk; draw_meter(i); }
	}
	SetPort(old);
}
int eqw_wants_time(void) { return ew && shown && card_has_eq(); }

/* ---- the preferences ---------------------------------------------------------------------------------------- */
void eqw_get_prefs(struct eq_prefs *p)
{
	int i;
	memset(p, 0, sizeof *p);
	p->on = (short)eq_on; p->pre = (short)gain[0]; p->preset = (short)preset; p->shown = (short)shown;
	for (i = 0; i < 10; i++) p->gain[i] = (signed char)gain[i + 1];
	if (ew) {
		Point tl = { 0, 0 };
		void *old;
		GetPort(&old);
		SetPort(ew);
		LocalToGlobal(&tl);
		SetPort(old);
		p->r.top = tl.v; p->r.left = tl.h; p->r.bottom = (short)(tl.v + EW_H); p->r.right = (short)(tl.h + EW_W);
	} else if (have_r) p->r = saved_r;
}
void eqw_set_prefs(const struct eq_prefs *p)
{
	int i;
	eq_on = p->on != 0;
	gain[0] = p->pre < -120 ? -120 : p->pre > 120 ? 120 : p->pre;
	for (i = 0; i < 10; i++) gain[i + 1] = p->gain[i] < -120 ? -120 : p->gain[i] > 120 ? 120 : p->gain[i];
	preset = p->preset >= 0 && p->preset <= NPRESETS ? p->preset : 0;
	if (p->r.right > p->r.left) { saved_r = p->r; have_r = 1; }
}
