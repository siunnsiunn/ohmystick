#pragma once
// A NOR flash in memory: writes can only clear bits, erases work on whole sectors, and the power can be
// cut after any number of bytes (fake_flash.c).
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_PARTITION_TYPE_DATA 1
typedef int esp_partition_subtype_t;
typedef struct { uint32_t size; } esp_partition_t;
const esp_partition_t *esp_partition_find_first(int type, esp_partition_subtype_t st, const char *label);
esp_err_t esp_partition_register_external(void *chip, size_t off, size_t size, const char *label, int type, esp_partition_subtype_t st, const esp_partition_t **out);
esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n);
esp_err_t esp_partition_write(const esp_partition_t *p, size_t off, const void *src, size_t n);
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t n);
