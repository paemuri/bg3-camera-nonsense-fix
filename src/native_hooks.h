#pragma once

struct NativeHookStatus {
  bool osiris_event = false;
  bool camera_commit = false;
  bool camera_update = false;
};

void InstallNativeHooks();
NativeHookStatus GetNativeHookStatus();
