/* Synthetic speed test (no game code): runs a small 68000 loop of my own through the same
   interpreter, plus the per-frame display and audio work, and reports how many frames per second the
   machine can emulate. The game needs 50. */
#include "m68k_rt.h"
#include "amiga.h"
#include <string.h>
#include <time.h>

static const uint8_t PROG[] = {
    0x41, 0xf9, 0x00, 0x00, 0x20, 0x00,   /* $1000 lea ($2000).l,a0     */
    0x36, 0x3c, 0x03, 0xe7,               /* $1006 move.w #999,d3       */
    0x20, 0xc0,                           /* $100a move.l d0,(a0)+      */
    0xd0, 0x81,                           /* $100c add.l d1,d0          */
    0x34, 0x11,                           /* $100e move.w (a1),d2       */
    0xe5, 0x8a,                           /* $1010 lsl.l #2,d2          */
    0x51, 0xcb, 0xff, 0xf6,               /* $1012 dbra d3,$100a        */
    0x60, 0xe8                            /* $1016 bra.s $1000          */
};
static uint8_t rgb[320 * 256 * 3];
static void on_frame(int f) { (void)f; display_render(rgb); }
static void on_audio(const int16_t *a, int n) { (void)a; (void)n; }

int main(void) {
    static uint8_t disk[901120];
    memset(&AM, 0, sizeof AM);
    AM.opt_blit = 1; AM.opt_display = 1; AM.on_frame = on_frame;
    AM.opt_audio = 1; AM.audio_hz = 44100; AM.audio_n = 882; AM.on_audio = on_audio;
    amiga_init(PROG, sizeof PROG, disk, sizeof disk);
    PC = 0x1000; A[1] = 0x3000; D[1] = 0x01010101;
    const int frames = 2000;
    AM.max_frames = frames;
    clock_t t0 = clock();
    cpu_run();
    double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
    if (s <= 0) s = 1e-6;
    printf("bench: %d frames, %.1f M instructions in %.3f s CPU -> %.0f frames/s (%.1f M instr/s), %.0fx the 50 fps needed\n",
           frames, ICOUNT / 1e6, s, frames / s, ICOUNT / 1e6 / s, frames / s / 50.0);
    return 0;
}
