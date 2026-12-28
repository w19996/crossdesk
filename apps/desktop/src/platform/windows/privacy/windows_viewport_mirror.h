#pragma once

#include "../screen_capturer/capture_dib.h"
#include "../screen_capturer/cursor_draw.h"
#include "../virtual_display/windows_display_layout.h"
#include "viewport_mirror.h"

namespace crossdesk {

// This window lives in the recovery process, on the interactive desktop.
// The original panel is immediately left of the VDD. Its right edge stays
// fixed at zero even when the controller changes the primary's width.
class WindowsViewportMirror {
 public:
  ~WindowsViewportMirror() {
    if (window_) DestroyWindow(window_);
  }

  bool Start(const windows_display::Layout& original, const windows_display::Layout& all,
             const DISPLAYCONFIG_PATH_TARGET_INFO& target, VirtualDisplayMode requested) {
    if (original.paths.size() != 1 || IsVddDisplayTarget(original.paths.front().targetInfo))
      return false;
    panel_ = original;
    const auto* mode = panel_.SourceMode(panel_.paths.front());
    if (!mode || mode->sourceMode.position.x || mode->sourceMode.position.y) return false;
    size_ = {int(mode->sourceMode.width), int(mode->sourceMode.height)};
    if (!ValidDisplayResolution(size_)) return false;
    panel_.modes[mode - panel_.modes.data()].sourceMode.position.x = -size_.width;
    target_ = target;
    bool applied = false;
    for (const auto& path : all.paths) {
      if (!path.targetInfo.targetAvailable || !windows_display::SameTarget(path.targetInfo, target)) continue;
      auto desktop = panel_;
      desktop.AppendExtension(path, requested);
      // Preserve the panel's exact timing. Never allow CCD to substitute a
      // supported panel mode or silently switch to a virtual-only topology.
      if (desktop.Set(SDC_APPLY) == ERROR_SUCCESS) {
        applied = true;
        break;
      }
    }
    if (!applied || !Refresh() || source_.width != requested.width ||
        source_.height != requested.height) return false;
    // No stock background brush. WM_PAINT must not erase a presented
    // frame when the display scale or another window changes.
    WNDCLASSW projection{};
    projection.lpfnWndProc = DefWindowProcW;
    projection.hInstance = GetModuleHandleW(nullptr);
    projection.lpszClassName = L"CrossDesk.ViewportMirror";
    if (!RegisterClassW(&projection) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    window_ = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        projection.lpszClassName, L"", WS_POPUP | WS_DISABLED, -size_.width, 0, size_.width,
        size_.height, nullptr, nullptr, projection.hInstance, nullptr);
    return window_ && Position() && Present();
  }

  // Revalidate the connector and timing independently of CCD enumeration
  // order. A hotplug or clone must never turn the destination into the source.
  bool Refresh() {
    windows_display::Layout live;
    if (!live.Read() || live.paths.size() != 2) return false;
    const auto* path = live.ConnectedPathTo(target_);
    const auto* mode = path ? live.SourceMode(*path) : nullptr;
    if (!mode || mode->sourceMode.position.x || mode->sourceMode.position.y) return false;
    source_ = {int(mode->sourceMode.width), int(mode->sourceMode.height)};
    live.paths.erase(live.paths.begin() + (path - live.paths.data()));
    if (!panel_.Matches(live) || !ValidDisplayResolution(source_)) return false;
    return !window_ || Position();
  }

  VirtualDisplayMode Source() const { return {source_.width, source_.height}; }

  bool Present() {
    if (!IsWindowVisible(window_) || !frame_.EnsureSize(source_.width, source_.height)) return false;
    POINT pointer{};
    // Do not clip the system cursor. Return a local mouse that crossed the
    // left edge to the interactive desktop without overriding an app's clip.
    if (GetCursorPos(&pointer) && pointer.x < 0 && pointer.x >= -size_.width &&
        pointer.y >= 0 && pointer.y < size_.height)
      SetCursorPos(0, (std::min)(pointer.y, LONG(source_.height - 1)));
    HDC screen = GetDC(nullptr);
    if (!screen) return false;
    const BOOL copied = BitBlt(frame_.dc(), 0, 0, source_.width, source_.height, screen,
                               0, 0, SRCCOPY | CAPTUREBLT);
    ReleaseDC(nullptr, screen);
    if (!copied) return false;
    CURSORINFO cursor{sizeof(cursor)};
    if (GetCursorInfo(&cursor))
      DrawCursorInCapture(frame_.dc(), cursor, 0, 0, source_.width, source_.height);
    if (!GdiFlush()) return false;

    // A DIB works across adapters, including an indirect display and a
    // physical GPU with incompatible device contexts.
    HDC dest = GetDC(window_);
    if (!dest) return false;
    const auto rect = FitMirror(source_, size_);
    if (rect.width != size_.width || rect.height != size_.height) {
      const int saved = SaveDC(dest);
      if (saved) {
        ExcludeClipRect(dest, rect.x, rect.y, rect.x + rect.width, rect.y + rect.height);
        PatBlt(dest, 0, 0, size_.width, size_.height, BLACKNESS);
        RestoreDC(dest, saved);
      }
    }
    BITMAPINFO image{};
    image.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    image.bmiHeader.biWidth = source_.width;
    image.bmiHeader.biHeight = -source_.height;
    image.bmiHeader.biPlanes = 1;
    image.bmiHeader.biBitCount = 32;
    SetStretchBltMode(dest, HALFTONE);
    SetBrushOrgEx(dest, 0, 0, nullptr);
    const int lines = StretchDIBits(dest, rect.x, rect.y, rect.width, rect.height,
        0, 0, source_.width, source_.height, frame_.bits(), &image, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(window_, dest);
    return lines > 0;
  }

 private:
  bool Position() {
    RECT bounds{};
    const RECT expected{-size_.width, 0, 0, size_.height};
    if (IsWindowVisible(window_) && GetWindowRect(window_, &bounds) && EqualRect(&bounds, &expected))
      return true;
    return SetWindowPos(window_, HWND_TOPMOST, -size_.width, 0, size_.width, size_.height,
                        SWP_NOACTIVATE | SWP_SHOWWINDOW) &&
           GetWindowRect(window_, &bounds) && EqualRect(&bounds, &expected);
  }

  HWND window_ = nullptr;
  CaptureDib frame_;
  windows_display::Layout panel_;
  DISPLAYCONFIG_PATH_TARGET_INFO target_{};
  DisplayResolution size_, source_;
};

}  // namespace crossdesk
