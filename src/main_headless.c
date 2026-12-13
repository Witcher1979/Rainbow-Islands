/* Headless runner: replays an input log, optionally renders PPM frames, dumps state for validation.
   usage: ri_headless game_1000.bin Disk.1 OUTPREFIX --frames N [--island I] [--lives] [--blit]
                      [--input FILE] [--render DIR --render-every K --render-from F] */
#include "m68k_rt.h"
#include "amiga.h"
#include "smooth.h"
#include "hdpack.h"
#include "music.h"
#include "arcade.h"
extern int SM_SHOWN_BUFFER, SM_MIXED_BUFFERS;
#include <string.h>

static uint8_t *load(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n); if (fread(b, 1, *n, f) != *n) { perror(p); exit(1); } fclose(f); return b;
}

/* input log: lines "frame fire joy1 [kbcode...]" written by amiga.py --record-input */
typedef struct { int frame, fire, joy1, nk, k[8]; } InRec;
static InRec *in_recs; static int in_n, in_i;
static void on_input(int frame) {
    while (in_i < in_n && in_recs[in_i].frame < frame) in_i++;
    if (in_i < in_n && in_recs[in_i].frame == frame) {
        AM.fire = in_recs[in_i].fire; AM.joy1 = in_recs[in_i].joy1;
        for (int i = 0; i < in_recs[in_i].nk; i++) AM.kbq[AM.kb_n++] = in_recs[in_i].k[i];
        in_i++;
    }
}

#ifdef RI_WATCH
uint32_t WATCH_LO, WATCH_HI; static int watch_from;
void watch_hit(uint32_t a, uint32_t v, int sz) { if (AM.frame >= watch_from) fprintf(stderr, "W f%d pc %06x a %06x v %x sz %d\n", AM.frame, PC, a, v, sz); }
#endif
static FILE *wav; static uint32_t wav_frames;
static void on_audio(const int16_t *lr, int n) {
    static int16_t mixed[2 * 4096]; memcpy(mixed, lr, (size_t)n * 4); music_mix(mixed, n, 44100);
    fwrite(mixed, 4, (size_t)n, wav); wav_frames += (uint32_t)n;
}
static void wav_header(FILE *f, uint32_t frames) {
    uint32_t data = frames * 4, riff = 36 + data, fmt = 16, rate = 44100, brate = 44100 * 4;
    uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&brate, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
}
static const char *rdir; static int r_every = 50, r_from = 0;
static uint8_t rgb[320 * 256 * 3];
static long hr_checked, hr_lines, hr_bad;
static const char *hd_dir; static int hd_mode; static double hd_phase = -1;     /* --hd-pack / --hd-dump / --hd-render */
static FILE *notelog;
extern void (*AUDIO_WRITE_HOOK)(int reg, int val);
static void audlog(int reg, int val) { if (notelog && reg >= 0xa0 && reg < 0xe0 && (reg & 15) == 6) fprintf(notelog, "P %d %d %d\n", AM.frame, (reg - 0xa0) >> 4, val); }
static void songlog(uint32_t pc) {
    if (notelog && pc == 0x36feu) {
        uint32_t ret = (uint32_t)(MEM[A[7] & 0x7ffff] << 24 | MEM[(A[7] + 1) & 0x7ffff] << 16 | MEM[(A[7] + 2) & 0x7ffff] << 8 | MEM[(A[7] + 3) & 0x7ffff]);
        int voice = (int)((A[4] - (A[5] + 1878)) / 0x6a);
        uint32_t a4 = A[4] & 0x7ffff; int dma = MEM[a4 + 96] << 8 | MEM[a4 + 97];
        fprintf(notelog, "N %d %d %d %x %d\n", AM.frame, voice, dma, ret, D[0] & 0xffff);
    }
    if (pc == 0x356eu) fprintf(stderr, "frame %d: song request %d (a5 %06x, island %d)\n", AM.frame, D[0] & 0xff, A[5], amiga_island());
    if (pc == 0x33f6u) fprintf(stderr, "frame %d: all sound stopped\n", AM.frame);
}
static int song_at = -1, song_no;           /* --song N@F (analysis only: changes the game) */
static void on_frame(int frame) {
    if (frame == song_at) { uint32_t a = (A[5] + 1870) & 0xffffff; MEM[a] = 0; MEM[a + 1] = (uint8_t)song_no; fprintf(stderr, "song %d requested at frame %d (a5 %06x)\n", song_no, frame, A[5]); }
    if (hd_mode) {                              /* the 4x renderer every frame (exact picture, no in-between) */
        static uint8_t *hd4; if (!hd4) hd4 = malloc(1280 * 1024 * 3);
        display_render(rgb);
        SM_PACK_FRAME = frame; HD_DUMP_ISLAND = amiga_island();
        smooth_render_hires(hd_phase < 0 ? -1.0 : frame + hd_phase, 4, rgb, hd4);
        if (hd_dir && frame >= r_from && frame % r_every == 0) {
            char p[512]; snprintf(p, sizeof p, "%s/hd_%05d.ppm", hd_dir, frame);
            FILE *f = fopen(p, "wb"); fprintf(f, "P6\n1280 1024\n255\n"); fwrite(hd4, 1, 1280 * 1024 * 3, f); fclose(f);
        }
        return;
    }
    if (getenv("RI_LINEPTR") && frame == atoi(getenv("RI_LINEPTR"))) {
        display_render(rgb);
        for (int y = 190; y < 230; y += 2) fprintf(stderr, "line %d ptr %x\n", y, DISP_LINE_PTR[y]);
    }
    if (getenv("RI_HIRES_DUMP") && frame >= atoi(getenv("RI_HIRES_DUMP")) && frame < atoi(getenv("RI_HIRES_DUMP")) + 12) {
        static uint8_t *hd; if (!hd) hd = malloc(1280 * 1024 * 3);
        display_render(rgb);
        for (int k = 0; k < 3; k++) {                  /* three in-between steps per emulated frame */
            double ph = frame + k / 3.0;
            smooth_render_hires(ph, 4, rgb, hd);
            char p[256]; snprintf(p, sizeof p, "/tmp/hd/f%04d_%d.ppm", frame, k);
            FILE *f = fopen(p, "wb"); fprintf(f, "P6 640 512 255\n");
            for (int y = 0; y < 512; y++) for (int x = 0; x < 640; x++) fwrite(hd + ((size_t)(y * 2) * 1280 + x * 2) * 3, 1, 3, f);
            fclose(f);
            fprintf(stderr, "frame %d step %d phase %.3f shown %d\n", frame, k, ph, SM_SHOWN_BUFFER);
        }
    }
    if (getenv("RI_HIRES_TEST")) {            /* compare the interpolated renderer at phase 1 with the real frame */
        static uint8_t *hi; if (!hi) hi = malloc(1280 * 1024 * 3);
        display_render(rgb);
        int lines;
        if (getenv("RI_HD_CHECK")) {          /* compare the upscaled picture with plain 4x pixels */
            static uint8_t *nn; static long frames, px, worst; if (!nn) nn = malloc(1280 * 1024 * 3);
            SM_HD = 0; smooth_render_hires(frame + 0.5, 4, rgb, nn);
            SM_HD = 1; smooth_render_hires(frame + 0.5, 4, rgb, hi); SM_HD = 0;
            long d = 0; for (long i = 0; i < 1280L * 1024; i++) d += memcmp(nn + 3 * i, hi + 3 * i, 3) != 0;
            frames++; px += d; if (d > worst) worst = d;
            if (frame % 200 == 0) fprintf(stderr, "upscaler: %ld frames, average %.2f%% of pixels changed by edge smoothing, worst %.2f%%\n", frames, 100.0 * px / frames / (1280.0 * 1024), 100.0 * worst / (1280.0 * 1024));
        }
        lines = smooth_render_hires(-1.0, 4, rgb, hi);
        extern int SM_SHOWN_BUFFER, SM_MIXED_BUFFERS;
        static long torn; if (lines && SM_MIXED_BUFFERS) torn++;
        if (getenv("RI_TORN_REPORT") && frame == AM.max_frames) fprintf(stderr, "frames where the original display switched buffers part-way down (tear): %ld\n", torn);
        if (lines && SM_SHOWN_BUFFER >= 0 && !SM_MIXED_BUFFERS) {   /* the whole playfield shows the latest buffer */
            hr_checked++; hr_lines += lines; long bad = 0;
            for (int y = 0; y < 256; y++) for (int x = 0; x < 320; x++)
                bad += memcmp(hi + ((size_t)(y * 4) * 1280 + x * 4) * 3, rgb + ((size_t)y * 320 + x) * 3, 3) != 0;
            if (bad) {
                hr_bad++;
                if (getenv("RI_HIRES_DEBUG") && hr_bad <= 400) {
                    long memchg = smooth_selftest();              /* compositor vs memory right now */
                    int x0 = 999, x1 = -1, y0 = 999, y1 = -1;
                    for (int y = 0; y < 256; y++) for (int x = 0; x < 320; x++)
                        if (memcmp(hi + ((size_t)(y * 4) * 1280 + x * 4) * 3, rgb + ((size_t)y * 320 + x) * 3, 3)) {
                            if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
                    fprintf(stderr, "shown %d ", SM_SHOWN_BUFFER);
                    fprintf(stderr, "frame %d: %ld px differ, box x %d-%d y %d-%d; compositor vs memory now: %ld px differ\n",
                            frame, bad, x0, x1, y0, y1, memchg);
                }
            }
        }
        return;
    }
    if (rdir && frame >= r_from && frame % r_every == 0) {
        display_render(rgb);
        char p[512]; snprintf(p, sizeof p, "%s/frame_%05d.ppm", rdir, frame);
        FILE *f = fopen(p, "wb"); fprintf(f, "P6\n320 256\n255\n"); fwrite(rgb, 1, sizeof rgb, f); fclose(f);
    } else display_skip();
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s game_1000.bin Disk.1 OUTPREFIX [options]\n", argv[0]); return 1; }
    size_t il, dl; uint8_t *img = load(argv[1], &il), *disk = load(argv[2], &dl);
    const char *out = argv[3], *infile = NULL, *save_file = NULL, *load_file = NULL; int save_at = -1;
    AM.max_frames = 300;
    for (int i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "--frames")) AM.max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--island")) OPT_ISLAND = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--lives")) OPT_LIVES = 1;
        else if (!strcmp(argv[i], "--blit")) AM.opt_blit = 1;
        else if (!strcmp(argv[i], "--input")) infile = argv[++i];
        else if (!strcmp(argv[i], "--render")) { rdir = argv[++i]; AM.opt_blit = 1; AM.opt_display = 1; }
        else if (!strcmp(argv[i], "--render-every")) r_every = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--render-from")) r_from = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--save-at")) { save_at = atoi(argv[++i]); save_file = argv[++i]; }
        else if (!strcmp(argv[i], "--load")) load_file = argv[++i];
        else if (!strcmp(argv[i], "--batch")) RT_BATCH = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--smooth-test")) { AM.smooth_capture = 1; AM.smooth_selftest = 1; AM.opt_blit = 1; }
        else if (!strcmp(argv[i], "--blitlog")) { AM.blitlog = fopen(argv[++i], "w"); AM.opt_blit = 1; }
        else if (!strcmp(argv[i], "--hd-pack")) { int k = hd_open(argv[++i]); HD_PACK = 1; hd_mode = 1; printf("HD pack: %d pictures\n", k); }
        else if (!strcmp(argv[i], "--hd-dump")) { hd_dump_open(argv[++i]); hd_mode = 1; }
        else if (!strcmp(argv[i], "--hd-render")) { hd_dir = argv[++i]; hd_mode = 1; }
        else if (!strcmp(argv[i], "--arcade-music")) { char e[300]; if (!arcade_load_zip(argv[++i], e, sizeof e)) { fprintf(stderr, "%s\n", e); return 1; } music_install(); music_set_arcade(1); }
        else if (!strcmp(argv[i], "--song")) { sscanf(argv[++i], "%d@%d", &song_no, &song_at); }
        else if (!strcmp(argv[i], "--hd-auto")) { HD_AUTO = 1; hd_mode = 1; }
        else if (!strcmp(argv[i], "--hd-palettes")) hd_palette_file(argv[++i]);
        else if (!strcmp(argv[i], "--hd-auto-budget")) SM_AUTO_BUDGET = atol(argv[++i]);
        else if (!strcmp(argv[i], "--hd-phase")) hd_phase = atof(argv[++i]);   /* in-between picture (0..1) */
        else if (!strcmp(argv[i], "--upscale")) SM_HD = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--displog")) AM.displog = fopen(argv[++i], "w");
        else if (!strcmp(argv[i], "--wav")) { wav = fopen(argv[++i], "wb"); wav_header(wav, 0); AM.opt_audio = 1; AM.audio_hz = 44100; AM.audio_n = 882; AM.on_audio = on_audio; }
    }
    if (infile) {
        FILE *f = fopen(infile, "r"); if (!f) { perror(infile); return 1; }
        in_recs = calloc(200000, sizeof *in_recs); char line[256];
        while (fgets(line, sizeof line, f) && in_n < 200000) {
            InRec *r = &in_recs[in_n]; char *s = line; int n;
            if (sscanf(s, "%d %d %d%n", &r->frame, &r->fire, &r->joy1, &n) < 3) continue;
            s += n; r->nk = 0;
            while (r->nk < 8 && sscanf(s, "%d%n", &r->k[r->nk], &n) == 1) { r->nk++; s += n; }
            in_n++;
        }
        fclose(f);
    }
    if (getenv("RI_SONGLOG")) RT_SOUND_HOOK = songlog;
    if (getenv("RI_NOTELOG")) { notelog = fopen(getenv("RI_NOTELOG"), "w"); RT_SOUND_HOOK = songlog; AUDIO_WRITE_HOOK = audlog; }
    if (hd_mode) { AM.smooth_capture = 1; AM.opt_blit = 1; AM.opt_display = 1; }
    AM.on_input = on_input;
    AM.on_frame = on_frame;
#ifdef RI_WATCH
    if (getenv("RI_WATCH")) sscanf(getenv("RI_WATCH"), "%x,%x,%d", &WATCH_LO, &WATCH_HI, &watch_from);
#endif
    amiga_init(img, il, disk, dl);
    if (load_file) {
        size_t sn; uint8_t *sd = load(load_file, &sn);
        if (!amiga_state_load(sd, sn)) { fprintf(stderr, "bad snapshot %s\n", load_file); return 1; }
        free(sd);
    }
    if (save_at > 0) {                          /* run to the save point between frames, snapshot, continue */
        int final = AM.max_frames;
        AM.max_frames = save_at; cpu_run();
        uint8_t *sd; size_t sn = amiga_state_save(&sd);
        FILE *sf = fopen(save_file, "wb"); fwrite(sd, 1, sn, sf); fclose(sf); free(sd);
        AM.max_frames = final;
    }
    if (getenv("RI_RUNAHEAD")) {                /* test: a speculative frame after every frame must change nothing */
        int final = AM.max_frames;
        while (AM.frame < final) { AM.max_frames = AM.frame + 1; cpu_run(); if (AM.frame < final) amiga_run_ahead(); }
    } else cpu_run();
    if (wav) { wav_header(wav, wav_frames); fclose(wav); }
    if (hd_mode) { hd_dump_close(); if (HD_AUTO) printf("automatic HD pictures made: %ld (tiles %ld, sprites %ld, CPU objects %ld, screen cells %ld)\n", HD_AUTO_MADE, HD_AUTO_KIND[0], HD_AUTO_KIND[1], HD_AUTO_KIND[2], HD_AUTO_KIND[3]);
        if (HD_PACK) printf("HD pack lookups: %ld found, %ld not found\n", HD_HITS, HD_MISSES); }
    if (AM.blitlog) fclose(AM.blitlog);
    if (getenv("RI_HIRES_TEST")) printf("hi-res renderer: %ld frames checked (%ld playfield lines), %ld differ from the real frame\n", hr_checked, hr_lines, hr_bad);
    if (AM.smooth_selftest)
    {   extern long SM_RESIDUAL_PIXELS, SM_RESIDUAL_OBJECTS;
        printf("smooth self-test: %ld updates checked, %ld with differences (%ld pixels); CPU-drawn objects captured: %ld (%ld pixels)\n",
               AM.st_updates, AM.st_bad, AM.st_pixels, SM_RESIDUAL_OBJECTS, SM_RESIDUAL_PIXELS); }
    if (AM.displog) fclose(AM.displog);
    char p[512];
    snprintf(p, sizeof p, "%s_chipram.bin", out); FILE *f = fopen(p, "wb"); fwrite(MEM, 1, CHIP, f); fclose(f);
    snprintf(p, sizeof p, "%s_executed.bin", out); f = fopen(p, "wb"); fwrite(EXECUTED, 1, il, f); fclose(f);
    snprintf(p, sizeof p, "%s_state.txt", out); f = fopen(p, "w");
    fprintf(f, "pc %x sr %x cycles %llu icount %llu frame %d\n", PC, get_sr(), (unsigned long long)CYCLES, (unsigned long long)ICOUNT, AM.frame);
    for (int i = 0; i < 8; i++) fprintf(f, "d%d %x a%d %x\n", i, D[i], i, A[i]);
    fprintf(f, "usp %x ssp %x\n", USP, SSP); fclose(f);
    printf("frames %d  instructions %llu (interpreted %llu)  cycles %llu  blits %llu\n", AM.frame, (unsigned long long)ICOUNT, (unsigned long long)INTERP_COUNT, (unsigned long long)CYCLES, (unsigned long long)AM.blits);
    return 0;
}
