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
    std::same_as<T, int8_t> || std::same_as<T, uint8_t> || std::same_as<T, int16_t> ||
    std::same_as<T, uint16_t> || std::same_as<T, int32_t> || std::same_as<T, uint32_t> ||
    std::same_as<T, int64_t> || std::same_as<T, uint64_t>;

template <typename T>
concept NvsEnum = std::is_enum_v<T> && NvsInteger<std::underlying_type_t<T>>;

namespace detail {
template <typename T>
struct NvsValueBase;
}  // namespace detail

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

  template <typename T>
  friend struct detail::NvsValueBase;

  // Out-of-line checked helpers (explicitly instantiated in nvs_store.cpp) so NvsValue leaves
  // compile down to a single inlined call with zero per-key template bloat.
  template <NvsInteger T>
  static T load_int_checked(const NvsStore& store, Key ns, Key key, T fallback);
  template <NvsInteger T>
  static T load_int_checked(Key ns, Key key, T fallback);
  template <NvsInteger T>
  static EspResult<void> save_int_checked(NvsStore& store, Key ns, Key key, T value);
  template <NvsInteger T>
  static EspResult<void> save_int_checked(Key ns, Key key, T value);

  static bool load_blob_checked(const NvsStore& store, Key ns, Key key, void* out, size_t len);
  static bool load_blob_checked(Key ns, Key key, void* out, size_t len);
  static EspResult<void> save_blob_checked(NvsStore& store, Key ns, Key key, const void* data,
                                           size_t len);
  static EspResult<void> save_blob_checked(Key ns, Key key, const void* data, size_t len);
};

// Compile-time validated NVS namespace/key string literal (1..15 chars) for NTTP use.
template <size_t N>
struct NvsFixedKey {
  static_assert(N > 1 && N <= NvsStore::kMaxKeyBuf,
                "NVS namespace/key must be between 1 and 15 characters!");
  char value[N]{};

  consteval NvsFixedKey(const char (&str)[N]) {
    for (size_t i = 0; i < N; ++i) {
      value[i] = str[i];
    }
  }

  constexpr operator NvsStore::Key() const { return NvsStore::Key(value); }
  constexpr operator const char*() const { return value; }
};

template <typename T>
concept NvsStorable =
    std::same_as<T, bool> || NvsInteger<T> || NvsEnum<T> ||
    (std::is_trivially_copyable_v<T> && !std::is_pointer_v<T> && !std::is_floating_point_v<T>);

namespace detail {

// Type-only base: dispatches bool -> uint8_t, enums -> underlying integer, and POD structs ->
// non-template blob helpers in nvs_store.cpp. Zero per-key or per-namespace code duplication.
template <typename T>
struct NvsValueBase {
 protected:
  static T load_impl(const NvsStore& store, NvsStore::Key ns, NvsStore::Key key, T fallback) {
    if constexpr (std::same_as<T, bool>) {
      return NvsStore::load_int_checked<uint8_t>(store, ns, key, fallback ? 1 : 0) != 0;
    } else if constexpr (NvsInteger<T>) {
      return NvsStore::load_int_checked<T>(store, ns, key, fallback);
    } else if constexpr (NvsEnum<T>) {
      using U = std::underlying_type_t<T>;
      return static_cast<T>(
          NvsStore::load_int_checked<U>(store, ns, key, std::to_underlying(fallback)));
    } else {
      T value = fallback;
      NvsStore::load_blob_checked(store, ns, key, &value, sizeof(T));
      return value;
    }
  }

  static T load_impl(NvsStore::Key ns, NvsStore::Key key, T fallback) {
    if constexpr (std::same_as<T, bool>) {
      return NvsStore::load_int_checked<uint8_t>(ns, key, fallback ? 1 : 0) != 0;
    } else if constexpr (NvsInteger<T>) {
      return NvsStore::load_int_checked<T>(ns, key, fallback);
    } else if constexpr (NvsEnum<T>) {
      using U = std::underlying_type_t<T>;
      return static_cast<T>(NvsStore::load_int_checked<U>(ns, key, std::to_underlying(fallback)));
    } else {
      T value = fallback;
      NvsStore::load_blob_checked(ns, key, &value, sizeof(T));
      return value;
    }
  }

  static EspResult<void> save_impl(NvsStore& store, NvsStore::Key ns, NvsStore::Key key,
                                   const T& value) {
    if constexpr (std::same_as<T, bool>) {
      return NvsStore::save_int_checked<uint8_t>(store, ns, key, value ? 1 : 0);
    } else if constexpr (NvsInteger<T>) {
      return NvsStore::save_int_checked<T>(store, ns, key, value);
    } else if constexpr (NvsEnum<T>) {
      using U = std::underlying_type_t<T>;
      return NvsStore::save_int_checked<U>(store, ns, key, std::to_underlying(value));
    } else {
      return NvsStore::save_blob_checked(store, ns, key, &value, sizeof(T));
    }
  }

  static EspResult<void> save_impl(NvsStore::Key ns, NvsStore::Key key, const T& value) {
    if constexpr (std::same_as<T, bool>) {
      return NvsStore::save_int_checked<uint8_t>(ns, key, value ? 1 : 0);
    } else if constexpr (NvsInteger<T>) {
      return NvsStore::save_int_checked<T>(ns, key, value);
    } else if constexpr (NvsEnum<T>) {
      using U = std::underlying_type_t<T>;
      return NvsStore::save_int_checked<U>(ns, key, std::to_underlying(value));
    } else {
      return NvsStore::save_blob_checked(ns, key, &value, sizeof(T));
    }
  }
};

}  // namespace detail

// Zero-overhead compile-time descriptor for a persisted NVS value (explicit fixed-width integer,
// bool, enum, or trivially-copyable POD struct). All runtime logic lives out-of-line in
// nvs_store.cpp via NvsValueBase<T>; each leaf method is a one-liner that inlines to a direct call.
// Relies on ESP-IDF's built-in same-value check (`Storage::writeItem`) to skip redundant flash
// writes without holding RAM state.
template <NvsFixedKey Namespace, NvsFixedKey KeyName, NvsStorable T, T Default = T{}>
struct NvsValue : private detail::NvsValueBase<T> {
  using Base = detail::NvsValueBase<T>;
  using value_type = T;

  static constexpr NvsStore::Key namespace_key() { return Namespace; }
  static constexpr NvsStore::Key key() { return KeyName; }
  static constexpr T default_value() { return Default; }

  static T load(const NvsStore& store) {
    return Base::load_impl(store, Namespace, KeyName, Default);
  }
  static T load() { return Base::load_impl(Namespace, KeyName, Default); }
  static EspResult<void> save(NvsStore& store, const T& value) {
    return Base::save_impl(store, Namespace, KeyName, value);
  }
  static EspResult<void> save(const T& value) { return Base::save_impl(Namespace, KeyName, value); }
};
