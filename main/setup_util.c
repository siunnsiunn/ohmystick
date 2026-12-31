#include "setup_util.h"

#include <string.h>

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool form_field(const char *body, const char *name, char *out, size_t n)
{
    out[0] = '\0';
    size_t nl = strlen(name);
    const char *p = body;
    while (p && *p) {
        if (strncmp(p, name, nl) == 0 && p[nl] == '=') {
            p += nl + 1;
            size_t o = 0;
            while (*p && *p != '&' && o + 1 < n) {
                if (*p == '+') { out[o++] = ' '; p++; }
                else if (*p == '%' && hexval(p[1]) >= 0 && hexval(p[2]) >= 0) {
                    out[o++] = (char)(hexval(p[1]) * 16 + hexval(p[2])); p += 3;
                } else out[o++] = *p++;
            }
            out[o] = '\0';
            return true;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return false;
}

setup_err_t setup_check(const char *ssid, const char *pass, const char *key)
{
    if (!ssid[0]) return SETUP_NO_SSID;
    if (pass[0] && strlen(pass) < 8) return SETUP_SHORT_PASS;        // WPA passwords have 8 to 63 characters
    if (strlen(key) < SETUP_KEY_MIN) return SETUP_SHORT_KEY;
    return SETUP_OK;
}

static bool put(char *out, size_t n, size_t *o, const char *s, bool escape)
{
    for (; *s; s++) {
        if (escape && strchr("\\;,:\"", *s)) { if (*o + 1 >= n) return false; out[(*o)++] = '\\'; }
        if (*o + 1 >= n) return false;
        out[(*o)++] = *s;
    }
    out[*o] = '\0';
    return true;
}

bool setup_wifi_qr(const char *ssid, const char *pass, char *out, size_t n)
{
    size_t o = 0;
    return n > 0 && put(out, n, &o, "WIFI:T:WPA;S:", false) && put(out, n, &o, ssid, true) &&
           put(out, n, &o, ";P:", false) && put(out, n, &o, pass, true) && put(out, n, &o, ";;", false);
}

size_t setup_dns_reply(const uint8_t *q, size_t qn, const uint8_t ip[4], uint8_t *out, size_t on)
{
    if (qn < 12 + 5 || (q[2] & 0xF8) != 0 || q[4] != 0 || q[5] != 1) return 0;     // one standard question only
    size_t p = 12;
    while (p < qn && q[p]) { if (q[p] > 63) return 0; p += (size_t)q[p] + 1; }
    if (p + 5 > qn) return 0;
    size_t end = p + 5;                                 // zero label, type, class
    bool is_a = q[p + 1] == 0 && q[p + 2] == 1 && q[p + 3] == 0 && q[p + 4] == 1;
    size_t len = end + (is_a ? 16 : 0);
    if (len > on) return 0;
    memcpy(out, q, end);
    out[2] = 0x84 | (q[2] & 1); out[3] = 0;             // answer, authoritative, no error
    out[6] = 0; out[7] = is_a;                          // no address for IPv6 and the like: the phone falls back to A
    memset(out + 8, 0, 4);
    if (is_a) {
        const uint8_t a[12] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 10, 0, 4 };
        memcpy(out + end, a, 12);
        memcpy(out + end + 12, ip, 4);
    }
    return len;
}

void find_query(const uint8_t nonce[16], uint8_t out[FIND_LEN])
{
    memcpy(out, "OMSQ1", 5);
    memcpy(out + 5, nonce, 16);
}

size_t find_mac_input(const uint8_t nonce[16], const uint8_t port_le[2], uint8_t out[19])
{
    out[0] = 'D';
    memcpy(out + 1, nonce, 16);
    memcpy(out + 17, port_le, 2);
    return 19;
}

bool find_is_reply(const uint8_t *p, size_t n) { return n == HERE_LEN && memcmp(p, "OMSR1", 5) == 0; }
