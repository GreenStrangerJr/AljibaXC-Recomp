// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * combat.c - hitbox registry, hit queries and player damage
 * (BOOT.BIN, ULES00841 v1.03). FUNCTIONAL (non-matching), PARTIAL.
 *
 * Flow per logic tick:
 *   hitbox_flip()      switch pools; recycle the one from two ticks ago
 *   objects update     hitbox_register() their boxes into the current pool;
 *                      hitbox_query_first/next() their boxes from LAST tick
 *   hitbox_resolve()   test pairs in the current pool, write results into boxes
 */
typedef unsigned char u8;
typedef unsigned int u32;

/* ---- box node (0x50 bytes), 2 pools x 60 at g_hitboxes (0x00480B10) ---- */
typedef struct HitNode {
    u32  unk0;
    struct HitNode *next, *prev;        /* +0x04, +0x08 */
    u32  unkC;
    float cx, cy, cz, cw;               /* +0x10 centre */
    void *owner;                        /* +0x20 key: owner's position vector */
    u32  unk24;
    u32  attrA;                         /* +0x28 byte0 bits0-4: role (see below) */
    u32  attrB;                         /* +0x2C bits 0-3: team; bits 16-22: DAMAGE;
                                           bits 28-31: target mask (collectors) */
    u32  hitA, hitB;                    /* +0x30, +0x34: OR of the other boxes' attrA/attrB */
    float unk38;
    float contact_x, contact_y;         /* +0x3C, +0x40 */
    u8   b44, b45, b46;                 /* +0x46 = other box's +0x45 */
} HitNode;

/* Roles (attrA bits 0-4), as used by hitbox_resolve (0x93FD0):
 *   bit 0x01            "source": its attributes are delivered to boxes it overlaps
 *   bits 0x02/0x08/0x10 "collector" classes: receive the attributes of sources
 * A pair (C collector, S source) registers a hit when:
 *   C != S, C.owner != S.owner, ((C.attrB >> 28) & (S.attrB & 0xF)) != 0,
 *   C's class bit is not already present in S.hitA (one hit per class per tick),
 *   and the rectangles overlap (hitbox_overlap, 0x94974).
 * On hit: C.hitA |= S.attrA; C.hitB |= S.attrB; C.contact = S.contact; C.b46 = S.b45.
 *
 * So the collector learns what touched it, and the damage travels in the
 * source's attrB byte 2. Confirmed on both sides:
 *   player hurtbox = collector, enemy attacks = sources  (player_take_hit)
 *   enemy bodies   = collectors, player attacks = sources (enemy_take_hit)
 *
 * hitbox_register's last two args are geometry, not roles: a6 chooses whether
 * the x offset is added or subtracted (facing), a7 goes to node+0x45 (id).
 *
 * item_screen_clear() registers a class-0x02 collector, team 1, whose
 * target mask (attrB >> 28) is 0: the resolver never pairs it with anything,
 * nothing queries its owner key (player+0x320), and no code outside the
 * hitbox module reads the pools. Statically the box is inert; the item's
 * visual effect (effect manager type 0x10) registers no boxes and
 * pickup_sound only plays "sesys" sound 0x13. How the screen is cleared is
 * still OPEN (candidates: a global polled by enemies while the effect runs,
 * or the box being a leftover). A runtime check - enemy HP at +0x118 after
 * collecting item 0x19 - settles it. */

/* ---- query (0x947A8 / 0x9487C): result record (0x1B bytes) ---- */
typedef struct {
    u32 attrA, attrB;                   /* +0x00 own attributes */
    u32 hitA, hitB;                     /* +0x08 collected; hitB byte2 & 0x7F = damage */
    float contact_x, contact_y;         /* +0x10 */
    u8  b44, b45, b46;                  /* +0x18.. */
} HitRecord;

/* Searches the PREVIOUS tick's pool for a box of `owner` with hitA|hitB != 0. */
int hitbox_query_first(void *mgr, void *owner, HitRecord *out);  /* 0x000947A8 */
int hitbox_query_next(void *mgr, HitRecord *out);                /* 0x0009487C */

/* ---- player damage ---- */
extern u8 g_stats[];                    /* health for player 1 and 2, 0..92 */
int  stat_get(int player);
void stat_add(int delta, int player);
extern u8 g_last_hit_protect;           /* 0x0047C3B0 */
extern int D_002EE474;                  /* set during ad hoc play */
void func_0011FC8C(HitRecord *r);       /* likely sends the hit to the other PSP */

typedef struct Player Player;
struct Player {
    void **vtbl;
    /* ... */
};
#define P_U8(p, off)  (((u8 *)(p))[off])
#define P_U32(p, off) (*(u32 *)((u8 *)(p) + (off)))
#define PLAYER_INDEX(p) ((~P_U8(p, 0x466)) & 1)   /* +0x466 = 1 for player 1 */

/* 0x0008BF4C */
void player_take_hit(Player *p, HitRecord *r)
{
    int dmg;

    P_U32(p, 0x3E0) = r->attrA; P_U32(p, 0x3E4) = r->attrB;
    P_U32(p, 0x3E8) = r->hitA;  P_U32(p, 0x3EC) = r->hitB;
    P_U8(p, 0x3F8)  = r->b44;

    if (P_U32(p, 0x2A0) == 1) {         /* character 1 = Maria: 1.5x damage */
        dmg = (int)((P_U8(p, 0x3EE) & 0x7F) * 1.5f);
        if (dmg > 92) dmg = 92;
        P_U8(p, 0x3EE) = (P_U8(p, 0x3EE) & 0x80) | (dmg & 0x7F);
    }
    if (g_last_hit_protect) {           /* never dies from one hit: leaves 1 HP */
        int hp = stat_get(0);           /* note: always player 1's health */
        if ((P_U8(p, 0x3EE) & 0x7F) >= hp)
            P_U8(p, 0x3EE) = (P_U8(p, 0x3EE) & 0x80) | ((hp - 1) & 0x7F);
    }
    ((void (*)(Player *, int))p->vtbl[0x40 / 4])(p, 4);   /* -> hurt state */
    if (D_002EE474 && P_U8(p, 0x466))
        func_0011FC8C(r);
}

/* In richter_state_update (0x000EDEA0), and the same in maria_state_update
   (0x000FAD64), the hurt state applies it: */
static void player_apply_damage(Player *p)
{
    stat_add(-(P_U8(p, 0x3EE) & 0x7F), PLAYER_INDEX(p));
    if (((P_U32(p, 0x3E8) << 14) >> 22) & 0x80)   /* instant-kill bit in hitA */
        stat_add(-92, PLAYER_INDEX(p));
}

/* ---- enemy damage ----
 * enemy_take_hit (0x00074D48): queries the enemy's boxes, then
 *     dmg = record.hitB byte2 & 0x7F                 (the attack's damage)
 *     if (enemy->dmg_table)                          (+0x230: per-enemy remap)
 *         dmg = enemy->dmg_table[dmg] != 0xFF ? enemy->dmg_table[dmg] : dmg;
 *     enemy->pending = dmg                           (+0xDE)
 * then in the enemy's update (e.g. func_00068D08, func_0007AB60):
 */
typedef struct {
    u8  pad0[0xC];
    u32 flags;              /* +0x0C bit0 = hit this tick; 0x100000 = can't be killed */
    u8  pad1[0xDE - 0x10];
    u8  pending;            /* +0xDE */
    u8  pad2[0x118 - 0xDF];
    u8  hp;                 /* +0x118 */
    u8  pad3;
    unsigned short points;  /* +0x11A score on defeat */
    u8  pad4[0x230 - 0x11C];
    u8 *dmg_table;          /* +0x230 resistance/weakness table, 0xFF = unchanged */
} Enemy;
void score_add(u32 pts);

static void enemy_apply_damage(Enemy *e)
{
    if (!(e->flags & 1))
        return;
    if (e->pending < e->hp)
        e->hp -= e->pending;
    else
        e->hp = (e->flags & 0x100000) ? 1 : 0;
    /* on hp == 0 (later in the update): score_add(e->points) */
}
