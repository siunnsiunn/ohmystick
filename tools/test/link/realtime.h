#pragma once
// FreeRTOS, Wi-Fi, settings store and web server stand-ins so that the real main/wifimic.c runs as a
// Linux program and talks to the real winvoice.py over real sockets. TIME_SCALE makes the clock run faster.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#define TIME_SCALE 2
static inline TickType_t xTaskGetTickCount(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (TickType_t)((t.tv_sec % 100000) * 100 * TIME_SCALE + t.tv_nsec / (10000000 / TIME_SCALE)) + 1;
}
static inline void vTaskDelay(TickType_t t) { usleep(t * 10000 / TIME_SCALE); }
typedef struct { void (*fn)(void *); void *arg; } rt_task_t;
static void *rt_run(void *p) { rt_task_t t = *(rt_task_t *)p; free(p); t.fn(t.arg); return NULL; }
static inline int xTaskCreate(void (*fn)(void *), const char *n, int st, void *arg, int pr, TaskHandle_t *h)
{
    (void)n; (void)st; (void)pr;
    rt_task_t *t = malloc(sizeof(*t)); t->fn = fn; t->arg = arg;
    pthread_t th; pthread_create(&th, NULL, rt_run, t); pthread_detach(th);
    if (h) *h = (TaskHandle_t)1;
    return 1;
}
#define vTaskDelete(h) pthread_exit(h)
static inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b) { (void)b; pthread_mutex_t *m = malloc(sizeof(*m)); pthread_mutex_init(m, NULL); return m; }
static inline int xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) { (void)t; return pthread_mutex_lock(s) == 0; }
static inline int xSemaphoreGive(SemaphoreHandle_t s) { return pthread_mutex_unlock(s) == 0; }
typedef volatile int *rt_group_t;
static inline EventGroupHandle_t xEventGroupCreate(void) { return calloc(1, sizeof(int)); }
static inline int xEventGroupSetBits(EventGroupHandle_t g, int b) { return __sync_or_and_fetch((rt_group_t)g, b); }
static inline int xEventGroupClearBits(EventGroupHandle_t g, int b) { return __sync_and_and_fetch((rt_group_t)g, ~b); }
static inline int xEventGroupGetBits(EventGroupHandle_t g) { return *(rt_group_t)g; }
static inline int xEventGroupWaitBits(EventGroupHandle_t g, int b, int c, int a, TickType_t t)
{
    (void)c; (void)a;
    for (TickType_t i = 0; i < t && !(xEventGroupGetBits(g) & b); i++) vTaskDelay(1);
    return xEventGroupGetBits(g);
}
#undef INADDR_BROADCAST
#define INADDR_BROADCAST INADDR_LOOPBACK        // the search goes to this machine only
#define inet_ntoa_r(a, b, n) inet_ntop(AF_INET, &(a), b, n)
static inline uint32_t esp_random(void) { uint32_t v; FILE *f = fopen("/dev/urandom", "rb"); if (fread(&v, 4, 1, f) != 1) abort(); fclose(f); return v; }
static inline void esp_fill_random(void *p, size_t n) { FILE *f = fopen("/dev/urandom", "rb"); if (fread(p, 1, n, f) != n) abort(); fclose(f); }
void esp_restart(void);
// Wi-Fi: the driver interface wifimic.c uses; stick.c decides when the network is there.
typedef const char *esp_event_base_t;
extern const char *WIFI_EVENT, *IP_EVENT;
enum { WIFI_EVENT_STA_START = 1, WIFI_EVENT_STA_DISCONNECTED, IP_EVENT_STA_GOT_IP, ESP_EVENT_ANY_ID = -1 };
typedef struct { uint8_t reason; } wifi_event_sta_disconnected_t;
typedef struct { struct { struct { uint32_t addr; } ip; } ip_info; } ip_event_got_ip_t;
#define IPSTR "%x"
#define IP2STR(a) ((a)->addr)
typedef struct { int x; } wifi_init_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() { 0 }
typedef struct { uint8_t ssid[33]; int8_t rssi; } wifi_ap_record_t;
typedef struct {
    struct { uint8_t ssid[32], password[64]; struct { int authmode; } threshold; struct { bool capable; } pmf_cfg; int sae_pwe_h2e, scan_method; } sta;
    struct { uint8_t ssid[32], password[64]; uint8_t ssid_len; int authmode, max_connection, channel; } ap;
} wifi_config_t;
enum { WIFI_STORAGE_RAM, WIFI_AUTH_OPEN = 0, WIFI_AUTH_WPA_PSK, WIFI_AUTH_WPA2_PSK, WPA3_SAE_PWE_BOTH, WIFI_ALL_CHANNEL_SCAN, WIFI_MODE_STA, WIFI_MODE_APSTA, WIFI_IF_STA, WIFI_IF_AP, WIFI_PS_NONE, WIFI_PS_MIN_MODEM };
enum { WIFI_REASON_MIC_FAILURE = 14, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT = 15, WIFI_REASON_NO_AP_FOUND = 201, WIFI_REASON_AUTH_FAIL = 202, WIFI_REASON_HANDSHAKE_TIMEOUT = 204, WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY = 210, WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD, WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD };
typedef void (*esp_event_handler_t)(void *, esp_event_base_t, int32_t, void *);
int esp_event_handler_instance_register(esp_event_base_t b, int id, esp_event_handler_t fn, void *arg, void *inst);
static inline int esp_netif_init(void) { return 0; }
static inline int esp_event_loop_create_default(void) { return 0; }
static inline int esp_wifi_init(const wifi_init_config_t *c) { (void)c; return 0; }
static inline int esp_wifi_set_storage(int s) { return s * 0; }
static inline void *esp_netif_create_default_wifi_sta(void) { return NULL; }
static inline void *esp_netif_create_default_wifi_ap(void) { return NULL; }
static inline int esp_wifi_set_mode(int m) { return m * 0; }
static inline int esp_wifi_set_config(int i, wifi_config_t *c) { (void)c; return i * 0; }
int esp_wifi_start(void);
static inline int esp_wifi_connect(void) { return 0; }
static inline int esp_wifi_set_ps(int p) { return p * 0; }
static inline int esp_wifi_scan_start(void *c, bool b) { (void)c; (void)b; return -1; }
static inline int esp_wifi_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *r) { (void)r; *n = 0; return 0; }
enum { ESP_MAC_WIFI_SOFTAP };
static inline int esp_read_mac(uint8_t *m, int t) { memset(m, 0xAB, 6); return t * 0; }
// settings
typedef int nvs_handle_t;
enum { NVS_READONLY, NVS_READWRITE };
int nvs_open(const char *ns, int mode, nvs_handle_t *h);
int nvs_get_str(nvs_handle_t h, const char *k, char *out, size_t *n);
int nvs_set_str(nvs_handle_t h, const char *k, const char *v);
int nvs_get_u16(nvs_handle_t h, const char *k, uint16_t *v);
int nvs_set_u16(nvs_handle_t h, const char *k, uint16_t v);
int nvs_get_u8(nvs_handle_t h, const char *k, uint8_t *v);
int nvs_set_u8(nvs_handle_t h, const char *k, uint8_t v);
int nvs_erase_key(nvs_handle_t h, const char *k);
static inline int nvs_commit(nvs_handle_t h) { return h * 0; }
static inline void nvs_close(nvs_handle_t h) { (void)h; }
// web server: the handlers are called directly by stick.c
typedef struct { size_t content_len; const char *body; size_t at; } httpd_req_t;
typedef void *httpd_handle_t;
typedef int httpd_err_code_t;
typedef struct { int stack_size; } httpd_config_t;
#define HTTPD_DEFAULT_CONFIG() { 0 }
enum { HTTP_GET, HTTP_POST, HTTPD_400_BAD_REQUEST, HTTPD_404_NOT_FOUND };
typedef struct { const char *uri; int method; esp_err_t (*handler)(httpd_req_t *); } httpd_uri_t;
int httpd_start(httpd_handle_t *s, const httpd_config_t *c);
int httpd_register_uri_handler(httpd_handle_t s, const httpd_uri_t *u);
int httpd_register_err_handler(httpd_handle_t s, int e, esp_err_t (*fn)(httpd_req_t *, httpd_err_code_t));
int httpd_resp_set_type(httpd_req_t *r, const char *t);
int httpd_resp_set_status(httpd_req_t *r, const char *t);
int httpd_resp_set_hdr(httpd_req_t *r, const char *k, const char *v);
int httpd_resp_sendstr(httpd_req_t *r, const char *s);
int httpd_resp_sendstr_chunk(httpd_req_t *r, const char *s);
int httpd_resp_send_chunk(httpd_req_t *r, const char *s, int n);
int httpd_resp_send_err(httpd_req_t *r, int e, const char *m);
int httpd_req_recv(httpd_req_t *r, char *b, size_t n);
