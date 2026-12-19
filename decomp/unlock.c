// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * unlock.c - how the extras menu is built and how extras get unlocked
 * (BOOT.BIN, ULES00841 v1.03). FUNCTIONAL (non-matching) decompilation.
 *
 * Extras: id 0 = PC Engine games (PCE.ELF), 1 = Symphony of the Night
 * (PS.ELF), 2 = Peke (PEKE.ELF). TaskOpening lists only unlocked ones.
 */
#include <string.h>
typedef unsigned char u8;

#define SAVE_SIZE 0x20AD0           /* 133,840 bytes */
extern u8  g_save[SAVE_SIZE];       /* 0x0037011C save-data block */
extern u8  g_save_shadow[SAVE_SIZE];/* 0x00390BEC copy for change detection */
#define g_extra_unlocked (g_save + 0x10)   /* 0x0037012C: u8[3] */
extern int g_save_slot;             /* 0x003701AC: current slot index (also a record base) */
int g_unlock_notice;                /* 0x002EE478 */

/* 0x0002C3E8 */ int extra_unlocked(int id) { return g_extra_unlocked[id]; }
/* 0x0002C3FC */ int extras_unlocked_count(void)
{ return g_extra_unlocked[0] + g_extra_unlocked[1] + g_extra_unlocked[2]; }
/* 0x0002C420 */ int save_word(int i) { return ((int *)g_save)[i]; }
/* 0x0002C3B0 */ void save_snapshot(void) { memcpy(g_save_shadow, g_save, SAVE_SIZE); }
/* 0x0002C3CC */ int save_changed(void) { return memcmp(g_save_shadow, g_save, SAVE_SIZE); }

/* 0x0002CDE8 - records the unlock globally and in the current slot's record.
   Slot records are 0x1FC bytes; the flag sits at +0x3E+id from &g_save_slot. */
void set_extra_unlocked(int id, u8 value)
{
    u8 *slots = (u8 *)&g_save_slot;
    slots[g_save_slot * 0x1FC + 0x3E + id] = value;
    g_extra_unlocked[id] = value;
}

/* TaskOpening_update, block at 0x3D4C8: build the extras menu */
typedef struct { int cursor, delay, count, items[5]; } ExtrasMenu;  /* +0x3C,+0x48,+0xEC,+0xDC */
static void build_extras_menu(ExtrasMenu *m)
{
    int id;
    m->count = 0;
    for (id = 0; id < 3; id++)
        if (extra_unlocked(id))
            m->items[m->count++] = id;
    m->items[m->count] = 3;         /* trailing entry, not counted (probably "back") */
    m->cursor = 0;
    m->delay = 0;
}

/* Where unlocks happen (only two callers of set_extra_unlocked):
 *
 * 1. Peke (extra 2): TaskGame_update's timed-course results (0x55B84), course 1
 *    finished in under 15:00 (54001 ticks) when the faster tiers (9:00 -> flag
 *    0x1F, 11:00 -> flag 0x19) don't apply or are already owned. This results
 *    flow belongs to the ad hoc mode: the course is a network-session field
 *    and the timer is synced between the two PSPs. See events.c.
 *
 * 2. PC Engine games (extra 0) and SOTN (extra 1): item pickups, codes 0x4E and
 *    0x4F in event_dispatch (0x848CC). Code 0x50 is outside the switch, so Peke
 *    has no pickup. See events.c.
 */
