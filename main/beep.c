// Part of the launcher firmware; shared declarations are in vox_internal.h.
#include "vox_internal.h"
#include <math.h>

// =========================================================================
// Short beeps through the speaker, for the hourglass. The microphone path is
// left alone until the first beep: the output half of the I2S port, the codec's
// DAC and the amplifier are only switched on while a beep plays, then off again.
// =========================================================================
#define BEEP_HZ      880
#define BEEP_AMP     350            // of 32767
#define BEEP_DAC_VOL 0x80           // ES8311 DAC volume, 0.5 dB a step: 0xBF is 0 dB, so this is about -32 dB
#define BEEP_ON_MS   180
#define BEEP_OFF_MS  140

static i2s_chan_handle_t s_tx = NULL;
static bool s_busy = false;
volatile int g_beep_dbg = 0;

static esp_err_t tx_open(void)
{
    if (s_tx) return ESP_OK;
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_PORT, I2S_ROLE_MASTER);
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx, NULL), TAG, "beep tx channel");
    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = I2S_GPIO_UNUSED, .ws = I2S_GPIO_UNUSED,
                      .dout = I2S_DOUT_PIN, .din = I2S_GPIO_UNUSED },
    };
    std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_PLL_160M;
    std_cfg.clk_cfg.mclk_multiple = AUDIO_MCLK_MULTIPLE;       // same as the receive half: the clocks are shared
    std_cfg.slot_cfg.ws_width = I2S_DATA_BIT_WIDTH_16BIT;
    esp_err_t e = i2s_channel_init_std_mode(s_tx, &std_cfg);
    if (e != ESP_OK) { i2s_del_channel(s_tx); s_tx = NULL; }
    return e;
}

// The register set M5Unified uses to play on the StickS3 (it resets the chip first, so the
// microphone registers are written again afterwards).
static void dac_on(void)
{
    static const uint8_t seq[][2] = {
        {0x00, 0x80}, {0x01, 0xB5}, {0x02, 0x18}, {0x0D, 0x01},
        {0x12, 0x00}, {0x13, 0x10}, {0x32, BEEP_DAC_VOL}, {0x37, 0x08},
    };
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) esp_codec_dev_write_reg(g_codec_dev, seq[i][0], seq[i][1]);
}

static void dac_off(void)
{
    codec_mic_regs();
}

// A beep is a short list of notes; the task plays them 100 ms at a time so a cancel is noticed quickly.
typedef struct { uint16_t hz, on_ms, off_ms; } note_t;
#define MAX_NOTES 4
static note_t s_notes[MAX_NOTES];
static volatile int s_n_notes = 0;
static volatile bool s_cancel = false;

// One tone (hz = 0: silence) of `ms` milliseconds with 40 ms soft attack and release.
static void write_tone(int hz, int ms)
{
    static int16_t buf[AUDIO_SAMPLE_RATE / 10 * 2];
    const int per = AUDIO_SAMPLE_RATE / 1000;
    const int total = ms * per, ramp = AUDIO_SAMPLE_RATE / 25;
    for (int base = 0; base < total && !s_cancel; base += AUDIO_SAMPLE_RATE / 10) {
        int n = total - base < AUDIO_SAMPLE_RATE / 10 ? total - base : AUDIO_SAMPLE_RATE / 10;
        for (int i = 0; i < n; i++) {
            int t = base + i;
            float env = !hz ? 0.f : (t < ramp ? (float)t / ramp : (total - t < ramp ? (float)(total - t) / ramp : 1.f));
            buf[2 * i] = buf[2 * i + 1] = (int16_t)(BEEP_AMP * env * sinf(2.f * (float)M_PI * hz * t / AUDIO_SAMPLE_RATE));
        }
        size_t w = 0;
        i2s_channel_write(s_tx, buf, (size_t)n * 4, &w, 500);
    }
}

static void beep_task(void *arg)
{
    (void)arg;
    esp_err_t e = ESP_OK;
    if (!g_codec_ready) g_beep_dbg = 1;
    else if ((e = tx_open()) != ESP_OK) g_beep_dbg = 2;
    else if ((e = i2s_channel_enable(s_tx)) != ESP_OK) g_beep_dbg = 3;
    else {
        dac_on();
        pmic_speaker(true);
        vTaskDelay(pdMS_TO_TICKS(30));
        for (int i = 0; i < s_n_notes && !s_cancel; i++) {
            write_tone(s_notes[i].hz, s_notes[i].on_ms);
            if (s_notes[i].off_ms) write_tone(0, s_notes[i].off_ms);
        }
        pmic_speaker(false);
        dac_off();                                   // puts the microphone registers back
        i2s_channel_disable(s_tx);
        g_beep_dbg = 4;
    }
    if (g_beep_dbg < 4) ESP_LOGW(TAG, "beep not played: stage %d, %s", g_beep_dbg, esp_err_to_name(e));
    s_n_notes = 0;
    s_busy = false;
    vTaskDelete(NULL);
}

static void play(const note_t *notes, int n)
{
    if (s_busy || n <= 0 || n > MAX_NOTES) return;
    s_busy = true;
    s_cancel = false;
    for (int i = 0; i < n; i++) s_notes[i] = notes[i];
    s_n_notes = n;
    if (xTaskCreate(beep_task, "beep", 4096, NULL, 3, NULL) != pdPASS) s_busy = false;
}

void beep_play(int count)
{
    note_t nn[MAX_NOTES];
    if (count > MAX_NOTES) count = MAX_NOTES;
    for (int i = 0; i < count; i++) nn[i] = (note_t){ BEEP_HZ, BEEP_ON_MS, BEEP_OFF_MS };
    play(nn, count);
}

void beep_ok(void)                                  // rising pair: written down
{
    static const note_t n[] = { { 660, 90, 20 }, { 990, 140, 0 } };
    play(n, 2);
}

void beep_fail(void)                                // two low beeps: something did not work
{
    static const note_t n[] = { { 440, 180, 100 }, { 440, 180, 0 } };
    play(n, 2);
}

bool beep_busy(void)   { return s_busy; }
void beep_cancel(void) { if (s_busy) s_cancel = true; }
