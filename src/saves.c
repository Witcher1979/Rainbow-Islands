/* Save slots: saves/slot01.sav ... slot10.sav
   format: "RISLOT1\0" | int64 unix time | int32 frame | int32 island | 160x128 RGB thumbnail | uint32 n | snapshot */
#include "saves.h"
#include "music.h"
#include "amiga.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char MAGIC[8] = {'R', 'I', 'S', 'L', 'O', 'T', '1', 0};

static void slot_path(int slot, char *out, size_t n) { char r[32]; snprintf(r, sizeof r, "saves/slot%02d.sav", slot + 1); ri_path(out, n, r); }

int slot_read_info(int slot, SlotInfo *info) {
    char p[1100]; slot_path(slot, p, sizeof p);
    memset(info, 0, sizeof *info);
    FILE *f = ri_fopen(p, "rb");
    if (!f) return 0;
    char m[8]; int64_t t; int32_t fr, isl;
    int ok = fread(m, 1, 8, f) == 8 && !memcmp(m, MAGIC, 8) && fread(&t, 8, 1, f) == 1 && fread(&fr, 4, 1, f) == 1 &&
             fread(&isl, 4, 1, f) == 1 && fread(info->thumb, 1, sizeof info->thumb, f) == sizeof info->thumb;
    fclose(f);
    if (!ok) return 0;
    info->used = 1; info->when = (time_t)t; info->frame = fr; info->island = isl;
    return 1;
}

int slot_save(int slot, const uint8_t *frame_rgb) {
    char dir[1100]; ri_path(dir, sizeof dir, "saves"); ri_mkdir(dir);
    char p[1100]; slot_path(slot, p, sizeof p);
    uint8_t *snap; size_t n = amiga_state_save(&snap);
    static uint8_t thumb[SLOT_TW * SLOT_TH * 3];
    for (int y = 0; y < SLOT_TH; y++)                  /* 2x2 box-filter downscale of the 320x256 frame */
        for (int x = 0; x < SLOT_TW; x++)
            for (int c = 0; c < 3; c++) {
                const uint8_t *s = frame_rgb + ((y * 2) * 320 + x * 2) * 3 + c;
                thumb[(y * SLOT_TW + x) * 3 + c] = (uint8_t)((s[0] + s[3] + s[320 * 3] + s[320 * 3 + 3] + 2) / 4);
            }
    char tmp[1110]; snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = ri_fopen(tmp, "wb");
    if (!f) { free(snap); return 0; }
    int64_t t = (int64_t)time(NULL); int32_t fr = AM.frame, isl = amiga_island(); uint32_t len = (uint32_t)n;
    int ok = fwrite(MAGIC, 1, 8, f) == 8 && fwrite(&t, 8, 1, f) == 1 && fwrite(&fr, 4, 1, f) == 1 && fwrite(&isl, 4, 1, f) == 1 &&
             fwrite(thumb, 1, sizeof thumb, f) == sizeof thumb && fwrite(&len, 4, 1, f) == 1 && fwrite(snap, 1, n, f) == n;
    ok = (fclose(f) == 0) && ok;
    free(snap);
    if (!ok) { ri_remove(tmp); return 0; }
    return ri_rename(tmp, p) == 0;                     /* write-then-rename: a crash never leaves a half-written slot */
}

int slot_load(int slot) {
    char p[1100]; slot_path(slot, p, sizeof p);
    FILE *f = ri_fopen(p, "rb");
    if (!f) return 0;
    char m[8]; uint32_t len = 0;
    int ok = fread(m, 1, 8, f) == 8 && !memcmp(m, MAGIC, 8) &&
             fseek(f, 8 + 4 + 4 + SLOT_TW * SLOT_TH * 3, SEEK_CUR) == 0 && fread(&len, 4, 1, f) == 1 && len > 0 && len < 64u * 1024 * 1024;
    uint8_t *snap = ok ? malloc(len) : NULL;
    ok = ok && snap && fread(snap, 1, len, f) == len;
    fclose(f);
    ok = ok && amiga_state_load(snap, len);
    free(snap);
    if (ok) music_after_load();            /* arcade music: the song of the loaded moment */
    return ok;
}
