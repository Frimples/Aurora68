/* mac/mousecp/mousecp.c - Aurora68 Mouse, the control panel for the Pi's USB and Bluetooth mice. MPL-2.0.
 * 1 December 2026, docs/09 "The pointer".
 *
 * The pointer's curve, its speed and its sticky circle live in the kernel (emu68/src/alice/alice_pointer.h), which
 * every mouse on the Pi goes through before the Mac sees it; the Mac's own Mouse control panel never sees those
 * counts. This panel shows and changes the kernel's settings through a small block in the card's input page
 * (struct alice_pointer_set, alice_psmac.h: the kernel's cur_* and the panel's req_*), and the kernel applies each
 * change at once and keeps it in aurora68-pointer.txt on the SD card, so it holds from the next start's first
 * pixel, with extensions off too. What it shows:
 *   - Modern or Classic (one count, one pixel, as before);
 *   - three sliders with tick marks: Speed, Acceleration and Steady clicks (how far a held click may wander);
 *   - the curve itself, hand speed against pointer speed, classic dotted beside it, redrawn as the sliders move;
 *   - a light that blinks while a mouse on the Pi moves, and whether the card has kept the settings.
 * Drawn with QuickDraw in one bit, so it reads the same on the SE's screen as in colour.
 * The entry (entry.s) copies and relocates this image at initDev and calls c_cdev for every message.
 */
#include "toolbox.h"

enum { initDev = 0, hitDev = 1, closeDev = 2, nulDev = 3, updateDev = 4, activDev = 5, deactivDev = 6, keyEvtDev = 7 };
/* our items in 'DITL' -4064 (tools/mac/elf2cdev.py), after the Control Panel's own numItems */
enum { I_MODERN = 1, I_CLASSIC, I_SPEED, I_ACCEL, I_STEADY, I_DEFAULTS, I_GRAPH, I_WARROWS, I_WPAGES, I_WOFF };

/* the kernel's block (alice_psmac.h struct alice_pointer_set), in the card's input page */
struct ptrset {
	unsigned long magic, version;
	unsigned long cur_modern, cur_speed, cur_accel, cur_drag;
	unsigned long req_seq;
	unsigned long req_modern, req_speed, req_accel, req_drag;
	unsigned long ack_seq, saved, moves;
	unsigned long cur_wheel, req_wheel, wheels;   /* version 2 (the scroll wheel): 0 off, 1 arrow keys, 2 page keys */
};
#define PTR_MAGIC 0x41365054UL                      /* 'A6PT' */
static volatile struct ptrset *blk(void)
{
	volatile unsigned char *w = LM_MMU32BIT ? (volatile unsigned char *)0xF9000000 : (volatile unsigned char *)0x00900000;
	return (volatile struct ptrset *)(w + 0x51000 + 2048);
}

/* the sliders' stops */
static const short speeds[] = { 25, 35, 50, 70, 85, 100, 120, 150, 200, 250, 300 };
static const short accels[] = { 0, 25, 50, 75, 100, 150, 200, 300 };
static const short steadys[] = { 0, 2, 3, 4, 6, 8, 10 };
struct slider { short item; const short *stops; short n; const char *lo, *hi, *name; };
static const struct slider sliders[3] = {
	{ I_SPEED, speeds, 11, "Slow", "Fast", "Speed" },
	{ I_ACCEL, accels, 8, "None", "Lots", "Acceleration" },
	{ I_STEADY, steadys, 7, "Off", "Loose", "Steady clicks" },
};

static void *dlg;
static short nitems;
static short have;                                  /* the kernel answers with the block */
static short modern = 1, speed = 100, accel = 100, drag = 4, wheel = 1, wheel_ok;
static unsigned long seq, last_moves, last_wheels, light_until;
static short light_on, saved_shown = -1, have_shown = -1;

/* a line in the Pi's log through the INFO service ([MAC] Aurora68 Mouse: ...), as the drivers and the Agent write theirs */
static char logline[96];
static void mlog(const char *what, long v1, long v2)
{
	static const char who[] = "Aurora68 Mouse: ";
	unsigned long n = 0, k, req;
	for (k = 0; who[k]; k++) logline[n++] = who[k];
	for (k = 0; what[k] && n < 60; k++) logline[n++] = what[k];
	for (int j = 0; j < 2; j++) {
		unsigned long u = (unsigned long)(j ? v2 : v1);
		logline[n++] = ' ';
		for (int d = 7; d >= 0; d--) logline[n++] = "0123456789abcdef"[(u >> (d * 4)) & 15];
	}
	volatile unsigned char *c = (LM_MMU32BIT ? (volatile unsigned char *)0xF9000000 : (volatile unsigned char *)0x00900000) + 0x1000;
	volatile unsigned long *rq = (volatile unsigned long *)c, *dn = (volatile unsigned long *)(c + 4);
	req = *rq;
	for (k = 0; *dn != req && k < 2000000; k++) ;
	*(volatile unsigned short *)(c + 8) = 2;
	*(volatile unsigned long *)(c + 28) = (unsigned long)logline;
	*(volatile unsigned long *)(c + 32) = n;
	*rq = req + 1;
	for (k = 0; *dn != req + 1 && k < 4000000; k++) ;
}

static unsigned char pbuf[256];
static const unsigned char *P(const char *s) { return pstr(pbuf, s); }
static void str_at(short h, short v, const char *s) { MoveTo(h, v); DrawString(P(s)); }
static char *num(char *p, long v)
{
	char t[12]; int k = 0;
	if (v < 0) { *p++ = '-'; v = -v; }
	do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (k) *p++ = t[--k];
	*p = 0;
	return p;
}
static void item_box(short i, Rect *r) { short kind; void *h; GetDItem(dlg, nitems + i, &kind, &h, r); }
static void *item_handle(short i) { short kind; void *h; Rect r; GetDItem(dlg, nitems + i, &kind, &h, &r); return h; }
static void small(void) { TextFont(3); TextSize(9); TextFace(0); }   /* Geneva 9 */
static void normal(void) { TextFont(0); TextSize(0); TextFace(0); }  /* the system font, for the controls */

static short value_of(const struct slider *s)
{
	return s->item == I_SPEED ? speed : s->item == I_ACCEL ? accel : drag;
}
static short stop_of(const struct slider *s)          /* the stop nearest the value */
{
	short v = value_of(s), best = 0, bd = 32767;
	for (short i = 0; i < s->n; i++) {
		short d = (short)(s->stops[i] > v ? s->stops[i] - v : v - s->stops[i]);
		if (d < bd) { bd = d; best = i; }
	}
	return best;
}
/* the slider's track inside its item box: left, right, the line's v */
static void track(const Rect *r, short *l, short *rr, short *v) { *l = r->left + 8; *rr = r->right - 8; *v = r->top + 8; }

static void draw_knob(short h, short v, int dark)
{
	void *poly = (void *)OpenPoly();
	MoveTo(h - 5, v - 8); LineTo(h + 5, v - 8); LineTo(h + 5, v - 1); LineTo(h, v + 4); LineTo(h - 5, v - 1); LineTo(h - 5, v - 8);
	ClosePoly();
	if (dark) PaintPoly(poly);
	else { ErasePoly(poly); FramePoly(poly); MoveTo(h - 2, v - 5); LineTo(h + 2, v - 5); MoveTo(h - 2, v - 3); LineTo(h + 2, v - 3); }
	KillPoly(poly);
}
static void draw_slider(const struct slider *s, int dark)
{
	Rect r, t; short l, rr, v;
	item_box(s->item, &r);
	EraseRect(&r);
	track(&r, &l, &rr, &v);
	t.top = v - 2; t.bottom = v + 2; t.left = l - 2; t.right = rr + 2;
	FrameRoundRect(&t, 4, 4);
	short k = stop_of(s);
	short kh = (short)(l + (long)(rr - l) * k / (s->n - 1));
	t.left = l - 1; t.right = kh; t.top = v - 1; t.bottom = v + 1;
	if (have && modern && t.right > t.left) PaintRect(&t);   /* the filled part; none in Classic, where it does not apply */
	for (short i = 0; i < s->n; i++) {           /* tick marks */
		short h = (short)(l + (long)(rr - l) * i / (s->n - 1));
		MoveTo(h, v + 3); LineTo(h, v + (i == 0 || i == s->n - 1 ? 6 : 5));
	}
	small();
	str_at(l - 6, r.bottom - 1, s->lo);
	{ short w = StringWidth(P(s->hi)); str_at(rr + 6 - w, r.bottom - 1, s->hi); }
	{   /* the value, between the ends */
		char t2[24], *p = t2;
		const char *o = "";
		if (s->item == I_STEADY && !drag) o = "never held";
		else if (s->item == I_STEADY) { p = num(p, drag); o = " pixels"; }
		else { p = num(p, value_of(s)); o = "%"; }
		while (*o) *p++ = *o++;
		*p = 0;
		short w = StringWidth(P(t2));
		str_at((short)((l + rr - w) / 2), r.bottom - 1, t2);
	}
	normal();
	if (have && modern) draw_knob(kh, v, dark);
}

/* the curve: pointer speed (pixels a frame) for a hand speed (counts a frame), as alice_pointer.h's ptr_gain */
static long gain_q8(long s)
{
	long lo = 192L * speed / 100, hi = lo + 288L * speed / 100 * accel / 100;   /* 0.75 and 1.875, 8.8 */
	if (s <= 3) return lo;
	if (s >= 30) return hi;
	long t = (s - 3) * 256 / 27;                 /* 0..256 */
	long sm = t * t / 256 * (768 - 2 * t) / 256;
	return lo + (hi - lo) * sm / 256;
}
static void draw_graph(void)
{
	Rect r, in;
	item_box(I_GRAPH, &r);
	EraseRect(&r);
	small();
	str_at(r.left, r.top + 8, "Pointer speed");
	in = r; in.top += 12; in.bottom -= 11; in.left += 2;
	FrameRect(&in);
	str_at(in.left, r.bottom - 1, "slow");
	{ short w = StringWidth(P("fast hand")); str_at(in.right - w, r.bottom - 1, "fast hand"); }
	normal();
	short w = (short)(in.right - in.left - 4), h = (short)(in.bottom - in.top - 4);
	short x0 = (short)(in.left + 2), y0 = (short)(in.bottom - 2);
	/* hand 0..40 counts a frame across; pointer 0..120 pixels a frame up */
	static const unsigned char dots[8] = { 0x88, 0x00, 0x22, 0x00, 0x88, 0x00, 0x22, 0x00 };
	PenPat(dots);
	PenSize(1, 1);
	MoveTo(x0, y0); LineTo((short)(x0 + w), (short)(y0 - h / 3));   /* classic: a count a pixel */
	PenNormal();
	if (!modern || !have) return;
	PenSize(2, 2);
	for (short i = 0; i <= w; i += 2) {
		long s = (long)i * 40 / w;
		long p = s * gain_q8(s) / 256;
		short y = (short)(y0 - 1 - p * h / 120);
		if (y < in.top + 1) y = in.top + 1;
		if (i == 0) MoveTo(x0, y); else LineTo((short)(x0 + i - 1), y);
	}
	PenNormal();
}

/* the panel's corner: the Modern button's item is 80 pixels in from its left (elf2cdev.py's DITL) */
static short panel_left(void) { Rect r; item_box(I_MODERN, &r); return (short)(r.left - 80); }
static void draw_light(void)
{
	short L = panel_left();
	Rect d; d.top = 24; d.bottom = 34; d.left = (short)(L + 238); d.right = (short)(L + 248);
	EraseOval(&d);
	FrameOval(&d);
	if (light_on) { InsetRect(&d, 2, 2); PaintOval(&d); }   /* lit while a mouse on the Pi moves */
}
static void draw_status(void)
{
	Rect r, box; item_box(I_DEFAULTS, &box);
	r.left = (short)(box.left - 202); r.right = (short)(box.left - 6); r.top = (short)(box.top - 2); r.bottom = (short)(box.bottom + 2);
	EraseRect(&r);
	small();
	volatile struct ptrset *b = blk();
	if (!have) {
		str_at(r.left, r.top + 10, "No Aurora68 kernel answers: this");
		str_at(r.left, r.top + 21, "panel needs kernel 0.21 or later.");
	} else {
		str_at(r.left, r.top + 10, "Changes apply at once to every Pi mouse.");
		str_at(r.left, r.top + 21, b->saved == 1 ? "Kept on the SD card." :
		       b->saved == 2 ? "The SD card cannot keep changes." : "A change is kept on the SD card.");
	}
	normal();
	saved_shown = have ? (short)b->saved : -1;
}
static void draw_all(void)
{
	Rect r; item_box(I_MODERN, &r);
	short L = panel_left(), T = 0;
	/* the header: the icon, the name, a line */
	void **icn = (void **)GetResource(0x49434E23L /* 'ICN#' */, -4064);
	Rect ir; ir.left = (short)(L + 10); ir.top = (short)(T + 6); ir.right = (short)(ir.left + 32); ir.bottom = (short)(ir.top + 32);
	if (icn) PlotIcon(&ir, icn);
	normal();
	TextFace(1);
	str_at((short)(L + 50), (short)(T + 20), "Aurora68 Mouse");
	TextFace(0);
	small();
	str_at((short)(L + 50), (short)(T + 33), "USB and Bluetooth mice on the Pi");
	str_at((short)(L + 252), (short)(T + 33), "Pi mouse");
	normal();
	MoveTo((short)(L + 8), (short)(T + 42)); LineTo((short)(L + 292), (short)(T + 42));
	small();
	TextFace(1);
	str_at((short)(L + 10), (short)(r.top + 12), "Pointer");
	TextFace(0);
	for (int i = 0; i < 3; i++) {
		Rect sr; item_box(sliders[i].item, &sr);
		TextFace(1); str_at((short)(L + 10), (short)(sr.top + 14), sliders[i].name); TextFace(0);
	}
	normal();
	MoveTo((short)(L + 8), (short)(r.top + 108)); LineTo((short)(L + 292), (short)(r.top + 108));
	small(); TextFace(1);
	str_at((short)(L + 10), (short)(r.top + 126), "Scroll wheel");
	TextFace(0); normal();
	MoveTo((short)(L + 8), (short)(r.top + 136)); LineTo((short)(L + 292), (short)(r.top + 136));
	for (int i = 0; i < 3; i++) draw_slider(&sliders[i], 0);
	draw_graph();
	draw_light();
	draw_status();
}

static void set_radios(void)
{
	SetCtlValue(item_handle(I_MODERN), modern);
	SetCtlValue(item_handle(I_CLASSIC), !modern);
	SetCtlValue(item_handle(I_WARROWS), wheel == 1);
	SetCtlValue(item_handle(I_WPAGES), wheel == 2);
	SetCtlValue(item_handle(I_WOFF), wheel == 0);
}
static void send(void)
{
	volatile struct ptrset *b = blk();
	if (!have) return;
	b->req_modern = (unsigned long)modern;
	b->req_speed = (unsigned long)speed;
	b->req_accel = (unsigned long)accel;
	b->req_drag = (unsigned long)drag;
	b->req_wheel = (unsigned long)wheel;
	b->req_seq = ++seq;
}
static void read_kernel(void)
{
	volatile struct ptrset *b = blk();
	have = b->magic == PTR_MAGIC;
	if (!have) return;
	modern = (short)(b->cur_modern != 0);
	speed = (short)b->cur_speed; accel = (short)b->cur_accel; drag = (short)b->cur_drag;
	wheel_ok = b->version >= 2;
	wheel = wheel_ok ? (short)b->cur_wheel : 1;
	last_wheels = wheel_ok ? b->wheels : 0;
	seq = b->req_seq > b->ack_seq ? b->req_seq : b->ack_seq;
	last_moves = b->moves;
}

static void track_slider(const struct slider *s)
{
	Rect r; short l, rr, v;
	item_box(s->item, &r);
	track(&r, &l, &rr, &v);
	short k = stop_of(s);
	draw_slider(s, 1);
	do {
		Point pt; GetMouse(&pt);
		long x = pt.h < l ? l : pt.h > rr ? rr : pt.h;
		short nk = (short)(((x - l) * (s->n - 1) * 2 + (rr - l)) / ((rr - l) * 2));
		if (nk != k) {
			k = nk;
			if (s->item == I_SPEED) speed = s->stops[k];
			else if (s->item == I_ACCEL) accel = s->stops[k];
			else drag = s->stops[k];
			draw_slider(s, 1);
			draw_graph();
			send();
		}
	} while (StillDown());
	draw_slider(s, 0);
	send();
}

long c_cdev(long message, long item, long numItems, EventRecord *ev, void *dialog, char *base)
{
	(void)base;
	dlg = dialog;
	nitems = (short)numItems;
	SetPort(dlg);
	switch (message) {
	case initDev:
		read_kernel();
		mlog(have ? "opened: the kernel's pointer, speed" : "opened: no kernel block (an older kernel)", modern, speed);
		set_radios();
		if (!have) {
			HiliteControl(item_handle(I_MODERN), 255);
			HiliteControl(item_handle(I_CLASSIC), 255);
			HiliteControl(item_handle(I_DEFAULTS), 255);
		}
		if (!have || !wheel_ok) {
			HiliteControl(item_handle(I_WARROWS), 255);
			HiliteControl(item_handle(I_WPAGES), 255);
			HiliteControl(item_handle(I_WOFF), 255);
		}
		have_shown = have;
		return 0;
	case hitDev:
		if (!have) return 0;
		item -= numItems;
		if (item == I_MODERN || item == I_CLASSIC) {
			modern = item == I_MODERN;
			set_radios();
			for (int i = 0; i < 3; i++) draw_slider(&sliders[i], 0);
			draw_graph();
			send();
		} else if (item == I_WARROWS || item == I_WPAGES || item == I_WOFF) {
			if (!wheel_ok) return 0;              /* a kernel without the wheel's field */
			wheel = item == I_WARROWS ? 1 : item == I_WPAGES ? 2 : 0;
			set_radios();
			send();
		} else if (!modern) return 0;                /* Classic: the sliders do not apply */
		else if (item == I_SPEED) track_slider(&sliders[0]);
		else if (item == I_ACCEL) track_slider(&sliders[1]);
		else if (item == I_STEADY) track_slider(&sliders[2]);
		else if (item == I_DEFAULTS) {
			modern = 1; speed = 100; accel = 100; drag = 4; wheel = 1;
			set_radios();
			for (int i = 0; i < 3; i++) draw_slider(&sliders[i], 0);
			draw_graph();
			send();
		}
		return 0;
	case nulDev: {
		volatile struct ptrset *b = blk();
		short h2 = b->magic == PTR_MAGIC;
		if (h2 != have_shown) { read_kernel(); set_radios(); have_shown = have; draw_all(); return 0; }
		if (!have) return 0;
		if (b->moves != last_moves || (wheel_ok && b->wheels != last_wheels)) {
			last_moves = b->moves; last_wheels = wheel_ok ? b->wheels : 0; light_until = LM_TICKS + 20;
		}
		short on = LM_TICKS < light_until;
		if (on != light_on) { light_on = on; draw_light(); }
		if ((short)b->saved != saved_shown && b->ack_seq == seq) draw_status();
		return 0;
	}
	case updateDev:
		draw_all();
		return 0;
	case activDev:
	case deactivDev:
	case keyEvtDev:
	case closeDev:
	default:
		(void)ev;
		return 0;
	}
}
