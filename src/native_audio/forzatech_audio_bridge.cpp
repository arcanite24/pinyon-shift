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
#include <rex/logging/macros.h>
#include <rex/ui/overlay/debug_overlay.h>
#include <imgui.h>

#if defined(PINYON_SHIFT_HAS_FORZATECH_AUDIO) && PINYON_SHIFT_HAS_FORZATECH_AUDIO
#include <shift/forzatech_audio_api.h>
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
#endif
#endif

REXCVAR_DEFINE_BOOL(
    pinyon_shift_native_audio, false, "Audio",
    "Experimental: replace guest FMOD/XMA2 driving audio with Shift Engine native "
    "shift_forzatech_audio.dll (default false to preserve 100% authentic retail FMOD mix & radio)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(
    pinyon_shift_native_audio_dll, "", "Audio",
    "Optional explicit path to shift_forzatech_audio.dll / libshift_forzatech_audio.so")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace pinyon_shift::native_audio::forzatech_audio_bridge {
namespace {

std::atomic<bool> g_ready{false};
std::atomic<bool> g_active{false};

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
  decltype(&shift_audio_swap_car) swap_car = nullptr;
  decltype(&shift_audio_push_vehicle_frame) push_vehicle_frame = nullptr;
  decltype(&shift_audio_push_other_cars) push_other_cars = nullptr;
  decltype(&shift_audio_set_snapshot_mode) set_snapshot_mode = nullptr;
  decltype(&shift_audio_set_master_gain) set_master_gain = nullptr;
  decltype(&shift_audio_radio_press) radio_press = nullptr;
  decltype(&shift_audio_set_radio_off) set_radio_off = nullptr;
  decltype(&shift_audio_trigger_ui) trigger_ui = nullptr;
  decltype(&shift_audio_render_stereo) render_stereo = nullptr;
  decltype(&shift_audio_get_stats) get_stats = nullptr;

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
    if (const char* env = std::getenv("PINYON_SHIFT_FORZATECH_AUDIO_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
    candidates.emplace_back("libshift_forzatech_audio.so");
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
    swap_car = reinterpret_cast<decltype(swap_car)>(sym("shift_audio_swap_car"));
    push_vehicle_frame =
        reinterpret_cast<decltype(push_vehicle_frame)>(sym("shift_audio_push_vehicle_frame"));
    push_other_cars =
        reinterpret_cast<decltype(push_other_cars)>(sym("shift_audio_push_other_cars"));
    set_snapshot_mode =
        reinterpret_cast<decltype(set_snapshot_mode)>(sym("shift_audio_set_snapshot_mode"));
    set_master_gain =
        reinterpret_cast<decltype(set_master_gain)>(sym("shift_audio_set_master_gain"));
    radio_press = reinterpret_cast<decltype(radio_press)>(sym("shift_audio_radio_press"));
    set_radio_off = reinterpret_cast<decltype(set_radio_off)>(sym("shift_audio_set_radio_off"));
    trigger_ui = reinterpret_cast<decltype(trigger_ui)>(sym("shift_audio_trigger_ui"));
    render_stereo = reinterpret_cast<decltype(render_stereo)>(sym("shift_audio_render_stereo"));
    get_stats = reinterpret_cast<decltype(get_stats)>(sym("shift_audio_get_stats"));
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
    swap_car = nullptr;
    push_vehicle_frame = nullptr;
    push_other_cars = nullptr;
    render_stereo = nullptr;
    get_stats = nullptr;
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
    g_ready.store(false, std::memory_order_release);
    JoinThreads();
    std::lock_guard<std::mutex> lock(mutex_);
    if (ctx_ && api_.destroy) {
      api_.destroy(ctx_);
      ctx_ = nullptr;
    }
    api_.Unload();
    installed_ = false;
  }

  void UpdateFromGuestScene(const DrivingAudioInput& in) {
    if (!REXCVAR_GET(pinyon_shift_native_audio) || shutting_down_.load(std::memory_order_acquire)) {
      SetOwned(false);
      return;
    }
    if (!in.valid_driving) {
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
    vf.in_race = in.in_race ? 1u : 0u;
    vf.is_paused = in.is_paused ? 1u : 0u;
    vf.is_cockpit = in.is_cockpit ? 1u : 0u;
    vf.time_of_day_hours = in.time_of_day_sec / 3600.0f;
    for (int w = 0; w < 4; ++w) {
      vf.wheels[w].slip_ratio = in.wheels[w].slip_ratio;
      vf.wheels[w].slip_angle = in.wheels[w].slip_angle;
      vf.wheels[w].wheel_rpm = in.wheels[w].wheel_rpm;
      vf.wheels[w].load = in.wheels[w].load;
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
        }
        api_.push_other_cars(ctx_, other_scratch_.data(), uint32_t(n));
      }
      if (api_.set_snapshot_mode) {
        const uint32_t snap = in.is_paused ? SHIFT_AUDIO_SNAP_PAUSED
                                           : (in.in_race ? SHIFT_AUDIO_SNAP_RACE
                                                         : SHIFT_AUDIO_SNAP_FREEROAM);
        if (snap != last_snap_) {
          api_.set_snapshot_mode(ctx_, snap);
          last_snap_ = snap;
        }
      }
    }

    const bool want_own =
        in.pure_driving && !in.is_paused &&
        !pinyon_shift::native_renderer::forzatech_bridge::IsNativeFmvActive();
    if (want_own) {
      if (stable_frames_ < 15u) ++stable_frames_;
    } else {
      stable_frames_ = 0u;
    }
    SetOwned(want_own && stable_frames_ >= 15u);
  }

  void NotifyNotDriving() {
    stable_frames_ = 0u;
    SetOwned(false);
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
    if (enabled && ready && ctx_ && api_.get_stats) {
      ShiftAudioStats st{};
      if (api_.get_stats(ctx_, &st) == 0) {
        ImGui::Text("  Car %s  Blocks %llu  Peak %.2f  Avg %.2fms",
                    st.active_car[0] ? st.active_car : "?",
                    static_cast<unsigned long long>(st.blocks_rendered), st.peak, st.avg_block_ms);
        if (st.now_playing[0]) {
          ImGui::Text("  Radio: %s", st.now_playing);
        }
      }
    }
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
      pinyon_shift::guest_native::SetNativeAudioEngineSource(own ? &RenderStereoThunk : nullptr,
                                                             own ? this : nullptr);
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
      g_ready.store(true, std::memory_order_release);
      REXLOG_INFO("ForzaTech native audio ready (world={}, car={})", world, car);
      diagnostics::RecordEvent("audio.forzatech_native_ready",
                               {{"world", world}, {"car", car}});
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

  void JoinThreads() {
    if (init_thread_.joinable()) init_thread_.join();
    if (swap_thread_.joinable()) swap_thread_.join();
  }

  std::mutex mutex_;
  MountConfig mount_{};
  bool installed_ = false;
  AudioApi api_{};
  ShiftAudioContext* ctx_ = nullptr;
  std::thread init_thread_;
  std::thread swap_thread_;
  std::atomic<bool> init_started_{false};
  std::atomic<bool> swap_busy_{false};
  std::atomic<bool> shutting_down_{false};
  std::string last_car_media_;
  uint32_t last_snap_ = UINT32_MAX;
  uint32_t stable_frames_ = 0u;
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

bool IsReady() { return g_ready.load(std::memory_order_acquire); }

bool IsActive() { return g_active.load(std::memory_order_acquire); }

}  // namespace pinyon_shift::native_audio::forzatech_audio_bridge
