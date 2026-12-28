#pragma once
// PC -> stick messages added after docs/BT-MIC.md v1.3 ('R' result, 'L' first line). Plain C with no
// ESP dependency, so tools/test/stick_msg_test.c can check it on the Mac. Keep this file free of
// non-ASCII text: tools/font/gen_zh_font.py scans main/*.c only, but the habit is cheap.
//
//   'R' (6 bytes):  'R', outcome, session u16, count u16    result of one recording
//   'L' (6+w/8*h):  'L', session u16, w, h, flags, bits     one line of text as a 1-bit picture (Wi-Fi only)
//
// The stick tells the PC what it understands in byte 11 of every frame header (formerly reserved,
// always 0): the PC only sends a message type when the matching bit is set.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAPS_RESULT  0x01     // understands 'R'
#define CAPS_LINE    0x02     // understands 'L'

#define MSG_RESULT   'R'
#define MSG_LINE     'L'
#define MSG_RESULT_LEN 6
#define MSG_PLAIN_MAX  600    // no PC -> stick plaintext is ever longer than this

enum { OUT_KEPT = 1, OUT_SILENT = 2, OUT_FAILED = 3, OUT_EMPTY = 4, OUT_NOT_PASTED = 5 };

#define LINE_MAX_W   128
#define LINE_MAX_H   32

typedef struct { uint8_t outcome; uint16_t session; uint16_t count; } stick_result_t;
typedef struct { uint16_t session; uint8_t w, h; const uint8_t *bits; } stick_line_t;

static inline bool stick_msg_result(const uint8_t *p, size_t n, stick_result_t *out)
{
    if (n != MSG_RESULT_LEN || p[0] != MSG_RESULT) return false;
    if (p[1] < OUT_KEPT || p[1] > OUT_NOT_PASTED) return false;
    out->outcome = p[1];
    out->session = (uint16_t)(p[2] | (p[3] << 8));
    out->count   = (uint16_t)(p[4] | (p[5] << 8));
    return true;
}

static inline bool stick_msg_line(const uint8_t *p, size_t n, stick_line_t *out)
{
    if (n < 6 || p[0] != MSG_LINE) return false;
    uint8_t w = p[3], h = p[4];
    if (w < 8 || w > LINE_MAX_W || (w & 7) || h < 1 || h > LINE_MAX_H || p[5] != 0) return false;
    if (n != (size_t)6 + (size_t)(w / 8) * h) return false;
    out->session = (uint16_t)(p[1] | (p[2] << 8));
    out->w = w; out->h = h; out->bits = p + 6;
    return true;
}
