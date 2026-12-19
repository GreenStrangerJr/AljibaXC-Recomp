// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * opening.c - TaskOpening, the front end (BOOT.BIN, ULES00841 v1.03)
 * FUNCTIONAL (non-matching) decompilation, PARTIAL. Not compiled by the Makefile.
 *
 * TaskOpening is the first scene registered by game_init. Its update()
 * (0x3BDC4, 15.6 KB) is a state machine driven by the d-pad; its draw()
 * (0x41388, 32 KB) renders it. It is the hub of the whole game:
 *   - spawns TaskTitle (title screen), TaskGame (the game), TaskNet (ad hoc)
 *   - launches the extras by setting g_next_program, which makes main()
 *     leave the frame loop and sceKernelLoadExec PCE.ELF / PS.ELF / PEKE.ELF
 *   - after spawning a successor it DESTROYS ITSELF mid-update and then keeps
 *     running a shared tail that reads and writes its own freed fields
 *     (see "Original bugs" below).
 */
typedef unsigned int u32;
typedef struct Task Task;           /* see task.c */
typedef struct TaskManager TaskManager;
extern TaskManager g_task_manager;

/* ---- globals ---- */
extern int  g_boot_code;            /* 0x002EE45C: 1 = cold boot, else code passed back by a sub-program */
extern int  g_next_program;         /* 0x002EE460: 1 PCE, 2 PS (SOTN), 3 PEKE */
int g_returned_flag1;               /* 0x003ED5AC: set when relaunched by a sub-program */
int g_returned_flag2;               /* 0x003ED5B0 */
extern char g_pad[];                /* 0x002EE8AC controller object */
int  pad_pressed(void *pad, u32 buttons);   /* 0x00120A60 */

#define PSP_CTRL_UP    0x0010
#define PSP_CTRL_RIGHT 0x0020
#define PSP_CTRL_DOWN  0x0040
#define PSP_CTRL_LEFT  0x0080

/* ---- screen fade: 0 = clear .. 255 = black, 32 per tick ---- */
int g_fade_level;                   /* 0x0048661C */
void fade_set(int level) { g_fade_level = level; }                    /* 0x000BD958 */
int  fade_out_step(void)                                              /* 0x000BD8D8 */
{
    int v = g_fade_level + 32;
    g_fade_level = v < 0 ? 0 : (v > 255 ? 255 : v);
    return g_fade_level == 255;
}
int  fade_in_step(void)                                               /* 0x000BD918 */
{
    int v = g_fade_level - 32;
    g_fade_level = v < 0 ? 0 : (v > 255 ? 255 : v);
    return g_fade_level == 0;
}
/* fade_draw (0x000BD964): full-screen 480x272 black rectangle, alpha = level */

/* ---- object layout (fields identified so far) ---- */
typedef struct TaskOpening {
    unsigned char base[0x30];       /* Task, see task.c */
    int   state;                    /* +0x30 */
    int   entry_mode;               /* +0x34 from task_add's arg; 0 = cold start */
    int   unk38;
    int   cursor;                   /* +0x3C selected menu item */
    int   unk40, unk44;
    int   delay;                    /* +0x48 frame counter before launching */
    int   unk4C;
    int   unk50;                    /* +0x50 = 24 at init */
    float cursor_target[2];         /* +0x54 x, y */
    float unk5C[2];
    float cursor_pos[2];            /* +0x64 x, y: eases 40%/tick toward target */
    unsigned char unk6C[0x94 - 0x6C];
    int   unk94;                    /* +0x94 = 3 at init and before state 404 */
    unsigned char unk98[0xDC - 0x98];
    int   items[5];                 /* +0xDC menu item types: 0 PCE, 1 PS, 2 PEKE */
    int   unkF0;                    /* +0xF0 = 1 at init */
} TaskOpening;

void func_000BD958(int);            /* = fade_set */
void func_0007F32C(void *);         /* subsystem D_004450D0, called at the end of init */
extern char D_004450D0[];

/* 0x0003BC68 */
int TaskOpening_init(TaskOpening *self, int *arg)
{
    self->entry_mode = arg ? *arg : 0;
    self->state = 0;
    /* fields +0x38..+0x4C, +0x98..+0xEC zeroed */
    self->unk50 = 0x18;
    self->unk94 = 3;
    self->unkF0 = 1;

    if (g_boot_code == 1) {                 /* cold boot */
        switch (self->entry_mode) {
        case 0: break;                      /* normal start: state 0 */
        case 1:
        case 2: self->state = 200; break;
        case 3: fade_set(0);   g_returned_flag2 = 0; self->state = 200; break;
        case 4: fade_set(255);                       self->state = 200; break;
        }
    } else {                                /* relaunched by PCE/PS/PEKE.ELF */
        g_returned_flag1 = 1;
        g_returned_flag2 = 1;
    }
    func_0007F32C(D_004450D0);
    return 1;
}

/* ---- update(): state machine (0x3BDC4) ----
 *
 * Every tick it first reads the d-pad into deltas:
 *   dy = Up ? -1 : Down ? +1 : 0;   dx = Left ? -1 : Right ? +1 : 0;
 * then runs the current state. States are grouped in blocks; meanings below
 * are still to be determined except where noted:
 *   1, 2, 3, 4, 16, 80
 *   100, 108
 *   200                 entry point for modes 1-4
 *   255
 *   400-427             (400 0x190 ... 423 0x1A7; 404 0x194 is a common return)
 *   500, 502
 *   600-673             (0x258 ... 0x2A1)
 *   700                 (0x2BC)
 *
 * Launching an extra (the block containing 0x3D914):
 */
static void opening_launch_selected(TaskOpening *self)
{
    if (!fade_out_step())                   /* 8 ticks to black */
        return;
    if (++self->delay < 31)                 /* then ~half a second */
        return;
    switch (self->items[self->cursor]) {
    case 0: g_next_program = 1; break;      /* PCE.ELF  - PC Engine games */
    case 1: g_next_program = 2; break;      /* PS.ELF   - Symphony of the Night */
    case 2: g_next_program = 3; break;      /* PEKE.ELF */
    }
}

/* Spawning a successor (pattern used at 0x3C4DC, 0x3C838, 0x3CA00, 0x3F7B0 for
 * TaskGame, 0x3D1AC for TaskTitle, 0x3C690 for TaskNet):
 *
 *     int mode = 2;                        // TaskGame modes seen: 0, 1, 2
 *     Task *t = operator_new(0x8624);      // TaskGame; TaskTitle 0x8020, TaskNet 0xA4
 *     if (t) { Task_ctor(t); t->vtbl = &TaskGame_vtbl; ...inlined ctor... }
 *     task_add(&g_task_manager, t, &mode, "TaskGame", 0, 26);
 *     task_manager_destroy(&g_task_manager, (Task *)self);   // frees self
 *     goto tail;
 *   tail:                                  // shared by every state
 *     self->cursor_pos[0] += (self->cursor_target[0] - self->cursor_pos[0]) * 0.4f;
 *     self->cursor_pos[1] += (self->cursor_target[1] - self->cursor_pos[1]) * 0.4f;
 *     ...
 *
 * TaskTitle is spawned right after func_00027B20(D_002EE260, 3), probably
 * starting the title music.
 *
 * Original bugs: after task_manager_destroy(self) the tail reads AND writes
 * self's freed fields. It works on hardware because the heap keeps no
 * bookkeeping at those offsets of a freed block; static recompilation keeps
 * the guest heap, so behaviour is identical. A native reimplementation must
 * not free self before the tail runs.
 */
