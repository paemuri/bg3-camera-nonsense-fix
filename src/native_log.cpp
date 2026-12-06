#include "native_log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <iterator>

namespace {

SRWLOCK g_log_lock = SRWLOCK_INIT;
FILE* g_log_file = nullptr;
bool g_log_attempted = false;

void BuildLogPath(wchar_t* path, size_t path_size) {
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
          reinterpret_cast<LPCWSTR>(&BuildLogPath), &module) ||
      module == nullptr) {
    return;
  }

  if (GetModuleFileNameW(module, path, static_cast<DWORD>(path_size)) == 0) {
    return;
  }

  wchar_t* filename = std::wcsrchr(path, L'\\');
  if (filename != nullptr) {
    std::wcscpy(filename + 1, L"CameraNonsenseFix.events.log");
  }
}

void OpenLogIfNeeded() {
  if (g_log_attempted) {
    return;
  }
  g_log_attempted = true;

  wchar_t path[MAX_PATH]{};
  BuildLogPath(path, sizeof(path) / sizeof(path[0]));
  if (path[0] != L'\0') {
    g_log_file = _wfopen(path, L"a");
  }

  if (g_log_file == nullptr) {
    wchar_t fallback[MAX_PATH]{};
    DWORD length = GetTempPathW(static_cast<DWORD>(std::size(fallback)),
                                fallback);
    if (length != 0 && length < std::size(fallback)) {
      std::wcsncat(fallback, L"CameraNonsenseFix.events.log",
                   std::size(fallback) - std::wcslen(fallback) - 1);
      g_log_file = _wfopen(fallback, L"a");
    }
  }

  if (g_log_file != nullptr) {
    std::fwprintf(g_log_file, L"--- Camera Nonsense Fix event log ---\n");
    std::fflush(g_log_file);
  }
}

}  // namespace

void NativeLog(const wchar_t* format, ...) {
  AcquireSRWLockExclusive(&g_log_lock);
  OpenLogIfNeeded();

  if (g_log_file != nullptr) {
    std::fwprintf(g_log_file, L"[%llu] ", GetTickCount64());
    va_list args;
    va_start(args, format);
    std::vfwprintf(g_log_file, format, args);
    va_end(args);
    std::fwprintf(g_log_file, L"\n");
    std::fflush(g_log_file);
  }

  ReleaseSRWLockExclusive(&g_log_lock);
}
