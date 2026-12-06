#pragma once

struct NativeHookStatus {
  bool osiris_event = false;
  bool camera_commit = false;
};

void InstallNativeHooks();
NativeHookStatus GetNativeHookStatus();
