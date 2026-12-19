// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * game.c - game_init / game_frame for BOOT.BIN (ULES00841 v1.03)
 * FUNCTIONAL (non-matching) decompilation. Not compiled by the Makefile.
 *
 * The game is C++ (vtables with offset-to-top/RTTI slots, `new` = alloc +
 * NULL check + ctor, 22 global constructors) although the ELF's .comment
 * only names the MW MIPS C Compiler. Classes are modelled as structs here.
 *
 * Unknown subsystems keep their addresses; each is a global object with
 * init/update/draw methods.
 */
typedef unsigned int u32;
typedef unsigned int SceSize;
typedef int SceUID;

/* --- syscalls --- */
SceUID sceKernelCreateCallback(const char *name, int (*fn)(int, int, void *), void *arg);
int sceKernelRegisterExitCallback(SceUID cb);
int sceKernelChangeCurrentThreadAttr(int unk, unsigned attr);
int sceUtilityGetSystemParamInt(int id, int *value);
u32 sceKernelGetSystemTimeLow(void);
void sceKernelDcacheWritebackAll(void);
int sceDisplayGetVcount(void);
int sceDisplayWaitVblankStart(void);
int sceDisplayWaitVblankStartCB(void);

#define PSP_THREAD_ATTR_VFPU          0x4000
#define PSP_SYSTEMPARAM_ID_INT_LANGUAGE 8

/* --- graphics library (statically linked, libgu-shaped) --- */
void gu_init(void);
void gu_start(int cid, void *list, int size);
void gu_call_list(void *list);          /* probably: submit a built list from the kick list */
int  gu_flush(void);
void gu_set_callback(int signal, void (*cb)(int));
int  gu_sync(int mode, int what);
int  gu_display(int on);
void *gu_swap_buffers(void);
void gu_draw_buffer(int psm, void *fbp, int width);
void gu_disp_buffer(int w, int h, void *dispbp, int width);
void gu_depth_buffer(void *zbp, int width);
void gu_offset(u32 x, u32 y);
void gu_viewport(int cx, int cy, int w, int h);
void gu_scissor(int x, int y, int w, int h);
void gu_enable(int state);
void gu_depth_range(int near, int far);

#define SCR_W 480
#define SCR_H 272
#define BUF_W 512
#define GU_PSM_8888 3
#define LIST_SIZE 0x40000

extern unsigned char g_gu_list_main[2][LIST_SIZE];  /* 0x002EF840, double-buffered */
extern unsigned char g_gu_list_kick[0x200];         /* 0x002EF640 */
int g_gu_list_index = -1;                           /* 0x002364A8 */
int g_gu_list_used;                                 /* 0x0036F840 */

/* --- task system --- */
typedef struct Task Task;
typedef struct TaskManager TaskManager;
extern TaskManager g_task_manager;                  /* 0x002EE950 */
void *operator_new(SceSize size);                     /* 0x0004A0E0 */
Task *Task_ctor(Task *t);                           /* 0x0004A028 */
void task_manager_init(TaskManager *m);             /* 0x0004A1DC */
void task_manager_update(TaskManager *m);           /* 0x0004A23C */
void task_manager_draw(TaskManager *m);             /* 0x0004A2BC */
void *task_add(TaskManager *m, Task *t, void *arg, const char *name, int a4, int a5); /* 0x0004A318 */
Task *EffectManager_ctor(void *mem);                /* 0x0003124C, size 0x160 */
Task *EventScriptManager_ctor(void *mem);           /* 0x00175C5C, size 0x260 */
extern void *TaskOpening_vtbl[];                    /* 0x002EC510 */

void *g_effect_manager;                             /* 0x002EF620 */
void *g_effect_manager2;                            /* 0x003B2AA4 */

/* --- globals --- */
extern int g_language;      /* 0x002EE464 */
int g_language2;            /* 0x002EE468 */
int g_frame_substep;        /* 0x002EE488: 0 or 1, which logic tick of the frame */
int g_frame_count;          /* 0x002EE490: +1 per vblank waited, i.e. twice a frame */
int g_vcount_last;          /* 0x0036F854 */
u32 g_perf_frame_start;     /* 0x0036F844 */
u32 g_perf_mid;             /* 0x0036F848 */
float g_perf_load;          /* 0x0036F84C: CPU time / (1/30 s) */

void load_utility_modules(int set);     /* 0x000292E8 */
int  exit_callback(int a, int b, void *arg);  /* 0x00029EE8 */
void gu_finish_callback(int arg);       /* 0x00029E48 */
void frame_debug_hook(void) {}          /* 0x00029AE8: empty */

/* Unknown global subsystem objects (address = object): */
extern char D_002EE260[], D_002EE8AC[], D_002EF180[], D_003ED5C0[], D_003F2660[],
            D_004450D0[], D_00480B10[], D_0048384C[], D_00485B78[], D_00486720[],
            D_00486CB0[], D_00489530[], D_0048A758[], D_0048AE5C[];

/* 0x00029350 */
void game_init(void)
{
    int lang;
    Task *t;
    char tmp[8];                        /* sp+0x18, passed to task_add */

    sceKernelRegisterExitCallback(sceKernelCreateCallback("exit", exit_callback, 0));
    sceKernelChangeCurrentThreadAttr(0, PSP_THREAD_ATTR_VFPU);

    /* EU build: FR/ES/DE/IT kept, everything else (incl. Japanese) -> English. */
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &lang);
    g_language  = (lang >= 2 && lang <= 5) ? lang : 1;
    g_language2 = g_language;

    load_utility_modules(1);

    /* --- graphics: 480x272, 32bpp, double-buffered, depth buffer --- */
    gu_init();
    gu_start(1, g_gu_list_main, LIST_SIZE);
    gu_draw_buffer(GU_PSM_8888, (void *)0, BUF_W);
    gu_disp_buffer(SCR_W, SCR_H, (void *)0x88000, BUF_W);
    gu_depth_buffer((void *)0x110000, BUF_W);
    gu_offset(2048 - SCR_W / 2, 2048 - SCR_H / 2);
    gu_viewport(2048, 2048, SCR_W, SCR_H);
    gu_scissor(0, 0, SCR_W, SCR_H);
    gu_enable(2);                       /* scissor test (libgu numbering) */
    gu_depth_range(0xFFFF, 0);
    gu_enable(1);                       /* depth test */
    /* render-state setup, not yet identified: */
    /* func_00004AD0(1); func_00004174(0); func_00004188(0); func_00004198(0);
       func_000041A8(0x17); func_00004704(1,1); func_00004670(1,1);
       func_0000469C(0,1); */
    gu_enable(9);                       /* texture 2D */
    /* func_0002FC4C(); */
    gu_flush();
    gu_start(0, g_gu_list_kick, sizeof(g_gu_list_kick));
    gu_call_list(g_gu_list_main);
    gu_flush();
    gu_sync(0, 0);
    gu_sync(3, 0);
    sceDisplayWaitVblankStart();
    gu_display(1);
    gu_swap_buffers();
    gu_set_callback(4, gu_finish_callback);    /* 4 = list-finish signal */

    /* --- game systems --- */
    g_frame_substep = 0;
    task_manager_init(&g_task_manager);
    /* func_001204B8(D_002EE8AC); func_0007C0B4(D_004450D0); func_00026960();
       func_00026674(); func_0004AF00(D_003F2660); func_00049718(D_003ED5C0);
       func_000B7604(D_00485B78); func_000CEC74(D_00486CB0);
       func_000C2D08(D_00486720); func_00121244(D_0048A758); func_000D3CDC();
       func_00093EC4(D_00480B10); func_000E1AC0(D_00489530);
       func_0004C4E4(D_002EF180); */

    t = operator_new(0x160);
    if (t) t = EffectManager_ctor(t);
    g_effect_manager = task_add(&g_task_manager, t, tmp, "EffectManager", 0, 0);

    t = operator_new(0x160);
    if (t) t = EffectManager_ctor(t);
    g_effect_manager2 = task_add(&g_task_manager, t, tmp, "EffectManager", 0, 0);

    t = operator_new(0x260);
    if (t) t = EventScriptManager_ctor(t);
    task_add(&g_task_manager, t, 0, "EventScriptManager", 0, 0);

    /* func_000ACEE0(D_0048384C); func_00170DC8(D_0048AE5C); */

    t = operator_new(0x8C);               /* TaskFade: base Task + fields */
    if (t) Task_ctor(t);
    task_add(&g_task_manager, t, 0, "TaskFade", 0, 0);

    /* func_000375D0(); func_00026D08(D_002EE260); func_0002C0CC(); */

    t = operator_new(0xF4);               /* TaskOpening, ctor inlined: */
    if (t) {
        Task_ctor(t);
        *(void ***)t = TaskOpening_vtbl;
        /* zero-fills several small arrays of 8-byte members at
           +0x54..+0x74, +0x74..+0x94, ... (compiler-unrolled loops) */
    }
    task_add(&g_task_manager, t, 0, "TaskOpening", 0, 0);
}

/* One logic tick. Called twice per displayed frame (substep 0, then 1). */
static void game_tick(int substep)
{
    /* func_0012060C(D_002EE8AC); */
    g_frame_substep = substep;
    /* sys_func_00120614(D_002EE8AC, 0); */
    /* func_00094518(D_00480B10); func_000E1BCC(D_00489530); func_000633CC(); */
    if (substep == 0) {
        /* func_0004CB18(D_002EF180); */
    }
    task_manager_update(&g_task_manager);
    /* func_00026DC0(D_002EE260); func_00093FD0(D_00480B10);
       func_00170E70(D_0048AE5C); func_0007C0F0(D_004450D0); */
}

/* 0x00029AF0 - one displayed frame = 2 logic ticks, 30 fps rendering */
void game_frame(void)
{
    g_perf_frame_start = sceKernelGetSystemTimeLow();
    frame_debug_hook();
    sceKernelDcacheWritebackAll();

    /* Submit the list built last frame (none on the very first frame). */
    gu_start(0, g_gu_list_kick, sizeof(g_gu_list_kick));
    if (g_gu_list_index >= 0)
        gu_call_list(g_gu_list_main[g_gu_list_index]);
    gu_flush();

    /* Logic tick 1 (also updates D_002EF180) */
    game_tick(0);

    /* Build this frame's list in the other buffer. */
    g_gu_list_index = ~g_gu_list_index & 1;
    gu_start(1, g_gu_list_main[g_gu_list_index], LIST_SIZE);
    /* func_000041A8(0x17); D_0036F858 = func_0000362C(0);
       D_0036F85C = ...+4; func_00003668(...+8); */
    /* func_0004C968(D_002EF180, 0, 0); */
    task_manager_draw(&g_task_manager);
    /* func_000BD9C4(); func_00037800(); */
    g_gu_list_used = gu_flush();

    g_perf_load = (sceKernelGetSystemTimeLow() - g_perf_frame_start) / 33333.333f;
    g_frame_count++;
    if (g_vcount_last == sceDisplayGetVcount())
        sceDisplayWaitVblankStart();    /* still in the same vblank: wait one */

    /* Logic tick 2 */
    g_perf_mid = sceKernelGetSystemTimeLow();
    game_tick(1);
    /* thread_func_000D4D84(); */
    g_perf_load += (sceKernelGetSystemTimeLow() - g_perf_mid) / 33333.333f;

    gu_sync(0, 0);
    gu_sync(3, 0);
    /* per-frame system dialog / savedata servicing: */
    /* util_func_000D3F90(); util_func_0002A67C(); util_func_00029FE0(); */

    g_frame_count++;
    sceDisplayWaitVblankStartCB();
    g_vcount_last = sceDisplayGetVcount();
    /* func_00030DBC(gu_swap_buffers()); */
    gu_swap_buffers();
}
