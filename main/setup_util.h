#pragma once
// The parts of the phone setup and of finding the computer that need no radio. Plain C, checked on a
// computer by tools/test/run.sh.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SETUP_KEY_MIN 12

// Copies form field `name` from an x-www-form-urlencoded body, decoded. false = not in the form.
bool form_field(const char *body, const char *name, char *out, size_t n);

typedef enum { SETUP_OK = 0, SETUP_NO_SSID, SETUP_SHORT_PASS, SETUP_SHORT_KEY } setup_err_t;
setup_err_t setup_check(const char *ssid, const char *pass, const char *key);

// "WIFI:T:WPA;S:..;P:..;;" for a phone camera; false if it does not fit.
bool setup_wifi_qr(const char *ssid, const char *pass, char *out, size_t n);

// Captive portal: answers every IPv4 name lookup with `ip`, so the phone opens the setup page by itself.
// Returns the length of the answer, 0 = not a question worth answering.
size_t setup_dns_reply(const uint8_t *q, size_t qn, const uint8_t ip[4], uint8_t *out, size_t on);

// Finding the computer: the stick broadcasts FIND + 16 random bytes on UDP; a computer that knows the
// pairing key answers HERE + its TCP port + HMAC-SHA256(key, 'D' nonce port).
#define FIND_LEN     21
#define HERE_LEN     39
#define HERE_MAC_OFF 7
void   find_query(const uint8_t nonce[16], uint8_t out[FIND_LEN]);
size_t find_mac_input(const uint8_t nonce[16], const uint8_t port_le[2], uint8_t out[19]);
bool   find_is_reply(const uint8_t *p, size_t n);
