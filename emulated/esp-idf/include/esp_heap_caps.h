#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>

#define MALLOC_CAP_8BIT 0x04
#define MALLOC_CAP_SPIRAM 0x40
#define MALLOC_CAP_INTERNAL 0x80
#define MALLOC_CAP_DEFAULT 0x00

inline void* heap_caps_malloc(size_t size, uint32_t /*caps*/) {
  return std::malloc(size);
}

inline void* heap_caps_calloc(size_t n, size_t size, uint32_t /*caps*/) {
  return std::calloc(n, size);
}

inline void* heap_caps_realloc(void* ptr, size_t size, uint32_t /*caps*/) {
  return std::realloc(ptr, size);
}

inline void* heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t /*caps*/) {
#if defined(_WIN32)
  // On 64-bit Windows UCRT, std::malloc guarantees 16-byte alignment and pairs cleanly with
  // std::free() in heap_caps_free().
  (void)alignment;
  return std::malloc(size);
#else
  const size_t rounded = ((size + alignment - 1) / alignment) * alignment;
  return std::aligned_alloc(alignment, rounded);
#endif
}

inline void heap_caps_free(void* ptr) {
  std::free(ptr);
}

inline size_t heap_caps_get_free_size(uint32_t /*caps*/) {
  return 1024 * 1024;
}

inline size_t heap_caps_get_largest_free_block(uint32_t /*caps*/) {
  return 1024 * 1024;
}
