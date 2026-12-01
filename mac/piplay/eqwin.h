/* SPDX-License-Identifier: MPL-2.0
 *
 * mac/piplay/eqwin.h - Aurora68 Play's Equaliser window (eqwin.c, 1 December 2026; docs/09 "The equaliser").
 */
#ifndef PIPLAY_EQWIN_H
#define PIPLAY_EQWIN_H
#include "toolbox.h"

struct eq_prefs {                      /* in the preferences' 1.9 tail (piplay.c) */
	short on, pre, preset, shown;      /* pre: tenths of a dB; preset: the pop-up's item, 0 Manual */
	signed char gain[10];              /* tenths of a dB, 32 Hz to 16 kHz */
	short pad;
	Rect r;                            /* the window's place */
};

void eqw_init(int colour);             /* after eqw_set_prefs: the settings go to the card */
void *eqw_window(void);
int eqw_shown(void);
void eqw_show(void);                   /* Controls > Equaliser... */
void eqw_close(void);
void eqw_update(void);
void eqw_activate(int on);
void eqw_click(EventRecord *ev);
void eqw_key(EventRecord *ev);
void eqw_poll(void);                   /* the meters */
int eqw_wants_time(void);              /* the event loop should come round often (the meters move) */
void eqw_get_prefs(struct eq_prefs *p);
void eqw_set_prefs(const struct eq_prefs *p);
#endif
