#pragma once

#include <cstdint>

namespace pinyon_shift::diagnostics {

// Shared POD event layout matching ShiftMissingEvent / ShiftAudioMissingEvent
// without pulling shift-engine ABI headers into host diagnostics or UI code.
struct SessionMissingEvent {
  uint32_t category = 0u;
  uint32_t count = 0u;
  uint64_t first_frame = 0u;
  uint64_t last_frame = 0u;
  int32_t car_id = 0;
  float world_pos[3]{};
  char key[128]{};
  char detail[128]{};
};

}  // namespace pinyon_shift::diagnostics
