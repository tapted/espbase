#include "espbase/pm_lock.hpp"

int PmLock::create_or_delete(bool create, const char* /*name*/, int /*arg*/) {
  if (create) {
    handle_ = reinterpret_cast<esp_pm_lock_handle_t>(1);
  } else {
    handle_ = nullptr;
    acquired_ = false;
  }
  return 0;
}

int PmLock::acquire_if_enabled() {
  if (handle_) acquired_ = true;
  return 0;
}

int PmLock::release() {
  acquired_ = false;
  return 0;
}

ScopedPmLock::ScopedPmLock(PmLock::LockType) {}

ScopedPmLock::~ScopedPmLock() {
  if (owns_lock_ && lock_) lock_->release();
}
