#pragma once
#include <assert.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERROR_CHECK(expression) assert((expression) == ESP_OK)
static inline const char *esp_err_to_name(esp_err_t err) { (void)err; return "mock error"; }
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_NOT_ALLOWED 0x10D
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_FINISHED 0x10C
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_INVALID_RESPONSE 0x108
