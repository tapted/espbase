#pragma once

#include <cstdint>
#include <soc/gpio_num.h>

#include "espbase/pm_mode.hpp"

struct DelayedPmEnableConfig {
  uint32_t boot_window_ms = 3000;
  gpio_num_t pin_boot = GPIO_NUM_0;
  bool keep_usb_alive = false;
  bool disable_sleep_on_gpio0_press = true;
  bool allow_override_after_boot_window = false;
  bool light_sleep_enable = true;
  int max_freq_mhz = 0;  // 0 = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ
  int min_freq_mhz = 0;  // 0 = CONFIG_XTAL_FREQ
  void (*on_mode_changed)(PmMode mode) = nullptr;
};

// Configures ESP-IDF power management (DFS + optional automatic light sleep) after a configurable
// boot delay (default 3 seconds). The boot delay provides a window to flash over native USB before
// light sleep cuts the connection; set boot_window_ms = 0 to apply immediately.
//
// When allow_override_after_boot_window is false (the default), the boot button ISR is detached
// before on_mode_changed fires, so listeners can safely attach their own ISR to pin_boot once
// PmMode leaves BootWindow.
void delayed_pm_enable(const DelayedPmEnableConfig& config = {});