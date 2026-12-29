#include "espbase/boot/delayed_pm_enable.hpp"

#include <atomic>
#include <bit>
#include <esp_log.h>
#include <esp_pm.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/timers.h>
#include <optional>

#include "espbase/gpio.hpp"
#include "sdkconfig.h"

static constexpr char TAG[] = "PM_BOOT";

enum class PmState {
  BOOT_WINDOW_NO_OVERRIDE,     // Timer is running
  BOOT_WINDOW_ALLOW_OVERRIDE,  // Timer is running, button press allowed
  PM_ACTIVE_ALLOW_OVERRIDE,    // Timer fired, PM configured, button press allowed (for override)
  PM_ACTIVE_NO_OVERRIDE,       // Timer fired, PM configured, button press ignored
  PM_OVERRIDDEN                // Button pressed
};

static DRAM_ATTR volatile PmState s_state = PmState::BOOT_WINDOW_NO_OVERRIDE;
static esp_timer_handle_t s_timer_handle = nullptr;
static esp_pm_config_t s_pm_config = {};
static std::optional<GpioIsr> s_boot_isr;
static std::atomic<PmMode> s_pm_mode{PmMode::BootWindow};
static std::atomic<void (*)(PmMode)> s_mode_cb{nullptr};

static void detach_boot_isr() {
  if (s_boot_isr) {
    s_boot_isr->set_intr_type(GPIO_INTR_DISABLE);
    s_boot_isr.reset();
  }
}

PmMode get_pm_mode() { return s_pm_mode.load(std::memory_order_acquire); }

void set_pm_mode_changed_callback(void (*cb)(PmMode)) {
  s_mode_cb.store(cb, std::memory_order_release);
}

static void notify_pm_mode(PmMode mode) {
  s_pm_mode.store(mode, std::memory_order_release);
  if (auto cb = s_mode_cb.load(std::memory_order_acquire)) {
    cb(mode);
  }
}

static void apply_pm_override(void* /*arg1*/, uint32_t /*arg2*/) {
  detach_boot_isr();
  esp_pm_lock_handle_t s_override_lock = nullptr;  // Handle "leaked". We never need it again.
  esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "pm_override", &s_override_lock);
  esp_pm_lock_acquire(s_override_lock);
  notify_pm_mode(PmMode::HighPerfOverride);
  // When using native USB, it's likely this log line will never actually be seen. If power
  // management was active then the USB logging connection would have been severed already.
  ESP_LOGW(TAG, "Boot button pressed. Tickless Idle disabled until next reboot.");
}

static void IRAM_ATTR boot_button_isr(void* arg) {
  GpioPin pin_boot = std::bit_cast<GpioPin>(arg);
  PmState was_active = s_state;
  s_state = PmState::PM_OVERRIDDEN;
  pin_boot.set_intr_type(GPIO_INTR_DISABLE);  // Never fire again.
  if (was_active == PmState::PM_ACTIVE_ALLOW_OVERRIDE) {
    BaseType_t high_task_wakeup = pdFALSE;
    xTimerPendFunctionCallFromISR(apply_pm_override, nullptr, 0, &high_task_wakeup);
    if (high_task_wakeup) portYIELD_FROM_ISR();
  }
}

static void delete_timer_deferred(void* arg1, uint32_t /*arg2*/) {
  esp_timer_delete(static_cast<esp_timer_handle_t>(arg1));
}

static void apply_pm_config() {
  ESP_ERROR_CHECK(esp_pm_configure(&s_pm_config));
  s_state = s_state == PmState::BOOT_WINDOW_NO_OVERRIDE ? PmState::PM_ACTIVE_NO_OVERRIDE
                                                        : PmState::PM_ACTIVE_ALLOW_OVERRIDE;
  notify_pm_mode(s_pm_config.light_sleep_enable ? PmMode::DfsLightSleep : PmMode::DfsOnly);
  if (s_pm_config.light_sleep_enable) {
    ESP_LOGI(TAG,
             "Power management enabled (DFS %d-%d MHz, light sleep ON). "
             "You might see no more logs.",
             s_pm_config.min_freq_mhz, s_pm_config.max_freq_mhz);
  } else {
    ESP_LOGI(TAG, "Power management enabled (DFS %d-%d MHz, light sleep OFF).",
             s_pm_config.min_freq_mhz, s_pm_config.max_freq_mhz);
  }
}

static void delayed_pm_callback(void* /*arg*/) {
  if (s_state == PmState::BOOT_WINDOW_ALLOW_OVERRIDE) {
    apply_pm_config();
  } else {
    // Either the boot window expired without post-window override, or the button was already
    // pressed. Detach the ISR before notifying so on_mode_changed callbacks can safely attach
    // their own handler to the boot pin.
    detach_boot_isr();
    if (s_state == PmState::BOOT_WINDOW_NO_OVERRIDE) {
      apply_pm_config();
    } else {
      notify_pm_mode(PmMode::HighPerfOverride);
      ESP_LOGW(TAG, "Boot button was pressed. Aborting Tickless Idle config.");
    }
  }
  // Delete the timer to free memory after we return. The handle has to be static though.
  xTimerPendFunctionCall(delete_timer_deferred, s_timer_handle, 0, portMAX_DELAY);
}

void delayed_pm_enable(const DelayedPmEnableConfig& config) {
#ifndef CONFIG_PM_ENABLE
  ESP_LOGE(TAG, "Power management is not enabled. Aborting delayed PM setup.");
  return;
#endif
#ifndef CONFIG_FREERTOS_USE_TICKLESS_IDLE
  if (config.light_sleep_enable) {
    ESP_LOGE(TAG, "Tickless idle is not enabled. Aborting delayed PM setup.");
    return;
  }
#endif
  if (config.on_mode_changed) {
    s_mode_cb.store(config.on_mode_changed, std::memory_order_release);
  }

  s_pm_config = {
      .max_freq_mhz =
          config.max_freq_mhz > 0 ? config.max_freq_mhz : CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
      .min_freq_mhz = config.min_freq_mhz > 0 ? config.min_freq_mhz : CONFIG_XTAL_FREQ,
      .light_sleep_enable = config.light_sleep_enable,
  };

  // If logging over Native USB, sleep will break the monitor connection! Provide an escape hatch
  // that keeps USB alive while still powering down the CPU to test sleep states. This should only
  // be used when debugging. But doesn't seem to achieve anything.
  if (config.keep_usb_alive) {
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32C6
    // Prevent the digital/peripheral domain from powering down in sleep
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
#endif
#if CONFIG_IDF_TARGET_ESP32S3
    esp_sleep_pd_config(ESP_PD_DOMAIN_XTAL, ESP_PD_OPTION_ON);  // Keep USB crystal oscillator alive
#endif
  }

  const bool use_boot_override =
      config.disable_sleep_on_gpio0_press && config.light_sleep_enable &&
      (config.boot_window_ms > 0 || config.allow_override_after_boot_window);
  s_state = (use_boot_override && config.allow_override_after_boot_window)
                ? PmState::BOOT_WINDOW_ALLOW_OVERRIDE
                : PmState::BOOT_WINDOW_NO_OVERRIDE;

  if (use_boot_override) {
    GpioPin boot_pin{config.pin_boot};
    s_boot_isr.emplace(boot_pin);
    if (!s_boot_isr
             ->attach({.intr = GPIO_INTR_NEGEDGE, .pull = GPIO_PULLUP_ONLY}, &boot_button_isr,
                      std::bit_cast<void*>(boot_pin))
             .log_error(TAG, "Failed to attach boot button ISR")) {
      s_boot_isr.reset();
    }
  }

  if (config.boot_window_ms == 0) {
    apply_pm_config();
    return;
  }

  esp_timer_create_args_t timer_args = {
      .callback = &delayed_pm_callback,
      .arg = nullptr,
      .dispatch_method = ESP_TIMER_TASK,
      .name = "pm_boot_delay",
      .skip_unhandled_events = false,
  };

  ESP_ERROR_CHECK(esp_timer_create(&timer_args, &s_timer_handle));
  ESP_ERROR_CHECK(esp_timer_start_once(s_timer_handle, config.boot_window_ms * 1000ULL));
}