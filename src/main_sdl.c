/* Rainbow Islands native front end (SDL2): launcher menu, window/fullscreen, input, sound, pacing.
   usage: rainbow_islands [game_1000.bin] [Disk.1] [--no-menu] [--lives] [--jump-button] [--no-sound]
                          [--fullscreen] [--frames N]
   Settings chosen in the menu are saved to ri_settings.txt and used as defaults next time.

   In game: arrows / WASD move, Space / Ctrl / Z fire, F1 / F2 = 1 / 2 players, P = pause,
            F11 / Alt+Enter = fullscreen, F12 = switch jump mode,
            Esc or pad Back = game menu (resume, save / load in 10 slots, settings, quit).
   Jump modes (same choice as the WHDLoad install's Custom3 option):
     up = jump (Amiga) - up on stick / d-pad / keys jumps; pad A and B both fire.
     jump button       - pad B or key X jumps, pad A fires; pushing up does not jump. */
#ifndef _WIN32
#define SDL_MAIN_HANDLED          /* on Windows SDL2main provides WinMain so the exe has no console window */
#endif
#ifdef RI_SDL_STUB
#include "sdl_stub.h"
#else
#include <SDL.h>
#endif
#include "m68k_rt.h"
#include "amiga.h"
#include "menu.h"
#include "saves.h"
#include "platform.h"
#include "install.h"
#include "smooth.h"
#include "hdpack.h"
#include "music.h"
#include "arcade.h"
#include "gpu.h"
#include "secrets.h"
#include <time.h>
#include <string.h>

static char SETTINGS_FILE[1100];

static uint8_t rgb[320 * 256 * 3], rgb_prev[320 * 256 * 3], rgb_out[320 * 256 * 3], rgb_diag[320 * 256 * 3];
#define HS 4                                  /* interpolated picture: 4x the original resolution */
static uint8_t rgb_hi[320 * HS * 256 * HS * 3];
/* diagnostics (Home key toggles the overlay; figures are also written to ri_log.txt once a second) */
static int diag_on; static FILE *diag_log; static int diag_lines;
static int secrets_on; static char secrets_path[1100];
static char diag_text[8][64];
static const char *pm_shot;                 /* test aid: capture the game menu (over a synthetic background) */
static uint8_t test_bg[320 * 256 * 3];
static void on_frame(int frame) { (void)frame; display_render(rgb); }
static void on_input(int frame) { (void)frame; }
static SDL_AudioDeviceID adev;
/* Audio: the game always runs at exactly 50 Hz from the PC clock. Each game frame produces 882 stereo samples;
   they are resampled by at most +/-DRC_MAX to keep the device queue near AUDIO_TARGET, so the sound card's
   clock can never slow the game down and the buffer never runs dry (dynamic rate control). */
#define AUDIO_TARGET (882 * 4)               /* samples queued we aim for: ~80 ms */
static double DRC_MAX = 0.005;               /* max resampling (0.5 %, inaudible) */
static int underruns;
static void on_audio(const int16_t *lr_in, int n) {
    if (!adev) return;
    static int16_t lr[2 * 2048];
    if (n > 2048) n = 2048;
    memcpy(lr, lr_in, (size_t)n * 4);
    music_mix(lr, n, 44100);                     /* arcade music (MUSIC: ARCADE) */
    uint32_t q = SDL_GetQueuedAudioSize(adev) / 4;
    if (q == 0) underruns++;
    double err = ((double)AUDIO_TARGET - (double)q) / AUDIO_TARGET;     /* >0: buffer low -> make more */
    double ratio = 1.0 + err * DRC_MAX;
    if (ratio > 1.0 + DRC_MAX) ratio = 1.0 + DRC_MAX;
    if (ratio < 1.0 - DRC_MAX) ratio = 1.0 - DRC_MAX;
    static int16_t out[2 * 2048];
    int m = (int)(n * ratio + 0.5);
    if (m < 2) m = 2;
    if (m > 2048) m = 2048;
    for (int i = 0; i < m; i++) {                       /* linear resample n -> m samples */
        double pos = (double)i * (n - 1) / (m - 1); int k = (int)pos; double f = pos - k;
        int k2 = k + 1 < n ? k + 1 : k;
        out[2 * i] = (int16_t)(lr[2 * k] * (1 - f) + lr[2 * k2] * f);
        out[2 * i + 1] = (int16_t)(lr[2 * k + 1] * (1 - f) + lr[2 * k2 + 1] * f);
    }
    SDL_QueueAudio(adev, out, (uint32_t)m * 4);
}

static uint8_t *load(const char *p, size_t *n) {
    FILE *f = ri_fopen(p, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", p); return NULL; }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n);
    if (fread(b, 1, *n, f) != *n) { fclose(f); free(b); return NULL; }
    fclose(f); return b;
}

/* SDL scancode -> Amiga raw key code (-1 = not passed through) */
static int amiga_key(int sc) {
    if (sc >= 4 && sc <= 29) {
        static const int az[26] = {0x20,0x35,0x33,0x22,0x12,0x23,0x24,0x25,0x17,0x26,0x27,0x28,0x37,
                                   0x36,0x18,0x19,0x10,0x13,0x21,0x14,0x16,0x34,0x11,0x32,0x15,0x31};
        return az[sc - 4];
    }
    if (sc >= 30 && sc <= 38) return 0x01 + (sc - 30);
    if (sc == 39) return 0x0a;
    if (sc >= 58 && sc <= 67) return 0x50 + (sc - 58);
    switch (sc) {
    case 40: return 0x44; case 41: return 0x45; case 42: return 0x41; case 43: return 0x42;
    case 44: return 0x40; case 76: return 0x46;
    case 79: return 0x4e; case 80: return 0x4f; case 81: return 0x4d; case 82: return 0x4c;
    }
    return -1;
}

/* ------------------------------------------------------------------ display setup */
typedef struct { int w, h; } Res;
static Res RES[64]; static int nres;
static void add_res(int w, int h) {
    if (w < 640 || h < 480) return;
    for (int i = 0; i < nres; i++) if (RES[i].w == w && RES[i].h == h) return;
    if (nres < 64) { RES[nres].w = w; RES[nres].h = h; nres++; }
}
static void build_res_list(void) {
    nres = 0;
    add_res(0, 0);                                   /* placeholder for "desktop / default" (index 0) */
    RES[0].w = 0; RES[0].h = 0; nres = 1;
    int n = SDL_GetNumDisplayModes(0);
    for (int i = 0; i < n; i++) { SDL_DisplayMode m; if (SDL_GetDisplayMode(0, i, &m) == 0) add_res(m.w, m.h); }
    static const int common[][2] = {{960, 768}, {1280, 720}, {1280, 1024}, {1600, 900}, {1920, 1080},
                                    {2560, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160}};
    for (size_t i = 0; i < sizeof common / sizeof common[0]; i++) add_res(common[i][0], common[i][1]);
    /* sort (keep index 0) by width then height */
    for (int i = 1; i < nres; i++) for (int j = i + 1; j < nres; j++)
        if (RES[j].w < RES[i].w || (RES[j].w == RES[i].w && RES[j].h < RES[i].h)) { Res t = RES[i]; RES[i] = RES[j]; RES[j] = t; }
}
static int res_index(const Settings *s) {
    for (int i = 0; i < nres; i++) if (RES[i].w == s->res_w && RES[i].h == s->res_h) return i;
    return 0;
}

static void apply_window(SDL_Window *win, const Settings *s) {
    SDL_DisplayMode desk; SDL_GetDesktopDisplayMode(0, &desk);
    int want_hz = FPS_CHOICES[s->fps];
    if (s->fullscreen) {
        int res_differs = s->res_w && s->res_h && (s->res_w != desk.w || s->res_h != desk.h);
        int hz_differs = want_hz && desk.refresh_rate && want_hz != desk.refresh_rate;
        if (res_differs || hz_differs) {                       /* exclusive fullscreen: ask for size and refresh */
            SDL_DisplayMode m, got; memset(&m, 0, sizeof m);
            m.w = s->res_w ? s->res_w : desk.w; m.h = s->res_h ? s->res_h : desk.h; m.refresh_rate = want_hz;
            if (SDL_GetClosestDisplayMode(0, &m, &got)) m = got;
            SDL_SetWindowDisplayMode(win, &m);
            SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN);
        } else SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP);
    } else {
        SDL_SetWindowFullscreen(win, 0);
        int w = s->res_w ? s->res_w : 960, h = s->res_h ? s->res_h : 768;
        if (w > desk.w) w = desk.w; if (h > desk.h) h = desk.h;
        SDL_SetWindowSize(win, w, h);
        SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
}

/* ---- widescreen side fills. out: (2*sw) x 512 RGB; columns [0,sw) = left side, [sw,2sw) = right side,
   two texture rows per original line. 1 = decorative border (own design), 2 = scenery colours carried
   outwards, 3 = blurred mirror of the playfield edges. */
static void sides_render(int mode, const uint8_t *rgb, int sw, uint8_t *out, double secs) {
    int W = 2 * sw;
    static float acc[256][2][3];
    if (mode == 2 || mode == 3) {
        /* per line: the colour near each edge (extend) or a mirrored strip (mirror), then blurred */
        static float img[256][640][3];
        for (int y = 0; y < 256; y++) {
            const uint8_t *L = rgb + (size_t)y * 320 * 3;
            for (int side = 0; side < 2; side++) {
                float a[3] = {0, 0, 0};
                for (int i = 0; i < 6; i++) { int x = side ? 319 - i : i; for (int c = 0; c < 3; c++) a[c] += L[3 * x + c] / 6.0f; }
                for (int c = 0; c < 3; c++) acc[y][side][c] = a[c];
            }
            for (int x = 0; x < W; x++) {
                int side = x >= sw, d = side ? x - sw : sw - 1 - x;      /* distance from the playfield edge */
                float t = (float)d / (float)(sw > 1 ? sw - 1 : 1), *o = img[y][x];
                if (mode == 2) {
                    for (int c = 0; c < 3; c++) o[c] = acc[y][side][c] * (1.0f - 0.45f * t);
                } else {
                    int mx = d % 320; mx = side ? 319 - mx : mx;
                    for (int c = 0; c < 3; c++) o[c] = L[3 * mx + c] * (0.55f - 0.25f * t);
                }
            }
        }
        /* blur: vertical then horizontal box blur (stronger for the mirror) */
        int rv = mode == 2 ? 4 : 6, rh = mode == 2 ? 2 : 6;
        static float tmp[256][640][3];
        for (int x = 0; x < W; x++) for (int y = 0; y < 256; y++) {
            float a[3] = {0, 0, 0}; int n = 0;
            for (int k = -rv; k <= rv; k++) { int yy = y + k; if (yy < 0 || yy > 255) continue; for (int c = 0; c < 3; c++) a[c] += img[yy][x][c]; n++; }
            for (int c = 0; c < 3; c++) tmp[y][x][c] = a[c] / n;
        }
        for (int y = 0; y < 256; y++) for (int x = 0; x < W; x++) {
            int side = x >= sw, lo = side ? sw : 0, hi = side ? W - 1 : sw - 1;
            float a[3] = {0, 0, 0}; int n = 0;
            for (int k = -rh; k <= rh; k++) { int xx = x + k; if (xx < lo || xx > hi) continue; for (int c = 0; c < 3; c++) a[c] += tmp[y][xx][c]; n++; }
            for (int r = 0; r < 2; r++) {
                uint8_t *o = out + ((size_t)(2 * y + r) * W + x) * 3;
                for (int c = 0; c < 3; c++) { float v = a[c] / n; o[c] = (uint8_t)(v > 255 ? 255 : v); }
            }
        }
        return;
    }
    /* decorative border: night-blue gradient, a soft seven-colour band along the playfield edge,
       and slowly drifting sparkles */
    static const uint8_t band[7][3] = {{230,60,60},{240,150,40},{240,220,60},{80,200,80},{70,170,230},{60,90,210},{160,80,200}};
    for (int y = 0; y < 512; y++) for (int x = 0; x < W; x++) {
        int side = x >= sw, d = side ? x - sw : sw - 1 - x;
        uint8_t *o = out + ((size_t)y * W + x) * 3;
        float g = (float)y / 511.0f;
        float r = 10 + 14 * g, gg = 14 + 20 * g, b = 50 + 50 * g;
        int bw = sw / 24 + 1;                                         /* band stripe width */
        if (d < 7 * bw + 2) {
            int i = d / bw; if (i > 6) i = 6;
            float f = d >= 7 * bw ? 0.4f : 0.85f;
            r = r * (1 - f) + band[i][0] * f; gg = gg * (1 - f) + band[i][1] * f; b = b * (1 - f) + band[i][2] * f;
        } else {
            unsigned hsh = (unsigned)(x * 73856093u) ^ (unsigned)(((y + (int)(secs * 12)) / 3) * 19349663u);
            if ((hsh % 997) == 0) { r = 230; gg = 230; b = 255; }
        }
        o[0] = (uint8_t)r; o[1] = (uint8_t)gg; o[2] = (uint8_t)b;
    }
}

/* destination rectangle for the 320x256 PAL picture inside the output */
static SDL_Rect game_rect(SDL_Renderer *ren, int aspect) {
    int ow, oh; SDL_GetRendererOutputSize(ren, &ow, &oh);
    SDL_Rect r = {0, 0, ow, oh};
    if (aspect == 1) return r;                                  /* stretch */
    if (aspect == 2) {                                          /* integer scale, square pixels */
        int k = ow / 320 < oh / 256 ? ow / 320 : oh / 256; if (k < 1) k = 1;
        r.w = 320 * k; r.h = 256 * k;
    } else {                                                    /* original 4:3 display */
        r.h = oh; r.w = oh * 4 / 3;
        if (r.w > ow) { r.w = ow; r.h = ow * 3 / 4; }
    }
    r.x = (ow - r.w) / 2; r.y = (oh - r.h) / 2;
    return r;
}

/* Sharp, even scaling to any screen size (4K included): enlarge by the largest whole number with plain pixel
   copies (every pixel the same size), then smooth only the small remaining step to the exact size. Avoids the
   uneven 2-and-3-pixel-wide pixels of a plain nearest stretch, and the blur of a plain smooth stretch. */
static void present_sharp(SDL_Renderer *ren, SDL_Texture *tex, int tw, int th, SDL_Rect dst, int smooth) {
    static SDL_Texture *mid; static int mw, mh; static SDL_Renderer *mren;
    int k = dst.w / tw < dst.h / th ? dst.w / tw : dst.h / th;
    if (smooth || k < 1 || (k * tw == dst.w && k * th == dst.h) || !SDL_RenderTargetSupported(ren)) {
        SDL_SetTextureScaleMode(tex, smooth ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
        SDL_RenderCopy(ren, tex, NULL, &dst); return;
    }
    if (k == 1) { SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear); SDL_RenderCopy(ren, tex, NULL, &dst); return; }
    if (!mid || mw != tw * k || mh != th * k || mren != ren) {
        if (mid && mren == ren) SDL_DestroyTexture(mid);
        mid = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, tw * k, th * k);
        mw = tw * k; mh = th * k; mren = ren;
        if (!mid) { SDL_RenderCopy(ren, tex, NULL, &dst); return; }
    }
    SDL_SetTextureScaleMode(tex, SDL_ScaleModeNearest);
    SDL_SetRenderTarget(ren, mid); SDL_RenderCopy(ren, tex, NULL, NULL); SDL_SetRenderTarget(ren, NULL);
    SDL_SetTextureScaleMode(mid, SDL_ScaleModeLinear);
    SDL_RenderCopy(ren, mid, NULL, &dst);
}

/* ------------------------------------------------------------------ HD art pack */
static int hd_count = -1;                     /* pictures in the hd folder (-1 = not looked yet) */
static void hd_reload(void) {
    char p[1100]; ri_path(p, sizeof p, "hd"); hd_count = hd_open(p);
    ri_path(p, sizeof p, "hd_palettes.txt"); hd_palette_file(p);   /* colours learned on earlier runs: fades look right at once */
}

/* ------------------------------------------------------------------ arcade music */
/* The arcade sound program: kept as arcade_sound.bin once found; otherwise from rbisland.zip next to the game,
   or (ask = 1) picked by the player. Returns 1 when it is ready. */
static char arcade_zip_arg[1100];
static int arcade_find(int ask) {
    if (arcade_ready()) return 1;
    char p[1100], e[600];
    ri_path(p, sizeof p, "arcade_sound.bin");
    FILE *f = ri_fopen(p, "rb");
    if (f) {
        static uint8_t rom[0x10000]; size_t n = fread(rom, 1, sizeof rom, f); fclose(f);
        if (arcade_load_rom(rom, n)) return 1;
    }
    char zp[1100] = "";
    if (arcade_zip_arg[0]) snprintf(zp, sizeof zp, "%s", arcade_zip_arg);
    else { ri_path(zp, sizeof zp, "rbisland.zip"); if (!ri_exists(zp)) { zp[0] = 0; if (ask && !ri_pick_zip(zp, sizeof zp)) zp[0] = 0; } }
    if (!zp[0]) return 0;
    if (!arcade_load_zip(zp, e, sizeof e)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Rainbow Islands", e, NULL);
        return 0;
    }
    size_t n; uint8_t *rom = zip_read(zp, "b22-14.43", &n);           /* keep just the sound program */
    if (rom) { FILE *o = ri_fopen(p, "wb"); if (o) { fwrite(rom, 1, n, o); fclose(o); } free(rom); }
    return 1;
}

/* ------------------------------------------------------------------ menu */
#define MW 480
#define MH 270
static uint8_t mbuf[MW * MH * 3];

enum { M_DISPLAY, M_RES, M_ASPECT, M_FILTER, M_HDART, M_SHADER, M_FPS, M_MOTION, M_RUNAHEAD, M_WIDE, M_JUMP, M_SOUND, M_MUSIC, M_LIVES, M_START, M_QUIT, M_COUNT };

static void menu_value(const Settings *s, int item, char *out, size_t n) {
    switch (item) {
    case M_DISPLAY: snprintf(out, n, "%s", s->fullscreen ? "FULLSCREEN" : "WINDOW"); break;
    case M_RES:
        if (!s->res_w) snprintf(out, n, "%s", s->fullscreen ? "DESKTOP" : "960 X 768");
        else snprintf(out, n, "%d X %d", s->res_w, s->res_h);
        break;
    case M_ASPECT: snprintf(out, n, "%s", s->aspect == 0 ? "ORIGINAL 4:3" : s->aspect == 1 ? "STRETCH TO FILL" : "INTEGER SCALE"); break;
    case M_FILTER: { static const char *F[5] = {"SHARP", "SMOOTH", "PIXEL ART (SCALE4X)", "PIXEL ART (EAGLE)", "CRT SCANLINES"};
                     snprintf(out, n, "%s", F[s->smooth >= 0 && s->smooth < 5 ? s->smooth : 0]); break; }
    case M_FPS:
        if (FPS_CHOICES[s->fps]) snprintf(out, n, "%d FPS%s", FPS_CHOICES[s->fps], s->fps == 0 ? " (ORIGINAL)" : "");
        else snprintf(out, n, "MATCH MONITOR");
        break;
    case M_MOTION: snprintf(out, n, "%s", s->motion == 2 ? "INTERPOLATE" : s->motion == 1 ? "FRAME BLEND" : "OFF"); break;
    case M_HDART:
        if (!s->hdart) snprintf(out, n, "OFF");
        else if (hd_count > 0) snprintf(out, n, "ON (+%d OWN PICTURES)", hd_count);
        else snprintf(out, n, "ON");
        break;
    case M_SHADER: { static const char *G[4] = {"OFF", "SHARP BILINEAR", "CRT", "CRT CURVED"};
                     snprintf(out, n, "%s", G[s->shader >= 0 && s->shader < 4 ? s->shader : 0]); break; }
    case M_RUNAHEAD: snprintf(out, n, "%s", s->runahead ? "ON (1 FRAME LESS LAG)" : "OFF"); break;
    case M_WIDE: { static const char *W[4] = {"OFF", "DECORATIVE BORDER", "EXTENDED SCENERY", "BLURRED MIRROR"};
                   snprintf(out, n, "%s", W[s->widescreen >= 0 && s->widescreen < 4 ? s->widescreen : 0]); break; }
    case M_JUMP: snprintf(out, n, "%s", s->jump_button ? "JUMP BUTTON (B / X)" : "UP = JUMP (AMIGA)"); break;
    case M_SOUND: snprintf(out, n, "%s", s->sound ? "ON" : "OFF"); break;
    case M_MUSIC: snprintf(out, n, "%s", s->music ? "ARCADE" : "AMIGA"); break;
    case M_LIVES: snprintf(out, n, "%s", s->lives ? "ON" : "OFF"); break;
    default: out[0] = 0;
    }
}
static const char *LABELS[M_COUNT] = {"DISPLAY", "RESOLUTION", "PICTURE", "FILTER", "HD ART", "GPU SHADER", "FRAME RATE", "SMOOTH MOTION", "RUN-AHEAD", "WIDESCREEN PLAYFIELD",
                                      "JUMP", "SOUND", "MUSIC", "INFINITE LIVES", "START GAME", "QUIT"};
static const char *HELP[M_COUNT] = {
    "WINDOWED OR FULLSCREEN", "SCREEN OR WINDOW SIZE", "HOW THE 4:3 PICTURE FILLS THE SCREEN",
    "SCALE4X / EAGLE ROUND EDGES AT 4X; CRT ADDS SCANLINES; SHARP = SQUARE PIXELS",
    "SMOOTH HD VERSION OF EVERY GRAPHIC; ART IN THE HD FOLDER IS USED FIRST",
    "DRAWN ON THE GRAPHICS CARD: CLEAN SCALING OR A CRT MONITOR LOOK (OPENGL)", "GAME RUNS AT 50 HZ. MATCH MONITOR IS SMOOTHEST; 50 IN FULLSCREEN USES A 50 HZ MODE",
    "INTERPOLATE DRAWS IN-BETWEEN POSITIONS (4X DETAIL); BLEND CROSS-FADES",
    "SHOWS THE GAME ONE FRAME AHEAD SO CONTROLS RESPOND SOONER", "FILLS THE SIDES OF A WIDE SCREEN (THE LEVEL ITSELF IS 320 PIXELS WIDE)",
    "UP JUMPS AS ON THE AMIGA, OR USE A JUMP BUTTON", "", "ARCADE = THE ARCADE SOUNDTRACK, FROM YOUR RBISLAND.ZIP (ASKED FOR ONCE)", "", "PRESS ENTER OR A TO PLAY", ""};

static void menu_draw(const Settings *s, int sel) {
    for (int y = 0; y < MH; y++)
        for (int x = 0; x < MW; x++) {
            uint8_t *o = mbuf + (y * MW + x) * 3;
            o[0] = (uint8_t)(8 + y / 12); o[1] = (uint8_t)(10 + y / 10); o[2] = (uint8_t)(40 + y / 5);
        }
    static const uint8_t band[7][3] = {{230,60,60},{240,150,40},{240,220,60},{80,200,80},{70,170,230},{60,90,210},{160,80,200}};
    for (int i = 0; i < 7; i++)
        for (int y = 44 + i * 2; y < 46 + i * 2; y++)
            for (int x = 60; x < MW - 60; x++) { uint8_t *o = mbuf + (y * MW + x) * 3; o[0] = band[i][0]; o[1] = band[i][1]; o[2] = band[i][2]; }
    const char *t1 = "RAINBOW ISLANDS";
    font_draw(mbuf, MW, MH, (MW - font_width(t1, 3)) / 2, 14, t1, 255, 255, 255, 3);
    const char *t2 = "NATIVE PC VERSION - SETTINGS";
    font_draw(mbuf, MW, MH, (MW - font_width(t2, 1)) / 2, 64, t2, 170, 190, 230, 1);
    int y0 = 76;
    for (int i = 0; i < M_COUNT; i++) {
        int y = y0 + i * 10 + (i >= M_START ? 4 : 0);
        int disabled = 0;
        if (i == sel) for (int yy = y - 2; yy < y + 9 && yy < MH; yy++) for (int x = 40; x < MW - 40; x++) {
            uint8_t *o = mbuf + (yy * MW + x) * 3; o[0] = 40; o[1] = 70; o[2] = 140;
        }
        uint8_t c = disabled ? 110 : 235;
        if (i >= M_START) {
            font_draw(mbuf, MW, MH, (MW - font_width(LABELS[i], 1)) / 2, y, LABELS[i], c, c, i == M_START ? 120 : c, 1);
            continue;
        }
        font_draw(mbuf, MW, MH, 56, y, LABELS[i], c, c, c, 1);
        char v[64]; menu_value(s, i, v, sizeof v);
        char shown[80]; snprintf(shown, sizeof shown, disabled ? "%s" : "< %s >", v);
        font_draw(mbuf, MW, MH, MW - 56 - font_width(shown, 1), y, shown, disabled ? 110 : 255, disabled ? 110 : 230, disabled ? 110 : 120, 1);
    }
    if (HELP[sel][0]) font_draw(mbuf, MW, MH, (MW - font_width(HELP[sel], 1)) / 2, MH - 27, HELP[sel], 150, 170, 210, 1);
    const char *keys = "UP/DOWN SELECT   LEFT/RIGHT CHANGE   ENTER START   ESC QUIT";
    font_draw(mbuf, MW, MH, (MW - font_width(keys, 1)) / 2, MH - 14, keys, 120, 140, 180, 1);
}

static void menu_change(Settings *s, int item, int dir) {
    switch (item) {
    case M_DISPLAY: s->fullscreen = !s->fullscreen; break;
    case M_RES: { int i = res_index(s) + dir; if (i < 0) i = nres - 1; if (i >= nres) i = 0; s->res_w = RES[i].w; s->res_h = RES[i].h; break; }
    case M_ASPECT: s->aspect = (s->aspect + 3 + dir) % 3; break;
    case M_FILTER: s->smooth = (s->smooth + 5 + dir) % 5; break;
    case M_FPS: s->fps = (s->fps + FPS_COUNT + dir) % FPS_COUNT; break;
    case M_MOTION: s->motion = (s->motion + 3 + dir) % 3; break;
    case M_SHADER: s->shader = (s->shader + 4 + dir) % 4; break;
    case M_RUNAHEAD: s->runahead = !s->runahead; break;
    case M_HDART: s->hdart = !s->hdart; if (s->hdart) hd_reload(); break;
    case M_WIDE: s->widescreen = (s->widescreen + 4 + dir) % 4; break;
    case M_JUMP: s->jump_button = !s->jump_button; break;
    case M_SOUND: s->sound = !s->sound; break;
    case M_MUSIC: if (!s->music) s->music = arcade_find(1); else s->music = 0; break;
    case M_LIVES: s->lives = !s->lives; break;
    }
}

/* returns 1 = start game, 0 = quit */
static int run_menu(SDL_Window *win, SDL_Renderer *ren, SDL_GameController **pad, Settings *s, const char *shot) {
    SDL_Texture *mt = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, MW, MH);
    int sel = M_START, prev[6] = {0}, result = -1, repeat = 0;
    SDL_SetWindowTitle(win, "Rainbow Islands - settings");
    while (result < 0) {
        SDL_Event ev; int move = 0, change = 0, act = 0;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) result = 0;
            else if (ev.type == SDL_CONTROLLERDEVICEADDED && !*pad) *pad = SDL_GameControllerOpen(ev.cdevice.which);
            else if (ev.type == SDL_KEYDOWN) {
                int sc = ev.key.keysym.scancode;
                if (sc == 82 || sc == 26) move = -1;
                else if (sc == 81 || sc == 22) move = 1;
                else if (sc == 80 || sc == 4) change = -1;
                else if (sc == 79 || sc == 7) change = 1;
                else if (sc == 40 || sc == 44 || sc == 88) act = 1;
                else if (sc == 41) result = 0;
            }
        }
        if (*pad) {   /* d-pad / stick with edge detection and auto-repeat */
            int ay = SDL_GameControllerGetAxis(*pad, 1), ax = SDL_GameControllerGetAxis(*pad, 0);
            int st[6] = { SDL_GameControllerGetButton(*pad, 11) || ay < -20000, SDL_GameControllerGetButton(*pad, 12) || ay > 20000,
                          SDL_GameControllerGetButton(*pad, 13) || ax < -20000, SDL_GameControllerGetButton(*pad, 14) || ax > 20000,
                          SDL_GameControllerGetButton(*pad, 0) || SDL_GameControllerGetButton(*pad, 6), SDL_GameControllerGetButton(*pad, 1) };
            int any = 0;
            for (int i = 0; i < 4; i++) if (st[i]) { any = 1; if (!prev[i] || repeat > 18) { if (i == 0) move = -1; if (i == 1) move = 1; if (i == 2) change = -1; if (i == 3) change = 1; if (repeat > 18) repeat = 12; } }
            repeat = any ? repeat + 1 : 0;
            if (st[4] && !prev[4]) act = 1;
            for (int i = 0; i < 6; i++) prev[i] = st[i];
        }
        if (move) { sel = (sel + M_COUNT + move) % M_COUNT; }
        if (change && sel < M_START) menu_change(s, sel, change);
        if (act) {
            if (sel == M_START) result = 1;
            else if (sel == M_QUIT) result = 0;
            else if (sel < M_START) menu_change(s, sel, 1);
        }
        menu_draw(s, sel);
        if (shot) {                              /* test aid: save the menu screen and start */
            FILE *f = fopen(shot, "wb");
            if (f) { fprintf(f, "P6\n%d %d\n255\n", MW, MH); fwrite(mbuf, 1, sizeof mbuf, f); fclose(f); }
            result = 1;
        }
        SDL_UpdateTexture(mt, NULL, mbuf, MW * 3);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        int ow, oh; SDL_GetRendererOutputSize(ren, &ow, &oh);
        SDL_Rect d; d.w = ow; d.h = ow * MH / MW; if (d.h > oh) { d.h = oh; d.w = oh * MW / MH; }
        d.x = (ow - d.w) / 2; d.y = (oh - d.h) / 2;
        SDL_RenderCopy(ren, mt, NULL, &d);
        SDL_RenderPresent(ren);
        SDL_Delay(16);
    }
    SDL_DestroyTexture(mt);
    settings_save(s, SETTINGS_FILE);
    return result;
}


/* ------------------------------------------------------------------ in-game menu (save / load) */
typedef struct { int up, down, left, right, ok, back, quit; } Nav;
static int nav_prev[7], nav_rep;
static Nav nav_poll(SDL_GameController **pad) {
    Nav n; memset(&n, 0, sizeof n);
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) n.quit = 1;
        else if (ev.type == SDL_CONTROLLERDEVICEADDED && !*pad) *pad = SDL_GameControllerOpen(ev.cdevice.which);
        else if (ev.type == SDL_KEYDOWN) {
            int sc = ev.key.keysym.scancode;
            if (sc == 82 || sc == 26) n.up = 1; else if (sc == 81 || sc == 22) n.down = 1;
            else if (sc == 80 || sc == 4) n.left = 1; else if (sc == 79 || sc == 7) n.right = 1;
            else if (sc == 40 || sc == 44 || sc == 88) n.ok = 1; else if (sc == 41 || sc == 42) n.back = 1;
        }
    }
    if (*pad) {
        int ay = SDL_GameControllerGetAxis(*pad, 1), ax = SDL_GameControllerGetAxis(*pad, 0);
        int st[7] = { SDL_GameControllerGetButton(*pad, 11) || ay < -20000, SDL_GameControllerGetButton(*pad, 12) || ay > 20000,
                      SDL_GameControllerGetButton(*pad, 13) || ax < -20000, SDL_GameControllerGetButton(*pad, 14) || ax > 20000,
                      SDL_GameControllerGetButton(*pad, 0), SDL_GameControllerGetButton(*pad, 1),
                      SDL_GameControllerGetButton(*pad, 4) || SDL_GameControllerGetButton(*pad, 6) };
        int any = st[0] || st[1] || st[2] || st[3];
        int rep = any && nav_rep > 18;
        if (st[0] && (!nav_prev[0] || rep)) n.up = 1;
        if (st[1] && (!nav_prev[1] || rep)) n.down = 1;
        if (st[2] && (!nav_prev[2] || rep)) n.left = 1;
        if (st[3] && (!nav_prev[3] || rep)) n.right = 1;
        if (rep) nav_rep = 12;
        nav_rep = any ? nav_rep + 1 : 0;
        if (st[4] && !nav_prev[4]) n.ok = 1;
        if ((st[5] && !nav_prev[5]) || (st[6] && !nav_prev[6])) n.back = 1;
        for (int i = 0; i < 7; i++) nav_prev[i] = st[i];
    }
    return n;
}

static void fill(int x0, int y0, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    for (int y = y0; y < y0 + h; y++) for (int x = x0; x < x0 + w; x++) {
        if (x < 0 || y < 0 || x >= MW || y >= MH) continue;
        uint8_t *o = mbuf + (y * MW + x) * 3; o[0] = r; o[1] = g; o[2] = b;
    }
}
static void text_c(int y, const char *t, uint8_t r, uint8_t g, uint8_t b) { font_draw(mbuf, MW, MH, (MW - font_width(t, 1)) / 2, y, t, r, g, b, 1); }
static void fmt_time(int frames, char *o, size_t n) {
    int s = frames / 50;
    if (s >= 3600) snprintf(o, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60); else snprintf(o, n, "%d:%02d", s / 60, s % 60);
}

enum { P_RESUME, P_SAVE, P_LOAD, P_SETTINGS, P_QUIT, P_COUNT };
static const char *PITEMS[P_COUNT] = {"RESUME", "SAVE GAME", "LOAD GAME", "QUIT TO SETTINGS", "QUIT GAME"};

static void pm_background(const uint8_t *frame) {
    for (int y = 0; y < MH; y++) for (int x = 0; x < MW; x++) {
        int sx = x * 320 / MW, sy = y * 256 / MH;
        const uint8_t *s = frame + (sy * 320 + sx) * 3; uint8_t *o = mbuf + (y * MW + x) * 3;
        o[0] = (uint8_t)(s[0] / 4); o[1] = (uint8_t)(s[1] / 4); o[2] = (uint8_t)(s[2] / 4 + 10);
    }
}

static void pm_draw(const uint8_t *frame, int mode, int sel, int slot_sel, SlotInfo *slots, const char *status) {
    pm_background(frame);
    if (mode == 0) {
        fill(150, 60, 180, 150, 16, 24, 60);
        text_c(72, "GAME MENU", 255, 255, 255);
        for (int i = 0; i < P_COUNT; i++) {
            int y = 96 + i * 18;
            if (i == sel) fill(158, y - 4, 164, 15, 40, 70, 140);
            text_c(y, PITEMS[i], 235, 235, i == P_RESUME ? 160 : 235);
        }
        if (status && status[0]) text_c(220, status, 140, 230, 140);
        text_c(MH - 14, "ENTER / A SELECT    ESC / B BACK", 120, 140, 180);
        return;
    }
    /* slot list (mode 1 = save, 2 = load, 3 = confirm overwrite) */
    fill(14, 14, MW - 28, MH - 28, 16, 24, 60);
    text_c(22, mode == 2 ? "LOAD GAME" : "SAVE GAME", 255, 255, 255);
    for (int i = 0; i < SLOT_COUNT; i++) {
        int y = 44 + i * 17;
        if (i == slot_sel) fill(22, y - 4, 262, 15, 40, 70, 140);
        char line[64], when[32] = "", pt[16] = "";
        if (slots[i].used) {
            struct tm *tm = localtime(&slots[i].when);
            if (tm) strftime(when, sizeof when, "%d %b %H:%M", tm);
            fmt_time(slots[i].frame, pt, sizeof pt);
            snprintf(line, sizeof line, "%2d  %s  %s", i + 1, when, pt);
        } else snprintf(line, sizeof line, "%2d  - EMPTY -", i + 1);
        uint8_t c = (mode == 2 && !slots[i].used) ? 110 : 235;
        font_draw(mbuf, MW, MH, 30, y, line, c, c, c, 1);
    }
    SlotInfo *si = &slots[slot_sel];
    fill(296, 44, 164, 132, 8, 10, 24);
    if (si->used) {
        for (int y = 0; y < SLOT_TH; y++) memcpy(mbuf + ((46 + y) * MW + 298) * 3, si->thumb + y * SLOT_TW * 3, SLOT_TW * 3);
        char d[48];
        if (si->island >= 0) { snprintf(d, sizeof d, "ISLAND %d", si->island + 1); font_draw(mbuf, MW, MH, 298, 184, d, 235, 235, 160, 1); }
        char pt[16]; fmt_time(si->frame, pt, sizeof pt); snprintf(d, sizeof d, "PLAY TIME %s", pt);
        font_draw(mbuf, MW, MH, 298, 198, d, 200, 210, 235, 1);
    } else font_draw(mbuf, MW, MH, 340, 106, "EMPTY", 110, 110, 110, 1);
    if (mode == 3) {
        fill(110, 104, 260, 52, 70, 20, 30);
        char q[48]; snprintf(q, sizeof q, "OVERWRITE SLOT %d ?", slot_sel + 1);
        text_c(116, q, 255, 255, 255);
        text_c(136, "ENTER / A YES    ESC / B NO", 255, 220, 160);
    } else text_c(MH - 24, mode == 2 ? "ENTER / A LOAD    ESC / B BACK" : "ENTER / A SAVE    ESC / B BACK", 120, 140, 180);
}

static void present_mbuf(SDL_Renderer *ren, SDL_Texture *mt) {
    SDL_UpdateTexture(mt, NULL, mbuf, MW * 3);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    int ow, oh; SDL_GetRendererOutputSize(ren, &ow, &oh);
    SDL_Rect d; d.w = ow; d.h = ow * MH / MW; if (d.h > oh) { d.h = oh; d.w = oh * MW / MH; }
    d.x = (ow - d.w) / 2; d.y = (oh - d.h) / 2;
    SDL_RenderCopy(ren, mt, NULL, &d);
    SDL_RenderPresent(ren);
}

/* returns 0 = resume, 1 = quit to settings, 2 = quit program. Save/load happen inside. */
static int pause_menu(SDL_Renderer *ren, SDL_GameController **pad, const uint8_t *frame, const char *shot) {
    SDL_Texture *mt = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, MW, MH);
    SlotInfo *slots = calloc(SLOT_COUNT, sizeof(SlotInfo));
    int mode = 0, sel = 0, slot_sel = 0, result = -1; char status[64] = "";
    if (shot && getenv("RI_PM_MODE")) {                  /* test aid: open directly on a sub-screen */
        mode = atoi(getenv("RI_PM_MODE")); slot_sel = getenv("RI_PM_SLOT") ? atoi(getenv("RI_PM_SLOT")) : 0;
        for (int i = 0; i < SLOT_COUNT; i++) slot_read_info(i, &slots[i]);
    }
    memset(nav_prev, 1, sizeof nav_prev);                /* ignore the button that opened the menu */
    while (result < 0) {
        Nav n = nav_poll(pad);
        if (n.quit) result = 2;
        if (mode == 0) {
            if (n.up) sel = (sel + P_COUNT - 1) % P_COUNT;
            if (n.down) sel = (sel + 1) % P_COUNT;
            if (n.back) result = 0;
            if (n.ok) {
                if (sel == P_RESUME) result = 0;
                else if (sel == P_SETTINGS) result = 1;
                else if (sel == P_QUIT) result = 2;
                else { mode = sel == P_SAVE ? 1 : 2; for (int i = 0; i < SLOT_COUNT; i++) slot_read_info(i, &slots[i]); status[0] = 0; }
            }
        } else if (mode == 3) {
            if (n.back) mode = 1;
            if (n.ok) {
                snprintf(status, sizeof status, slot_save(slot_sel, frame) ? "SAVED TO SLOT %d" : "COULD NOT SAVE TO SLOT %d", slot_sel + 1);
                mode = 0;
            }
        } else {
            if (n.up) slot_sel = (slot_sel + SLOT_COUNT - 1) % SLOT_COUNT;
            if (n.down) slot_sel = (slot_sel + 1) % SLOT_COUNT;
            if (n.back) mode = 0;
            if (n.ok) {
                if (mode == 1) {
                    if (slots[slot_sel].used) mode = 3;
                    else { snprintf(status, sizeof status, slot_save(slot_sel, frame) ? "SAVED TO SLOT %d" : "COULD NOT SAVE TO SLOT %d", slot_sel + 1); mode = 0; }
                } else if (slots[slot_sel].used) {
                    if (slot_load(slot_sel)) result = 0;
                    else { snprintf(status, sizeof status, "SLOT %d COULD NOT BE LOADED", slot_sel + 1); mode = 0; }
                }
            }
        }
        if (result < 0) {
            pm_draw(frame, mode, sel, slot_sel, slots, status);
            if (shot) {
                FILE *f = fopen(shot, "wb");
                if (f) { fprintf(f, "P6\n%d %d\n255\n", MW, MH); fwrite(mbuf, 1, sizeof mbuf, f); fclose(f); }
                result = 0;
            }
            present_mbuf(ren, mt);
            SDL_Delay(16);
        }
    }
    free(slots);
    SDL_DestroyTexture(mt);
    return result;
}


/* ------------------------------------------------------------------ first-run installer screen */
static void wrap_lines(const char *msg, int y, uint8_t r, uint8_t g, uint8_t b) {
    char line[80]; const char *p = msg;
    while (*p) {
        int n = (int)strlen(p); if (n > 72) { n = 72; while (n > 0 && p[n] != ' ') n--; if (!n) n = 72; }
        memcpy(line, p, (size_t)n); line[n] = 0;
        font_draw(mbuf, MW, MH, (MW - font_width(line, 1)) / 2, y, line, r, g, b, 1);
        y += 11; p += n; while (*p == ' ') p++;
    }
}
static void install_draw(const char *status, int kind /* 0 info, 1 error, 2 busy, 3 done */) {
    for (int y = 0; y < MH; y++) for (int x = 0; x < MW; x++) {
        uint8_t *o = mbuf + (y * MW + x) * 3; o[0] = (uint8_t)(8 + y / 12); o[1] = (uint8_t)(10 + y / 10); o[2] = (uint8_t)(40 + y / 5);
    }
    static const uint8_t band[7][3] = {{230,60,60},{240,150,40},{240,220,60},{80,200,80},{70,170,230},{60,90,210},{160,80,200}};
    for (int i = 0; i < 7; i++) for (int y = 44 + i * 2; y < 46 + i * 2; y++) for (int x = 60; x < MW - 60; x++) {
        uint8_t *o = mbuf + (y * MW + x) * 3; o[0] = band[i][0]; o[1] = band[i][1]; o[2] = band[i][2];
    }
    const char *t1 = "RAINBOW ISLANDS";
    font_draw(mbuf, MW, MH, (MW - font_width(t1, 3)) / 2, 14, t1, 255, 255, 255, 3);
    const char *t2 = "FIRST-TIME SETUP";
    font_draw(mbuf, MW, MH, (MW - font_width(t2, 1)) / 2, 64, t2, 170, 190, 230, 1);
    wrap_lines("THIS PROGRAM CONTAINS NO GAME DATA. IT INSTALLS THE GAME FROM YOUR OWN WHDLOAD ARCHIVE:", 92, 220, 225, 240);
    wrap_lines("RAINBOWISLANDS_V1.4.1_0012.LHA", 120, 255, 230, 120);
#ifdef _WIN32
    wrap_lines("PRESS ENTER OR A TO CHOOSE THE FILE, OR DRAG IT ONTO THIS WINDOW", 146, 220, 225, 240);
#else
    wrap_lines("DRAG THE FILE ONTO THIS WINDOW, OR START THE GAME WITH ITS PATH", 146, 220, 225, 240);
#endif
    if (status && status[0]) {
        uint8_t r = kind == 1 ? 255 : kind == 3 ? 140 : 200, g = kind == 1 ? 120 : kind == 3 ? 235 : 210, b = kind == 1 ? 120 : kind == 3 ? 140 : 240;
        fill(30, 176, MW - 60, 40, 16, 24, 60);
        wrap_lines(status, 184, r, g, b);
    }
    const char *keys = "ESC QUIT";
    font_draw(mbuf, MW, MH, (MW - font_width(keys, 1)) / 2, MH - 14, keys, 120, 140, 180, 1);
}
static void upcase(char *s) { for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s = (char)(*s - 32); }

/* returns 1 when the game is installed, 0 if the user quit */
static int run_installer(SDL_Window *win, SDL_Renderer *ren, SDL_GameController **pad, const char *initial, const char *shot) {
    SDL_Texture *mt = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, MW, MH);
    SDL_SetWindowTitle(win, "Rainbow Islands - setup");
    char status[300] = "", src[1100] = ""; int kind = 0, result = -1;
    if (initial) snprintf(src, sizeof src, "%s", initial);
    memset(nav_prev, 1, sizeof nav_prev);
    while (result < 0) {
        if (!src[0]) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) result = 0;
                else if (ev.type == SDL_DROPFILE) { snprintf(src, sizeof src, "%s", ev.drop.file); SDL_free(ev.drop.file); }
                else if (ev.type == SDL_CONTROLLERDEVICEADDED && !*pad) *pad = SDL_GameControllerOpen(ev.cdevice.which);
                else if (ev.type == SDL_KEYDOWN) {
                    int sc = ev.key.keysym.scancode;
                    if (sc == 41) result = 0;
                    else if (sc == 40 || sc == 44 || sc == 88) { if (!ri_pick_lha(src, sizeof src)) src[0] = 0; }
                }
            }
            if (*pad) {
                int a = SDL_GameControllerGetButton(*pad, 0);
                if (a && !nav_prev[4] && !ri_pick_lha(src, sizeof src)) src[0] = 0;
                nav_prev[4] = a;
            }
        }
        if (src[0] && result < 0) {
            install_draw("INSTALLING...", 2); present_mbuf(ren, mt);
            char err[256] = "";
            if (ri_install(src, err, sizeof err)) {
                snprintf(status, sizeof status, "INSTALLED - STARTING THE GAME"); kind = 3;
                install_draw(status, kind); present_mbuf(ren, mt);
                if (!shot) SDL_Delay(900);
                result = 1;
            } else { snprintf(status, sizeof status, "COULD NOT INSTALL: %s", err); upcase(status); kind = 1; }
            src[0] = 0;
        }
        if (result < 0) {
            install_draw(status, kind);
            if (shot) {
                FILE *f = fopen(shot, "wb");
                if (f) { fprintf(f, "P6\n%d %d\n255\n", MW, MH); fwrite(mbuf, 1, sizeof mbuf, f); fclose(f); }
                result = 0;
            }
            present_mbuf(ren, mt);
            SDL_Delay(16);
        }
    }
    SDL_DestroyTexture(mt);
    return result;
}

/* ------------------------------------------------------------------ main */
int main(int argc, char **argv) {
    const char *shot = NULL, *install_src = NULL, *install_shot = NULL;
    int max_frames = 0, no_menu = 0, reinstall = 0;
    int o_lives = 0, o_jump = 0, o_nosound = 0, o_full = 0; const char *hd_dump_dir = NULL;
    if (getenv("RI_DRC_MAX")) DRC_MAX = atof(getenv("RI_DRC_MAX"));
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--lives")) o_lives = 1;
        else if (!strcmp(argv[i], "--jump-button")) o_jump = 1;
        else if (!strcmp(argv[i], "--no-sound")) o_nosound = 1;
        else if (!strcmp(argv[i], "--fullscreen")) o_full = 1;
        else if (!strcmp(argv[i], "--no-menu")) no_menu = 1;
        else if (!strcmp(argv[i], "--reinstall")) reinstall = 1;
        else if (!strcmp(argv[i], "--hd-dump") && i + 1 < argc) hd_dump_dir = argv[++i];   /* save originals for HD artists */
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--menu-screenshot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--install-screenshot") && i + 1 < argc) install_shot = argv[++i];
        else if (!strcmp(argv[i], "--game-menu-screenshot") && i + 1 < argc) {
            pm_shot = argv[++i];
            for (int y = 0; y < 256; y++) for (int x = 0; x < 320; x++) {      /* neutral synthetic background */
                uint8_t *o = test_bg + (y * 320 + x) * 3; o[0] = (uint8_t)(x * 255 / 320); o[1] = (uint8_t)(y * 255 / 256); o[2] = 160;
            }
        }
        else if (argv[i][0] != '-' && strlen(argv[i]) > 4 && (!strcmp(argv[i] + strlen(argv[i]) - 4, ".zip") || !strcmp(argv[i] + strlen(argv[i]) - 4, ".ZIP")))
            snprintf(arcade_zip_arg, sizeof arcade_zip_arg, "%s", argv[i]);   /* the arcade ROM set dropped on the exe */
        else if (argv[i][0] != '-') install_src = argv[i];     /* a .lha dropped on the exe, or given as an argument */
    }
#ifndef _WIN32
    SDL_SetMainReady();
#endif
    /* 4K and other scaled displays: use real pixels, not Windows' scaled coordinates (otherwise a
       3840x2160 setting is drawn at a lower resolution and stretched by Windows) */
    SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS", "permonitorv2");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1;
    }
    /* install folder: portable (a data folder next to the exe), developer (./data), or the user's profile */
    {
        char probe[1100]; char *bp = SDL_GetBasePath();
        if (bp) { snprintf(probe, sizeof probe, "%sdata/game_1000.bin", bp); }
        if (bp && ri_exists(probe)) snprintf(RI_BASE, sizeof RI_BASE, "%s", bp);
        else if (ri_exists("data/game_1000.bin")) RI_BASE[0] = 0;
        else { char *pp = SDL_GetPrefPath("RainbowIslandsNative", "RainbowIslands"); if (pp) { snprintf(RI_BASE, sizeof RI_BASE, "%s", pp); SDL_free(pp); } }
        if (bp) SDL_free(bp);
    }
    ri_path(SETTINGS_FILE, sizeof SETTINGS_FILE, "ri_settings.txt");
    Settings S; settings_default(&S); settings_load(&S, SETTINGS_FILE);
    if (hd_dump_dir && !hd_dump_open(hd_dump_dir)) fprintf(stderr, "HD dump: cannot write to %s\n", hd_dump_dir);
    if (o_lives) S.lives = 1;
    if (arcade_zip_arg[0] && arcade_find(0)) { S.music = 1; settings_save(&S, SETTINGS_FILE); }   /* rbisland.zip dropped on the exe: arcade music on */
    if (o_jump) S.jump_button = 1;
    if (o_nosound) S.sound = 0;
    if (o_full) S.fullscreen = 1;

    ri_timer_precise(1);           /* 1 ms sleeps on Windows (default is ~15.6 ms) */
    SDL_SetHint("SDL_TIMER_RESOLUTION", "1");
    build_res_list();
    SDL_Window *win = SDL_CreateWindow("Rainbow Islands", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 960, 768, SDL_WINDOW_RESIZABLE | 0x2000 /* SDL_WINDOW_ALLOW_HIGHDPI */);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
    SDL_GameController *pad = NULL;
    for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_IsGameController(i)) { pad = SDL_GameControllerOpen(i); break; }

    if (install_shot) { run_installer(win, ren, &pad, NULL, install_shot); SDL_Quit(); return 0; }
    if (reinstall || !ri_installed() || (install_src && !ri_installed())) {
        if (!run_installer(win, ren, &pad, install_src, NULL)) { SDL_Quit(); return 0; }
    }
    char gpath[1100], dpath[1100];
    ri_path(gpath, sizeof gpath, "data/game_1000.bin"); ri_path(dpath, sizeof dpath, "data/Disk.1");
    size_t il, dl;
    uint8_t *img = load(gpath, &il), *disk = load(dpath, &dl);
    if (!img || !disk) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Rainbow Islands", "The installed game files could not be read. Start the game with --reinstall.", win);
        SDL_Quit(); return 1;
    }

    int running = 1;
    while (running) {
        if (!no_menu && !run_menu(win, ren, &pad, &S, shot)) break;
        no_menu = 0;

        if (!secrets_path[0]) { ri_path(secrets_path, sizeof secrets_path, "ri_secrets.txt"); secrets_init(secrets_path); }
        /* ---- apply settings ---- */
        apply_window(win, &S);
        static int gpu_ok = 0; static char gpu_err[512];
        if (S.shader) {                                   /* shaders need SDL's OpenGL renderer */
            SDL_RendererInfo ri; SDL_GetRendererInfo(ren, &ri);
            if (strcmp(ri.name, "opengl")) {
                SDL_DestroyRenderer(ren);
                SDL_SetHint("SDL_RENDER_DRIVER", "opengl");
                ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
                if (!ren) { SDL_SetHint("SDL_RENDER_DRIVER", ""); ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED); }
                if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
                if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
            }
            gpu_ok = gpu_init(ren, gpu_err, sizeof gpu_err);
        }
        SDL_SetHint("SDL_RENDER_SCALE_QUALITY", S.smooth ? "1" : "0");
        int interp = S.motion == 2 || S.smooth >= 2 || S.hdart || hd_dumping();   /* the 4x renderer: interpolation, upscaling, scanlines, HD art */
        if (S.hdart && hd_count < 0) hd_reload();
        HD_PACK = S.hdart && hd_count > 0; HD_AUTO = S.hdart;
        int moving = S.motion == 2;
        SM_HD = S.smooth == 2 ? 1 : S.smooth == 3 ? 2 : 0;
        int scanlines = S.smooth == 4;
        SDL_Texture *side_tex = NULL; int side_w = 0;
        SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING,
                                             interp ? 320 * HS : 320, interp ? 256 * HS : 256);
        int jump_button = S.jump_button, fullscreen = S.fullscreen;
        SDL_SetWindowTitle(win, jump_button ? "Rainbow Islands  [jump: button]" : "Rainbow Islands  [jump: up]");
        OPT_LIVES = S.lives;
        memset(&AM, 0, sizeof AM);
        AM.opt_blit = 1; AM.opt_display = 1; AM.on_frame = on_frame; AM.on_input = on_input;
        AM.smooth_capture = interp;
        adev = 0;
        if (S.sound) {
            SDL_AudioSpec want, have; memset(&want, 0, sizeof want);
            want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
            adev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
            if (adev && have.freq == 44100 && have.channels == 2 && have.format == AUDIO_S16SYS) {
                AM.opt_audio = 1; AM.audio_hz = 44100; AM.audio_n = 882; AM.on_audio = on_audio;
                static int16_t silence[AUDIO_TARGET * 2];
                SDL_QueueAudio(adev, silence, sizeof silence);         /* start at the target level */
                SDL_PauseAudioDevice(adev, 0);
                underruns = 0;
            } else {
                if (adev) SDL_CloseAudioDevice(adev);
                adev = 0; fprintf(stderr, "sound unavailable (%s) - continuing without it\n", SDL_GetError());
            }
        }
        amiga_init(img, il, disk, dl);       /* fresh machine each time the game is started */
        if (S.music && !arcade_find(0)) S.music = 0;
        music_install(); music_set_arcade(S.music);

        /* ---- presentation rate: the game always ticks at 50 Hz; the screen refreshes at 'hz' ---- */
        SDL_DisplayMode cur; int mon_hz = 60;
        if (SDL_GetCurrentDisplayMode(0, &cur) == 0 && cur.refresh_rate > 0) mon_hz = cur.refresh_rate;
        int hz = FPS_CHOICES[S.fps] ? FPS_CHOICES[S.fps] : mon_hz;
        int vsync = hz >= mon_hz - 1 && hz <= mon_hz + 1;            /* let the display pace us when rates match */
        SDL_RenderSetVSync(ren, vsync);
        int blend = S.motion == 1 && hz != 50 && !interp;
        uint64_t freq = SDL_GetPerformanceFrequency(), t_last = SDL_GetPerformanceCounter(), t_present = t_last;
        const uint64_t game_ticks = freq / 50, present_ticks = freq / (uint64_t)hz;
        uint64_t acc = 0;
        int frames_run = 0, presents = 0; uint64_t stat_t0 = t_last, vs_t0 = t_last;
        uint64_t emu_sum = 0, emu_max = 0, drw_sum = 0, drw_max = 0, late = 0;
        {
            char p[1100]; ri_path(p, sizeof p, "ri_log.txt");
            if (!diag_log) diag_log = ri_fopen(p, "w");
            if (diag_log) {
                SDL_version v; SDL_GetVersion(&v);
                SDL_RendererInfo ri; const char *rn = SDL_GetRendererInfo(ren, &ri) == 0 ? ri.name : "?";
                int ww, wh; SDL_GetRendererOutputSize(ren, &ww, &wh);
                fprintf(diag_log, "SDL %d.%d.%d  video %s  audio %s  renderer %s  output %dx%d  monitor %d Hz  target %d Hz  vsync %d  fullscreen %d  sound %s\n",
                        v.major, v.minor, v.patch, SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?",
                        SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "none", rn, ww, wh, mon_hz, hz, vsync, S.fullscreen, adev ? "on" : "off");
                secrets_save(secrets_path);
                if (S.shader) fprintf(diag_log, "GPU shader: %s\n", gpu_ok ? "on" : gpu_err);
                if (S.hdart) fprintf(diag_log, "HD art: on (automatic), %d own pictures in the hd folder\n", hd_count);
                if (hd_dumping()) fprintf(diag_log, "HD dump: saving originals\n");
                fflush(diag_log);
            }
        }
        int playing = 1, paused = 0, pad_start_prev = 0, pad_back_prev = 0, open_menu = 0;
        while (playing) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) { playing = 0; running = 0; }
                else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
                    int sc = ev.key.keysym.scancode, down = ev.type == SDL_KEYDOWN;
                    if (down && sc == 41) { open_menu = 1; continue; }                   /* Esc: game menu */
                    if (down && !ev.key.repeat && (sc == 68 || (sc == 40 && (ev.key.keysym.mod & 0x0300)))) {
                        fullscreen = !fullscreen; SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); continue;
                    }
                    if (down && !ev.key.repeat && sc == 19) { paused = !paused; continue; }
                    if (down && !ev.key.repeat && sc == 74) { diag_on = !diag_on; continue; }           /* Home: diagnostics */
                    if (down && !ev.key.repeat && sc == 59) { secrets_on = !secrets_on; continue; }     /* F2: secrets tracker */
                    if (down && !ev.key.repeat && sc == 69) {
                        jump_button = !jump_button; S.jump_button = jump_button; settings_save(&S, SETTINGS_FILE);
                        SDL_SetWindowTitle(win, jump_button ? "Rainbow Islands  [jump: button]" : "Rainbow Islands  [jump: up]");
                        continue;
                    }
                    if (sc == 27 && jump_button) continue;
                    if (ev.key.repeat) continue;
                    if (sc >= 79 && sc <= 82) continue;
                    int k = amiga_key(sc);
                    if (k >= 0 && AM.kb_n < 4096) AM.kbq[AM.kb_n++] = down ? k : (k | 0x80);
                } else if (ev.type == SDL_CONTROLLERDEVICEADDED && !pad) {
                    pad = SDL_GameControllerOpen(ev.cdevice.which);
                }
            }
            const uint8_t *ks = SDL_GetKeyboardState(NULL);
            int up = ks[82] || ks[26], down = ks[81] || ks[22], left = ks[80] || ks[4], right = ks[79] || ks[7];
            int fire = ks[44] || ks[224] || ks[228] || ks[29], jump = ks[27];
            if (pad) {
                int ax = SDL_GameControllerGetAxis(pad, 0), ay = SDL_GameControllerGetAxis(pad, 1);
                up |= SDL_GameControllerGetButton(pad, 11) || ay < -16000;
                down |= SDL_GameControllerGetButton(pad, 12) || ay > 16000;
                left |= SDL_GameControllerGetButton(pad, 13) || ax < -16000;
                right |= SDL_GameControllerGetButton(pad, 14) || ax > 16000;
                fire |= SDL_GameControllerGetButton(pad, 0);
                if (jump_button) jump |= SDL_GameControllerGetButton(pad, 1);
                else fire |= SDL_GameControllerGetButton(pad, 1);
                int bk = SDL_GameControllerGetButton(pad, 4) || SDL_GameControllerGetButton(pad, 5);
                if (bk && !pad_back_prev) open_menu = 1;
                pad_back_prev = bk;
                int st = SDL_GameControllerGetButton(pad, 6);
                if (st && !pad_start_prev && AM.kb_n < 4094) { AM.kbq[AM.kb_n++] = 0x50; AM.kbq[AM.kb_n++] = 0xd0; }
                pad_start_prev = st;
            }
            if (open_menu || pm_shot) {
                open_menu = 0;
                if (adev) { SDL_PauseAudioDevice(adev, 1); SDL_ClearQueuedAudio(adev); }
                int r = pause_menu(ren, &pad, pm_shot ? test_bg : rgb, pm_shot);
                if (pm_shot) { pm_shot = NULL; }
                if (r == 1) { playing = 0; continue; }
                if (r == 2) { playing = 0; running = 0; continue; }
                if (adev) { static int16_t sil[AUDIO_TARGET * 2]; SDL_QueueAudio(adev, sil, sizeof sil); SDL_PauseAudioDevice(adev, 0); }
                t_last = t_present = SDL_GetPerformanceCounter(); acc = 0;
                continue;
            }
            if (jump_button) up = jump;
            int j = 0;
            if (right) j |= 0x0002;
            if (left)  j |= 0x0200;
            if (up ^ left) j |= 0x0100;
            if (down ^ right) j |= 0x0001;
            AM.joy1 = j; AM.fire = fire;

            /* ---- advance the game: audio-clocked when sound is on, fixed-step timer otherwise ---- */
            double t = 1.0;
            uint64_t now = SDL_GetPerformanceCounter();
            if (!paused) {
                int ran = 0;
                acc += now - t_last;
                if (acc > game_ticks * 5) acc = game_ticks * 5;         /* after a stall, don't fast-forward */
                if (acc >= game_ticks * 2) late++;                       /* we are behind by a whole frame or more */
                while (acc >= game_ticks) {
                    memcpy(rgb_prev, rgb, sizeof rgb); AM.max_frames = AM.frame + 1;
                    uint64_t e0 = SDL_GetPerformanceCounter(); cpu_run(); uint64_t e1 = SDL_GetPerformanceCounter() - e0;
                    emu_sum += e1; if (e1 > emu_max) emu_max = e1;
                    acc -= game_ticks; ran++;
                }
                if (ran) secrets_update(rgb, amiga_island());
                if (ran && S.runahead) {                              /* picture one frame ahead */
                    uint64_t e0 = SDL_GetPerformanceCounter(); amiga_run_ahead(); emu_sum += SDL_GetPerformanceCounter() - e0;
                }
                t = (double)acc / game_ticks;
                frames_run += ran;
                if (max_frames && AM.frame >= max_frames) { playing = 0; running = 0; }
            }
            t_last = now;
            if (t < 0) t = 0; if (t > 1) t = 1;

            /* ---- compose and present ---- */
            uint64_t d0 = SDL_GetPerformanceCounter();
            const uint8_t *show = rgb;
            if (blend && !paused) {
                int w = (int)(t * 256);
                for (int i = 0; i < (int)sizeof rgb; i++) rgb_out[i] = (uint8_t)((rgb_prev[i] * (256 - w) + rgb[i] * w) >> 8);
                show = rgb_out;
            }
            int show_w = 320, show_h = 256;
            if (interp) {                                          /* in-between picture at 4x detail */
                if (S.runahead) smooth_use(1);
                SM_PACK_FRAME = AM.frame; HD_DUMP_ISLAND = amiga_island();
                smooth_render_hires(paused || !moving ? -1.0 : (double)AM.frame + (S.runahead ? 1 : 0) + t, HS, rgb, rgb_hi);
                smooth_use(0);
                if (diag_on) {
                    for (int y = 2 * HS; y < (2 + 8 * 9 + 4) * HS; y++) for (int x = 2 * HS; x < 318 * HS; x++) { uint8_t *o = rgb_hi + ((size_t)y * 320 * HS + x) * 3; o[0] /= 4; o[1] /= 4; o[2] /= 4; }
                    for (int i = 0; i < 8; i++) font_draw(rgb_hi, 320 * HS, 256 * HS, 6 * HS, (5 + i * 9) * HS, diag_text[i], 255, 255, 160, HS);
                }
                if (scanlines)                                     /* CRT look: darker gap between lines */
                    for (int y = 0; y < 256 * HS; y++) {
                        int k = y % HS, f = k == HS - 1 ? 128 : k == HS - 2 ? 205 : 256;
                        if (f == 256) continue;
                        uint8_t *o = rgb_hi + (size_t)y * 320 * HS * 3;
                        for (int i = 0; i < 320 * HS * 3; i++) o[i] = (uint8_t)(o[i] * f >> 8);
                    }
                if (secrets_on) secrets_draw(rgb_hi, 320 * HS, 256 * HS, HS);
                show = rgb_hi; show_w = 320 * HS; show_h = 256 * HS;
            } else if (diag_on) {                                  /* overlay: dark box + figures */
                memcpy(rgb_diag, show, sizeof rgb_diag);
                for (int y = 2; y < 2 + 8 * 9 + 4; y++) for (int x = 2; x < 318; x++) { uint8_t *o = rgb_diag + (y * 320 + x) * 3; o[0] /= 4; o[1] /= 4; o[2] /= 4; }
                for (int i = 0; i < 8; i++) font_draw(rgb_diag, 320, 256, 6, 5 + i * 9, diag_text[i], 255, 255, 160, 1);
                show = rgb_diag;
            }
            if (secrets_on && !interp) {
                if (show != rgb_diag) { memcpy(rgb_diag, show, sizeof rgb_diag); show = rgb_diag; }
                secrets_draw(rgb_diag, 320, 256, 1);
            }
            (void)show_h;
            SDL_UpdateTexture(tex, NULL, show, show_w * 3);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            SDL_Rect dst = game_rect(ren, S.aspect);
            if (S.widescreen && dst.x > 0) {                       /* fill the sides */
                int sw = (dst.x * 320 + dst.w - 1) / dst.w + 1;    /* side width in original pixels */
                if (sw > 320) sw = 320;
                if (!side_tex || side_w != sw) {
                    if (side_tex) SDL_DestroyTexture(side_tex);
                    SDL_SetHint("SDL_RENDER_SCALE_QUALITY", "1");
                    side_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, sw * 2, 256 * 2);
                    SDL_SetHint("SDL_RENDER_SCALE_QUALITY", S.smooth == 1 ? "1" : "0");
                    side_w = sw;
                }
                static uint8_t side_rgb[2 * 320 * 2 * 256 * 3];
                sides_render(S.widescreen, rgb, sw, side_rgb, (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency());
                SDL_UpdateTexture(side_tex, NULL, side_rgb, sw * 2 * 3);
                SDL_Rect sl = {0, 0, sw, 256}, sr = {sw, 0, sw, 256};
                /* each side texture half is sw x 256 at 2x: left half holds the left side, right half the right */
                sl.x = 0; sl.y = 0; sl.w = sw; sl.h = 512; sr.x = sw; sr.y = 0; sr.w = sw; sr.h = 512;
                int pxw = dst.w * sw / 320;
                SDL_Rect dl = {dst.x - pxw, dst.y, pxw, dst.h}, dr = {dst.x + dst.w, dst.y, pxw, dst.h};
                SDL_RenderCopy(ren, side_tex, &sl, &dl);
                SDL_RenderCopy(ren, side_tex, &sr, &dr);
            }
            if (!(S.shader && gpu_ok && gpu_draw(ren, tex, show_w, show_h, dst, S.shader)))
                present_sharp(ren, tex, show_w, show_h, dst, S.smooth == 1);
            uint64_t d1 = SDL_GetPerformanceCounter();
            SDL_RenderPresent(ren);                                  /* (may wait for vsync - not counted as drawing) */
            presents++;
            drw_sum += d1 - d0; if (d1 - d0 > drw_max) drw_max = d1 - d0;
            if (vsync && presents == 30) {                         /* vsync not honoured? fall back to the timer */
                uint64_t n3 = SDL_GetPerformanceCounter();
                if (n3 - vs_t0 < present_ticks * 30 * 7 / 10) { vsync = 0; SDL_RenderSetVSync(ren, 0); t_present = n3; }
            }

            /* ---- pace presentation (vsync does it when rates match) ---- */
            if (!vsync) {
                t_present += present_ticks;
                uint64_t n2 = SDL_GetPerformanceCounter();
                if (n2 + freq / 4 < t_present || n2 > t_present + freq / 5) t_present = n2;   /* resync after stalls */
                while ((n2 = SDL_GetPerformanceCounter()) < t_present) {
                    uint64_t left_us = (t_present - n2) * 1000000 / freq;
                    if (left_us > 2500) SDL_Delay((uint32_t)((left_us - 1500) / 1000));   /* sleep, then spin the rest */
                }
            }
            if (now - stat_t0 >= freq) {                               /* once a second: figures for overlay + log */
                double us = 1e6 / (double)freq;
                double emu_avg = frames_run ? emu_sum * us / frames_run : 0, drw_avg = presents ? drw_sum * us / presents : 0;
                uint32_t q = adev ? SDL_GetQueuedAudioSize(adev) / 4 : 0;
                snprintf(diag_text[0], 64, "GAME %d FPS  SCREEN %d FPS", frames_run, presents);
                snprintf(diag_text[1], 64, "EMULATE %.2f MS AVG  %.2f MAX", emu_avg / 1000, emu_max * us / 1000);
                snprintf(diag_text[2], 64, "DRAW %.2f MS AVG  %.2f MAX", drw_avg / 1000, drw_max * us / 1000);
                snprintf(diag_text[3], 64, "LATE %d  (FRAME BUDGET 20 MS)", (int)late);
                snprintf(diag_text[4], 64, "AUDIO %u MS QUEUED  DROPOUTS %d", q * 1000 / 44100, underruns);
                snprintf(diag_text[5], 64, "MONITOR %d HZ  TARGET %d  VSYNC %s", mon_hz, hz, vsync ? "ON" : "OFF");
                snprintf(diag_text[6], 64, "%s", S.fullscreen ? "FULLSCREEN" : "WINDOW");
                snprintf(diag_text[7], 64, "HOME HIDES THIS");
                if (diag_log && diag_lines < 900) {
                    fprintf(diag_log, "t=%3ds game %d fps, screen %d fps, emulate avg %.2f max %.2f ms, draw avg %.2f max %.2f ms, late %d, audio %u ms, dropouts %d\n",
                            diag_lines, frames_run, presents, emu_avg / 1000, emu_max * us / 1000, drw_avg / 1000, drw_max * us / 1000,
                            (int)late, q * 1000 / 44100, underruns);
                    fflush(diag_log); diag_lines++; secrets_save(secrets_path);
                }
                if (getenv("RI_FPS_STATS")) fprintf(stderr, "%s | %s | %s | %s | %s\n", diag_text[0], diag_text[1], diag_text[2], diag_text[3], diag_text[4]);
                presents = frames_run = 0; emu_sum = emu_max = drw_sum = drw_max = late = 0; stat_t0 = now;
            }
        }
        if (adev) { SDL_CloseAudioDevice(adev); adev = 0; }
        SDL_DestroyTexture(tex);
        secrets_save(secrets_path);
        if (S.fullscreen != fullscreen) { S.fullscreen = fullscreen; settings_save(&S, SETTINGS_FILE); }
        SDL_SetWindowFullscreen(win, 0);
        if (shot) break;
    }
    ri_timer_precise(0);
    hd_dump_close();
    SDL_Quit();
    return 0;
}
