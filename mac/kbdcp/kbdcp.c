/* mac/kbdcp/kbdcp.c - Aurora68 Keyboard, the control panel for the Pi's USB and Bluetooth keyboards. MPL-2.0.
 * 1 December 2026, docs/09 "The keyboard".
 *
 * The keys of a keyboard on the Pi reach the Mac through the kernel (emu68/src/alice/alice_psmac.c) and .PiInput; the
 * kernel holds a small map (struct alice_keyboard_set, alice_psmac.h, in the card's input page after the pointer's
 * block): a key can become another key, a key with modifiers (Command-Shift-3), a key a PC keyboard lacks (Power,
 * Help, Clear), a volume action for the Mac's sound or one of Aurora68 Play's (play/pause, next, previous, stop), and
 * Option and Command can be swapped for a Mac layout. The
 * kernel applies each change at once and keeps it in aurora68-keyboard.txt on the card. Three pages:
 *   Key Tester  an Apple Extended Keyboard drawn small, each key lit while the Mac holds it (the Mac's own KeyMap, so
 *               the SE's ADB keyboard shows too), the last key from a keyboard on the Pi by name and HID code, and the
 *               Mac's sound volume (the Sound control panel's 0-7), which the volume keys and a keyboard's knob change;
 *               the left and right modifiers of a keyboard on the Pi lit by side (mod_lit);
 *   Key Map     the map, Add (press the key, then choose what it does), Remove, Defaults, Swap Option and Command;
 *   Mac Keys    the Mac's special keys and the PC keys that give them, each lit while held.
 * Everything is drawn and hit-tested here, in two user items (the tabs, the page): one bit, as on the SE's screen.
 * The entry is mac/mousecp/entry.s (copied and relocated at initDev, c_cdev for every message).
 */
#include "toolbox.h"

enum { initDev = 0, hitDev = 1, closeDev = 2, nulDev = 3, updateDev = 4, activDev = 5, deactivDev = 6, keyEvtDev = 7 };
enum { I_TABS = 1, I_BODY };                    /* 'DITL' -4064 (tools/mac/elf2cdev.py --panel keyboard) */

#define MAPS 16
struct kbset {                                  /* alice_psmac.h struct alice_keyboard_set */
	unsigned long magic, version;
	unsigned long cur_flags, cur_n, cur_from[MAPS], cur_to[MAPS];
	unsigned long req_seq, req_flags, req_n, req_from[MAPS], req_to[MAPS];
	unsigned long ack_seq, saved;
	unsigned long last_from, last_down, last_src;
	unsigned long keys;
	unsigned long volume;
	unsigned long last_mods;
};
#define KB_MAGIC 0x41364b42UL                   /* 'A6KB' */
#define KB_SWAP 1UL
static volatile struct kbset *blk(void)
{
	volatile unsigned char *w = LM_MMU32BIT ? (volatile unsigned char *)0xF9000000 : (volatile unsigned char *)0x00900000;
	return (volatile struct kbset *)(w + 0x51000 + 2560);
}

static void *dlg;
static short nitems, have, tab;
static unsigned long flags, n, from[MAPS], to[MAPS], seq;
static unsigned long seen_keys, seen_vol = 0xffffffffUL, seen_saved = 0xffffffffUL;
static unsigned char km_drawn[16];
static short sel = -1, cap;                     /* the map's selected row; capture: 0 none, 1 the key, 2 the choice, 3 the new key */
static unsigned long cap_from, cap_keys;
static short light_on; static unsigned long light_until;

static unsigned char pbuf[256];
static const unsigned char *P(const char *s) { return pstr(pbuf, s); }
static void str_at(short h, short v, const char *s) { MoveTo(h, v); DrawString(P(s)); }
static short swidth(const char *s) { return StringWidth(P(s)); }
static void small(void) { TextFont(3); TextSize(9); TextFace(0); }
static void normal(void) { TextFont(0); TextSize(0); TextFace(0); }
static char *cat(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *hex(char *p, unsigned long v, int digits) { for (int d = digits - 1; d >= 0; d--) *p++ = "0123456789ABCDEF"[(v >> (d * 4)) & 15]; *p = 0; return p; }
static char *num(char *p, long v) { char t[12]; int k = 0; if (v < 0) { *p++ = '-'; v = -v; } do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) *p++ = t[--k]; *p = 0; return p; }
static void item_box(short i, Rect *r) { short kind; void *h; GetDItem(dlg, nitems + i, &kind, &h, r); }
static void setr(Rect *r, short l, short t, short rr, short b) { r->left = l; r->top = t; r->right = rr; r->bottom = b; }
static int inr(Point p, const Rect *r) { return p.h >= r->left && p.h < r->right && p.v >= r->top && p.v < r->bottom; }
static short panel_left(void) { Rect r; item_box(I_TABS, &r); return (short)(r.left - 10); }

/* ---- names ---- */
static const char *const hid_words[] = {
	/* 0x28.. */ "Return", "Escape", "Backspace", "Tab", "Space", "-", "=", "[", "]", "\\", "# (ISO)", ";", "'", "`", ",", ".", "/",
	"Caps Lock" };
static char *hid_name(char *p, unsigned long f)
{
	unsigned long page = f >> 16, u = f & 0xffff;
	if (page == 7) {
		if (u >= 0x04 && u <= 0x1d) { *p++ = (char)('A' + u - 4); *p = 0; return p; }
		if (u >= 0x1e && u <= 0x26) { *p++ = (char)('1' + u - 0x1e); *p = 0; return p; }
		if (u == 0x27) return cat(p, "0");
		if (u >= 0x28 && u <= 0x39) return cat(p, hid_words[u - 0x28]);
		if (u >= 0x3a && u <= 0x45) { p = cat(p, "F"); return num(p, (long)(u - 0x39)); }
		if (u >= 0x68 && u <= 0x73) { p = cat(p, "F"); return num(p, (long)(u - 0x68 + 13)); }
		switch (u) {
		case 0x46: return cat(p, "Print Screen"); case 0x47: return cat(p, "Scroll Lock"); case 0x48: return cat(p, "Pause");
		case 0x49: return cat(p, "Insert"); case 0x4a: return cat(p, "Home"); case 0x4b: return cat(p, "Page Up");
		case 0x4c: return cat(p, "Delete"); case 0x4d: return cat(p, "End"); case 0x4e: return cat(p, "Page Down");
		case 0x4f: return cat(p, "Right"); case 0x50: return cat(p, "Left"); case 0x51: return cat(p, "Down"); case 0x52: return cat(p, "Up");
		case 0x53: return cat(p, "Num Lock"); case 0x58: return cat(p, "Keypad Enter"); case 0x65: return cat(p, "Menu");
		case 0x66: return cat(p, "Power"); case 0x7f: return cat(p, "Mute"); case 0x80: return cat(p, "Volume Up"); case 0x81: return cat(p, "Volume Down");
		case 0xe0: return cat(p, "Left Ctrl"); case 0xe1: return cat(p, "Left Shift"); case 0xe2: return cat(p, "Left Alt");
		case 0xe3: return cat(p, "Left Windows"); case 0xe4: return cat(p, "Right Ctrl"); case 0xe5: return cat(p, "Right Shift");
		case 0xe6: return cat(p, "Right Alt"); case 0xe7: return cat(p, "Right Windows");
		}
		if (u >= 0x54 && u <= 0x63) { p = cat(p, "Keypad "); *p++ = "/*-+E1234567890."[u - 0x54]; *p = 0; return p; }
		p = cat(p, "Key "); return hex(p, u, 2);
	}
	if (page == 12) {
		switch (u) {
		case 0xe9: return cat(p, "Volume Up"); case 0xea: return cat(p, "Volume Down"); case 0xe2: return cat(p, "Mute");
		case 0xcd: return cat(p, "Play/Pause"); case 0xb5: return cat(p, "Next Track"); case 0xb6: return cat(p, "Previous Track");
		case 0xb7: return cat(p, "Stop"); case 0x6f: return cat(p, "Brightness Up"); case 0x70: return cat(p, "Brightness Down");
		}
		p = cat(p, "Media key "); return hex(p, u, 3);
	}
	return cat(p, "?");
}
static char *mods_name(char *p, unsigned long m)
{
	if (m & 0x88) p = cat(p, "Cmd-");           /* the Windows keys are Command (unswapped) */
	if (m & 0x22) p = cat(p, "Shift-");
	if (m & 0x44) p = cat(p, "Opt-");
	if (m & 0x11) p = cat(p, "Ctrl-");
	return p;
}
struct mackey { unsigned char code; const char *name; };
static const struct mackey mac_targets[] = { { 0x7f, "Power" }, { 0x72, "Help" }, { 0x47, "Clear" }, { 0x69, "F13" }, { 0x6b, "F14" }, { 0x71, "F15" } };
static char *target_name(char *p, unsigned long t)
{
	unsigned long type = t >> 24 & 0x7f, add = t >> 16 & 0xff, code = t & 0xffff;
	if (type == 0) return cat(p, "nothing");
	if (type == 3) return cat(p, code == 1 ? "Mac volume up" : code == 2 ? "Mac volume down" : "Mac sound mute");
	if (type == 4) return cat(p, code == 1 ? "Play: play/pause" : code == 2 ? "Play: next" : code == 3 ? "Play: previous" : "Play: stop");
	if (type == 2) {
		for (unsigned i = 0; i < sizeof mac_targets / sizeof mac_targets[0]; i++) if (mac_targets[i].code == code) { p = cat(p, "Mac "); return cat(p, mac_targets[i].name); }
		p = cat(p, "Mac key $"); return hex(p, code, 2);
	}
	if (!code) {                                /* modifiers alone: a modifier key */
		if (add & 0x11) return cat(p, "Control");
		if (add & 0x22) return cat(p, "Shift");
		if (add & 0x44) return cat(p, "Option");
		if (add & 0x88) return cat(p, "Command");
		return cat(p, "nothing");
	}
	p = mods_name(p, add);
	return hid_name(p, 0x70000UL | code);
}

/* ---- the kernel ---- */
static void read_kernel(void)
{
	volatile struct kbset *b = blk();
	have = b->magic == KB_MAGIC;
	if (!have) return;
	flags = b->cur_flags; n = b->cur_n > MAPS ? MAPS : b->cur_n;
	for (unsigned long i = 0; i < n; i++) { from[i] = b->cur_from[i]; to[i] = b->cur_to[i]; }
	seq = b->req_seq > b->ack_seq ? b->req_seq : b->ack_seq;
	seen_keys = b->keys;
}
static void send(void)
{
	volatile struct kbset *b = blk();
	if (!have) return;
	b->req_flags = flags; b->req_n = n;
	for (unsigned long i = 0; i < MAPS; i++) { b->req_from[i] = i < n ? from[i] : 0; b->req_to[i] = i < n ? to[i] : 0; }
	b->req_seq = ++seq;
}
static void set_map(unsigned long f, unsigned long t)
{
	unsigned long i = 0;
	for (; i < n && from[i] != f; i++) ;
	if (i == n) { if (n >= MAPS) return; n++; }
	from[i] = f; to[i] = t;
	sel = (short)i;
	send();
}

/* ---- drawing: tabs, buttons ---- */
static const char *const tab_names[3] = { "Key Tester", "Key Map", "Mac Keys" };
static void tab_rect(short i, Rect *r) { Rect t; item_box(I_TABS, &t); short w = (short)((t.right - t.left) / 3); setr(r, (short)(t.left + i * w), t.top, (short)(t.left + (i + 1) * w + (i < 2 ? 1 : 0)), t.bottom); }
static void draw_tabs(void)
{
	normal();
	for (short i = 0; i < 3; i++) {
		Rect r; tab_rect(i, &r);
		EraseRect(&r);
		FrameRoundRect(&r, 8, 8);
		short w = swidth(tab_names[i]);
		str_at((short)((r.left + r.right - w) / 2), (short)(r.bottom - 5), tab_names[i]);
		if (i == tab) { Rect in = r; InsetRect(&in, 1, 1); InvertRect(&in); }
	}
}
static void button(const Rect *r, const char *label, int off)
{
	EraseRoundRect(r, 10, 10);
	FrameRoundRect(r, 10, 10);
	small();
	short w = swidth(label);
	str_at((short)((r->left + r->right - w) / 2), (short)(r->bottom - 4), label);
	normal();
	if (off) { static const unsigned char gray[8] = { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 }; PenPat(gray); PenMode(11); PaintRect(r); PenNormal(); }   /* patBic: greyed */
}
static int track_button(const Rect *r)           /* pressed and let go inside */
{
	int in = 1; InvertRect(r);
	do { Point pt; GetMouse(&pt); int now = inr(pt, r); if (now != in) { InvertRect(r); in = now; } } while (StillDown());
	if (in) InvertRect(r);
	return in;
}

/* ---- the Key Tester's keyboard ---- */
struct key { unsigned char x, w, row, code; const char *label; };   /* x and w in quarter units */
#define K(x, w, r, c, l) { x, w, r, c, l }
static const struct key keys[] = {
	K(0, 4, 0, 0x35, "es"), K(8, 4, 0, 0x7a, "1"), K(12, 4, 0, 0x78, "2"), K(16, 4, 0, 0x63, "3"), K(20, 4, 0, 0x76, "4"),
	K(26, 4, 0, 0x60, "5"), K(30, 4, 0, 0x61, "6"), K(34, 4, 0, 0x62, "7"), K(38, 4, 0, 0x64, "8"),
	K(44, 4, 0, 0x65, "9"), K(48, 4, 0, 0x6d, "10"), K(52, 4, 0, 0x67, "11"), K(56, 4, 0, 0x6f, "12"),
	K(62, 4, 0, 0x69, "13"), K(66, 4, 0, 0x6b, "14"), K(70, 4, 0, 0x71, "15"),
	K(0, 4, 1, 0x32, "`"), K(4, 4, 1, 0x12, "1"), K(8, 4, 1, 0x13, "2"), K(12, 4, 1, 0x14, "3"), K(16, 4, 1, 0x15, "4"), K(20, 4, 1, 0x17, "5"),
	K(24, 4, 1, 0x16, "6"), K(28, 4, 1, 0x1a, "7"), K(32, 4, 1, 0x1c, "8"), K(36, 4, 1, 0x19, "9"), K(40, 4, 1, 0x1d, "0"), K(44, 4, 1, 0x1b, "-"),
	K(48, 4, 1, 0x18, "="), K(52, 8, 1, 0x33, "del"), K(62, 4, 1, 0x72, "?"), K(66, 4, 1, 0x73, "h"), K(70, 4, 1, 0x74, "u"),
	K(0, 6, 2, 0x30, "tab"), K(6, 4, 2, 0x0c, "Q"), K(10, 4, 2, 0x0d, "W"), K(14, 4, 2, 0x0e, "E"), K(18, 4, 2, 0x0f, "R"), K(22, 4, 2, 0x11, "T"),
	K(26, 4, 2, 0x10, "Y"), K(30, 4, 2, 0x20, "U"), K(34, 4, 2, 0x22, "I"), K(38, 4, 2, 0x1f, "O"), K(42, 4, 2, 0x23, "P"), K(46, 4, 2, 0x21, "["),
	K(50, 4, 2, 0x1e, "]"), K(54, 6, 2, 0x2a, "\\"), K(62, 4, 2, 0x75, "d"), K(66, 4, 2, 0x77, "e"), K(70, 4, 2, 0x79, "p"),
	K(0, 7, 3, 0x39, "caps"), K(7, 4, 3, 0x00, "A"), K(11, 4, 3, 0x01, "S"), K(15, 4, 3, 0x02, "D"), K(19, 4, 3, 0x03, "F"), K(23, 4, 3, 0x05, "G"),
	K(27, 4, 3, 0x04, "H"), K(31, 4, 3, 0x26, "J"), K(35, 4, 3, 0x28, "K"), K(39, 4, 3, 0x25, "L"), K(43, 4, 3, 0x29, ";"), K(47, 4, 3, 0x27, "'"),
	K(51, 9, 3, 0x24, "return"),
	K(0, 9, 4, 0x38, "shift"), K(9, 4, 4, 0x06, "Z"), K(13, 4, 4, 0x07, "X"), K(17, 4, 4, 0x08, "C"), K(21, 4, 4, 0x09, "V"), K(25, 4, 4, 0x0b, "B"),
	K(29, 4, 4, 0x2d, "N"), K(33, 4, 4, 0x2e, "M"), K(37, 4, 4, 0x2b, ","), K(41, 4, 4, 0x2f, "."), K(45, 4, 4, 0x2c, "/"), K(49, 11, 4, 0x3c, "shift"),
	K(66, 4, 4, 0x7e, "^"),
	K(0, 6, 5, 0x3b, "ctrl"), K(6, 5, 5, 0x3a, "opt"), K(11, 6, 5, 0x37, "\x11"), K(17, 26, 5, 0x31, ""), K(43, 6, 5, 0x36, "\x11"),
	K(49, 5, 5, 0x3d, "opt"), K(54, 6, 5, 0x3e, "ctrl"), K(62, 4, 5, 0x7b, "<"), K(66, 4, 5, 0x7d, "v"), K(70, 4, 5, 0x7c, ">"),
};
#define NKEYS ((int)(sizeof keys / sizeof keys[0]))
static void key_rect(int i, Rect *r)
{
	Rect b; item_box(I_BODY, &b);
	short x0 = (short)(b.left + 6), y0 = (short)(b.top + 4);
	short l = (short)(x0 + keys[i].x * 15 / 4), rr = (short)(x0 + (keys[i].x + keys[i].w) * 15 / 4 - 1);
	short t = (short)(y0 + keys[i].row * 15 + (keys[i].row ? 3 : 0)), bb = (short)(t + 14);
	setr(r, l, t, rr, bb);
}
static int key_down(unsigned char code) { return (LM_KEYMAP[code >> 3] >> (code & 7)) & 1; }
/* a modifier's side. Mac OS gives both Shift keys one code, both Commands one, both Options and both Controls one (the
   Apple Extended Keyboard's right-hand codes come only from an ADB keyboard put in its other mode, which the System
   does not do), so the Mac's KeyMap cannot say which was pressed. The kernel's last HID modifier byte can, for a
   keyboard on the Pi: bits 0-3 left Control, Shift, Alt, GUI, 4-7 the right ones, as pressed (before the map; with
   Swap the Alt key is the Mac's Command). -1: no keyboard on the Pi holds it, the KeyMap decides */
static int mod_lit(unsigned char code)
{
	int type, right;
	switch (code) {
	case 0x3b: type = 0; right = 0; break;      /* Control */
	case 0x3e: type = 0; right = 1; break;
	case 0x38: type = 1; right = 0; break;      /* Shift */
	case 0x3c: type = 1; right = 1; break;
	case 0x3a: type = 2; right = 0; break;      /* Option */
	case 0x3d: type = 2; right = 1; break;
	case 0x37: type = 3; right = 0; break;      /* Command */
	case 0x36: type = 3; right = 1; break;
	default: return -1;
	}
	if (!have || blk()->version < 2) return -1;
	unsigned long m = blk()->last_mods;
	int hid = type;                             /* HID's order is Control, Shift, Alt (Option), GUI (Command) too */
	if (flags & KB_SWAP) hid = type == 2 ? 3 : type == 3 ? 2 : type;
	if (!((m >> hid | m >> (hid + 4)) & 1)) return -1;
	return (int)(m >> (hid + (right ? 4 : 0)) & 1);
}
static int key_lit(unsigned char code)
{
	int m = mod_lit(code);
	if (m >= 0) return m;
	if (code == 0x3e) code = 0x3b;              /* the right-hand modifiers lit with the left ones on an ADB keyboard */
	else if (code == 0x3c) code = 0x38;
	else if (code == 0x3d) code = 0x3a;
	else if (code == 0x36) code = 0x37;
	return key_down(code);
}
static void draw_key(int i)
{
	Rect r; key_rect(i, &r);
	EraseRoundRect(&r, 4, 4);
	FrameRoundRect(&r, 4, 4);
	const char *l = keys[i].label;
	if (l[0]) {
		if (l[0] < 0x20) normal(); else small();     /* the symbols (command, arrows) are the system font's */
		short w = swidth(l);
		if (w <= r.right - r.left - 2) str_at((short)((r.left + r.right - w) / 2), (short)(r.bottom - 4), l);
		normal();
	}
	if (key_lit(keys[i].code)) { Rect in = r; InsetRect(&in, 1, 1); InvertRect(&in); }
}
static void draw_volume(void)
{
	Rect b; item_box(I_BODY, &b);
	volatile struct kbset *k = blk();
	unsigned long v = have ? k->volume : 7;   /* the Mac's own level, 0-7 (the Sound control panel's), since kernel 0.21 */
	Rect r; setr(&r, (short)(b.left + 6), (short)(b.bottom - 22), (short)(b.right - 6), (short)(b.bottom - 4));
	EraseRect(&r);
	small();
	str_at(r.left, (short)(r.bottom - 5), "Volume");
	for (int i = 0; i < 7; i++) {
		Rect s; setr(&s, (short)(r.left + 46 + i * 18), (short)(r.bottom - 6 - i), (short)(r.left + 60 + i * 18), (short)(r.bottom - 4));
		FrameRect(&s);
		if (!(v & 0x100) && (unsigned long)i < (v & 0xff)) PaintRect(&s);
	}
	{ char t[24], *p = t; if (v & 0x100) cat(p, "muted"); else { p = num(p, (long)(v & 0xff)); cat(p, " of 7"); } str_at((short)(r.left + 46 + 7 * 18 + 6), (short)(r.bottom - 5), t); }
	normal();
	seen_vol = v;
}
static void draw_last(void)
{
	Rect b; item_box(I_BODY, &b);
	Rect r; setr(&r, (short)(b.left + 6), (short)(b.top + 100), (short)(b.right - 6), (short)(b.top + 128));
	EraseRect(&r);
	small();
	volatile struct kbset *k = blk();
	char t[96], *p = t;
	if (!have) cat(t, "No Aurora68 kernel answers: this panel needs kernel 0.21 or later.");
	else if (!k->keys) cat(t, "Press a key on a keyboard on the Pi.");
	else {
		p = cat(p, "Last key: ");
		p = hid_name(p, k->last_from);
		p = cat(p, k->last_down ? " down" : " up");
		p = cat(p, k->last_src >= 2 && k->last_src <= 5 ? " (Bluetooth" : k->last_src == 0 ? " (USB" : " (");
		p = cat(p, ", HID "); p = hex(p, k->last_from >> 16, 2); p = cat(p, ":"); p = hex(p, k->last_from & 0xffff, 2); cat(p, ")");
	}
	TextFace(1); str_at(r.left, (short)(r.top + 10), t); TextFace(0);
	if (have && k->keys) {                      /* what it does now */
		p = t; *p = 0;
		for (unsigned long i = 0; i < n; i++) if (from[i] == k->last_from) { p = cat(p, "Mapped to "); p = target_name(p, to[i]); }
		if (!t[0]) {
			unsigned long f = k->last_from;
			if (f == 0xc00e9UL || f == 0x70080UL) cat(t, "The Mac's sound: volume up (the default)");
			else if (f == 0xc00eaUL || f == 0x70081UL) cat(t, "The Mac's sound: volume down (the default)");
			else if (f == 0xc00e2UL || f == 0x7007fUL) cat(t, "The Mac's sound: mute (the default)");
			else if (f == 0xc00cdUL) cat(t, "Aurora68 Play: play/pause (the default)");
			else if (f == 0xc00b5UL) cat(t, "Aurora68 Play: next (the default)");
			else if (f == 0xc00b6UL) cat(t, "Aurora68 Play: previous (the default)");
			else if (f == 0xc00b7UL) cat(t, "Aurora68 Play: stop (the default)");
			else if ((f >> 16) == 12) cat(t, "Not used yet: map it in Key Map");
			else cat(t, "The Mac's own key for it");
		}
		str_at(r.left, (short)(r.top + 22), t);
	}
	normal();
}
static void draw_tester(void)
{
	for (int i = 0; i < NKEYS; i++) draw_key(i);
	for (int j = 0; j < 16; j++) km_drawn[j] = LM_KEYMAP[j];
	draw_last();
	draw_volume();
}

/* ---- the Key Map page ---- */
static void list_rect(Rect *r) { Rect b; item_box(I_BODY, &b); setr(r, (short)(b.left + 6), (short)(b.top + 6), (short)(b.right - 6), (short)(b.top + 6 + 6 * 13 + 2)); }
static void btn_rect(int i, Rect *r) { Rect b; item_box(I_BODY, &b); short w = 64; setr(r, (short)(b.left + 6 + i * (w + 6)), (short)(b.top + 96), (short)(b.left + 6 + i * (w + 6) + w), (short)(b.top + 112)); }
static void swap_rect(Rect *r) { Rect b; item_box(I_BODY, &b); setr(r, (short)(b.left + 6), (short)(b.top + 120), (short)(b.left + 18), (short)(b.top + 132)); }
/* the choices once the key is pressed: 0 another key, 1-3 volume, 4-9 Mac keys, 10-13 Aurora68 Play, 14 nothing, 15 cancel */
#define NCHOICES 16
#define CH_CANCEL 15
static const char *const choices[NCHOICES] = { "Another key", "Vol +", "Vol -", "Mute", "Power", "Help", "Clear", "F13", "F14", "F15",
                                               "Play/Pause", "Next", "Previous", "Stop", "Nothing", "Cancel" };
static void choice_rect(int i, Rect *r) { Rect b; item_box(I_BODY, &b); short w = 68, c = (short)(i % 4), row = (short)(i / 4); setr(r, (short)(b.left + 6 + c * (w + 3)), (short)(b.top + 40 + row * 20), (short)(b.left + 6 + c * (w + 3) + w), (short)(b.top + 56 + row * 20)); }
static void draw_map(void)
{
	Rect b, r; item_box(I_BODY, &b);
	char t[96], *p;
	if (cap) {
		Rect pr = b; InsetRect(&pr, 4, 4); EraseRect(&pr);
		normal(); TextFace(1);
		if (cap == 1) str_at((short)(b.left + 10), (short)(b.top + 24), "Press the key to change...");
		else if (cap == 3) str_at((short)(b.left + 10), (short)(b.top + 24), "Press its new key or combination...");
		else { p = cat(t, ""); p = hid_name(p, cap_from); cat(p, " should give:"); str_at((short)(b.left + 10), (short)(b.top + 24), t); }
		TextFace(0);
		if (cap == 2) for (int i = 0; i < NCHOICES; i++) { choice_rect(i, &r); button(&r, choices[i], 0); }
		else {
			small();
			str_at((short)(b.left + 10), (short)(b.top + 40), cap == 1 ? "On a keyboard on the Pi: a key, a media key or a knob." :
			       "With Command, Shift, Option or Control held if you like (Cmd-Shift-3).");
			normal();
			choice_rect(CH_CANCEL, &r); button(&r, "Cancel", 0);
		}
		return;
	}
	list_rect(&r);
	EraseRect(&r); FrameRect(&r);
	small();
	if (!n) str_at((short)(r.left + 6), (short)(r.top + 12), "No keys mapped yet. Volume keys and knobs work already.");
	for (unsigned long i = 0; i < n && i < 6; i++) {
		short y = (short)(r.top + 1 + i * 13);
		p = hid_name(t, from[i]); p = cat(p, "  ->  "); target_name(p, to[i]);
		str_at((short)(r.left + 6), (short)(y + 10), t);
		if ((short)i == sel) { Rect s; setr(&s, (short)(r.left + 1), y, (short)(r.right - 1), (short)(y + 13)); InvertRect(&s); }
	}
	normal();
	btn_rect(0, &r); button(&r, "Add...", !have || n >= MAPS);
	btn_rect(1, &r); button(&r, "Remove", !have || sel < 0);
	btn_rect(2, &r); button(&r, "Defaults", !have);
	swap_rect(&r); EraseRect(&r); FrameRect(&r);
	if (flags & KB_SWAP) { MoveTo(r.left, r.top); LineTo((short)(r.right - 1), (short)(r.bottom - 1)); MoveTo((short)(r.right - 1), r.top); LineTo(r.left, (short)(r.bottom - 1)); }
	small(); str_at((short)(r.right + 5), (short)(r.bottom - 2), "Swap Option and Command (a keyboard with a Mac layout)"); normal();
	{   /* the status line */
		Rect s; setr(&s, (short)(b.left + 6), (short)(b.top + 136), (short)(b.right - 6), (short)(b.top + 150)); EraseRect(&s);
		volatile struct kbset *k = blk();
		small();
		str_at(s.left, (short)(s.bottom - 3), !have ? "Needs kernel 0.21 or later." : k->saved == 1 ? "Changes apply at once and are kept on the SD card." :
		       k->saved == 2 ? "Changes apply at once; the SD card cannot keep them." : "Changes apply at once and are kept on the SD card.");
		normal();
		seen_saved = have ? k->saved : 0;
	}
}

/* ---- the Mac Keys page ---- */
struct row { unsigned char code; const char *mac, *pc; };
static const struct row rows[] = {
	{ 0x37, "\x11 Command", "the Windows key (Alt when swapped)" },
	{ 0x3a, "Option", "Alt (the Windows key when swapped)" },
	{ 0x3b, "Control", "Ctrl" },
	{ 0x39, "Caps Lock", "Caps Lock" },
	{ 0x72, "Help", "Insert" },
	{ 0x47, "Clear", "Num Lock" },
	{ 0x75, "Del", "Delete (forward delete)" },
	{ 0x33, "Delete", "Backspace" },
	{ 0x69, "F13  F14  F15", "Print Screen, Scroll Lock, Pause" },
	{ 0x7f, "Power", "none: map one in Key Map (Pause, say)" },
};
#define NROWS ((int)(sizeof rows / sizeof rows[0]))
static void row_rect(int i, Rect *r) { Rect b; item_box(I_BODY, &b); setr(r, (short)(b.left + 6), (short)(b.top + 4 + i * 14), (short)(b.right - 6), (short)(b.top + 4 + i * 14 + 14)); }
static int row_down(int i) { return key_down(rows[i].code) || (rows[i].code == 0x69 && (key_down(0x6b) || key_down(0x71))); }
static void draw_row(int i)
{
	Rect r; row_rect(i, &r);
	EraseRect(&r);
	normal(); TextFace(1);
	str_at((short)(r.left + 4), (short)(r.bottom - 3), rows[i].mac);
	TextFace(0); small();
	str_at((short)(r.left + 116), (short)(r.bottom - 4), rows[i].pc);
	normal();
	if (row_down(i)) InvertRect(&r);
}
static void draw_mackeys(void)
{
	for (int i = 0; i < NROWS; i++) draw_row(i);
	for (int j = 0; j < 16; j++) km_drawn[j] = LM_KEYMAP[j];
	Rect b; item_box(I_BODY, &b);
	small();
	str_at((short)(b.left + 10), (short)(b.bottom - 6), "A row lights while the Mac holds its key, from any keyboard.");
	normal();
}

static void draw_light(void)
{
	short L = panel_left();
	Rect d; setr(&d, (short)(L + 238), 24, (short)(L + 248), 34);
	EraseOval(&d); FrameOval(&d);
	if (light_on) { InsetRect(&d, 2, 2); PaintOval(&d); }
}
static void draw_body(void)
{
	Rect b; item_box(I_BODY, &b);
	EraseRect(&b);
	FrameRoundRect(&b, 8, 8);
	if (tab == 0) draw_tester(); else if (tab == 1) draw_map(); else draw_mackeys();
}
static void draw_all(void)
{
	short L = panel_left();
	void **icn = (void **)GetResource(0x49434E23L, -4064);
	Rect ir; setr(&ir, (short)(L + 10), 6, (short)(L + 42), 38);
	if (icn) PlotIcon(&ir, icn);
	normal(); TextFace(1);
	str_at((short)(L + 50), 20, "Aurora68 Keyboard");
	TextFace(0); small();
	str_at((short)(L + 50), 33, "USB and Bluetooth keyboards on the Pi");
	str_at((short)(L + 252), 33, "Pi keys");
	normal();
	draw_light();
	draw_tabs();
	draw_body();
}

/* ---- clicks ---- */
static void click_map(Point pt)
{
	Rect r;
	if (cap == 2) {
		for (int i = 0; i < NCHOICES; i++) {
			choice_rect(i, &r);
			if (!inr(pt, &r) || !track_button(&r)) continue;
			if (i == 0) { cap = 3; cap_keys = blk()->keys; draw_body(); return; }
			if (i >= 1 && i <= 3) set_map(cap_from, 3UL << 24 | (unsigned long)i);
			else if (i >= 4 && i <= 9) set_map(cap_from, 2UL << 24 | mac_targets[i - 4].code);
			else if (i >= 10 && i <= 13) set_map(cap_from, 4UL << 24 | (unsigned long)(i - 9));   /* Aurora68 Play's transport */
			else if (i == 14) set_map(cap_from, 0);
			cap = 0; draw_body(); return;
		}
		return;
	}
	if (cap) { choice_rect(CH_CANCEL, &r); if (inr(pt, &r) && track_button(&r)) { cap = 0; draw_body(); } return; }
	list_rect(&r);
	if (inr(pt, &r)) {
		short i = (short)((pt.v - r.top - 1) / 13);
		sel = i >= 0 && (unsigned long)i < n && i < 6 ? i : -1;
		draw_body();
		return;
	}
	btn_rect(0, &r);
	if (inr(pt, &r) && have && n < MAPS && track_button(&r)) { cap = 1; cap_keys = blk()->keys; draw_body(); return; }
	btn_rect(1, &r);
	if (inr(pt, &r) && have && sel >= 0 && track_button(&r)) {
		for (unsigned long i = (unsigned long)sel; i + 1 < n; i++) { from[i] = from[i + 1]; to[i] = to[i + 1]; }
		n--; sel = -1; send(); draw_body(); return;
	}
	btn_rect(2, &r);
	if (inr(pt, &r) && have && track_button(&r)) { n = 0; flags = 0; sel = -1; send(); draw_body(); return; }
	swap_rect(&r); r.right += 260;
	if (inr(pt, &r) && have) { flags ^= KB_SWAP; send(); draw_body(); }
}
/* a key pressed on the Pi while capturing (nulDev): the kernel's last key, before any map */
static void capture_poll(void)
{
	volatile struct kbset *b = blk();
	if (!cap || cap == 2 || b->keys == cap_keys) return;
	unsigned long f = b->last_from, down = b->last_down, mods = b->last_mods;
	cap_keys = b->keys;
	if (!down) return;
	if (cap == 1) { cap_from = f; cap = 2; draw_body(); return; }
	/* cap 3: the new key; a modifier key alone gives that modifier */
	if ((f >> 16) == 7 && (f & 0xffff) >= 0xe0 && (f & 0xffff) <= 0xe7) {
		set_map(cap_from, 1UL << 24 | (1UL << ((f & 0xffff) - 0xe0)) << 16);
		cap = 0; draw_body(); return;
	}
	if ((f >> 16) != 7) return;                 /* a media key cannot be a key's new key */
	set_map(cap_from, 1UL << 24 | (mods & 0xff) << 16 | (f & 0xffff));
	cap = 0; draw_body();
}

long c_cdev(long message, long item, long numItems, EventRecord *ev, void *dialog, char *base)
{
	(void)base; (void)ev;
	dlg = dialog;
	nitems = (short)numItems;
	SetPort(dlg);
	switch (message) {
	case initDev:
		read_kernel();
		return 0;
	case updateDev:
		draw_all();
		return 0;
	case hitDev: {
		Point pt; GetMouse(&pt);
		item -= numItems;
		if (item == I_TABS) {
			for (short i = 0; i < 3; i++) { Rect r; tab_rect(i, &r); if (inr(pt, &r) && i != tab) { tab = i; cap = 0; draw_tabs(); draw_body(); } }
		} else if (item == I_BODY && tab == 1) click_map(pt);
		return 0;
	}
	case nulDev: {
		volatile struct kbset *b = blk();
		if ((b->magic == KB_MAGIC) != have) { read_kernel(); draw_all(); return 0; }
		if (have && b->keys != seen_keys) {
			seen_keys = b->keys; light_until = LM_TICKS + 20;
			if (tab == 0) draw_last();
			if (tab == 1) capture_poll();
		}
		{ short on = LM_TICKS < light_until; if (on != light_on) { light_on = on; draw_light(); } }
		if (tab == 0 || tab == 2) {             /* the keys the Mac holds */
			int changed = 0;
			for (int j = 0; j < 16; j++) if (LM_KEYMAP[j] != km_drawn[j]) changed = 1;
			if (changed) {
				if (tab == 0) { for (int i = 0; i < NKEYS; i++) { unsigned char c = keys[i].code; if (((LM_KEYMAP[c >> 3] ^ km_drawn[c >> 3]) >> (c & 7)) & 1) draw_key(i); } }
				else for (int i = 0; i < NROWS; i++) draw_row(i);
				for (int j = 0; j < 16; j++) km_drawn[j] = LM_KEYMAP[j];
			}
		}
		if (tab == 0 && have && b->volume != seen_vol) draw_volume();
		if (tab == 1 && have && !cap && b->saved != seen_saved && b->ack_seq == seq) draw_body();
		return 0;
	}
	default:
		return 0;
	}
}
