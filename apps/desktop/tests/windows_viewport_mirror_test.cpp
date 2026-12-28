#include <iostream>

#include "gui/runtime/display_resolution_state.h"
#include "platform/windows/privacy/viewport_mirror.h"

int main() {
  using namespace crossdesk;
  const DisplayResolution panel{1920, 1080}, native{1280, 720}, custom{2560, 1600};
  DisplayResolutionInfo info;
  info.display_key = "panel";
  info.current = panel;
  info.modes = {panel, native};
  info.supports_virtual_follow = true;
  info.mirror_source = panel;

  bool ok = true;
  auto check = [&](bool pass, const char* message) {
    if (!pass) std::cerr << message << '\n';
    ok &= pass;
  };
  DisplayResolutionState state;
  state.UpdateDisplays({info}, 1);
  auto& display = state.StateFor(info);
  display.SetPreference(true, true);
  check(!state.BeginFollowing(info, panel, 2, 1, true), "Same size needs no mode change");
  check(state.BeginFollowing(info, native, 3, 1, true) && display.requested.virtual_follow &&
        display.requested.resolution == native, "An advertised size must still use a VDD");
  display.RetryableFailure(4);
  check(!state.BeginFollowing(info, native, 5, 1, true), "Driver failure must leave the panel alone");
  check(state.BeginFollowing(info, custom, 6, 1, true) && display.requested.virtual_follow &&
        display.requested.resolution == custom, "A different size should be tried");
  display.SetPreference(true, true);
  info.current = native;
  info.virtual_follow = true;
  state.UpdateDisplays({info}, 7);
  check(FixedDisplayMode(info, {}) == panel, "Leaving follow must restore the original mode");
  check(state.BeginFollowing(info, panel, 8, 1, true) && display.requested.virtual_follow,
        "A live mirrored desktop must stay attached during a resize");

  DisplayMatchContext context;
  info.virtual_follow = false;
  info.current = panel;
  auto mobile = MatchControllerDisplay(info, native, context, 1, false, 0, false);
  check(mobile && mobile->virtual_follow && mobile->mode == native, "Mobile viewport mismatch");
  info.mirror_source.reset();
  auto legacy = MatchControllerDisplay(info, native, context, 1, true, 0, false);
  check(legacy && !legacy->virtual_follow && legacy->mode == native, "Legacy host behavior changed");

  const auto wide = FitMirror(custom, panel);
  check(wide.x == 96 && !wide.y && wide.width == 1728 && wide.height == 1080, "16:10 crop");
  const auto tall = FitMirror(panel, custom);
  check(!tall.x && tall.y == 80 && tall.width == 2560 && tall.height == 1440, "16:9 crop");
  const auto rotated = FitMirror({1080, 1920}, panel);
  check(rotated.x == 656 && rotated.width == 607 && rotated.height == 1080, "Portrait fit");
  check(!FitMirror({}, panel).width, "Invalid source");
  return ok ? 0 : 1;
}
