// The stick's Wi-Fi side as a Linux program: main/wifimic.c, take.c, inbox.c and setup_util.c unchanged.
// Reads commands on stdin, answers one line each on stdout; link_test.py plays the user, the computer
// and the network. "say N" speaks N frames of a counting signal, so every missing or repeated frame shows.
#include "vox_internal.h"
#include "esp_partition.h"
#include "inbox.h"
#include "take.h"
#include <mbedtls/md.h>
#include <signal.h>

#define FLASH 0x300000
static uint8_t flash[FLASH];
static esp_partition_t part = { FLASH };
const esp_partition_t *esp_partition_find_first(int t, esp_partition_subtype_t s, const char *l) { (void)t; (void)s; (void)l; return &part; }
esp_err_t esp_partition_register_external(void *c, size_t o, size_t s, const char *l, int t, esp_partition_subtype_t st, const esp_partition_t **out) { (void)c; (void)o; (void)s; (void)l; (void)t; (void)st; (void)out; return -1; }
esp_err_t esp_partition_read(const esp_partition_t *p, size_t o, void *d, size_t n) { (void)p; memcpy(d, flash + o, n); return 0; }
esp_err_t esp_partition_write(const esp_partition_t *p, size_t o, const void *s, size_t n) { (void)p; for (size_t i = 0; i < n; i++) flash[o + i] &= ((const uint8_t *)s)[i]; return 0; }
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t o, size_t n) { (void)p; memset(flash + o, 0xFF, n); return 0; }

// settings: a few text values
static struct { char k[16], v[80]; } kv[16];
static char *kv_at(const char *k, bool add)
{
    for (int i = 0; i < 16; i++) if (!strcmp(kv[i].k, k)) return kv[i].v;
    for (int i = 0; add && i < 16; i++) if (!kv[i].k[0]) { snprintf(kv[i].k, 16, "%s", k); return kv[i].v; }
    return NULL;
}
int nvs_open(const char *ns, int m, nvs_handle_t *h) { (void)ns; (void)m; *h = 1; return 0; }
int nvs_get_str(nvs_handle_t h, const char *k, char *o, size_t *n) { (void)h; char *v = kv_at(k, false); if (!v) return -1; snprintf(o, *n, "%s", v); return 0; }
int nvs_set_str(nvs_handle_t h, const char *k, const char *v) { (void)h; snprintf(kv_at(k, true), 80, "%s", v); return 0; }
int nvs_get_u16(nvs_handle_t h, const char *k, uint16_t *o) { (void)h; char *v = kv_at(k, false); if (!v) return -1; *o = (uint16_t)atoi(v); return 0; }
int nvs_set_u16(nvs_handle_t h, const char *k, uint16_t x) { (void)h; snprintf(kv_at(k, true), 80, "%u", x); return 0; }
int nvs_get_u8(nvs_handle_t h, const char *k, uint8_t *o) { uint16_t x; if (nvs_get_u16(h, k, &x)) return -1; *o = (uint8_t)x; return 0; }
int nvs_set_u8(nvs_handle_t h, const char *k, uint8_t x) { return nvs_set_u16(h, k, x); }
int nvs_erase_key(nvs_handle_t h, const char *k) { (void)h; for (int i = 0; i < 16; i++) if (!strcmp(kv[i].k, k)) kv[i].k[0] = 0; return 0; }

const char *WIFI_EVENT = "w", *IP_EVENT = "i";
static esp_event_handler_t ev;
int esp_event_handler_instance_register(esp_event_base_t b, int id, esp_event_handler_t fn, void *a, void *i) { (void)b; (void)id; (void)a; (void)i; ev = fn; return 0; }
static void net_up(void)  { ip_event_got_ip_t d = { 0 }; if (ev) ev(NULL, IP_EVENT, IP_EVENT_STA_GOT_IP, &d); }
static void net_down(int why) { wifi_event_sta_disconnected_t d = { (uint8_t)why }; ev(NULL, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &d); }
int esp_wifi_start(void) { return 0; }
void esp_restart(void) { printf("restart\n"); fflush(stdout); }

static httpd_uri_t h_get, h_post;
static char page[32768]; static size_t page_n;
int httpd_start(httpd_handle_t *s, const httpd_config_t *c) { (void)c; *s = &h_get; return 0; }
int httpd_register_uri_handler(httpd_handle_t s, const httpd_uri_t *u) { (void)s; if (u->method == HTTP_GET) h_get = *u; else h_post = *u; return 0; }
int httpd_register_err_handler(httpd_handle_t s, int e, esp_err_t (*fn)(httpd_req_t *, httpd_err_code_t)) { (void)s; (void)e; (void)fn; return 0; }
int httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; (void)t; return 0; }
int httpd_resp_set_status(httpd_req_t *r, const char *t) { (void)r; (void)t; return 0; }
int httpd_resp_set_hdr(httpd_req_t *r, const char *k, const char *v) { (void)r; (void)k; (void)v; return 0; }
int httpd_resp_send_chunk(httpd_req_t *r, const char *s, int n) { (void)r; if (page_n + (size_t)n < sizeof(page)) { memcpy(page + page_n, s, (size_t)n); page_n += (size_t)n; page[page_n] = 0; } return 0; }
int httpd_resp_sendstr_chunk(httpd_req_t *r, const char *s) { return s ? httpd_resp_send_chunk(r, s, (int)strlen(s)) : 0; }
int httpd_resp_sendstr(httpd_req_t *r, const char *s) { return httpd_resp_sendstr_chunk(r, s); }
int httpd_resp_send_err(httpd_req_t *r, int e, const char *m) { (void)e; return httpd_resp_sendstr_chunk(r, m); }
int httpd_req_recv(httpd_req_t *r, char *b, size_t n) { size_t l = r->content_len - r->at; if (n > l) n = l; memcpy(b, r->body + r->at, n); r->at += n; return (int)n; }

// the rest of the firmware, as far as wifimic.c asks
volatile bool g_imu_mute;
bool vox_config_flat_mute_enabled(void) { return true; }
void beep_play(int n) { (void)n; }
bool beep_busy(void) { return false; }
void beep_cancel(void) {}
int ble_presenter_state(void) { return 0; }
static volatile bool offline_rec;
bool btmic_recording(void) { return offline_rec; }
bool btmic_start(bool offline) { offline_rec = offline; return offline; }
// Same encoder as btmic.c would supply; the test only needs values that survive the trip, so every
// frame carries its number: 16 bits of it in the ADPCM bytes via the sample values themselves.
static uint32_t say_next;
static volatile int say_left;
static volatile bool say_first;
uint8_t vox_adpcm_encode(int16_t s, vox_adpcm_t *st) { st->pred = s; st->idx = 0; return 0; }
int btmic_pcm_read(int16_t *d, int n)
{
    usleep(20000 / TIME_SCALE);
    bool talking = wifimic_recording() && say_left > 0;
    for (int i = 0; i < n; i++) d[i] = (int16_t)say_next;       // pred0 of the next frame = this frame's number
    if (talking && say_first) { say_first = false; return n; }    // the firmware throws the first read of a take away
    if (talking) {                                               // a frame's number shows in the frame after it, so the last one is a spare
        if (say_left > 1) say_next++;
        if (--say_left == 0) wifimic_stop();
    }
    return n;
}
static void *janitor(void *a)       // what btmic.c's recording task does for both links
{
    (void)a;
    for (;;) {
        vTaskDelay(6);
        take_expire((uint32_t)pdTICKS_TO_MS(xTaskGetTickCount()), 60000);
        if (!wifimic_recording() && take_flush_pending()) take_flush();
        if (!wifimic_recording()) inbox_maintain();
    }
    return NULL;
}

int main(void)
{
    char l[2048], a[2000];
    static uint8_t mem[TAKE_COUNT * TAKE_MAX_FRAMES * TAKE_FRAME];
    signal(SIGPIPE, SIG_IGN);                    // lwIP has no such thing
    memset(flash, 0xFF, FLASH);
    inbox_init();
    while (inbox_maintain_needed()) inbox_maintain();
    take_init(mem, sizeof(mem));
    pthread_t t; pthread_create(&t, NULL, janitor, NULL);
    while (fgets(l, sizeof(l), stdin)) {
        int n = 0;
        a[0] = 0;
        if (sscanf(l, "set %1999[^\n]", a) == 1) { char *v = strchr(a, ' '); *v++ = 0; nvs_set_str(1, a, v); }
        else if (!strncmp(l, "enter", 5)) wifimic_enter();
        else if (!strncmp(l, "net up", 6)) net_up();
        else if (sscanf(l, "net down %d", &n) == 1) net_down(n);
        else if (sscanf(l, "say %d", &n) == 1) { say_first = true; say_left = n; printf("%d\n", wifimic_start()); fflush(stdout); continue; }
        else if (!strncmp(l, "form", 4)) {
            static httpd_req_t r; page_n = 0; l[strcspn(l, "\n")] = 0;
            r = (httpd_req_t){ .body = l + 5, .content_len = strlen(l + 5) };
            if (strlen(l) > 5) h_post.handler(&r); else h_get.handler(&r);
            for (size_t i = 0; i < page_n; i++) if (page[i] == '\n') page[i] = ' ';
            printf("%s\n", page); fflush(stdout); continue;
        }
        wifimic_info_t i; wifimic_info(&i);
        printf("ui=%d pending=%d kept=%d why=%d mismatch=%d stores=%d said=%u saying=%d\n", wifimic_ui_state(), inbox_pending(), take_flush_pending(), i.why, i.key_mismatch, i.stores_notes, say_next, say_left);
        fflush(stdout);
    }
    return 0;
}
