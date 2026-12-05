#pragma once

#include <bit>
#include <cassert>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <driver/gpio.h>
#include <esp_attr.h>
#include <new>
#include <type_traits>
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

namespace detail {

template <typename T>
struct gpio_isr_traits {
  static constexpr bool is_void_fn = false;
  static constexpr bool is_arg_fn = false;
  static constexpr bool is_member_fn = false;
};

template <>
struct gpio_isr_traits<void (*)()> {
  static constexpr bool is_void_fn = true;
  static constexpr bool is_arg_fn = false;
  static constexpr bool is_member_fn = false;
};

template <>
struct gpio_isr_traits<void (*)() noexcept> : gpio_isr_traits<void (*)()> {};

template <typename Param>
struct gpio_isr_traits<void (*)(Param)> {
  static constexpr bool is_void_fn = false;
  static constexpr bool is_arg_fn = true;
  static constexpr bool is_member_fn = false;
  using param_type = Param;
};

template <typename Param>
struct gpio_isr_traits<void (*)(Param) noexcept> : gpio_isr_traits<void (*)(Param)> {};

template <typename C>
struct gpio_isr_traits<void (C::*)()> {
  static constexpr bool is_void_fn = false;
  static constexpr bool is_arg_fn = false;
  static constexpr bool is_member_fn = true;
  using class_type = C;
  using expected_ptr = C*;
};

template <typename C>
struct gpio_isr_traits<void (C::*)() noexcept> : gpio_isr_traits<void (C::*)()> {};

template <typename C>
struct gpio_isr_traits<void (C::*)() const> {
  static constexpr bool is_void_fn = false;
  static constexpr bool is_arg_fn = false;
  static constexpr bool is_member_fn = true;
  using class_type = C;
  using expected_ptr = const C*;
};

template <typename C>
struct gpio_isr_traits<void (C::*)() const noexcept> : gpio_isr_traits<void (C::*)() const> {};

template <typename Fn>
concept GpioIsrVoidCallback = gpio_isr_traits<Fn>::is_void_fn;

template <typename Fn, typename T>
concept GpioIsrMemberCallback =
    gpio_isr_traits<Fn>::is_member_fn &&
    std::convertible_to<T*, typename gpio_isr_traits<Fn>::expected_ptr>;

template <typename Param>
concept GpioIsrPackableArg =
    std::is_pointer_v<Param> ||
    (std::is_trivially_copyable_v<Param> && sizeof(Param) <= sizeof(void*));

template <typename Fn, typename Arg>
concept GpioIsrArgCallback =
    gpio_isr_traits<Fn>::is_arg_fn &&
    GpioIsrPackableArg<typename gpio_isr_traits<Fn>::param_type> &&
    std::convertible_to<Arg, typename gpio_isr_traits<Fn>::param_type>;

// IRAM-resident zero-allocation trampolines. Target callbacks should also be marked IRAM_ATTR
// if ESP_INTR_FLAG_IRAM is used.
template <auto Fn>
struct GpioIsrVoidTrampoline {
  static void IRAM_ATTR invoke(void*) { Fn(); }
};

template <auto MemFn>
struct GpioIsrMemberTrampoline {
  using ExpectedPtr = typename gpio_isr_traits<decltype(MemFn)>::expected_ptr;
  static void IRAM_ATTR invoke(void* arg) { (static_cast<ExpectedPtr>(arg)->*MemFn)(); }
};

template <auto Fn>
struct GpioIsrArgTrampoline {
  using Param = typename gpio_isr_traits<decltype(Fn)>::param_type;
  static void IRAM_ATTR invoke(void* arg) {
    if constexpr (std::is_pointer_v<Param>) {
      Fn(static_cast<Param>(arg));
    } else if constexpr (sizeof(Param) == sizeof(void*)) {
      Fn(std::bit_cast<Param>(arg));
    } else {
      auto raw = std::bit_cast<uintptr_t>(arg);
      alignas(Param) unsigned char buf[sizeof(Param)];
      std::memcpy(buf, &raw, sizeof(Param));
      Fn(*std::launder(reinterpret_cast<const Param*>(buf)));
    }
  }
};

template <typename Param, typename Arg>
void* pack_isr_arg(Arg&& arg) {
  Param val = static_cast<Param>(std::forward<Arg>(arg));
  if constexpr (std::is_pointer_v<Param>) {
    return const_cast<void*>(static_cast<const void*>(val));
  } else {
    static_assert(sizeof(uintptr_t) == sizeof(void*));
    uintptr_t raw = 0;
    std::memcpy(&raw, &val, sizeof(val));
    return std::bit_cast<void*>(raw);
  }
}

template <auto Fn>
constexpr gpio_isr_t resolve_arg_handler() {
  using Param = typename gpio_isr_traits<decltype(Fn)>::param_type;
  if constexpr (std::is_same_v<Param, void*>) {
    return static_cast<gpio_isr_t>(Fn);  // Already exact gpio_isr_t; skip wrapper thunk.
  } else {
    return &GpioIsrArgTrampoline<Fn>::invoke;
  }
}

}  // namespace detail

// Move-only RAII wrapper for a GPIO interrupt handler. Lazily installs the ESP-IDF GPIO ISR
// service only when needed (avoiding log spam when another component already installed it) and
// removes the handler automatically on destruction unless release() is called.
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

  // --- Single-step attach: configure pin -> lazy-install & add ISR -> arm interrupt ---

  template <auto Callback>
    requires detail::GpioIsrVoidCallback<decltype(Callback)>
  EspResult<> attach(Config config) {
    return attach_raw(config, &detail::GpioIsrVoidTrampoline<Callback>::invoke, nullptr);
  }

  template <auto MemFn, typename T>
    requires detail::GpioIsrMemberCallback<decltype(MemFn), T>
  EspResult<> attach(Config config, T* instance) {
    using ExpectedPtr = typename detail::gpio_isr_traits<decltype(MemFn)>::expected_ptr;
    ExpectedPtr safe_instance = static_cast<ExpectedPtr>(instance);
    return attach_raw(config, &detail::GpioIsrMemberTrampoline<MemFn>::invoke,
                      const_cast<void*>(static_cast<const void*>(safe_instance)));
  }

  template <auto Callback, typename Arg>
    requires detail::GpioIsrArgCallback<decltype(Callback), Arg>
  EspResult<> attach(Config config, Arg&& arg) {
    using Param = typename detail::gpio_isr_traits<decltype(Callback)>::param_type;
    return attach_raw(config, detail::resolve_arg_handler<Callback>(),
                      detail::pack_isr_arg<Param>(std::forward<Arg>(arg)));
  }

  EspResult<> attach(Config config, gpio_isr_t handler, void* arg = nullptr) {
    return attach_raw(config, handler, arg);
  }

  // --- Two-step attach: pin already configured via configure(); attach handler & arm intr ---

  template <auto Callback>
    requires detail::GpioIsrVoidCallback<decltype(Callback)>
  EspResult<> attach(gpio_int_type_t intr, int isr_flags = 0, bool start_enabled = true) {
    return attach_existing_raw(intr, &detail::GpioIsrVoidTrampoline<Callback>::invoke, nullptr,
                               isr_flags, start_enabled);
  }

  template <auto MemFn, typename T>
    requires detail::GpioIsrMemberCallback<decltype(MemFn), T>
  EspResult<> attach(gpio_int_type_t intr, T* instance, int isr_flags = 0,
                     bool start_enabled = true) {
    using ExpectedPtr = typename detail::gpio_isr_traits<decltype(MemFn)>::expected_ptr;
    ExpectedPtr safe_instance = static_cast<ExpectedPtr>(instance);
    return attach_existing_raw(intr, &detail::GpioIsrMemberTrampoline<MemFn>::invoke,
                               const_cast<void*>(static_cast<const void*>(safe_instance)),
                               isr_flags, start_enabled);
  }

  template <auto Callback, typename Arg>
    requires detail::GpioIsrArgCallback<decltype(Callback), Arg>
  EspResult<> attach(gpio_int_type_t intr, Arg&& arg, int isr_flags = 0,
                     bool start_enabled = true) {
    using Param = typename detail::gpio_isr_traits<decltype(Callback)>::param_type;
    return attach_existing_raw(intr, detail::resolve_arg_handler<Callback>(),
                               detail::pack_isr_arg<Param>(std::forward<Arg>(arg)), isr_flags,
                               start_enabled);
  }

  EspResult<> attach(gpio_int_type_t intr, gpio_isr_t handler, void* arg = nullptr,
                     int isr_flags = 0, bool start_enabled = true) {
    return attach_existing_raw(intr, handler, arg, isr_flags, start_enabled);
  }

  // --- Fire-and-forget helpers (attach and relinquish RAII ownership) ---

  template <auto Callback, typename... Args>
  static EspResult<> attach_detached(GpioPin pin, Config config, Args&&... args) {
    GpioIsr isr{pin};
    EspResult<> res = isr.attach<Callback>(config, std::forward<Args>(args)...);
    if (res) isr.release();
    return res;
  }

  template <auto Callback, typename... Args>
  static EspResult<> attach_detached(gpio_num_t pin, Config config, Args&&... args) {
    return attach_detached<Callback>(GpioPin{pin}, config, std::forward<Args>(args)...);
  }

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
  EspResult<> attach_raw(Config config, gpio_isr_t handler, void* arg);
  EspResult<> attach_existing_raw(gpio_int_type_t intr, gpio_isr_t handler, void* arg,
                                  int isr_flags, bool start_enabled);

  const GpioPin pin_;
  bool attached_ = false;
};
