/* End-to-end slot test: save through saves.c mid-game, continue; load the slot into a fresh machine; compare. */
#include "m68k_rt.h"
#include "amiga.h"
#include "saves.h"
#include "platform.h"
#include <string.h>
static uint8_t *load(const char *p, size_t *n) { FILE *f = fopen(p, "rb"); fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET); uint8_t *b = malloc(*n); if (fread(b, 1, *n, f) != *n) exit(1); fclose(f); return b; }
static void skip(int f) { (void)f; display_skip(); }
static void aud(const int16_t *a, int n) { (void)a; (void)n; }
static void boot(uint8_t *img, size_t il, uint8_t *disk, size_t dl) {
    memset(&AM, 0, sizeof AM); AM.opt_blit = 1; AM.opt_display = 1; AM.on_frame = skip;
    AM.opt_audio = 1; AM.audio_hz = 44100; AM.audio_n = 882; AM.on_audio = aud;
    OPT_LIVES = 1; OPT_ISLAND = 2; amiga_init(img, il, disk, dl);
}
int main(int argc, char **argv) {
    if (argc > 1) snprintf(RI_BASE, sizeof RI_BASE, "%s/", argv[1]);     /* install folder (saves go there) */
    char gp[1100], dp[1100]; ri_path(gp, sizeof gp, "data/game_1000.bin"); ri_path(dp, sizeof dp, "data/Disk.1");
    size_t il, dl; uint8_t *img = load(gp, &il), *disk = load(dp, &dl);
    static uint8_t a[CHIP], thumb[320 * 256 * 3];
    for (int i = 0; i < (int)sizeof thumb; i++) thumb[i] = (uint8_t)(i * 7);      /* synthetic thumbnail */
    boot(img, il, disk, dl);
    AM.max_frames = 600; cpu_run();
    int ok_save = slot_save(4, thumb);
    AM.max_frames = 1200; cpu_run(); memcpy(a, MEM, CHIP); uint64_t ia = ICOUNT;
    boot(img, il, disk, dl);                          /* a fresh machine, then load slot 5 */
    int ok_load = slot_load(4);
    SlotInfo si; int ok_info = slot_read_info(4, &si);
    AM.max_frames = 1200; cpu_run();
    int same = ia == ICOUNT && !memcmp(a, MEM, CHIP);
    printf("save %s, info %s (frame %d, island %d), load %s, result after resuming: %s\n",
           ok_save ? "ok" : "FAILED", ok_info ? "ok" : "FAILED", si.frame, si.island + 1, ok_load ? "ok" : "FAILED",
           same ? "IDENTICAL to uninterrupted run" : "DIFFERENT");
    return !(ok_save && ok_load && ok_info && same);
}
