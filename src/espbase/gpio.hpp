#pragma once

#include <cassert>
#include <driver/gpio.h>
#include <utility>

#include "espbase/esp_result.hpp"

struct GpioConfig {
  gpio_mode_t mode = GPIO_MODE_INPUT;
  gpio_pull_mode_t pull = GPIO_FLOATING;
  gpio_int_type_t intr = GPIO_INTR_DISABLE;
};

// Lightweight value handle for a valid ESP-IDF GPIO pin (4 bytes, trivially copyable).
// Use std::optional<GpioPin> when a pin may be unconnected (GPIO_NUM_NC).
class GpioPin {
 public:
  explicit constexpr GpioPin(gpio_num_t pin) : pin_(pin) {
    assert(pin >= 0 && pin < GPIO_NUM_MAX);
  }

  constexpr gpio_num_t num() const { return pin_; }
  constexpr bool operator==(const GpioPin&) const = default;

  EspResult<> configure(GpioConfig config = {}) const;

  EspResult<> reset() const { return gpio_reset_pin(pin_); }
  EspResult<> set_direction(gpio_mode_t mode) const { return gpio_set_direction(pin_, mode); }
  EspResult<> set_pull(gpio_pull_mode_t pull) const { return gpio_set_pull_mode(pin_, pull); }
  EspResult<> set_intr_type(gpio_int_type_t intr) const { return gpio_set_intr_type(pin_, intr); }
  EspResult<> enable_intr() const { return gpio_intr_enable(pin_); }
  EspResult<> disable_intr() const { return gpio_intr_disable(pin_); }

  bool level() const { return gpio_get_level(pin_) != 0; }
  EspResult<> set_level(bool high) const { return gpio_set_level(pin_, high ? 1 : 0); }

  EspResult<> hold_enable() const { return gpio_hold_en(pin_); }
  EspResult<> hold_disable() const { return gpio_hold_dis(pin_); }
  EspResult<> sleep_sel_enable() const { return gpio_sleep_sel_en(pin_); }
  EspResult<> sleep_sel_disable() const { return gpio_sleep_sel_dis(pin_); }

 private:
  const gpio_num_t pin_;
};

// Move-only RAII wrapper for a GPIO interrupt handler. Installs the ESP-IDF GPIO ISR service once
// on first use and removes the handler automatically on destruction unless release() is called.
// Handlers should be plain non-template `IRAM_ATTR` functions (not template trampolines, which
// trigger Xtensa COMDAT `.literal.*` placement in flash).
class GpioIsr {
 public:
  struct Config {
    gpio_int_type_t intr = GPIO_INTR_ANYEDGE;
    gpio_pull_mode_t pull = GPIO_FLOATING;
    gpio_mode_t mode = GPIO_MODE_INPUT;
    int isr_flags = 0;          // Passed to gpio_install_isr_service() only if not yet installed
    bool start_enabled = true;  // False attaches handler with interrupt masked until enable()
  };

  explicit constexpr GpioIsr(GpioPin pin) : pin_(pin) {}
  explicit constexpr GpioIsr(gpio_num_t pin) : pin_(pin) {}
  ~GpioIsr() { detach(); }

  GpioIsr(const GpioIsr&) = delete;
  GpioIsr& operator=(const GpioIsr&) = delete;
  GpioIsr& operator=(GpioIsr&&) = delete;

  GpioIsr(GpioIsr&& other) noexcept
      : pin_(other.pin_), attached_(std::exchange(other.attached_, false)) {}

  // Optional step 1 for two-phase initialization (e.g. configure pin, seed baseline/timer, then
  // call attach(intr_type, ...)). Defaults to GPIO_INTR_DISABLE so no edge fires prematurely.
  EspResult<> configure(GpioConfig config = {}) const { return pin_.configure(config); }

  // Single-step attach: configure pin -> ensure ISR service -> add handler -> arm interrupt.
  EspResult<> attach(Config config, gpio_isr_t handler, void* arg = nullptr);

  // Two-step attach: pin already configured via configure(); attach handler & arm interrupt.
  EspResult<> attach(gpio_int_type_t intr, gpio_isr_t handler, void* arg = nullptr,
                     int isr_flags = 0, bool start_enabled = true);

  // Fire-and-forget helpers (attach and relinquish RAII ownership).
  static EspResult<> attach_detached(GpioPin pin, Config config, gpio_isr_t handler,
                                     void* arg = nullptr) {
    GpioIsr isr{pin};
    EspResult<> res = isr.attach(config, handler, arg);
    if (res) isr.release();
    return res;
  }

  static EspResult<> attach_detached(gpio_num_t pin, Config config, gpio_isr_t handler,
                                     void* arg = nullptr) {
    return attach_detached(GpioPin{pin}, config, handler, arg);
  }

  void detach();
  void release() { attached_ = false; }

  EspResult<> enable() const { return pin_.enable_intr(); }
  EspResult<> disable() const { return pin_.disable_intr(); }
  EspResult<> set_intr_type(gpio_int_type_t intr) const { return pin_.set_intr_type(intr); }

  bool level() const { return pin_.level(); }
  constexpr GpioPin pin() const { return pin_; }
  constexpr bool attached() const { return attached_; }
  constexpr explicit operator bool() const { return attached_; }

 private:
  const GpioPin pin_;
  bool attached_ = false;
};
