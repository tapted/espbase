#include "espbase/main_loop.hpp"

#include <esp_log.h>

void MainLoopBase::timer_callback(TimerHandle_t xTimer) {
  DelayedTask* task = static_cast<DelayedTask*>(pvTimerGetTimerID(xTimer));
  task->loop->push_func_from_task(task->cmd.execute, task->cmd.arg);

  portENTER_CRITICAL(&task->loop->delay_mux_);
  task->in_use = false;  // Free the slot.
  portEXIT_CRITICAL(&task->loop->delay_mux_);
}

void MainLoopBase::init(QueueHandle_t queue, DelayedTask* delayed_tasks, size_t max_delayed_tasks) {
  queue_ = queue;
  delayed_tasks_ = delayed_tasks;
  max_delayed_tasks_ = max_delayed_tasks;

  for (size_t i = 0; i < max_delayed_tasks_; ++i) {
    delayed_tasks_[i].loop = this;
    // Period is 1 tick initially; it will be overwritten when dispatched.
    delayed_tasks_[i].timer_handle = xTimerCreateStatic(
        "delay", 1, pdFALSE, &delayed_tasks_[i], timer_callback, &delayed_tasks_[i].timer_state);
  }
}

MainLoopBase::DelayedTask* IRAM_ATTR MainLoopBase::claim_slot_unlocked() {
  for (size_t i = 0; i < max_delayed_tasks_; ++i) {
    if (!delayed_tasks_[i].in_use) {
      delayed_tasks_[i].in_use = true;
      return &delayed_tasks_[i];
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

bool MainLoopBase::post_delayed_func_from_task(uint32_t delay_ms, void (*execute)(void*),
                                               void* arg) {
  if (delay_ms == 0) return push_func_from_task(execute, arg);

  TickType_t ticks = pdMS_TO_TICKS(delay_ms);
  if (ticks == 0) ticks = 1;

  portENTER_CRITICAL(&delay_mux_);
  DelayedTask* free_slot = claim_slot_unlocked();
  portEXIT_CRITICAL(&delay_mux_);

  if (!free_slot) {
    ESP_LOGE("MainLoop", "Delayed task pool is full! Increase MaxDelayedTasks.");
    return false;
  }

  free_slot->cmd = {arg, execute};
  if (xTimerChangePeriod(free_slot->timer_handle, ticks, 0) != pdPASS) {
    ESP_LOGE("MainLoop", "Failed to dispatch FreeRTOS timer.");
    portENTER_CRITICAL(&delay_mux_);
    free_slot->in_use = false;
    portEXIT_CRITICAL(&delay_mux_);
    return false;
  }

  return true;
}

bool IRAM_ATTR MainLoopBase::post_delayed_func_from_isr(uint32_t delay_ms, void (*execute)(void*),
                                                        void* arg) {
  if (delay_ms == 0) return push_func_from_isr(execute, arg);

  TickType_t ticks = pdMS_TO_TICKS(delay_ms);
  if (ticks == 0) ticks = 1;

  portENTER_CRITICAL_ISR(&delay_mux_);
  DelayedTask* free_slot = claim_slot_unlocked();
  portEXIT_CRITICAL_ISR(&delay_mux_);

  if (!free_slot) return false;

  free_slot->cmd = {arg, execute};
  BaseType_t high_task_woken = pdFALSE;
  if (xTimerChangePeriodFromISR(free_slot->timer_handle, ticks, &high_task_woken) != pdPASS) {
    portENTER_CRITICAL_ISR(&delay_mux_);
    free_slot->in_use = false;
    portEXIT_CRITICAL_ISR(&delay_mux_);
    return false;
  }
  if (high_task_woken) portYIELD_FROM_ISR();
  return true;
}

bool IRAM_ATTR MainLoopBase::post_delayed_func(uint32_t delay_ms, void (*execute)(void*),
                                               void* arg) {
  return xPortInIsrContext() ? post_delayed_func_from_isr(delay_ms, execute, arg)
                             : post_delayed_func_from_task(delay_ms, execute, arg);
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
