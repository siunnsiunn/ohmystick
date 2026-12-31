#pragma once
// Voice notes kept on the stick: IMA ADPCM frames in the raw "inbox" partition until a computer has
// confirmed them (docs/BT-MIC.md). A recording cut short by power loss is found again at the next boot.
#include <stdbool.h>
#include <stdint.h>

#define INBOX_MAX_FRAMES 1500          // 30 s at 20 ms per frame
#define INBOX_MIN_FRAMES 15            // shorter than 0.3 s is discarded

typedef enum {
    INBOX_ROOM_OK = 0,                 // an erased slot is ready
    INBOX_ROOM_CLEANING,               // delivered notes are being erased: ready in a few seconds
    INBOX_ROOM_FULL,                   // every slot holds a note that no computer has yet
    INBOX_ROOM_MISSING,                // this stick has no store at all (wrong partition table)
} inbox_room_t;

void inbox_init(void);                 // locate the partition, scan the slots, rescue cut recordings
int  inbox_slots(void);
int  inbox_pending(void);              // recordings waiting to be uploaded
inbox_room_t inbox_room(void);         // can a note be recorded now, and if not, why
bool inbox_is_fallback(void);          // the table lacks the partition; its usual place is used

bool inbox_begin(void);                // claim an erased slot
bool inbox_append(int16_t pred, uint8_t idx, const uint8_t adpcm[160]);
bool inbox_finish(void);               // seal; false (and discarded) if too short
void inbox_drop(void);                 // give up on the recording in progress, leaving nothing behind

// Uploading: claim the oldest note nobody else is sending; then either delete it (the computer
// confirmed it) or unclaim it (try again later).
bool inbox_claim(int *slot, uint32_t *nframes);
void inbox_unclaim(int slot);
bool inbox_read(int slot, uint32_t i, int16_t *pred, uint8_t *idx, uint8_t adpcm[160]);
void inbox_delete(int slot);

// Erases at most one flash sector of housekeeping per call. Flash erases stall
// the CPU for tens of ms, so call it only while the stick is idle.
bool inbox_maintain_needed(void);
void inbox_maintain(void);
