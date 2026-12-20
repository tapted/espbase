#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <esp_attr.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <span>

#include "espbase/trampoline.hpp"

struct AppCommand {
  void* arg;
  void (*execute)(void*);
};

namespace detail {

// Active iff cmd.execute != nullptr.
struct MainLoopDelayedTask {
  AppCommand cmd{};
  TickType_t fire_tick = 0;
  uint32_t generation = 0;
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
  // Opaque handle returned by post_delayed*(). Evaluates to true on success, false on failure.
  // Can be passed to cancel_delayed() to stop a pending delayed task and free its pool slot.
  struct DelayedHandle {
    uint32_t value = 0;
    explicit constexpr operator bool() const noexcept { return value != 0; }
    constexpr bool operator==(const DelayedHandle&) const noexcept = default;
  };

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

  // Task-context only (kept out of IRAM; from an ISR, use push_from_isr() and call post_delayed()
  // on the main loop instead).
  template <auto MemFn, typename T>
    requires detail::MemberCallbackFor<decltype(MemFn), T>
  [[gnu::always_inline]] DelayedHandle post_delayed(uint32_t delay_ms, T* instance) {
    return post_delayed_func(delay_ms, trampoline<MemFn>(),
                             detail::erase_member_ptr<MemFn>(instance));
  }

  DelayedHandle post_delayed_func(uint32_t delay_ms, void (*execute)(void*), void* arg = nullptr);

  // Cancels a pending delayed task and immediately returns its slot to the pool (task-context only).
  // Returns true if the task was still pending and cancelled, false if it already fired or was invalid.
  bool cancel_delayed(DelayedHandle handle);

  void run_forever();
  bool is_executing_this_task() const { return current_loop_ == this; }

 private:
  static constexpr uint32_t kImmediateHandle = 0xFFu;
  static constexpr uint32_t kGenMask = 0xFFFFFFu;

  enum class WakeState : uint8_t { Idle = 0, Pending = 1, Retry = 2 };

  DelayedTask* claim_slot_unlocked(size_t* out_index);
  void execute_command(const AppCommand& cmd);
  void send_wake_sentinel();
  [[gnu::noinline]] bool push_func_from_task(void (*execute)(void*), void* arg);

  const QueueHandle_t queue_;
  const std::span<DelayedTask> delayed_tasks_;
  portMUX_TYPE delay_mux_ = portMUX_INITIALIZER_UNLOCKED;
  WakeState wake_state_ = WakeState::Idle;

  inline static thread_local const MainLoopBase* current_loop_ = nullptr;
};

template <size_t QueueSize = 32, size_t MaxDelayedTasks = 4>
class MainLoop : private detail::MainLoopStorage<QueueSize, MaxDelayedTasks>, public MainLoopBase {
  static_assert(QueueSize > 0, "MainLoop QueueSize must be > 0");
  static_assert(MaxDelayedTasks <= 254, "MainLoop MaxDelayedTasks must be <= 254");
  using Storage = detail::MainLoopStorage<QueueSize, MaxDelayedTasks>;

 public:
  MainLoop()
      : Storage{},
        MainLoopBase(xQueueCreateStatic(QueueSize, sizeof(AppCommand),
                                        this->Storage::storage.data(), &this->Storage::state),
                     this->Storage::delayed_tasks) {}
};

inline MainLoop main_loop;
