// Part of the launcher firmware; shared declarations are in vox_internal.h.
// Every screen is drawn here from a view_t (view.h): title, picture, one word, two lines, the buttons.
#include "vox_internal.h"
#include "qrcodegen.h"
#include "setup_util.h"
#include "view.h"

// ---- building blocks ----------------------------------------------------------------
void ui_lock(void)   { xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY); }
void ui_unlock(void) { xSemaphoreGive(g_pres_lcd_mu); }
void ui_fill_rect(int x0, int y0, int x1, int y1, uint16_t c) { lcd_fill_rect(x0, y0, x1, y1, c); }
void ui_line(int x0, int y0, int x1, int y1, int th, uint16_t c) { lcd_draw_thick_line(x0, y0, x1, y1, th, c); }
void ui_circle(int cx, int cy, int r, uint16_t c) { lcd_fill_circle(cx, cy, r, c); }
void ui_clear(uint16_t c) { lcd_clear(c); }
int  ui_text_width(const char *s, int scale) { return lcd_text_width(s, scale); }
void ui_text(int x, int y, const char *s, int scale, uint16_t c) { lcd_draw_text(x, y, s, scale, c); }

void ui_title(const char *s)              { zh_center(UI_TITLE_Y, s, COL_MUTED, 1); }
void ui_word(const char *s, uint16_t c)   { zh_center(UI_WORD_Y, s, c, 2); }
void ui_lines(const char *a, const char *b, bool second_matters)
{
    if (a && a[0]) zh_center(UI_LINE1_Y, a, second_matters ? COL_MUTED : COL_INK, 1);
    if (b && b[0]) zh_center(UI_LINE2_Y, b, second_matters ? COL_INK : COL_MUTED, 1);
}

// The round front button on the left, the slim side button on the right, as they sit on the stick.
void ui_footer(const char *front, const char *side)
{
    lcd_fill_rect(0, UI_FOOT_Y - 7, LCD_W, LCD_H, COL_BLACK);
    lcd_fill_rect(6, UI_FOOT_Y - 7, LCD_W - 6, UI_FOOT_Y - 6, COL_LINE);
    if (front && front[0]) {
        lcd_fill_circle(10, UI_FOOT_Y + 6, 4, COL_ACCENT);
        zh_text(19, UI_FOOT_Y, front, COL_INK, COL_BLACK, 1);
    }
    if (side && side[0]) {
        lcd_fill_rect(LCD_W - 8, UI_FOOT_Y + 1, LCD_W - 5, UI_FOOT_Y + 12, COL_ACCENT);
        zh_text(LCD_W - 13 - zh_text_width(side, 1), UI_FOOT_Y, side, COL_INK, COL_BLACK, 1);
    }
}

// Wipe the whole panel when a screen is entered.
void lcd_clear_locked(void)
{
    if (!g_lcd) return;
    ui_lock();
    lcd_clear(COL_BLACK);
    statusbar_paint_if_dirty();
    ui_unlock();
}

// ---- menu: one entry at a time, big; dots show which of them it is ------------------------
void lcd_draw_menu(int sel, int prev)
{
    (void)prev;
    if (!g_lcd) return;
    int n = launcher_count();
    if (sel < 0 || sel >= n) sel = 0;
    const app_t *a = launcher_app(sel);
    const int scale = 3, icon_px = 28 * scale;                    // 84 px
    ui_lock();
    lcd_clear(COL_BLACK);
    int ix = (LCD_W - icon_px) / 2, iy = UI_TITLE_Y + 4;
    lcd_xform(ix, iy, scale);
    if (a->icon) a->icon(ix, iy, COL_ACCENT, COL_BLACK);
    lcd_xform(0, 0, 1);
    ui_word(a->name_zh ? a->name_zh : a->name, COL_INK);
    if (a->desc_zh) zh_center(UI_LINE1_Y, a->desc_zh, COL_MUTED, 1);
    const int step = 14, dy = 194;
    int x0 = (LCD_W - (n - 1) * step) / 2;
    for (int i = 0; i < n; i++) lcd_fill_circle(x0 + i * step, dy, i == sel ? 4 : 2, i == sel ? COL_ACCENT : COL_MUTED);
    ui_footer("打開", "下一個");
    statusbar_paint_if_dirty();
    ui_unlock();
}

// ---- pictures -----------------------------------------------------------------------
static uint16_t tone_color(uint8_t tone)
{
    switch (tone) {
    case TONE_OK:   return COL_OK;
    case TONE_WAIT: return COL_INK;
    case TONE_WARN: return COL_WARN;
    case TONE_BAD: case TONE_REC: return COL_BAD;
    default:        return COL_ACCENT;
    }
}

static void art_icon(void (*icon)(int, int, uint16_t, uint16_t), uint16_t c)
{
    int x = LCD_W / 2 - 28, y = UI_ART_CY - 28;
    lcd_xform(x, y, 2);
    icon(x, y, c, COL_BLACK);
    lcd_xform(0, 0, 1);
}
static void mic_icon(int x, int y, uint16_t c, uint16_t bg) { (void)bg; lcd_icon_mic(x, y, c); }

static void draw_art(uint8_t art, uint16_t c)
{
    const int cx = LCD_W / 2, cy = UI_ART_CY;
    switch (art) {
    case ART_MIC:  art_icon(mic_icon, c); break;
    case ART_NOTE: art_icon(lcd_icon_record, c); break;
    case ART_WIFI: art_icon(lcd_icon_wifi, c); break;
    case ART_CHECK:
        lcd_draw_thick_line(cx - 24, cy + 2, cx - 8, cy + 18, 7, c);
        lcd_draw_thick_line(cx - 8, cy + 18, cx + 24, cy - 14, 7, c);
        break;
    case ART_ALERT:
        lcd_fill_circle(cx, cy, 26, c);
        lcd_fill_rect(cx - 3, cy - 15, cx + 4, cy + 5, COL_BLACK);
        lcd_fill_rect(cx - 3, cy + 9, cx + 4, cy + 16, COL_BLACK);
        break;
    case ART_CROSS:
        lcd_fill_circle(cx, cy, 26, c);
        lcd_draw_thick_line(cx - 10, cy - 10, cx + 10, cy + 10, 5, COL_BLACK);
        lcd_draw_thick_line(cx - 10, cy + 10, cx + 10, cy - 10, 5, COL_BLACK);
        break;
    case ART_FLAT:                                                     // the stick lying on a table
        lcd_fill_rect(cx - 30, cy - 4, cx + 30, cy + 10, c);
        lcd_fill_rect(cx - 24, cy - 1, cx + 8, cy + 7, COL_BLACK);
        lcd_fill_circle(cx + 19, cy + 3, 4, COL_BLACK);
        lcd_fill_rect(cx - 44, cy + 14, cx + 44, cy + 17, COL_MUTED);
        break;
    case ART_ARROW:
        lcd_draw_thick_line(cx - 28, cy, cx + 24, cy, 7, c);
        lcd_draw_thick_line(cx + 26, cy, cx + 6, cy - 20, 7, c);
        lcd_draw_thick_line(cx + 26, cy, cx + 6, cy + 20, 7, c);
        break;
    default: break;                                                    // ART_REC and ART_DOTS move: animate()
    }
}

// The two things that move, the same everywhere: three dots while waiting, and the time plus the
// microphone level while recording.
#define BARS 13
static uint8_t  s_bar[BARS];
static int      s_bar_n;
static TickType_t s_rec_since;
static int      s_shown_sec = -1, s_shown_dot = -1;

static void draw_bars(int base, int h)
{
    s_bar_n = (s_bar_n + 1) % BARS;
    uint32_t l = g_mic_level;
    g_mic_level = 0;
    uint32_t v = 0;                                                    // 4.4 dB per step, so a quiet voice shows too
    while (l > 300 && v < 8) { l = l * 3 / 5; v++; }
    s_bar[s_bar_n] = (uint8_t)v;
    for (int i = 0; i < BARS; i++) {
        int x = LCD_W / 2 - (BARS * 8 - 3) / 2 + i * 8;
        int half = 1 + s_bar[(s_bar_n + 1 + i) % BARS] * (h / 2 - 1) / 8;
        lcd_fill_rect(x, base - h / 2, x + 5, base - half, COL_BLACK);
        lcd_fill_rect(x, base + half, x + 5, base + h / 2, COL_BLACK);
        lcd_fill_rect(x, base - half, x + 5, base + half, i == BARS - 1 ? COL_INK : COL_MUTED);
    }
}

static void animate(const view_t *v, bool fresh)
{
    TickType_t now = xTaskGetTickCount();
    const int cx = LCD_W / 2;
    if (fresh) { s_shown_sec = s_shown_dot = -1; }
    if (v->art == ART_DOTS) {
        int step = (int)(now / pdMS_TO_TICKS(300)) % 3;
        if (step != s_shown_dot) {
            s_shown_dot = step;
            for (int i = 0; i < 3; i++) {
                lcd_fill_circle(cx + (i - 1) * 24, UI_ART_CY, 7, COL_BLACK);
                lcd_fill_circle(cx + (i - 1) * 24, UI_ART_CY, i == step ? 7 : 4, i == step ? COL_ACCENT : COL_MUTED);
            }
        }
    } else if (v->art == ART_REC) {
        int sec = (int)(pdTICKS_TO_MS(now - s_rec_since) / 1000);
        if (sec > v->limit_s) sec = v->limit_s;
        bool ending = v->limit_s - sec <= 5;
        if (sec != s_shown_sec) {
            s_shown_sec = sec;
            char s[16];
            snprintf(s, sizeof(s), "%d:%02d/%d:%02d", sec / 60 % 10, sec % 60, v->limit_s / 60 % 10, v->limit_s % 60);
            int x = (LCD_W - zh_text_width(s, 1)) / 2 + 8;
            lcd_fill_rect(0, UI_ART_CY - 34, LCD_W, UI_ART_CY - 16, COL_BLACK);
            zh_text(x, UI_ART_CY - 31, s, ending ? COL_WARN : COL_INK, COL_BLACK, 1);
            lcd_fill_circle(x - 12, UI_ART_CY - 25, 5, sec & 1 ? COL_LINE : COL_BAD);
        }
    }
    if (v->meter) draw_bars(v->art == ART_REC ? UI_ART_CY + 10 : UI_ART_CY + 34, v->art == ART_REC ? 44 : 10);
}

// The Wi-Fi setup: a phone camera joins the hotspot from the QR code; name and password are there to type.
static void draw_setup(const view_t *v)
{
    static uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(5)], tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(5)];
    char text[80], pw[32];
    const int panel = 131, top = UI_TITLE_Y + 16;
    lcd_fill_rect((LCD_W - panel) / 2, top, (LCD_W + panel) / 2, top + panel, 0xFFFF);
    if (setup_wifi_qr(v->line1, v->line2, text, sizeof(text)) &&
        qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_LOW, 1, 5, qrcodegen_Mask_AUTO, true)) {
        int n = qrcodegen_getSize(qr), px = (panel - 8) / n;
        int x0 = (LCD_W - n * px) / 2, y0 = top + (panel - n * px) / 2;
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; ) {
                int x1 = x;
                while (x1 < n && qrcodegen_getModule(qr, x1, y)) x1++;
                if (x1 > x) lcd_fill_rect(x0 + x * px, y0 + y * px, x0 + x1 * px, y0 + (y + 1) * px, COL_BLACK);
                x = x1 + 1;
            }
    }
    snprintf(pw, sizeof(pw), "密碼 %.16s", v->line2);
    zh_center(top + panel + 6, v->line1, COL_INK, 1);
    zh_center(top + panel + 21, pw, COL_INK, 1);
}

// Draws the view if it changed, and moves what moves. Call it from an app's tick.
void screen_show(const view_t *v, bool force)
{
    static view_t last;
    static bool was_rec = false;
    if (!g_lcd) return;
    if (v->limit_s && !was_rec) { s_rec_since = xTaskGetTickCount(); memset(s_bar, 0, sizeof(s_bar)); g_mic_level = 0; }
    was_rec = v->limit_s != 0;
    bool fresh = force || memcmp(&last, v, sizeof(last)) != 0;
    ui_lock();
    if (fresh) {
        last = *v;
        uint16_t c = tone_color(v->tone);
        bool trouble = v->tone == TONE_WARN || v->tone == TONE_BAD;
        lcd_clear(COL_BLACK);
        ui_title(v->title);
        if (v->qr) {
            draw_setup(v);
        } else {
            draw_art(v->art, c);
            ui_word(v->word, c);
            ui_lines(v->line1, v->picture ? "" : v->line2, trouble);
            const uint8_t *bits;
            int w, h;
            if (v->picture && wifimic_line(&bits, &w, &h)) lcd_draw_mono((LCD_W - w) / 2, UI_LINE2_Y, w, h, bits, COL_INK, COL_BLACK);
        }
        ui_footer(v->front, v->side);
        statusbar_paint_if_dirty();
    }
    animate(v, fresh);
    ui_unlock();
}

void ble_presenter_show_passkey(uint32_t passkey)
{
    if (!g_lcd) return;
    // Hold flag first so the LCD task stops repainting before we draw.
    g_passkey_hold_until = xTaskGetTickCount() + pdMS_TO_TICKS(60000);
    char s[8];
    snprintf(s, sizeof(s), "%03u %03u", (unsigned)(passkey / 1000 % 1000), (unsigned)(passkey % 1000));
    ui_lock();
    lcd_clear(COL_BLACK);
    ui_title("藍牙配對");
    zh_center(UI_ART_CY - 8, s, COL_ACCENT, 3);
    ui_word("輸入數字", COL_INK);
    ui_lines("在電腦跳出的畫面", "輸入上面六個數字", false);
    statusbar_paint_if_dirty();
    ui_unlock();
}
