#pragma once
// WHISPER / NOTE: streams the StickS3 microphone to a Mac helper over a custom BLE GATT
// service (docs/BT-MIC.md). Audio is IMA ADPCM, 20 ms per notification, and is
// only captured while the front button is held.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BTMIC_UI_NOLINK = 0,   // not subscribed / not encrypted / MTU too small
    BTMIC_UI_READY,        // link usable, waiting for the button
    BTMIC_UI_REC,          // recording and streaming
    BTMIC_UI_BUSY,         // the Mac is transcribing
    BTMIC_UI_DONE,         // text delivered
    BTMIC_UI_ERR,          // the Mac reported an error
    BTMIC_UI_REC_OFF,      // recording to flash (no Mac in reach)
    BTMIC_UI_SYNC,         // uploading stored recordings
    BTMIC_UI_FULL,         // no room for a note right now; inbox_room() says why
    BTMIC_UI_KEPT,         // the Mac wrote the text down (count of the day: btmic_result)
    BTMIC_UI_UNSURE,       // a live take got no answer; it is kept as a note and sent again
    BTMIC_UI_SAVED,        // a note was stored on the stick
    BTMIC_UI_SHORT,        // too short to be a note: nothing was stored
} btmic_ui_t;

typedef struct {
    uint8_t  outcome;      // OUT_* of stick_msg.h, 0 = the Mac did not say
    uint16_t count;        // takes written down today, as counted by the Mac
    bool     live;         // about a live take (stored recordings do not beep)
    bool     flat;         // the live take was recorded lying flat (muted)
    uint8_t  seq;          // changes whenever a new result arrives
} btmic_result_t;

// Supplies mono 16 kHz int16 samples (blocking). Returns the number of samples
// read, or a negative value on error.
typedef int (*btmic_read_fn)(int16_t *dst, int n);

// IMA ADPCM encoder shared with the Wi-Fi sender (wifimic.c); same state for both nibbles of a byte.
typedef struct { int pred; int idx; } vox_adpcm_t;
uint8_t vox_adpcm_encode(int16_t sample, vox_adpcm_t *s);

// Starts the sender task. Call once after the codec is ready.
void btmic_init(btmic_read_fn reader);

// GATT service registration (called from the esp_hid component, before the
// GATT server starts) and the hooks esp_hid_gap.c forwards.
int  vox_audio_svc_init(void);
void btmic_on_subscribe(uint16_t conn_handle, uint16_t attr_handle, uint8_t cur_notify);
void btmic_on_disconnect(void);

// Which screens are up: stored recordings upload everywhere but in the USB microphone, clicker and timer
// (a press of the button always wins), flash housekeeping runs only where nothing is streamed live.
void       btmic_set_mode(bool sync_ok, bool maintain_ok);
int        btmic_pending(void);     // recordings stored on the stick
void       btmic_debug(char *buf, size_t n);   // short upload diagnostics for the screen
// Pairing policy (esp_hid_gap.c). vox_pair_open() only sets a flag, so any task may call it;
// vox_pair_service() touches the host and is run by the recording task.
void vox_pair_open(void);
void vox_pair_service(void);
void vox_pair_clear_all(void);       // forget every bonded device (and open the pairing window); done by vox_pair_service()
int  vox_pair_status(int *left_s);   // 0 locked, 1 window open (seconds left), 2 nothing paired yet
bool vox_ble_bonded(void);           // a computer has been paired before (asked of the settings store, so it works before Bluetooth is up)
void vox_pair_info(char *buf, size_t n, char *sec, size_t sn);
extern volatile uint32_t vox_crumb;
extern volatile uint32_t vox_hb_rec;            // last activity marker; checked by the monitor task

bool       btmic_start(bool offline); // live, or stored on the stick (also when live finds no Mac); false if there is no room
void       btmic_stop(void);
bool       btmic_recording(void);
btmic_ui_t btmic_ui_state(void);
void       btmic_result(btmic_result_t *r);
