// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * launcher.c - switching between BOOT.BIN and the PCE / PS / PEKE executables
 * FUNCTIONAL (non-matching) decompilation. Not compiled by the Makefile.
 *
 * This file was compiled WITHOUT optimisation (arguments spilled to the
 * stack, unfilled delay slots, `b` loop heads). Matching it will need
 * different MWCC flags from the rest of the game, probably -O0.
 *
 * Handoff protocol: every program is started with sceKernelLoadExec and a
 * 10-byte argument block  "PSPDRAQ\0" <code> "\0",  i.e. argv =
 * {"PSPDRAQ", "<code>"}. On startup, launcher_parse_args() recognises that
 * block and returns <code>; a cold boot from the XMB yields 1.
 */
typedef unsigned char u8;
typedef unsigned int SceSize;

typedef struct SceKernelLoadExecParam {
    SceSize size;
    SceSize args;
    void   *argp;
    const char *key;
} SceKernelLoadExecParam;

int sceDisplaySetHoldMode(int hold);
int sceUmdWaitDriveStat(int stat);
int sceUmdReplaceProhibit(void);
int sceKernelLoadExec(const char *file, SceKernelLoadExecParam *param);

#define PSP_UMD_INITED 0x10
#define MAGIC_LEN 7
#define PATH_SLOT 0x200

const char *launcher_magic = "PSPDRAQ";     /* 0x002CD25C -> 0x002CD254 */
int  launcher_mode = 3;                     /* 0x002CFCF8 */
signed char launcher_option;                /* 0x0048E4D5 */
char launcher_paths[4][PATH_SLOT];          /* 0x0048ED08, indexed by program id */

void launcher_fade_out(void);

/* 0x001A07D8 */
void launcher_set_option(int v)
{
    launcher_option = (signed char)v;
}

/* 0x001A07FC - copies path into the 512-byte slot for `id`; no length check */
void launcher_set_path(int id, const char *path)
{
    const char *s;
    char *d;
    int len, i;

    if (path == 0)
        return;
    for (len = 0, s = path; *s; s++)
        len++;
    d = launcher_paths[id];
    for (i = 0, s = path; i < len; i++)
        *d++ = *s++;
    *d = '\0';
}

/* 0x001A08AC */
u8 launcher_parse_args(int argc, char **argv)
{
    const char *magic = launcher_magic;
    const char *s;
    int len, i;

    if (argc != 2)
        return 1;
    for (len = 0, s = argv[0]; *s; s++)
        len++;
    if (len != MAGIC_LEN)
        return 1;
    for (i = 0; i < MAGIC_LEN; i++)
        if (magic[i] != argv[0][i])
            return 1;
    return (u8)argv[1][0];
}

/* 0x001A09A8 - writes "PSPDRAQ\0" code "\0" (10 bytes) */
void launcher_build_args(char *buf, u8 code)
{
    const char *magic = launcher_magic;
    int i;

    for (i = 0; i < MAGIC_LEN; i++)
        buf[i] = magic[i];
    buf[i] = '\0';
    buf[i + 1] = code;
    buf[i + 2] = '\0';
}

/* 0x001A0A38 */
void launcher_exec_ex(u8 id, u8 code)
{
    SceKernelLoadExecParam param;   /* sp+0x14 */
    char args[12];                  /* sp+0x24 */

    sceDisplaySetHoldMode(1);       /* keep last frame on screen */
    launcher_fade_out();
    launcher_build_args(args, code);

    param.size = sizeof(param);     /* 0x10 */
    param.args = 10;
    param.argp = args;
    param.key  = 0;

    sceUmdWaitDriveStat(PSP_UMD_INITED);
    sceUmdReplaceProhibit();
    sceKernelLoadExec(launcher_paths[id], &param);
}

/* 0x001A0AD0 */
void launcher_exec(u8 id)
{
    launcher_exec_ex(id, 1);
}

/* 0x001A0AFC */
void launcher_set_mode(int mode)
{
    launcher_mode = mode;
}

/* 0x001A10E4 - steps a level 0xFF -> 0x0F over 16 calls, then two more
   frames. Callees not yet analysed; very likely a fade to black. */
void gfx_func_001A0BA4(void);
void func_001A0B1C(void);
void func_001A0F74(u8 level);
void func_001A0E24(void);

void launcher_fade_out(void)
{
    u8 level = 0xFF;
    int i;

    gfx_func_001A0BA4();
    func_001A0B1C();
    for (i = 0; i < 16; i++) {
        func_001A0F74(level);
        level -= 0x10;
    }
    for (i = 0; i < 2; i++)
        func_001A0E24();
}
