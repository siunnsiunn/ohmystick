// Part of the launcher firmware; shared declarations are in vox_internal.h.
#include "vox_internal.h"

// ---- DIAG: what the stick knows about itself ------------------------------------
void icon_diag(int x, int y, uint16_t fg, uint16_t bg)      // "i" in a ring
{
    lcd_fill_circle(x + 14, y + 14, 13, fg);
    lcd_fill_circle(x + 14, y + 14, 10, bg);
    lcd_fill_rect(x + 13, y + 7, x + 16, y + 10, fg);
    lcd_fill_rect(x + 13, y + 12, x + 16, y + 21, fg);
}

#define DIAG_LINES 15
static char g_diag_shown[DIAG_LINES][48];

// Redraws one 9 px line only if its text changed.
static void diag_line(int i, const char *s, uint16_t col)
{
    if (strcmp(g_diag_shown[i], s) == 0) return;
    snprintf(g_diag_shown[i], sizeof(g_diag_shown[i]), "%s", s);
    int y = BAR_H + 6 + i * 11;
    xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY);
    lcd_fill_rect(0, y, LCD_W, y + 9, COL_BLACK);
    lcd_draw_text(4, y, s, 1, col);
    xSemaphoreGive(g_pres_lcd_mu);
}

static uint32_t diag_tick_details(bool first)
{
    static const char *ui_name[] = { "NO LINK", "READY", "REC", "BUSY", "DONE", "ERR", "REC OFF", "SYNC", "FULL", "KEPT", "UNSURE", "SAVED", "SHORT" };
    static bool was_held = false;
    if (g_passkey_hold_until != 0) { was_held = true; return 200; }   // the pairing code owns the screen
    if (was_held) { was_held = false; lcd_clear_locked(); first = true; }
    if (first) memset(g_diag_shown, 0, sizeof(g_diag_shown));
    char s[48], d[24], s2[32];
    int ui = (int)btmic_ui_state();
    snprintf(s, sizeof(s), "LINK %s", ui >= 0 && ui < (int)(sizeof(ui_name) / sizeof(ui_name[0])) ? ui_name[ui] : "?");
    diag_line(0, s, COL_ACCENT);
    snprintf(s, sizeof(s), "PENDING %d", btmic_pending() % 100);
    diag_line(1, s, COL_WARN);
    btmic_debug(d, sizeof(d));
    snprintf(s, sizeof(s), "UPLOAD %s", d);
    diag_line(2, s, COL_MUTED);
    if (g_batt_pct >= 0) snprintf(s, sizeof(s), "BATT %d%% %dMV %s", g_batt_pct, g_batt_mv, g_batt_ext ? "USB" : "BAT");
    else snprintf(s, sizeof(s), "BATT UNKNOWN");
    diag_line(3, s, COL_MUTED);
    if (g_batt_dbg >= 10000) snprintf(s, sizeof(s), "READ ODD V%d KEEP OLD", g_batt_dbg - 10000);
    else if (g_batt_dbg) snprintf(s, sizeof(s), "READ FAIL E%d", g_batt_dbg % 1000);
    else snprintf(s, sizeof(s), "READ OK");
    diag_line(4, s, g_batt_dbg >= 10000 ? COL_WARN : (g_batt_dbg ? COL_BAD : COL_OK));
    snprintf(s, sizeof(s), "HEAP %uK MIN %uK", (unsigned)(esp_get_free_heap_size() / 1024),
             (unsigned)(esp_get_minimum_free_heap_size() / 1024));
    diag_line(5, s, COL_MUTED);
    snprintf(s, sizeof(s), "UP %u S", (unsigned)(xTaskGetTickCount() / configTICK_RATE_HZ));
    diag_line(6, s, COL_MUTED);
    snprintf(s, sizeof(s), "LCD WAIT %u MAX %u MS", (unsigned)g_lcd_contended, (unsigned)g_lcd_wait_max_ms);
    diag_line(7, s, COL_MUTED);
    snprintf(s, sizeof(s), "QUIET MAX D%d B%d R%d S", g_hb_stuck_max[0], g_hb_stuck_max[1], g_hb_stuck_max[2]);
    diag_line(10, s, g_hb_stuck_max[0] >= 4 || g_hb_stuck_max[1] >= 4 || g_hb_stuck_max[2] >= 5 ? COL_WARN : COL_MUTED);
    vox_pair_info(s, sizeof(s), s2, sizeof(s2));
    diag_line(11, s, strstr(s, "OPEN") ? COL_WARN : COL_MUTED);
    diag_line(12, s2, COL_MUTED);
    if (g_fault_reason) {
        snprintf(s, sizeof(s), "LAST RESET R%d", g_fault_reason % 100);
        diag_line(8, s, COL_BAD);
        snprintf(s, sizeof(s), "C%05u %s", (unsigned)(g_fault_crumb % 100000), g_fault_who);
        diag_line(9, s, COL_BAD);
        diag_line(13, "FRONT BACK  HOLD PAIR", COL_MUTED);
    } else {
        diag_line(8, "LAST RESET NONE", COL_OK);
        pmic_regs_text(s, sizeof(s));
        diag_line(9, s, COL_MUTED);
        snprintf(s, sizeof(s), "FW %s BEEP %d", VOX_VERSION, g_beep_dbg);
        diag_line(14, s, COL_MUTED);
        diag_line(13, "FRONT BACK  HOLD PAIR", COL_MUTED);
    }
    return 1000;
}

// ---- plain-language summary (the default DIAG page) ---------------------------
// One word, five rows (label left, value right), and what to do next.
static bool g_diag_details = false;
static char g_diag_sum[10][64];

// Repaints a line only when its text changed. label "" = the value alone, centred.
static void diag_sum_row(int i, int y, const char *label, const char *value, uint16_t col, int scale)
{
    char key[64];
    snprintf(key, sizeof(key), "%s|%s|%u", label, value, (unsigned)col);
    if (strcmp(g_diag_sum[i], key) == 0) return;
    snprintf(g_diag_sum[i], sizeof(g_diag_sum[i]), "%s", key);
    ui_lock();
    lcd_fill_rect(0, y, LCD_W, y + 12 * scale, COL_BLACK);
    if (label[0]) {
        zh_text(8, y, label, COL_MUTED, COL_BLACK, scale);
        zh_text(LCD_W - 8 - zh_text_width(value, scale), y, value, col, COL_BLACK, scale);
    } else {
        zh_center(y, value, col, scale);
    }
    ui_unlock();
}

static uint32_t diag_tick_summary(bool first)
{
    if (first) {
        memset(g_diag_sum, 0, sizeof(g_diag_sum));
        ui_lock();
        ui_title("狀態");
        ui_footer("詳細", "選單");
        ui_unlock();
    }
    char v[40];
    bool bt = btmic_ui_state() != BTMIC_UI_NOLINK;
    wifimic_ui_t wf = wifimic_ui_state();
    bool linked = bt || (wf >= WIFIMIC_UI_READY && wf != WIFIMIC_UI_UNSURE);
    int pending = btmic_pending();
    int left = 0, pair = vox_pair_status(&left);
    if (pair == 2 && wifimic_configured()) pair = 0;       // Wi-Fi is set up: nothing missing without Bluetooth
    inbox_room_t room = inbox_room();
    bool batt_known = g_batt_pct >= 0;
    bool batt_low = batt_known && g_batt_pct <= BATT_LOW_PCT;

    const char *verdict; uint16_t vcol;
    if (g_fault_reason || batt_low || room == INBOX_ROOM_MISSING) { verdict = "有問題"; vcol = COL_BAD; }
    else if (!linked || pending > 0 || pair == 2 || !batt_known) { verdict = "請留意"; vcol = COL_WARN; }
    else { verdict = "一切正常"; vcol = COL_OK; }
    diag_sum_row(0, 46, "", verdict, vcol, 2);

    int y = 84;
    const int step = 18;
    diag_sum_row(1, y, "電腦", bt ? "藍牙已連上" : (linked ? "Wi-Fi 已連上" : "沒連上"), linked ? COL_INK : COL_WARN, 1);
    y += step;
    if (room == INBOX_ROOM_MISSING) snprintf(v, sizeof(v), "沒有存放區");
    else snprintf(v, sizeof(v), "%d/%d 筆", pending, inbox_slots());
    diag_sum_row(2, y, "待傳錄音", v, room == INBOX_ROOM_MISSING ? COL_BAD : (pending > 0 ? COL_WARN : COL_INK), 1);
    y += step;
    if (batt_known) snprintf(v, sizeof(v), "%s%d%%%s", battery_is_estimate() ? "約 " : "", g_batt_pct, g_batt_ext ? " 充電中" : "");
    else snprintf(v, sizeof(v), g_batt_ext ? "量測中" : "插 USB 才能量");
    diag_sum_row(3, y, "電量", v, !batt_known ? COL_WARN : (batt_low ? COL_BAD : COL_INK), 1);
    y += step;
    if (pair == 1) snprintf(v, sizeof(v), "開放 %d 秒", left);
    else if (pair == 2) snprintf(v, sizeof(v), "尚未配對");
    else snprintf(v, sizeof(v), "已鎖定");
    diag_sum_row(4, y, "新裝置", v, pair == 0 ? COL_INK : COL_WARN, 1);
    y += step;
    diag_sum_row(5, y, "本機", g_fault_reason ? "曾自動重開" : "穩定", g_fault_reason ? COL_BAD : COL_INK, 1);

    const char *h1, *h2;
    char code[40];
    if (g_fault_reason) {                       // the reason code, so one photo of this page is enough
        if (g_fault_reason == 50) snprintf(code, sizeof(code), "R50 C%05u %s", (unsigned)(g_fault_crumb % 100000), g_fault_who);
        else                      snprintf(code, sizeof(code), "R%d %s", g_fault_reason % 100, g_fault_who);
        h1 = "拍下這頁 再按前鍵"; h2 = code;
    }
    else if (room == INBOX_ROOM_MISSING) { h1 = "錄音沒有地方放"; h2 = "請用電腦重裝程式"; }
    else if (batt_low)       { h1 = "電量偏低"; h2 = "請接上 USB 充電"; }
    else if (pair == 2)      { h1 = "到電腦的藍牙設定選"; h2 = ble_presenter_name(); }
    else if (!linked)        { h1 = "請打開電腦的"; h2 = "接收程式"; }
    else if (pending > 0)    { h1 = "正在傳到電腦"; h2 = "不用做什麼"; }
    else                     { h1 = "要配對新電腦"; h2 = "按住前鍵2秒"; }
    diag_sum_row(6, 180, "", h1, COL_INK, 1);
    diag_sum_row(7, 195, "", h2, COL_INK, 1);
    return 1000;
}

static volatile bool g_diag_pressed = false;
static volatile TickType_t g_diag_press_tick = 0;
void diag_front_down(void) { g_diag_press_tick = xTaskGetTickCount(); g_diag_pressed = true; }

// While the button is held past 2 s the page is replaced by what releasing now will do.
static bool diag_hold_overlay(void)
{
    static int last = -1;
    if (!g_diag_pressed) { last = -1; return false; }
    uint32_t held = pdTICKS_TO_MS(xTaskGetTickCount() - g_diag_press_tick);
    if (held < 2000) return false;
    int stage = held >= 6000 ? 99 : (int)((6000 - held) / 1000) + 1;       // 99: ready to clear
    if (stage != last) {
        last = stage;
        lcd_clear_locked();
        xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY);
        if (stage == 99) {
            ui_title("現在放開會");
            zh_center(72, "清除全部", COL_BAD, 2);
            zh_center(100, "配對", COL_BAD, 2);
            ui_lines("每台電腦和手機", "都要重新配對", true);
        } else {
            char s[24];
            ui_title("現在放開會");
            zh_center(72, "開放配對", COL_ACCENT, 2);
            zh_center(104, "讓一台新電腦加入", COL_MUTED, 1);
            snprintf(s, sizeof(s), "再按住 %d 秒", stage);
            ui_lines(s, "會改成清除全部配對", false);
        }
        xSemaphoreGive(g_pres_lcd_mu);
    }
    return true;
}

uint32_t diag_tick(bool first)
{
    static bool was_details = false, was_held = false, was_overlay = false;
    if (diag_hold_overlay()) { was_overlay = true; return 100; }
    if (was_overlay) { was_overlay = false; lcd_clear_locked(); first = true; }
    if (g_passkey_hold_until != 0) { was_held = true; return 200; }  // the pairing code owns the screen
    if (was_held) { was_held = false; lcd_clear_locked(); first = true; }
    if (first) was_details = g_diag_details = false;
    if (g_diag_details != was_details) {                              // page switched: start from a clean screen
        was_details = g_diag_details;
        lcd_clear_locked();
        first = true;
    }
    return g_diag_details ? diag_tick_details(first) : diag_tick_summary(first);
}

void diag_front_up(uint32_t held_ms, bool is_long)   // short: summary <-> details; held 2 s: let a new computer pair for 60 s
{
    (void)is_long;
    g_diag_pressed = false;
    if (held_ms >= 6000) { vox_pair_clear_all(); return; }          // forget every device, then let one pair
    if (held_ms >= 2000) { vox_pair_open(); return; }
    // The reset notice stays until it has been looked at on the details page and that page is left.
    if (g_diag_details) { g_fault_reason = 0; g_batt_dbg = 0; g_bar_dirty = true; }
    g_diag_details = !g_diag_details;
}
