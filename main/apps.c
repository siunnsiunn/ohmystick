// Part of the launcher firmware; shared declarations are in vox_internal.h.
#include "vox_internal.h"
#include "talk.h"

// =========================================================================
// Launcher apps. To add one: write its callbacks (here or in its own file),
// define an app_t, and add it to k_main or k_tools below. See launcher.h.
// =========================================================================
vox_config_wire_t g_press_cfg;          // config snapshot taken when BtnA went down

static void icon_mic(int x, int y, uint16_t fg, uint16_t bg)       { (void)bg; lcd_icon_mic(x, y, fg); }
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

static void icon_tools(int x, int y, uint16_t fg, uint16_t bg)     // four squares, one of them hollow
{
    for (int k = 0; k < 4; k++) {
        int px = x + 2 + (k & 1) * 13, py = y + 2 + (k >> 1) * 13;
        lcd_fill_rect(px, py, px + 11, py + 11, fg);
        if (k == 3) lcd_fill_rect(px + 3, py + 3, px + 8, py + 8, bg);
    }
}
static void icon_back(int x, int y, uint16_t fg, uint16_t bg)      // arrow to the left
{
    (void)bg;
    lcd_draw_thick_line(x + 5, y + 14, x + 25, y + 14, 3, fg);
    lcd_draw_thick_line(x + 4, y + 14, x + 13, y + 5, 3, fg);
    lcd_draw_thick_line(x + 4, y + 14, x + 13, y + 23, 3, fg);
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

// ---- what the screens show (view.c decides, screens.c draws) ----------------------------------
static bool s_note_wifi = false;        // the voice-note screen delivers over Wi-Fi

static void gather(view_in_t *in)
{
    static const uint8_t *bits;
    int w, h;
    memset(in, 0, sizeof(*in));
    in->bt = (int)btmic_ui_state();
    in->wf = (int)wifimic_ui_state();
    in->over_wifi = s_note_wifi;
    btmic_result(&in->btres);
    wifimic_result(&in->wfres);
    wifimic_info(&in->wfinfo);
    in->pending = btmic_pending();
    in->slots = inbox_slots();
    in->room = inbox_room();
    in->flat = vox_flat_muted();
    in->ble = ble_presenter_state();
    in->ble_up = ble_presenter_connected();
    in->ble_name = ble_presenter_name();
    in->pair = vox_pair_status(&w);
    if (in->pair == 2 && in->ble < 6 && vox_ble_bonded()) in->pair = 0;     // Bluetooth has not read its pairings yet
    in->picture = wifimic_line(&bits, &w, &h);
    in->codec_ready = g_codec_ready;
    in->usb_muted = g_uac_muted;
}

// A changing view wakes the screen.
static int view_key(void (*make)(const view_in_t *, view_t *))
{
    view_in_t in;
    view_t v;
    gather(&in);
    make(&in, &v);
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof(v); i++) h = (h ^ ((const uint8_t *)&v)[i]) * 16777619u;
    return (int)(h & 0x7FFFFFFF);
}

// ---- USB MIC: microphone + keys over the cable --------------------------------
static uint32_t usb_mic_tick(bool first)
{
    view_in_t in;
    view_t v;
    if (!g_vad_display_enabled) return VAD_FRAME_MS;
    gather(&in);
    view_usb(&in, &v);
    if (g_vad_level > g_mic_level) g_mic_level = g_vad_level;
    screen_show(&v, first);
    return VAD_FRAME_MS;
}
static void usb_mic_front_up(uint32_t held, bool is_long) { (void)held; send_keys(false, false, is_long); }

// ---- SLIDE: BLE keyboard screen -------------------------------------
static uint32_t slide_tick(bool first)
{
    // Pairing in progress: leave the passkey up until encryption succeeds (state
    // 61), fails (98) or 60 s pass.
    if (g_passkey_hold_until != 0) {
        int s = ble_presenter_state();
        if (s != 61 && s != 98 && (int32_t)(xTaskGetTickCount() - g_passkey_hold_until) < 0) return VAD_FRAME_MS;
        g_passkey_hold_until = 0;
        first = true;
    }
    view_in_t in;
    view_t v;
    gather(&in);
    view_slide(&in, &v);
    screen_show(&v, first);
    return VAD_FRAME_MS;
}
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

// ---- the three voice screens: one way to talk (talk.h) ------------------------------
static talk_t s_talk;

static bool voice_recording(void) { return btmic_recording() || wifimic_recording(); }
static void voice_stop(void)      { btmic_stop(); wifimic_stop(); }

static void voice_front_down(bool (*begin)(void))
{
    talk_do_t d = talk_down(&s_talk, voice_recording());
    if (d == TALK_STOP) voice_stop();
    else if (d == TALK_START) begin();
}
static void voice_front_up(uint32_t held, bool is_long)
{
    (void)is_long;
    if (talk_up(&s_talk, held, voice_recording()) == TALK_STOP) voice_stop();
}
static void voice_side_down(void) { if (!voice_recording()) enter_app(NULL); }

static uint32_t voice_show(void (*make)(const view_in_t *, view_t *), bool first)
{
    view_in_t in;
    view_t v;
    gather(&in);
    make(&in, &v);
    screen_show(&v, first);
    return v.meter ? 80 : 100;
}

// ---- dictation over Bluetooth, and voice notes ----------------------------------------
static uint32_t whisper_tick(bool first)
{
    static int last_ui = -1, last_seq = -1;
    int ui = (int)btmic_ui_state();
    btmic_result_t res;
    btmic_result(&res);
    if (first) { last_ui = ui; last_seq = res.seq; }    // nothing to announce for what was already there
    if (res.live && (ui != last_ui || res.seq != last_seq)) {
        if (ui == BTMIC_UI_KEPT) beep_ok();
        else if (ui == BTMIC_UI_ERR) beep_fail();
    }
    if (ui == BTMIC_UI_UNSURE && last_ui != BTMIC_UI_UNSURE) beep_fail();
    flat_warn(ui == BTMIC_UI_REC);
    last_ui = ui; last_seq = res.seq;
    return voice_show(view_live, first);
}
static uint32_t note_tick(bool first)    { return voice_show(view_note, first); }
static int  whisper_activity(void)       { return view_key(view_live); }
static int  note_activity(void)          { return view_key(view_note); }

static bool live_begin(void)                            // dictation: not while lying flat; without a Mac it becomes a note
{
    if (vox_flat_muted()) { beep_play(2); return false; }
    return btmic_start(false);
}
static bool note_begin(void)             { return btmic_start(true); }     // stored on the stick
static void whisper_front_down(void)     { voice_front_down(live_begin); }
static void note_front_down(void)        { voice_front_down(note_begin); }

// Notes go out over the link this stick was set up with: the paired computer if there is one,
// otherwise Wi-Fi if that has been set up, otherwise Bluetooth waits to be paired.
static void note_enter(void)
{
    s_note_wifi = !vox_ble_bonded() && wifimic_configured();
    if (s_note_wifi) wifimic_enter(); else ble_presenter_start_async();
}

// ---- dictation over Wi-Fi on the local network (wifimic.c) -----------------------------
static uint32_t wifi_tick(bool first)
{
    static int last_ui = -1, last_seq = -1;
    static bool last_prev_fail = false;
    int ui = (int)wifimic_ui_state();
    wifimic_result_t res;
    wifimic_result(&res);
    if (first) { last_ui = ui; last_seq = res.seq; last_prev_fail = res.prev_fail; }   // do not announce what was already there
    if (ui != last_ui || res.seq != last_seq) {
        if (ui == WIFIMIC_UI_KEPT) beep_ok();
        else if (ui == WIFIMIC_UI_ERR || ui == WIFIMIC_UI_UNSURE) beep_fail();
        else if (res.prev_fail && !last_prev_fail) beep_fail();    // an earlier take failed and its answer came late
    }
    last_ui = ui; last_seq = res.seq; last_prev_fail = res.prev_fail;
    flat_warn(ui == WIFIMIC_UI_REC);
    return voice_show(view_wifi, first);
}
static int  wifi_activity(void)          { return view_key(view_wifi); }
static bool wifi_begin(void)
{
    wifimic_ui_t ui = wifimic_ui_state();
    if (ui == WIFIMIC_UI_SETUP || ui == WIFIMIC_UI_SAVED) return false;
    if (vox_flat_muted()) { beep_play(2); return false; }
    return wifimic_start() || btmic_start(true);         // no computer right now: keep it as a note
}
static void wifi_front_down(void)        { voice_front_down(wifi_begin); }
extern const app_t app_setup;
static void wifi_side_down(void)
{
    view_in_t in;
    if (voice_recording()) return;
    gather(&in);
    enter_app(view_wifi_needs_setup(&in) ? &app_setup : NULL);      // wrong settings: straight to where they are changed
}

// ---- Wi-Fi settings: asks first, because the stick restarts ---------------------------------
static uint32_t setup_tick(bool first)
{
    view_in_t in;
    view_t v;
    if (first) wifimic_configured();                     // reads the saved network name
    gather(&in);
    view_setup(&in, &v);
    screen_show(&v, first);
    return 200;
}
static void setup_front_up(uint32_t held, bool is_long) { (void)held; (void)is_long; wifimic_request_setup(); }

// ---- the tables ---------------------------------------------------------------------
static const app_t app_note = {
    .name = "NOTE", .name_zh = "語音筆記", .desc_zh = "沒有電腦也能錄", .icon = lcd_icon_record,
    .flags = APP_SYNC | APP_MAINT,
    .enter = note_enter, .tick = note_tick, .activity_key = note_activity,
    .front_down = note_front_down, .front_up = voice_front_up, .side_down = voice_side_down,
};
static const app_t app_whisper = {
    .name = "WHISPER", .name_zh = "藍牙聽寫", .desc_zh = "說完貼到 Mac 游標處", .icon = icon_whisper,
    .flags = APP_BLE | APP_SYNC,
    .tick = whisper_tick, .activity_key = whisper_activity,
    .front_down = whisper_front_down, .front_up = voice_front_up, .side_down = voice_side_down,
};
static const app_t app_wifi = {
    .name = "WIFI", .name_zh = "Wi-Fi聽寫", .desc_zh = "說完貼到電腦游標處", .icon = lcd_icon_wifi,
    .flags = APP_NO_SLEEP | APP_SYNC,
    .enter = wifimic_enter, .leave = wifimic_wipe_line, .tick = wifi_tick, .activity_key = wifi_activity,
    .front_down = wifi_front_down, .front_up = voice_front_up, .side_down = wifi_side_down,
};
static const app_t app_diag = {
    .name = "DIAG", .name_zh = "狀態", .desc_zh = "連線 電量 配對", .icon = icon_diag,
    .flags = APP_BLE | APP_SYNC,                           // BLE up so the link and the pairing mean something
    .tick = diag_tick, .front_down = diag_front_down, .front_up = diag_front_up,
};
static const app_t app_tools = {
    .name = "TOOLS", .name_zh = "工具", .desc_zh = "麥克風 翻頁 沙漏 設定", .icon = icon_tools, .flags = APP_FOLDER,
};
const app_t app_setup = {
    .name = "SETUP", .name_zh = "Wi-Fi設定", .desc_zh = "用手機掃碼設定", .icon = lcd_icon_wifi,
    .flags = APP_MAINT, .tick = setup_tick, .front_up = setup_front_up,
};
static const app_t app_usb_mic = {
    .name = "USB MIC", .name_zh = "USB麥克風", .desc_zh = "當電腦的麥克風", .icon = icon_mic,
    .flags = APP_NO_SLEEP | APP_USB_MIC | APP_HOLD_EXITS,
    .tick = usb_mic_tick, .front_up = usb_mic_front_up,
};
const app_t app_slide = {
    .name = "SLIDE", .name_zh = "簡報翻頁", .desc_zh = "藍牙翻頁筆", .icon = icon_slide,
    .flags = APP_NO_SLEEP | APP_BLE | APP_HOLD_EXITS,
    .tick = slide_tick, .front_up = slide_front_up, .side_down = slide_side_down,
};
static const app_t app_back = {
    .name = "BACK", .name_zh = "返回", .desc_zh = "回到主選單", .icon = icon_back, .flags = APP_FOLDER,
};

static const app_t *const k_main[]  = { &app_note, &app_whisper, &app_wifi, &app_diag, &app_tools };
static const app_t *const k_tools[] = { &app_setup, &app_usb_mic, &app_slide, &app_timer, &app_back };
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
const app_t *launcher_app(int i)  { return g_menu_tools ? k_tools[i] : k_main[i]; }
int          launcher_count(void) { return g_menu_tools ? COUNT(k_tools) : COUNT(k_main); }

void launcher_open(int i)
{
    if (i < 0 || i >= launcher_count()) i = 0;
    const app_t *a = launcher_app(i);
    if (!(a->flags & APP_FOLDER)) { enter_app(a); return; }
    bool tools = !g_menu_tools;
    g_menu_sel = tools ? 0 : COUNT(k_main) - 1;          // back on the entry that led here
    g_menu_tools = tools;
}

const app_t *launcher_home(void)
{
    if (!wifimic_open_at_boot()) return &app_note;       // ready to record, whatever is connected
    for (int i = 0; i < COUNT(k_main); i++) if (k_main[i] == &app_wifi) g_menu_sel = i;
    return &app_wifi;
}
