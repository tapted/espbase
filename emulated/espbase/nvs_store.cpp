#include "espbase/nvs_store.hpp"

#include <cstring>
#include <string>
#include <unordered_map>

static std::string last_partition_name = "default";
static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> fake_store;

template <class T>
static esp_err_t set_num(const char* key, T value) {
  fake_store[last_partition_name][key] = std::to_string(value);
  return ESP_OK;
}
template <class t>
static esp_err_t get_num(const char* key, t* out_value) {
  auto it = fake_store[last_partition_name].find(key);
  if (it == fake_store[last_partition_name].end()) return ESP_ERR_NVS_NOT_FOUND;
  if constexpr (std::is_integral_v<t>) {
    if constexpr (std::is_unsigned_v<t>) {
      *out_value = static_cast<t>(std::stoul(it->second));
    } else {
      *out_value = static_cast<t>(std::stol(it->second));
    }
    return ESP_OK;
  } else {
    return ESP_ERR_NVS_TYPE_MISMATCH;
  }
}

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

EspResult<NvsStore> NvsStore::open(Key ns, nvs_open_mode_t) {
  last_partition_name = ns ? ns : "default";
  return EspResult<NvsStore>::ok(NvsStore(1));
}

void NvsStore::close() {
}

EspResult<void> NvsStore::set_i32(Key key, int32_t value) {
  return set_num(key, value);
}

EspResult<int32_t> NvsStore::get_i32(Key key) const {
  int32_t value = 0;
  esp_err_t err = get_num(key, &value);
  return err == ESP_OK ? EspResult<int32_t>::ok(value) : EspResult<int32_t>::fail(err);
}

EspResult<void> NvsStore::set_u32(Key key, uint32_t value) {
  return set_num(key, value);
}

EspResult<uint32_t> NvsStore::get_u32(Key key) const {
  uint32_t value = 0;
  esp_err_t err = get_num(key, &value);
  return err == ESP_OK ? EspResult<uint32_t>::ok(value) : EspResult<uint32_t>::fail(err);
}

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
