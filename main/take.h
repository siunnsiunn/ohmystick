#pragma once
// Live takes, kept in RAM until the computer has said how they ended. A take that never got an answer
// (link lost, computer asleep, transcription failed) is moved to the voice-note store and sent again
// later, so nothing that was said disappears. Plain C: tools/test/run.sh checks it on a computer.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TAKE_MAX_FRAMES 3000           // 60 s
#define TAKE_FRAME      164            // pred(2) idx(1) pad(1) + 160 ADPCM
#define TAKE_COUNT      3              // takes that can wait for an answer at the same time

typedef enum { TAKE_BLE = 0, TAKE_WIFI = 1 } take_via_t;

void take_init(void *mem, size_t bytes);           // bytes >= TAKE_COUNT * TAKE_MAX_FRAMES * TAKE_FRAME, else takes are not kept
int  take_begin(take_via_t via, uint16_t session); // -1: no memory; the take is then only streamed
bool take_add(int t, int16_t pred, uint8_t idx, const uint8_t adpcm[160]);
bool take_get(int t, uint32_t i, int16_t *pred, uint8_t *idx, uint8_t adpcm[160]);   // a frame added before
void take_sent(int t, uint32_t now_ms);            // all of it went out: wait for the answer
void take_keep(int t);                             // it did not get through: move it to the store
void take_drop(int t);
// The computer answered. keep = it has no text (transcription failed), so try again later.
// Returns false when no such take is waiting.
bool take_answer(take_via_t via, uint16_t session, bool keep);
void take_busy(take_via_t via, uint16_t session, uint32_t now_ms);   // still being transcribed: wait longer
void take_link_lost(take_via_t via);
int  take_expire(uint32_t now_ms, uint32_t limit_ms);     // answers overdue: these takes are kept; returns how many
// Moves one kept take into the store (one or two notes of 30 s). Returns the notes written; 0 = nothing to do or no room.
// Stops within one frame (and starts that note over later) while take_pause(true) is in force: call it
// when the user wants to record, false when the recording is over.
int  take_flush(void);
void take_pause(bool on);
bool take_flush_pending(void);
