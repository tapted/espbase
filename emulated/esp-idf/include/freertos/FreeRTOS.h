#pragma once

#include <freertos/types.h>

// Convenience transitive includes so files that only #include <freertos/FreeRTOS.h>
// (matching common ESP-IDF usage) also see task, semaphore, and buffer types.
#include <freertos/message_buffer.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/stream_buffer.h>
#include <freertos/task.h>
