#include <windows.h>

#include "native_hooks.h"

namespace {

DWORD WINAPI InitializeHooks(LPVOID) {
  InstallNativeHooks();
  return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(module);
    OutputDebugStringA("camera-nonsense-fix: loaded\n");

    HANDLE thread =
        CreateThread(nullptr, 0, InitializeHooks, nullptr, 0, nullptr);
    if (thread != nullptr) {
      CloseHandle(thread);
    }
  }

  return TRUE;
}

extern "C" __declspec(dllexport) void Init() {
  OutputDebugStringA("camera-nonsense-fix: init\n");
  InstallNativeHooks();
}
