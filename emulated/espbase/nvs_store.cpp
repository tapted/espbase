#include "espbase/nvs_store.hpp"

#include <cstring>
#include <string>
#include <unordered_map>

static std::string last_partition_name = "default";
static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> fake_store;

static esp_err_t get_str(nvs_handle_t, const char* key, char* out_value, size_t* length) {
  auto it = fake_store[last_partition_name].find(key);
  if (it == fake_store[last_partition_name].end()) return ESP_ERR_NVS_NOT_FOUND;
  const std::string& stored_value = it->second;
  if (out_value == nullptr) {
    *length = stored_value.size() + 1;  // +1 for null terminator
    return ESP_OK;
  }
  if (*length < stored_value.size() + 1) return ESP_ERR_NVS_INVALID_LENGTH;
  std::strncpy(out_value, stored_value.c_str(), *length);
  return ESP_OK;
}

EspResult<void> NvsStore::init_flash() {
  return ESP_OK;
}

EspResult<NvsStore> NvsStore::open(Key ns, nvs_open_mode_t) {
  last_partition_name = ns ? ns : "default";
  return EspResult<NvsStore>::ok(NvsStore(1));
}

void NvsStore::close() {
}

template <NvsInteger T>
EspResult<void> NvsStore::set_int(Key key, T value) {
  if (!handle_) return ESP_ERR_INVALID_STATE;
  fake_store[last_partition_name][static_cast<const char*>(key)] = std::to_string(value);
  return ESP_OK;
}

template <NvsInteger T>
EspResult<T> NvsStore::get_int(Key key) const {
  if (!handle_) return EspResult<T>::fail(ESP_ERR_INVALID_STATE);
  auto it = fake_store[last_partition_name].find(static_cast<const char*>(key));
  if (it == fake_store[last_partition_name].end()) return EspResult<T>::fail(ESP_ERR_NVS_NOT_FOUND);
  if constexpr (std::is_unsigned_v<T>) {
    return EspResult<T>::ok(static_cast<T>(std::stoull(it->second)));
  } else {
    return EspResult<T>::ok(static_cast<T>(std::stoll(it->second)));
  }
}

template <NvsInteger T>
T NvsStore::load_int_checked(const NvsStore& store, Key ns, Key key, T fallback) {
  return store.get_int<T>(key)
      .log_warn(static_cast<const char*>(ns), static_cast<const char*>(key), ESP_ERR_NVS_NOT_FOUND)
      .value_or(fallback);
}

template <NvsInteger T>
T NvsStore::load_int_checked(Key ns, Key key, T fallback) {
  auto store = NvsStore::open(ns, NVS_READONLY);
  if (!store) {
    if (store.error() != ESP_ERR_NVS_NOT_FOUND) {
      store.strip().log_warn(static_cast<const char*>(ns), static_cast<const char*>(key));
    }
    return fallback;
  }
  return load_int_checked<T>(*store, ns, key, fallback);
}

template <NvsInteger T>
EspResult<void> NvsStore::save_int_checked(NvsStore& store, Key ns, Key key, T value) {
  EspResult<void> res = store.set_int<T>(key, value);
  if (!res) {
    res.log_error(static_cast<const char*>(ns), static_cast<const char*>(key));
  }
  return res;
}

template <NvsInteger T>
EspResult<void> NvsStore::save_int_checked(Key ns, Key key, T value) {
  auto store = NvsStore::open(ns, NVS_READWRITE);
  if (!store) {
    store.strip().log_error(static_cast<const char*>(ns), static_cast<const char*>(key));
    return store.error();
  }
  if (EspError err = save_int_checked<T>(*store, ns, key, value)) return err;
  EspResult<void> commit_res = store->commit();
  if (!commit_res) {
    commit_res.log_error(static_cast<const char*>(ns), static_cast<const char*>(key));
  }
  return commit_res;
}

#define ESPBASE_INSTANTIATE_NVS_INT(T)                                            \
  template EspResult<void> NvsStore::set_int<T>(Key, T);                          \
  template EspResult<T> NvsStore::get_int<T>(Key) const;                          \
  template T NvsStore::load_int_checked<T>(const NvsStore&, Key, Key, T);         \
  template T NvsStore::load_int_checked<T>(Key, Key, T);                          \
  template EspResult<void> NvsStore::save_int_checked<T>(NvsStore&, Key, Key, T); \
  template EspResult<void> NvsStore::save_int_checked<T>(Key, Key, T);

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
  fake_store[last_partition_name][std::string(key)] = value;
  return ESP_OK;
}

EspResult<size_t> NvsStore::get_string_length(Key key) const {
  if (!handle_) return EspResult<size_t>::fail(ESP_ERR_INVALID_STATE);
  size_t len = 0;
  if (esp_err_t err = get_str(handle_, key, nullptr, &len)) return EspResult<size_t>::fail(err);
  return EspResult<size_t>::ok(len);
}

EspResult<void> NvsStore::get_string(Key key, char* buffer, size_t max_len) const {
  size_t len = max_len;
  return get_str(handle_, key, buffer, &len);
}

EspResult<void> NvsStore::set_raw_blob(Key key, const void* data, size_t len) {
  if (!handle_) return ESP_ERR_INVALID_STATE;
  fake_store[last_partition_name][std::string(key)] =
      std::string(static_cast<const char*>(data), len);
  return ESP_OK;
}

EspResult<void> NvsStore::get_raw_blob(Key key, void* data, size_t len) const {
  if (!handle_) return ESP_ERR_INVALID_STATE;
  auto it = fake_store[last_partition_name].find(std::string(key));
  if (it == fake_store[last_partition_name].end()) return ESP_ERR_NVS_NOT_FOUND;
  if (it->second.size() != len) return ESP_ERR_INVALID_SIZE;
  if (len > 0) {
    std::memcpy(data, it->second.data(), len);
  }
  return ESP_OK;
}

EspResult<size_t> NvsStore::read_raw_blob(Key key, std::span<uint8_t> out) const {
  if (!handle_) return EspResult<size_t>::fail(ESP_ERR_INVALID_STATE);
  auto it = fake_store[last_partition_name].find(std::string(key));
  if (it == fake_store[last_partition_name].end()) {
    return EspResult<size_t>::fail(ESP_ERR_NVS_NOT_FOUND);
  }
  const size_t stored_len = it->second.size();
  if (stored_len > out.size()) return EspResult<size_t>::fail(ESP_ERR_INVALID_SIZE);
  if (stored_len > 0) {
    std::memcpy(out.data(), it->second.data(), stored_len);
  }
  return EspResult<size_t>::ok(stored_len);
}

EspResult<void> NvsStore::commit() {
  return ESP_OK;
}

bool NvsStore::load_blob_checked(const NvsStore& store, Key ns, Key key, void* out, size_t len) {
  EspResult<void> res = store.get_raw_blob(key, out, len);
  if (!res) {
    res.log_warn(static_cast<const char*>(ns), static_cast<const char*>(key),
                 ESP_ERR_NVS_NOT_FOUND);
    return false;
  }
  return true;
}

bool NvsStore::load_blob_checked(Key ns, Key key, void* out, size_t len) {
  auto store = NvsStore::open(ns, NVS_READONLY);
  if (!store) {
    if (store.error() != ESP_ERR_NVS_NOT_FOUND) {
      store.strip().log_warn(static_cast<const char*>(ns), static_cast<const char*>(key));
    }
    return false;
  }
  return load_blob_checked(*store, ns, key, out, len);
}

EspResult<void> NvsStore::save_blob_checked(NvsStore& store, Key ns, Key key, const void* data,
                                            size_t len) {
  EspResult<void> res = store.set_raw_blob(key, data, len);
  if (!res) {
    res.log_error(static_cast<const char*>(ns), static_cast<const char*>(key));
  }
  return res;
}

EspResult<void> NvsStore::save_blob_checked(Key ns, Key key, const void* data, size_t len) {
  auto store = NvsStore::open(ns, NVS_READWRITE);
  if (!store) {
    store.strip().log_error(static_cast<const char*>(ns), static_cast<const char*>(key));
    return store.error();
  }
  if (EspError err = save_blob_checked(*store, ns, key, data, len)) return err;
  EspResult<void> commit_res = store->commit();
  if (!commit_res) {
    commit_res.log_error(static_cast<const char*>(ns), static_cast<const char*>(key));
  }
  return commit_res;
}
