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

void         wifimic_enter(void);            // start Wi-Fi on first use
wifimic_ui_t wifimic_ui_state(void);
bool         wifimic_start(void);            // front button down; false if there is no link
void         wifimic_stop(void);             // front button up
bool         wifimic_recording(void);
void         wifimic_request_setup(void);    // save what is only in RAM, then reboot into the setup hotspot
void         wifimic_result(wifimic_result_t *r);
// The first line of the last take as a 1-bit picture (stick_msg.h 'L'); false when there is none or it timed out.
bool         wifimic_line(const uint8_t **bits, int *w, int *h);
void         wifimic_wipe_line(void);        // forget the picture (leaving the app, link lost, next take)

typedef enum { WIFIMIC_WHY_NONE = 0, WIFIMIC_WHY_NOT_FOUND, WIFIMIC_WHY_PASSWORD, WIFIMIC_WHY_OTHER } wifimic_why_t;
typedef struct {
    char    ssid[33];       // the network, or the setup hotspot while that is up
    char    ap_pass[17];    // password of the setup hotspot
    wifimic_why_t why;      // why the network cannot be joined
    uint8_t code;           // the driver's reason number (esp_wifi_types.h)
    bool    key_mismatch;   // the computer has another pairing key
    bool    uploading;      // a stored note is being sent
    bool    stores_notes;   // this computer files stored notes
    uint8_t leaving;        // before the restart into the setup: 1 saving recordings, 2 no room for them
} wifimic_info_t;
void wifimic_info(wifimic_info_t *i);

bool wifimic_configured(void);      // Wi-Fi has been set up on this stick
bool wifimic_open_at_boot(void);    // the setup restarted the stick: go back to the Wi-Fi app (asks once)
void wifimic_ble_starting(void);    // Bluetooth is about to start: let the two radios share the antenna
