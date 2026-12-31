// Every state a screen can be in: main/view.c must have a word for it, it must fit the 135 px panel, every
// character must be in the font, and whatever went wrong must come with a cause and a next step.
#include "mocks.h"
#include "stick_msg.h"
#include "talk.h"

#include <stdio.h>

static int fails, states, troubles;
static char seen[600][64]; static int nseen;
#define FAIL(...) do { if (fails++ < 30) { printf("FAIL %s: ", where); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool has_glyphs(const char *s)
{
    while (*s) {
        const uint8_t *p = (const uint8_t *)s;
        uint32_t c = p[0]; int n = 1;
        if (c >= 0xE0) { c = (c & 15) << 12 | (p[1] & 63) << 6 | (p[2] & 63); n = 3; } else if (c >= 0xC0) return false;
        bool ok = false;
        for (int i = 0; i < k_zh_glyph_count && !ok; i++) ok = k_zh_glyphs[i].cp == c;
        if (!ok) return false;
        s += n;
    }
    return true;
}

static void text(const char *where, const char *s, int scale, int room)
{
    if (!has_glyphs(s)) FAIL("a character of \"%s\" is not in the font", s);
    if (zh_text_width(s, scale) > room) FAIL("\"%s\" is %d px wide, %d fit", s, zh_text_width(s, scale), room);
}

static void check(const char *where, const view_in_t *in, void (*make)(const view_in_t *, view_t *))
{
    view_t v, again;
    memset(&v, 0xA5, sizeof(v)); make(in, &v);
    memset(&again, 0x5A, sizeof(again)); make(in, &again);
    if (memcmp(&v, &again, sizeof(v))) FAIL("the same state gives two different views (it would redraw all the time)");
    states++;
    text(where, v.title, 1, LCD_W); text(where, v.word, 2, LCD_W);
    bool foreign = v.qr || !strcmp(v.line1, in->wfinfo.ssid);      // a network name may hold anything
    if (!foreign) text(where, v.line1, 1, LCD_W);
    text(where, v.line2, 1, LCD_W);
    text(where, v.front, 1, LCD_W); text(where, v.side, 1, LCD_W);
    if (19 + zh_text_width(v.front, 1) > LCD_W - 13 - zh_text_width(v.side, 1) - 6 && v.side[0]) FAIL("the button texts run into each other: %s / %s", v.front, v.side);
    if (!v.word[0] && !v.qr) FAIL("no word");
    if (v.tone == TONE_WARN || v.tone == TONE_BAD || v.tone == TONE_WAIT) {
        if (!v.line1[0]) FAIL("\"%s\" does not say why", v.word);
        if (v.tone != TONE_WAIT && !v.line2[0]) FAIL("\"%s\" does not say what to do", v.word);
        if (v.tone != TONE_WAIT) {
            troubles++;
            int i = 0; while (i < nseen && strcmp(seen[i], v.word)) i++;
            if (i == nseen && nseen < 600) strcpy(seen[nseen++], v.word);
        }
    }
    if (v.meter != (v.tone == TONE_REC) && make != view_usb) FAIL("the level meter shows exactly while the microphone records");
}

static void talk(void)
{
    const char *where = "talk";
    talk_t t = { 0 };
#define IS(a, b) do { if ((a) != (b)) FAIL("%s is not %s", #a, #b); } while (0)
    IS(talk_down(&t, false), TALK_START); IS(talk_up(&t, 2000, true), TALK_STOP);               // hold and let go
    IS(talk_down(&t, false), TALK_START); IS(talk_up(&t, 200, true), TALK_NONE);                // tap: goes on
    IS(talk_down(&t, true), TALK_STOP); IS(talk_up(&t, 200, false), TALK_NONE);                 // tap again: ends
    IS(talk_down(&t, false), TALK_START); IS(talk_up(&t, 200, true), TALK_NONE);
    IS(talk_down(&t, true), TALK_STOP); IS(talk_up(&t, 3000, true), TALK_NONE);                 // ending with a long press ends it once
    IS(talk_down(&t, false), TALK_START); IS(talk_up(&t, 100, false), TALK_NONE);               // refused or ended by itself
    IS(talk_down(&t, false), TALK_START); IS(talk_up(&t, 40000, false), TALK_NONE);             // the 30 s ran out while held
}

int main(void)
{
    static const inbox_room_t rooms[] = { INBOX_ROOM_OK, INBOX_ROOM_CLEANING, INBOX_ROOM_FULL, INBOX_ROOM_MISSING };
    static const int bles[] = { 0, 1, 6, 8, 61, 71, 72, 92, 93, 98 };
    char where[160];
    view_in_t in;
    for (int bt = 0; bt <= BTMIC_UI_SHORT; bt++) for (int wf = 0; wf <= WIFIMIC_UI_UNSURE; wf++) for (int room = 0; room < 4; room++)
    for (int bits = 0; bits < 64; bits++) {
        memset(&in, 0, sizeof(in));
        in.ble_name = "StickS3 Remote"; in.slots = 12;
        in.bt = bt; in.wf = wf; in.room = rooms[room];
        in.pending = bits & 1 ? 12 : 0; in.flat = bits & 2; in.wfinfo.stores_notes = bits & 4; in.over_wifi = bits & 8;
        in.ble_up = bits & 16; in.wfinfo.uploading = in.wfres.prev_fail = bits & 32;
        in.pair = bits % 3; in.ble = bles[(bits + bt) % 10]; in.btres.count = in.wfres.count = bits & 1 ? 65535 : bits;
        strcpy(in.wfinfo.ssid, bits & 4 ? "A network with a very long name!" : "home"); strcpy(in.wfinfo.ap_pass, "CEFHJKMNPTWX3479");
        for (int o = 0; o <= OUT_NOT_PASTED; o++) {
            in.btres.outcome = in.wfres.outcome = o; in.wfinfo.why = o % 4; in.wfinfo.code = 255; in.wfinfo.key_mismatch = o & 1;
            in.wfinfo.leaving = o % 3; in.btres.flat = in.wfres.flat = bits & 2; in.codec_ready = o & 1; in.usb_muted = o & 2; in.picture = o & 1;
#define V(fn) do { snprintf(where, sizeof(where), #fn " bt=%d wifi=%d room=%d bits=%d outcome=%d", bt, wf, room, bits, o); check(where, &in, fn); } while (0)
            V(view_note); V(view_live); V(view_wifi); V(view_slide); V(view_usb); V(view_setup);
        }
    }
    talk();
    // menu entries fit as well
    snprintf(where, sizeof(where), "menu");
    for (int page = 0; page < 2; page++) {
        g_menu_tools = page;
        for (int i = 0; i < launcher_count(); i++) { text(where, launcher_app(i)->name_zh, 2, LCD_W); text(where, launcher_app(i)->desc_zh, 1, LCD_W); }
    }
    printf("%d views checked; %d different things can go wrong, each says why and what to do:", states, nseen);
    for (int i = 0; i < nseen; i++) printf(" %s", seen[i]);
    printf("\n%s\n", fails ? "view_test FAILED" : "view_test passed");
    return fails != 0;
}
