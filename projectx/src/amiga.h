#ifndef AMIGA_H
#define AMIGA_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    int frame, max_frames;
    int fire, joy1;
    int kbq[4096], kb_n, kb_i;
    int opt_blit, opt_display;
    void (*on_frame)(int frame);   /* called at vblank when display is enabled: render or display_skip() */
    void (*on_input)(int frame);   /* called after vblank: set fire/joy1/kbq */
    uint64_t blits, blit_words; int line_blits;
    int smooth_capture, smooth_selftest;         /* motion interpolation: capture draw calls / self-check */
    long st_updates, st_bad, st_pixels;
    FILE *blitlog;                               /* optional: one line per blit (analysis) */
    FILE *displog;                               /* optional: bitplane pointers per frame (analysis) */
    int opt_audio, audio_hz, audio_n;            /* audio_n = samples per frame (hz / 50) */
    int16_t audio[2 * 2048];
    void (*on_audio)(const int16_t *lr, int n); /* called once per frame with that frame's audio */
} AmigaState;

extern AmigaState AM;
int amiga_init(const uint8_t *slave, size_t slave_len);   /* disks via whd_set_disk first; 1 = ok */
void display_render(uint8_t *rgb);   /* 320x256x3 */
void display_skip(void);
extern uint32_t DISP_LINE_PTR[256];
extern uint8_t DISP_LINE_PAL[256][32][3];
void audio_render(int16_t *out, int n, int hz);
size_t amiga_state_save(uint8_t **out);          /* malloc'd snapshot; call only between frames */
int amiga_state_load(const uint8_t *data, size_t n);  /* 1 = ok */
int amiga_island(void);
void amiga_run_ahead(void);   /* picture one frame ahead; machine state unchanged */
#endif
