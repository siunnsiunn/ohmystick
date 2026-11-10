#pragma once
// WIFI: the WHISPER flow over Wi-Fi instead of BLE (docs/WIFI-PLAN.md).
// The stick joins the Wi-Fi network, opens a TCP connection to winvoice on the PC, proves it knows
// the pairing key and encrypts everything after that. It sends the same frames as
// docs/BT-MIC.md, each prefixed with its length.
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum {
    WIFIMIC_UI_OFF = 0,     // radio not started yet
    WIFIMIC_UI_SETUP,       // setup hotspot is up, waiting for the phone
    WIFIMIC_UI_SAVED,       // settings saved, restarting
    WIFIMIC_UI_WIFI,        // joining the Wi-Fi network
    WIFIMIC_UI_TAILNET,     // joining the tailnet
    WIFIMIC_UI_PEER,        // connecting to winvoice on the PC
    WIFIMIC_UI_READY,       // link usable, waiting for the button
    WIFIMIC_UI_REC,         // recording and streaming
    WIFIMIC_UI_BUSY,        // the PC is transcribing
    WIFIMIC_UI_DONE,        // text delivered
    WIFIMIC_UI_ERR,         // the PC reported an error (details: wifimic_result)
    WIFIMIC_UI_KEPT,        // the PC wrote the text down (count of the day: wifimic_result)
    WIFIMIC_UI_UNSURE,      // no answer from the PC: check the computer
} wifimic_ui_t;

typedef struct {
    uint8_t  outcome;       // OUT_* of stick_msg.h for the last take, 0 = the PC did not say
    uint16_t count;         // takes written down today, as counted by the PC
    bool     flat;          // the take was recorded lying flat (muted)
    bool     prev_fail;     // the take before it failed (show for a while)
    uint8_t  seq;           // changes whenever a new result arrives
} wifimic_result_t;

void         wifimic_enter(void);            // app entered: start Wi-Fi + tailnet on first use
wifimic_ui_t wifimic_ui_state(void);
bool         wifimic_start(void);            // front button down; false if there is no link
void         wifimic_stop(void);             // front button up
bool         wifimic_recording(void);
void         wifimic_request_setup(void);    // reboot into the setup hotspot
void         wifimic_result(wifimic_result_t *r);
// The first line of the last take as a 1-bit picture (stick_msg.h 'L'); false when there is none or it timed out.
bool         wifimic_line(const uint8_t **bits, int *w, int *h);
void         wifimic_wipe_line(void);        // forget the picture (leaving the app, link lost, next take)

// Screen details for the current state: setup hotspot name / password / address,
// or the Wi-Fi name, the PC address and whether the tunnel is direct or relayed.
void wifimic_detail(char *a, size_t an, char *b, size_t bn);
