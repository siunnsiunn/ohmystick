#pragma once
// One way to talk in every voice app: hold the front button and let go to finish, or tap once to
// start and tap again to finish. Plain C, checked by tools/test/run.sh.
#include <stdbool.h>
#include <stdint.h>

#define TALK_TAP_MS 400                 // released sooner than this: a tap, so keep recording

typedef struct { bool latched, stopping; } talk_t;
typedef enum { TALK_NONE = 0, TALK_START, TALK_STOP } talk_do_t;

static inline talk_do_t talk_down(talk_t *t, bool recording)
{
    t->stopping = recording;            // this press ends a hands-free take; its release means nothing
    if (recording) { t->latched = false; return TALK_STOP; }
    t->latched = false;
    return TALK_START;
}

static inline talk_do_t talk_up(talk_t *t, uint32_t held_ms, bool recording)
{
    if (t->stopping || !recording) { t->stopping = false; return TALK_NONE; }
    if (held_ms < TALK_TAP_MS) { t->latched = true; return TALK_NONE; }
    return TALK_STOP;
}
