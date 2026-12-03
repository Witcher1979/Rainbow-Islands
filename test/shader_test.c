/* TEST ONLY: draws a synthetic test pattern through each GPU shader (OpenGL renderer) and saves the results.
   usage: shader_test OUTPREFIX   (needs a display, e.g. xvfb-run with Mesa) */
#include "sdl_stub.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gpu.h"

int main(int argc, char **argv) {
    const char *out = argc > 1 ? argv[1] : "/tmp/shader";
    if (SDL_Init(SDL_INIT_VIDEO)) { printf("SDL_Init: %s\n", SDL_GetError()); return 1; }
    SDL_SetHint("SDL_RENDER_DRIVER", "opengl");
    SDL_Window *win = SDL_CreateWindow("shader test", 0, 0, 1024, 768, 0);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, 0) : NULL;
    if (!ren) { printf("renderer: %s\n", SDL_GetError()); return 1; }
    char err[512] = "";
    if (!gpu_init(ren, err, sizeof err)) { printf("gpu_init failed: %s\n", err); return 1; }
    /* synthetic 320x256 pattern: colour bars, a diagonal line, a checker block, a white circle */
    static uint8_t px[320 * 256 * 3];
    for (int y = 0; y < 256; y++) for (int x = 0; x < 320; x++) {
        uint8_t *p = px + (y * 320 + x) * 3;
        int bar = x / 40; p[0] = (bar & 1) ? 230 : 30; p[1] = (bar & 2) ? 200 : 40; p[2] = (bar & 4) ? 220 : 60;
        if (y > 150 && y < 200 && x > 20 && x < 120) { int c = ((x / 4) ^ (y / 4)) & 1; p[0] = p[1] = p[2] = c ? 255 : 0; }
        if (abs(x - y - 40) < 2) { p[0] = 255; p[1] = 255; p[2] = 0; }
        int dx = x - 240, dy = y - 180; if (dx * dx + dy * dy < 900) { p[0] = p[1] = p[2] = 250; }
    }
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, 320, 256);
    SDL_UpdateTexture(tex, NULL, px, 320 * 3);
    SDL_Rect dst = {32, 0, 960, 768};
    static uint8_t shot[1024 * 768 * 3];
    for (int mode = 1; mode <= 3; mode++) {
        SDL_RenderClear(ren);
        int drawn = gpu_draw(ren, tex, 320, 256, dst, mode);
        SDL_RenderFlush(ren);
        SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGB24, shot, 1024 * 3);
        SDL_RenderPresent(ren);
        char p[512]; snprintf(p, sizeof p, "%s_%d.ppm", out, mode);
        FILE *f = fopen(p, "wb"); fprintf(f, "P6 1024 768 255\n"); fwrite(shot, 1, sizeof shot, f); fclose(f);
        printf("mode %d: drawn %d -> %s\n", mode, drawn, p);
    }
    SDL_Quit();
    return 0;
}
