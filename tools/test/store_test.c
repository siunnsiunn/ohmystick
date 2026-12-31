// The voice-note store and the live-take buffer against a pretend flash chip whose power fails at
// every possible moment. Run by tools/test/run.sh.
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_partition.h"
#include "inbox.h"
#include "take.h"

#define SIZE  0x300000u
#define SLOTS 12
static uint8_t flash[SIZE];
static esp_partition_t part = { SIZE };
static int  in_table = 1, can_register = 1;
static long budget = -1;                 // bytes that can still be programmed before the power fails; -1 = never
static jmp_buf power_cut;
static long programmed;
static int fail_writes_after = -1;
int sem_boot = 1;
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #c); fails++; } } while (0)

void sem_deadlock(void) { printf("FAIL: the store locked itself twice\n"); exit(1); }
const esp_partition_t *esp_partition_find_first(int t, esp_partition_subtype_t s, const char *l) { (void)t; (void)s; (void)l; return in_table ? &part : NULL; }
esp_err_t esp_partition_register_external(void *c, size_t off, size_t size, const char *l, int t, esp_partition_subtype_t s, const esp_partition_t **out)
{
    (void)c; (void)l; (void)t; (void)s;
    if (!can_register || off != 0x190000 || size != SIZE) return ESP_FAIL;
    *out = &part; return ESP_OK;
}
esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *d, size_t n) { (void)p; if (off + n > SIZE) return ESP_FAIL; memcpy(d, flash + off, n); return ESP_OK; }
esp_err_t esp_partition_write(const esp_partition_t *p, size_t off, const void *s, size_t n)
{
    (void)p;
    if (off + n > SIZE) return ESP_FAIL;
    if (fail_writes_after >= 0 && fail_writes_after-- == 0) { fail_writes_after = 0; return ESP_FAIL; }
    for (size_t i = 0; i < n; i++) {
        if (budget == 0) longjmp(power_cut, 1);
        if (budget > 0) budget--;
        flash[off + i] &= ((const uint8_t *)s)[i];
        programmed++;
    }
    return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t n)
{
    (void)p;
    if (off % 4096 || n % 4096 || off + n > SIZE) return ESP_FAIL;
    memset(flash + off, 0xFF, n);
    return ESP_OK;
}

static void new_stick(void) { memset(flash, 0xFF, SIZE); in_table = can_register = 1; budget = -1; fail_writes_after = -1; inbox_init(); }
static int  settle(void)    { int n = 0; while (inbox_maintain_needed() && n < 100000) { inbox_maintain(); n++; } return n; }
static void frame(uint8_t out[160], uint32_t id, uint32_t i) { for (int k = 0; k < 160; k++) out[k] = (uint8_t)(id * 31 + i * 7 + k); }
static bool rec(uint32_t id, uint32_t n)
{
    uint8_t f[160];
    if (!inbox_begin()) return false;
    for (uint32_t i = 0; i < n; i++) { frame(f, id, i); if (!inbox_append((int16_t)(id * 1000 + i), (uint8_t)(i % 89), f)) break; }
    return inbox_finish();
}
static bool same(int slot, uint32_t id, uint32_t from, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        int16_t p; uint8_t x, a[160], b[160];
        if (!inbox_read(slot, i, &p, &x, a)) return false;
        frame(b, id, from + i);
        if (p != (int16_t)(id * 1000 + from + i) || x != (from + i) % 89 || memcmp(a, b, 160)) return false;
    }
    return true;
}

static void reasons(void)
{
    new_stick();
    CHECK(inbox_room() == INBOX_ROOM_CLEANING);            // brand new: not "full"
    CHECK(settle() <= 4 * SLOTS + SLOTS);                  // blank flash is ready after a handful of calls
    CHECK(inbox_room() == INBOX_ROOM_OK && inbox_slots() == SLOTS);
    for (int i = 0; i < SLOTS; i++) CHECK(rec((uint32_t)i, 20));
    CHECK(inbox_room() == INBOX_ROOM_FULL && inbox_pending() == SLOTS && !inbox_begin());
    int s; uint32_t n;
    CHECK(inbox_claim(&s, &n) && n == 20 && same(s, 0, 0, 20));       // oldest first
    inbox_delete(s);
    CHECK(inbox_room() == INBOX_ROOM_CLEANING);
    settle();
    CHECK(inbox_room() == INBOX_ROOM_OK);
    in_table = 0; inbox_init();                            // the table of the published Wi-Fi images
    CHECK(inbox_is_fallback() && inbox_pending() == SLOTS - 1 && inbox_room() == INBOX_ROOM_OK);
    can_register = 0; inbox_init();
    CHECK(inbox_room() == INBOX_ROOM_MISSING && inbox_pending() == 0 && !inbox_begin() && !inbox_maintain_needed());
}

static void two_uploaders(void)
{
    new_stick(); settle();
    CHECK(rec(1, 20) && rec(2, 30));
    int a, b, c; uint32_t n;
    CHECK(inbox_claim(&a, &n) && n == 20 && inbox_claim(&b, &n) && n == 30 && a != b && !inbox_claim(&c, &n));
    inbox_unclaim(a);
    CHECK(inbox_claim(&c, &n) && c == a);
    inbox_delete(b); inbox_delete(a);
    CHECK(inbox_pending() == 0);
    CHECK(!rec(3, 5));                                     // a tap is not a note
}

// Two notes are on the stick, a third is being recorded, and the power fails after `cut` bytes.
static void cut_at(long cut, long *missing)
{
    memset(flash, 0xFF, SIZE); budget = -1; inbox_init(); settle();
    bool ok = rec(1, 40) && rec(2, 25);
    CHECK(ok);
    budget = cut;
    if (setjmp(power_cut) == 0) { rec(3, 60); budget = -1; }
    sem_boot++;
    budget = -1;
    long audio = (cut - 4) / 164;                          // 4 bytes mark the slot, then whole frames
    if (audio < 0) audio = 0;
    if (audio > 60) audio = 60;
    // The frame being written when the power went counts as well once its first 4 bytes are there.
    long begun = cut < 4 ? 0 : (cut - 4 + 160) / 164;
    if (begun > 60) begun = 60;
    int want = begun >= INBOX_MIN_FRAMES ? 3 : 2;
    for (int boot = 0; boot < 2; boot++) {                 // and it survives another restart unchanged
        inbox_init();
        if (inbox_pending() != want) { (*missing)++; return; }
        int s; uint32_t n;
        bool good = inbox_claim(&s, &n) && n == 40 && same(s, 1, 0, 40) && inbox_claim(&s, &n) && n == 25 && same(s, 2, 0, 25);
        if (want == 3) good = good && inbox_claim(&s, &n) && n >= (uint32_t)audio && n <= (uint32_t)audio + 1 && same(s, 3, 0, (uint32_t)audio);
        if (!good) { (*missing)++; return; }
    }
}
static void power_cuts(void)
{
    in_table = 1;
    long total = 4 + 60 * 164 + 12, missing = 0, tried = 0;
    for (long c = 0; c <= total; c += (c > 200 && c < total - 200 && c % 164 > 6 && c % 164 < 158) ? 19 : 1) { cut_at(c, &missing); tried++; }
    printf("power cut at %ld moments of a recording: %ld lost or damaged a note\n", tried, missing);
    CHECK(missing == 0);
}

static uint8_t mem[TAKE_COUNT * TAKE_MAX_FRAMES * TAKE_FRAME];
static int take(uint32_t id, uint32_t n, take_via_t via, uint16_t sess)
{
    int t = take_begin(via, sess);
    uint8_t f[160];
    for (uint32_t i = 0; i < n; i++) { frame(f, id, i); take_add(t, (int16_t)(id * 1000 + i), (uint8_t)(i % 89), f); }
    return t;
}
static void takes(void)
{
    int s; uint32_t n;
    new_stick(); settle(); take_init(mem, sizeof(mem));
    take_sent(take(1, 100, TAKE_WIFI, 7), 0);
    CHECK(!take_answer(TAKE_BLE, 7, false) && !take_answer(TAKE_WIFI, 8, false) && take_answer(TAKE_WIFI, 7, false));
    CHECK(!take_flush_pending() && inbox_pending() == 0);                        // written down: nothing is kept
    take_sent(take(2, 100, TAKE_WIFI, 8), 0);
    CHECK(take_answer(TAKE_WIFI, 8, true) && take_flush() == 1);                  // transcription failed: kept
    CHECK(inbox_claim(&s, &n) && n == 100 && same(s, 2, 0, 100)); inbox_delete(s);
    take_keep(take(3, 3000, TAKE_WIFI, 9));                                      // link lost at the end of a full minute
    CHECK(take_flush() == 2 && inbox_claim(&s, &n) && n == 1500 && same(s, 3, 0, 1500));
    CHECK(inbox_claim(&s, &n) && n == 1500 && same(s, 3, 1500, 1500));
    new_stick(); settle(); take_init(mem, sizeof(mem));
    take_sent(take(4, 50, TAKE_BLE, 1), 1000);
    CHECK(take_expire(60999, 60000) == 0 && take_expire(61000, 60000) == 1 && take_flush() == 1);
    take_sent(take(5, 50, TAKE_BLE, 2), 0); take_sent(take(6, 50, TAKE_WIFI, 2), 0);
    take_link_lost(TAKE_BLE);
    CHECK(take_flush() == 1 && take_flush() == 0 && take_answer(TAKE_WIFI, 2, false));
    take_keep(take(7, 5, TAKE_BLE, 3)); CHECK(!take_flush_pending());            // too short to be worth keeping
    // the store is full: kept takes wait in RAM and go in as soon as there is room
    new_stick(); settle(); take_init(mem, sizeof(mem));
    for (int i = 0; i < SLOTS; i++) CHECK(rec((uint32_t)i, 20));
    for (uint32_t i = 0; i < TAKE_COUNT; i++) take_keep(take(20 + i, 30, TAKE_WIFI, (uint16_t)(50 + i)));
    CHECK(take_flush() == 0 && take_flush_pending() && take_begin(TAKE_WIFI, 99) == -1);
    CHECK(inbox_claim(&s, &n)); inbox_delete(s); settle();
    CHECK(take_flush() == 1 && take_begin(TAKE_WIFI, 99) >= 0);
    // a flash write fails half way: both halves are kept
    new_stick(); settle(); take_init(mem, sizeof(mem));
    take_keep(take(8, 100, TAKE_WIFI, 1));
    fail_writes_after = 41;                                                     // the mark, then 40 frames
    take_flush(); fail_writes_after = -1; inbox_init(); settle(); while (take_flush()) {}
    uint32_t got = 0; while (inbox_claim(&s, &n)) got += n;
    CHECK(got >= 100);
}

static void pause_for_the_user(void)
{
    int s; uint32_t n;
    new_stick(); settle(); take_init(mem, sizeof(mem));
    take_keep(take(9, 100, TAKE_WIFI, 1));
    take_pause(true);
    CHECK(take_flush() == 0 && inbox_pending() == 0 && take_flush_pending());
    CHECK(rec(10, 20));                                                         // the user's note goes first
    inbox_init();                                                              // the half-moved copy left no trace
    CHECK(inbox_pending() == 1);
    take_pause(false); settle();
    CHECK(take_flush() == 1 && inbox_claim(&s, &n) && same(s, 10, 0, 20) && inbox_claim(&s, &n) && n == 100 && same(s, 9, 0, 100));
}

int main(void)
{
    reasons(); two_uploaders(); power_cuts(); takes(); pause_for_the_user();
    printf(fails ? "store_test FAILED: %d\n" : "store_test passed\n", fails);
    return fails != 0;
}
