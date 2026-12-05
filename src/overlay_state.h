#pragma once

#include <windows.h>

#include <cstdint>

struct OverlayState {
  uint64_t start_tick = 0;
  uint64_t ticks = 0;
  uintptr_t module_base = 0;
  wchar_t process_name[MAX_PATH] = {};
  wchar_t game_version[64] = {};
};
