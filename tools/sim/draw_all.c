#include "mocks.h"
#include "stick_msg.h"
void ble_presenter_show_passkey(uint32_t passkey);
static const char *D; static int N;
static void shot(const char *name) { char n[96]; snprintf(n, 96, "%02d-%s", N++, name); save(D, n); }
static view_in_t base(void) { view_in_t in = {0}; in.bt = BTMIC_UI_READY; in.wf = WIFIMIC_UI_READY; in.slots = 12; in.ble = 61; in.ble_up = true; in.codec_ready = true; in.ble_name = "StickS3 Remote"; in.wfinfo.stores_notes = true; strcpy(in.wfinfo.ssid, "Clinic-2G"); return in; }
#define S(name, fn, ...) do { view_in_t in = base(); __VA_ARGS__; view_t v; fn(&in, &v); for (int i = 0; i < 40; i++) { sim_ticks += 10; g_mic_level = 400 + (i * 7919 % 23) * 500; screen_show(&v, i == 0); } shot(name); } while (0)
int main(int c, char **v_)
{
    (void)c; D = v_[1]; lcd_init(); g_batt_pct = 82;
    lcd_boot(1); lcd_boot(3); shot("boot");
    for (int t = 0; t < 2; t++) { g_menu_tools = t; for (int i = 0; i < launcher_count(); i++) { lcd_draw_menu(i, -1); shot(t ? "tools" : "menu"); } } g_menu_tools = false;
    S("note-ready", view_note, 0); S("note-alone", view_note, in.bt = BTMIC_UI_NOLINK; in.pending = 3); S("note-rec", view_note, in.bt = BTMIC_UI_REC_OFF); S("note-saved", view_note, in.bt = BTMIC_UI_SAVED; in.pending = 4);
    S("note-short", view_note, in.bt = BTMIC_UI_SHORT); S("note-send", view_note, in.bt = BTMIC_UI_SYNC; in.pending = 3); S("note-kept", view_note, in.bt = BTMIC_UI_KEPT; in.btres.count = 12);
    S("note-full", view_note, in.room = INBOX_ROOM_FULL; in.pending = 12); S("note-clean", view_note, in.bt = BTMIC_UI_FULL; in.room = INBOX_ROOM_CLEANING); S("note-missing", view_note, in.room = INBOX_ROOM_MISSING); S("note-err", view_note, in.bt = BTMIC_UI_ERR); S("note-unsure", view_note, in.bt = BTMIC_UI_UNSURE);
    S("bt-ready", view_live, 0); S("bt-rec", view_live, in.bt = BTMIC_UI_REC); S("bt-recflat", view_live, in.bt = BTMIC_UI_REC; in.flat = true); S("bt-busy", view_live, in.bt = BTMIC_UI_BUSY); S("bt-pair", view_live, in.bt = BTMIC_UI_NOLINK; in.pair = 2; in.ble_up = false); S("bt-find", view_live, in.bt = BTMIC_UI_NOLINK; in.ble_up = false); S("bt-pairfail", view_live, in.bt = BTMIC_UI_NOLINK; in.ble_up = false; in.ble = 98); S("bt-broken", view_live, in.bt = BTMIC_UI_NOLINK; in.ble_up = false; in.ble = 93);
    for (int o = 1; o <= 5; o++) S("bt-err", view_live, in.bt = BTMIC_UI_ERR; in.btres.outcome = o);
    S("wifi-setup", view_wifi, in.wf = WIFIMIC_UI_SETUP; strcpy(in.wfinfo.ssid, "OHMYSTICK-3F2A"); strcpy(in.wfinfo.ap_pass, "CEFHJKMNPTWX3479")); S("wifi-saved", view_wifi, in.wf = WIFIMIC_UI_SAVED);
    for (int w = 0; w < 4; w++) S("wifi-join", view_wifi, in.wf = WIFIMIC_UI_WIFI; in.wfinfo.why = w; in.wfinfo.code = 205);
    S("wifi-find", view_wifi, in.wf = WIFIMIC_UI_PEER); S("wifi-key", view_wifi, in.wf = WIFIMIC_UI_PEER; in.wfinfo.key_mismatch = true);
    for (int u = WIFIMIC_UI_READY; u <= WIFIMIC_UI_UNSURE; u++) S("wifi", view_wifi, in.wf = u; in.wfres.count = 12; in.wfres.outcome = OUT_FAILED);
    S("setup", view_setup, 0); S("usb", view_usb, 0); S("usb-muted", view_usb, in.usb_muted = true); S("slide", view_slide, 0);
    g_passkey_hold_until = 0; ble_presenter_show_passkey(482013); shot("passkey"); g_passkey_hold_until = 0;
    m_bt = BTMIC_UI_NOLINK; m_pair = 2; lcd_clear_locked(); diag_tick(true); shot("status"); m_pair = 0; m_bt = BTMIC_UI_READY; m_pending = 0; lcd_clear_locked(); diag_tick(true); shot("status-ok");
    diag_front_down(); sim_ticks += 250; diag_tick(false); shot("status-pair"); sim_ticks += 400; diag_tick(false); shot("status-clear"); diag_front_up(100, false);
    lcd_clear_locked(); diag_tick(true); diag_front_down(); diag_front_up(100, false); diag_tick(false); diag_tick(false); shot("status-details");
    lcd_clear_locked(); app_timer.enter(); app_timer.tick(true); app_timer.front_up(0, false); sim_ticks += 9000; app_timer.tick(false); shot("timer");
    lcd_notice("更新模式", "等電腦裝新程式", "畫面不會再變"); shot("update");
    return 0;
}
