// Everything the screens ask about, as plain variables the scenes set.
#include "vox_internal.h"
#include <stdio.h>
TickType_t sim_ticks = 1000;
uint16_t fb[LCD_H][LCD_W];
int esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t p, int x0, int y0, int x1, int y1, const void *px)
{
    (void)p;
    const uint16_t *s = px;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++, s++) {
        if (x < 0 || y < 0 || x >= LCD_W || y >= LCD_H) { fprintf(stderr, "draw outside the panel\n"); abort(); }
        fb[y][x] = (uint16_t)((*s << 8) | (*s >> 8));
    }
    return 0;
}
static void save(const char *dir, const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6 %d %d 255\n", LCD_W, LCD_H);
    for (int y = 0; y < LCD_H; y++) for (int x = 0; x < LCD_W; x++) {
        uint16_t c = fb[y][x];
        uint8_t rgb[3] = { (uint8_t)((c >> 11) * 255 / 31), (uint8_t)(((c >> 5) & 63) * 255 / 63), (uint8_t)((c & 31) * 255 / 31) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
static btmic_ui_t m_bt; static int m_pending; static btmic_result_t m_btres;
static wifimic_ui_t m_wf; static wifimic_result_t m_wfres; static wifimic_info_t m_info; static bool m_conf, m_open, m_ble_started; static inbox_room_t m_room;
static int m_ble = 6; static bool m_ble_conn; static int m_pair = 0, m_pair_left = 0;
static uint8_t m_line[16 * 16]; static bool m_line_on;
btmic_ui_t btmic_ui_state(void) { return m_bt; }
int btmic_pending(void) { return m_pending; }
void btmic_result(btmic_result_t *r) { *r = m_btres; }
void btmic_debug(char *b, size_t n) { snprintf(b, n, "S5-1 R0"); }
bool btmic_start(bool o) { return o; }
void btmic_stop(void) {}
bool btmic_recording(void) { return m_bt == BTMIC_UI_REC || m_bt == BTMIC_UI_REC_OFF; }
wifimic_ui_t wifimic_ui_state(void) { return m_wf; }
void wifimic_result(wifimic_result_t *r) { *r = m_wfres; }
void wifimic_info(wifimic_info_t *i) { *i = m_info; }
bool wifimic_configured(void) { return m_conf; }
bool wifimic_open_at_boot(void) { return m_open; }
inbox_room_t inbox_room(void) { return m_room; }
int inbox_slots(void) { return 12; }
bool vox_ble_bonded(void) { return m_pair == 0; }
const char *ble_presenter_name(void) { return "StickS3 Remote"; }
void ble_presenter_start_async(void) { m_ble_started = true; }
bool wifimic_line(const uint8_t **bits, int *w, int *h) { *bits = m_line; *w = 128; *h = 16; return m_line_on; }
void wifimic_wipe_line(void) {}
void wifimic_enter(void) {}
void wifimic_stop(void) {}
bool wifimic_start(void) { return true; }
bool wifimic_recording(void) { return m_wf == WIFIMIC_UI_REC; }
void wifimic_request_setup(void) {}
bool ble_presenter_connected(void) { return m_ble_conn; }
int ble_presenter_state(void) { return m_ble; }
bool ble_presenter_send_key(uint8_t k) { return k != 0; }
bool ble_presenter_send_chord(uint8_t m, uint8_t k) { return m + k != 0; }
int vox_pair_status(int *l) { *l = m_pair_left; return m_pair; }
void vox_pair_info(char *b, size_t n, char *s, size_t sn) { snprintf(b, n, "PAIR CLOSED B1"); snprintf(s, sn, "SEC J0 F0 E0"); }
void vox_pair_open(void) {}
void vox_pair_clear_all(void) {}
bool vox_config_flat_mute_enabled(void) { return true; }
void vox_config_get(vox_config_wire_t *o) { memset(o, 0, sizeof(*o)); }
bool battery_is_estimate(void) { return false; }
void battery_sample(void) {}
void pmic_regs_text(char *b, size_t n) { snprintf(b, n, "PM 00 00 00"); }
void beep_play(int n) { (void)n; }
void beep_ok(void) {}
void beep_fail(void) {}
const app_t *volatile g_cur; volatile int g_menu_sel; volatile bool g_menu_tools;
void enter_app(const app_t *a) { if (g_cur && g_cur->leave) g_cur->leave(); g_cur = a; if (a && a->enter) a->enter(); }
void hid_send_tap(uint8_t m, uint8_t k) { (void)m; (void)k; }
void esp_restart(void) {}
void __real_esp_panic_handler(panic_info_t *i) { (void)i; }
volatile bool g_imu_mute, g_codec_ready = true, g_vad_active, g_vad_display_enabled = true;
volatile bool g_uac_muted; volatile uint32_t g_mic_level, g_vad_level, g_imu_flips, vox_panic_magic, vox_panic_pc, vox_panic_exc, g_hb_disp;
volatile uint8_t vox_where_disp; volatile int g_hb_stuck_max[3], g_beep_dbg;
TaskHandle_t g_disp_task;
