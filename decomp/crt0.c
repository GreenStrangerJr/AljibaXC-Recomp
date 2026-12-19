// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * crt0 - module startup for BOOT.BIN (ULES00841 v1.03)
 *
 * FUNCTIONAL (non-matching) decompilation, reconstructed from the
 * disassembly. Not compiled by the Makefile; the build still uses asm.
 * This is Sony's PSP SDK newlib startup, statically linked into the game.
 *
 *   module_start  0x0022E278  (entry point, runs in the loader's thread)
 *   _main         0x0022E34C  (body of the "user_main" thread)
 */
#include <stddef.h>

typedef int SceUID;
typedef unsigned int SceSize;
typedef int (*SceKernelThreadEntry)(SceSize args, void *argp);

#define PSP_THREAD_ATTR_USER 0x80000000u
#define MAX_ARGS 20                    /* 0x14 */

/* --- syscalls (stubs in .sceStub.text) --- */
int    sceKernelSetCompiledSdkVersion(unsigned int ver);
int    sceKernelSetCompilerVersion(unsigned int ver);        /* NID F77D77CB */
SceUID sceKernelCreateThread(const char *name, SceKernelThreadEntry entry,
                             int prio, int stack, unsigned int attr, void *opt);
int    sceKernelStartThread(SceUID thid, SceSize args, void *argp);
int    sceKernelExitThread(int status);
SceUID sceKernelGetModuleIdByAddress(const void *addr);

/* --- libc / runtime --- */
struct _reent { unsigned char opaque[0x380]; };  /* newlib per-thread state: sp+0x50..0x3D0 */
size_t strlen(const char *s);           /* 0x0000E79C */
void   exit(int status);                /* 0x0000A140 */
int    atexit(void (*fn)(void));        /* 0x00008888 */
void   _init(void);                     /* 0x0002DB10, empty */
void  *memset(void *p, int c, size_t n); /* 0x0000C140 */
void   _fini(void);                     /* 0x0002DB18, empty */
void   _sce_heap_init(int kb);          /* 0x0000233C: AllocPartitionMemory */
int    _sce_reent_register(SceUID mod, struct _reent *r);    /* 0x0000C390 */
int    main(int argc, char **argv);     /* 0x00029194, the game */

/* Weak hooks: the code tests their *addresses* for NULL before use. */
extern char sce_newlib_main_thread_name[]  __attribute__((weak)); /* "user_main" */
extern int  sce_newlib_priority            __attribute__((weak)); /* 0x20 */
extern int  sce_newlib_stack_kb_size       __attribute__((weak)); /* 0x100 = 256 KB */
extern unsigned sce_newlib_attribute       __attribute__((weak)); /* 0x80000000 */
extern int  sce_newlib_heap_kb_size        __attribute__((weak)); /* in .bss -> 0 */
extern void _sce_reent_init(struct _reent *r) __attribute__((weak)); /* present */

static int _main(SceSize args, void *argp);

/* 0x0022E278 */
int module_start(SceSize args, void *argp)
{
    const char *name;
    int prio = 0x20;
    int stack = 0x40000;                /* 256 KB default */
    unsigned attr = PSP_THREAD_ATTR_USER;

    sceKernelSetCompiledSdkVersion(0x03050010);   /* SDK 3.5.0 */
    sceKernelSetCompilerVersion(0x00030306);

    name = &sce_newlib_main_thread_name ? sce_newlib_main_thread_name
                                        : "user_main";
    if (&sce_newlib_priority)      prio  = sce_newlib_priority;
    if (&sce_newlib_stack_kb_size) stack = sce_newlib_stack_kb_size << 10;
    if (&sce_newlib_attribute)     attr  = sce_newlib_attribute | PSP_THREAD_ATTR_USER;

    sceKernelStartThread(sceKernelCreateThread(name, _main, prio, stack, attr, NULL),
                         args, argp);
    return 0;
}

/* 0x0022E34C - entry of the user_main thread. Stack frame is 0x3F0 bytes. */
static int _main(SceSize args, void *argp)
{
    char *argv[MAX_ARGS + 1];           /* sp+0x00 */
    struct _reent reent;                /* sp+0x50 */
    char *p = argp;
    int argc = 0;

    /* Heap: set up a default heap unless the game asked for a size.
       (sce_newlib_heap_kb_size lives in .bss here, so this always runs.) */
    if (!&sce_newlib_heap_kb_size || sce_newlib_heap_kb_size == 0)
        _sce_heap_init(0);

    /* argp is a block of NUL-separated strings `args` bytes long. */
    while (p - (char *)argp < (int)args && argc < MAX_ARGS) {
        argv[argc++] = p;
        p += strlen(p) + 1;
    }
    argv[argc] = NULL;

    /* Per-thread libc state. _sce_reent_init is linked in, so the large
       inline fallback (newlib's _REENT_INIT: stdio FILE pointers at +0x268/
       +0x2C4/+0x320, rand48 seed 330E ABCD 1234 E66D DEEC 0005 000B, etc.)
       at 0x0022E4AC is dead code in this build. */
    if (_sce_reent_init)
        _sce_reent_init(&reent);
    /* else: inline _REENT_INIT fallback (uses memset) */

    if (_sce_reent_register(sceKernelGetModuleIdByAddress(module_start), &reent) < 0) {
        sceKernelExitThread(1);
        return 1;
    }

    /* Hand-written: `sw $s5, 4($k0)` stores &reent in the thread's
       kernel-reserved TLS block, which is how __getreent() finds it. */
    /* ((struct _reent **)k0)[1] = &reent; */

    atexit(_fini);
    _init();

    /* Two more weak hooks are tested here; both are unresolved (address 0)
       in this build, so the alternate path (atexit + call through address 0)
       is dead. */
    exit(main(argc, argv));
    return 0;                           /* not reached */
}
