#pragma once

#include <esp_timer.h>
#include <optional>

#include "espbase/esp_task.hpp"

// Extension of EspTask that supports cooperative yielding with optional delays and explicit stop
// requests. Implements a "Tickless State Machine" or an "Event-Driven Sequencer".
template <typename TaskData>
class YieldingTask : public EspTaskBase {
 public:
  // The step function returns an optional delay in milliseconds until the next step. Returning
  // nullopt indicates that the sequence has naturally completed and the task should transition to
  // idle.
  using StepFunction = std::optional<uint32_t> (*)(YieldingTask<TaskData>& task);

  // Optional callback fired when a stop is requested, or when the step function returns nullopt
  // (natural completion).
  using StopFunction = void (*)(YieldingTask<TaskData>& task);

  constexpr YieldingTask() = default;

  // Note: base class destructor will call reset() a second time, but only call _it's_ definition.
  ~YieldingTask() override { reset(); }

  EspResult<> start(const TaskConfig& config, TaskData* data, StepFunction step_func,
                    StopFunction stop_func = nullptr) {
    data_ = data;
    step_func_ = step_func;
    stop_func_ = stop_func;
    return start_internal(config, trampoline, this);
  }

  EspResult<> start(TaskData* data, StepFunction step_func, StopFunction stop_func = nullptr) {
    return start(TaskConfig{}, data, step_func, stop_func);
  }

  void reset() override {
    configure_hardware_timer(timer_handle_, false);
    EspTaskBase::reset();
  }

  TaskData* data() const { return data_; }

 protected:
  EspResult<void> on_task_claimed(const TaskConfig& config) override {
    return configure_hardware_timer(timer_handle_, config.use_hardware_wakeups);
  }

 private:
  TaskData* data_ = nullptr;
  StepFunction step_func_ = nullptr;
  StopFunction stop_func_ = nullptr;
  esp_timer_handle_t timer_handle_ = nullptr;

  static void trampoline(void* arg) {
    auto* instance = static_cast<YieldingTask<TaskData>*>(arg);
    bool is_active = false;

    // The thread runs until the object's destructor flags termination
    while (!instance->terminate_requested_.load(std::memory_order_acquire)) {
      // 1. Wakeup: Transition from Idle to Active
      if (!is_active) {
        instance->acquire_pm_locks();
        is_active = true;
      }

      // 2. Intercept explicit stop requests (Sequence Aborts)
      if (instance->is_stop_requested()) {
        if (instance->stop_func_) instance->stop_func_(*instance);

        instance->release_pm_locks();
        is_active = false;

        // Wait for next sequence OR a termination request from reset()
        instance->wait_for_notification(portMAX_DELAY);
        continue;
      }

      // 3. Normal step execution
      std::optional<uint32_t> delay_ms = std::nullopt;
      if (instance->step_func_) delay_ms = instance->step_func_(*instance);

      // 4. Yielding
      if (delay_ms.has_value()) {
        // Remain Active: Keep lock acquired and CPU awake during this sequence delay
        if (instance->timer_handle_) {
          // We have a hardware timer: arm the microsecond timer and sleep infinitely.
          esp_timer_start_once(instance->timer_handle_, *delay_ms * 1000ULL);
          instance->wait_for_notification(portMAX_DELAY);
          esp_timer_stop(instance->timer_handle_);  // notify() might not have fired from the timer.
        } else {
          instance->wait_for_notification(pdMS_TO_TICKS(*delay_ms));  // Coarse FreeRTOS tick sleep.
        }
      } else {
        // Natural Completion: Transition to Idle
        if (instance->stop_func_) instance->stop_func_(*instance);

        instance->release_pm_locks();
        is_active = false;
        instance->wait_for_notification(portMAX_DELAY);
      }
    }

    // --- THREAD EXIT PATH ---
    // The loop has broken because terminate_requested_ is true.

    // Safety Net: If the thread was actively playing a note when destroyed,
    // gracefully silence the hardware and release the PM locks.
    if (is_active) {
      if (instance->stop_func_) instance->stop_func_(*instance);
      instance->release_pm_locks();
    }

    // Gives the join semaphore to unblock the destructor, then safely deletes itself.
    instance->terminate_from_task();
  }
};