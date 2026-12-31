#pragma once
// Drawing helpers for launcher apps (implemented in main.c). The panel is
// 135x240; the top BAR_H pixels belong to the status bar (battery, USB, BLE).
#include <stdbool.h>
#include <stdint.h>

#define LCD_W          135
#define LCD_H          240
#define BAR_H          20

// One palette for every screen: one accent, and colour only where it means something.
#define UI_RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define COL_BLACK      0x0000
#define COL_INK        UI_RGB(0xF4, 0xF6, 0xF8)    // what to read first
#define COL_MUTED      UI_RGB(0xA4, 0xAB, 0xB6)    // everything else
#define COL_LINE       UI_RGB(0x34, 0x39, 0x42)    // hairlines, empty meters
#define COL_ACCENT     UI_RGB(0x3D, 0xD6, 0xC6)    // the product: ready, chosen
#define COL_OK         UI_RGB(0x5B, 0xD9, 0x7A)    // done
#define COL_WARN       UI_RGB(0xFF, 0xB9, 0x38)    // needs you, nothing lost
#define COL_BAD        UI_RGB(0xFF, 0x5A, 0x4F)    // recording, broken

// Type: 12 px for reading, 24 px for the one word that matters; 36 px only for the pairing number.
#define UI_TITLE_Y     26
#define UI_ART_CY      82
#define UI_WORD_Y      126
#define UI_LINE1_Y     160
#define UI_LINE2_Y     177
#define UI_FOOT_Y      219

// Hold the lock while drawing from an app's tick; the status bar and the BLE
// pairing screen draw from other tasks.
void ui_lock(void);
void ui_unlock(void);
void ui_fill_rect(int x0, int y0, int x1, int y1, uint16_t rgb565);   // x1, y1 exclusive
void ui_line(int x0, int y0, int x1, int y1, int thickness, uint16_t rgb565);
void ui_circle(int cx, int cy, int r, uint16_t rgb565);
void ui_clear(uint16_t rgb565);
void ui_title(const char *s);
void ui_word(const char *s, uint16_t rgb565);
void ui_lines(const char *a, const char *b, bool second_matters);
void ui_footer(const char *front, const char *side);                  // what the two buttons do now
int  ui_text_width(const char *s, int scale);
// 5x7 font scaled by `scale`: A-Z subset (see k_font_chars in main.c), 0-9, % and -.
void ui_text(int x, int y, const char *s, int scale, uint16_t rgb565);
