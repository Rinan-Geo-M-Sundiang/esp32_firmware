#pragma once
#include <stdint.h>
typedef void* esp_timer_handle_t;
#define ESP_OK 0
#define ESP_TIMER_TASK 0
struct esp_timer_create_args_t { void (*callback)(void*); void* arg; int dispatch_method; const char* name; };
inline int esp_timer_create(esp_timer_create_args_t*, esp_timer_handle_t*) { return 0; }
inline int esp_timer_start_once(esp_timer_handle_t, uint64_t) { return 0; }
inline int esp_timer_stop(esp_timer_handle_t) { return 0; }
