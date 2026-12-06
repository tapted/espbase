#include "espbase/pm_lock.hpp"

#include <esp_err.h>
#include <esp_pm.h>

static esp_pm_lock_type_t convert_lock_type(PmLock::LockType lock_type) {
  switch (lock_type) {
    case PmLock::CpuFreqMax:
      return ESP_PM_CPU_FREQ_MAX;
    case PmLock::ApbFreqMax:
      return ESP_PM_APB_FREQ_MAX;
    case PmLock::NoLightSleep:
      return ESP_PM_NO_LIGHT_SLEEP;
    default:
      return ESP_PM_NO_LIGHT_SLEEP;
  }
}

esp_err_t PmLock::create_or_delete(bool create, const char* name, int arg) {
  if (create) return esp_pm_lock_create(convert_lock_type(lock_type_), arg, name, &handle_);

  if (acquired_) {
    esp_pm_lock_release(handle_);
    acquired_ = false;
  }
  esp_err_t err = esp_pm_lock_delete(handle_);
  handle_ = nullptr;
  return err;
}

esp_err_t PmLock::acquire_if_enabled() {
  if (!handle_ || acquired_) return ESP_OK;
  esp_err_t err = esp_pm_lock_acquire(handle_);
  if (err == ESP_OK) acquired_ = true;
  return err;
}

esp_err_t PmLock::release() {
  if (!handle_ || !acquired_) return ESP_OK;
  esp_err_t err = esp_pm_lock_release(handle_);
  if (err == ESP_OK) acquired_ = false;
  return err;
}

static esp_pm_lock_handle_t create_shared_handle(PmLock::LockType lock_type, const char* name) {
  esp_pm_lock_handle_t handle = nullptr;
  esp_pm_lock_create(convert_lock_type(lock_type), 0, name, &handle);
  return handle;
}

static esp_pm_lock_handle_t get_shared_handle(PmLock::LockType lock_type) {
  switch (lock_type) {
    case PmLock::CpuFreqMax: {
      static esp_pm_lock_handle_t handle = create_shared_handle(PmLock::CpuFreqMax, "espbase_cpu");
      return handle;
    }
    case PmLock::ApbFreqMax: {
      static esp_pm_lock_handle_t handle = create_shared_handle(PmLock::ApbFreqMax, "espbase_apb");
      return handle;
    }
    case PmLock::NoLightSleep:
    default: {
      static esp_pm_lock_handle_t handle =
          create_shared_handle(PmLock::NoLightSleep, "espbase_sleep");
      return handle;
    }
  }
}

ScopedPmLock::ScopedPmLock(PmLock::LockType lock_type) {
  esp_pm_lock_handle_t handle = get_shared_handle(lock_type);
  if (handle && esp_pm_lock_acquire(handle) == ESP_OK) {
    shared_handle_ = handle;
    owns_lock_ = true;
  }
}

ScopedPmLock::~ScopedPmLock() {
  if (!owns_lock_) return;
  if (lock_) {
    lock_->release();
  } else if (shared_handle_) {
    esp_pm_lock_release(shared_handle_);
  }
}