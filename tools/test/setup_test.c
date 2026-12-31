// Setup form, captive portal, QR text and computer search (main/setup_util.c). Run by tools/test/run.sh.
#include <mbedtls/md.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "setup_util.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
    char v[33];
    const char *f = "ssid=My+Home%20%26+Office&pass=p%40ss%2Bword&psk=&host=%zz&xssid=no";
    CHECK(form_field(f, "ssid", v, sizeof(v)) && !strcmp(v, "My Home & Office"));
    CHECK(form_field(f, "pass", v, sizeof(v)) && !strcmp(v, "p@ss+word"));
    CHECK(form_field(f, "psk", v, sizeof(v)) && !v[0]);
    CHECK(form_field(f, "host", v, sizeof(v)) && !strcmp(v, "%zz"));
    CHECK(!form_field(f, "port", v, sizeof(v)) && !v[0]);
    CHECK(form_field("a=1&ssid=%E8%A8%BA%E6%89%80", "ssid", v, sizeof(v)) && !strcmp(v, "診所"));
    char s4[4]; CHECK(form_field("a=123456789", "a", s4, 4) && !strcmp(s4, "123"));
    CHECK(form_field("a=%4", "a", v, sizeof(v)) && !strcmp(v, "%4"));

    CHECK(setup_check("", "", "123456789012") == SETUP_NO_SSID);
    CHECK(setup_check("n", "1234567", "123456789012") == SETUP_SHORT_PASS);
    CHECK(setup_check("n", "", "12345678901") == SETUP_SHORT_KEY);
    CHECK(setup_check("n", "", "123456789012") == SETUP_OK && setup_check("n", "12345678", "123456789012") == SETUP_OK);

    char q[80];
    CHECK(setup_wifi_qr("OHMYSTICK-3F2A", "CEFHJKMNPTWX3479", q, sizeof(q)) && !strcmp(q, "WIFI:T:WPA;S:OHMYSTICK-3F2A;P:CEFHJKMNPTWX3479;;"));
    CHECK(setup_wifi_qr("a;b\\c", "x:y,\"z", q, sizeof(q)) && !strcmp(q, "WIFI:T:WPA;S:a\\;b\\\\c;P:x\\:y\\,\\\"z;;"));
    CHECK(!setup_wifi_qr("OHMYSTICK-3F2A", "CEFHJKMNPTWX3479", q, 40));

    const uint8_t ip[4] = { 192, 168, 4, 1 };
    uint8_t a[] = { 0x12, 0x34, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 7, 'c', 'a', 'p', 't', 'i', 'v', 'e', 5, 'a', 'p', 'p', 'l', 'e', 0, 0, 1, 0, 1 }, out[300];
    size_t n = setup_dns_reply(a, sizeof(a), ip, out, sizeof(out));
    CHECK(n == sizeof(a) + 16 && out[0] == 0x12 && (out[2] & 0x80) && out[7] == 1 && !memcmp(out + n - 4, ip, 4));
    a[28] = 28; n = setup_dns_reply(a, sizeof(a), ip, out, sizeof(out));       // IPv6: "none", not silence
    CHECK(n == sizeof(a) && out[7] == 0 && (out[3] & 15) == 0);
    CHECK(setup_dns_reply(a, sizeof(a), ip, out, 20) == 0);
    a[2] = 0x81; CHECK(setup_dns_reply(a, sizeof(a), ip, out, sizeof(out)) == 0);        // an answer, not a question
    srand(1);                                                                              // nothing a stranger sends reads or writes outside
    for (int i = 0; i < 200000; i++) {
        size_t len = (size_t)rand() % 60;
        uint8_t *p = malloc(len + 1), *o = malloc(80);
        for (size_t k = 0; k < len; k++) p[k] = (uint8_t)rand();
        if (len > 12) { p[2] = 1; p[4] = 0; p[5] = 1; p[12] = (uint8_t)(rand() % 20); }
        uint8_t *exact = malloc(len ? len : 1); memcpy(exact, p, len);
        CHECK(setup_dns_reply(exact, len, ip, o, 80) <= 80);
        free(p); free(o); free(exact);
    }

    // the same question and answer as in winvoice.py and btmic.swift (FIND_TEST_HEX)
    uint8_t nonce[16], query[FIND_LEN], in[19], here[HERE_LEN] = "OMSR1", port[2] = { 47100 & 255, 47100 >> 8 };
    for (int i = 0; i < 16; i++) nonce[i] = (uint8_t)i;
    find_query(nonce, query);
    CHECK(!memcmp(query, "OMSQ1", 5) && !memcmp(query + 5, nonce, 16));
    size_t m = find_mac_input(nonce, port, in);
    here[5] = port[0]; here[6] = port[1];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)"test-pairing-key", 16, in, m, here + HERE_MAC_OFF);
    CHECK(find_is_reply(here, HERE_LEN) && !find_is_reply(here, HERE_LEN - 1));
    char hex[HERE_LEN * 2 + 1];
    for (int i = 0; i < HERE_LEN; i++) sprintf(hex + 2 * i, "%02x", here[i]);
    CHECK(!strcmp(hex, "4f4d535231fcb7dd9306f51012713b9314105d1c5e2ba6397e3123d84312861206414c1d86581a"));

    printf(fails ? "setup_test FAILED: %d\n" : "setup_test passed\n", fails);
    return fails != 0;
}
