#pragma once
// What a screen says, worked out from the state alone: one picture, one word, at most two lines and
// what the two buttons do. Every state that is not fine names the cause on line 1 and the next step on
// line 2. Plain C without drawing, so tools/test/view_test.c can check every state on a computer.
#include <stdbool.h>
#include <stdint.h>

#include "btmic.h"
#include "inbox.h"
#include "wifimic.h"

typedef enum { TONE_CALM = 0, TONE_OK, TONE_WAIT, TONE_WARN, TONE_BAD, TONE_REC } tone_t;
typedef enum { ART_NONE = 0, ART_MIC, ART_NOTE, ART_WIFI, ART_REC, ART_DOTS, ART_CHECK, ART_ALERT, ART_CROSS, ART_FLAT, ART_ARROW } art_t;

typedef struct {
    char    title[24];
    char    word[24];
    char    line1[40];
    char    line2[40];
    char    front[24];                 // what the front button does now, "" = nothing
    char    side[16];                  // what the side button does now, "" = nothing
    uint8_t tone, art;
    uint8_t limit_s;                   // recording: seconds until it ends by itself
    bool    meter;                     // the microphone is open: show its level
    bool    picture;                   // the first line of the text (a picture) takes the place of line 2
    bool    qr;                        // the setup screen: QR code, hotspot name and password
} view_t;

typedef struct {
    int           bt;                  // btmic_ui_t
    int           wf;                  // wifimic_ui_t
    bool          over_wifi;           // notes travel over Wi-Fi (voice-note screen only)
    btmic_result_t   btres;
    wifimic_result_t wfres;
    wifimic_info_t   wfinfo;
    int           pending, slots;      // notes on the stick, places for notes
    inbox_room_t  room;
    bool          flat;                // lying flat with the flat-mute setting on
    int           pair;                // vox_pair_status: 0 locked, 1 window open, 2 nothing paired yet
    int           ble;                 // ble_presenter_state()
    bool          ble_up;              // ble_presenter_connected()
    bool          picture;             // wifimic_line() has one
    bool          codec_ready, usb_muted;   // USB microphone screen
    const char   *ble_name;
} view_in_t;

void view_note(const view_in_t *in, view_t *v);        // voice notes, kept on the stick until a computer has them
void view_live(const view_in_t *in, view_t *v);        // dictation over Bluetooth
void view_wifi(const view_in_t *in, view_t *v);        // dictation over Wi-Fi
void view_slide(const view_in_t *in, view_t *v);       // slide clicker
void view_usb(const view_in_t *in, view_t *v);         // microphone over the cable
void view_setup(const view_in_t *in, view_t *v);       // "set up Wi-Fi?" before the stick restarts
bool view_wifi_needs_setup(const view_in_t *in);       // the saved settings cannot work: the side button goes to the setup
