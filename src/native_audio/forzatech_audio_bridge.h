#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace pinyon_shift::native_audio::forzatech_audio_bridge {

struct MountConfig {
  std::filesystem::path game_root;
  std::filesystem::path tu_path;
  std::filesystem::path dlc_dir;
  std::filesystem::path cache_dir;
  std::vector<std::filesystem::path> mod_roots;
};

struct WheelInput {
  float slip_ratio = 0.0f;
  float slip_angle = 0.0f;
  float wheel_rpm = 0.0f;
  float load = 0.0f;
  int16_t surface_index = 0;
  uint8_t surface_group = 0;
  uint8_t contact = 0;
};

struct OtherCarInput {
  uint32_t car_id = 0;
  float position[3]{};
  float velocity[3]{};
  float rpm = 1000.0f;
  float speed_mph = 0.0f;
  float throttle = 0.2f;
  float slip = 0.0f;
  uint8_t is_traffic = 0;
  uint8_t archetype = 0;
  uint8_t surface_group = 0;
};

struct DrivingAudioInput {
  bool valid_driving = false;
  bool pure_driving = false;
  bool is_paused = false;
  bool in_race = false;
  bool is_cockpit = false;
  uint32_t track_id = 317;
  float time_of_day_sec = 45000.0f;
  std::string car_media;
  float position[3]{};
  float velocity[3]{};
  float right[3]{1.0f, 0.0f, 0.0f};
  float forward[3]{0.0f, 0.0f, 1.0f};
  double rpm = 850.0;
  double idle_rpm = 850.0;
  double redline_rpm = 7000.0;
  double throttle = 0.0;
  double speed_mps = 0.0;
  int32_t gear = 1;
  bool shifting = false;
  bool has_turbo = false;
  bool has_supercharger = false;
  WheelInput wheels[4]{};
  std::vector<OtherCarInput> other_cars;
};

void Install(const MountConfig& mount);
void Uninstall();

// Called once per rendered frame from forzatech_bridge::ObserveVdSwap / CaptureGuestScene.
void UpdateFromGuestScene(const DrivingAudioInput& input);
void NotifyNotDriving();

bool IsReady();
bool IsActive();

}  // namespace pinyon_shift::native_audio::forzatech_audio_bridge
