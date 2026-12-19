// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * main.c - top level of BOOT.BIN (ULES00841 v1.03)
 * FUNCTIONAL (non-matching) decompilation. Not compiled by the Makefile.
 *
 *   main          0x00029194
 *   static_init   0x00002088   static_fini  0x00002080
 *   run_init_table 0x00000614
 */
typedef unsigned char u8;
typedef void (*InitFunc)(void);

/* Initializer table: 22 function pointers, all pointing at code that the
   linker placed inside .data (0x002EB33C..). */
extern InitFunc init_table_start[], init_table_end[];   /* 0x2EC444..0x2EC49C */
extern InitFunc D_002ED490[];                           /* second table: empty */

void run_fini_table(void);                              /* 0x000005A0 */
void func_00001E0C(InitFunc *start, InitFunc *end);     /* second-table walker */

/* 0x00000614 */
void run_init_table(InitFunc *start, InitFunc *end, InitFunc *start2, InitFunc *end2)
{
    InitFunc *p;
    for (p = start; p < end; p++)
        (*p)();
    func_00001E0C(start2, end2);
}

/* 0x00002088 */
void static_init(void)
{
    run_init_table(init_table_start, init_table_end, D_002ED490, D_002ED490);
}

/* 0x00002080 */
void static_fini(void)
{
    run_fini_table();
}

/* --- game (to be decompiled) --- */
void game_init(void);           /* 0x00029350, 0x750 bytes, 56 callees */
void game_frame(void);          /* 0x00029AF0, 0x358 bytes, one frame  */
void game_shutdown(void);       /* 0x00029E90                          */

/* --- launcher.c --- */
u8   launcher_parse_args(int argc, char **argv);
void launcher_set_path(int id, const char *path);
void launcher_set_option(int v);
void launcher_set_mode(int mode);
void launcher_exec(u8 id);      /* does not return */

enum {
    PROGRAM_NONE = 0,
    PROGRAM_PCE  = 1,   /* PC Engine emulator: Rondo of Blood / original */
    PROGRAM_PS   = 2,   /* Symphony of the Night */
    PROGRAM_PEKE = 3,   /* "Akumajyo Dracula Peke" */
};

int g_boot_code;        /* 0x002EE45C: code passed back by the program that relaunched us; 1 on cold boot */
int g_next_program;     /* 0x002EE460: set by game code to leave the main loop */
int g_language;    /* 0x002EE464: game language (1 EN, 2 FR, 3 ES, 4 DE, 5 IT), forwarded to sub-programs */

/* 0x00029194 */
int main(int argc, char **argv)
{
    static_init();

    g_boot_code = 0;
    g_next_program = PROGRAM_NONE;
    g_boot_code = launcher_parse_args(argc, argv);

    launcher_set_path(PROGRAM_PCE,  "disc0:/PSP_GAME/USRDIR/res/pce/PCE.ELF");
    launcher_set_path(PROGRAM_PS,   "disc0:/PSP_GAME/USRDIR/res/ps/PS.ELF");
    launcher_set_path(PROGRAM_PEKE, "disc0:/PSP_GAME/USRDIR/res/peke/PEKE.ELF");

    game_init();
    while (g_next_program == PROGRAM_NONE)
        game_frame();
    game_shutdown();

    static_fini();
    launcher_set_option(g_language);
    launcher_set_mode(3);
    launcher_exec((u8)g_next_program);  /* sceKernelLoadExec: never returns */
    return 0;
}
