#include "inbox.h"

#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "inbox";

#define SECTOR        4096U
#define SLOT_SIZE     0x40000U                     // 256 KB: 1 header sector + payload
#define FRAME_STORED  164U                         // pred(2) idx(1) pad(1) + 160 ADPCM
#define MAGIC_CLEAN   0x314E4C43U                  // "CLN1": slot erased and ready
#define MAGIC_USED    0x44455355U                  // "USED": recording started
#define MAGIC_DONE    0x454E4F44U                  // "DONE": recording sealed
#define MAX_SLOTS     16
#define BLANK         0xFFFFFFFFU
// Where the store lives when the partition table does not list it (images published before 2026-12-31
// shipped a table without it). Must match partitions.csv.
#define FALLBACK_OFF  0x190000U
#define FALLBACK_SIZE 0x300000U

// Header sector words: [0]=CLEAN [1]=USED [2]=DONE [3]=nframes [4]=seq.
// Words are programmed one after another without erasing, so a slot is
// - CLEAN   : word0 only
// - PENDING : word1 and word2 present, or word1 alone with enough audio behind it: a recording cut
//             short by a flat battery or a crash is kept up to its last whole frame
// - anything else needs a full erase.
enum { S_DIRTY = 0, S_CLEAN, S_RECORDING, S_PENDING };

static const esp_partition_t *s_part;
static int      s_slots;
static uint8_t  s_state[MAX_SLOTS];
static uint32_t s_seq[MAX_SLOTS];
static uint32_t s_nframes[MAX_SLOTS];
static uint16_t s_erase_pos[MAX_SLOTS];            // next sector to erase (0..64)
static uint32_t s_next_seq = 1;
static int      s_cur = -1;
static uint32_t s_cur_frames = 0;
static uint16_t s_claimed = 0;                     // bit per slot: an uploader is sending it
static bool     s_fallback = false;                // found at the fixed address, not in the table

// The Bluetooth task and the Wi-Fi task both use the store.
static StaticSemaphore_t s_mu_buf;
static SemaphoreHandle_t s_mu;
static void lock(void)   { if (s_mu) xSemaphoreTake(s_mu, portMAX_DELAY); }
static void unlock(void) { if (s_mu) xSemaphoreGive(s_mu); }

static size_t slot_off(int s) { return (size_t)s * SLOT_SIZE; }

static bool prog32(size_t off, uint32_t v)
{
    return esp_partition_write(s_part, off, &v, sizeof(v)) == ESP_OK;
}

// Whole frames stored in a slot whose recording was never sealed. Every stored frame has a zero pad
// byte and a step index of at most 88; an erased one is all 0xFF.
static uint32_t count_frames(int s)
{
    uint32_t n = 0;
    uint8_t h[4];
    while (n < INBOX_MAX_FRAMES &&
           esp_partition_read(s_part, slot_off(s) + SECTOR + (size_t)n * FRAME_STORED, h, sizeof(h)) == ESP_OK &&
           h[3] == 0 && h[2] <= 88) n++;
    return n;
}

static bool seal(int s, uint32_t frames, uint32_t seq)
{
    uint32_t meta[2] = { frames, seq };
    return esp_partition_write(s_part, slot_off(s) + 12, meta, sizeof(meta)) == ESP_OK &&
           prog32(slot_off(s) + 8, MAGIC_DONE);
}

void inbox_init(void)
{
    if (!s_mu) s_mu = xSemaphoreCreateMutexStatic(&s_mu_buf);
    s_slots = 0; s_next_seq = 1; s_cur = -1; s_claimed = 0; s_fallback = false;
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "inbox");
    if (!s_part) {
        // Refused when it would overlap anything the table does list, or does not fit the chip.
        esp_err_t e = esp_partition_register_external(NULL, FALLBACK_OFF, FALLBACK_SIZE, "inbox",
                                                      ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, &s_part);
        if (e != ESP_OK) { s_part = NULL; ESP_LOGE(TAG, "no store for voice notes: %d", (int)e); return; }
        s_fallback = true;
        ESP_LOGW(TAG, "the partition table has no inbox; using its usual place");
    }
    s_slots = (int)(s_part->size / SLOT_SIZE);
    if (s_slots > MAX_SLOTS) s_slots = MAX_SLOTS;
    bool cut[MAX_SLOTS] = { false };
    for (int i = 0; i < s_slots; i++) {
        uint32_t h[5];
        s_erase_pos[i] = 0;
        s_state[i] = S_DIRTY;
        if (esp_partition_read(s_part, slot_off(i), h, sizeof(h)) != ESP_OK || h[0] != MAGIC_CLEAN) continue;
        if (h[1] == BLANK) {
            s_state[i] = S_CLEAN;
        } else if (h[1] == MAGIC_USED && h[2] == MAGIC_DONE && h[3] >= 1 && h[3] <= INBOX_MAX_FRAMES) {
            s_state[i] = S_PENDING;
            s_nframes[i] = h[3];
            s_seq[i] = h[4];
            if (h[4] >= s_next_seq) s_next_seq = h[4] + 1;
        } else if (h[1] == MAGIC_USED) {
            cut[i] = true;
        }
    }
    // Interrupted recordings are the newest there are: number them after the sealed ones.
    for (int i = 0; i < s_slots; i++) {
        if (!cut[i]) continue;
        uint32_t n = count_frames(i), h[5];
        if (n < INBOX_MIN_FRAMES) continue;                          // a tap, not a note
        s_nframes[i] = n;
        s_seq[i] = s_next_seq++;
        s_state[i] = S_PENDING;
        // Seal it now if the words are untouched; half-written ones stay as they are and are counted again next time.
        if (esp_partition_read(s_part, slot_off(i), h, sizeof(h)) == ESP_OK &&
            h[2] == BLANK && h[3] == BLANK && h[4] == BLANK) seal(i, n, s_seq[i]);
        ESP_LOGW(TAG, "slot %d: rescued %u frames of an interrupted recording", i, (unsigned)n);
    }
    ESP_LOGI(TAG, "%d slots, %d pending", s_slots, inbox_pending());
}

int  inbox_slots(void)       { return s_slots; }
bool inbox_is_fallback(void) { return s_fallback; }

int inbox_pending(void)
{
    int n = 0;
    for (int i = 0; i < s_slots; i++) if (s_state[i] == S_PENDING) n++;
    return n;
}

inbox_room_t inbox_room(void)
{
    if (!s_part) return INBOX_ROOM_MISSING;
    int dirty = 0;
    for (int i = 0; i < s_slots; i++) {
        if (s_state[i] == S_CLEAN) return INBOX_ROOM_OK;
        if (s_state[i] == S_DIRTY) dirty++;
    }
    return dirty ? INBOX_ROOM_CLEANING : INBOX_ROOM_FULL;
}

static int find_state(int st)
{
    for (int i = 0; i < s_slots; i++) if (s_state[i] == st) return i;
    return -1;
}

static bool do_begin(void)
{
    if (!s_part || s_cur >= 0) return false;
    int s = find_state(S_CLEAN);
    if (s < 0) return false;
    if (!prog32(slot_off(s) + 4, MAGIC_USED)) { s_state[s] = S_DIRTY; return false; }
    s_state[s] = S_RECORDING;
    s_cur = s;
    s_cur_frames = 0;
    return true;
}

static bool do_append(int16_t pred, uint8_t idx, const uint8_t adpcm[160])
{
    if (s_cur < 0 || s_cur_frames >= INBOX_MAX_FRAMES) return false;
    uint8_t rec[FRAME_STORED];
    rec[0] = (uint16_t)pred & 0xFF; rec[1] = (uint16_t)pred >> 8; rec[2] = idx; rec[3] = 0;
    memcpy(rec + 4, adpcm, 160);
    size_t off = slot_off(s_cur) + SECTOR + (size_t)s_cur_frames * FRAME_STORED;
    if (esp_partition_write(s_part, off, rec, sizeof(rec)) != ESP_OK) return false;
    s_cur_frames++;
    return true;
}

static bool do_finish(void)
{
    if (s_cur < 0) return false;
    int s = s_cur;
    s_cur = -1;
    if (s_cur_frames < INBOX_MIN_FRAMES) {
        s_state[s] = S_DIRTY; s_erase_pos[s] = 0;
        return false;
    }
    // If sealing fails the audio is still there: keep it, the next boot finds it the same way.
    if (!seal(s, s_cur_frames, s_next_seq)) ESP_LOGW(TAG, "slot %d could not be sealed", s);
    s_nframes[s] = s_cur_frames;
    s_seq[s] = s_next_seq++;
    s_state[s] = S_PENDING;
    ESP_LOGI(TAG, "slot %d sealed: %u frames, seq %u", s, (unsigned)s_nframes[s], (unsigned)s_seq[s]);
    return true;
}

static void do_drop(void)
{
    if (s_cur < 0) return;
    int s = s_cur;
    s_cur = -1;
    s_state[s] = S_DIRTY;                         // header first, so a restart does not take it for a cut recording
    s_erase_pos[s] = esp_partition_erase_range(s_part, slot_off(s), SECTOR) == ESP_OK ? 1 : 0;
}

static bool do_claim(int *slot, uint32_t *nframes)
{
    int best = -1;
    for (int i = 0; i < s_slots; i++) {
        if (s_state[i] == S_PENDING && !(s_claimed & (1U << i)) && (best < 0 || s_seq[i] < s_seq[best])) best = i;
    }
    if (best < 0) return false;
    s_claimed |= (uint16_t)(1U << best);
    *slot = best;
    *nframes = s_nframes[best];
    return true;
}

bool inbox_read(int slot, uint32_t i, int16_t *pred, uint8_t *idx, uint8_t adpcm[160])
{
    if (slot < 0 || slot >= s_slots || s_state[slot] != S_PENDING || i >= s_nframes[slot]) return false;
    uint8_t rec[FRAME_STORED];
    if (esp_partition_read(s_part, slot_off(slot) + SECTOR + (size_t)i * FRAME_STORED,
                           rec, sizeof(rec)) != ESP_OK) return false;
    *pred = (int16_t)(rec[0] | (rec[1] << 8));
    *idx = rec[2];
    memcpy(adpcm, rec + 4, 160);
    return true;
}

static void do_delete(int slot)
{
    if (slot < 0 || slot >= s_slots || s_state[slot] != S_PENDING) return;
    // Erase the header first: from here on the slot can never read as PENDING.
    esp_partition_erase_range(s_part, slot_off(slot), SECTOR);
    s_state[slot] = S_DIRTY;
    s_claimed &= (uint16_t)~(1U << slot);
    s_erase_pos[slot] = 1;                       // header sector already erased
}

// Every used slot is erased as soon as the stick is idle, so a burst of notes finds room.
bool inbox_maintain_needed(void)
{
    return s_part && s_cur < 0 && find_state(S_DIRTY) >= 0;
}

static bool sector_blank(size_t off)
{
    uint8_t buf[256];
    for (size_t o = 0; o < SECTOR; o += sizeof(buf)) {
        if (esp_partition_read(s_part, off + o, buf, sizeof(buf)) != ESP_OK) return false;
        for (size_t k = 0; k < sizeof(buf); k++) if (buf[k] != 0xFF) return false;
    }
    return true;
}

static void do_maintain(void)
{
    if (!inbox_maintain_needed()) return;
    int s = find_state(S_DIRTY);
    size_t base = slot_off(s);
    uint32_t sectors = SLOT_SIZE / SECTOR;
    // Sectors that are blank already (a new stick, a short note) only cost a read: up to 16 a call.
    for (int looked = 0; looked < 16 && s_erase_pos[s] < sectors; looked++) {      // header sector first
        size_t off = base + (size_t)s_erase_pos[s] * SECTOR;
        bool blank = sector_blank(off);
        if (!blank && esp_partition_erase_range(s_part, off, SECTOR) != ESP_OK) return;   // same sector next time
        s_erase_pos[s]++;
        if (!blank) return;
    }
    if (s_erase_pos[s] < sectors) return;
    if (prog32(base, MAGIC_CLEAN)) {
        s_state[s] = S_CLEAN;
        s_erase_pos[s] = 0;
        ESP_LOGI(TAG, "slot %d erased", s);
    } else {
        s_erase_pos[s] = 0;                      // try again from scratch
    }
}

// ---- the public calls, one at a time ------------------------------------------------
bool inbox_begin(void)  { lock(); bool r = do_begin();  unlock(); return r; }
void inbox_drop(void)   { lock(); do_drop(); unlock(); }
bool inbox_finish(void) { lock(); bool r = do_finish(); unlock(); return r; }
bool inbox_append(int16_t pred, uint8_t idx, const uint8_t adpcm[160])
{
    lock(); bool r = do_append(pred, idx, adpcm); unlock(); return r;
}
bool inbox_claim(int *slot, uint32_t *nframes) { lock(); bool r = do_claim(slot, nframes); unlock(); return r; }
void inbox_unclaim(int slot)
{
    lock(); if (slot >= 0 && slot < s_slots) s_claimed &= (uint16_t)~(1U << slot); unlock();
}
void inbox_delete(int slot) { lock(); do_delete(slot); unlock(); }
void inbox_maintain(void)   { lock(); do_maintain(); unlock(); }
