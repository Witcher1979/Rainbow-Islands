/* Headless runner: replays an input log, optionally renders PPM frames, dumps state for validation.
   usage: ri_headless game_1000.bin Disk.1 OUTPREFIX --frames N [--island I] [--lives] [--blit]
                      [--input FILE] [--render DIR --render-every K --render-from F] */
#include "m68k_rt.h"
#include "amiga.h"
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

static FILE *wav; static uint32_t wav_frames;
static void on_audio(const int16_t *lr, int n) { fwrite(lr, 4, (size_t)n, wav); wav_frames += (uint32_t)n; }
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
static void on_frame(int frame) {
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
        else if (!strcmp(argv[i], "--blitlog")) { AM.blitlog = fopen(argv[++i], "w"); AM.opt_blit = 1; }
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
    AM.on_input = on_input;
    AM.on_frame = on_frame;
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
    cpu_run();
    if (wav) { wav_header(wav, wav_frames); fclose(wav); }
    if (AM.blitlog) fclose(AM.blitlog);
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
