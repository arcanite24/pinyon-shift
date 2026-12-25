#pragma once

#include <string>

namespace pinyon_shift::hitch {

// Called by the title's frame hook on its main thread. On Windows, when
// pinyon_shift_hitch_sample_ms is set and a frame runs longer, a sampler
// thread logs where that frame's time went by guest function ("Hitch:"
// lines). Elsewhere it does nothing.
void NoteFrame();

// Returns the most recent sampled hitch's top guest/host leaf summary (empty if none).
#if defined(_WIN32)
std::string LastHitchSummary();
#else
inline std::string LastHitchSummary() { return {}; }
#endif

}  // namespace pinyon_shift::hitch
