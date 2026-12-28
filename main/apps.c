// Part of the launcher firmware; shared declarations are in vox_internal.h.
#include "vox_internal.h"

// =========================================================================
// Launcher apps. To add one: write its callbacks (here or in its own file),
// define an app_t, and add it to k_apps below. See launcher.h.
// =========================================================================
vox_config_wire_t g_press_cfg;          // config snapshot taken when BtnA went down

static void icon_mic(int x, int y, uint16_t fg, uint16_t bg)       { (void)bg; lcd_icon_mic(x, y, fg); }
static void icon_note(int x, int y, uint16_t fg, uint16_t bg)      { lcd_icon_record(x, y, fg, bg); }
static void icon_slide(int x, int y, uint16_t fg, uint16_t bg)     { (void)bg; lcd_icon_slide(x, y, fg); }
static void icon_whisper(int x, int y, uint16_t fg, uint16_t bg)   // speech bubble with three dots
{
    (void)bg;
    lcd_fill_rect(x + 1, y + 3, x + 27, y + 5, fg);
    lcd_fill_rect(x + 1, y + 19, x + 27, y + 21, fg);
    lcd_fill_rect(x + 1, y + 3, x + 3, y + 21, fg);
    lcd_fill_rect(x + 25, y + 3, x + 27, y + 21, fg);
    lcd_draw_thick_line(x + 6, y + 21, x + 6, y + 27, 2, fg);
    lcd_draw_thick_line(x + 6, y + 27, x + 13, y + 21, 2, fg);
    for (int k = 0; k < 3; k++) lcd_fill_rect(x + 7 + k * 5, y + 10, x + 10 + k * 5, y + 14, fg);
}

// Taps or holds of the front button become a key chord; BLE apps try the radio
// first and fall back to USB so a plugged-in cable still works.
static void send_keys(bool ble_first, bool slide, bool is_long)
{
    uint8_t modifier = is_long ? g_press_cfg.hold_modifier : g_press_cfg.tap_modifier;
    uint8_t keycode  = is_long ? g_press_cfg.hold_keycode  : g_press_cfg.tap_keycode;
    if (slide) { modifier = 0; keycode = is_long ? HID_KEY_LEFT_ARROW : HID_KEY_RIGHT_ARROW; }
    ESP_LOGI(TAG, "front button %s -> 0x%02x+0x%02x", is_long ? "long" : "tap", modifier, keycode);
    bool via_ble = ble_first && ble_presenter_send_chord(modifier, keycode);
    if (!via_ble) hid_send_tap(modifier, keycode);
}

// ---- USB MIC: microphone + keys over the cable --------------------------------
static uint32_t usb_mic_tick(bool first)
{
    static bool last_active = false, last_codec_ready = false, last_muted = false;
    static uint32_t last_bucket = UINT32_MAX;
    if (first) {
        last_bucket = UINT32_MAX;                // force a mic-screen redraw
        if (!g_vad_display_enabled) lcd_status(g_codec_ready ? COL_GREEN : COL_RED);
    }
    if (!g_vad_display_enabled) return VAD_FRAME_MS;

    uint32_t level = g_vad_level;
    uint32_t capped = level > VAD_FULL_LEVEL ? VAD_FULL_LEVEL : level;
    bool active = g_vad_active;
    bool codec_ready = g_codec_ready;
    bool muted = effective_mic_muted();
    if (muted || !codec_ready) {
        capped = 0;
        active = false;
    }
    uint32_t bucket = capped / 240U;
    if (active != last_active || codec_ready != last_codec_ready ||
        muted != last_muted || bucket != last_bucket) {
        xSemaphoreTake(g_pres_lcd_mu, portMAX_DELAY);
        lcd_draw_mic_status(capped, active, codec_ready, muted);
        xSemaphoreGive(g_pres_lcd_mu);
        last_active = active;
        last_codec_ready = codec_ready;
        last_muted = muted;
        last_bucket = bucket;
    }
    return VAD_FRAME_MS;
}
static void usb_mic_front_down(void) { if (!g_vad_display_enabled) lcd_status(COL_MAGENTA); }
static void usb_mic_front_up(uint32_t held, bool is_long)
{
    (void)held;
    send_keys(false, false, is_long);
    if (!g_vad_display_enabled) lcd_status(g_codec_ready ? COL_GREEN : COL_RED);
}

// ---- SLIDE: BLE keyboard screen -------------------------------------
static uint32_t ble_screen_tick(bool first)
{
    static bool last_up = false, force = true;
    static int last_st = -1;
    if (first) force = true;
    // Pairing in progress: leave the passkey up until encryption succeeds (state
    // 61), fails (98) or 60 s pass.
    if (g_passkey_hold_until != 0) {
        int s = ble_presenter_state();
        bool expired = (int32_t)(xTaskGetTickCount() - g_passkey_hold_until) >= 0;
        if (s == 61 || s == 98 || expired) {
            g_passkey_hold_until = 0;
            lcd_clear_locked();
            force = true;
        } else {
            return VAD_FRAME_MS;
        }
    }
    bool up = ble_presenter_connected();
    int st = ble_presenter_state();
    if (force || up != last_up || st != last_st) {
        force = false; last_up = up; last_st = st;
        lcd_draw_presenter();
    }
    return VAD_FRAME_MS;
}
static uint32_t slide_tick(bool first)   { return ble_screen_tick(first); }
static void slide_front_up(uint32_t held, bool is_long)   { (void)held; send_keys(true, true, is_long); }
static void slide_side_down(void)                         // side button = previous slide
{
    ESP_LOGI(TAG, "side button (prev slide)");
    if (!ble_presenter_send_key(HID_KEY_LEFT_ARROW)) hid_send_tap(0, HID_KEY_LEFT_ARROW);
}

// Put down while a take is running: the screen already says so; one short beep as well, once the
// stick has been flat for half a second (the sensor flickers while it is being put down).
// The take is muted while flat (same rule as the USB microphone) and carries on when picked up.
static void flat_warn(bool recording)
{
    static TickType_t since = 0;
    static bool warned = false;
    if (!(recording && vox_flat_muted())) { since = 0; warned = false; return; }
    TickType_t now = xTaskGetTickCount();
    if (!since) since = now ? now : 1;
    if (!warned && (int32_t)(now - since) >= (int32_t)pdMS_TO_TICKS(500)) { warned = true; beep_play(1); }
}

// ---- WHISPER / NOTE: hold the front button and talk ------------------------------
static uint32_t voice_tick(bool first, bool note)
{
    static int last_key = -1;
    static int last_ui = -1, last_seq = -1;
    int ui = (int)btmic_ui_state();
    btmic_result_t res;
    btmic_result(&res);
    int key = ui * 100 + btmic_pending() + (note ? 10000 : 0) + (res.seq & 0x7F) * 100000 + (vox_flat_muted() ? 100000000 : 0);
    if (first) { last_ui = ui; last_seq = res.seq; }    // nothing to announce for what was already there
    if (!note && res.live && (ui != last_ui || res.seq != last_seq)) {
        if (ui == BTMIC_UI_KEPT) beep_ok();
        else if (ui == BTMIC_UI_ERR) beep_fail();
    }
    if (!note && ui == BTMIC_UI_UNSURE && last_ui != BTMIC_UI_UNSURE) beep_fail();
    if (!note) flat_warn(ui == BTMIC_UI_REC);
    last_ui = ui; last_seq = res.seq;
    if (first || key != last_key) {
        last_key = key;
        lcd_draw_btrec(ui, note);
    }
    return 50;
}
static uint32_t whisper_tick(bool first) { return voice_tick(first, false); }
static uint32_t note_tick(bool first)    { return voice_tick(first, true); }
static int  voice_activity(void)
{
    btmic_result_t res;
    btmic_result(&res);
    return (int)btmic_ui_state() * 100 + btmic_pending() + (res.seq & 0x7F) * 100000 + (vox_flat_muted() ? 100000000 : 0);
}
static void whisper_front_down(void)                    // live: needs the Mac listening; not while lying flat
{
    if (vox_flat_muted()) { beep_play(2); return; }
    btmic_start(false);
}
static void note_front_down(void)        { btmic_start(true); }    // stored on the stick
static void voice_front_up(uint32_t held, bool is_long) { (void)held; (void)is_long; btmic_stop(); }
static void voice_side_down(void)        { if (!btmic_recording()) enter_app(NULL); }


// ---- WIFI: WHISPER over Wi-Fi on the local network (wifimic.c) -----------------------------
static void icon_wifi(int x, int y, uint16_t fg, uint16_t bg)       // three arcs over a dot
{
    (void)bg;
    for (int k = 0; k < 3; k++) {
        int r = 6 + k * 6, cx = x + 14, cy = y + 24;
        lcd_draw_thick_line(cx - r, cy - r, cx, cy - r - r / 2, 2, fg);
        lcd_draw_thick_line(cx, cy - r - r / 2, cx + r, cy - r, 2, fg);
    }
    lcd_fill_rect(x + 12, y + 22, x + 17, y + 27, fg);
}
// What the screen shows changes with the state, a new result, the picture and the "earlier take failed" note.
static int wifi_key(int ui, const wifimic_result_t *r, bool line)
{
    return ui + 100 * (r->seq & 0xFF) + 100000 * (line ? 1 : 0) + 200000 * (r->prev_fail ? 1 : 0) + 400000 * (vox_flat_muted() ? 1 : 0);
}
static uint32_t wifi_tick(bool first)
{
    static int last_key = -1, last_ui = -1, last_seq = -1;
    static bool last_prev_fail = false;
    int ui = (int)wifimic_ui_state();
    wifimic_result_t res;
    wifimic_result(&res);
    const uint8_t *bits;
    int lw, lh;
    int key = wifi_key(ui, &res, wifimic_line(&bits, &lw, &lh));
    if (first) { last_ui = ui; last_seq = res.seq; last_prev_fail = res.prev_fail; }   // do not announce what was already there
    if (ui != last_ui || res.seq != last_seq) {
        if (ui == WIFIMIC_UI_KEPT) beep_ok();
        else if (ui == WIFIMIC_UI_ERR || ui == WIFIMIC_UI_UNSURE) beep_fail();
        else if (res.prev_fail && !last_prev_fail) beep_fail();    // an earlier take failed and its answer came late
    }
    last_ui = ui; last_seq = res.seq; last_prev_fail = res.prev_fail;
    flat_warn(ui == WIFIMIC_UI_REC);
    if (first || key != last_key) {
        last_key = key;
        lcd_draw_wifimic(ui);
    }
    return 100;
}
static int  wifi_activity(void)
{
    wifimic_result_t res;
    wifimic_result(&res);
    const uint8_t *bits;
    int lw, lh;
    return wifi_key((int)wifimic_ui_state(), &res, wifimic_line(&bits, &lw, &lh));
}
static void wifi_leave(void)             { wifimic_wipe_line(); }
static void wifi_enter(void)             { wifimic_enter(); }
// One tap starts, the next tap stops and sends (like Ctrl+F12 with the USB microphone).
static bool s_wifi_tap_stopped = false;       // this press ended a recording; it is not a long press
static void wifi_front_down(void)
{
    s_wifi_tap_stopped = false;
    if (wifimic_recording()) { wifimic_stop(); s_wifi_tap_stopped = true; }
    else wifimic_start();
}
static void wifi_front_up(uint32_t held, bool is_long)
{
    (void)is_long;
    if (s_wifi_tap_stopped || wifimic_recording()) return;
    wifimic_ui_t ui = wifimic_ui_state();
    // No link (or a fresh stick): holding the front button for 3 s opens the setup hotspot.
    if (held >= 3000 && ui != WIFIMIC_UI_READY && ui != WIFIMIC_UI_BUSY && ui != WIFIMIC_UI_SETUP)
        wifimic_request_setup();
}
static void wifi_side_down(void)         { if (!wifimic_recording()) enter_app(NULL); }

static const app_t app_usb_mic = {
    .name = "USB MIC", .name_zh = "USB麥克風", .desc_zh = "當電腦的麥克風", .color = COL_CYAN, .icon = icon_mic,
    .flags = APP_NO_SLEEP | APP_USB_MIC | APP_HOLD_EXITS,
    .tick = usb_mic_tick, .front_down = usb_mic_front_down, .front_up = usb_mic_front_up,
};
static const app_t app_whisper = {
    .name = "WHISPER", .name_zh = "即時聽寫", .desc_zh = "邊說邊貼上", .color = COL_MAGENTA, .icon = icon_whisper,
    .flags = APP_BLE,
    .tick = whisper_tick, .activity_key = voice_activity,
    .front_down = whisper_front_down, .front_up = voice_front_up, .side_down = voice_side_down,
};
static const app_t app_note = {
    .name = "NOTE", .name_zh = "語音筆記", .desc_zh = "沒電腦也能錄", .color = COL_YELLOW, .icon = icon_note,
    .flags = APP_BLE | APP_SYNC | APP_MAINT,
    .tick = note_tick, .activity_key = voice_activity,
    .front_down = note_front_down, .front_up = voice_front_up, .side_down = voice_side_down,
};
const app_t app_slide = {
    .name = "SLIDE", .name_zh = "簡報翻頁", .desc_zh = "藍牙翻頁筆", .color = COL_ORANGE, .icon = icon_slide,
    .flags = APP_NO_SLEEP | APP_BLE | APP_HOLD_EXITS,
    .tick = slide_tick, .front_up = slide_front_up, .side_down = slide_side_down,
};

static const app_t app_diag = {
    .name = "DIAG", .name_zh = "狀態", .desc_zh = "診斷與配對", .color = COL_RED, .icon = icon_diag,
    .flags = APP_BLE,                                      // BLE up so LINK and UPLOAD mean something
    .tick = diag_tick, .front_down = diag_front_down, .front_up = diag_front_up,
};

static const app_t app_wifi = {
    .name = "WIFI", .name_zh = "Wi-Fi聽寫", .desc_zh = "經Wi-Fi貼到電腦", .color = COL_GREEN, .icon = icon_wifi,
    .flags = APP_NO_SLEEP,
    .enter = wifi_enter, .leave = wifi_leave, .tick = wifi_tick, .activity_key = wifi_activity,
    .front_down = wifi_front_down, .front_up = wifi_front_up, .side_down = wifi_side_down,
};

static const app_t *const k_apps[] = { &app_usb_mic, &app_whisper, &app_wifi, &app_note, &app_slide, &app_timer, &app_diag };
const app_t *launcher_app(int i)  { return k_apps[i]; }
int          launcher_count(void) { return (int)(sizeof(k_apps) / sizeof(k_apps[0])); }
