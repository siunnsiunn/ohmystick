// Part of the launcher firmware; shared declarations are in vox_internal.h.
#include "vox_internal.h"
#include "stick_msg.h"

// Launcher: one app at a time, big. The side button steps through them, the front button opens the
// one on screen; dots at the bottom show which of them it is. The 28 px icons are drawn 3 times
// as big (lcd_xform), the name in double size, the description below it.
// prev is unused now (the whole picture is redrawn); it stays so the callers need not change.
void lcd_draw_menu(int sel, int prev)
{
    (void)prev;
    if (!g_lcd) return;
    int n = launcher_count();
    if (sel < 0 || sel >= n) sel = 0;
    const app_t *a = launcher_app(sel);
    const int scale = 3, icon_px = 28 * scale;                    // 84 px
    xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY);
    lcd_clear(COL_BLACK);
    int ix = (LCD_W - icon_px) / 2, iy = BAR_H + 28;       // the Wi-Fi arcs reach above the icon box, so leave room under the status bar
    lcd_xform(ix, iy, scale);
    if (a->icon) a->icon(ix, iy, a->color, COL_BLACK);
    lcd_xform(0, 0, 1);
    const char *nm = a->name_zh ? a->name_zh : a->name;
    zh_center(iy + icon_px + 14, nm, a->color, zh_text_width(nm, 2) <= LCD_W - 4 ? 2 : 1);
    if (a->desc_zh) zh_center(iy + icon_px + 14 + 30, a->desc_zh, COL_LIGHT_GRAY, 1);
    // position dots: the current one big and in the app's colour
    const int step = 16, dy = LCD_H - 20;
    int x0 = (LCD_W - (n - 1) * step) / 2;
    for (int i = 0; i < n; i++) {
        int cx = x0 + i * step;
        if (i == sel) lcd_fill_rect(cx - 5, dy - 5, cx + 5, dy + 5, a->color);
        else          lcd_fill_rect(cx - 2, dy - 2, cx + 3, dy + 3, COL_LIGHT_GRAY);
    }
    statusbar_paint_if_dirty();
    xSemaphoreGive(g_pres_lcd_mu);
}

// Words for the BLE bring-up state, shared by the SLIDE screen and the voice screens.
static void ble_status_words(const char **word, uint16_t *col, int *scale, char *code, size_t n)
{
    int st = ble_presenter_state();
    code[0] = 0;
    if (ble_presenter_connected())       { *word = "已連線"; *col = COL_CYAN; *scale = 3; }   // a stale error code must not hide a working link
    else if (st == 98)                 { *word = "配對失敗"; *col = COL_RED; *scale = 2; snprintf(code, n, "到狀態頁長按配對"); }
    else if (st >= 90)                 { *word = "藍牙錯誤"; *col = COL_RED; *scale = 2; snprintf(code, n, "代碼 %d", st); }
    else if (st == 8)                  { *word = "輸入配對碼"; *col = COL_YELLOW; *scale = 1; }
    else                               { *word = "等待連線"; *col = COL_ORANGE; *scale = 2; }
}

// Presenter/mic screens only repaint the middle band, so wipe the whole panel
// when a mode is entered (otherwise the menu colours stay at the top/bottom).
void lcd_clear_locked(void)
{
    if (!g_lcd) return;
    xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY);
    lcd_clear(COL_BLACK);
    statusbar_paint_if_dirty();
    xSemaphoreGive(g_pres_lcd_mu);
}

void ui_lock(void)   { xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY); }
void ui_unlock(void) { xSemaphoreGive(g_pres_lcd_mu); }
void ui_fill_rect(int x0, int y0, int x1, int y1, uint16_t c) { lcd_fill_rect(x0, y0, x1, y1, c); }
void ui_line(int x0, int y0, int x1, int y1, int th, uint16_t c) { lcd_draw_thick_line(x0, y0, x1, y1, th, c); }
void ui_circle(int cx, int cy, int r, uint16_t c) { lcd_fill_circle(cx, cy, r, c); }
void ui_clear(uint16_t c) { lcd_clear(c); }
int  ui_text_width(const char *s, int scale) { return lcd_text_width(s, scale); }
void ui_text(int x, int y, const char *s, int scale, uint16_t c) { lcd_draw_text(x, y, s, scale, c); }

// ---- "written down" feedback shared by the voice screens (docs/BT-MIC.md, stick_msg.h) ----
// Green tick, big "written down", how many today; optionally the first line of the text as a small
// picture (Wi-Fi only, gone after a few seconds), and a note that the take before it failed.
static void draw_kept(int count, const uint8_t *bits, int w, int h, const char *foot, bool prev_fail)
{
    lcd_draw_thick_line(45, 62, 61, 78, 7, COL_GREEN);
    lcd_draw_thick_line(61, 78, 91, 46, 7, COL_GREEN);
    zh_center(92, "已記下", COL_GREEN, 3);
    if (count > 0) {
        char s[24];
        snprintf(s, sizeof(s), "今天第%d筆", count > 999 ? 999 : count);
        zh_center(140, s, COL_WHITE, 2);
    }
    if (bits && w > 0 && h > 0) {
        lcd_fill_rect(8, 178, LCD_W - 8, 179, COL_LIGHT_GRAY);
        lcd_draw_mono((LCD_W - w) / 2, 184, w, h, bits, COL_WHITE, COL_BLACK);
    } else if (foot && foot[0]) {
        zh_center(210, foot, COL_LIGHT_GRAY, 1);
    }
    if (prev_fail) zh_center(222, "上一筆失敗", COL_RED, 1);
}

// Why a take did not end up as text: what to show, in what colour, and the one-line hint.
// flat = the stick itself knows it lay on the table, which beats whatever reason the PC gave.
static void fail_words(int outcome, bool flat, const char **word, uint16_t *col, int *scale, const char **hint)
{
    if (flat && outcome != OUT_KEPT)      { *word = "平放靜音"; *col = COL_ORANGE; *scale = 2; *hint = "平放時不錄音"; }
    else if (outcome == OUT_SILENT || outcome == OUT_EMPTY)
                                          { *word = "沒聽到";   *col = COL_RED;    *scale = 3; *hint = "請再說一次"; }
    else if (outcome == OUT_FAILED)       { *word = "轉寫失敗"; *col = COL_RED;    *scale = 2; *hint = "未貼上 請再說一次"; }
    else if (outcome == OUT_NOT_PASTED)   { *word = "未貼上";   *col = COL_ORANGE; *scale = 3; *hint = "請手動貼上"; }
    else                                  { *word = "失敗";     *col = COL_RED;    *scale = 3; *hint = "沒聽到內容 請再說一次"; }
}

// Voice screens (WHISPER, NOTE): one big word for the state (see btmic_ui_t), plus how many
// recordings are waiting on the stick.
void lcd_draw_btrec(int ui, bool note)
{
    // state -> word, colour, and a one-line hint (live dictation / stored notes)
    static const struct { const char *word; uint16_t col; const char *live; const char *stored; } k[] = {
        { "未連線", COL_ORANGE, "請開啟 Mac 的 btmic", "按住前鍵錄音" },
        { "可錄音", COL_CYAN,   "按住前鍵說話",         "按住前鍵錄音" },
        { "錄音中", COL_RED,    "放開後轉成文字",       "放開即存檔" },
        { "轉寫中", COL_YELLOW, "請稍候",               "電腦轉寫中" },
        { "完成",   COL_GREEN,  "",                     "已存入收件夾" },
        { "失敗",   COL_RED,    "沒聽到內容 請再說一次", "請稍後再試" },
        { "錄音中", COL_RED,    "",                     "放開即存檔" },
        { "傳送中", COL_CYAN,   "",                     "正在傳到電腦" },
        { "已滿",   COL_RED,    "",                     "請連線傳送筆記" },
        { "已記下", COL_GREEN,  "",                     "已存入收件夾" },
        { "未確認", COL_ORANGE, "請看電腦",             "請稍後再試" },
    };
    if (!g_lcd) return;
    if (ui < 0 || ui >= (int)(sizeof(k) / sizeof(k[0]))) ui = 0;
    int pending = btmic_pending();
    const char *word = k[ui].word;
    uint16_t wcol = k[ui].col;
    if (note && (ui == BTMIC_UI_NOLINK || ui == BTMIC_UI_READY)) {   // notes record with or without the Mac
        word = "可錄音";
        wcol = ui == BTMIC_UI_READY ? COL_CYAN : COL_ORANGE;
    }
    const char *hint = note ? k[ui].stored : k[ui].live;
    int wscale = 3;
    btmic_result_t res = {0};
    btmic_result(&res);
    xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY);
    lcd_clear(COL_BLACK);
    if (ui == BTMIC_UI_KEPT) {
        draw_kept(res.count, NULL, 0, 0, note ? NULL : "", false);
        if (note) zh_center(210, k[ui].stored, COL_LIGHT_GRAY, 1);
        statusbar_paint_if_dirty();
        xSemaphoreGive(g_pres_lcd_mu);
        return;
    }
    if (ui == BTMIC_UI_ERR && !note && res.outcome) fail_words(res.outcome, res.flat, &word, &wcol, &wscale, &hint);
    if (!note && ui == BTMIC_UI_REC && vox_flat_muted()) {       // put down during a take: it keeps going, but says so
        word = "平放中"; wcol = COL_ORANGE; hint = "目前沒收音";
    }
    if (!note && ui == BTMIC_UI_READY && vox_flat_muted()) {     // say it before the first press, not after a take
        word = "平放靜音"; wcol = COL_ORANGE; wscale = 2; hint = "平放時不錄音";
    }
    zh_center(34, note ? "語音筆記" : "即時聽寫", COL_LIGHT_GRAY, 2);
    zh_center(wscale == 3 ? (LCD_H - 36) / 2 : (LCD_H - 24) / 2, word, wcol, wscale);
    if (note && pending > 0 && ui != BTMIC_UI_REC_OFF && ui != BTMIC_UI_REC) {
        char s[24];
        snprintf(s, sizeof(s), "待傳 %d 筆", pending % 100);
        zh_center(160, s, COL_YELLOW, 2);
    }
    zh_center(210, hint, COL_LIGHT_GRAY, 1);
    statusbar_paint_if_dirty();
    xSemaphoreGive(g_pres_lcd_mu);
}

void lcd_draw_wifimic(int ui)
{
    static const struct { const char *word; uint16_t col; const char *hint; } k[] = {
        [WIFIMIC_UI_OFF]     = { "啟動中", COL_ORANGE, "" },
        [WIFIMIC_UI_SETUP]   = { "設定",   COL_YELLOW, "開 192.168.4.1" },
        [WIFIMIC_UI_SAVED]   = { "已儲存", COL_GREEN,  "重新開機中" },
        [WIFIMIC_UI_WIFI]    = { "連線中", COL_ORANGE, "Wi-Fi" },
        [WIFIMIC_UI_TAILNET] = { "連線中", COL_ORANGE, "Tailscale" },
        [WIFIMIC_UI_PEER]    = { "未連線", COL_ORANGE, "請開啟電腦的 winvoice" },
        [WIFIMIC_UI_READY]   = { "可錄音", COL_CYAN,   "按前鍵開始說話" },
        [WIFIMIC_UI_REC]     = { "錄音中", COL_RED,    "再按一下轉成文字" },
        [WIFIMIC_UI_BUSY]    = { "轉寫中", COL_YELLOW, "請稍候" },
        [WIFIMIC_UI_DONE]    = { "完成",   COL_GREEN,  "" },
        [WIFIMIC_UI_ERR]     = { "失敗",   COL_RED,    "沒聽到內容 請再說一次" },
        [WIFIMIC_UI_KEPT]    = { "已記下", COL_GREEN,  "" },
        [WIFIMIC_UI_UNSURE]  = { "未確認", COL_ORANGE, "請看電腦" },
    };
    if (!g_lcd) return;
    if (ui < 0 || ui >= (int)(sizeof(k) / sizeof(k[0]))) ui = 0;
    char a[40], b[40];
    wifimic_detail(a, sizeof(a), b, sizeof(b));
    wifimic_result_t res;
    wifimic_result(&res);
    const char *word = k[ui].word, *hint = k[ui].hint;
    uint16_t wcol = k[ui].col;
    int wscale = 3;
    if (ui == WIFIMIC_UI_ERR) fail_words(res.outcome, res.flat, &word, &wcol, &wscale, &hint);
    if (ui == WIFIMIC_UI_REC && vox_flat_muted()) {              // put down during a take: it keeps going, but says so
        word = "平放中"; wcol = COL_ORANGE; hint = "目前沒收音";
    }
    if (ui == WIFIMIC_UI_READY && vox_flat_muted()) {            // say it before the first press, not after a take
        word = "平放靜音"; wcol = COL_ORANGE; wscale = 2; hint = "平放時不錄音";
    }
    xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY);
    lcd_clear(COL_BLACK);
    if (ui == WIFIMIC_UI_KEPT) {                    // no title, no addresses: only "written down"
        const uint8_t *bits = NULL;
        int w = 0, h = 0;
        if (!wifimic_line(&bits, &w, &h)) bits = NULL;
        draw_kept(res.count, bits, w, h, NULL, res.prev_fail);
        statusbar_paint_if_dirty();
        xSemaphoreGive(g_pres_lcd_mu);
        return;
    }
    zh_center(34, "Wi-Fi聽寫", COL_LIGHT_GRAY, 2);
    zh_center(ui == WIFIMIC_UI_SETUP ? 66 : (wscale == 3 ? (LCD_H - 36) / 2 : (LCD_H - 24) / 2), word, wcol, wscale);
    if (ui == WIFIMIC_UI_SETUP) {                   // hotspot name and password, large enough to type
        zh_center(112, a, COL_WHITE, 1);
        char l1[9] = {0}, l2[9] = {0};                // the 16-character hotspot password, 8 + 8
        strlcpy(l1, b, sizeof(l1));
        if (strlen(b) > 8) strlcpy(l2, b + 8, sizeof(l2));
        zh_center(128, l1, COL_WHITE, 2);
        zh_center(150, l2, COL_WHITE, 2);
        zh_center(180, "手機連這個 Wi-Fi", COL_LIGHT_GRAY, 1);
    } else {
        zh_center(160, a, COL_LIGHT_GRAY, 1);
        zh_center(176, b, COL_LIGHT_GRAY, 1);
    }
    zh_center(196, hint, COL_LIGHT_GRAY, 1);
    if (ui == WIFIMIC_UI_WIFI || ui == WIFIMIC_UI_TAILNET || ui == WIFIMIC_UI_PEER)
        zh_center(214, "長按前鍵3秒 重新設定", COL_LIGHT_GRAY, 1);
    if (ui == WIFIMIC_UI_READY && res.prev_fail) zh_center(222, "上一筆失敗", COL_RED, 1);
    statusbar_paint_if_dirty();
    xSemaphoreGive(g_pres_lcd_mu);
}

void lcd_draw_presenter(void)
{
    if (!g_lcd) return;
    const char *word; uint16_t col; int scale; char code[16];
    ble_status_words(&word, &col, &scale, code, sizeof(code));
    if (scale > 2) scale = 2;                       // the arrow takes the middle of the screen
    xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY);
    lcd_clear(COL_BLACK);
    zh_center(34, "簡報翻頁", COL_LIGHT_GRAY, 2);
    const int cx = LCD_W / 2;
    lcd_draw_thick_line(cx - 36, 99, cx + 30, 99, 8, col);       // the arrow
    lcd_draw_thick_line(cx + 34, 99, cx + 6, 70, 8, col);
    lcd_draw_thick_line(cx + 34, 99, cx + 6, 128, 8, col);
    zh_center(146, word, col, scale);
    if (code[0]) zh_center(176, code, COL_RED, 1);
    zh_center(192, "前鍵 下一頁", COL_LIGHT_GRAY, 1);
    zh_center(208, "側鍵 上一頁", COL_LIGHT_GRAY, 1);
    statusbar_paint_if_dirty();
    xSemaphoreGive(g_pres_lcd_mu);
}

// 7-segment digits for the BLE pairing passkey (random per pairing).
static void lcd_draw_digit(int x, int y, int d, uint16_t col)
{
    static const uint8_t seg[10] = {0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F};
    const int w = 16, h = 30, k = 3;
    uint8_t s = seg[d];
    if (s & 0x01) lcd_fill_rect(x, y, x + w, y + k, col);
    if (s & 0x02) lcd_fill_rect(x + w - k, y, x + w, y + h / 2, col);
    if (s & 0x04) lcd_fill_rect(x + w - k, y + h / 2, x + w, y + h, col);
    if (s & 0x08) lcd_fill_rect(x, y + h - k, x + w, y + h, col);
    if (s & 0x10) lcd_fill_rect(x, y + h / 2, x + k, y + h, col);
    if (s & 0x20) lcd_fill_rect(x, y, x + k, y + h / 2, col);
    if (s & 0x40) lcd_fill_rect(x, y + h / 2 - 1, x + w, y + h / 2 + 2, col);
}

void ble_presenter_show_passkey(uint32_t passkey)
{
    if (!g_lcd) return;
    // Hold flag first so the LCD task stops repainting before we draw.
    g_passkey_hold_until = xTaskGetTickCount() + pdMS_TO_TICKS(60000);
    xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY);
    lcd_fill_rect(0, 34, LCD_W, 184, COL_BLACK);
    zh_center(50, "藍牙配對", COL_LIGHT_GRAY, 2);
    zh_center(140, "請在電腦輸入配對碼", COL_LIGHT_GRAY, 1);
    for (int i = 5; i >= 0; i--) {
        lcd_draw_digit(4 + i * 21, 95, passkey % 10, COL_YELLOW);
        passkey /= 10;
    }
    xSemaphoreGive(g_pres_lcd_mu);
}

