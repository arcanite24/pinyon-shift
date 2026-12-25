#include <cassert>
#include <cstdio>
#include <map>
#include <memory>
#include <vector>

#include <rex/cvar.h>
#include <rex/input/device_assignment.h>
#include <rex/input/input_system.h>
#include <rex/input/pad_remap.h>
#include <rex/ui/keybinds.h>

namespace {

using rex::X_RESULT;
using rex::X_STATUS;
using namespace rex::input;

class MockPadDriver final : public InputDriver {
 public:
  MockPadDriver() : InputDriver(nullptr, 0) {}
  X_STATUS Setup() override { return X_STATUS_SUCCESS; }

  void Add(uint64_t id, bool synthetic = false) {
    DeviceInfo info;
    info.id = static_cast<DeviceId>(id);
    info.synthetic = synthetic;
    devices_.push_back(info);
    states_[info.id] = {};
    extras_[info.id] = {};
  }
  void SetButtons(uint64_t id, uint16_t buttons, uint8_t lt = 0, uint8_t rt = 0) {
    auto& gp = states_[static_cast<DeviceId>(id)].gamepad;
    gp.buttons = buttons;
    gp.left_trigger = lt;
    gp.right_trigger = rt;
  }
  void SetExtra(uint64_t id, uint32_t extra_buttons, uint64_t raw_buttons = 0) {
    auto& e = extras_[static_cast<DeviceId>(id)];
    e.extra_buttons = extra_buttons;
    e.raw_buttons = raw_buttons;
  }

  void EnumerateDevices(std::vector<DeviceInfo>& out) override { out = devices_; }
  X_RESULT GetDeviceState(DeviceId id, X_INPUT_STATE* out_state) override {
    auto it = states_.find(id);
    if (it == states_.end()) return X_ERROR_DEVICE_NOT_CONNECTED;
    *out_state = it->second;
    return X_ERROR_SUCCESS;
  }
  X_RESULT GetDeviceExtraState(DeviceId id, PadExtraState* out_extra) override {
    auto it = states_.find(id);
    if (it == states_.end()) return X_ERROR_DEVICE_NOT_CONNECTED;
    *out_extra = extras_[id];
    out_extra->raw_xbuttons = uint16_t(it->second.gamepad.buttons);
    out_extra->left_trigger = it->second.gamepad.left_trigger;
    out_extra->right_trigger = it->second.gamepad.right_trigger;
    return X_ERROR_SUCCESS;
  }
  X_RESULT GetDeviceCapabilities(DeviceId, uint32_t, X_INPUT_CAPABILITIES* out) override {
    *out = {};
    return X_ERROR_SUCCESS;
  }
  X_RESULT SetDeviceVibration(DeviceId, X_INPUT_VIBRATION*) override { return X_ERROR_SUCCESS; }
  X_RESULT GetDeviceKeystroke(DeviceId, uint32_t, X_INPUT_KEYSTROKE*) override {
    return X_ERROR_EMPTY;
  }

 private:
  std::vector<DeviceInfo> devices_;
  std::map<DeviceId, X_INPUT_STATE> states_;
  std::map<DeviceId, PadExtraState> extras_;
};

void TestChordParsingAndMatching() {
  const auto terms = ParsePadChord("L4, BACK+RB, BTN14+LT, P1+R4");
  assert(terms.size() == 4);
  assert(FormatPadChordTerm(terms[0]) == "L4");
  assert(FormatPadChordTerm(terms[1]) == "RB+BACK");
  assert(FormatPadChordTerm(terms[2]) == "BTN14+LT");
  assert(FormatPadChordTerm(terms[3]) == "R4+P1");
  assert(FormatPadChordDisplay("L4,BACK+RB") == "L4 / RB + BACK");

  PadExtraState s = {};
  assert(!MatchPadChordTerm(terms[0], s));
  s.extra_buttons = kPadExtraL4;
  assert(MatchPadChordTerm(terms[0], s));
  assert(AnyPadChordTermPressed(terms[0], s));
  assert(!MatchPadChordTerm(terms[1], s));

  s = {};
  s.raw_buttons = uint64_t(1) << 14;
  s.left_trigger = 200;
  assert(MatchPadChordTerm(terms[2], s));
  s.left_trigger = 10;
  assert(!MatchPadChordTerm(terms[2], s));
  assert(AnyPadChordTermPressed(terms[2], s));

  assert(ParsePadChord("BOGUS_KEY").empty());
  assert(ParsePadChord("BTN64").empty());
}

void TestLeakFreeExtraAndMixedChords() {
  auto owned = std::make_unique<MockPadDriver>();
  MockPadDriver* driver = owned.get();
  auto system = std::make_unique<InputSystem>(nullptr);
  system->AddDriver(std::move(owned));
  system->SetDeviceAssignment(std::make_unique<SlotAssignment>());

  driver->Add(1);
  driver->SetButtons(1, X_INPUT_GAMEPAD_A | X_INPUT_GAMEPAD_BACK | X_INPUT_GAMEPAD_RIGHT_SHOULDER);
  driver->SetExtra(1, kPadExtraL4, uint64_t(1) << 15);

  PadExtraState extra = {};
  assert(system->GetHostPadExtraState(0, &extra) == X_ERROR_SUCCESS);
  assert((extra.extra_buttons & kPadExtraL4) != 0);
  assert((extra.raw_buttons & (uint64_t(1) << 15)) != 0);
  assert((extra.raw_xbuttons & X_INPUT_GAMEPAD_A) != 0);

  // Pure extra button bind (L4) must leave guest Xbox buttons completely untouched.
  rex::cvar::SetFlagByName("pad_chord_renderer_toggle", "L4");
  X_INPUT_STATE state = {};
  assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
  assert(uint16_t(state.gamepad.buttons) ==
         uint16_t(X_INPUT_GAMEPAD_A | X_INPUT_GAMEPAD_BACK | X_INPUT_GAMEPAD_RIGHT_SHOULDER));

  // Mixed Xbox chord (BACK+RB) suppresses only BACK & RB, leaving A intact.
  rex::cvar::SetFlagByName("pad_chord_renderer_capture", "BACK+RB");
  assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
  assert(uint16_t(state.gamepad.buttons) == uint16_t(X_INPUT_GAMEPAD_A));

  // Release BACK+RB and verify capture suppression does not interfere with raw extra reads.
  driver->SetButtons(1, X_INPUT_GAMEPAD_A);
  driver->SetExtra(1, kPadExtraR4, 0);
  system->SetChordCaptureSuppressed(true);
  assert(system->GetHostPadExtraState(0, &extra) == X_ERROR_SUCCESS);
  assert((extra.extra_buttons & kPadExtraR4) != 0);
  system->SetChordCaptureSuppressed(false);
  driver->SetExtra(1, 0, 0);
  rex::cvar::SetFlagByName("pad_chord_renderer_toggle", "");
  rex::cvar::SetFlagByName("pad_chord_renderer_capture", "");
  assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
}

void TestSingleFireAcrossMultipleDriversAndPads() {
  int fire_count = 0;
  rex::ui::RegisterBind("bind_renderer_toggle", "F10", "Toggle renderer", [&]() { ++fire_count; });

  auto physical_owned = std::make_unique<MockPadDriver>();
  MockPadDriver* physical = physical_owned.get();
  auto synth_owned = std::make_unique<MockPadDriver>();
  MockPadDriver* synth = synth_owned.get();

  auto system = std::make_unique<InputSystem>(nullptr);
  system->AddDriver(std::move(physical_owned));
  system->AddDriver(std::move(synth_owned));
  system->SetDeviceAssignment(std::make_unique<SharedAssignment>());

  // Physical active pad + second idle physical pad + synthetic NOP-like pad,
  // matching the live Windows setup (SDL + NopInputDriver under SharedAssignment).
  physical->Add(10, false);
  physical->Add(11, false);
  synth->Add(20, true);

  rex::cvar::SetFlagByName("pad_chord_renderer_toggle", "L4");

  X_INPUT_STATE state = {};
  // Holding L4 across 20 consecutive guest + host polls must fire strictly once.
  physical->SetExtra(10, kPadExtraL4);
  for (int i = 0; i < 20; ++i) {
    assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
    assert(system->GetHostPadState(0, &state) == X_ERROR_SUCCESS);
  }
  assert(fire_count == 1);

  // Release L4 -> no spurious trigger.
  physical->SetExtra(10, 0);
  for (int i = 0; i < 5; ++i) {
    assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
  }
  assert(fire_count == 1);

  // Press L4 a second time -> fires strictly once more.
  physical->SetExtra(10, kPadExtraL4);
  for (int i = 0; i < 10; ++i) {
    assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
  }
  assert(fire_count == 2);

  // While capture suppression is active, pressing + releasing must not fire on
  // resume if still held.
  physical->SetExtra(10, 0);
  assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
  system->SetChordCaptureSuppressed(true);
  physical->SetExtra(10, kPadExtraL4);
  assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
  system->SetChordCaptureSuppressed(false);
  for (int i = 0; i < 5; ++i) {
    assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
  }
  assert(fire_count == 2);

  // Clean up latch & bind.
  physical->SetExtra(10, 0);
  assert(system->GetState(0, &state) == X_ERROR_SUCCESS);
  rex::cvar::SetFlagByName("pad_chord_renderer_toggle", "");
  rex::ui::UnregisterBind("bind_renderer_toggle");
}

}  // namespace

int main() {
  TestChordParsingAndMatching();
  TestLeakFreeExtraAndMixedChords();
  TestSingleFireAcrossMultipleDriversAndPads();
  std::puts("pad chord & extra button tests passed");
  return 0;
}
