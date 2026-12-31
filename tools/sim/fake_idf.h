#pragma once
// Just enough of ESP-IDF and FreeRTOS to compile the drawing code on a computer. Time only moves
// when the simulator moves it (sim_ticks), so every picture is repeatable.
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_STATE 0x103
#define IRAM_ATTR
#define RTC_NOINIT_ATTR
#define ESP_LOGI(t, ...) ((void)(t))
#define ESP_LOGW(t, ...) ((void)(t))
#define ESP_LOGE(t, ...) ((void)(t))
#define ESP_ERROR_CHECK(x) ((void)(x))
#define ESP_RETURN_ON_ERROR(x, tag, msg) do { esp_err_t e_ = (x); if (e_) return e_; } while (0)
static inline const char *esp_err_to_name(esp_err_t e) { (void)e; return "err"; }
typedef uint32_t TickType_t;
typedef void *TaskHandle_t, *SemaphoreHandle_t, *EventGroupHandle_t;
typedef struct { int x; } StaticSemaphore_t;
typedef int BaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xFFFFFFFFu
#define configTICK_RATE_HZ 100
#define portTICK_PERIOD_MS 10
#define pdMS_TO_TICKS(ms) ((TickType_t)((uint64_t)(ms) * 100 / 1000))
#define pdTICKS_TO_MS(t) ((uint32_t)(t) * 10u)
#define BIT0 1
#ifdef FAKE_REALTIME
#include "realtime.h"          // tools/test/link: threads and a running clock
#else
extern TickType_t sim_ticks;
static inline TickType_t xTaskGetTickCount(void) { return sim_ticks; }
static inline void vTaskDelay(TickType_t t) { sim_ticks += t; }
static inline TaskHandle_t xTaskGetCurrentTaskHandle(void) { return NULL; }
static inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b) { return b; }
static inline int xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) { (void)s; (void)t; return pdTRUE; }
static inline int xSemaphoreGive(SemaphoreHandle_t s) { (void)s; return pdTRUE; }
#endif
static inline uint32_t esp_get_free_heap_size(void) { return 180 * 1024; }
static inline uint32_t esp_get_minimum_free_heap_size(void) { return 150 * 1024; }
// drivers: types only
typedef void *i2c_master_bus_handle_t, *i2s_chan_handle_t, *esp_codec_dev_handle_t;
typedef void *esp_lcd_panel_handle_t, *esp_lcd_panel_io_handle_t, *esp_lcd_spi_bus_handle_t;
typedef int gpio_num_t;
#define GPIO_NUM_11 11
#define GPIO_NUM_12 12
#define GPIO_MODE_OUTPUT 2
#define SPI3_HOST 2
#define SPI_DMA_CH_AUTO 3
enum { LEDC_LOW_SPEED_MODE, LEDC_TIMER_0 = 0, LEDC_CHANNEL_0 = 0, LEDC_TIMER_10_BIT = 10, LEDC_AUTO_CLK = 0, LEDC_INTR_DISABLE = 0, LCD_RGB_ELEMENT_ORDER_RGB = 0 };
typedef struct { int speed_mode, duty_resolution, timer_num, freq_hz, clk_cfg; } ledc_timer_config_t;
typedef struct { int gpio_num, speed_mode, channel, intr_type, timer_sel, duty, hpoint; } ledc_channel_config_t;
typedef struct { int sclk_io_num, mosi_io_num, miso_io_num, quadwp_io_num, quadhd_io_num, max_transfer_sz; } spi_bus_config_t;
typedef struct { int dc_gpio_num, cs_gpio_num, pclk_hz, lcd_cmd_bits, lcd_param_bits, spi_mode, trans_queue_depth; struct { unsigned sio_mode : 1; } flags; } esp_lcd_panel_io_spi_config_t;
typedef struct { int reset_gpio_num, rgb_ele_order, bits_per_pixel; } esp_lcd_panel_dev_config_t;
typedef struct { void *addr; int exception; } panic_info_t;
static inline int gpio_reset_pin(int p) { return p * 0; }
static inline int gpio_set_direction(int p, int m) { return p * m * 0; }
static inline int gpio_set_level(int p, int l) { return p * l * 0; }
static inline int ledc_timer_config(const ledc_timer_config_t *c) { (void)c; return 0; }
static inline int ledc_channel_config(const ledc_channel_config_t *c) { (void)c; return 0; }
static inline int spi_bus_initialize(int h, const spi_bus_config_t *c, int d) { (void)c; return h * d * 0; }
static inline int esp_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t b, const esp_lcd_panel_io_spi_config_t *c, esp_lcd_panel_io_handle_t *o) { (void)b; (void)c; *o = (void *)1; return 0; }
static inline int esp_lcd_new_panel_st7789(esp_lcd_panel_io_handle_t i, const esp_lcd_panel_dev_config_t *c, esp_lcd_panel_handle_t *o) { (void)i; (void)c; *o = (void *)1; return 0; }
static inline int esp_lcd_panel_reset(esp_lcd_panel_handle_t p) { (void)p; return 0; }
static inline int esp_lcd_panel_init(esp_lcd_panel_handle_t p) { (void)p; return 0; }
static inline int esp_lcd_panel_invert_color(esp_lcd_panel_handle_t p, bool b) { (void)p; (void)b; return 0; }
static inline int esp_lcd_panel_set_gap(esp_lcd_panel_handle_t p, int x, int y) { (void)p; return x * y * 0; }
static inline int esp_lcd_panel_disp_on_off(esp_lcd_panel_handle_t p, bool b) { (void)p; (void)b; return 0; }
static inline int esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t p, int c, const void *d, size_t n) { (void)p; (void)c; (void)d; (void)n; return 0; }
int esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t p, int x0, int y0, int x1, int y1, const void *px);   // sim.c: into the frame buffer
