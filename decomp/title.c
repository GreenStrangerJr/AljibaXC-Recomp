// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * title.c - TaskTitle and TaskGame::init (BOOT.BIN, ULES00841 v1.03)
 * FUNCTIONAL (non-matching) decompilation, PARTIAL. Not compiled by the Makefile.
 *
 * Scene flow between the front-end tasks (each spawns its successor and then
 * destroys itself, see opening.c):
 *
 *   TaskOpening --(menu)-------------> TaskTitle
 *   TaskOpening --(start, mode 0/1/2)> TaskGame          session = 2 at 0x3F798
 *   TaskOpening --(extra)------------> g_next_program -> LoadExec PCE/PS/PEKE
 *   TaskTitle   --(back)-------------> TaskOpening(mode 1)
 *   TaskTitle   --(start)------------> TaskGame          session = 2
 *   TaskTitle   --(multiplayer)------> TaskGame + TaskNet session = 3
 *   TaskGame    --(end, session 1)---> TaskNet
 *   TaskGame    --(end, session 0)---> TaskOpening(mode 0) if mode == 1, else TaskTitle
 *   TaskGame    --(end, other)-------> TaskOpening(mode 4)  (starts black, state 200)
 */
typedef struct Task Task;

int g_game_session;                 /* 0x002EE470: how TaskGame was started; see table */
int D_002EE474;
#include <string.h>
void fade_set(int level);
int  func_0002CA54(int);            /* not yet identified */
int  func_0002CAD4(int);            /* not yet identified */

/* ---- TaskTitle: 0x8020 bytes, vtbl 0x002EC7A8 ---- */
typedef struct TaskTitle {
    unsigned char base[0x30];
    int state;                      /* +0x30 */
    int unk34;
    int mode;                       /* +0x38 from task_add's arg */
    /* +0x3C..+0x54, +0x98..+0xAC zeroed */
    unsigned char pad[0xA0 - 0x3C];
    int unkA0;                      /* = 10 */
    int unkA4;
    int unkA8;                      /* = 24 */
    int unkAC;
    int unkB0;                      /* = 32 */
    unsigned char unkB4[8];         /* memset 0 */
    int unkBC;
    int unkC0;                      /* = 1 */
    int unkC4;                      /* = func_0002CA54(0) */
    int unkC8;                      /* = func_0002CAD4(1) */
    int unkCC;                      /* = 1 */
    int unkD0;                      /* = func_0002CAD4(1) */
    int unkD4;                      /* = 1 */
    /* ... +0x8008 cleared by init ... */
} TaskTitle;

/* 0x000965F4 */
int TaskTitle_init(TaskTitle *self, int *arg)
{
    self->state = 0;
    self->unk34 = 0;
    self->unkA0 = 10;
    self->unkA8 = 24;
    self->unkB0 = 32;
    memset(self->unkB4, 0, 8);
    self->unkC0 = 1;
    self->unkC4 = func_0002CA54(0);
    self->unkC8 = func_0002CAD4(1);
    self->unkCC = 1;
    self->unkD0 = func_0002CAD4(1);
    self->unkD4 = 1;
    *(int *)((char *)self + 0x8008) = 0;
    D_002EE474 = 0;
    if (arg)
        self->mode = *arg;
    fade_set(255);                  /* start black; update fades in */
    return 1;
}

/* TaskTitle_update (0x96714, 20 KB): d-pad state machine with about 47
 * states in blocks 1-34, 100-120 and 130-151. Spawns at 0x97450
 * TaskOpening(mode 1), 0x99140 TaskGame + TaskNet (session 3), 0x9A358
 * TaskGame (session 2), always with fade_out_step() first. */

/* ---- TaskGame: 0x8624 bytes, vtbl 0x002EC5BC ---- */
typedef struct TaskGameHead {
    unsigned char base[0x30];
    int state;                      /* +0x30 */
    int mode;                       /* +0x34 from arg; 0 when spawned without one */
    int f38[10];                    /* +0x38..+0x5C zeroed */
    int f60;
    unsigned char f64[0x2A];        /* memset 0 */
    /* +0x10C..+0x12C zeroed */
} TaskGameHead;

/* 0x00051114 */
int TaskGame_init(TaskGameHead *self, int *arg)
{
    int i;
    self->mode = arg ? *arg : 0;
    self->state = 0;
    for (i = 0; i < 10; i++) self->f38[i] = 0;
    self->f60 = 0;
    memset(self->f64, 0, 0x2A);
    /* fields +0x10C..+0x12C = 0 */
    if (self->mode == 2)
        self->state = 55;           /* skips the normal start sequence */
    return 1;
}
/* The mode is read once more, in TaskGame_update's exit block (0x56F4C), to
 * choose between TaskOpening(mode 0) and TaskTitle when session == 0. */
