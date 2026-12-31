#include "take.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "inbox.h"

typedef enum { T_FREE = 0, T_REC, T_WAIT, T_KEEP } state_t;
typedef struct { volatile uint8_t state; uint8_t via; uint16_t session; uint32_t n, flushed, sent_ms, order; } take_t;

static take_t   s_t[TAKE_COUNT];
static uint8_t *s_mem;
static uint32_t s_order;
static volatile bool s_pause = false;
static StaticSemaphore_t s_mu_buf;                 // beginning a take and flushing kept ones run in different tasks
static SemaphoreHandle_t s_mu;
static void lock(void)   { if (s_mu) xSemaphoreTake(s_mu, portMAX_DELAY); }
static void unlock(void) { if (s_mu) xSemaphoreGive(s_mu); }
static int  do_flush(void);

void take_pause(bool on) { s_pause = on; }

static uint8_t *frame_at(int t, uint32_t i) { return s_mem + ((size_t)t * TAKE_MAX_FRAMES + i) * TAKE_FRAME; }

void take_init(void *mem, size_t bytes)
{
    if (!s_mu) s_mu = xSemaphoreCreateMutexStatic(&s_mu_buf);
    memset(s_t, 0, sizeof(s_t));
    s_pause = false;
    s_mem = bytes >= (size_t)TAKE_COUNT * TAKE_MAX_FRAMES * TAKE_FRAME ? mem : NULL;
}

static int free_slot(void)
{
    for (int i = 0; i < TAKE_COUNT; i++) if (s_t[i].state == T_FREE) return i;
    return -1;
}

static int do_begin(take_via_t via, uint16_t session)
{
    if (!s_mem) return -1;
    int t = free_slot();
    if (t < 0) {                                   // every place is waiting for an answer: store the oldest
        int old = -1;
        for (int i = 0; i < TAKE_COUNT; i++)
            if (s_t[i].state != T_REC && (old < 0 || s_t[i].order < s_t[old].order)) old = i;
        if (old < 0) return -1;
        s_t[old].state = T_KEEP;
        bool p = s_pause;
        s_pause = false;
        do_flush();
        s_pause = p;
        t = free_slot();
        if (t < 0) return -1;                      // the store is full too: do not overwrite anything
    }
    s_t[t] = (take_t){ .state = T_REC, .via = (uint8_t)via, .session = session, .order = ++s_order };
    return t;
}

int take_begin(take_via_t via, uint16_t session)
{
    lock(); int t = do_begin(via, session); unlock(); return t;
}

bool take_add(int t, int16_t pred, uint8_t idx, const uint8_t adpcm[160])
{
    if (t < 0 || s_t[t].state != T_REC || s_t[t].n >= TAKE_MAX_FRAMES) return false;
    uint8_t *f = frame_at(t, s_t[t].n);
    f[0] = (uint8_t)((uint16_t)pred & 0xFF); f[1] = (uint8_t)((uint16_t)pred >> 8); f[2] = idx; f[3] = 0;
    memcpy(f + 4, adpcm, 160);
    s_t[t].n++;
    return true;
}

bool take_get(int t, uint32_t i, int16_t *pred, uint8_t *idx, uint8_t adpcm[160])
{
    if (t < 0 || i >= s_t[t].n) return false;
    const uint8_t *f = frame_at(t, i);
    *pred = (int16_t)(f[0] | (f[1] << 8)); *idx = f[2];
    memcpy(adpcm, f + 4, 160);
    return true;
}

void take_sent(int t, uint32_t now_ms) { if (t >= 0) { s_t[t].sent_ms = now_ms; s_t[t].state = T_WAIT; } }
void take_drop(int t)                  { if (t >= 0) s_t[t].state = T_FREE; }
void take_keep(int t)
{
    if (t >= 0) s_t[t].state = s_t[t].n >= INBOX_MIN_FRAMES ? T_KEEP : T_FREE;
}

bool take_answer(take_via_t via, uint16_t session, bool keep)
{
    for (int i = 0; i < TAKE_COUNT; i++) {
        if (s_t[i].state != T_WAIT || s_t[i].via != via || s_t[i].session != session) continue;
        if (keep) take_keep(i); else take_drop(i);
        return true;
    }
    return false;
}

void take_busy(take_via_t via, uint16_t session, uint32_t now_ms)
{
    for (int i = 0; i < TAKE_COUNT; i++)
        if (s_t[i].state == T_WAIT && s_t[i].via == via && s_t[i].session == session) s_t[i].sent_ms = now_ms;
}

void take_link_lost(take_via_t via)
{
    for (int i = 0; i < TAKE_COUNT; i++) if (s_t[i].state == T_WAIT && s_t[i].via == via) take_keep(i);
}

int take_expire(uint32_t now_ms, uint32_t limit_ms)
{
    int n = 0;
    for (int i = 0; i < TAKE_COUNT; i++)
        if (s_t[i].state == T_WAIT && now_ms - s_t[i].sent_ms >= limit_ms) { take_keep(i); n++; }
    return n;
}

bool take_flush_pending(void)
{
    for (int i = 0; i < TAKE_COUNT; i++) if (s_t[i].state == T_KEEP) return true;
    return false;
}

int take_flush(void) { lock(); int n = do_flush(); unlock(); return n; }

static int do_flush(void)
{
    int t = -1;
    for (int i = 0; i < TAKE_COUNT; i++)
        if (s_t[i].state == T_KEEP && (t < 0 || s_t[i].order < s_t[t].order)) t = i;
    if (t < 0) return 0;
    int notes = 0;
    while (s_t[t].flushed < s_t[t].n) {
        uint32_t left = s_t[t].n - s_t[t].flushed;
        uint32_t want = left > INBOX_MAX_FRAMES ? INBOX_MAX_FRAMES : left;
        if (want < INBOX_MIN_FRAMES) break;        // the last fraction of a second of a 30 s boundary
        if (!inbox_begin()) return notes;          // no room now: the rest stays in RAM and is tried again
        uint32_t i = 0;
        for (; i < want && !s_pause; i++) {
            const uint8_t *f = frame_at(t, s_t[t].flushed + i);
            if (!inbox_append((int16_t)(f[0] | (f[1] << 8)), f[2], f + 4)) break;
        }
        if (s_pause) { inbox_drop(); return notes; }
        bool sealed = inbox_finish();
        if (sealed) { s_t[t].flushed += i; notes++; }
        if (i < want) return notes;                // a flash write failed: go on from here with a fresh slot next time
        if (!sealed) return notes;
    }
    s_t[t].state = T_FREE;
    return notes;
}
