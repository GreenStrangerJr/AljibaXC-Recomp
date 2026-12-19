// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * save.c - the save system (BOOT.BIN, ULES00841 v1.03)
 * FUNCTIONAL (non-matching) decompilation, PARTIAL. Not compiled by the Makefile.
 *
 * One 0x20AD0-byte block (g_save, 0x37011C) is the whole save file
 * "DRACULA.BIN" of game "ULES00841", written through sceUtilitySavedata with
 * a 16-byte per-game encryption key embedded in BOOT.BIN at 0x27CDE8 (the
 * host must read it from the user's own BOOT.BIN; it is not reproduced here).
 *
 * Load goes into the SHADOW block (0x390BEC) and is committed to g_save only
 * on success; save writes g_save directly. The shadow doubles as the
 * last-saved state for save_changed() (memcmp).
 */
#include <string.h>
#include <stdio.h>
typedef unsigned char u8;
typedef unsigned int u32;

#define SAVE_SIZE 0x20AD0

/* sceUtilitySavedataParam, full 0x600-byte layout (fields used here) */
typedef struct {
    u32  size;                      /* +0x000 = 0x600 */
    int  language;                  /* +0x004 */
    int  buttonSwap;                /* +0x008 */
    int  graphicsThread, accessThread, fontThread, soundThread;  /* +0x00C..+0x018 */
    int  result;                    /* +0x01C */
    int  reserved[4];
    int  mode;                      /* +0x030 */
    int  unk34;
    int  overwrite;                 /* +0x038 */
    char gameName[16];              /* +0x03C */
    char saveName[20];              /* +0x04C */
    void *saveNameList;             /* +0x060 */
    char fileName[16];              /* +0x064 */
    void *dataBuf;                  /* +0x074 */
    u32  dataBufSize;               /* +0x078 */
    u32  dataSize;                  /* +0x07C */
    char title[0x80];               /* +0x080 */
    char savedataTitle[0x80];       /* +0x100 */
    char detail[0x400];             /* +0x180 */
    u8   parentalLevel;             /* +0x580 */
    u8   pad581[3];
    struct { void *buf; u32 bufSize, size, unk; } icon0, icon1, pic1, snd0; /* +0x584.. */
    void *newData;                  /* +0x5C4 */
    int  focus;                     /* +0x5C8 */
    int  abortStatus;               /* +0x5CC */
    void *msFree, *msData, *utilityData;   /* +0x5D0..+0x5D8 */
    u8   key[16];                   /* +0x5DC */
    u8   tail[0x600 - 0x5EC];
} SavedataParam;

extern SavedataParam g_savedata_param;     /* 0x0036FAA8 */
extern u8 g_save[SAVE_SIZE], g_save_shadow[SAVE_SIZE];
extern int g_language, g_language2;
extern u8 g_save_key[16];                   /* 0x0027CDE8 */
extern u8 g_save_icon0_png[0x2E41];         /* 0x0023659C, PNG */
extern u8 g_save_pic1_png[0x43450];         /* 0x002393E0, PNG */
extern char g_pad[];
int  func_00120AB0(void *pad);              /* button-swap setting */
int  extra_unlocked(int id);
int  sceUtilitySavedataInitStart(SavedataParam *p);
int  sceUtilitySavedataGetStatus(void);
int  sceUtilitySavedataUpdate(int n);
int  sceUtilitySavedataShutdownStart(void);

enum {  /* g_save_op (0x003B16BC), inferred from the modes each selects */
    SAVE_OP_LOAD = 0, SAVE_OP_AUTOLOAD = 1, SAVE_OP_SAVE = 2, SAVE_OP_AUTOSAVE = 3,
    SAVE_OP_DELETE = 4, SAVE_OP_SIZES = 5, SAVE_OP_CHECK = 6,
};
int g_save_op, g_save_step, g_save_result, g_save_exists;  /* 0x3B16BC.. */
int g_savedata_busy;                                      /* 0x00370118 */

/* 0x0002A6FC - common fields for every operation */
void save_param_init(void)
{
    SavedataParam *p = &g_savedata_param;
    memset(p, 0, sizeof *p);
    p->size = 0x600;
    p->language = g_language2;
    p->buttonSwap = func_00120AB0(g_pad);
    p->graphicsThread = 0x11; p->accessThread = 0x13;
    p->fontThread = 0x12;     p->soundThread = 0x10;
    p->overwrite = 0;
    memcpy(p->gameName, "ULES00841", 9);
    sprintf(p->fileName, "%s", "DRACULA.BIN");
    memcpy(p->key, g_save_key, 16);             /* encrypted saves */
}

/* 0x0002A8D4 (op 0/1) - load into the shadow block */
int save_start_load(void)
{
    SavedataParam *p = &g_savedata_param;
    save_param_init();
    p->mode = g_save_op ? 0 /* AUTOLOAD */ : 2 /* LOAD */;
    p->dataBuf = g_save_shadow;
    p->dataBufSize = SAVE_SIZE;
    return sceUtilitySavedataInitStart(p);
}

/* 0x0002B078 (op 6) - same as load but with no buffer: existence check */
int save_start_check(void)
{
    SavedataParam *p = &g_savedata_param;
    save_param_init();
    p->mode = g_save_op ? 0 : 2;
    p->dataBuf = 0;
    p->dataBufSize = 0;
    return sceUtilitySavedataInitStart(p);
}

/* 0x0002B044 (op 4) */
int save_start_delete(void)
{
    save_param_init();
    g_savedata_param.mode = 7;
    return sceUtilitySavedataInitStart(&g_savedata_param);
}

/* 0x0002A810 (op 5) - mode 8: free space / required size; points
   msFree/msData/utilityData at buffers at 0x3700A8, 0x3700BC, 0x3700FC */

/* 0x0002A934 (op 2/3) - save g_save, with a localized description */
int save_start_save(void)
{
    SavedataParam *p = &g_savedata_param;
    int has_pce, has_ps, has_peke;

    save_param_init();
    p->mode = (g_save_op == SAVE_OP_SAVE) ? 3 /* SAVE */ : 1 /* AUTOSAVE */;
    p->dataBuf = g_save;
    p->dataBufSize = p->dataSize = SAVE_SIZE;

    has_pce = extra_unlocked(0); has_ps = extra_unlocked(1); has_peke = extra_unlocked(2);
    /* switch (g_language) (jump table 0x230CA0, 6 entries): per language,
       build the description by appending one line per unlocked extra
       (5 sprintf calls), then copy a localized title (+0x80, 0x2B bytes)
       and save title (+0x100, 0x13 bytes). Strings at 0x27C834..0x27CE14. */
    (void)has_pce; (void)has_ps; (void)has_peke;

    p->parentalLevel = 5;
    p->icon0.buf = g_save_icon0_png; p->icon0.bufSize = p->icon0.size = 0x2E41;
    p->pic1.buf  = g_save_pic1_png;  p->pic1.bufSize  = p->pic1.size  = 0x43450;
    return sceUtilitySavedataInitStart(p);
}

/* 0x0002A67C - called every frame from game_frame */
int save_service(void)
{
    switch (sceUtilitySavedataGetStatus()) {
    case 0: g_savedata_busy = 0; break;                       /* none */
    case 2: sceUtilitySavedataUpdate(2); break;               /* visible */
    case 3: return sceUtilitySavedataShutdownStart();         /* quit */
    }
    return 0;
}

/* 0x0002A0BC - sequencer: step 0 starts g_save_op, later steps map
 * param.result onto g_save_result (1 = success, 2/3 = no data or no memory
 * stick, 5 = error/cancel), with special handling for 0x80110301,
 * 0x80110307 (load side), 0x80110383 (save side) and 0x801103C1 (sizes).
 * On success of a load it commits the shadow: */
void save_commit_after_load(void)
{
    if (g_save_result == 1 && g_save_op <= SAVE_OP_AUTOLOAD)
        memcpy(g_save, g_save_shadow, SAVE_SIZE);
}
