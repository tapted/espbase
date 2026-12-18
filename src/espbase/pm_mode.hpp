#pragma once

#include <cstdint>

enum class PmMode : uint8_t {
  BootWindow,        // Delayed PM timer pending (or PM not yet configured)
  DfsLightSleep,     // DFS + automatic light sleep active
  DfsOnly,           // DFS + tickless idle, no light sleep
  HighPerfOverride,  // Boot button pressed — light sleep disabled until reboot
};

PmMode get_pm_mode();
void set_pm_mode_changed_callback(void (*cb)(PmMode));
