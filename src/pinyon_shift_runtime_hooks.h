#pragma once

#include <cstdint>
#include <functional>
#include <filesystem>
#include <string_view>
namespace rex::runtime { class FunctionDispatcher; }

// v4 diagnostic (pinyon_shift_car_challenge_gate_probe): report the Forza
// server as available to trace what 1000 Club needs offline.
void PinyonShiftInstallCarChallengeProbe(rex::runtime::FunctionDispatcher* dispatcher);

// The world's time of day in seconds since midnight, or -1 outside the
// world (menus, loading) or when it can't be read.
double PinyonShiftGameSecondsOfDay();

// Kernel file-open observer: tracks whether the movie being played is a boot
// splash intro, which the opt-in opening-movie skip may complete early.
void PinyonShiftObserveGuestFileOpen(std::string_view guest_path);

// The title's render thread has finished a frame (its VdSwap call): the
// simulation step gate (#381) counts steps against these.
void PinyonShiftNoteTitleSwap();

// Called on the guest thread when the player picks SETTINGS in the pause menu;
// the handler must hand the work to the UI thread and return at once.
// NP-4.4 Hor+: the factor the title's 16:9 main-view aspect is multiplied by
// (1 keeps it), so a wider window shows more of the world horizontally.
void PinyonShiftSetViewportAspectScale(float scale);
// Called (on the title's thread) when frames switch between the widened
// gameplay view (false) and the title's 16:9 screens (true): menus, the
// Autoshow, loading and the pause map.
void PinyonShiftSetMapViewCallback(std::function<void(bool open)> callback);
// Invoked synchronously on the calling thread whenever frames transition
// between widened gameplay and 16:9 narrow screens (loading, menus, map),
// avoiding async UI-thread lag on present_letterbox.
void PinyonShiftSetForceLetterboxCallback(std::function<void(bool force)> callback);
bool PinyonShiftIsNarrowView();

void PinyonShiftSetPauseSettingsHandler(std::function<void()> handler);

// AC-3.3: plays the title's own HUD reward cue at the next audio update
// (any thread). The first call installs the audio update hook.
void PinyonShiftPlayNotificationSound();
