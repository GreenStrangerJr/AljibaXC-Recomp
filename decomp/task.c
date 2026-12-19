// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * task.c - the C++ task system (BOOT.BIN, ULES00841 v1.03)
 * FUNCTIONAL (non-matching) decompilation. Not compiled by the Makefile.
 * C++ classes are written as C structs with explicit vtables.
 *
 * Every scene and system object (EffectManager, EventScriptManager,
 * TaskFade, TaskOpening, ...) is a Task. The manager keeps three
 * intrusive doubly linked lists:
 *   update list  - sorted by update priority, ascending (lower runs first)
 *   draw list    - sorted by draw priority; priority -1 = never drawn
 *   kill list    - tasks killed this tick, destroyed at the start of the next
 */
#include <stddef.h>

typedef unsigned int u32;
typedef struct Task Task;

/* vtable: two header words (offset-to-top, RTTI; both 0), then virtuals.
   Offsets are from the vtable start, as used by the call sites. */
typedef struct TaskVtbl {
    u32  offset_to_top;                 /* +0x00 */
    void *rtti;                         /* +0x04 */
    void (*vfunc08)(Task *);            /* +0x08  base impl 0x00029AA0 */
    int  (*init)(Task *, void *arg);    /* +0x0C  pure; 0 = failed -> task deleted */
    void (*destroy)(Task *);            /* +0x10  pure; called right before free */
    void (*update)(Task *);             /* +0x14  pure; once per logic tick */
    void (*draw)(Task *);               /* +0x18  pure; once per rendered frame */
    void (*kill)(Task *);               /* +0x1C  Task_kill, shared by all */
} TaskVtbl;

#define TASK_PAUSED 0x1                 /* inferred: skipped by update and draw */
#define TASK_DEAD   0x2                 /* set by kill() */

struct Task {
    const TaskVtbl *vtbl;               /* +0x00 */
    Task *next;                         /* +0x04 update / kill list */
    Task *prev;                         /* +0x08 */
    Task *draw_next;                    /* +0x0C */
    Task *draw_prev;                    /* +0x10 */
    u32   flags;                        /* +0x14 */
    int   update_prio;                  /* +0x18 */
    int   draw_prio;                    /* +0x1C */
    char  name[16];                     /* +0x20 not NUL-terminated if 16 long;
                                           not initialised by the ctor */
    /* derived classes continue; TaskOpening's own fields start at +0x54 */
};

typedef struct { Task *head, *tail; } TaskList;

typedef struct TaskManager {            /* 0x824 bytes, g_task_manager @ 0x002EE950 */
    TaskList update;                    /* +0x000 */
    TaskList draw;                      /* +0x008 */
    TaskList kill;                      /* +0x010 */
    unsigned char table[64][0x20];      /* +0x018 purpose unknown, zeroed by init */
    int num_active;                     /* +0x818 */
    int num_killed;                     /* +0x81C */
    int num_drawn;                      /* +0x820 */
} TaskManager;

extern TaskManager g_task_manager;
extern const TaskVtbl Task_vtbl;        /* 0x002EC554 */

/* ---- allocator: operator new / delete with a 0x40-byte header ---- */
int g_alloc_count, g_alloc_bytes, g_alloc_count_peak, g_alloc_bytes_peak; /* 0x3F2640.. */
void *heap_alloc(u32 size);             /* 0x000290D8 */
void  heap_free(void *p);               /* 0x00029140 */

/* 0x0004A0E0 */
void *operator_new(u32 size)
{
    g_alloc_count++;
    g_alloc_bytes += size + 0x40;
    if (g_alloc_count_peak < g_alloc_count) g_alloc_count_peak = g_alloc_count;
    if ((u32)g_alloc_bytes_peak < (u32)g_alloc_bytes) g_alloc_bytes_peak = g_alloc_bytes;
    return heap_alloc(size);            /* header holds the size at p-0x40 */
}

/* 0x0004A148 */
void operator_delete(void *p)
{
    if (!p) return;
    g_alloc_bytes -= ((u32 *)p)[-0x40 / 4] + 0x40;
    g_alloc_count--;
    heap_free(p);
}

/* ---- list helpers (bodies not reproduced; standard doubly linked list ops) ---- */
void update_list_insert_first(TaskManager *m, Task **head, Task **tail, Task *t);   /* 0x4A7DC */
void update_list_insert_before(TaskManager *m, Task **head, Task **tail, Task *t);  /* 0x4A850 */
void update_list_append(TaskManager *m, Task **head, Task **tail, Task *t);         /* 0x4A87C */
void update_list_remove(TaskManager *m, Task **head, Task **tail, Task *t);         /* 0x4A8A8 */
void kill_list_append(TaskManager *m, Task **head, Task **tail, Task *t);           /* 0x4A814 */
void draw_list_unlink(TaskManager *m, Task *t, int flag);                           /* 0x4A668 */
void draw_list_remove(TaskManager *m, Task **head, Task **tail, Task *t);           /* 0x4A964 */
void draw_list_insert(TaskManager *m, Task *t, int draw_prio);                      /* 0x4A990 */

/* 0x0004A028 */
Task *Task_ctor(Task *t)
{
    t->vtbl = &Task_vtbl;
    t->next = t->prev = t->draw_next = t->draw_prev = NULL;
    t->flags = 0;
    t->update_prio = t->draw_prio = 0;
    return t;
}

/* 0x0004A1DC */
void task_manager_init(TaskManager *m)
{
    int i, j;
    m->update.head = m->update.tail = NULL;
    m->draw.head = m->draw.tail = NULL;
    m->kill.head = m->kill.tail = NULL;
    m->num_active = m->num_killed = m->num_drawn = 0;
    for (i = 0; i < 64; i++)
        for (j = 0; j < 0x20; j++)
            m->table[i][j] = 0;
}

/* 0x0004AAB0 - copies at most 16 chars, never writes a terminator */
void task_set_name(TaskManager *m, const char *name, char *dst)
{
    int i;
    (void)m;
    for (i = 0; i < 16 && name[i]; i++)
        dst[i] = name[i];
}

/* 0x0004A3C4 - insert into the update list by priority, optionally the draw list */
int task_link(TaskManager *m, Task *t, int update_prio, int draw_prio)
{
    Task *it;

    if (!t)
        return 0;
    if (!m->update.head) {
        update_list_insert_first(m, &m->update.head, &m->update.tail, t);
    } else {
        for (it = m->update.head; it; it = it->next) {
            if (update_prio < it->update_prio) {
                update_list_insert_before(m, &m->update.head, &m->update.tail, t);
                break;
            }
            if (!it->next) {
                update_list_append(m, &m->update.head, &m->update.tail, t);
                break;
            }
        }
    }
    m->num_active++;
    t->update_prio = update_prio;
    if (draw_prio != -1)
        draw_list_insert(m, t, draw_prio);
    return 1;
}

/* 0x0004A318 - returns the task, or NULL if it was NULL or its init() failed */
Task *task_add(TaskManager *m, Task *t, void *arg, const char *name, int update_prio, int draw_prio)
{
    if (!t)
        return NULL;
    if (!t->vtbl->init(t, arg)) {
        operator_delete(t);             /* note: no destroy() call on this path */
        return NULL;
    }
    task_set_name(m, name, t->name);
    task_link(m, t, update_prio, draw_prio);
    return t;
}

/* 0x0004A724 - move from update list to kill list, drop from draw list */
void task_manager_kill(TaskManager *m, Task *t)
{
    Task *it;
    for (it = m->update.head; it && it != t; it = it->next)
        ;
    if (!it)
        return;
    update_list_remove(m, &m->update.head, &m->update.tail, t);
    m->num_active--;
    kill_list_append(m, &m->kill.head, &m->kill.tail, t);
    m->num_killed++;
    draw_list_remove(m, &m->draw.head, &m->draw.tail, t);
    m->num_drawn--;
    t->draw_next = t->draw_prev = NULL;
}

/* 0x0004A058 - virtual kill(), inherited by every task */
void Task_kill(Task *t)
{
    if (t->flags & TASK_DEAD)
        return;
    if (t->next || t->prev) {
        t->flags |= TASK_DEAD;
        task_manager_kill(&g_task_manager, t);
    }
}

/* 0x0004A548 - remove t from whichever list holds it: the kill list if it is
   dead (flags != 0), otherwise the update list; also the draw list if asked. */
int task_unlink(TaskManager *m, Task *t, int from_draw)
{
    Task *it;
    if (t->flags) {
        for (it = m->kill.head; it && it != t; it = it->next) ;
        if (it) update_list_remove(m, &m->kill.head, &m->kill.tail, t);
    } else {
        for (it = m->update.head; it && it != t; it = it->next) ;
        if (it) update_list_remove(m, &m->update.head, &m->update.tail, t);
    }
    if (from_draw)
        draw_list_unlink(m, t, from_draw);
    return 0;
}

/* 0x0004A500 - works on live tasks too (TaskOpening destroys itself with it) */
void task_manager_destroy(TaskManager *m, Task *t)
{
    if (!t)
        return;
    task_unlink(m, t, 1);
    t->vtbl->destroy(t);
    operator_delete(t);
}

/* 0x0004A0AC */
void task_reap(Task *t)
{
    task_manager_destroy(&g_task_manager, t);
    t->flags = 0;                       /* BUG in the original: writes freed memory.
                                           Harmless on PSP; a recompilation reproduces
                                           it, a native allocator might not tolerate it. */
}

/* 0x0004A23C - called twice per rendered frame (once per logic tick) */
void task_manager_update(TaskManager *m)
{
    Task *t, *next;

    for (t = m->kill.head; t; t = next) {   /* destroy last tick's kills */
        next = t->next;
        task_reap(t);
    }
    for (t = m->update.head; t; t = next) {
        next = t->next;                     /* safe if update() kills t */
        if ((t->flags & (TASK_PAUSED | TASK_DEAD)) == 0)
            t->vtbl->update(t);
    }
}

/* 0x0004A2BC - once per rendered frame */
void task_manager_draw(TaskManager *m)
{
    Task *t;
    for (t = m->draw.head; t; t = t->draw_next)
        if ((t->flags & (TASK_PAUSED | TASK_DEAD)) == 0)
            t->vtbl->draw(t);
}
