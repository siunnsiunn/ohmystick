// Part of the launcher firmware; shared declarations are in vox_internal.h.
#include "vox_internal.h"
#include "wifimic.h"
#include "stick_msg.h"
#include "inbox.h"
#include "setup_util.h"
#include "take.h"

#include <errno.h>
#include <string.h>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "lwip/netdb.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "lwip/sockets.h"
#include "nvs.h"

// =========================================================================
// WIFI — WHISPER over Wi-Fi, direct TCP on the local network (docs/WIFI-PLAN.md, appendix).
//
// Settings (Wi-Fi name and password, pairing key) are typed on a phone: with nothing saved the stick
// opens a WPA2 hotspot, shows it as a QR code, and the phone opens the form by itself (captive
// portal; also at 192.168.4.1). Saving restarts the stick into this app. The computer is found by a
// broadcast (setup_util.h); an address can still be typed where broadcasts are blocked.
//
// A live take is streamed from its copy in RAM (take.h), so a weak link delays it but never cuts it;
// if it does not get through it becomes a stored note. Stored notes go out whenever the link is idle,
// to a computer that says it files them instead of pasting them (PEER_STORES).
//
// Wire format on the TCP connection to winvoice (both directions little-endian):
//   stick -> PC: u16 length, then one docs/BT-MIC.md frame (start / audio / end)
//   PC -> stick: 4 bytes 'C', status, session lo, session hi
//                (status as BT-MIC ctrl_rx: 1 BUSY, 2 DONE, 3 ERR, 5 PING)
//                6 bytes 'R' (result + count of the day) and 'L' (first line as a picture), see
//                stick_msg.h; the PC sends them only when byte 11 of our frames says we understand.
// =========================================================================
static const char *WTAG = "wifimic";

#define NVS_NS            "wifimic"
#define DEFAULT_PORT      47100
#define PSK_MIN_LEN       12
#define SAMPLES_PER_FRAME 320                // 20 ms at 16 kHz
#define HEADER_LEN        12
#define FRAME_LEN         (HEADER_LEN + SAMPLES_PER_FRAME / 2)
#define PEER_ALIVE_MS     6000               // no PING from the PC for this long = no link
#define STATUS_HOLD_MS    3000
#define BUSY_HOLD_MS      60000

enum { TYPE_AUDIO = 1, TYPE_END = 2, TYPE_START = 3 };
enum { CTRL_BUSY = 1, CTRL_DONE = 2, CTRL_ERR = 3, CTRL_PING = 5, CTRL_RETRY = 6, CTRL_UNSURE = 0x20 };   // UNSURE: ours, never on the wire
#define PEER_STORES       0x0001             // in the session field of a PING: files stored notes, does not paste them
#define NOTE_SESSION      0x8000             // stored notes use the upper half of the session numbers
#define FLAG_OFFLINE      0x01               // frame header byte 7: a stored note
#define SEND_STALL_MS     5000               // nothing accepted for this long: the link is gone
#define NOTE_WAIT_MS      90000
#define NOTE_MAX_MS       900000
#define NOTE_RETRY_MS     5000
#define KEPT_HOLD_MS      5000
#define FAIL_HOLD_MS      6000
#define LINE_HOLD_MS      8000
#define PREV_FAIL_MS      10000

typedef struct {
    char     ssid[33];
    char     pass[65];
    char     psk[65];                        // pairing key, the same text as wifi_key in winvoice.ini
    char     host[64];                       // PC: LAN IPv4 address or host name
    uint16_t port;
} wcfg_t;

static wcfg_t            s_cfg;
static TaskHandle_t      s_task = NULL;
static EventGroupHandle_t s_ev = NULL;
#define EV_GOT_IP        BIT0
static volatile wifimic_ui_t s_base = WIFIMIC_UI_OFF;   // link state, set by the task
static volatile bool     s_recording = false;
static volatile uint8_t  s_ctrl = 0;
static volatile TickType_t s_ctrl_until = 0;
static volatile TickType_t s_last_ping = 0;
// What the PC said about the last take (stick_msg.h). Text itself never reaches the stick in
// any form but the optional picture of the first line, which lives in RAM only.
static volatile uint8_t  s_res = 0;               // OUT_*, 0 = no result for s_session yet
static volatile uint16_t s_res_count = 0;
static volatile uint16_t s_res_sess = 0;
static volatile uint8_t  s_res_seq = 0;           // changes with every new result (the screen redraws on it)
static uint16_t          s_prev_session = 0;
static volatile bool     s_prev_failed = false;   // the take before this one failed
static volatile TickType_t s_prev_fail_until = 0;
static volatile bool     s_take_flat = false;     // the last take was lying flat (muted)
static uint8_t           s_line[LINE_MAX_W / 8 * LINE_MAX_H];
static volatile uint8_t  s_line_w = 0, s_line_h = 0;
static volatile bool     s_line_ok = false;
static volatile TickType_t s_line_until = 0;
static uint16_t          s_session = 0;
static char              s_ap_ssid[33];
static char              s_ap_pass[17];
static volatile uint8_t  s_wifi_reason = 0;        // last disconnect reason (esp_wifi_types.h), 0 = none
static volatile uint16_t s_peer_caps = 0;         // what the computer said in its last PING
static volatile bool     s_uploading = false;     // a stored note is on its way or waiting for its answer
static int               s_note_slot = -1;        // its slot in the store, claimed
static uint16_t          s_note_sess = NOTE_SESSION;
static TickType_t        s_note_start = 0, s_note_until = 0, s_note_retry_at = 0;
static bool              s_note_sent = false;
static char              s_found[16];             // address the computer answered from, "" = not looked for yet
static uint16_t          s_found_port = 0;
static bool              s_configured = false;
#define MAX_SCAN 16
static wifi_ap_record_t  s_scan[MAX_SCAN];          // networks seen when the setup hotspot opened
static uint16_t          s_scan_n = 0;

// ---- settings ----------------------------------------------------------------
static void get_str(nvs_handle_t h, const char *k, char *out, size_t n)
{
    size_t len = n;
    if (nvs_get_str(h, k, out, &len) != ESP_OK) out[0] = '\0';
}

static bool cfg_load(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.port = DEFAULT_PORT;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    get_str(h, "ssid", s_cfg.ssid, sizeof(s_cfg.ssid));
    get_str(h, "pass", s_cfg.pass, sizeof(s_cfg.pass));
    get_str(h, "psk", s_cfg.psk, sizeof(s_cfg.psk));
    get_str(h, "host", s_cfg.host, sizeof(s_cfg.host));
    uint16_t port;
    if (nvs_get_u16(h, "port", &port) == ESP_OK && port) s_cfg.port = port;
    nvs_close(h);
    return s_cfg.ssid[0] && strlen(s_cfg.psk) >= PSK_MIN_LEN;   // no address: the computer is looked for
}

static bool setup_flag(bool clear)
{
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    nvs_get_u8(h, "setup", &v);
    if (clear && v) { nvs_erase_key(h, "setup"); nvs_commit(h); }
    nvs_close(h);
    return v != 0;
}

static void set_flag(const char *key)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, key, 1);
    nvs_commit(h);
    nvs_close(h);
}

// Takes that only live in RAM go to flash before the stick restarts.
static volatile uint8_t s_leaving = 0;         // 1 saving takes, 2 the store has no room for them
static void setup_restart_task(void *arg)
{
    (void)arg;
    take_link_lost(TAKE_BLE);
    take_link_lost(TAKE_WIFI);
    for (int i = 0; i < 100 && take_flush_pending(); i++) vTaskDelay(pdMS_TO_TICKS(100));   // the recording task writes them
    if (take_flush_pending()) {
        ESP_LOGW(WTAG, "not restarting: a take has no place in the store yet");
        s_leaving = 2;
        vTaskDelete(NULL);
        return;
    }
    set_flag("setup");
    set_flag("open");                          // come back to this app, not to the start screen
    ESP_LOGW(WTAG, "restarting into the setup hotspot");
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
}

void wifimic_request_setup(void)
{
    if (s_leaving == 1) return;
    s_leaving = 1;
    if (xTaskCreate(setup_restart_task, "wm_setup", 3072, NULL, 4, NULL) != pdPASS) s_leaving = 0;
}

bool wifimic_open_at_boot(void)
{
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    nvs_get_u8(h, "open", &v);
    if (v) { nvs_erase_key(h, "open"); nvs_commit(h); }
    nvs_close(h);
    return v != 0;
}

bool wifimic_configured(void)
{
    if (!s_task) s_configured = cfg_load();
    return s_configured;
}

// ---- Wi-Fi ---------------------------------------------------------------------
static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_ev, EV_GOT_IP);
        s_wifi_reason = ((wifi_event_sta_disconnected_t *)data)->reason;
        ESP_LOGW(WTAG, "wifi disconnected, reason %d", s_wifi_reason);
        esp_wifi_connect();                    // the driver paces its own retries
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(WTAG, "wifi up, ip " IPSTR, IP2STR(&((ip_event_got_ip_t *)data)->ip_info.ip));
        s_wifi_reason = 0;
        xEventGroupSetBits(s_ev, EV_GOT_IP);
    }
}

static bool wifi_base_init(void)
{
    esp_err_t e = esp_netif_init();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&cfg) != ESP_OK) return false;
    esp_wifi_set_storage(WIFI_STORAGE_RAM);   // our own NVS namespace holds the settings
    return true;
}

static bool wifi_sta_start(void)
{
    esp_netif_create_default_wifi_sta();
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL, NULL);
    wifi_config_t wc = { 0 };
    strncpy((char *)wc.sta.ssid, s_cfg.ssid, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, s_cfg.pass, sizeof(wc.sta.password) - 1);
    // Accept WPA/WPA2/WPA3 personal (phone hotspots and older routers vary).
    wc.sta.threshold.authmode = s_cfg.pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;        // pick the strongest AP with this name
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) return false;
    if (esp_wifi_set_config(WIFI_IF_STA, &wc) != ESP_OK) return false;
    if (esp_wifi_start() != ESP_OK) return false;
    // Power save delays every packet by up to a DTIM interval; audio wants low latency. With Bluetooth
    // running as well the two radios share the antenna, which needs modem sleep.
    esp_wifi_set_ps(ble_presenter_state() != 0 ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
    return true;
}

// ---- setup hotspot and form -----------------------------------------------------
static const char k_form_head[] =
    "<!doctype html><html lang=zh-Hant><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>錄音棒設定</title><style>"
    ":root{color-scheme:light dark;--a:#0b8f84;--b:#d23b30}"
    "body{font:16px/1.6 system-ui,sans-serif;margin:0 auto;padding:24px 20px 48px;max-width:440px}"
    "h1{font-size:22px;margin:0 0 4px}p{margin:0 0 16px}label{display:block;margin:20px 0 6px;font-weight:600}"
    "input,select{width:100%;font-size:17px;padding:12px;box-sizing:border-box;border:1px solid #8a8f98;border-radius:10px;background:transparent;color:inherit}"
    "button{width:100%;margin-top:28px;font-size:18px;font-weight:600;padding:14px;border:0;border-radius:10px;background:var(--a);color:#fff}"
    "small{display:block;margin-top:6px;opacity:.75}.e{color:var(--b);font-weight:600}summary{margin-top:24px}"
    "code{font-size:18px;user-select:all}</style>";

static void html_escape(httpd_req_t *req, const char *s)
{
    char buf[8];
    for (; *s; s++) {
        if (*s == '"' || *s == '<' || *s == '>' || *s == '&') {
            snprintf(buf, sizeof(buf), "&#%d;", *s);
            httpd_resp_sendstr_chunk(req, buf);
        } else {
            httpd_resp_send_chunk(req, s, 1);
        }
    }
}

static void new_key(char out[17])
{
    static const char abc[] = "abcdefghjkmnpqrstuvwxyz23456789";     // nothing that is easily misread
    for (int i = 0; i < 16; i++) out[i] = abc[esp_random() % (sizeof(abc) - 1)];
    out[16] = '\0';
}

static char s_new_key[17];                     // offered when no key is saved yet, the same one until it is used

static void send_form(httpd_req_t *req, const wcfg_t *c, const char *error)
{
    char port[8];
    snprintf(port, sizeof(port), "%u", (unsigned)c->port);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, k_form_head);
    httpd_resp_sendstr_chunk(req, "<h1>連接 Wi-Fi</h1><p>填好後錄音棒會自己重新開機並連線。</p>");
    if (error) {
        httpd_resp_sendstr_chunk(req, "<p class=e>");
        httpd_resp_sendstr_chunk(req, error);
        httpd_resp_sendstr_chunk(req, "</p>");
    }
    httpd_resp_sendstr_chunk(req, "<form method=post action=/save><label for=s>Wi-Fi 名稱</label>"
        "<input id=s name=ssid list=nets required maxlength=32 autocapitalize=off autocorrect=off value=\"");
    html_escape(req, c->ssid);
    httpd_resp_sendstr_chunk(req, "\"><datalist id=nets>");
    for (int i = 0; i < s_scan_n; i++) {
        if (!s_scan[i].ssid[0]) continue;
        httpd_resp_sendstr_chunk(req, "<option value=\"");
        html_escape(req, (const char *)s_scan[i].ssid);
        httpd_resp_sendstr_chunk(req, "\">");
    }
    httpd_resp_sendstr_chunk(req, "</datalist><small>");
    int seen = 0;
    for (int i = 0; i < s_scan_n; i++) {
        if (!s_scan[i].ssid[0]) continue;
        httpd_resp_sendstr_chunk(req, seen++ ? "、" : "附近收得到：");
        html_escape(req, (const char *)s_scan[i].ssid);
    }
    httpd_resp_sendstr_chunk(req, seen ? "。只能用 2.4 GHz，不在這裡的連不上。" : "附近沒有收到 2.4 GHz 的 Wi-Fi。");
    httpd_resp_sendstr_chunk(req, "</small><label for=p>Wi-Fi 密碼</label><input id=p name=pass type=password maxlength=63>");
    if (s_cfg.pass[0]) httpd_resp_sendstr_chunk(req, "<small>同一個 Wi-Fi 留空就沿用原本的密碼。</small>");
    httpd_resp_sendstr_chunk(req, "<label for=k>配對碼</label><input id=k name=psk maxlength=64 autocapitalize=off autocorrect=off spellcheck=false value=\"");
    if (strlen(c->psk) < PSK_MIN_LEN) {
        if (!s_new_key[0]) new_key(s_new_key);
        httpd_resp_sendstr_chunk(req, s_new_key);
        httpd_resp_sendstr_chunk(req, "\"><small>已幫你產生一組。把同一組填進電腦的接收程式，錄音只會交給知道這組碼的電腦。</small>");
    } else {
        httpd_resp_sendstr_chunk(req, "\"><small>留空就沿用原本的配對碼。要和電腦的接收程式一樣，至少 12 個字。</small>");
    }
    httpd_resp_sendstr_chunk(req, "<details");
    if (c->host[0]) httpd_resp_sendstr_chunk(req, " open");
    httpd_resp_sendstr_chunk(req, "><summary>找不到電腦時才需要填</summary>"
        "<label for=h>電腦的區網位址</label><input id=h name=host maxlength=63 placeholder=\"留空就自動尋找\" value=\"");
    html_escape(req, c->host);
    httpd_resp_sendstr_chunk(req, "\"><label for=o>埠號</label><input id=o name=port inputmode=numeric value=\"");
    httpd_resp_sendstr_chunk(req, port);
    httpd_resp_sendstr_chunk(req, "\"></details><button>儲存並連線</button></form>");
    httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t form_get(httpd_req_t *req) { send_form(req, &s_cfg, NULL); return ESP_OK; }

// Phones ask for well-known pages to see whether a network has a sign-in page: send them to the form.
static esp_err_t form_redirect(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_sendstr(req, "redirect");       // iOS wants a body
    return ESP_OK;
}

static void dns_task(void *arg)
{
    (void)arg;
    static const uint8_t ip[4] = { 192, 168, 4, 1 };
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        ESP_LOGW(WTAG, "no captive portal: the form is at 192.168.4.1 only");
        if (fd >= 0) close(fd);
        vTaskDelete(NULL);
        return;
    }
    static uint8_t q[256], r[256 + 16];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(fd, q, sizeof(q), 0, (struct sockaddr *)&from, &fl);
        if (n <= 0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        size_t m = setup_dns_reply(q, (size_t)n, ip, r, sizeof(r));
        if (m) sendto(fd, r, m, 0, (struct sockaddr *)&from, fl);
    }
}

static void restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static esp_err_t form_post(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > 1024) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad form");
        return ESP_FAIL;
    }
    char body[1025];
    int got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, body + got, req->content_len - got);
        if (r <= 0) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "read failed"); return ESP_FAIL; }
        got += r;
    }
    body[got] = '\0';

    wcfg_t c = s_cfg;                         // empty password / key fields keep the saved ones
    char tmp[128], port[8];
    form_field(body, "ssid", c.ssid, sizeof(c.ssid));
    form_field(body, "pass", tmp, sizeof(c.pass));
    // Empty keeps the saved password, but only for the same network: another one without a password is open.
    if (tmp[0] || strcmp(c.ssid, s_cfg.ssid) != 0) strlcpy(c.pass, tmp, sizeof(c.pass));
    form_field(body, "psk", tmp, sizeof(tmp));
    if (tmp[0]) strlcpy(c.psk, tmp, sizeof(c.psk));
    form_field(body, "host", c.host, sizeof(c.host));
    form_field(body, "port", port, sizeof(port));
    int pv = atoi(port);
    c.port = (pv > 0 && pv < 65536) ? (uint16_t)pv : DEFAULT_PORT;

    static const char *const why[] = {
        [SETUP_NO_SSID]    = "請填 Wi-Fi 名稱。",
        [SETUP_SHORT_PASS] = "Wi-Fi 密碼至少 8 個字，請再確認一次。",
        [SETUP_SHORT_KEY]  = "配對碼至少要 12 個字。",
    };
    setup_err_t bad = setup_check(c.ssid, c.pass, c.psk);
    if (bad != SETUP_OK) { send_form(req, &c, why[bad]); return ESP_OK; }     // nothing was saved

    nvs_handle_t h;
    bool ok = nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK;
    if (ok) {
        ok = nvs_set_str(h, "ssid", c.ssid) == ESP_OK && nvs_set_str(h, "pass", c.pass) == ESP_OK &&
             nvs_set_str(h, "psk", c.psk) == ESP_OK && nvs_set_str(h, "host", c.host) == ESP_OK &&
             nvs_set_u16(h, "port", c.port) == ESP_OK;
        nvs_erase_key(h, "key");               // the Tailscale auth key from stage T, no longer used
        ok = ok && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, k_form_head);
    if (ok) {
        httpd_resp_sendstr_chunk(req, "<h1>已儲存</h1><p>錄音棒正在重新開機並連線，可以關掉這一頁了。</p>"
                                      "<p>電腦的接收程式請填同一組配對碼：<br><code>");
        html_escape(req, c.psk);
        httpd_resp_sendstr_chunk(req, "</code></p>");
    } else {
        httpd_resp_sendstr_chunk(req, "<h1>沒有存成功</h1><p class=e>設定沒有寫進錄音棒，請回上一頁再按一次儲存。</p>");
    }
    httpd_resp_sendstr_chunk(req, NULL);
    if (ok) {
        ESP_LOGI(WTAG, "settings saved (ssid %s, host %s:%u)", c.ssid, c.host, (unsigned)c.port);
        set_flag("open");
        s_base = WIFIMIC_UI_SAVED;
        xTaskCreate(restart_task, "wm_restart", 2048, NULL, 5, NULL);
    }
    return ESP_OK;
}

static void setup_mode(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "OHMYSTICK-%02X%02X", mac[4], mac[5]);
    // 16 characters from 16 symbols that are hard to confuse on the pixel font (no 0/O, 1/I/L,
    // 2/Z, 5/S, 8/B, U/V, A/R, D/Q): 64 bits, so a captured WPA2 handshake can not be cracked
    // offline. The pairing key is typed through this hotspot, which is why it must not be guessable.
    static const char alphabet[] = "CEFHJKMNPTWX3479";
    for (int i = 0; i < 16; i++) s_ap_pass[i] = alphabet[esp_random() % 16];
    s_ap_pass[16] = '\0';

    esp_netif_create_default_wifi_ap();
    wifi_config_t ap = { 0 };
    strlcpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = (uint8_t)strlen(s_ap_ssid);
    strlcpy((char *)ap.ap.password, s_ap_pass, sizeof(ap.ap.password));
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = 2;
    ap.ap.channel = 6;
    // AP+STA so the stick can list the networks it can actually hear (2.4 GHz only).
    esp_netif_create_default_wifi_sta();
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (esp_wifi_start() != ESP_OK) { ESP_LOGE(WTAG, "hotspot failed"); return; }
    if (esp_wifi_scan_start(NULL, true) == ESP_OK) {
        uint16_t n = MAX_SCAN;
        if (esp_wifi_scan_get_ap_records(&n, s_scan) == ESP_OK) s_scan_n = n;
        ESP_LOGI(WTAG, "scan: %u networks", (unsigned)s_scan_n);
    }

    httpd_handle_t srv = NULL;
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.stack_size = 6144;
    if (httpd_start(&srv, &hc) != ESP_OK) { ESP_LOGE(WTAG, "http server failed"); return; }
    const httpd_uri_t get = { .uri = "/", .method = HTTP_GET, .handler = form_get };
    const httpd_uri_t post = { .uri = "/save", .method = HTTP_POST, .handler = form_post };
    httpd_register_uri_handler(srv, &get);
    httpd_register_uri_handler(srv, &post);
    httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, form_redirect);
    xTaskCreate(dns_task, "wm_dns", 3072, NULL, 4, NULL);
    s_base = WIFIMIC_UI_SETUP;
    ESP_LOGI(WTAG, "setup hotspot %s up, form at http://192.168.4.1/", s_ap_ssid);
}

// ---- link to winvoice ---------------------------------------------------------------
static uint32_t now_ms(void) { return (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount()); }

static void fill_header(uint8_t *f, uint8_t type, uint16_t session, uint16_t seq, int pred, int idx, uint8_t flags)
{
    memset(f, 0, HEADER_LEN);
    f[0] = 1;
    f[1] = type;
    f[2] = session & 0xFF; f[3] = session >> 8;
    f[4] = seq & 0xFF;     f[5] = seq >> 8;
    f[6] = 1;                                  // codec: IMA ADPCM 16 kHz mono
    f[7] = flags;
    uint16_t p = (uint16_t)(int16_t)pred;
    f[8] = p & 0xFF; f[9] = p >> 8; f[10] = (uint8_t)idx;
    f[11] = CAPS_RESULT | CAPS_LINE;           // what we understand back (stick_msg.h)
}

// ---- TCP to winvoice (plain lwIP sockets; the encryption step wraps these) ----------
static int net_connect(const char *host, uint16_t port, int timeout_ms)
{
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo *res = NULL;
    char ps[8];
    snprintf(ps, sizeof(ps), "%u", (unsigned)port);
    if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) return -1;
    int fd = socket(res->ai_family, res->ai_socktype, 0);
    if (fd < 0) { freeaddrinfo(res); return -1; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc < 0 && errno == EINPROGRESS) {
        fd_set wf;
        FD_ZERO(&wf); FD_SET(fd, &wf);
        struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
        int err = 0;
        socklen_t el = sizeof(err);
        if (select(fd + 1, NULL, &wf, NULL, &tv) > 0 &&
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0) rc = 0;
        else { if (err) ESP_LOGW(WTAG, "connect failed, errno %d", err); rc = -1; }
    }
    if (rc < 0) { close(fd); return -1; }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

// Sends as much as the socket takes right now; -1 when the connection is broken.
static int net_send_some(int fd, const uint8_t *p, size_t n)
{
    int w = send(fd, p, n, 0);
    if (w >= 0) return w;
    return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
}

// Sends everything, waiting while the network is slow; false when it is broken or stalls.
static bool net_send(int fd, const uint8_t *p, size_t n)
{
    TickType_t last = xTaskGetTickCount();
    while (n) {
        int w = net_send_some(fd, p, n);
        if (w < 0) return false;
        if (w == 0) {
            if (xTaskGetTickCount() - last > pdMS_TO_TICKS(SEND_STALL_MS)) return false;
            vTaskDelay(1);
            continue;
        }
        last = xTaskGetTickCount();
        p += w; n -= (size_t)w;
    }
    return true;
}

// >0 bytes read, 0 nothing within the timeout, -1 connection closed or broken.
static int net_recv(int fd, uint8_t *buf, size_t n, int timeout_ms)
{
    fd_set rf;
    FD_ZERO(&rf); FD_SET(fd, &rf);
    struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
    int s = select(fd + 1, &rf, NULL, NULL, &tv);
    if (s < 0) return -1;
    if (s == 0) return 0;
    int r = recv(fd, buf, n, 0);
    if (r > 0) return r;
    if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return -1;                                 // 0 = the PC closed the connection
}

// ---- authenticated, encrypted link ---------------------------------------------------
// After connecting, both ends prove they know the pairing key (HMAC-SHA256, fresh random
// nonces from each side), then every message is one record: u16 length, AES-256-GCM
// ciphertext, 16-byte tag. One key per direction, nonce = 64-bit message counter, so
// replayed, reordered or altered records fail the tag check. winvoice's _handshake()
// is the other half; keep them in step.
typedef struct {
    mbedtls_gcm_context tx, rx;
    uint64_t tx_n, rx_n;
    uint8_t  buf[768];                       // partly received records from the PC (up to 2 + 600 + 16)
    uint8_t  pt[MSG_PLAIN_MAX];                 // one decrypted record
    size_t   have;
} seclink_t;
static seclink_t s_sec;
static volatile bool s_auth_failed = false;  // the PC did not know our pairing key (or vice versa)

static void mac33(char tag, const uint8_t *x, const uint8_t *y, uint8_t out[32])
{
    uint8_t in[33];
    in[0] = (uint8_t)tag;
    memcpy(in + 1, x, 16);
    memcpy(in + 17, y, 16);
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                    (const uint8_t *)s_cfg.psk, strlen(s_cfg.psk), in, sizeof(in), out);
}

static bool ct_equal(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i];
    return d == 0;
}

static bool net_recv_all(int fd, uint8_t *buf, size_t n, int timeout_ms)
{
    size_t got = 0;
    TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    while (got < n) {
        int32_t left = (int32_t)(end - xTaskGetTickCount());
        if (left <= 0) return false;
        int r = net_recv(fd, buf + got, n - got, (int)(left * portTICK_PERIOD_MS));
        if (r < 0) return false;
        got += (size_t)r;
    }
    return true;
}

static bool sec_handshake(int sock)
{
    mbedtls_gcm_free(&s_sec.tx);
    mbedtls_gcm_free(&s_sec.rx);
    memset(&s_sec, 0, sizeof(s_sec));
    mbedtls_gcm_init(&s_sec.tx);
    mbedtls_gcm_init(&s_sec.rx);

    uint8_t ns[16], resp[48], want[32], mac_s[32], k[32];
    esp_fill_random(ns, sizeof(ns));
    if (!net_send(sock, ns, sizeof(ns))) return false;
    if (!net_recv_all(sock, resp, sizeof(resp), 5000)) { ESP_LOGW(WTAG, "no answer to the handshake"); return false; }
    mac33('P', ns, resp, want);                // resp = np (16) + the PC's proof (32)
    if (!ct_equal(want, resp + 16, 32)) {
        ESP_LOGW(WTAG, "the PC does not know our pairing key");
        s_auth_failed = true;
        return false;
    }
    mac33('S', resp, ns, mac_s);
    if (!net_send(sock, mac_s, sizeof(mac_s))) return false;
    mac33('1', ns, resp, k);
    if (mbedtls_gcm_setkey(&s_sec.tx, MBEDTLS_CIPHER_ID_AES, k, 256) != 0) return false;
    mac33('2', ns, resp, k);
    if (mbedtls_gcm_setkey(&s_sec.rx, MBEDTLS_CIPHER_ID_AES, k, 256) != 0) return false;
    memset(k, 0, sizeof(k));
    s_auth_failed = false;
    return true;
}

// Encrypts one frame into `out`; returns the bytes to send, 0 on failure.
static size_t seal_frame(const uint8_t *f, size_t n, uint8_t out[2 + FRAME_LEN + 16])
{
    if (n > FRAME_LEN) return 0;
    uint16_t cl = (uint16_t)(n + 16);
    out[0] = cl & 0xFF; out[1] = cl >> 8;
    uint8_t iv[12] = {0};
    memcpy(iv, &s_sec.tx_n, 8);                // the ESP32-S3 is little-endian
    if (mbedtls_gcm_crypt_and_tag(&s_sec.tx, MBEDTLS_GCM_ENCRYPT, n, iv, sizeof(iv), out, 2,
                                  f, out + 2, 16, out + 2 + n) != 0) return 0;
    s_sec.tx_n++;
    return 2 + (size_t)cl;
}

static bool send_frame(int sock, const uint8_t *f, size_t n)
{
    uint8_t out[2 + FRAME_LEN + 16];
    size_t len = seal_frame(f, n, out);
    return len && net_send(sock, out, len);
}

static void set_ctrl_hold(uint8_t st, uint32_t ms)
{
    s_ctrl = st;
    s_ctrl_until = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
}

static void set_ctrl(uint8_t st)
{
    set_ctrl_hold(st, st == CTRL_BUSY ? BUSY_HOLD_MS : STATUS_HOLD_MS);
}

void wifimic_wipe_line(void)
{
    s_line_ok = false;
    memset(s_line, 0, sizeof(s_line));
}

static void note_release(uint32_t retry_ms)
{
    inbox_unclaim(s_note_slot);
    s_note_slot = -1;
    s_note_sent = false;
    s_uploading = false;
    s_note_retry_at = xTaskGetTickCount() + pdMS_TO_TICKS(retry_ms);
}

// The computer answered about the stored note that was sent last.
static void note_answer(uint8_t st, uint16_t sess)
{
    if (s_note_slot < 0 || !s_note_sent || sess != s_note_sess) return;
    TickType_t now = xTaskGetTickCount();
    if (st == CTRL_DONE) {                                         // filed there: only now may it go from here
        inbox_delete(s_note_slot);
        s_note_slot = -1;
        s_note_sent = false;
        s_uploading = false;
        s_note_retry_at = now;
        ESP_LOGI(WTAG, "stored note delivered, %d left", inbox_pending());
    } else if (st == CTRL_BUSY) {
        if (now - s_note_start < pdMS_TO_TICKS(NOTE_MAX_MS)) s_note_until = now + pdMS_TO_TICKS(NOTE_WAIT_MS);
    } else {
        note_release(st == CTRL_RETRY ? NOTE_RETRY_MS : 60000);
    }
}

// One decrypted record from the PC. Unknown types are skipped (never a reason to drop the link).
static void handle_record(const uint8_t *pt, size_t pl)
{
    TickType_t now = xTaskGetTickCount();
    stick_result_t r;
    stick_line_t l;
    if (pl == 4 && pt[0] == 'C') {
        uint8_t st = pt[1];
        uint16_t sess = pt[2] | (pt[3] << 8);
        s_last_ping = now;
        if (st == CTRL_PING) { s_peer_caps = sess; return; }
        if (sess & NOTE_SESSION) { note_answer(st, sess); return; }
        if (st != CTRL_BUSY && st != CTRL_DONE && st != CTRL_ERR) return;
        uint16_t live = sess ? sess : s_session;
        if (st == CTRL_BUSY) take_busy(TAKE_WIFI, live, now_ms());
        else take_answer(TAKE_WIFI, live, false);
        if (sess != 0 && sess == s_res_sess && s_res) return;     // the 'R' already said how it went
        if (sess == 0 || sess == s_session) set_ctrl(st);
    } else if (stick_msg_result(pt, pl, &r)) {
        s_last_ping = now;
        if (r.session & NOTE_SESSION) return;                      // a stored note: its DONE follows
        take_answer(TAKE_WIFI, r.session, r.outcome == OUT_FAILED);  // no text: keep the audio and try again
        if (r.session == s_session) {
            s_res = r.outcome; s_res_count = r.count; s_res_sess = r.session;
            s_prev_fail_until = s_prev_failed ? now + pdMS_TO_TICKS(PREV_FAIL_MS) : 0;
            s_res_seq++;
            if (r.outcome == OUT_KEPT) set_ctrl_hold(CTRL_DONE, KEPT_HOLD_MS);
            else set_ctrl_hold(CTRL_ERR, FAIL_HOLD_MS);
            ESP_LOGI(WTAG, "result %u for session %u, count %u", (unsigned)r.outcome, (unsigned)r.session, (unsigned)r.count);
        } else if (r.session == s_prev_session && r.outcome != OUT_KEPT) {
            s_prev_fail_until = now + pdMS_TO_TICKS(PREV_FAIL_MS);
            s_res_seq++;
        }
    } else if (stick_msg_line(pt, pl, &l)) {
        s_last_ping = now;
        if (l.session == s_session && s_res_sess == s_session &&
            (s_res == OUT_KEPT || s_res == OUT_NOT_PASTED)) {
            s_line_ok = false;
            memcpy(s_line, l.bits, (size_t)(l.w / 8) * l.h);
            s_line_w = l.w; s_line_h = l.h;
            s_line_until = now + pdMS_TO_TICKS(LINE_HOLD_MS);
            if ((int32_t)(s_line_until - s_ctrl_until) > 0) s_ctrl_until = s_line_until;
            s_line_ok = true;
        }
    }
}

// Reads whatever the PC sent; false when the connection is gone.
static bool poll_ctrl(int sock, int timeout_ms)
{
    int n = net_recv(sock, s_sec.buf + s_sec.have, sizeof(s_sec.buf) - s_sec.have, timeout_ms);
    if (n < 0) return false;
    s_sec.have += (size_t)n;
    for (;;) {                                 // one record = u16 length + ciphertext + tag
        if (s_sec.have < 2) break;
        size_t cl = s_sec.buf[0] | (s_sec.buf[1] << 8);
        if (cl < 16 + 4 || cl > sizeof(s_sec.buf) - 2 || cl - 16 > MSG_PLAIN_MAX) return false;   // not something the PC sends
        if (s_sec.have < 2 + cl) break;
        uint8_t iv[12] = {0};
        uint8_t *pt = s_sec.pt;
        memcpy(iv, &s_sec.rx_n, 8);
        size_t pl = cl - 16;
        if (pl > MSG_PLAIN_MAX ||
            mbedtls_gcm_auth_decrypt(&s_sec.rx, pl, iv, sizeof(iv), s_sec.buf, 2,
                                     s_sec.buf + 2 + pl, 16, s_sec.buf + 2, pt) != 0) {
            ESP_LOGW(WTAG, "a record from the PC failed authentication");
            return false;
        }
        s_sec.rx_n++;
        memmove(s_sec.buf, s_sec.buf + 2 + cl, s_sec.have - (2 + cl));
        s_sec.have -= 2 + cl;
        handle_record(pt, pl);
    }
    return true;
}

static bool peer_alive(void)
{
    return s_last_ping != 0 &&
           (int32_t)(xTaskGetTickCount() - s_last_ping) < (int32_t)pdMS_TO_TICKS(PEER_ALIVE_MS);
}

// Sends the oldest stored note. It stays in the store until the computer confirms it; a press of the
// button stops the sending at once (the computer drops a note without its end). false = link broken.
static bool note_send(int sock)
{
    uint32_t n;
    if (!inbox_claim(&s_note_slot, &n)) { s_note_slot = -1; return true; }
    s_uploading = true;
    s_note_sess = NOTE_SESSION | (uint16_t)(s_note_sess + 1);
    uint8_t frame[FRAME_LEN];
    uint16_t seq = 0;
    fill_header(frame, TYPE_START, s_note_sess, seq++, 0, 0, FLAG_OFFLINE);
    if (!send_frame(sock, frame, HEADER_LEN)) return false;
    for (uint32_t i = 0; i < n; i++) {
        int16_t pred; uint8_t idx;
        if (s_recording || btmic_recording()) { note_release(1000); return true; }
        if (!inbox_read(s_note_slot, i, &pred, &idx, frame + HEADER_LEN)) { note_release(60000); return true; }
        fill_header(frame, TYPE_AUDIO, s_note_sess, seq++, pred, idx, FLAG_OFFLINE);
        if (!send_frame(sock, frame, FRAME_LEN)) return false;
        if ((i & 63) == 63) { if (!poll_ctrl(sock, 0)) return false; vTaskDelay(1); }
    }
    s_note_start = xTaskGetTickCount();
    s_note_until = s_note_start + pdMS_TO_TICKS(NOTE_WAIT_MS);
    s_note_sent = true;
    fill_header(frame, TYPE_END, s_note_sess, seq, 0, 0, FLAG_OFFLINE);
    return send_frame(sock, frame, HEADER_LEN);
}

// What is on its way to the computer during a take. The microphone never waits for the network: every
// frame goes to RAM first (take.h), and the socket takes them from there as fast as it can.
typedef struct {
    int sock, take;
    uint32_t next;                             // next frame of the take to send
    uint8_t  out[2 + FRAME_LEN + 16];          // the sealed frame being sent
    size_t   len, off;
    TickType_t moved;                          // when the socket last took something
} sender_t;

// Sends what the socket accepts now, up to frame `have`. false = broken or stalled.
static bool sender_pump(sender_t *s, uint32_t have)
{
    for (;;) {
        if (s->off == s->len) {
            if (s->next >= have) { s->moved = xTaskGetTickCount(); return true; }
            uint8_t frame[FRAME_LEN];
            int16_t pred; uint8_t idx;
            if (!take_get(s->take, s->next, &pred, &idx, frame + HEADER_LEN)) return false;
            fill_header(frame, TYPE_AUDIO, s_session, (uint16_t)(s->next + 1), pred, idx, 0);
            s->len = seal_frame(frame, FRAME_LEN, s->out);
            s->off = 0;
            if (!s->len) return false;
            s->next++;
        }
        int w = net_send_some(s->sock, s->out + s->off, s->len - s->off);
        if (w < 0) return false;
        if (w == 0) return xTaskGetTickCount() - s->moved < pdMS_TO_TICKS(SEND_STALL_MS);
        s->off += (size_t)w;
        s->moved = xTaskGetTickCount();
    }
}

static bool record_session(int sock)
{
    static int16_t pcm[SAMPLES_PER_FRAME];
    static sender_t tx;
    uint8_t frame[FRAME_LEN];
    vox_adpcm_t st = {0, 0};
    uint32_t n_frames = 0;
    int muted_frames = 0;

    // A beep from the last result may still be playing: it resets the codec and the microphone
    // registers are only back once it ends. Cut it short and discard what the microphone gave meanwhile.
    beep_cancel();
    for (int waited = 0; beep_busy() && waited < 30; waited++) btmic_pcm_read(pcm, SAMPLES_PER_FRAME);
    btmic_pcm_read(pcm, SAMPLES_PER_FRAME);

    s_prev_failed = s_res && s_res != OUT_KEPT && s_res_sess == s_session;
    s_prev_session = s_session;
    s_session = (uint16_t)(s_session + 1) & (NOTE_SESSION - 1);
    if (!s_session) s_session = 1;
    s_ctrl = 0;
    s_res = 0;
    s_take_flat = false;
    s_prev_fail_until = 0;
    wifimic_wipe_line();
    int take = take_begin(TAKE_WIFI, s_session);
    tx = (sender_t){ .sock = sock, .take = take, .moved = xTaskGetTickCount() };
    fill_header(frame, TYPE_START, s_session, 0, 0, 0, 0);
    bool ok = send_frame(sock, frame, HEADER_LEN);
    while ((ok || take >= 0) && s_recording && n_frames < TAKE_MAX_FRAMES) {      // a broken link does not end the take
        int n = btmic_pcm_read(pcm, SAMPLES_PER_FRAME);
        if (n < 0) { ESP_LOGW(WTAG, "mic read failed"); break; }
        // Same rule as the USB microphone: lying flat on the table = muted (when the flat-mute
        // setting is on), so a stick left on the desk does not dictate by accident. winvoice
        // sees a silent take and answers with an error instead of sending it to the cloud.
        if (vox_config_flat_mute_enabled() && g_imu_mute) { memset(pcm, 0, sizeof(pcm)); muted_frames++; }
        for (int i = n; i < SAMPLES_PER_FRAME; i++) pcm[i] = 0;
        int pred0 = st.pred, idx0 = st.idx;
        uint8_t *data = frame + HEADER_LEN;
        for (int i = 0; i < SAMPLES_PER_FRAME / 2; i++) {
            uint8_t lo = vox_adpcm_encode(pcm[2 * i], &st);
            uint8_t hi = vox_adpcm_encode(pcm[2 * i + 1], &st);
            data[i] = lo | (hi << 4);
        }
        n_frames++;
        if (take >= 0) {
            take_add(take, (int16_t)pred0, (uint8_t)idx0, data);
            if (ok) ok = sender_pump(&tx, n_frames);
        } else {                                                                  // no memory for a copy: straight out
            fill_header(frame, TYPE_AUDIO, s_session, (uint16_t)n_frames, pred0, idx0, 0);
            ok = send_frame(sock, frame, FRAME_LEN);
        }
    }
    s_recording = false;
    s_take_flat = n_frames > 0 && muted_frames * 10 >= (int)n_frames * 9;   // at least 90 % of it was flat
    while (ok && take >= 0 && (tx.next < n_frames || tx.off < tx.len)) {     // what the network still owes
        ok = sender_pump(&tx, n_frames);
        if (ok && (tx.next < n_frames || tx.off < tx.len)) vTaskDelay(1);
    }
    if (s_take_flat) take_drop(take);                                        // nothing but silence
    else if (ok) take_sent(take, now_ms());                                  // before the end frame: the answer can be quick
    else take_keep(take);
    if (ok) {
        set_ctrl(CTRL_BUSY);
        fill_header(frame, TYPE_END, s_session, (uint16_t)(n_frames + 1), 0, 0, 0);   // TCP is reliable: one end frame is enough
        ok = send_frame(sock, frame, HEADER_LEN);
    }
    take_pause(false);
    ESP_LOGI(WTAG, "session %u: %u frames, %s", s_session, (unsigned)n_frames, ok ? "sent" : "connection lost, kept as a note");
    return ok;
}

// Asks the local network which computer knows our pairing key. The answer is only a hint where to
// connect: the handshake still has to succeed there.
static bool find_computer(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    uint8_t nonce[16], q[FIND_LEN], buf[64];
    esp_fill_random(nonce, sizeof(nonce));
    find_query(nonce, q);
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(s_cfg.port), .sin_addr.s_addr = htonl(INADDR_BROADCAST) };
    bool found = false;
    for (int round = 0; round < 3 && !found; round++) {
        sendto(fd, q, sizeof(q), 0, (struct sockaddr *)&to, sizeof(to));
        TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(500);
        while (!found && (int32_t)(end - xTaskGetTickCount()) > 0) {
            fd_set rf;
            FD_ZERO(&rf); FD_SET(fd, &rf);
            struct timeval tv = { 0, 100 * 1000 };
            if (select(fd + 1, &rf, NULL, NULL, &tv) <= 0) continue;
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            int n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
            if (n <= 0 || !find_is_reply(buf, (size_t)n)) continue;
            uint8_t in[19], want[32];
            size_t m = find_mac_input(nonce, buf + 5, in);
            mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)s_cfg.psk, strlen(s_cfg.psk), in, m, want);
            if (!ct_equal(want, buf + HERE_MAC_OFF, 32)) continue;     // somebody else's computer
            uint16_t port = buf[5] | (buf[6] << 8);
            if (!port) continue;
            inet_ntoa_r(from.sin_addr, s_found, sizeof(s_found));
            s_found_port = port;
            found = true;
        }
    }
    close(fd);
    if (found) ESP_LOGI(WTAG, "found the computer at %s:%u", s_found, (unsigned)s_found_port);
    return found;
}

// The typed address first (it may be reachable where broadcasts are not), then the one found, then look
// again: a computer that got a new address from the router is found without anybody typing anything.
static int connect_computer(void)
{
    int sock = -1;
    if (s_found[0]) sock = net_connect(s_found, s_found_port, 2000);
    if (sock < 0 && s_cfg.host[0]) sock = net_connect(s_cfg.host, s_cfg.port, s_found[0] ? 2000 : 5000);
    if (sock < 0) {
        s_found[0] = '\0';
        if (find_computer()) sock = net_connect(s_found, s_found_port, 5000);
    }
    return sock;
}

static void link_down(int *sock)
{
    if (*sock >= 0) close(*sock);
    *sock = -1;
    s_last_ping = 0;
    s_peer_caps = 0;
    if (s_note_slot >= 0) note_release(1000);
    take_link_lost(TAKE_WIFI);                 // answers can no longer arrive: these takes become notes
    wifimic_wipe_line();
    if (s_ctrl == CTRL_BUSY) set_ctrl_hold(CTRL_UNSURE, FAIL_HOLD_MS);
}

static void link_loop(void)
{
    s_base = WIFIMIC_UI_WIFI;
    int sock = -1;
    for (;;) {
        // Waiting for the PC for too long: say so instead of leaving "transcribing" on the screen.
        if (s_ctrl == CTRL_BUSY && (int32_t)(xTaskGetTickCount() - s_ctrl_until) >= 0) set_ctrl_hold(CTRL_UNSURE, FAIL_HOLD_MS);
        if (s_line_ok && (int32_t)(xTaskGetTickCount() - s_line_until) >= 0) wifimic_wipe_line();
        bool ip = xEventGroupGetBits(s_ev) & EV_GOT_IP;
        if (!ip && sock >= 0) link_down(&sock);
        if (sock < 0 && s_recording) {         // the button was pressed in the moment the link went: record anyway
            record_session(-1);
            set_ctrl_hold(CTRL_UNSURE, FAIL_HOLD_MS);
        }
        if (!ip) {
            s_found[0] = '\0';                 // maybe another network when it comes back
            s_base = WIFIMIC_UI_WIFI;
            xEventGroupWaitBits(s_ev, EV_GOT_IP, pdFALSE, pdTRUE, pdMS_TO_TICKS(1000));
            continue;
        }
        if (sock < 0) {
            s_base = WIFIMIC_UI_PEER;
            sock = connect_computer();
            if (sock >= 0 && sec_handshake(sock)) {
                ESP_LOGI(WTAG, "connected, pairing key accepted");
                s_last_ping = 0;
                s_note_retry_at = xTaskGetTickCount();
            } else {
                if (sock >= 0) { close(sock); sock = -1; s_found[0] = '\0'; }
                vTaskDelay(pdMS_TO_TICKS(s_auth_failed ? 3000 : 1000));   // do not hammer a PC that refuses us
                continue;
            }
        }
        bool alive = poll_ctrl(sock, 50);   // short: a button press starts recording within 50 ms
        if (s_recording) {                  // also when the link just broke: the take is kept
            alive = record_session(sock) && alive;
            // PINGs are not read while recording, so after a long take the last one looks
            // ancient; the send just worked, so the link is fine. Start the clock again.
            if (alive) s_last_ping = xTaskGetTickCount();
            else if (s_ctrl != CTRL_BUSY) set_ctrl_hold(CTRL_UNSURE, FAIL_HOLD_MS);
        } else if (alive && peer_alive() && s_ctrl != CTRL_BUSY) {
            TickType_t now = xTaskGetTickCount();
            if (s_note_sent && (int32_t)(now - s_note_until) >= 0) note_release(NOTE_RETRY_MS);
            if (s_note_slot < 0 && (s_peer_caps & PEER_STORES) && !btmic_recording() && inbox_pending() > 0 &&
                (int32_t)(now - s_note_retry_at) >= 0) {
                alive = note_send(sock);
                if (alive) s_last_ping = xTaskGetTickCount();
            }
        }
        if (alive && s_last_ping != 0 && !peer_alive()) alive = false;   // PC went quiet
        if (!alive) {
            ESP_LOGW(WTAG, "link to the PC lost");
            link_down(&sock);
        }
        s_base = (sock >= 0 && peer_alive()) ? WIFIMIC_UI_READY : WIFIMIC_UI_PEER;
    }
}

static void wifimic_task(void *arg)
{
    (void)arg;
    s_session = (uint16_t)(esp_random() & (NOTE_SESSION - 1));
    s_note_sess = (uint16_t)esp_random();
    if (!wifi_base_init()) { ESP_LOGE(WTAG, "wifi init failed"); vTaskDelete(NULL); return; }
    s_configured = cfg_load();
    if (setup_flag(true) || !s_configured) {
        setup_mode();
        vTaskDelete(NULL);                     // the http server task takes over
        return;
    }
    if (!wifi_sta_start()) { ESP_LOGE(WTAG, "wifi start failed"); vTaskDelete(NULL); return; }
    link_loop();
    vTaskDelete(NULL);
}

// ---- API for the app ----------------------------------------------------------------
void wifimic_enter(void)
{
    if (s_task) return;                        // the radio stays up until the next reboot
    s_ev = xEventGroupCreate();
    xTaskCreate(wifimic_task, "wifimic", 8192, NULL, 5, &s_task);
}

wifimic_ui_t wifimic_ui_state(void)
{
    if (s_recording) return WIFIMIC_UI_REC;
    wifimic_ui_t b = s_base;
    bool live = s_ctrl && (int32_t)(xTaskGetTickCount() - s_ctrl_until) < 0;
    if (live && s_ctrl == CTRL_UNSURE && (b == WIFIMIC_UI_READY || b == WIFIMIC_UI_PEER || b == WIFIMIC_UI_WIFI))
        return WIFIMIC_UI_UNSURE;
    if (live && (b == WIFIMIC_UI_READY || b == WIFIMIC_UI_PEER)) {
        if (s_ctrl == CTRL_BUSY) return WIFIMIC_UI_BUSY;
        if (s_ctrl == CTRL_DONE) return (s_res == OUT_KEPT && s_res_sess == s_session) ? WIFIMIC_UI_KEPT : WIFIMIC_UI_DONE;
        return WIFIMIC_UI_ERR;
    }
    return b;
}

void wifimic_result(wifimic_result_t *r)
{
    bool mine = s_res && s_res_sess == s_session;
    r->outcome   = mine ? s_res : 0;
    r->count     = mine ? s_res_count : 0;
    r->flat      = s_take_flat;
    r->prev_fail = s_prev_fail_until && (int32_t)(xTaskGetTickCount() - s_prev_fail_until) < 0;
    r->seq       = s_res_seq;
}

bool wifimic_line(const uint8_t **bits, int *w, int *h)
{
    if (!s_line_ok || (int32_t)(xTaskGetTickCount() - s_line_until) >= 0) return false;
    *bits = s_line; *w = s_line_w; *h = s_line_h;
    return true;
}

bool wifimic_start(void)
{
    beep_cancel();                             // a result beep must not hold up the next take
    if (s_base != WIFIMIC_UI_READY || s_recording) return false;
    take_pause(true);
    s_recording = true;
    return true;
}

void wifimic_stop(void)      { s_recording = false; }
bool wifimic_recording(void) { return s_recording; }

void wifimic_info(wifimic_info_t *i)
{
    memset(i, 0, sizeof(*i));
    strlcpy(i->ssid, s_base == WIFIMIC_UI_SETUP ? s_ap_ssid : s_cfg.ssid, sizeof(i->ssid));
    strlcpy(i->ap_pass, s_base == WIFIMIC_UI_SETUP ? s_ap_pass : "", sizeof(i->ap_pass));
    i->code = s_wifi_reason;
    switch (s_wifi_reason) {
    case 0: break;
    case WIFI_REASON_NO_AP_FOUND: case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD: case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        i->why = WIFIMIC_WHY_NOT_FOUND; break;
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL: case WIFI_REASON_MIC_FAILURE:
        i->why = WIFIMIC_WHY_PASSWORD; break;
    default: i->why = WIFIMIC_WHY_OTHER; break;
    }
    i->key_mismatch = s_auth_failed;
    i->uploading = s_uploading;
    i->leaving = s_leaving;
    i->stores_notes = (s_peer_caps & PEER_STORES) != 0;
}

void wifimic_ble_starting(void)
{
    if (s_task && s_base != WIFIMIC_UI_SETUP) esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
}
