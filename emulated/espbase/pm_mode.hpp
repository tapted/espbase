#pragma once

#include <cstdint>

enum class PmMode : uint8_t {
  BootWindow,
  DfsLightSleep,
  DfsOnly,
  HighPerfOverride,
};

inline PmMode get_pm_mode() { return PmMode::DfsOnly; }
inline void set_pm_mode_changed_callback(void (*)(PmMode)) {}
