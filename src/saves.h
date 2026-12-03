#ifndef RI_SAVES_H
#define RI_SAVES_H
#include <stdint.h>
#include <time.h>

#define SLOT_COUNT 10
#define SLOT_TW 160
#define SLOT_TH 128

typedef struct {
    int used;
    time_t when;
    int frame;        /* frames since the game was started (50 per second) */
    int island;       /* 0-based, -1 = unknown */
    uint8_t thumb[SLOT_TW * SLOT_TH * 3];
} SlotInfo;

int slot_read_info(int slot, SlotInfo *info);    /* 1 = slot holds a save */
int slot_save(int slot, const uint8_t *frame_rgb_320x256);
int slot_load(int slot);                          /* 1 = restored */
#endif
