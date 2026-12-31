#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <esp_heap_caps.h>
#include <limits>
#include <span>
#include <type_traits>
#include <utility>

// Move-only C++26 RAII wrapper for ESP-IDF capability- and alignment-controlled heap buffers.
// Automatically frees via heap_caps_free() on destruction, move-assignment, or reset().
template <typename T, size_t Alignment = alignof(T)>
  requires(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T> &&
           std::has_single_bit(Alignment) && Alignment >= alignof(T))
class HeapBuffer {
 public:
  using value_type = T;
  static constexpr size_t kAlignment = Alignment;

  constexpr HeapBuffer() noexcept = default;
  ~HeapBuffer() noexcept { reset(); }

  HeapBuffer(const HeapBuffer&) = delete;
  HeapBuffer& operator=(const HeapBuffer&) = delete;

  constexpr HeapBuffer(HeapBuffer&& other) noexcept
      : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {}

  HeapBuffer& operator=(HeapBuffer&& other) noexcept {
    if (this != &other) {
      reset();
      data_ = std::exchange(other.data_, nullptr);
      size_ = std::exchange(other.size_, 0);
    }
    return *this;
  }

  // Allocates `count` elements with `caps`. If `fallback_caps != 0` and the primary
  // allocation fails, retries with `fallback_caps`. Releases any previous buffer first.
  [[nodiscard]] bool allocate(size_t count, uint32_t caps = MALLOC_CAP_DEFAULT,
                              uint32_t fallback_caps = 0) noexcept {
    reset();
    if (count == 0 || count > std::numeric_limits<size_t>::max() / sizeof(T)) {
      return false;
    }

    const size_t bytes = count * sizeof(T);
    void* ptr = alloc_raw(bytes, caps);
    if (!ptr && fallback_caps != 0) {
      ptr = alloc_raw(bytes, fallback_caps);
    }
    if (!ptr) {
      return false;
    }

    data_ = static_cast<T*>(ptr);
    size_ = count;
    return true;
  }

  // Grows or shrinks the buffer to `new_count` elements while preserving existing contents up to
  // min(size(), new_count). If `new_count == 0`, releases the buffer and returns true. On OOM,
  // leaves the existing buffer intact and returns false.
  [[nodiscard]] bool reallocate(size_t new_count, uint32_t caps = MALLOC_CAP_DEFAULT,
                                uint32_t fallback_caps = 0) noexcept {
    if (new_count == 0) {
      reset();
      return true;
    }
    if (new_count == size_ && data_) {
      return true;
    }
    if (new_count > std::numeric_limits<size_t>::max() / sizeof(T)) {
      return false;
    }

    const size_t new_bytes = new_count * sizeof(T);
    void* ptr = nullptr;
    if constexpr (Alignment > 4) {
      ptr = alloc_raw(new_bytes, caps);
      if (!ptr && fallback_caps != 0) {
        ptr = alloc_raw(new_bytes, fallback_caps);
      }
      if (!ptr) {
        return false;
      }
      if (data_ && size_ > 0) {
        const size_t copy_bytes = std::min(size_, new_count) * sizeof(T);
        std::memcpy(ptr, data_, copy_bytes);
        heap_caps_free(data_);
      }
    } else {
      ptr = heap_caps_realloc(data_, new_bytes, caps);
      if (!ptr && fallback_caps != 0) {
        ptr = heap_caps_realloc(data_, new_bytes, fallback_caps);
      }
      if (!ptr) {
        return false;
      }
    }

    data_ = static_cast<T*>(ptr);
    size_ = new_count;
    return true;
  }

  [[nodiscard]] static HeapBuffer make(size_t count, uint32_t caps = MALLOC_CAP_DEFAULT,
                                       uint32_t fallback_caps = 0) noexcept {
    HeapBuffer buf;
    (void)buf.allocate(count, caps, fallback_caps);
    return buf;
  }

  void reset() noexcept {
    if (data_) {
      heap_caps_free(data_);
      data_ = nullptr;
      size_ = 0;
    }
  }

  void clear() noexcept {
    if (data_ && size_ > 0) {
      std::memset(data_, 0, size_bytes());
    }
  }

  // C++26 deducing-this accessors preserving deep constness on the owned buffer.
  template <typename Self>
  [[nodiscard]] constexpr auto* data(this Self&& self) noexcept {
    using Elem = std::conditional_t<std::is_const_v<std::remove_reference_t<Self>>, const T, T>;
    return static_cast<Elem*>(self.data_);
  }

  template <typename Self>
  [[nodiscard]] constexpr auto* begin(this Self&& self) noexcept {
    return self.data();
  }

  template <typename Self>
  [[nodiscard]] constexpr auto* end(this Self&& self) noexcept {
    return self.data() + self.size_;
  }

  template <typename Self>
  [[nodiscard]] constexpr auto& operator[](this Self&& self, size_t idx) noexcept {
    return self.data()[idx];
  }

  template <typename Self>
  [[nodiscard]] constexpr auto span(this Self&& self) noexcept {
    return std::span{self.data(), self.size_};
  }

  [[nodiscard]] constexpr size_t size() const noexcept { return size_; }
  [[nodiscard]] constexpr size_t size_bytes() const noexcept { return size_ * sizeof(T); }
  [[nodiscard]] constexpr bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return data_ != nullptr; }

 private:
  static void* alloc_raw(size_t bytes, uint32_t caps) noexcept {
    if constexpr (Alignment > 4) {
      // On 32-bit ESP32, heap_caps_malloc only guarantees 4-byte alignment;
      // use heap_caps_aligned_alloc whenever > 4-byte alignment is requested.
      return heap_caps_aligned_alloc(Alignment, bytes, caps);
    } else {
      return heap_caps_malloc(bytes, caps);
    }
  }

  T* data_ = nullptr;
  size_t size_ = 0;
};
