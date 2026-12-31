// The way through the menus, with the real app table: what the stick opens with and how many presses
// every function is away.
#include "mocks.h"

static int fails, presses;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static void front(uint32_t ms) { presses++; const app_t *a = g_cur; if (!a) { launcher_open(g_menu_sel); return; } if (a->front_down) a->front_down(); if (a->front_up) a->front_up(ms, false); }
static void side(void) { presses++; const app_t *a = g_cur; if (!a) g_menu_sel = (g_menu_sel + 1) % launcher_count(); else if (a->side_down) a->side_down(); else enter_app(NULL); }
static void boot(void) { g_menu_sel = 0; g_menu_tools = false; g_cur = NULL; presses = 0; m_ble_started = false; enter_app(launcher_home()); }

int main(void)
{
    lcd_init();
    m_pair = 2; boot();                                                   // fresh from the box
    CHECK(!strcmp(g_cur->name, "NOTE") && m_ble_started);                // ready to record, and it can be paired
    m_conf = true; boot();
    CHECK(!strcmp(g_cur->name, "NOTE") && !m_ble_started);               // only Wi-Fi is set up: notes go that way
    m_pair = 0; boot(); CHECK(m_ble_started);                             // a paired computer keeps working as before
    m_open = true; boot(); CHECK(!strcmp(g_cur->name, "WIFI")); m_open = false;      // back from the phone setup

    const char *all[] = { "NOTE", "WHISPER", "WIFI", "DIAG", "SETUP", "USB MIC", "SLIDE", "TIMER" };
    int worst = 0;
    printf("presses from power-on:");
    for (int i = 0; i < 8; i++) {
        boot();
        if (strcmp(g_cur->name, all[i])) {
            side(); CHECK(!g_cur && g_menu_sel == 0);
            for (int k = 0; !g_cur && k < 40; k++) {
                const app_t *a = launcher_app(g_menu_sel);
                if (!strcmp(a->name, all[i]) || (i >= 4 && !g_menu_tools && (a->flags & APP_FOLDER))) front(50); else side();
            }
        }
        CHECK(g_cur && !strcmp(g_cur->name, all[i]));
        printf(" %s %d", all[i], presses);
        if (presses > worst) worst = presses;
    }
    printf("\n");
    CHECK(worst <= 10);
    boot(); side(); for (int i = 0; i < 4; i++) side();
    front(50); CHECK(g_menu_tools); for (int i = 0; i < 4; i++) side();
    front(50); CHECK(!g_menu_tools && !strcmp(launcher_app(g_menu_sel)->name, "TOOLS"));       // and back

    m_open = true; boot(); m_open = false;                                // wrong Wi-Fi password: the side button leads to the setup
    m_wf = WIFIMIC_UI_WIFI; m_info.why = WIFIMIC_WHY_PASSWORD; side(); CHECK(!strcmp(g_cur->name, "SETUP"));
    boot(); m_bt = BTMIC_UI_REC_OFF; side(); CHECK(g_cur != NULL);        // never leaves a screen in the middle of a recording
    m_bt = BTMIC_UI_NOLINK;
    for (int page = 0; page < 2; page++) for (int i = 0; i < 5; i++) {     // every screen draws, again and again
        g_menu_tools = page; const app_t *a = launcher_app(i);
        if (a->flags & APP_FOLDER) continue;
        enter_app(a);
        for (int k = 0; k < 50; k++) { sim_ticks += 10; uint32_t w = a->tick(k == 0); CHECK(w <= 1000); if (a->activity_key) a->activity_key(); }
    }
    printf(fails ? "flow_test FAILED: %d\n" : "flow_test passed\n", fails);
    return fails != 0;
}
