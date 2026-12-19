// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * events.c - item pickups, player status, progress flags and timed-course
 * rewards (BOOT.BIN, ULES00841 v1.03). FUNCTIONAL (non-matching), PARTIAL.
 */
typedef unsigned char u8;
typedef unsigned int u32;

/* ---- player status block @ 0x3F5A28 ---- */
extern u8  g_stats[];               /* 0x3F5A28: health of player 1 and 2, 0..92 */
extern u8  g_hearts[];              /* 0x3F5A2A: 0..99 */
extern u32 g_score;                 /* 0x3F5A30: 0..9,999,999 */
extern u32 g_extend_points;         /* 0x3F5A34: extra life every 20,000 */
extern u32 g_counter;               /* 0x3F5A38: 0..9,999, meaning unknown */
extern u8  g_lives;                 /* 0x3F5A3C: 0..99 */
void func_00050F08(int);            /* called with 100 after a life is added */

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* i = player index (0/1); the pickups pass the picking player's index */
/* 0x00050CFC */ int  stat_get(int i)              { return g_stats[i]; }
/* 0x00050F38 */ void stat_add(int d, int i)       { g_stats[i]  = clamp(g_stats[i]  + (signed char)d, 0, 92); }
/* 0x00050F78 */ void hearts_add(int d, int i)     { g_hearts[i] = clamp(g_hearts[i] + (signed char)d, 0, 99); }
/* 0x00051044 */ void counter_add(u32 n)           { g_counter += n; if (g_counter > 9999) g_counter = 9999; }
/* 0x0005106C */ void lives_add(int d)
{
    g_lives = clamp(g_lives + (signed char)d, 0, 99);
    func_00050F08(100);                         /* probably the 1UP sound */
}
/* 0x00050FB8 */ void score_add(u32 pts)
{
    g_score += pts;         if (g_score >= 10000000) g_score = 9999999;
    g_extend_points += pts; if (g_extend_points >= 10000000) g_extend_points = 9999999;
    if (g_extend_points >= 20000) { g_extend_points -= 20000; lives_add(1); }
}

/* ---- progress flags: 49 bytes at save+0x40 (0x37015C) ---- */
extern u8  g_progress[49];          /* global copy */
extern u8  g_progress_complete[3];  /* save+0x71..0x73 */
extern int g_save_slot;             /* slot records: base &g_save_slot, 0x1FC each */
#define SLOT_REC(off) (((u8 *)&g_save_slot)[g_save_slot * 0x1FC + (off)])

/* 0x0002D43C - reads the CURRENT SLOT's copy */
int progress_flag_get(int n) { return SLOT_REC(0x140 + n); }

/* 0x0002D46C */
void progress_flag_set(int n)
{
    int i, total = 0;
    g_progress[n] = 1;
    SLOT_REC(0x140 + n) = 1;
    for (i = 0; i < 49; i++) total += g_progress[i];
    if (total == 49) {                  /* everything collected: reward flags */
        g_progress_complete[0] = g_progress_complete[1] = g_progress_complete[2] = 1;
        SLOT_REC(0x171) = SLOT_REC(0x172) = SLOT_REC(0x173) = 1;
    }
}
void set_extra_unlocked(int id, u8 v);  /* unlock.c */

/* ---- event_dispatch (0x848CC): item pickups ----
 * obj+0x40B is a busy flag; nothing is picked up while health is 0.
 * Every handled case ends with pickup_sound(obj, id, 2, 0, 0, 1): it plays
 * sound effect `id` (0x11..0x1A) from the "sesys" bank; not item behaviour. */
typedef struct { u8 pad[0x40B]; u8 busy; u8 pad2[0x466 - 0x40C]; u8 f466; } Picker;
void pickup_sound(Picker *o, int se_id, int a, int b, int c, int d);  /* 0x0008AB90: plays a 'sesys' sound */
void subweapon_pickup(Picker *o, int code);   /* 0x00089478, below */
void func_001A9810(int);

int event_dispatch(Picker *o, u32 code)
{
    if (o->busy) return 0;
    if (stat_get(0) == 0) return 0;     /* dead */
    o->busy = 1;
    code &= 0xFF;
    if (code >= 0x50) return 0;

    switch (code) {
    case 0x01 ... 0x07:                 /* sub-weapons (which code is which: open) */
        subweapon_pickup(o, code);
        pickup_sound(o, 0x11, 2, 0, 0, 1);
        return 1;
    /* Both health cases also test o->f466 first (role not yet known). */
    case 0x0B:                          /* restore health to full; if already full: */
    case 0x08 ... 0x0A:                 /*   +1000 points instead (kind 0x19) */
    case 0x0C ... 0x13:                 /* other codes: +40 health */
        if (stat_get(0) == 92) { score_add(1000); func_001A9810(3); pickup_sound(o, 0x19, 2, 0, 0, 1); }
        else { stat_add(code == 0x0B ? 92 : 40, 0); pickup_sound(o, 0x1A, 2, 0, 0, 1); }
        return 1;
    case 0x14: lives_add(1);            pickup_sound(o, 0x12, 2, 0, 0, 1); return 1;  /* 1UP; amount and a2 inferred */
    case 0x15: counter_add(1);  score_add(100);  pickup_sound(o, 0x19, 2, 0, 0, 1); return 1;  /* counter amount inferred */
    case 0x16: counter_add(4);  score_add(400);  pickup_sound(o, 0x19, 2, 0, 0, 1); return 1;
    case 0x17: counter_add(7);  score_add(700);  pickup_sound(o, 0x19, 2, 0, 0, 1); return 1;
    case 0x18: counter_add(10); score_add(1000); pickup_sound(o, 0x19, 2, 0, 0, 1); return 1;
    case 0x19: /* item_screen_clear() registers a screen-sized box with damage
                  92 that the resolver never matches (target mask 0, see
                  combat.c); func_00089DD8(o, 0x10) adds a visual-only effect.
                  How enemies are cleared is still open. */
               pickup_sound(o, 0x13, 2, 0, 0, 1); return 1;
    case 0x1A: /* func_0008CC34: timed_state_set(player+0x30, 10) -> a timed
                  player state (+0x1EC/+0x208 = 10, flag 0x10 at +0x215) */
               pickup_sound(o, 0x14, 2, 0, 0, 1); return 1;
    case 0x1B: hearts_add(1, 0);  pickup_sound(o, 0x18, 2, 0, 0, 1); return 1;  /* a0 for 0x1B inferred */
    case 0x1C: hearts_add(5, 0);  pickup_sound(o, 0x18, 2, 0, 0, 1); return 1;
    case 0x1D: hearts_add(50, 0); pickup_sound(o, 0x18, 2, 0, 0, 1); return 1;
    case 0x1E: /* status byte 0x3F5A41 = 1; sound_key_off(&g_sound, 0) (likely
                  stops the music); kind 0x17; extra handling in ad hoc
                  sessions (g_game_session == 1). Fits a stage-clear pickup,
                  unconfirmed. */ return 1;
    case 0x29 ... 0x4D: progress_flag_set(code - 0x1D); return 1;   /* entries 12..48 */
    case 0x4E ... 0x4F: set_extra_unlocked(code - 0x4E, 1); return 1; /* PC Engine, SOTN */
    default: return 0;                  /* 0x00, 0x1F..0x28 */
    }
}

/* ---- timed-course rewards (TaskGame_update, 0x55B84; runs at code 300) ----
 * This is part of the AD HOC (two-PSP) mode. Just before it, the host sends
 * its g_run_timer to the partner (net_send_msg(9, &g_run_timer)) and the
 * other side receives it. g_course lives in the session block (0x486EE8,
 * cleared by session_init, called only from TaskNet_update) and is written
 * only by course_set from network code, so outside a session it stays 0.
 * The host also shuffles a list of up to 15 entries (Fisher-Yates) and sends
 * it; both sides store it with session_set_order (0x486F14).
 * g_run_timer (0x2EE494) counts 60 Hz ticks. Best unowned tier is awarded:
 *
 *   course | < tier 1          | < tier 2          | < tier 3
 *   -------+-------------------+-------------------+------------------------
 *     1    | 9:00  flag 0x1F   | 11:00 flag 0x19   | 15:00 UNLOCK PEKE (extra 2)
 *     2    | 9:00  flag 0x29   | 11:00 flag 0x28   | 15:00 flag 0x20
 *     0/.. | 20:00 flag 0x30   | 24:00 flag 0x2E   | 30:00 flag 0x2D
 *
 * (thresholds are tick counts 32401/39601/54001 and 72001/86401/108001)
 */

/* ---- 0x00089478: sub-weapon pickup (one slot, swap-and-drop) ---- */
typedef struct { u8 pad[0x400]; signed char facing; u8 pad1[4]; u8 held; } Holder; /* +0x400, +0x405 */
extern u8 g_subweapon;              /* 0x3F5A2C: persists in the status block */
void *operator_new(u32);
void spawn_dropped_item(Holder *h, int code, int vx);  /* inlined: TaskObject, 0x540 bytes */

void subweapon_pickup_impl(Holder *h, int code, int store_global)
{
    int old = h->held;
    if (store_global)               /* only when obj+0x466 is set */
        g_subweapon = code;
    if (old) {
        if (old == code) old = 0x1C;            /* duplicate -> drops +5 hearts */
        spawn_dropped_item(h, old, h->facing ? -50 : 50);
    }
    h->held = code;
}

/* ---- hitbox registry: g_hitboxes @ 0x00480B10 ----
 * Two pools x 60 nodes x 0x50 bytes, double-buffered: every tick
 * hitbox_flip() (0x94518) switches pools and recycles everything in the newly
 * current one, so a box registered on one tick is tested on the next and then
 * freed. hitbox_resolve() (0x93FD0, also per tick) runs hitbox_overlap()
 * (0x94974, rectangle tests) across entries. Node fields: centre +0x10..+0x1C,
 * owner +0x20, attribute words +0x28/+0x2C, +0x38 float, +0x45 byte. */
typedef struct { float x, y, z, w; } Vec4;
typedef struct { float left, top, right, bottom; } Rect;
extern char g_camera[], g_hitboxes[];
void camera_view_rect(void *cam, Rect *out, int unk);                  /* 0x0004D260 */
void hitbox_register(void *mgr, Vec4 *centre, u32 attr_a, u32 attr_b,
                     float ox, float oy, float w, float h, int a6, int a7); /* 0x00094620 */

/* 0x0008DCCC */
void item_screen_clear(u8 *player)
{
    Rect r;
    u8 a[4] = {0}, b[4] = {0};
    Vec4 *c = (Vec4 *)(player + 0x320);

    a[0] = (a[0] & ~0x1F) | 0x02;               /* attribute bitfields */
    b[0] = (b[0] & 0xF0) | 0x01;                /* team 1 (player side) */
    b[0] = (b[0] & 0x0F) | 0x20;                /* byte0 high nibble = 2 */
    b[1] = 0x10;
    b[2] = (b[2] & 0x80) | 0x5C;                /* 92 = max health; plausibly damage */
    b[3] = (b[3] & ~0x08) | ((*(u32 *)(player + 0x2A0) & 1) << 3);   /* character (0 Richter, 1 Maria) */

    camera_view_rect(g_camera, &r, 0);
    c->x = (r.left + r.right) / 2.0f;
    c->y = (r.top + r.bottom) / 2.0f;
    c->z = 0.0f;
    c->w = 1.0f;
    hitbox_register(g_hitboxes, c, *(u32 *)a, *(u32 *)b,
                    0.0f, 0.0f, r.right - r.left, r.bottom - r.top, 1, -1);
}
