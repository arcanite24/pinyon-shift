// Regression tests + negative controls for non-16:9 loading-screen and FMV
// aspect-preserving placement (Issue #1197 Slice 3).

#include <iostream>
#include <string>

#include <rex/ui/presenter.h>

namespace {

int g_failures = 0;

void CheckRect(const char* name, const rex::ui::Presenter::GuestOutputRect& got, int32_t exp_x,
               int32_t exp_y, uint32_t exp_w, uint32_t exp_h) {
  if (got.x != exp_x || got.y != exp_y || got.width != exp_w || got.height != exp_h) {
    std::cerr << "FAIL [" << name << "]: got (" << got.x << ", " << got.y << ", " << got.width
              << "x" << got.height << "), expected (" << exp_x << ", " << exp_y << ", " << exp_w
              << "x" << exp_h << ")\n";
    ++g_failures;
  }
}

}  // namespace

int main() {
  using P = rex::ui::Presenter;

  // 16:9 native displays: full frame, zero bars.
  CheckRect("16:9 1080p",
            P::ComputeGuestOutputRect(1920, 1080, 1920, 1080, 16, 9, false, 90, 90, true, false), 0,
            0, 1920, 1080);
  CheckRect("16:9 4K forced",
            P::ComputeGuestOutputRect(3840, 2160, 3840, 2160, 1280, 720, false, 90, 90, false,
                                      true),
            0, 0, 3840, 2160);

  // 21:9 (3440x1440): exact 16:9 pillarbox with 440px bars left and right.
  CheckRect("21:9 letterbox=true",
            P::ComputeGuestOutputRect(3440, 1440, 3440, 1440, 16, 9, false, 90, 90, true, false),
            440, 0, 2560, 1440);
  // 32:9 (5120x1440): exact 16:9 pillarbox with 1280px bars left and right.
  CheckRect("32:9 letterbox=true",
            P::ComputeGuestOutputRect(5120, 1440, 5120, 1440, 16, 9, false, 90, 90, true, false),
            1280, 0, 2560, 1440);
  // 16:10 (2560x1600): exact 16:9 letterbox with 80px bars top and bottom.
  CheckRect("16:10 letterbox=true",
            P::ComputeGuestOutputRect(2560, 1600, 2560, 1600, 16, 9, false, 90, 90, true, false),
            0, 80, 2560, 1440);
  // 4:3 (1600x1200): exact 16:9 letterbox with 150px bars top and bottom.
  CheckRect("4:3 letterbox=true",
            P::ComputeGuestOutputRect(1600, 1200, 1600, 1200, 16, 9, false, 90, 90, true, false),
            0, 150, 1600, 900);

  // Negative control 1: opt-in Ultrawide / Stretch gameplay (present_letterbox=false,
  // force_letterbox=false) MUST still fill the full window.
  CheckRect("neg 21:9 gameplay stretch",
            P::ComputeGuestOutputRect(3440, 1440, 3440, 1440, 16, 9, false, 90, 90, false, false),
            0, 0, 3440, 1440);
  CheckRect("neg 32:9 gameplay stretch",
            P::ComputeGuestOutputRect(5120, 1440, 5120, 1440, 16, 9, false, 90, 90, false, false),
            0, 0, 5120, 1440);

  // Negative control 2: 16:9 loading screens & FMVs (force_letterbox=true) MUST
  // pillarbox/letterbox even when present_letterbox=false AND overscan crop=true.
  CheckRect("neg 21:9 loading forced over stretch+crop",
            P::ComputeGuestOutputRect(3440, 1440, 3440, 1440, 1280, 720, true, 90, 90, false, true),
            440, 0, 2560, 1440);
  CheckRect("neg 32:9 loading forced over stretch",
            P::ComputeGuestOutputRect(5120, 1440, 5120, 1440, 1280, 720, false, 90, 90, false,
                                      true),
            1280, 0, 2560, 1440);
  CheckRect("neg 16:10 loading forced over stretch+crop",
            P::ComputeGuestOutputRect(2560, 1600, 2560, 1600, 1280, 720, true, 90, 90, false, true),
            0, 80, 2560, 1440);
  CheckRect("neg 4:3 loading forced over stretch",
            P::ComputeGuestOutputRect(1600, 1200, 1600, 1200, 1280, 720, false, 90, 90, false,
                                      true),
            0, 150, 1600, 900);

  // Negative control 3: 1px pillarbox rounding (output_x == 1) must stay
  // centered and preserve aspect ratio instead of stretching to full host_rt.
  CheckRect("1px pillarbox rounding guard",
            P::ComputeGuestOutputRect(2562, 1440, 2562, 1440, 16, 9, false, 90, 90, false, true),
            1, 0, 2560, 1440);
  // Negative control 3b: slightly-taller 1px letterbox rounding (output_y == 1).
  CheckRect("1px letterbox rounding guard",
            P::ComputeGuestOutputRect(2560, 1442, 2560, 1442, 16, 9, false, 90, 90, false, true),
            0, 1, 2560, 1440);

  // Negative control 4: zero dimensions return empty rect cleanly.
  CheckRect("zero dimensions",
            P::ComputeGuestOutputRect(0, 1440, 3440, 1440, 16, 9, false, 90, 90, true, true), 0, 0,
            0, 0);

  if (g_failures != 0) {
    std::cerr << g_failures << " loading-screen aspect check(s) failed\n";
    return 1;
  }
  std::cout << "All non-16:9 loading-screen aspect checks passed.\n";
  return 0;
}
