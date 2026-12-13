/* Platform helpers: UTF-8 file I/O, folders, native file dialog. */
#include "platform.h"
#include <string.h>

char RI_BASE[1024] = "";

void ri_path(char *out, size_t n, const char *rel) { snprintf(out, n, "%s%s", RI_BASE, rel); }

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <direct.h>
#include <io.h>
#include <stdlib.h>

static wchar_t *widen(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(n > 0 ? n : 1));
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n); else w[0] = 0;
    return w;
}
FILE *ri_fopen(const char *path, const char *mode) {
    wchar_t *wp = widen(path), *wm = widen(mode);
    FILE *f = _wfopen(wp, wm);
    free(wp); free(wm);
    return f;
}
int ri_mkdir(const char *path) {
    wchar_t *w = widen(path); int r = _wmkdir(w); free(w);
    return (r == 0 || ri_exists(path)) ? 0 : -1;
}
int ri_rename(const char *a, const char *b) {
    wchar_t *wa = widen(a), *wb = widen(b);
    int r = MoveFileExW(wa, wb, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
    free(wa); free(wb); return r;
}
int ri_remove(const char *p) { wchar_t *w = widen(p); int r = _wremove(w); free(w); return r; }
int ri_exists(const char *p) { wchar_t *w = widen(p); int r = _waccess(w, 0) == 0; free(w); return r; }

void ri_timer_precise(int on) { if (on) timeBeginPeriod(1); else timeEndPeriod(1); }

int ri_list_dir(const char *dir, void (*fn)(const char *name, void *ctx), void *ctx) {
    char pat[1200]; snprintf(pat, sizeof pat, "%s\\*", dir);
    wchar_t *w = widen(pat); WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(w, &fd); free(w);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do {
        char name[1024];
        if (WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, (int)sizeof name, NULL, NULL) > 0) fn(name, ctx);
    } while (FindNextFileW(h, &fd));
    FindClose(h); return 0;
}

static int pick(char *out, size_t n, const wchar_t *filter, const wchar_t *title) {
    wchar_t file[1024] = L"";
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn; ofn.lpstrFilter = filter; ofn.lpstrFile = file; ofn.nMaxFile = 1024; ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return 0;
    return WideCharToMultiByte(CP_UTF8, 0, file, -1, out, (int)n, NULL, NULL) > 0;
}
int ri_pick_zip(char *out, size_t n) {
    return pick(out, n, L"Arcade ROM set (*.zip)\0*.zip;*.ZIP\0All files (*.*)\0*.*\0", L"Select the arcade Rainbow Islands ROM set (rbisland.zip) for the arcade music");
}
int ri_pick_lha(char *out, size_t n) {
    wchar_t file[1024] = L"";
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = L"WHDLoad archive (*.lha)\0*.lha;*.LHA\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"Select your Rainbow Islands WHDLoad archive (RainbowIslands_v1.4.1_0012.lha)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return 0;
    return WideCharToMultiByte(CP_UTF8, 0, file, -1, out, (int)n, NULL, NULL) > 0;
}

#else
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
int ri_list_dir(const char *dir, void (*fn)(const char *name, void *ctx), void *ctx) {
    DIR *d = opendir(dir); if (!d) return -1;
    struct dirent *e; while ((e = readdir(d))) fn(e->d_name, ctx);
    closedir(d); return 0;
}
FILE *ri_fopen(const char *path, const char *mode) { return fopen(path, mode); }
int ri_mkdir(const char *path) { return (mkdir(path, 0755) == 0 || ri_exists(path)) ? 0 : -1; }
int ri_rename(const char *a, const char *b) { return rename(a, b); }
int ri_remove(const char *p) { return remove(p); }
int ri_exists(const char *p) { return access(p, F_OK) == 0; }
int ri_pick_lha(char *out, size_t n) { (void)out; (void)n; return 0; }
int ri_pick_zip(char *out, size_t n) { (void)out; (void)n; return 0; }
void ri_timer_precise(int on) { (void)on; }
#endif
