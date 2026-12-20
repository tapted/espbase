#pragma once

#include <esp_timer.h>
#include <utility>

#include "espbase/esp_result.hpp"
#include "espbase/trampoline.hpp"

class EspTimer {
 public:
  constexpr EspTimer() = default;
  ~EspTimer() { destroy(); }

  EspTimer(const EspTimer&) = delete;
  EspTimer& operator=(const EspTimer&) = delete;

  EspTimer(EspTimer&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
  EspTimer& operator=(EspTimer&& other) noexcept {
    if (this != &other) {
      destroy();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  explicit operator bool() const noexcept { return handle_ != nullptr; }

  template <auto MemberFunc, typename ClassType>
    requires detail::MemberCallbackFor<decltype(MemberFunc), ClassType>
  EspResult<void> create(const char* name, ClassType* instance) {
    destroy();

    esp_timer_create_args_t args = {};
    args.callback = trampoline<MemberFunc>();
    args.name = name;
    args.arg = detail::erase_member_ptr<MemberFunc>(instance);
    return esp_timer_create(&args, &handle_);
  }

  template <auto Func>
  EspResult<void> create(const char* name) {
    destroy();

    esp_timer_create_args_t args = {};
    args.callback = [](void* arg) { Func(); };
    args.name = name;
    return esp_timer_create(&args, &handle_);
  }

  void start_once(uint32_t delay_ms) {
    if (handle_) {
      esp_timer_stop(handle_);
      esp_timer_start_once(handle_, delay_ms * 1000ULL);
    }
  }

  void start_periodic(uint32_t period_ms) {
    if (handle_) {
      esp_timer_stop(handle_);
      esp_timer_start_periodic(handle_, period_ms * 1000ULL);
    }
  }

  void stop() {
    if (handle_) esp_timer_stop(handle_);
  }

 private:
  void destroy() {
    if (handle_) {
      esp_timer_stop(handle_);
      esp_timer_delete(handle_);
      handle_ = nullptr;
    }
  }

  esp_timer_handle_t handle_{nullptr};
};