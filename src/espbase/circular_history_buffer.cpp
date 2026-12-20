#include "espbase/circular_history_buffer.hpp"

#include <freertos/task.h>

#include <algorithm>
#include <cstring>

bool CircularHistoryBuffer::init(size_t size, uint32_t caps) {
  if (buffer_) return false;  // Already initialized.
  buffer_ = static_cast<char*>(heap_caps_malloc(size, caps));
  size_ = buffer_ ? size : 0;
  return buffer_ != nullptr;
}

CircularHistoryBuffer::~CircularHistoryBuffer() {
  if (buffer_) heap_caps_free(buffer_);
}

void CircularHistoryBuffer::write(const char* data, size_t len) {
  if (size_ == 0 || len == 0) return;
  if (len > size_) {
    data += (len - size_);
    len = size_;
  }

  taskENTER_CRITICAL(&lock_);
  size_t offset = total_written_ % size_;
  size_t first = std::min(len, size_ - offset);
  std::memcpy(buffer_ + offset, data, first);
  std::memcpy(buffer_, data + first, len - first);
  total_written_ += len;
  taskEXIT_CRITICAL(&lock_);
}

size_t CircularHistoryBuffer::read_next(uint64_t& cursor, char* out_buf, size_t max_len) {
  if (size_ == 0 || max_len == 0) return 0;

  taskENTER_CRITICAL(&lock_);
  // Snap forward to the oldest retained byte for new readers (cursor 0) and lapped readers.
  const uint64_t oldest = total_written_ > size_ ? total_written_ - size_ : 0;
  cursor = std::max(cursor, oldest);

  size_t to_read = std::min<uint64_t>(total_written_ - cursor, max_len);
  size_t offset = cursor % size_;
  size_t first = std::min(to_read, size_ - offset);
  std::memcpy(out_buf, buffer_ + offset, first);
  std::memcpy(out_buf + first, buffer_, to_read - first);
  cursor += to_read;
  taskEXIT_CRITICAL(&lock_);

  return to_read;
}
