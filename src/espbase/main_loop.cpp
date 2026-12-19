#include "espbase/main_loop.hpp"

#include <esp_log.h>

namespace {

constexpr uint32_t next_generation(uint32_t gen) {
  return (gen % 0xFFFFFFu) + 1u;
}

constexpr MainLoopBase::DelayedHandle make_handle(size_t index, uint32_t gen) {
  return MainLoopBase::DelayedHandle{(gen << 8) | static_cast<uint32_t>(index + 1u)};
}

}  // namespace

void MainLoopBase::timer_callback(TimerHandle_t xTimer) {
  DelayedTask* task = static_cast<DelayedTask*>(pvTimerGetTimerID(xTimer));
  AppCommand cmd{};
  bool should_fire = false;

  portENTER_CRITICAL(&task->loop->delay_mux_);
  if (task->in_use && static_cast<int32_t>(xTaskGetTickCount() - task->fire_tick) >= 0) {
    cmd = task->cmd;
    task->generation = next_generation(task->generation);
    task->in_use = false;
    should_fire = true;
  }
  portEXIT_CRITICAL(&task->loop->delay_mux_);

  if (should_fire) {
    task->loop->push_func_from_task(cmd.execute, cmd.arg);
  }
}

MainLoopBase::MainLoopBase(QueueHandle_t queue, std::span<DelayedTask> delayed_tasks)
    : queue_(queue), delayed_tasks_(delayed_tasks) {
  for (auto& dt : delayed_tasks_) {
    dt.loop = this;
    // Period is 1 tick initially; it will be overwritten when dispatched.
    dt.timer_handle = xTimerCreateStatic("delay", 1, pdFALSE, &dt, timer_callback, &dt.timer_state);
  }
}

MainLoopBase::DelayedTask* MainLoopBase::claim_slot_unlocked(size_t* out_index) {
  for (size_t i = 0; i < delayed_tasks_.size(); ++i) {
    auto& dt = delayed_tasks_[i];
    if (!dt.in_use) {
      dt.in_use = true;
      dt.generation = next_generation(dt.generation);
      *out_index = i;
      return &dt;
    }
  }
  return nullptr;
}

bool MainLoopBase::push_func_from_task(void (*execute)(void*), void* arg) {
  AppCommand cmd{.arg = arg, .execute = execute};
  bool pushed = xQueueSend(queue_, &cmd, 0) == pdTRUE;
  if (!pushed) ESP_LOGE("MainLoop", "Failed to push command to queue. Queue may be full.");
  return pushed;
}

bool IRAM_ATTR MainLoopBase::push_func_from_isr(void (*execute)(void*), void* arg) {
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

MainLoopBase::DelayedHandle MainLoopBase::post_delayed_func(uint32_t delay_ms,
                                                            void (*execute)(void*), void* arg) {
  if (delay_ms == 0) {
    return push_func_from_task(execute, arg) ? DelayedHandle{kImmediateHandle} : DelayedHandle{};
  }

  TickType_t ticks = pdMS_TO_TICKS(delay_ms);
  if (ticks == 0) ticks = 1;

  size_t slot_index = 0;
  uint32_t gen = 0;
  portENTER_CRITICAL(&delay_mux_);
  DelayedTask* free_slot = claim_slot_unlocked(&slot_index);
  if (free_slot) {
    free_slot->cmd = {arg, execute};
    free_slot->fire_tick = xTaskGetTickCount() + ticks;
    gen = free_slot->generation;
  }
  portEXIT_CRITICAL(&delay_mux_);

  if (!free_slot) {
    ESP_LOGE("MainLoop", "Delayed task pool is full! Increase MaxDelayedTasks.");
    return {};
  }

  if (xTimerChangePeriod(free_slot->timer_handle, ticks, 0) != pdPASS) {
    ESP_LOGE("MainLoop", "Failed to dispatch FreeRTOS timer.");
    portENTER_CRITICAL(&delay_mux_);
    if (free_slot->in_use && free_slot->generation == gen) {
      free_slot->generation = next_generation(free_slot->generation);
      free_slot->in_use = false;
    }
    portEXIT_CRITICAL(&delay_mux_);
    return {};
  }

  return make_handle(slot_index, gen);
}

bool MainLoopBase::cancel_delayed(DelayedHandle handle) {
  const uint32_t raw_slot = handle.value & 0xFFu;
  if (raw_slot == 0 || raw_slot == kImmediateHandle) return false;
  const size_t idx = raw_slot - 1u;
  if (idx >= delayed_tasks_.size()) return false;
  const uint32_t gen = handle.value >> 8;

  TimerHandle_t timer = nullptr;
  portENTER_CRITICAL(&delay_mux_);
  DelayedTask& dt = delayed_tasks_[idx];
  if (dt.in_use && dt.generation == gen) {
    dt.generation = next_generation(dt.generation);
    dt.in_use = false;
    timer = dt.timer_handle;
  }
  portEXIT_CRITICAL(&delay_mux_);

  if (!timer) return false;
  xTimerStop(timer, 0);
  return true;
}

void MainLoopBase::run_forever() {
  AppCommand cmd;
  while (true) {
    if (xQueueReceive(queue_, &cmd, portMAX_DELAY)) {
      is_in_main_loop_ = true;
      cmd.execute(cmd.arg);
      is_in_main_loop_ = false;
    }
  }
}
