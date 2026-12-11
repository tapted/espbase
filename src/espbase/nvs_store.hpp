/**
 * @file nvs_store.hpp
 * @brief Zero-allocation RAII wrapper for ESP-IDF Non-Volatile Storage
 */

#pragma once

#include <concepts>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#if LV_USE_SDL || defined(__x86_64__)
enum nvs_open_mode_t : uint8_t { NVS_READONLY, NVS_READWRITE, NVS_READWRITE_PURGE };
typedef uint32_t nvs_handle_t;
#else
#include <nvs.h>
#endif

#include "espbase/esp_result.hpp"

// Exact fixed-width integer types natively supported by ESP-IDF NVS.
template <typename T>
concept NvsInteger =
    std::same_as<T, int8_t> || std::same_as<T, uint8_t> ||
    std::same_as<T, int16_t> || std::same_as<T, uint16_t> ||
    std::same_as<T, int32_t> || std::same_as<T, uint32_t> ||
    std::same_as<T, int64_t> || std::same_as<T, uint64_t>;

template <typename T>
concept NvsEnum = std::is_enum_v<T> && NvsInteger<std::underlying_type_t<T>>;

class NvsStore {
 public:
  constexpr static size_t kMaxKeyBuf = 16;  // NVS_KEY_NAME_MAX_SIZE
  using KeyBuf = char[kMaxKeyBuf];

  // Compile-time string length validation
  class Key {
   public:
    template <size_t N>
    constexpr Key(const char (&key)[N]) : key_str_(key) {
      static_assert(N <= kMaxKeyBuf, "NVS key exceeds the strict 15 character limit!");
    }
    constexpr operator const char*() const { return key_str_; }

   private:
    const char* key_str_;
  };

  // Runtime-validated, NUL-terminated NVS key (1..15 chars) convertible to Key.
  class DynamicKey {
   public:
    static std::optional<DynamicKey> from(std::string_view sv) {
      if (sv.empty() || sv.size() >= kMaxKeyBuf) return std::nullopt;
      DynamicKey dk;
      std::memcpy(dk.buf_, sv.data(), sv.size());
      dk.buf_[sv.size()] = '\0';
      return dk;
    }

    operator Key() const { return Key(buf_); }

   private:
    KeyBuf buf_{};
  };

  // Rule of Zero: Pure constexpr default state
  constexpr NvsStore() = default;
  ~NvsStore() { close(); }

  // Strict ownership via move semantics
  NvsStore(const NvsStore&) = delete;
  NvsStore& operator=(const NvsStore&) = delete;

  NvsStore(NvsStore&& other) noexcept {
    handle_ = other.handle_;
    other.handle_ = 0;
  }

  NvsStore& operator=(NvsStore&& other) noexcept {
    if (this != &other) {
      close();
      handle_ = other.handle_;
      other.handle_ = 0;
    }
    return *this;
  }

  explicit operator bool() const { return handle_ != 0; }

  // --- Static Factories & Initialization ---

  // Must be called once during boot (e.g., in app_main)
  static EspResult<void> init_flash();
  static EspResult<NvsStore> open(Key namespace_name, nvs_open_mode_t mode = NVS_READWRITE);

  void close();

  // --- Explicit Typed Scalar API ---
  // Explicit method names prevent C++ integer promotions from silently changing on-flash NVS types.
  EspResult<void> set_i8(Key key, int8_t value) { return set_int(key, value); }
  EspResult<int8_t> get_i8(Key key) const { return get_int<int8_t>(key); }

  EspResult<void> set_u8(Key key, uint8_t value) { return set_int(key, value); }
  EspResult<uint8_t> get_u8(Key key) const { return get_int<uint8_t>(key); }

  EspResult<void> set_i16(Key key, int16_t value) { return set_int(key, value); }
  EspResult<int16_t> get_i16(Key key) const { return get_int<int16_t>(key); }

  EspResult<void> set_u16(Key key, uint16_t value) { return set_int(key, value); }
  EspResult<uint16_t> get_u16(Key key) const { return get_int<uint16_t>(key); }

  EspResult<void> set_i32(Key key, int32_t value) { return set_int(key, value); }
  EspResult<int32_t> get_i32(Key key) const { return get_int<int32_t>(key); }

  EspResult<void> set_u32(Key key, uint32_t value) { return set_int(key, value); }
  EspResult<uint32_t> get_u32(Key key) const { return get_int<uint32_t>(key); }

  EspResult<void> set_i64(Key key, int64_t value) { return set_int(key, value); }
  EspResult<int64_t> get_i64(Key key) const { return get_int<int64_t>(key); }

  EspResult<void> set_u64(Key key, uint64_t value) { return set_int(key, value); }
  EspResult<uint64_t> get_u64(Key key) const { return get_int<uint64_t>(key); }

  EspResult<void> set_bool(Key key, bool value) { return set_u8(key, value ? 1 : 0); }
  EspResult<bool> get_bool(Key key) const {
    auto res = get_u8(key);
    return res ? EspResult<bool>::ok(*res != 0) : EspResult<bool>::fail(res.error());
  }

  template <NvsEnum E>
  EspResult<void> set_enum(Key key, E value) {
    return set_int(key, std::to_underlying(value));
  }

  template <NvsEnum E>
  EspResult<E> get_enum(Key key) const {
    auto res = get_int<std::underlying_type_t<E>>(key);
    return res ? EspResult<E>::ok(static_cast<E>(*res)) : EspResult<E>::fail(res.error());
  }

  // --- Zero-Allocation Strings ---
  EspResult<void> set_string(Key key, const char* value);

  // Returns the exact size needed (including null terminator)
  EspResult<size_t> get_string_length(Key key) const;

  // Reads directly into a user-provided stack buffer
  EspResult<void> get_string(Key key, char* buffer, size_t max_len) const;

  EspResult<void> set_raw_blob(Key key, const void* data, size_t len);
  EspResult<void> get_raw_blob(Key key, void* data, size_t len) const;

  // Variable-length blob helpers: read_raw_blob accepts any stored blob up to out.size()
  // and returns the actual stored length.
  EspResult<size_t> read_raw_blob(Key key, std::span<uint8_t> out) const;
  EspResult<void> write_raw_blob(Key key, std::span<const uint8_t> data) {
    return set_raw_blob(key, data.data(), data.size());
  }

  template <typename T>
  EspResult<void> set_blob(Key key, const T& value) {
    static_assert(
        !std::is_pointer_v<T>,
        "FATAL: Attempting to save a pointer to NVS. You must pass the object by reference.");
    static_assert(std::is_trivially_copyable_v<T>,
                  "NVS Blobs must be trivially copyable POD types.");
    return set_raw_blob(key, &value, sizeof(T));
  }

  template <typename T>
  EspResult<T> get_blob(Key key) const {
    static_assert(!std::is_pointer_v<T>, "FATAL: Attempting to read a pointer from NVS.");
    static_assert(std::is_trivially_copyable_v<T>,
                  "NVS Blobs must be trivially copyable POD types.");
    T value{};  // Zero-initialize safety
    auto res = get_raw_blob(key, &value, sizeof(T));
    return res ? EspResult<T>::ok(value) : EspResult<T>::fail(res.error());
  }

  EspResult<void> commit();

  // --- Schema Migration ---
  template <typename F>
  EspResult<void> migrate_schema(uint32_t target_version, F migration_func) {
    if (!handle_) return ESP_ERR_INVALID_STATE;

    uint32_t current_version = 0;
    EspResult<uint32_t> version_res = get_u32("_schema_ver");

    if (version_res) {
      current_version = *version_res;
    } else if (version_res.error() != ESP_ERR_NVS_NOT_FOUND) {
      return version_res.error();  // Hardware error
    }

    if (current_version < target_version) {
      // Execute the user-provided lambda
      migration_func(*this, current_version);

      if (EspError err = set_u32("_schema_ver", target_version)) return err;
      if (EspError err = commit()) return err;
    }

    return ESP_OK;
  }

 private:
  nvs_handle_t handle_ = 0;

  // Private constructor invoked by the factory
  explicit NvsStore(nvs_handle_t handle) : handle_(handle) {}

  template <NvsInteger T>
  EspResult<void> set_int(Key key, T value);

  template <NvsInteger T>
  EspResult<T> get_int(Key key) const;
};
