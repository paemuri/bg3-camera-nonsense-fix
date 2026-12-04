#include <windows.h>

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(module);
    OutputDebugStringA("camera-nonsense-fix: loaded\n");
  }
  return TRUE;
}

extern "C" __declspec(dllexport) void Init() {
  OutputDebugStringA("camera-nonsense-fix: init\n");
}
