#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <esp_attr.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <freertos/timers.h>
#include <span>

#include "espbase/trampoline.hpp"

struct AppCommand {
  void* arg;
  void (*execute)(void*);
};

class MainLoopBase;

namespace detail {

struct MainLoopDelayedTask {
  AppCommand cmd{};
  MainLoopBase* loop = nullptr;
  StaticTimer_t timer_state{};
  TimerHandle_t timer_handle = nullptr;
  bool in_use = false;
};

template <size_t QueueSize, size_t MaxDelayedTasks>
struct MainLoopStorage {
  StaticQueue_t state;
  std::array<uint8_t, QueueSize * sizeof(AppCommand)> storage;
  std::array<MainLoopDelayedTask, MaxDelayedTasks> delayed_tasks;
};

}  // namespace detail

// Non-template base so IRAM_ATTR ISR paths and flash-only task paths are compiled once in
// main_loop.cpp (avoiding Xtensa literal-pool issues on template COMDAT sections and keeping
// task-context logging out of IRAM).
class MainLoopBase {
 protected:
  using DelayedTask = detail::MainLoopDelayedTask;

  MainLoopBase(QueueHandle_t queue, std::span<DelayedTask> delayed_tasks);

 public:
  template <auto MemFn, typename T>
    requires detail::MemberCallbackFor<decltype(MemFn), T>
  [[gnu::always_inline]] bool push(T* instance) {
    return push_func(trampoline<MemFn>(), detail::erase_member_ptr<MemFn>(instance));
  }

  template <auto MemFn, typename T>
    requires detail::MemberCallbackFor<decltype(MemFn), T>
  [[gnu::always_inline]] bool push_from_isr(T* instance) {
    return push_func_from_isr(trampoline<MemFn>(), detail::erase_member_ptr<MemFn>(instance));
  }

  bool push_func(void (*execute)(void*), void* arg = nullptr);
  bool push_func_from_isr(void (*execute)(void*), void* arg = nullptr);

  template <auto MemFn, typename T>
    requires detail::MemberCallbackFor<decltype(MemFn), T>
  [[gnu::always_inline]] bool post_delayed(uint32_t delay_ms, T* instance) {
    return post_delayed_func(delay_ms, trampoline<MemFn>(),
                             detail::erase_member_ptr<MemFn>(instance));
  }

  template <auto MemFn, typename T>
    requires detail::MemberCallbackFor<decltype(MemFn), T>
  [[gnu::always_inline]] bool post_delayed_from_isr(uint32_t delay_ms, T* instance) {
    return post_delayed_func_from_isr(delay_ms, trampoline<MemFn>(),
                                      detail::erase_member_ptr<MemFn>(instance));
  }

  bool post_delayed_func(uint32_t delay_ms, void (*execute)(void*), void* arg = nullptr);
  bool post_delayed_func_from_isr(uint32_t delay_ms, void (*execute)(void*), void* arg = nullptr);

  void run_forever();
  bool is_executing_this_task() const { return is_in_main_loop_; }

 private:
  static void timer_callback(TimerHandle_t xTimer);

  DelayedTask* claim_slot_unlocked();
  [[gnu::noinline]] bool push_func_from_task(void (*execute)(void*), void* arg);
  [[gnu::noinline]] bool post_delayed_func_from_task(uint32_t delay_ms, void (*execute)(void*),
                                                     void* arg);

  const QueueHandle_t queue_;
  const std::span<DelayedTask> delayed_tasks_;
  portMUX_TYPE delay_mux_ = portMUX_INITIALIZER_UNLOCKED;

  inline static thread_local bool is_in_main_loop_;
};

template <size_t QueueSize = 128, size_t MaxDelayedTasks = 16>
class MainLoop : private detail::MainLoopStorage<QueueSize, MaxDelayedTasks>, public MainLoopBase {
  using Storage = detail::MainLoopStorage<QueueSize, MaxDelayedTasks>;

 public:
  MainLoop()
      : Storage{},
        MainLoopBase(xQueueCreateStatic(QueueSize, sizeof(AppCommand),
                                        this->Storage::storage.data(), &this->Storage::state),
                     this->Storage::delayed_tasks) {}
};

inline MainLoop main_loop;
