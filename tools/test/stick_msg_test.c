// Host-side check of main/stick_msg.h:  cc -I main -o /tmp/stick_msg_test tools/test/stick_msg_test.c && /tmp/stick_msg_test
#include <stdio.h>
#include <string.h>
#include "stick_msg.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
    stick_result_t r;
    uint8_t ok[6] = { 'R', OUT_KEPT, 0x34, 0x12, 12, 0 };
    CHECK(stick_msg_result(ok, 6, &r) && r.outcome == OUT_KEPT && r.session == 0x1234 && r.count == 12);
    CHECK(!stick_msg_result(ok, 5, &r));
    CHECK(!stick_msg_result(ok, 7, &r));
    ok[1] = 0; CHECK(!stick_msg_result(ok, 6, &r));
    ok[1] = 6; CHECK(!stick_msg_result(ok, 6, &r));
    ok[1] = OUT_NOT_PASTED; ok[0] = 'C'; CHECK(!stick_msg_result(ok, 6, &r));

    stick_line_t l;
    uint8_t m[6 + 16 * 16];
    memset(m, 0xAA, sizeof(m));
    m[0] = 'L'; m[1] = 7; m[2] = 0; m[3] = 128; m[4] = 16; m[5] = 0;
    CHECK(stick_msg_line(m, 6 + 16 * 16, &l) && l.w == 128 && l.h == 16 && l.session == 7 && l.bits == m + 6);
    CHECK(!stick_msg_line(m, 6 + 16 * 16 - 1, &l));      // length does not match w*h
    CHECK(!stick_msg_line(m, 6 + 16 * 16 + 1, &l));
    m[3] = 12; CHECK(!stick_msg_line(m, 6 + 2 * 16, &l)); // width not a multiple of 8
    m[3] = 136; CHECK(!stick_msg_line(m, 6 + 17 * 16, &l)); // wider than 128
    m[3] = 128; m[4] = 0; CHECK(!stick_msg_line(m, 6, &l));
    m[4] = 33; CHECK(!stick_msg_line(m, 6 + 16 * 33, &l));
    m[4] = 16; m[5] = 1; CHECK(!stick_msg_line(m, 6 + 16 * 16, &l)); // flags must be 0
    m[5] = 0; m[3] = 128; m[4] = 32;
    CHECK(MSG_PLAIN_MAX >= 6 + 16 * 32);                  // the largest legal 'L' fits the stick's buffer

    printf(fails ? "stick_msg_test FAILED: %d\n" : "stick_msg_test passed\n", fails);
    return fails != 0;
}
