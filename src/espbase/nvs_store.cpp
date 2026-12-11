#include "espbase/nvs_store.hpp"

#include <esp_log.h>
#include <nvs_flash.h>

static const char* TAG = "NvsStore";

namespace {

template <NvsInteger T>
struct NvsOps;

template <> struct NvsOps<int8_t>   { static constexpr auto set = nvs_set_i8;  static constexpr auto get = nvs_get_i8;  };
template <> struct NvsOps<uint8_t>  { static constexpr auto set = nvs_set_u8;  static constexpr auto get = nvs_get_u8;  };
template <> struct NvsOps<int16_t>  { static constexpr auto set = nvs_set_i16; static constexpr auto get = nvs_get_i16; };
template <> struct NvsOps<uint16_t> { static constexpr auto set = nvs_set_u16; static constexpr auto get = nvs_get_u16; };
template <> struct NvsOps<int32_t>  { static constexpr auto set = nvs_set_i32; static constexpr auto get = nvs_get_i32; };
template <> struct NvsOps<uint32_t> { static constexpr auto set = nvs_set_u32; static constexpr auto get = nvs_get_u32; };
template <> struct NvsOps<int64_t>  { static constexpr auto set = nvs_set_i64; static constexpr auto get = nvs_get_i64; };
template <> struct NvsOps<uint64_t> { static constexpr auto set = nvs_set_u64; static constexpr auto get = nvs_get_u64; };

}  // namespace

EspResult<void> NvsStore::init_flash() {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_LOGW(TAG, "NVS partition corrupted. Rebuilding...");
    if (esp_err_t erase_err = nvs_flash_erase()) return erase_err;
    err = nvs_flash_init();
  }
  return err;
}

EspResult<NvsStore> NvsStore::open(Key namespace_name, nvs_open_mode_t mode) {
  nvs_handle_t handle;
  if (esp_err_t err = nvs_open(namespace_name, mode, &handle)) {
    return EspResult<NvsStore>::fail(err);
  }
  return EspResult<NvsStore>::ok(NvsStore(handle));
}

void NvsStore::close() {
  if (handle_) {
    nvs_close(handle_);
    handle_ = 0;
  }
}

template <NvsInteger T>
EspResult<void> NvsStore::set_int(Key key, T value) {
  if (!handle_) return ESP_ERR_INVALID_STATE;
  return NvsOps<T>::set(handle_, key, value);
}

template <NvsInteger T>
EspResult<T> NvsStore::get_int(Key key) const {
  if (!handle_) return EspResult<T>::fail(ESP_ERR_INVALID_STATE);
  T val{};
  if (esp_err_t err = NvsOps<T>::get(handle_, key, &val)) return EspResult<T>::fail(err);
  return EspResult<T>::ok(val);
}

#define ESPBASE_INSTANTIATE_NVS_INT(T)                         \
  template EspResult<void> NvsStore::set_int<T>(Key, T);       \
  template EspResult<T> NvsStore::get_int<T>(Key) const;

ESPBASE_INSTANTIATE_NVS_INT(int8_t)
ESPBASE_INSTANTIATE_NVS_INT(uint8_t)
ESPBASE_INSTANTIATE_NVS_INT(int16_t)
ESPBASE_INSTANTIATE_NVS_INT(uint16_t)
ESPBASE_INSTANTIATE_NVS_INT(int32_t)
ESPBASE_INSTANTIATE_NVS_INT(uint32_t)
ESPBASE_INSTANTIATE_NVS_INT(int64_t)
ESPBASE_INSTANTIATE_NVS_INT(uint64_t)

#undef ESPBASE_INSTANTIATE_NVS_INT

EspResult<void> NvsStore::set_string(Key key, const char* value) {
  if (!handle_) return ESP_ERR_INVALID_STATE;
  return nvs_set_str(handle_, key, value);
}

EspResult<size_t> NvsStore::get_string_length(Key key) const {
  if (!handle_) return EspResult<size_t>::fail(ESP_ERR_INVALID_STATE);
  size_t len = 0;
  if (esp_err_t err = nvs_get_str(handle_, key, nullptr, &len)) return EspResult<size_t>::fail(err);
  return EspResult<size_t>::ok(len);
}

EspResult<void> NvsStore::get_string(Key key, char* buffer, size_t max_len) const {
  if (!handle_) return ESP_ERR_INVALID_STATE;
  size_t len = max_len;
  return nvs_get_str(handle_, key, buffer, &len);
}

EspResult<void> NvsStore::set_raw_blob(Key key, const void* data, size_t len) {
  if (!handle_) return ESP_ERR_INVALID_STATE;
  return nvs_set_blob(handle_, key, data, len);
}

EspResult<void> NvsStore::get_raw_blob(Key key, void* data, size_t len) const {
  if (!handle_) return ESP_ERR_INVALID_STATE;

  size_t required_size = 0;
  esp_err_t err = nvs_get_blob(handle_, key, nullptr, &required_size);
  if (err != ESP_OK) return err;
  if (required_size != len) return ESP_ERR_INVALID_SIZE;

  return nvs_get_blob(handle_, key, data, &required_size);
}

EspResult<size_t> NvsStore::read_raw_blob(Key key, std::span<uint8_t> out) const {
  if (!handle_) return EspResult<size_t>::fail(ESP_ERR_INVALID_STATE);

  size_t required_size = 0;
  esp_err_t err = nvs_get_blob(handle_, key, nullptr, &required_size);
  if (err != ESP_OK) return EspResult<size_t>::fail(err);
  if (required_size > out.size()) return EspResult<size_t>::fail(ESP_ERR_INVALID_SIZE);

  size_t actual_size = required_size;
  err = nvs_get_blob(handle_, key, out.data(), &actual_size);
  if (err != ESP_OK) return EspResult<size_t>::fail(err);
  return EspResult<size_t>::ok(actual_size);
}

EspResult<void> NvsStore::commit() {
  if (!handle_) return ESP_ERR_INVALID_STATE;
  return nvs_commit(handle_);
}
