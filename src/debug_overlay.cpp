#include "debug_overlay.h"

#include <windows.h>

#include <atomic>

namespace {

constexpr wchar_t kClassName[] = L"CameraNonsenseFixOverlay";
constexpr wchar_t kWindowText[] =
    L"camera-nonsense-fix\n"
    L"debug overlay\n"
    L"build: dev";

constexpr int kWindowWidth = 360;
constexpr int kWindowHeight = 96;
constexpr int kWindowMargin = 16;

std::atomic<bool> g_started{false};
std::atomic<HWND> g_window{nullptr};
HFONT g_font = nullptr;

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

  HGDIOBJ old_font = SelectObject(memory_dc, g_font);
  RECT text_rect{12, 10, client.right - 12, client.bottom - 10};
  DrawTextW(memory_dc, kWindowText, -1, &text_rect,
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
      return 0;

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
}

DWORD WINAPI OverlayThread(LPVOID) {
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
      kClassName, L"Camera Nonsense Fix", WS_POPUP, kWindowMargin, kWindowMargin,
      kWindowWidth, kWindowHeight, nullptr, nullptr, instance, nullptr);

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
