#pragma once

#include <chrono>
#include <cstdint>

#include "esp_err.h"

typedef struct esp_timer* esp_timer_handle_t;
typedef void (*esp_timer_cb_t)(void* arg);

typedef struct {
  esp_timer_cb_t callback;
  void* arg;
  int dispatch_method;
  const char* name;
  bool skip_unhandled_events;
} esp_timer_create_args_t;

inline int64_t esp_timer_get_time() {
  using namespace std::chrono;
  static const auto start = steady_clock::now();
  return duration_cast<microseconds>(steady_clock::now() - start).count();
}

inline esp_err_t esp_timer_create(const esp_timer_create_args_t* /*args*/,
                                  esp_timer_handle_t* out_handle) {
  if (out_handle) *out_handle = reinterpret_cast<esp_timer_handle_t>(0x1);
  return ESP_OK;
}
inline esp_err_t esp_timer_start_periodic(esp_timer_handle_t /*timer*/, uint64_t /*period*/) {
  return ESP_OK;
}
inline esp_err_t esp_timer_stop(esp_timer_handle_t /*timer*/) { return ESP_OK; }
inline esp_err_t esp_timer_delete(esp_timer_handle_t /*timer*/) { return ESP_OK; }
