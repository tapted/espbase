#include "espbase/main_loop.hpp"

#include <esp_log.h>

namespace {

constexpr uint32_t next_generation(uint32_t gen, uint32_t mask) {
  return (gen % mask) + 1u;
}

constexpr MainLoopBase::DelayedHandle make_handle(size_t index, uint32_t gen) {
  return MainLoopBase::DelayedHandle{(gen << 8) | static_cast<uint32_t>(index + 1u)};
}

// Convert ms to ticks using 64-bit arithmetic (FreeRTOS's pdMS_TO_TICKS overflows uint32_t at
// ~2.4 h when CONFIG_FREERTOS_HZ == 500) and clamp well inside the signed int32_t half-range so
// modular (fire_tick - now) comparisons stay unambiguous across 32-bit tick wrap-around.
constexpr TickType_t ms_to_ticks(uint32_t delay_ms) {
  constexpr uint64_t kMaxTicks = 0x70000000ULL;
  uint64_t ticks = (static_cast<uint64_t>(delay_ms) * configTICK_RATE_HZ + 999ULL) / 1000ULL;
  if (ticks == 0) return 1;
  return static_cast<TickType_t>(ticks > kMaxTicks ? kMaxTicks : ticks);
}

}  // namespace

MainLoopBase::MainLoopBase(QueueHandle_t queue, std::span<DelayedTask> delayed_tasks)
    : queue_(queue), delayed_tasks_(delayed_tasks) {}

MainLoopBase::DelayedTask* MainLoopBase::claim_slot_unlocked(size_t* out_index) {
  for (size_t i = 0; i < delayed_tasks_.size(); ++i) {
    auto& dt = delayed_tasks_[i];
    if (!dt.cmd.execute) {
      dt.generation = next_generation(dt.generation, kGenMask);
      *out_index = i;
      return &dt;
    }
  }
  return nullptr;
}

void MainLoopBase::execute_command(const AppCommand& cmd) {
  current_loop_ = this;
  cmd.execute(cmd.arg);
  current_loop_ = nullptr;
}

bool MainLoopBase::push_func_from_task(void (*execute)(void*), void* arg) {
  if (!execute) return false;
  AppCommand cmd{.arg = arg, .execute = execute};
  bool pushed = xQueueSend(queue_, &cmd, 0) == pdTRUE;
  if (!pushed) ESP_LOGE("MainLoop", "Failed to push command to queue. Queue may be full.");
  return pushed;
}

bool IRAM_ATTR MainLoopBase::push_func_from_isr(void (*execute)(void*), void* arg) {
  if (!execute) return false;
  AppCommand cmd{.arg = arg, .execute = execute};
  BaseType_t high_task_woken = pdFALSE;
  BaseType_t res = xQueueSendFromISR(queue_, &cmd, &high_task_woken);
  if (high_task_woken) portYIELD_FROM_ISR();
  return res == pdTRUE;
}

bool IRAM_ATTR MainLoopBase::push_func(void (*execute)(void*), void* arg) {
  return xPortInIsrContext() ? push_func_from_isr(execute, arg)
                             : push_func_from_task(execute, arg);
}

void MainLoopBase::send_wake_sentinel() {
  // Caller already transitioned wake_state_ from Idle -> Pending under delay_mux_. At most one
  // {nullptr, nullptr} sentinel can exist in queue_ at a time, and push_func*() rejects null
  // execute pointers so run_forever() only clears wake_state_ when popping our own sentinel.
  while (true) {
    AppCommand wake{.arg = nullptr, .execute = nullptr};
    if (xQueueSend(queue_, &wake, 0) == pdTRUE) return;

    // Queue was full, so run_forever() already has work to wake up for. If another external
    // post_delayed() arrived while our failed send was in flight (Retry), try once more so it
    // can't be stranded if run_forever() drained the queue in the meantime.
    bool retry = false;
    portENTER_CRITICAL(&delay_mux_);
    if (wake_state_ == WakeState::Retry) {
      wake_state_ = WakeState::Pending;
      retry = true;
    } else {
      wake_state_ = WakeState::Idle;
    }
    portEXIT_CRITICAL(&delay_mux_);
    if (!retry) return;
  }
}

MainLoopBase::DelayedHandle MainLoopBase::post_delayed_func(uint32_t delay_ms,
                                                            void (*execute)(void*), void* arg) {
  if (!execute) return {};
  if (delay_ms == 0) {
    return push_func_from_task(execute, arg) ? DelayedHandle{kImmediateHandle} : DelayedHandle{};
  }

  const TickType_t ticks = ms_to_ticks(delay_ms);
  const bool need_wake = !is_executing_this_task();

  size_t slot_index = 0;
  uint32_t gen = 0;
  bool send_wake = false;
  portENTER_CRITICAL(&delay_mux_);
  DelayedTask* free_slot = claim_slot_unlocked(&slot_index);
  if (free_slot) {
    free_slot->cmd = {arg, execute};
    free_slot->fire_tick = xTaskGetTickCount() + ticks;
    gen = free_slot->generation;
    if (need_wake) {
      if (wake_state_ == WakeState::Idle) {
        wake_state_ = WakeState::Pending;
        send_wake = true;
      } else {
        wake_state_ = WakeState::Retry;
      }
    }
  }
  portEXIT_CRITICAL(&delay_mux_);

  if (!free_slot) {
    ESP_LOGE("MainLoop", "Delayed task pool is full! Increase MaxDelayedTasks.");
    return {};
  }

  if (send_wake) {
    send_wake_sentinel();
  }

  return make_handle(slot_index, gen);
}

bool MainLoopBase::cancel_delayed(DelayedHandle handle) {
  const uint32_t raw_slot = handle.value & 0xFFu;
  if (raw_slot == 0 || raw_slot == kImmediateHandle) return false;
  const size_t idx = raw_slot - 1u;
  if (idx >= delayed_tasks_.size()) return false;
  const uint32_t gen = handle.value >> 8;

  bool cancelled = false;
  portENTER_CRITICAL(&delay_mux_);
  DelayedTask& dt = delayed_tasks_[idx];
  if (dt.cmd.execute && dt.generation == gen) {
    dt.generation = next_generation(dt.generation, kGenMask);
    dt.cmd = {};
    cancelled = true;
  }
  portEXIT_CRITICAL(&delay_mux_);
  return cancelled;
}

void MainLoopBase::run_forever() {
  bool popped_wake = false;
  while (true) {
    AppCommand due_cmd{};
    TickType_t wait_ticks = portMAX_DELAY;

    portENTER_CRITICAL(&delay_mux_);
    if (popped_wake) {
      wake_state_ = WakeState::Idle;
    }
    const TickType_t now = xTaskGetTickCount();
    DelayedTask* earliest = nullptr;
    int32_t earliest_delta = 0;
    for (auto& dt : delayed_tasks_) {
      if (!dt.cmd.execute) continue;
      const int32_t delta = static_cast<int32_t>(dt.fire_tick - now);
      if (!earliest || delta < earliest_delta) {
        earliest = &dt;
        earliest_delta = delta;
      }
    }
    if (earliest) {
      if (earliest_delta <= 0) {
        due_cmd = earliest->cmd;
        earliest->cmd = {};
        earliest->generation = next_generation(earliest->generation, kGenMask);
        wait_ticks = 0;  // Still poll queue_ non-blockingly so neither path starves the other.
      } else {
        wait_ticks = static_cast<TickType_t>(earliest_delta);
      }
    }
    portEXIT_CRITICAL(&delay_mux_);
    popped_wake = false;

    if (due_cmd.execute) {
      execute_command(due_cmd);
    }

    AppCommand cmd{};
    if (xQueueReceive(queue_, &cmd, wait_ticks) == pdTRUE) {
      if (cmd.execute) {
        execute_command(cmd);
      } else {
        popped_wake = true;
      }
    }
  }
}
