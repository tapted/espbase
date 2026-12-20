#pragma once

#include <cstdint>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>

// A fixed-size byte ring that keeps the most recent history. Any number of readers each track
// their own absolute cursor; a reader that falls a full buffer behind skips ahead to the oldest
// retained byte. write() and read_next() may be called from any task (spinlock-protected).
class CircularHistoryBuffer {
 public:
  constexpr CircularHistoryBuffer() = default;
  ~CircularHistoryBuffer();

  CircularHistoryBuffer(const CircularHistoryBuffer&) = delete;
  CircularHistoryBuffer& operator=(const CircularHistoryBuffer&) = delete;
  CircularHistoryBuffer(CircularHistoryBuffer&&) = delete;
  CircularHistoryBuffer& operator=(CircularHistoryBuffer&&) = delete;

  // Call once, before any write()/read_next().
  bool init(size_t size, uint32_t caps = MALLOC_CAP_SPIRAM);

  void write(const char* data, size_t len);

  // Returns bytes read. Cursor tracks the absolute byte offset; start a new reader at 0 to
  // receive all retained history.
  size_t read_next(uint64_t& cursor, char* out_buf, size_t max_len);

 private:
  char* buffer_ = nullptr;
  size_t size_ = 0;
  uint64_t total_written_ = 0;
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
};
