#ifndef RI_SECRETS_H
#define RI_SECRETS_H
#include <stdint.h>
#include <stdio.h>
/* Secrets tracker (diamond colours collected), read from the game's bottom panel. */
void secrets_init(const char *path);
void secrets_save(const char *path);
void secrets_update(const uint8_t *rgb320x256, int island);
void secrets_draw(uint8_t *buf, int bw, int bh, int scale);
int  secrets_island_mask(int island);      /* bit k = colour k (red .. violet) ever collected */
int  secrets_now_mask(void);               /* colours shown in the panel now, -1 = none */
#endif
