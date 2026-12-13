#ifndef RI_MENU_H
#define RI_MENU_H
#include <stdint.h>

typedef struct {
    int fullscreen;      /* 0 window, 1 fullscreen */
    int res_w, res_h;    /* 0,0 = desktop size (fullscreen) / default window size */
    int aspect;          /* 0 original 4:3, 1 stretch to fill, 2 integer scale (sharp, square pixels) */
    int smooth;          /* 0 sharp, 1 smooth (linear), 2 Scale4x, 3 Eagle, 4 CRT scanlines */
    int jump_button;     /* 0 up = jump (Amiga), 1 jump button */
    int sound;           /* 1 on */
    int lives;           /* 1 infinite lives */
    int widescreen;      /* side fill on wide screens: 0 off, 1 decorative border, 2 extended scenery, 3 blurred mirror */
    int fps;             /* index into FPS_CHOICES: 0 = 50 Hz original ... last = match monitor */
    int motion;          /* 0 = off, 1 = frame blend, 2 = interpolate (in-between positions at 4x detail) */
    int runahead;        /* 1 = show the game one frame ahead (less input lag) */
    int shader;          /* GPU shader: 0 off, 1 sharp bilinear, 2 CRT, 3 CRT curved */
    int music;           /* 0 Amiga music, 1 arcade music (from the arcade ROM set rbisland.zip) */
    int hdart;           /* 1 = draw replacement art from the 'hd' folder where there is some (hdpack.h) */
} Settings;

#define FPS_COUNT 7
extern const int FPS_CHOICES[FPS_COUNT];   /* 50, 60, 100, 120, 140, 144, 0 (= match monitor) */
void settings_default(Settings *s);
void settings_load(Settings *s, const char *path);
void settings_save(const Settings *s, const char *path);

/* text rendering into an RGB24 buffer (own 5x7 font) */
void font_draw(uint8_t *rgb, int bw, int bh, int x, int y, const char *txt, uint8_t r, uint8_t g, uint8_t b, int scale);
int  font_width(const char *txt, int scale);
#endif
