#include "native_audio/forzatech_audio_bridge.h"

#include "guest_native/guest_native.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "pinyon_shift_diagnostics.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/input/input.h>
#include <rex/input/input_system.h>
#include <rex/logging/macros.h>
#include <rex/ui/overlay/debug_overlay.h>
#include <imgui.h>

#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
#include <shift/forzatech_audio_api.h>
#include <shift/forzatech_audio_session_api.h>
static_assert(SHIFT_FORZATECH_AUDIO_ABI_VERSION >= 10u,
              "horizon1-recomp native audio bridge requires ForzaTech Audio ABI v10+");
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
#include <shift/forzatech_title_types.h>
#endif
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif
#endif

REXCVAR_DEFINE_BOOL(
    pinyon_shift_native_audio, true, "Audio",
    "Replace guest FMOD/XMA2 driving audio with Shift Engine native "
    "shift_forzatech_audio.dll (toggleable live in F3 debug overlay)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(
    pinyon_shift_native_audio_dll, "", "Audio",
    "Optional explicit path to shift_forzatech_audio.dll / libshift_forzatech_audio.so")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(
    pinyon_shift_audio_audit, false, "Audio",
    "Log live guest CAudioDynamics snapshot transitions and native audio cue dispatches to JSONL")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DECLARE(bool, pinyon_shift_music);
REXCVAR_DECLARE(int32_t, pinyon_shift_mix_engine);
REXCVAR_DECLARE(int32_t, pinyon_shift_mix_opponents);
REXCVAR_DECLARE(int32_t, pinyon_shift_mix_tyres);
REXCVAR_DECLARE(int32_t, pinyon_shift_mix_wind);
REXCVAR_DECLARE(int32_t, pinyon_shift_mix_ambience);
REXCVAR_DECLARE(int32_t, pinyon_shift_mix_music);
REXCVAR_DECLARE(bool, pinyon_shift_mix_full_dynamic_range);
REXCVAR_DECLARE(uint32_t, pinyon_shift_native_renderer_quality);
REXCVAR_DECLARE(bool, pinyon_shift_native_xb1_audio);

namespace pinyon_shift::native_audio::forzatech_audio_bridge {
namespace {

std::atomic<bool> g_ready{false};
std::atomic<bool> g_active{false};
std::atomic<bool> g_audio_session_recording{false};

#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO

struct AudioApi {
#if defined(_WIN32)
  HMODULE handle = nullptr;
#else
  void* handle = nullptr;
#endif
  decltype(&shift_audio_create) create = nullptr;
  decltype(&shift_audio_destroy) destroy = nullptr;
  decltype(&shift_audio_mount_and_open) mount_and_open = nullptr;
  decltype(&shift_audio_set_world) set_world = nullptr;
  decltype(&shift_audio_swap_car) swap_car = nullptr;
  decltype(&shift_audio_push_vehicle_frame) push_vehicle_frame = nullptr;
  decltype(&shift_audio_push_other_cars) push_other_cars = nullptr;
  decltype(&shift_audio_set_snapshot_mode) set_snapshot_mode = nullptr;
  decltype(&shift_audio_set_race_audio_state) set_race_audio_state = nullptr;
  decltype(&shift_audio_set_master_gain) set_master_gain = nullptr;
  decltype(&shift_audio_set_bus_gains) set_bus_gains = nullptr;
  decltype(&shift_audio_set_full_dynamic_range) set_full_dynamic_range = nullptr;
  decltype(&shift_audio_radio_press) radio_press = nullptr;
  decltype(&shift_audio_radio_select) radio_select = nullptr;
  decltype(&shift_audio_set_radio_off) set_radio_off = nullptr;
  decltype(&shift_audio_trigger_ui) trigger_ui = nullptr;
  decltype(&shift_audio_play_ui_event) play_ui_event = nullptr;
  decltype(&shift_audio_trigger_vo) trigger_vo = nullptr;
  decltype(&shift_audio_trigger_satnav) trigger_satnav = nullptr;
  decltype(&shift_audio_trigger_freeroam_stinger) trigger_freeroam_stinger = nullptr;
  decltype(&shift_audio_set_homespace_mode) set_homespace_mode = nullptr;
  decltype(&shift_audio_set_rewinding) set_rewinding = nullptr;
  decltype(&shift_audio_radio_trigger) radio_trigger = nullptr;
  decltype(&shift_audio_trigger_collision) trigger_collision = nullptr;
  decltype(&shift_audio_trigger_landing) trigger_landing = nullptr;
  decltype(&shift_audio_sync_dynamics_snapshots) sync_dynamics_snapshots = nullptr;
  decltype(&shift_audio_sync_auth_mix) sync_auth_mix = nullptr;
  decltype(&shift_audio_set_dialog_ducking) set_dialog_ducking = nullptr;
  decltype(&shift_audio_set_ambience_state) set_ambience_state = nullptr;
  decltype(&shift_audio_push_showcase) push_showcase = nullptr;
  decltype(&shift_audio_trigger_firework) trigger_firework = nullptr;
  decltype(&shift_audio_set_pa_emitter) set_pa_emitter = nullptr;
  decltype(&shift_audio_render_stereo) render_stereo = nullptr;
  decltype(&shift_audio_get_stats) get_stats = nullptr;
  decltype(&shift_audio_set_session_recording) set_session_recording = nullptr;
  decltype(&shift_audio_copy_recent_pcm) copy_recent_pcm = nullptr;
  decltype(&shift_audio_drain_missing_events) drain_missing_events = nullptr;
  using SetXb1QualityFn = void (*)(ShiftAudioContext* ctx, uint32_t quality_preset);
  SetXb1QualityFn set_xb1_quality = nullptr;

  bool Load() {
    if (handle) return true;
    std::vector<std::filesystem::path> candidates;
    const std::string override_path = REXCVAR_GET(pinyon_shift_native_audio_dll);
    if (!override_path.empty()) candidates.emplace_back(override_path);
#if defined(_WIN32)
    wchar_t exe_buf[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) > 0) {
      candidates.push_back(std::filesystem::path(exe_buf).parent_path() /
                           "shift_forzatech_audio.dll");
    }
    if (const char* env = std::getenv("PINYON_SHIFT_FORZATECH_AUDIO_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
#if defined(PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL)
    candidates.emplace_back(PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL);
#endif
#else
#if defined(__APPLE__)
    {
      char exe_buf[4096]{};
      uint32_t exe_sz = sizeof(exe_buf);
      if (_NSGetExecutablePath(exe_buf, &exe_sz) == 0) {
        std::error_code ec;
        const auto exe_dir = std::filesystem::weakly_canonical(exe_buf, ec).parent_path();
        if (!exe_dir.empty()) candidates.push_back(exe_dir / "libshift_forzatech_audio.dylib");
      }
    }
#endif
    if (const char* env = std::getenv("PINYON_SHIFT_FORZATECH_AUDIO_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
#if defined(__ANDROID__)
    candidates.emplace_back("libshift_forzatech_audio.so");
#else
#if defined(PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL)
    candidates.emplace_back(PINYON_SHIFT_FORZATECH_AUDIO_DEFAULT_DLL);
#endif
#if defined(__APPLE__)
    candidates.emplace_back("libshift_forzatech_audio.dylib");
#else
    candidates.emplace_back("libshift_forzatech_audio.so");
#endif
#endif
#endif
    for (const auto& path : candidates) {
      std::error_code ec;
      if (!path.is_absolute() || std::filesystem::exists(path, ec)) {
#if defined(_WIN32)
        handle = LoadLibraryW(path.c_str());
#else
        handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        if (handle) {
          REXLOG_INFO("ForzaTech native audio loaded: {}", path.string());
          break;
        }
#if !defined(_WIN32)
        if (const char* err = dlerror()) {
          REXLOG_WARN("ForzaTech native audio dlopen({}) failed: {}", path.string(), err);
        }
#endif
      }
    }
    if (!handle) return false;
    auto sym = [&](const char* name) -> void* {
#if defined(_WIN32)
      return reinterpret_cast<void*>(GetProcAddress(handle, name));
#else
      return dlsym(handle, name);
#endif
    };
    create = reinterpret_cast<decltype(create)>(sym("shift_audio_create"));
    destroy = reinterpret_cast<decltype(destroy)>(sym("shift_audio_destroy"));
    mount_and_open = reinterpret_cast<decltype(mount_and_open)>(sym("shift_audio_mount_and_open"));
    set_world = reinterpret_cast<decltype(set_world)>(sym("shift_audio_set_world"));
    swap_car = reinterpret_cast<decltype(swap_car)>(sym("shift_audio_swap_car"));
    push_vehicle_frame =
        reinterpret_cast<decltype(push_vehicle_frame)>(sym("shift_audio_push_vehicle_frame"));
    push_other_cars =
        reinterpret_cast<decltype(push_other_cars)>(sym("shift_audio_push_other_cars"));
    set_snapshot_mode =
        reinterpret_cast<decltype(set_snapshot_mode)>(sym("shift_audio_set_snapshot_mode"));
    set_race_audio_state =
        reinterpret_cast<decltype(set_race_audio_state)>(sym("shift_audio_set_race_audio_state"));
    set_master_gain =
        reinterpret_cast<decltype(set_master_gain)>(sym("shift_audio_set_master_gain"));
    set_bus_gains =
        reinterpret_cast<decltype(set_bus_gains)>(sym("shift_audio_set_bus_gains"));
    set_full_dynamic_range = reinterpret_cast<decltype(set_full_dynamic_range)>(
        sym("shift_audio_set_full_dynamic_range"));
    radio_press = reinterpret_cast<decltype(radio_press)>(sym("shift_audio_radio_press"));
    radio_select = reinterpret_cast<decltype(radio_select)>(sym("shift_audio_radio_select"));
    set_radio_off = reinterpret_cast<decltype(set_radio_off)>(sym("shift_audio_set_radio_off"));
    trigger_ui = reinterpret_cast<decltype(trigger_ui)>(sym("shift_audio_trigger_ui"));
    play_ui_event =
        reinterpret_cast<decltype(play_ui_event)>(sym("shift_audio_play_ui_event"));
    trigger_vo = reinterpret_cast<decltype(trigger_vo)>(sym("shift_audio_trigger_vo"));
    trigger_satnav =
        reinterpret_cast<decltype(trigger_satnav)>(sym("shift_audio_trigger_satnav"));
    trigger_freeroam_stinger = reinterpret_cast<decltype(trigger_freeroam_stinger)>(
        sym("shift_audio_trigger_freeroam_stinger"));
    set_homespace_mode =
        reinterpret_cast<decltype(set_homespace_mode)>(sym("shift_audio_set_homespace_mode"));
    set_rewinding = reinterpret_cast<decltype(set_rewinding)>(sym("shift_audio_set_rewinding"));
    radio_trigger = reinterpret_cast<decltype(radio_trigger)>(sym("shift_audio_radio_trigger"));
    trigger_collision =
        reinterpret_cast<decltype(trigger_collision)>(sym("shift_audio_trigger_collision"));
    trigger_landing =
        reinterpret_cast<decltype(trigger_landing)>(sym("shift_audio_trigger_landing"));
    sync_dynamics_snapshots = reinterpret_cast<decltype(sync_dynamics_snapshots)>(
        sym("shift_audio_sync_dynamics_snapshots"));
    sync_auth_mix = reinterpret_cast<decltype(sync_auth_mix)>(sym("shift_audio_sync_auth_mix"));
    set_dialog_ducking =
        reinterpret_cast<decltype(set_dialog_ducking)>(sym("shift_audio_set_dialog_ducking"));
    set_ambience_state =
        reinterpret_cast<decltype(set_ambience_state)>(sym("shift_audio_set_ambience_state"));
    push_showcase =
        reinterpret_cast<decltype(push_showcase)>(sym("shift_audio_push_showcase"));
    trigger_firework =
        reinterpret_cast<decltype(trigger_firework)>(sym("shift_audio_trigger_firework"));
    set_pa_emitter =
        reinterpret_cast<decltype(set_pa_emitter)>(sym("shift_audio_set_pa_emitter"));
    render_stereo = reinterpret_cast<decltype(render_stereo)>(sym("shift_audio_render_stereo"));
    get_stats = reinterpret_cast<decltype(get_stats)>(sym("shift_audio_get_stats"));
    set_session_recording = reinterpret_cast<decltype(set_session_recording)>(
        sym("shift_audio_set_session_recording"));
    copy_recent_pcm =
        reinterpret_cast<decltype(copy_recent_pcm)>(sym("shift_audio_copy_recent_pcm"));
    drain_missing_events = reinterpret_cast<decltype(drain_missing_events)>(
        sym("shift_audio_drain_missing_events"));
    set_xb1_quality = reinterpret_cast<SetXb1QualityFn>(sym("shift_audio_set_xb1_quality"));
    if (!create || !destroy || !mount_and_open || !push_vehicle_frame || !render_stereo) {
      Unload();
      return false;
    }
    return true;
  }

  void Unload() {
    if (handle) {
#if defined(_WIN32)
      FreeLibrary(handle);
#else
      dlclose(handle);
#endif
      handle = nullptr;
    }
    create = nullptr;
    destroy = nullptr;
    mount_and_open = nullptr;
    set_world = nullptr;
    swap_car = nullptr;
    push_vehicle_frame = nullptr;
    push_other_cars = nullptr;
    set_snapshot_mode = nullptr;
    set_race_audio_state = nullptr;
    set_master_gain = nullptr;
    set_bus_gains = nullptr;
    set_full_dynamic_range = nullptr;
    radio_press = nullptr;
    radio_select = nullptr;
    set_radio_off = nullptr;
    trigger_ui = nullptr;
    play_ui_event = nullptr;
    trigger_vo = nullptr;
    trigger_satnav = nullptr;
    trigger_freeroam_stinger = nullptr;
    set_homespace_mode = nullptr;
    set_rewinding = nullptr;
    radio_trigger = nullptr;
    trigger_collision = nullptr;
    trigger_landing = nullptr;
    sync_dynamics_snapshots = nullptr;
    sync_auth_mix = nullptr;
    set_dialog_ducking = nullptr;
    set_ambience_state = nullptr;
    push_showcase = nullptr;
    trigger_firework = nullptr;
    set_pa_emitter = nullptr;
    render_stereo = nullptr;
    get_stats = nullptr;
    set_xb1_quality = nullptr;
  }
};

class AudioBridgeState {
 public:
  void Install(const MountConfig& mount) {
    std::lock_guard<std::mutex> lock(mutex_);
    mount_ = mount;
    installed_ = true;
    shutting_down_.store(false, std::memory_order_release);
  }

  void Uninstall() {
    shutting_down_.store(true, std::memory_order_release);
    SetOwned(false);
    pinyon_shift::guest_native::SetNativeAudioEngineSource(nullptr, nullptr);
    g_ready.store(false, std::memory_order_release);
    JoinThreads();
    std::lock_guard<std::mutex> lock(mutex_);
    if (ctx_ && api_.destroy) {
      api_.destroy(ctx_);
      ctx_ = nullptr;
    }
    api_.Unload();
    last_xb1_quality_ = UINT32_MAX;
    installed_ = false;
  }

  void UpdateFromGuestScene(const DrivingAudioInput& in) {
    if (!REXCVAR_GET(pinyon_shift_native_audio) || shutting_down_.load(std::memory_order_acquire)) {
      SetOwned(false);
      return;
    }
    if (!in.valid_driving) {
      const int32_t hmode = (in.track_id == 300u)
                                ? 1
                                : ((in.track_id == 301u) ? 2 : ((in.track_id == 304u) ? 3 : 0));
      const bool fmv = pinyon_shift::native_renderer::forzatech_bridge::IsNativeFmvActive();
      if (g_ready.load(std::memory_order_acquire) && ctx_ && !fmv) {
        SyncXb1QualityLocked();
        if (api_.set_homespace_mode && hmode != last_homespace_mode_) {
          api_.set_homespace_mode(ctx_, hmode);
          last_homespace_mode_ = hmode;
        }
        if (in.has_auth_mix && api_.sync_auth_mix) {
          PushAuthMixLocked(in);
        } else {
          const uint32_t snap =
              in.is_paused ? SHIFT_AUDIO_SNAP_PAUSED
                           : ((hmode > 0) ? SHIFT_AUDIO_SNAP_UI_INTERIOR : SHIFT_AUDIO_SNAP_LOADING);
          if (api_.set_snapshot_mode && last_snap_ != snap) {
            api_.set_snapshot_mode(ctx_, snap);
            last_snap_ = snap;
          }
          if (api_.sync_dynamics_snapshots && in.has_dyn_snapshots) {
            api_.sync_dynamics_snapshots(ctx_, in.dyn_snapshots);
            CheckFh1SpeedZoneCueLocked(in);
          }
        }
        if (owned_once_ || hmode > 0) {
          owned_once_ = true;
          SetOwned(true);
          return;
        }
      }
      SetOwned(false);
      return;
    }
    if (!init_started_.load(std::memory_order_acquire) && installed_) {
      StartAsyncInit(in);
      return;
    }
    if (!g_ready.load(std::memory_order_acquire)) {
      SetOwned(false);
      return;
    }

    // Async world swap when switching between Colorado and Rally (ColoradoDirt).
    const char* want_world = (in.track_id == 1148u) ? "coloradodirt" : "colorado";
    if (api_.set_world && ctx_ && !last_world_name_.empty() && last_world_name_ != want_world &&
        !world_swap_busy_.load(std::memory_order_acquire)) {
      last_world_name_ = want_world;
      StartAsyncWorldSwap(last_world_name_, in.position);
    }

    // Async car swap when player changes vehicles.
    if (!in.car_media.empty() && in.car_media != last_car_media_ &&
        !swap_busy_.load(std::memory_order_acquire)) {
      last_car_media_ = in.car_media;
      StartAsyncCarSwap(in.car_media, in.idle_rpm, in.redline_rpm, in.has_turbo,
                        in.has_supercharger);
    }

    ShiftAudioVehicleFrame vf{};
    for (int i = 0; i < 3; ++i) {
      vf.position[i] = in.position[i];
      vf.velocity[i] = in.velocity[i];
      vf.right[i] = in.right[i];
      vf.forward[i] = in.forward[i];
    }
    vf.rpm = in.rpm;
    vf.idle_rpm = in.idle_rpm;
    vf.redline_rpm = in.redline_rpm;
    vf.throttle = in.throttle;
    vf.speed_mps = in.speed_mps;
    vf.gear = in.gear;
    vf.shifting = in.shifting ? 1u : 0u;
    vf.has_turbo = in.has_turbo ? 1u : 0u;
    vf.has_supercharger = in.has_supercharger ? 1u : 0u;
    vf.turbo_psi = in.turbo_psi;
    vf.turbo_norm_rpm = in.turbo_norm_rpm;
    vf.bov_open = in.bov_open ? 1u : 0u;
    vf.supercharger_norm_rpm = in.supercharger_norm_rpm;
    vf.sc_is_centrifugal = in.sc_is_centrifugal ? 1u : 0u;
    vf.clutch_pos = in.clutch_pos;
    vf.gear_ratio = in.gear_ratio;
    vf.top_speed_mph = in.top_speed_mph;
    vf.in_race = in.in_race ? 1u : 0u;
    vf.is_paused = in.is_paused ? 1u : 0u;
    vf.is_cockpit = in.is_cockpit ? 1u : 0u;
    vf.camera_view = in.camera_view;
    vf.is_electric = in.is_electric ? 1u : 0u;
    vf.time_of_day_hours = in.time_of_day_sec / 3600.0f;
    vf.engine_damage = in.engine_damage;
    vf.drivetrain_damage = in.drivetrain_damage;
    vf.active_aero_deploy = in.active_aero_deploy;
    vf.has_camera_pose = in.has_camera_pose ? 1u : 0u;
    if (in.has_camera_pose) {
      for (int i = 0; i < 3; ++i) {
        vf.camera_position[i] = in.camera_position[i];
        vf.camera_right[i] = in.camera_right[i];
        vf.camera_forward[i] = in.camera_forward[i];
      }
    }
    for (int w = 0; w < 4; ++w) {
      vf.wheels[w].slip_ratio = in.wheels[w].slip_ratio;
      vf.wheels[w].slip_angle = in.wheels[w].slip_angle;
      vf.wheels[w].wheel_rpm = in.wheels[w].wheel_rpm;
      vf.wheels[w].load = in.wheels[w].load;
      vf.wheels[w].bottom_out_force = in.wheels[w].bottom_out_force;
      vf.wheels[w].susp_vel = in.wheels[w].susp_vel;
      vf.wheels[w].surface_index = in.wheels[w].surface_index;
      vf.wheels[w].surface_group = in.wheels[w].surface_group;
      vf.wheels[w].contact = in.wheels[w].contact;
    }

    if (ctx_ && api_.push_vehicle_frame) {
      api_.push_vehicle_frame(ctx_, &vf);
      if (api_.push_other_cars) {
        const size_t n = std::min<size_t>(in.other_cars.size(), 32u);
        other_scratch_.resize(n);
        for (size_t i = 0; i < n; ++i) {
          const auto& s = in.other_cars[i];
          auto& d = other_scratch_[i];
          d = {};
          d.car_id = s.car_id;
          for (int k = 0; k < 3; ++k) {
            d.position[k] = s.position[k];
            d.velocity[k] = s.velocity[k];
          }
          d.rpm = s.rpm;
          d.speed_mph = s.speed_mph;
          d.throttle = s.throttle;
          d.slip = s.slip;
          d.is_traffic = s.is_traffic;
          d.archetype = s.archetype;
          d.surface_group = s.surface_group;
          if (!s.media_name.empty()) {
            const size_t n = std::min(s.media_name.size(), sizeof(d.media_name) - 1u);
            std::memcpy(d.media_name, s.media_name.data(), n);
            d.media_name[n] = '\0';
          }
          d.idle_rpm = s.idle_rpm;
          d.redline_rpm = s.redline_rpm;
        }
        api_.push_other_cars(ctx_, other_scratch_.data(), uint32_t(n));
      }
      if (api_.set_rewinding && in.is_rewinding != last_rewinding_) {
        api_.set_rewinding(ctx_, in.is_rewinding ? 1u : 0u);
        last_rewinding_ = in.is_rewinding;
      }
      // Single Authority Rule: when live TU4 CAudioDynamics 10x22 category gains are present,
      // shift_audio_sync_auth_mix owns all 22 category gains, snapshot groups, and car-bus DSP
      // mode exclusively — never run competing set_snapshot_mode / set_race_audio_state /
      // set_dialog_ducking overrides on top.
      if (in.has_auth_mix && api_.sync_auth_mix) {
        PushAuthMixLocked(in);
        if (api_.set_master_gain && std::fabs(last_applied_duck_ - 1.0f) > 0.01f) {
          api_.set_master_gain(ctx_, 1.0f);
          last_applied_duck_ = 1.0f;
          duck_gain_ = 1.0f;
        }
        if (api_.set_dialog_ducking) {
          api_.set_dialog_ducking(ctx_, 0u);
        }
        last_snap_ = UINT32_MAX;
        last_race_mode_ = -1;
      } else {
        if (api_.set_snapshot_mode) {
          const uint32_t snap =
              in.is_rewinding ? SHIFT_AUDIO_SNAP_REWIND
                              : (in.is_paused ? SHIFT_AUDIO_SNAP_PAUSED
                                              : (in.in_race ? SHIFT_AUDIO_SNAP_RACE
                                                            : SHIFT_AUDIO_SNAP_FREEROAM));
          if (snap != last_snap_) {
            api_.set_snapshot_mode(ctx_, snap);
            last_snap_ = snap;
          }
        }
        if (api_.set_race_audio_state && in.in_race) {
          const int32_t rmode = in.pre_event ? 1 : 3;
          if (rmode != last_race_mode_) {
            api_.set_race_audio_state(ctx_, rmode, 0, 0, -1.0);
            last_race_mode_ = rmode;
          }
        } else {
          last_race_mode_ = -1;
        }
        if (api_.sync_dynamics_snapshots && in.has_dyn_snapshots) {
          api_.sync_dynamics_snapshots(ctx_, in.dyn_snapshots);
          CheckFh1SpeedZoneCueLocked(in);
          if (api_.set_master_gain && std::fabs(last_applied_duck_ - 1.0f) > 0.01f) {
            api_.set_master_gain(ctx_, 1.0f);
            last_applied_duck_ = 1.0f;
            duck_gain_ = 1.0f;
          }
          if (api_.set_dialog_ducking) {
            api_.set_dialog_ducking(ctx_, 0u);
          }
        } else if (api_.set_dialog_ducking) {
          api_.set_dialog_ducking(ctx_, in.vo_ducking ? 1u : 0u);
        }
      }
      if (api_.set_ambience_state) {
        const float cam_t = in.is_cockpit ? 1.0f : 0.0f;
        api_.set_ambience_state(ctx_, in.in_race ? 1.0f : 0.0f, in.pre_event ? 1.0f : 0.0f,
                                cam_t, in.in_race ? 0.85f : 0.25f);
      }
      if (api_.set_homespace_mode) {
        const int32_t hmode = (in.track_id == 300u)
                                  ? 1
                                  : ((in.track_id == 301u) ? 2 : ((in.track_id == 304u) ? 3 : 0));
        if (hmode != last_homespace_mode_) {
          api_.set_homespace_mode(ctx_, hmode);
          last_homespace_mode_ = hmode;
        }
      }
      DetectPhysicsImpulses(in);
      SyncMixAndRadioLocked(in);
    }

    const bool fmv = pinyon_shift::native_renderer::forzatech_bridge::IsNativeFmvActive();
    if (!fmv) {
      if (in.pure_driving && stable_frames_ < 4u) ++stable_frames_;
      if (stable_frames_ >= 4u) owned_once_ = true;
    } else {
      stable_frames_ = 0u;
    }
    SetOwned(!fmv && owned_once_);
  }

  void NotifyNotDriving() {
    have_prev_vel_ = false;
    airborne_s_ = 0.0f;
    const bool fmv = pinyon_shift::native_renderer::forzatech_bridge::IsNativeFmvActive();
    if (!REXCVAR_GET(pinyon_shift_native_audio) || shutting_down_.load(std::memory_order_acquire) ||
        !g_ready.load(std::memory_order_acquire) || !ctx_ || !owned_once_ || fmv) {
      stable_frames_ = 0u;
      SetOwned(false);
      return;
    }
    if (api_.set_rewinding && last_rewinding_) {
      api_.set_rewinding(ctx_, 0u);
      last_rewinding_ = false;
    }
    if (api_.sync_auth_mix) {
      ShiftAudioAuthMixDesc off{};
      off.valid = 0u;
      api_.sync_auth_mix(ctx_, &off);
    }
    if (api_.set_snapshot_mode && last_snap_ != SHIFT_AUDIO_SNAP_LOADING) {
      api_.set_snapshot_mode(ctx_, SHIFT_AUDIO_SNAP_LOADING);
      last_snap_ = SHIFT_AUDIO_SNAP_LOADING;
    }
    SetOwned(true);
  }

  void TriggerUiCue(uint32_t cue) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_ui) return;
    api_.trigger_ui(ctx_, cue);
  }

  void PlayUiEvent(const char* play_name, const char* scene, float gain) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.play_ui_event) return;
    api_.play_ui_event(ctx_, play_name, scene, gain);
  }

  void TriggerVo(const char* trigger_id, bool interrupt, int32_t variant) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_vo) return;
    api_.trigger_vo(ctx_, trigger_id, interrupt ? 1u : 0u, variant);
  }

  void TriggerCollision(float rel_speed_mps, const float pos[3], bool is_car_on_car, bool is_break,
                        int16_t surface_type_index, const char* prop_stem) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_collision) return;
    api_.trigger_collision(ctx_, rel_speed_mps, pos, is_car_on_car ? 1u : 0u, is_break ? 1u : 0u,
                           surface_type_index, prop_stem);
  }

  void TriggerLanding(float impact_speed_mps, float air_time_s, const float pos[3],
                      uint8_t surface_hint) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_landing) return;
    api_.trigger_landing(ctx_, impact_speed_mps, air_time_s, pos, surface_hint);
  }

  void TriggerFreeroamStinger(uint32_t kind) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_freeroam_stinger) return;
    api_.trigger_freeroam_stinger(ctx_, kind);
  }

  void PushShowcase(const ShowcaseAudioInput& sc) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.push_showcase) return;
    ShiftAudioShowcaseState st{};
    st.active = sc.active ? 1u : 0u;
    st.kind = sc.kind;
    for (int k = 0; k < 3; ++k) {
      st.position[k] = sc.position[k];
      st.velocity[k] = sc.velocity[k];
    }
    st.speed_mps = sc.speed_mps;
    st.bank_rad = sc.bank_rad;
    st.pitch_rad = sc.pitch_rad;
    api_.push_showcase(ctx_, &st);
  }

  void TriggerFirework(float dist_m, float pan_lr, float gain) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.trigger_firework) return;
    api_.trigger_firework(ctx_, dist_m, pan_lr, gain);
  }

  bool GetRadioHudSnapshot(RadioHudSnapshot& out) {
    out = {};
    std::lock_guard<std::mutex> lock(mutex_);
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.get_stats) return false;
    ShiftAudioStats st{};
    if (api_.get_stats(ctx_, &st) != 0) return false;
    out.station_id = st.radio_station;
    out.off = (st.radio_off != 0u);
    out.popup_alpha = std::clamp(st.radio_popup_alpha, 0.0f, 1.0f);
    out.popup_visible = (out.popup_alpha > 0.005f);
    out.is_press = (st.radio_popup_is_press != 0u);
    std::snprintf(out.station_name, sizeof(out.station_name), "%s", st.radio_station_name);
    std::snprintf(out.track, sizeof(out.track), "%s", st.radio_track);
    std::snprintf(out.artist, sizeof(out.artist), "%s", st.radio_artist);
    return true;
  }

  void DrawDebugOverlaySection() {
    const bool enabled = REXCVAR_GET(pinyon_shift_native_audio);
    const bool ready = g_ready.load(std::memory_order_acquire);
    const bool active = g_active.load(std::memory_order_acquire);
    ImGui::Separator();
    const char* status = !enabled ? "OFF (RETAIL FMOD)"
                                  : (active ? "ACTIVE (FMOD IDLE)" : (ready ? "STANDBY" : "LOADING"));
    const ImVec4 col = !enabled ? ImVec4(0.65f, 0.72f, 0.80f, 1.0f)
                                : (active ? ImVec4(0.35f, 0.92f, 0.52f, 1.0f)
                                          : ImVec4(0.95f, 0.75f, 0.30f, 1.0f));
    ImGui::TextColored(col, "Shift Engine Native Audio [%s]", status);
    ImGui::SameLine();
    if (ImGui::SmallButton(enabled ? "Switch to Retail FMOD##na" : "Enable Native Audio##na")) {
      REXCVAR_SET(pinyon_shift_native_audio, !enabled);
    }
    if (enabled && ready && ctx_ && api_.get_stats) {
      ShiftAudioStats st{};
      if (api_.get_stats(ctx_, &st) == 0) {
        ImGui::Text("  Car %s  Blocks %llu  Peak %.2f  Avg %.2fms",
                    st.active_car[0] ? st.active_car : "?",
                    static_cast<unsigned long long>(st.blocks_rendered), st.peak, st.avg_block_ms);
        if (st.now_playing[0]) {
          ImGui::Text("  Radio: %s", st.now_playing);
        }
        if (api_.radio_press) {
          ImGui::SameLine();
          if (ImGui::SmallButton("<##rad_prev")) api_.radio_press(ctx_, -1);
          ImGui::SameLine();
          if (ImGui::SmallButton(">##rad_next")) api_.radio_press(ctx_, +1);
        }
      }
    }
  }

  void GetDebugUiSnapshot(AudioDebugUiSnapshot& out) {
    out = {};
    out.enabled = REXCVAR_GET(pinyon_shift_native_audio);
    out.ready = g_ready.load(std::memory_order_acquire);
    out.active = g_active.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(mutex_);
    if (out.ready && ctx_ && api_.get_stats) {
      ShiftAudioStats st{};
      if (api_.get_stats(ctx_, &st) == 0) {
        out.has_stats = true;
        out.blocks_rendered = st.blocks_rendered;
        out.peak = st.peak;
        out.avg_block_ms = st.avg_block_ms;
        std::snprintf(out.active_car, sizeof(out.active_car), "%s", st.active_car);
        std::snprintf(out.now_playing, sizeof(out.now_playing), "%s", st.now_playing);
      }
    }
  }

  void PressRadioFromUi(int dir) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (g_ready.load(std::memory_order_acquire) && ctx_ && api_.radio_press) {
      api_.radio_press(ctx_, dir < 0 ? -1 : +1);
    }
  }

  void SetSessionRecording(bool enabled) {
    g_audio_session_recording.store(enabled, std::memory_order_release);
    std::lock_guard<std::mutex> lock(mutex_);
    if (ctx_ && api_.set_session_recording) {
      api_.set_session_recording(ctx_, enabled ? 1u : 0u);
    }
  }

  uint32_t CopyRecentPcm(float* out_lr, uint32_t max_frames, uint32_t* out_sample_rate) {
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.copy_recent_pcm) {
      if (out_sample_rate) *out_sample_rate = 48000u;
      return 0u;
    }
    return api_.copy_recent_pcm(ctx_, out_lr, max_frames, out_sample_rate);
  }

  uint32_t DrainMissingEvents(std::vector<diagnostics::SessionMissingEvent>& out,
                              uint32_t max_events) {
    if (!g_ready.load(std::memory_order_acquire) || !ctx_ || !api_.drain_missing_events ||
        max_events == 0u) {
      return 0u;
    }
    std::vector<ShiftAudioMissingEvent> raw(max_events);
    const uint32_t n = api_.drain_missing_events(ctx_, raw.data(), max_events);
    out.reserve(out.size() + n);
    for (uint32_t i = 0u; i < n; ++i) {
      diagnostics::SessionMissingEvent ev{};
      ev.category = raw[i].category;
      ev.count = raw[i].count;
      ev.first_frame = raw[i].first_frame;
      ev.last_frame = raw[i].last_frame;
      ev.car_id = raw[i].car_id;
      std::memcpy(ev.world_pos, raw[i].world_pos, sizeof(ev.world_pos));
      std::memcpy(ev.key, raw[i].key, sizeof(ev.key));
      std::memcpy(ev.detail, raw[i].detail, sizeof(ev.detail));
      out.push_back(ev);
    }
    return n;
  }

 private:
  static int RenderStereoThunk(void* user, float* out_lr, int frames) {
    auto* self = static_cast<AudioBridgeState*>(user);
    if (!self || !g_ready.load(std::memory_order_acquire) || !self->ctx_ ||
        !self->api_.render_stereo) {
      return 0;
    }
    return self->api_.render_stereo(self->ctx_, out_lr, frames);
  }

  void SetOwned(bool own) {
    const bool prev = g_active.exchange(own, std::memory_order_acq_rel);
    if (prev != own) {
      // Pass `this` on handback so fmod_output finishes its 10.6 ms crossfade without hard-cutting;
      // Uninstall() clears with (nullptr, nullptr) before tearing down ctx_.
      pinyon_shift::guest_native::SetNativeAudioEngineSource(own ? &RenderStereoThunk : nullptr,
                                                             this);
      diagnostics::RecordEvent("audio.forzatech_native_mode",
                               {{"active", own ? "1" : "0"}});
    }
  }

  void StartAsyncInit(const DrivingAudioInput& in) {
    if (init_started_.exchange(true, std::memory_order_acq_rel)) return;
    MountConfig mount_copy;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      mount_copy = mount_;
    }
    const std::string car = in.car_media.empty() ? std::string("MAZ_MX5_94") : in.car_media;
    const std::string world = (in.track_id == 1148u) ? "coloradodirt" : "colorado";
    const double idle = in.idle_rpm;
    const double red = in.redline_rpm;
    const float sx = in.position[0], sy = in.position[1], sz = in.position[2];
    last_car_media_ = car;
    last_world_name_ = world;
    init_thread_ = std::thread([this, mount_copy, car, world, idle, red, sx, sy, sz]() {
      if (shutting_down_.load(std::memory_order_acquire)) return;
      if (!api_.Load()) {
        REXLOG_WARN("ForzaTech native audio DLL not found; keeping guest FMOD");
        return;
      }
      ShiftAudioContext* c = nullptr;
      char err[256]{};
      if (api_.create(SHIFT_FORZATECH_AUDIO_ABI_VERSION, &c, err, sizeof(err)) != 0 || !c) {
        REXLOG_WARN("ForzaTech shift_audio_create failed: {}", err);
        return;
      }
      const std::string game_u8 = mount_copy.game_root.string();
      const std::string tu_u8 = mount_copy.tu_path.string();
      const std::string dlc_u8 = mount_copy.dlc_dir.string();
      const std::string cache_u8 = mount_copy.cache_dir.string();
      std::vector<std::string> mod_u8;
      std::vector<const char*> mod_ptrs;
      for (const auto& m : mount_copy.mod_roots) {
        if (mod_u8.size() >= SHIFT_AUDIO_MAX_EXTRA_ROOTS) break;
        mod_u8.push_back(m.string());
      }
      for (const auto& s : mod_u8) mod_ptrs.push_back(s.c_str());

      ShiftAudioMountDesc md{};
      md.abi_version = SHIFT_FORZATECH_AUDIO_ABI_VERSION;
      md.sample_rate = 48000u;
      md.game_root = game_u8.c_str();
      md.tu_path = tu_u8.empty() ? nullptr : tu_u8.c_str();
      md.dlc_dir = dlc_u8.empty() ? nullptr : dlc_u8.c_str();
      md.cache_dir = cache_u8.empty() ? nullptr : cache_u8.c_str();
      md.world_name = world.c_str();
      md.game_id = "fh1";
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
      md.title_id = SHIFT_TITLE_FH1;
#else
      md.title_id = 1u;
#endif
      md.initial_car_media = car.c_str();
      md.idle_rpm = idle;
      md.redline_rpm = red;
      md.spawn_pos[0] = sx;
      md.spawn_pos[1] = sy;
      md.spawn_pos[2] = sz;
      md.mod_root_count = uint32_t(mod_ptrs.size());
      for (size_t i = 0; i < mod_ptrs.size(); ++i) md.mod_roots[i] = mod_ptrs[i];

      if (api_.mount_and_open(c, &md, err, sizeof(err)) != 0) {
        REXLOG_WARN("ForzaTech shift_audio_mount_and_open failed: {}", err);
        api_.destroy(c);
        return;
      }
      if (shutting_down_.load(std::memory_order_acquire)) {
        api_.destroy(c);
        return;
      }
      ctx_ = c;
      SyncXb1QualityLocked();
      if (g_audio_session_recording.load(std::memory_order_acquire) && api_.set_session_recording) {
        api_.set_session_recording(ctx_, 1u);
      }
      g_ready.store(true, std::memory_order_release);
      REXLOG_INFO("ForzaTech native audio ready (world={}, car={})", world, car);
      diagnostics::RecordEvent("audio.forzatech_native_ready",
                               {{"world", world}, {"car", car}});
    });
  }

  void StartAsyncWorldSwap(const std::string& world, const float pos[3]) {
    if (world_swap_busy_.exchange(true, std::memory_order_acq_rel)) return;
    if (world_swap_thread_.joinable()) world_swap_thread_.join();
    const float sx = pos[0], sy = pos[1], sz = pos[2];
    world_swap_thread_ = std::thread([this, world, sx, sy, sz]() {
      if (!shutting_down_.load(std::memory_order_acquire) && ctx_ && api_.set_world) {
        const float sp[3] = {sx, sy, sz};
        (void)api_.set_world(ctx_, world.c_str(), nullptr, sp);
      }
      world_swap_busy_.store(false, std::memory_order_release);
    });
  }

  void StartAsyncCarSwap(const std::string& car, double idle, double red, bool turbo, bool sc) {
    if (swap_busy_.exchange(true, std::memory_order_acq_rel)) return;
    if (swap_thread_.joinable()) swap_thread_.join();
    swap_thread_ = std::thread([this, car, idle, red, turbo, sc]() {
      if (!shutting_down_.load(std::memory_order_acquire) && ctx_ && api_.swap_car) {
        char err[256]{};
        (void)api_.swap_car(ctx_, car.c_str(), idle, red, turbo ? 1u : 0u, sc ? 1u : 0u, err,
                            sizeof(err));
      }
      swap_busy_.store(false, std::memory_order_release);
    });
  }

  void SyncXb1QualityLocked() {
    if (!ctx_ || !api_.set_xb1_quality) return;
    const uint32_t q = REXCVAR_GET(pinyon_shift_native_renderer_quality);
    const bool xb1_audio = REXCVAR_GET(pinyon_shift_native_xb1_audio);
    const uint32_t eff_q = (q == 4u || q <= 3u || !xb1_audio) ? 4u : ((q == 5u) ? 6u : q);
    if (eff_q != last_xb1_quality_) {
      api_.set_xb1_quality(ctx_, eff_q);
      last_xb1_quality_ = eff_q;
    }
  }

  void SyncMixAndRadioLocked(const DrivingAudioInput& in) {
    if (!ctx_) return;
    SyncXb1QualityLocked();
    const int32_t m_eng = REXCVAR_GET(pinyon_shift_mix_engine);
    const int32_t m_opp = REXCVAR_GET(pinyon_shift_mix_opponents);
    const int32_t m_tyr = REXCVAR_GET(pinyon_shift_mix_tyres);
    const int32_t m_wnd = REXCVAR_GET(pinyon_shift_mix_wind);
    const int32_t m_amb = REXCVAR_GET(pinyon_shift_mix_ambience);
    const int32_t m_mus = REXCVAR_GET(pinyon_shift_mix_music);
    const bool m_fdr = REXCVAR_GET(pinyon_shift_mix_full_dynamic_range);
    if (!mix_synced_ || m_eng != last_mix_[0] || m_opp != last_mix_[1] || m_tyr != last_mix_[2] ||
        m_wnd != last_mix_[3] || m_amb != last_mix_[4] || m_mus != last_mix_[5] || m_fdr != last_fdr_) {
      mix_synced_ = true;
      last_mix_[0] = m_eng;
      last_mix_[1] = m_opp;
      last_mix_[2] = m_tyr;
      last_mix_[3] = m_wnd;
      last_mix_[4] = m_amb;
      last_mix_[5] = m_mus;
      last_fdr_ = m_fdr;
      if (api_.set_bus_gains) {
        auto pct = [](int32_t v) { return std::clamp(float(v) * 0.01f, 0.0f, 2.0f); };
        api_.set_bus_gains(ctx_, pct(m_eng), pct(m_opp), pct(m_tyr), pct(m_wnd), pct(m_amb),
                           pct(m_mus));
      }
      if (api_.set_full_dynamic_range) {
        api_.set_full_dynamic_range(ctx_, m_fdr ? 1u : 0u);
      }
    }
    const bool custom_music = REXCVAR_GET(pinyon_shift_music);
    if (api_.set_radio_off && custom_music != last_custom_music_) {
      last_custom_music_ = custom_music;
      api_.set_radio_off(ctx_, custom_music ? 1u : 0u);
      if (!custom_music) last_guest_station_ = -2;
    }
    if (!custom_music) {
      int32_t off_idx = 3;
      const int32_t guest_st = pinyon_shift::guest_native::GetGuestRadioStation(&off_idx);
      if (guest_st >= 0) {
        if (guest_st != last_guest_station_) {
          const bool user_change = (last_guest_station_ >= 0);
          last_guest_station_ = guest_st;
          if (api_.radio_select) {
            api_.radio_select(ctx_, guest_st, user_change ? 1u : 0u);
          } else if (api_.set_radio_off) {
            api_.set_radio_off(ctx_, guest_st == off_idx ? 1u : 0u);
          }
          diagnostics::RecordEvent(
              "audio.forzatech_radio_sync",
              {{"station", std::to_string(guest_st)}, {"off_index", std::to_string(off_idx)}});
        }
      } else if (api_.radio_press && mount_.input_system && in.pure_driving && !in.is_paused) {
        rex::input::X_INPUT_STATE st{};
        if (mount_.input_system->GetState(0u, &st) == 0u) {
          const uint16_t btns = static_cast<uint16_t>(st.gamepad.buttons);
          const uint16_t rising = static_cast<uint16_t>(btns & ~prev_buttons_);
          prev_buttons_ = btns;
          if (rising & rex::input::X_INPUT_GAMEPAD_DPAD_RIGHT) {
            api_.radio_press(ctx_, +1);
          } else if (rising & rex::input::X_INPUT_GAMEPAD_DPAD_LEFT) {
            api_.radio_press(ctx_, -1);
          }
        }
      }
    }
  }

  void PushAuthMixLocked(const DrivingAudioInput& in) {
    if (!ctx_ || !api_.sync_auth_mix) return;
    ShiftAudioAuthMixDesc desc{};
    desc.valid = 1u;
    desc.category_count = SHIFT_AUDIO_CATEGORY_COUNT;
    desc.group_count = SHIFT_AUDIO_GROUP_COUNT;
    desc.car_dsp_mode = in.is_rewinding ? 1u : ((in.pre_event && in.in_race) ? 2u : (in.is_cockpit ? 3u : 0u));
    for (uint32_t c = 0u; c < SHIFT_AUDIO_CATEGORY_COUNT; ++c) {
      desc.category_gains[c] = in.auth_category_gains[c];
    }
    for (uint32_t g = 0u; g < SHIFT_AUDIO_GROUP_COUNT; ++g) {
      desc.group_snapshot_ids[g] = in.dyn_snapshots[g];
    }
    api_.sync_auth_mix(ctx_, &desc);
    CheckFh1SpeedZoneCueLocked(in);
    if (REXCVAR_GET(pinyon_shift_audio_audit)) {
      for (int g = 0; g < 10; ++g) {
        if (in.dyn_snapshots[g] != last_audit_snaps_[g]) {
          last_audit_snaps_[g] = in.dyn_snapshots[g];
          diagnostics::RecordEvent("audio.dynamics_snapshot",
                                   {{"group", std::to_string(g)},
                                    {"snapshot_id", std::to_string(in.dyn_snapshots[g])}});
        }
      }
    }
  }

  void CheckFh1SpeedZoneCueLocked(const DrivingAudioInput& in) {
    if (!ctx_ || !api_.play_ui_event) return;
    const int32_t sid = in.dyn_snapshots[4];
    if (sid < 0 || sid >= 64 || sid == last_speedzone_sid_) return;
    const int32_t prev_sid = last_speedzone_sid_;
    last_speedzone_sid_ = sid;
    if (prev_sid >= 0) {
      // FH1 Group 4 tracks SpeedZone / AverageSpeed transitions (AverageSpeedEnter=23, AverageSpeedExit=24).
      if (sid == 23 && prev_sid != 23) {
        api_.play_ui_event(ctx_, "AverageStart", nullptr, 0.9f);
      } else if (sid == 24 && prev_sid == 23) {
        api_.play_ui_event(ctx_, "AverageEnd", nullptr, 0.9f);
      }
    }
  }

  void JoinThreads() {
    if (init_thread_.joinable()) init_thread_.join();
    if (swap_thread_.joinable()) swap_thread_.join();
    if (world_swap_thread_.joinable()) world_swap_thread_.join();
  }

  void DetectPhysicsImpulses(const DrivingAudioInput& in) {
    const float dt = std::clamp(in.dt_sec, 0.001f, 0.1f);
    if (collision_cooldown_s_ > 0.0f) collision_cooldown_s_ = std::max(0.0f, collision_cooldown_s_ - dt);
    if (in.is_paused) {
      have_prev_vel_ = false;
      return;
    }
    int grounded_wheels = 0;
    for (int w = 0; w < 4; ++w) {
      if (in.wheels[w].contact != 0u) ++grounded_wheels;
    }
    if (grounded_wheels == 0) {
      airborne_s_ += dt;
    } else {
      if (airborne_s_ >= 0.25f && api_.trigger_landing && ctx_) {
        const float impact_vy = std::max(2.0f, std::fabs(in.velocity[1]));
        api_.trigger_landing(ctx_, impact_vy, airborne_s_, in.position,
                             in.wheels[0].surface_group <= 3u ? in.wheels[0].surface_group : 0u);
      }
      airborne_s_ = 0.0f;
    }
    if (have_prev_vel_ && collision_cooldown_s_ <= 0.0f && api_.trigger_collision && ctx_) {
      const float dvx = in.velocity[0] - prev_vel_[0];
      const float dvy = in.velocity[1] - prev_vel_[1];
      const float dvz = in.velocity[2] - prev_vel_[2];
      const float dv = std::sqrt(dvx * dvx + dvy * dvy + dvz * dvz);
      const float decel = dv / std::max(dt, 0.004f);
      // Frame-rate-independent impact gate (works identically at 30/60/144 Hz; normal
      // max braking is ~12-18 m/s^2, impacts exceed ~32 m/s^2 with >= 1.2 m/s delta-v).
      if (decel >= 32.0f && dv >= 1.2f && dv < 90.0f) {
        bool near_car = false;
        for (const auto& oc : in.other_cars) {
          const float dx = oc.position[0] - in.position[0];
          const float dy = oc.position[1] - in.position[1];
          const float dz = oc.position[2] - in.position[2];
          if (dx * dx + dy * dy + dz * dz < 25.0f) {
            near_car = true;
            break;
          }
        }
        api_.trigger_collision(ctx_, dv, in.position, near_car ? 1u : 0u, 0u,
                               in.wheels[0].surface_index, nullptr);
        const double pos_d[3] = {double(in.position[0]), double(in.position[1]) + 0.6,
                                 double(in.position[2])};
        const float inv_dv = 1.0f / std::max(dv, 1e-3f);
        const float nrm[3] = {dvx * inv_dv, std::max(0.25f, dvy * inv_dv), dvz * inv_dv};
        pinyon_shift::native_renderer::forzatech_bridge::TriggerCollisionVfx(
            pos_d, nrm, in.velocity, dv, near_car || dv >= 4.5f, dv >= 11.0f);
        collision_cooldown_s_ = 0.14f;
      }
    }
    prev_vel_[0] = in.velocity[0];
    prev_vel_[1] = in.velocity[1];
    prev_vel_[2] = in.velocity[2];
    have_prev_vel_ = true;
  }

  std::mutex mutex_;
  MountConfig mount_{};
  bool installed_ = false;
  AudioApi api_{};
  ShiftAudioContext* ctx_ = nullptr;
  std::thread init_thread_;
  std::thread swap_thread_;
  std::thread world_swap_thread_;
  std::atomic<bool> init_started_{false};
  std::atomic<bool> swap_busy_{false};
  std::atomic<bool> world_swap_busy_{false};
  std::atomic<bool> shutting_down_{false};
  std::string last_car_media_;
  std::string last_world_name_;
  uint32_t last_snap_ = UINT32_MAX;
  int32_t last_race_mode_ = -1;
  int32_t last_homespace_mode_ = -1;
  int32_t last_speedzone_sid_ = -1;
  int32_t last_audit_snaps_[10]{-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  float duck_gain_ = 1.0f;
  float last_applied_duck_ = 1.0f;
  bool have_prev_vel_ = false;
  float prev_vel_[3]{};
  float airborne_s_ = 0.0f;
  float collision_cooldown_s_ = 0.0f;
  uint32_t stable_frames_ = 0u;
  bool owned_once_ = false;
  bool last_rewinding_ = false;
  uint16_t prev_buttons_ = 0u;
  int32_t last_guest_station_ = -2;
  bool mix_synced_ = false;
  int32_t last_mix_[6]{};
  bool last_fdr_ = false;
  bool last_custom_music_ = false;
  uint32_t last_xb1_quality_ = UINT32_MAX;
  std::vector<ShiftAudioOtherCar> other_scratch_;
};

AudioBridgeState& State() {
  static AudioBridgeState s;
  return s;
}

#endif  // PINYON_SHIFT_HAS_FORZATECH_AUDIO

}  // namespace

void Install(const MountConfig& mount) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().Install(mount);
  rex::ui::RegisterDebugOverlaySection("shift_audio", [] { State().DrawDebugOverlaySection(); });
#else
  (void)mount;
#endif
}

void Uninstall() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  rex::ui::UnregisterDebugOverlaySection("shift_audio");
  State().Uninstall();
#endif
}

void UpdateFromGuestScene(const DrivingAudioInput& input) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().UpdateFromGuestScene(input);
#else
  (void)input;
#endif
}

void NotifyNotDriving() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().NotifyNotDriving();
#endif
}

void TriggerUiCue(uint32_t cue) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerUiCue(cue);
#else
  (void)cue;
#endif
}

void PlayUiEvent(const char* play_name, const char* scene, float gain) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().PlayUiEvent(play_name, scene, gain);
#else
  (void)play_name;
  (void)scene;
  (void)gain;
#endif
}

void TriggerVo(const char* trigger_id, bool interrupt, int32_t variant) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerVo(trigger_id, interrupt, variant);
#else
  (void)trigger_id;
  (void)interrupt;
  (void)variant;
#endif
}

void TriggerCollision(float rel_speed_mps, const float pos[3], bool is_car_on_car, bool is_break,
                      int16_t surface_type_index, const char* prop_stem) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerCollision(rel_speed_mps, pos, is_car_on_car, is_break, surface_type_index,
                           prop_stem);
#else
  (void)rel_speed_mps;
  (void)pos;
  (void)is_car_on_car;
  (void)is_break;
  (void)surface_type_index;
  (void)prop_stem;
#endif
}

void TriggerLanding(float impact_speed_mps, float air_time_s, const float pos[3],
                    uint8_t surface_hint) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerLanding(impact_speed_mps, air_time_s, pos, surface_hint);
#else
  (void)impact_speed_mps;
  (void)air_time_s;
  (void)pos;
  (void)surface_hint;
#endif
}

void TriggerFreeroamStinger(uint32_t kind) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerFreeroamStinger(kind);
#else
  (void)kind;
#endif
}

void PushShowcase(const ShowcaseAudioInput& showcase) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().PushShowcase(showcase);
#else
  (void)showcase;
#endif
}

void TriggerFirework(float dist_m, float pan_lr, float gain) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().TriggerFirework(dist_m, pan_lr, gain);
#else
  (void)dist_m;
  (void)pan_lr;
  (void)gain;
#endif
}

bool GetRadioHudSnapshot(RadioHudSnapshot& out) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  return State().GetRadioHudSnapshot(out);
#else
  out = {};
  return false;
#endif
}

void GetAudioDebugUiSnapshot(AudioDebugUiSnapshot& out) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().GetDebugUiSnapshot(out);
#else
  out = {};
#endif
}

void PressRadioFromUi(int dir) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().PressRadioFromUi(dir);
#else
  (void)dir;
#endif
}

bool IsReady() { return g_ready.load(std::memory_order_acquire); }

bool IsActive() { return g_active.load(std::memory_order_acquire); }

uint32_t GetAudioAbiVersion() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  return SHIFT_FORZATECH_AUDIO_ABI_VERSION;
#else
  return 0u;
#endif
}

void SetAudioSessionRecordingEnabled(bool enabled) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  State().SetSessionRecording(enabled);
#else
  (void)enabled;
#endif
}

uint32_t CopyRecentNativePcm(float* out_interleaved_lr, uint32_t max_frames,
                             uint32_t* out_sample_rate) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  return State().CopyRecentPcm(out_interleaved_lr, max_frames, out_sample_rate);
#else
  (void)out_interleaved_lr;
  (void)max_frames;
  if (out_sample_rate) *out_sample_rate = 48000u;
  return 0u;
#endif
}

uint32_t DrainAudioMissingEvents(std::vector<diagnostics::SessionMissingEvent>& out,
                                   uint32_t max_events) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
  return State().DrainMissingEvents(out, max_events);
#else
  (void)out;
  (void)max_events;
  return 0u;
#endif
}

}  // namespace pinyon_shift::native_audio::forzatech_audio_bridge
