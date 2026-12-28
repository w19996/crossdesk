#pragma once

#include <display_resolution.h>

namespace crossdesk {

// Pixel coordinates on the physical panel. Keep the entire virtual desktop
// visible and center any odd spare pixel on the right or bottom.
struct MirrorRect {
  int x, y, width, height;
};

inline MirrorRect FitMirror(DisplayResolution source, DisplayResolution panel) {
  if (!ValidDisplayResolution(source) || !ValidDisplayResolution(panel)) return {};
  int width = panel.width, height = panel.height;
  if (int64_t(width) * source.height > int64_t(height) * source.width)
    width = (std::max)(1, int(int64_t(height) * source.width / source.height));
  else
    height = (std::max)(1, int(int64_t(width) * source.height / source.width));
  return {(panel.width - width) / 2, (panel.height - height) / 2, width, height};
}

}  // namespace crossdesk
