// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * rush.c - the ad hoc timed "rush" courses (BOOT.BIN, ULES00841 v1.03)
 * FUNCTIONAL (non-matching) decompilation, PARTIAL.
 *
 * A two-PSP mode run from TaskNet_update. The host picks a course with the
 * menu cursor (TaskNet field +0x38); TaskNet builds a list of up to 15
 * entries, sends it (with the course as byte 15) to the partner, and both
 * sides store it (session_set_order -> 0x486F14) and the course (course_set
 * -> g_course 0x486F00). Each entry is one timed encounter; the run timer is
 * synced at the end and rewards come from the table in events.c.
 *
 * rush_course_table (0x2C8350), 4 rows x 15 bytes, 255 = end:
 *   row 0: 105 107 109 111 113 115 117 119 121 123 125 127 129      (13)
 *   row 1: 105 109 113 117 121 125 127                              (7)
 *   row 2: 107 111 115 119 123 125 129                              (7)
 *   row 3: 105 107 109 111 113 115 117 119 121 123 125 127 129 131  (14)
 * The IDs are odd numbers 105..131; what each refers to (plausibly a boss
 * arena or room) is not identified in the code.
 *
 * Reward tiers match the lengths: courses 1 and 2 (7 entries) use
 * 9:00/11:00/15:00, courses 0 and 3 (13-14 entries) use 20:00/24:00/30:00.
 */
typedef unsigned char u8;

extern u8 rush_course_table[4][15];
extern int g_save_slot;
#define SLOT_U8(off) (((u8 *)&g_save_slot)[g_save_slot * 0x1FC + (off)])

/* 0x0002CBAC / 0x0002CBDC: per-slot byte array at slot+0x2E+n */
int  slot_flag_get(int n)        { return SLOT_U8(0x2E + n); }
void slot_flag_set(int n, u8 v)  { SLOT_U8(0x2E + n) = v; }

float rand_float(void);              /* 0x00028FE8, presumably [0,1) */
void  net_send_block(u8 *buf, int len);  /* 0x000D57F0 */
void  course_set(int course);
void  session_set_order(u8 *order);

/* TaskNet_update, 0x0D7650..0x0D785C (host side) */
static void rush_start(int cursor)
{
    u8 list[16] = {0};
    int n, i;

    if (cursor == 0) {                       /* Random */
        for (i = 0; i < 4; i++)              /* first four always included */
            list[i] = rush_course_table[0][i];
        n = 4;
        for (i = 4; i < 13; i++)             /* the rest only if unlocked in this file */
            if (slot_flag_get(i + 1))
                list[n++] = rush_course_table[0][i];
        for (i = 0; i < n; i++) {            /* Fisher-Yates shuffle */
            int j = (int)(rand_float() * (n - 1) + 0.5f);
            u8 t = list[i]; list[i] = list[j]; list[j] = t;
        }
    } else {                                 /* fixed course: copy its row */
        for (i = 0; i < 15; i++)
            list[i] = rush_course_table[cursor][i];
    }
    list[15] = (u8)cursor;
    net_send_block(list, 16);
    course_set(list[15]);
    session_set_order(list);
}

/* Per-slot flags: TaskGame_update at 0x546A4 sets g_game_phase = 6 and then
 * slot_flag_set(area_slot_flag_table[g_area], 1), where the table
 * (0x2C0CC8) maps area 0 -> 0, areas 7,8 -> 1,2, areas 16,17 -> 3,4 (others
 * none). Flags 0xD, 0xE, 0xF are set by constant calls in TaskOpening and
 * TaskGame. Which events set flags 5..12 (needed for Random entries 4..12)
 * is not yet identified. */
