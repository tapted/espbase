#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <freertos/FreeRTOS.h>
#include <mutex>
#include <thread>
#include <vector>

// ============================================================================
// 1. SEMAPHORES (Binary & Mutex)
// ============================================================================
struct QueueDefinition {
  std::mutex mtx;
  std::condition_variable cv;
  bool signaled = false;
};

SemaphoreHandle_t xSemaphoreCreateBinary(void) {
  return new QueueDefinition();
}

SemaphoreHandle_t xSemaphoreCreateMutex(void) {
  auto* q = new QueueDefinition();
  q->signaled = true;  // Mutex starts available
  return q;
}

BaseType_t xSemaphoreTake(QueueHandle_t xQueue, TickType_t xTicksToWait) {
  if (!xQueue) return pdFALSE;

  std::unique_lock<std::mutex> lock(xQueue->mtx);
  if (xTicksToWait == portMAX_DELAY) {
    xQueue->cv.wait(lock, [&] { return xQueue->signaled; });
  } else if (xTicksToWait > 0) {
    if (!xQueue->cv.wait_for(lock, std::chrono::milliseconds(xTicksToWait),
                             [&] { return xQueue->signaled; })) {
      return pdFALSE;
    }
  } else if (!xQueue->signaled) {
    return pdFALSE;
  }

  xQueue->signaled = false;
  return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t xSemaphore) {
  if (!xSemaphore) return pdFALSE;
  {
    std::lock_guard<std::mutex> lock(xSemaphore->mtx);
    xSemaphore->signaled = true;
  }
  xSemaphore->cv.notify_one();
  return pdTRUE;
}

void vSemaphoreDelete(SemaphoreHandle_t xSemaphore) {
  delete xSemaphore;
}

// ============================================================================
// 2. TASKS & NOTIFICATIONS
// ============================================================================
struct tskTaskControlBlock {
  std::thread thread;
  std::mutex mtx;
  std::condition_variable cv;
  uint32_t notify_value = 0;
  TaskFunction_t func = nullptr;
  void* arg = nullptr;
};

static thread_local tskTaskControlBlock* current_task_tcb = nullptr;

BaseType_t xTaskCreate(TaskFunction_t pxTaskCode, const char* const /*pcName*/,
                       const uint32_t /*ulStackDepth*/, void* const pvParameters,
                       UBaseType_t /*uxPriority*/, TaskHandle_t* const pxCreatedTask) {
  auto* tcb = new tskTaskControlBlock();
  tcb->func = pxTaskCode;
  tcb->arg = pvParameters;

  if (pxCreatedTask) {
    *pxCreatedTask = tcb;
  }

  tcb->thread = std::thread([tcb]() {
    current_task_tcb = tcb;
    tcb->func(tcb->arg);
  });

  return pdTRUE;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t pxTaskCode, const char* const pcName,
                                   const uint32_t ulStackDepth, void* const pvParameters,
                                   UBaseType_t uxPriority, TaskHandle_t* const pxCreatedTask,
                                   BaseType_t /*xCoreID*/) {
  return xTaskCreate(pxTaskCode, pcName, ulStackDepth, pvParameters, uxPriority, pxCreatedTask);
}

BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t pxTaskCode, const char* const pcName,
                                           const uint32_t ulStackDepth, void* const pvParameters,
                                           UBaseType_t uxPriority,
                                           TaskHandle_t* const pxCreatedTask,
                                           BaseType_t /*xCoreID*/, UBaseType_t /*uxMemoryCaps*/) {
  return xTaskCreate(pxTaskCode, pcName, ulStackDepth, pvParameters, uxPriority, pxCreatedTask);
}

BaseType_t xTaskNotifyGive(TaskHandle_t xTaskToNotify) {
  if (!xTaskToNotify) return pdFALSE;
  {
    std::lock_guard<std::mutex> lock(xTaskToNotify->mtx);
    xTaskToNotify->notify_value++;
  }
  xTaskToNotify->cv.notify_one();
  return pdTRUE;
}

uint32_t ulTaskNotifyTake(BaseType_t xClearCountOnExit, TickType_t xTicksToWait) {
  if (!current_task_tcb) return 0;

  std::unique_lock<std::mutex> lock(current_task_tcb->mtx);
  auto has_notification = [&] { return current_task_tcb->notify_value > 0; };

  bool ready = false;
  if (xTicksToWait == portMAX_DELAY) {
    current_task_tcb->cv.wait(lock, has_notification);
    ready = true;
  } else if (xTicksToWait > 0) {
    ready = current_task_tcb->cv.wait_for(lock, std::chrono::milliseconds(xTicksToWait),
                                          has_notification);
  } else {
    ready = has_notification();
  }

  if (ready) {
    uint32_t val = current_task_tcb->notify_value;
    if (xClearCountOnExit) {
      current_task_tcb->notify_value = 0;
    } else if (current_task_tcb->notify_value > 0) {
      current_task_tcb->notify_value--;
    }
    return val;
  }
  return 0;
}

void vTaskDelete(TaskHandle_t xTaskToDelete) {
  if (!xTaskToDelete) {
    // Self-delete: detach current thread's TCB if present
    if (current_task_tcb) {
      if (current_task_tcb->thread.joinable()) {
        current_task_tcb->thread.detach();
      }
      delete current_task_tcb;
      current_task_tcb = nullptr;
    }
    return;
  }
  if (xTaskToDelete->thread.joinable()) {
    xTaskToDelete->thread.detach();
  }
  delete xTaskToDelete;
}

void vTaskDelay(const TickType_t xTicksToDelay) {
  std::this_thread::sleep_for(std::chrono::milliseconds(xTicksToDelay));
}

// ============================================================================
// 3. STREAM & MESSAGE BUFFERS
// ============================================================================
struct StreamBufferDef_t {
  std::mutex mtx;
  std::condition_variable cv_read;
  std::deque<uint8_t> stream_data;
  std::deque<std::vector<uint8_t>> message_data;
  size_t queued_message_bytes = 0;
  size_t max_size = 0;
};

StreamBufferHandle_t xStreamBufferCreate(size_t xBufferSizeBytes, size_t /*xTriggerLevelBytes*/) {
  auto* buf = new StreamBufferDef_t();
  buf->max_size = xBufferSizeBytes;
  return buf;
}

void vStreamBufferDelete(StreamBufferHandle_t xStreamBuffer) {
  delete xStreamBuffer;
}

BaseType_t xStreamBufferReset(StreamBufferHandle_t xStreamBuffer) {
  std::lock_guard<std::mutex> lock(xStreamBuffer->mtx);
  xStreamBuffer->stream_data.clear();
  xStreamBuffer->message_data.clear();
  xStreamBuffer->queued_message_bytes = 0;
  return pdTRUE;
}

size_t xStreamBufferSend(StreamBufferHandle_t xStreamBuffer, const void* pvTxData,
                         size_t xDataLengthBytes, TickType_t /*xTicksToWait*/) {
  std::lock_guard<std::mutex> lock(xStreamBuffer->mtx);
  const uint8_t* ptr = static_cast<const uint8_t*>(pvTxData);
  xStreamBuffer->stream_data.insert(xStreamBuffer->stream_data.end(), ptr, ptr + xDataLengthBytes);
  xStreamBuffer->cv_read.notify_one();
  return xDataLengthBytes;
}

size_t xStreamBufferReceive(StreamBufferHandle_t xStreamBuffer, void* pvRxData,
                            size_t xBufferLengthBytes, TickType_t xTicksToWait) {
  std::unique_lock<std::mutex> lock(xStreamBuffer->mtx);
  if (xStreamBuffer->stream_data.empty()) {
    if (xTicksToWait == portMAX_DELAY) {
      xStreamBuffer->cv_read.wait(lock, [&] { return !xStreamBuffer->stream_data.empty(); });
    } else if (xTicksToWait > 0) {
      xStreamBuffer->cv_read.wait_for(lock, std::chrono::milliseconds(xTicksToWait),
                                      [&] { return !xStreamBuffer->stream_data.empty(); });
    }
  }

  if (xStreamBuffer->stream_data.empty()) return 0;

  size_t bytes_to_copy = std::min(xBufferLengthBytes, xStreamBuffer->stream_data.size());
  uint8_t* out_ptr = static_cast<uint8_t*>(pvRxData);
  for (size_t i = 0; i < bytes_to_copy; ++i) {
    out_ptr[i] = xStreamBuffer->stream_data.front();
    xStreamBuffer->stream_data.pop_front();
  }
  return bytes_to_copy;
}

size_t xStreamBufferBytesAvailable(StreamBufferHandle_t xStreamBuffer) {
  std::lock_guard<std::mutex> lock(xStreamBuffer->mtx);
  return xStreamBuffer->stream_data.size();
}

MessageBufferHandle_t xMessageBufferCreateStatic(size_t xBufferSizeBytes,
                                                 uint8_t* /*pucMessageBufferStorageArea*/,
                                                 StaticMessageBuffer_t* /*pxStaticMessageBuffer*/) {
  return xStreamBufferCreate(xBufferSizeBytes, 1);
}

void vMessageBufferDelete(MessageBufferHandle_t xMessageBuffer) {
  delete xMessageBuffer;
}

BaseType_t xMessageBufferIsFull(MessageBufferHandle_t xMessageBuffer) {
  std::lock_guard<std::mutex> lock(xMessageBuffer->mtx);
  return xMessageBuffer->queued_message_bytes >= xMessageBuffer->max_size ? pdTRUE : pdFALSE;
}

size_t xMessageBufferSpacesAvailable(MessageBufferHandle_t xMessageBuffer) {
  std::lock_guard<std::mutex> lock(xMessageBuffer->mtx);
  return xMessageBuffer->queued_message_bytes >= xMessageBuffer->max_size
             ? 0
             : (xMessageBuffer->max_size - xMessageBuffer->queued_message_bytes);
}

size_t xMessageBufferSend(MessageBufferHandle_t xMessageBuffer, const void* pvTxData,
                          size_t xDataLengthBytes, TickType_t /*xTicksToWait*/) {
  std::lock_guard<std::mutex> lock(xMessageBuffer->mtx);
  if (xMessageBuffer->queued_message_bytes + xDataLengthBytes > xMessageBuffer->max_size) {
    return 0;
  }
  const uint8_t* ptr = static_cast<const uint8_t*>(pvTxData);
  xMessageBuffer->message_data.emplace_back(ptr, ptr + xDataLengthBytes);
  xMessageBuffer->queued_message_bytes += xDataLengthBytes;
  xMessageBuffer->cv_read.notify_one();
  return xDataLengthBytes;
}

size_t xMessageBufferReceive(MessageBufferHandle_t xMessageBuffer, void* pvRxData,
                             size_t xBufferLengthBytes, TickType_t xTicksToWait) {
  std::unique_lock<std::mutex> lock(xMessageBuffer->mtx);
  if (xMessageBuffer->message_data.empty()) {
    if (xTicksToWait == portMAX_DELAY) {
      xMessageBuffer->cv_read.wait(lock, [&] { return !xMessageBuffer->message_data.empty(); });
    } else if (xTicksToWait > 0) {
      xMessageBuffer->cv_read.wait_for(lock, std::chrono::milliseconds(xTicksToWait),
                                       [&] { return !xMessageBuffer->message_data.empty(); });
    }
  }

  if (xMessageBuffer->message_data.empty()) return 0;

  auto packet = std::move(xMessageBuffer->message_data.front());
  xMessageBuffer->message_data.pop_front();
  xMessageBuffer->queued_message_bytes =
      (xMessageBuffer->queued_message_bytes >= packet.size())
          ? (xMessageBuffer->queued_message_bytes - packet.size())
          : 0;

  size_t bytes_to_copy = std::min(xBufferLengthBytes, packet.size());
  std::memcpy(pvRxData, packet.data(), bytes_to_copy);
  return bytes_to_copy;
}
