#ifndef RI_PLATFORM_H
#define RI_PLATFORM_H
#include <stdio.h>
#include <stddef.h>

/* All paths are UTF-8. On Windows these use the wide-character APIs, so user folders with
   non-ASCII names work. */
FILE *ri_fopen(const char *path, const char *mode);
int   ri_mkdir(const char *path);              /* 0 = created or already exists */
int   ri_rename(const char *from, const char *to);
int   ri_remove(const char *path);
int   ri_exists(const char *path);
/* calls fn(name, ctx) for each entry name (UTF-8, no path) in a folder; returns -1 if it can't be read */
int   ri_list_dir(const char *dir, void (*fn)(const char *name, void *ctx), void *ctx);

/* Native "open file" dialog for a .lha. Returns 1 and fills out (UTF-8) if the user picked a file.
   Returns 0 on cancel or where no native dialog exists (drag-and-drop / command line are used instead). */
int   ri_pick_lha(char *out, size_t n);
int   ri_pick_zip(char *out, size_t n);         /* the arcade ROM set (rbisland.zip) */

/* 1 = request 1 ms timer/sleep precision (Windows timeBeginPeriod), 0 = release it. No-op elsewhere. */
void  ri_timer_precise(int on);

/* Base folder for installed data, settings and saves (ends with a separator). Set once at start-up. */
extern char RI_BASE[1024];
void  ri_path(char *out, size_t n, const char *rel);   /* RI_BASE + rel */
#endif
