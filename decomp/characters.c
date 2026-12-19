// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * characters.c - the two playable characters (BOOT.BIN, ULES00841 v1.03)
 * FUNCTIONAL (non-matching) decompilation, PARTIAL.
 *
 *   character 0 = Richter  -> class TaskPlayer00 (vtbl 0x2ECB38), assets "p00", "p00_s"
 *   character 1 = Maria    -> class TaskPlayer01 (vtbl 0x2ECB8C), assets "p01", "p01_s"
 *
 * Evidence: TaskPlayer00::init passes 0 and TaskPlayer01::init passes 1 to
 * Player_init, which stores it at player+0x2A0 and loads "p0<n>". The title
 * screen draws "ss_richt" when story_character_get() == 0 and "ss_maria"
 * when it is 1.
 *
 * Gameplay difference found so far: Maria takes 1.5x damage, capped at 92
 * (player_take_hit, see combat.c). Each character has its own code region
 * (Richter 0xE9000-0xF4500, Maria 0xF4500-0x1001A0) with its own state
 * machine; both share the base Player class (vtbl 0x2EC690).
 */
typedef unsigned char u8;
typedef unsigned int u32;
typedef struct Task Task;

enum { CHAR_RICHTER = 0, CHAR_MARIA = 1 };

/* ---- base class: Player (vtbl 0x2EC690) ---- */
void model_load(void *model, const char *name, int a, int b, int c, int d); /* 0x00038414 */

/* 0x00082720 */
int Player_init(u8 *self, int *arg)
{
    char name[4] = { 'p', '0', '0', 0 };   /* template at 0x2C5C40 */
    if (!arg || (u32)*arg >= 2)
        return 0;
    *(int *)(self + 0x2A0) = *arg;          /* character */
    name[2] = '0' + *arg;                   /* "p00" / "p01" */
    model_load(self + 0x30, name, 0, 1, 1, 0);
    /* ... rest of the base initialisation ... */
    return 1;
}

/* 0x000E9174 / 0x000F4640 */
int TaskPlayer00_init(u8 *self) { int c = CHAR_RICHTER; return Player_init(self, &c); /* + "p00", "p00_s" */ }
int TaskPlayer01_init(u8 *self) { int c = CHAR_MARIA;   return Player_init(self, &c); /* + "p01", "p01_s" */ }

/* ---- where the character comes from (TaskGame_update, 0x519C0..0x51CC0) ----
 * Two players are created (names "TaskPlayer00" / "TaskPlayer01", 0x690 /
 * 0x6A0 bytes). The class is picked per path:
 *   ad hoc session         -> net_character_get(slot)   (synced in TaskNet_update)
 *   g_game_session == 2    -> g_mode_settings.character (0x0047C3C0)
 *   otherwise (story)      -> story_character_get()      (save slot +0x1D0)
 */
extern int g_save_slot;
#define SLOT_WORD(off) (*(int *)((u8 *)&g_save_slot + g_save_slot * 0x1FC + (off)))
/* 0x0002D794 */ int  story_character_get(void)  { return SLOT_WORD(0x1D0); }
/* 0x0002D7BC */ void story_character_set(int c) { SLOT_WORD(0x1D0) = c; }
/* 0x0002C850 */ int  file_setting_get(void)     { return SLOT_WORD(0x1C0); }  /* 0 or 3 seen */
/* 0x0002C878 */ void file_setting_set(int v)    { SLOT_WORD(0x1C0) = v; }

int g_net_character_p1, g_net_character_p2;   /* 0x00486F48, 0x00486EFC */
/* 0x000D4264 */ int  net_character_get(int slot)        { return slot ? g_net_character_p2 : g_net_character_p1; }
/* 0x000D4284 */ void net_character_set(int slot, int c) { if (slot) g_net_character_p2 = c; else g_net_character_p1 = c; }

/* TaskTitle_update, 0x98CE4: the story character toggles 0 <-> 1, but only
 * while file_setting_get() == 0:
 *     if (file_setting_get() == 0) story_character_set(story_character_get() == 0);
 * In TaskGame_update (0x54298) the character is also rewritten with a
 * computed value (not yet analysed).
 *
 * After toggling, a sound is played (different pitch per character) and, if
 * the new character is Maria and file_setting2_get() == 0, file_setting2_set(1).
 *
 * Per-file settings in the slot record (meanings not yet known):
 *   +0x1C0  file_setting   0 or 3; the character toggle only works while it is 0
 *   +0x1D4  file_setting2  written by TaskOpening (from its field +0xF0) right
 *                          before starting TaskGame, by TaskGame (2 sites, from a
 *                          computed byte), and by TaskTitle (2 sites)
 *
 * TaskGame_update 0x54200..0x542A4: a reset branch that zeroes g_run_timer and
 * swaps the character (story_character_set(1 - story_character_get())); a
 * sibling branch at 0x54190 does the same reset without the swap.
 *
 * Maria unlock - NOT FOUND in the paths traced so far (in-game: she is rescued
 * in Stage 2 by using a key-like sub-weapon on a secret door).
 *   - sub-weapon code 7 is the likely key: only two objects test for it
 *     (func_00113FC4 keeps a flag at +0x35D while it is held; func_001A3DCC
 *     uses it with a 1..7 counter and +/-100 offsets)
 *   - the title menu has 6 fixed rows; the character row is never hidden
 *   - no progress/unlock flag is checked before the toggle
 *   - the progress_flag_get calls in TaskTitle_update (0x9AA28, 0x9AA48,
 *     0x9AE9C) belong to a music player: tracks are unlocked by progress flags
 *   - no Maria flag in the global save area: save+0x13/+0x14/+0x25/+0x26
 *     are options-menu settings (written only by TaskOpening_update)
 *   - every per-slot accessor (+0x128, +0x1C0..+0x1E0) is used only by the
 *     menus/TaskGame; none is called from stage objects
 *   - slot+0x1C4..+0x1CC is the saved player state (copied into the status
 *     block, incl. the held sub-weapon, at game start; saved back by
 *     save_player_state); not rescue flags
 *   - progress flags 0/1/2 are set per area from area_progress_table
 *     (0x2C0C40) when g_area (0x2EE47C) has an entry; flag 10 comes from
 *     special areas 7, 8, 16, 17; flags 10 and 11 unlock music tracks 13/14
 *   - +0x1C0 is a "file pending/new" marker cleared when the file is confirmed
 * The fastest way to settle it: diff the save block (or watch writes in an
 * emulator) before and after the rescue. */
