#include "debug_overlay.h"

#include <windows.h>
#include <winver.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cwchar>

#include "game_settings.h"
#include "native_hooks.h"
#include "overlay_state.h"

namespace {

constexpr wchar_t kClassName[] = L"CameraNonsenseFixOverlay";
constexpr int kWindowWidth = 420;
constexpr int kWindowHeight = 290;
constexpr int kWindowMargin = 16;
constexpr UINT_PTR kTimerId = 1;
constexpr UINT kTimerIntervalMs = 100;
constexpr int kHotkeyToggleDynamic = 1;
constexpr int kHotkeyDumpSettings = 2;

std::atomic<bool> g_started{false};
std::atomic<HWND> g_window{nullptr};
HFONT g_font = nullptr;
OverlayState g_state;

void CopyWide(wchar_t* destination, size_t destination_size,
              const wchar_t* source) {
  if (destination_size == 0) {
    return;
  }

  std::wcsncpy(destination, source, destination_size - 1);
  destination[destination_size - 1] = L'\0';
}

void ReadFileVersion(const wchar_t* path, wchar_t* destination,
                     size_t destination_size) {
  CopyWide(destination, destination_size, L"unknown");

  DWORD ignored = 0;
  DWORD size = GetFileVersionInfoSizeW(path, &ignored);
  if (size == 0) {
    return;
  }

  BYTE* data = static_cast<BYTE*>(HeapAlloc(GetProcessHeap(), 0, size));
  if (data == nullptr) {
    return;
  }

  if (GetFileVersionInfoW(path, 0, size, data)) {
    VS_FIXEDFILEINFO* info = nullptr;
    UINT info_size = 0;
    if (VerQueryValueW(data, L"\\", reinterpret_cast<LPVOID*>(&info),
                       &info_size) &&
        info != nullptr) {
      std::swprintf(destination, destination_size, L"%u.%u.%u.%u",
                    static_cast<unsigned>(HIWORD(info->dwFileVersionMS)),
                    static_cast<unsigned>(LOWORD(info->dwFileVersionMS)),
                    static_cast<unsigned>(HIWORD(info->dwFileVersionLS)),
                    static_cast<unsigned>(LOWORD(info->dwFileVersionLS)));
    }
  }

  HeapFree(GetProcessHeap(), 0, data);
}

void InitializeOverlayState() {
  g_state = OverlayState{};

  wchar_t path[MAX_PATH]{};
  DWORD path_size = GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (path_size != 0) {
    const wchar_t* name = std::wcsrchr(path, L'\\');
    CopyWide(g_state.process_name,
             sizeof(g_state.process_name) / sizeof(g_state.process_name[0]),
             name == nullptr ? path : name + 1);
    ReadFileVersion(
        path, g_state.game_version,
        sizeof(g_state.game_version) / sizeof(g_state.game_version[0]));
  } else {
    CopyWide(g_state.process_name,
             sizeof(g_state.process_name) / sizeof(g_state.process_name[0]),
             L"unknown");
    CopyWide(g_state.game_version,
             sizeof(g_state.game_version) / sizeof(g_state.game_version[0]),
             L"unknown");
  }

  g_state.module_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
  g_state.start_tick = GetTickCount64();
}

void FormatOverlayText(wchar_t* destination, size_t destination_size) {
  const uint64_t elapsed_ms = GetTickCount64() - g_state.start_tick;

  const CameraSettings camera = ReadCameraSettings();

  wchar_t camera_text[128]{};
  if (camera.available) {
    std::swprintf(camera_text, sizeof(camera_text) / sizeof(camera_text[0]),
                  L"dyn=%ls atk=%ls oth=%ls fly=%ls",
                  camera.dynamic_combat_camera ? L"on" : L"off",
                  camera.attack_camera ? L"on" : L"off",
                  camera.other_players_attack_camera ? L"on" : L"off",
                  camera.fly_follow ? L"on" : L"off");
  } else {
    CopyWide(camera_text, sizeof(camera_text) / sizeof(camera_text[0]),
             L"unavailable");
  }

  const NativeHookStatus hooks = GetNativeHookStatus();

  wchar_t gs_text[32]{};
  if (camera.available) {
    std::swprintf(gs_text, sizeof(gs_text) / sizeof(gs_text[0]), L"0x%llX",
                  static_cast<unsigned long long>(camera.global_switches));
  } else {
    CopyWide(gs_text, sizeof(gs_text) / sizeof(gs_text[0]), L"unavailable");
  }

  std::swprintf(destination, destination_size,
                L"Camera Nonsense Fix\n"
                L"debug overlay\n"
                L"uptime: %.1fs\n"
                L"ticks: %llu\n"
                L"process: %ls\n"
                L"file: %ls\n"
                L"base: 0x%llX\n"
                L"gs: %ls\n"
                L"camera: %ls\n"
                L"hooks: o=%ls c=%ls u=%ls\n"
                L"toggle: Ctrl+Alt+F8 dynamic\n"
                L"dump: Ctrl+Alt+F9",
                static_cast<double>(elapsed_ms) / 1000.0,
                static_cast<unsigned long long>(g_state.ticks),
                g_state.process_name, g_state.game_version,
                static_cast<unsigned long long>(g_state.module_base), gs_text,
                camera_text, hooks.osiris_event ? L"on" : L"off",
                hooks.camera_commit ? L"on" : L"off",
                hooks.camera_update ? L"on" : L"off");
}

void PaintOverlay(HWND hwnd) {
  PAINTSTRUCT paint{};
  HDC hdc = BeginPaint(hwnd, &paint);

  RECT client{};
  GetClientRect(hwnd, &client);

  HDC memory_dc = CreateCompatibleDC(hdc);
  HBITMAP bitmap = CreateCompatibleBitmap(hdc, client.right, client.bottom);
  HGDIOBJ old_bitmap = SelectObject(memory_dc, bitmap);

  HBRUSH background = CreateSolidBrush(RGB(16, 16, 16));
  FillRect(memory_dc, &client, background);
  DeleteObject(background);

  HPEN border = CreatePen(PS_SOLID, 1, RGB(80, 80, 80));
  HGDIOBJ old_pen = SelectObject(memory_dc, border);
  HGDIOBJ old_brush = SelectObject(memory_dc, GetStockObject(NULL_BRUSH));
  Rectangle(memory_dc, 0, 0, client.right, client.bottom);
  SelectObject(memory_dc, old_brush);
  SelectObject(memory_dc, old_pen);
  DeleteObject(border);

  SetBkMode(memory_dc, TRANSPARENT);
  SetTextColor(memory_dc, RGB(200, 255, 200));

  wchar_t text[1024]{};
  FormatOverlayText(text, sizeof(text) / sizeof(text[0]));

  HGDIOBJ old_font = SelectObject(memory_dc, g_font);
  RECT text_rect{12, 10, client.right - 12, client.bottom - 10};
  DrawTextW(memory_dc, text, -1, &text_rect,
            DT_LEFT | DT_TOP | DT_NOPREFIX | DT_EXPANDTABS);
  SelectObject(memory_dc, old_font);

  BitBlt(hdc, 0, 0, client.right, client.bottom, memory_dc, 0, 0, SRCCOPY);

  SelectObject(memory_dc, old_bitmap);
  DeleteObject(bitmap);
  DeleteDC(memory_dc);
  EndPaint(hwnd, &paint);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam,
                            LPARAM lparam) {
  switch (message) {
    case WM_CREATE:
      g_font = CreateFontW(
          -18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
          FIXED_PITCH | FF_MODERN, L"Consolas");
      SetTimer(hwnd, kTimerId, kTimerIntervalMs, nullptr);
      RegisterHotKey(hwnd, kHotkeyToggleDynamic,
                     MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F8);
      RegisterHotKey(hwnd, kHotkeyDumpSettings,
                     MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F9);
      return 0;

    case WM_TIMER:
      if (wparam == kTimerId) {
        ++g_state.ticks;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      break;

    case WM_HOTKEY:
      if (wparam == kHotkeyToggleDynamic) {
        const CameraSettings camera = ReadCameraSettings();
        if (camera.available) {
          SetDynamicCombatCamera(!camera.dynamic_combat_camera);
          InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
      }
      if (wparam == kHotkeyDumpSettings) {
        DumpGlobalSwitches();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      break;

    case WM_ERASEBKGND:
      return 1;

    case WM_PAINT:
      PaintOverlay(hwnd);
      return 0;

    case WM_NCHITTEST:
      return HTTRANSPARENT;

    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;

    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;

    case WM_DESTROY:
      UnregisterHotKey(hwnd, kHotkeyToggleDynamic);
      UnregisterHotKey(hwnd, kHotkeyDumpSettings);
      KillTimer(hwnd, kTimerId);
      if (g_font != nullptr) {
        DeleteObject(g_font);
        g_font = nullptr;
      }
      g_window.store(nullptr);
      PostQuitMessage(0);
      return 0;

    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }

  return DefWindowProcW(hwnd, message, wparam, lparam);
}

DWORD WINAPI OverlayThread(LPVOID) {
  InitializeOverlayState();
  InstallNativeHooks();

  HINSTANCE instance = GetModuleHandleW(nullptr);

  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = instance;
  window_class.lpszClassName = kClassName;

  if (!RegisterClassExW(&window_class) &&
      GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    g_started.store(false);
    return 1;
  }

  HWND hwnd = CreateWindowExW(
      WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
          WS_EX_TOOLWINDOW | WS_EX_LAYERED,
      kClassName, L"Camera Nonsense Fix", WS_POPUP, kWindowMargin,
      kWindowMargin, kWindowWidth, kWindowHeight, nullptr, nullptr, instance,
      nullptr);

  if (hwnd == nullptr) {
    UnregisterClassW(kClassName, instance);
    g_started.store(false);
    return 2;
  }

  SetLayeredWindowAttributes(hwnd, 0, 230, LWA_ALPHA);
  g_window.store(hwnd);

  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  SetWindowPos(hwnd, HWND_TOPMOST, kWindowMargin, kWindowMargin,
               kWindowWidth, kWindowHeight, SWP_NOACTIVATE | SWP_SHOWWINDOW);

  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }

  g_window.store(nullptr);
  UnregisterClassW(kClassName, instance);
  g_started.store(false);
  return 0;
}

}  // namespace

void StartDebugOverlay() {
  bool expected = false;
  if (!g_started.compare_exchange_strong(expected, true)) {
    return;
  }

  // The overlay creates its own window and runs its own message loop. Starting
  // the thread here avoids doing window work while DllMain holds the loader
  // lock.
  HANDLE thread =
      CreateThread(nullptr, 0, OverlayThread, nullptr, 0, nullptr);
  if (thread == nullptr) {
    g_started.store(false);
    return;
  }

  CloseHandle(thread);
}

void StopDebugOverlay() {
  HWND hwnd = g_window.exchange(nullptr);
  if (hwnd != nullptr) {
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
  }
}
