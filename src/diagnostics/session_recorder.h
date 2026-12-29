#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "diagnostics/session_event.h"

namespace pinyon_shift::diagnostics {

struct SessionStatusSnapshot {
  bool active = false;
  bool headless = false;
  double elapsed_s = 0.0;
  uint32_t bookmark_count = 0u;
  uint32_t missing_unique = 0u;
  uint32_t hitch_count = 0u;
  uint32_t anomaly_count = 0u;
  std::string session_dir;
};

struct SessionTimelineSample {
  uint64_t frame_seq = 0u;
  std::string world;
  std::string car;
  uint32_t camera_mode = 0u;
  uint32_t game_mode = 0u;
  float tod_hours = 0.0f;
  float fps = 0.0f;
  float frame_ms = 0.0f;
  float gpu_ms = 0.0f;
  double vram_mb = 0.0;
  uint32_t upload_queue = 0u;
  uint32_t car_procedural_fallbacks = 0u;
  std::string renderer;
  bool gameplay_3d = false;
  bool unexpected_xenos_fallback = false;
  std::string fallback_reason;
  double world_pos[3]{};
};

struct SessionBookmarkMeta {
  std::string id;
  uint64_t frame_seq = 0u;
  std::string world;
  std::string car;
  uint32_t camera_mode = 0u;
  uint32_t game_mode = 0u;
  float tod_hours = 0.0f;
  double world_pos[3]{};
  std::vector<std::string> tags;
  std::string note;
  bool deep = false;
  bool audio_only = false;
};

// Pure schema formatters (also unit-tested directly without Vulkan/GPU).
std::string SessionJsonEscape(std::string_view s);
std::string FormatSessionManifestJson(std::string_view game, std::string_view title,
                                      std::string_view started_utc, uint32_t renderer_abi,
                                      uint32_t audio_abi, bool paired_audio);
std::string FormatTimelineRowJson(const SessionTimelineSample& s);
std::string FormatMissingLedgerRowJson(std::string_view domain, const SessionMissingEvent& e);
std::string FormatBookmarkJson(const SessionBookmarkMeta& meta);
bool ShouldEmitSessionAnomaly(int64_t now_ns, int64_t& last_emit_ns,
                              int64_t cooldown_ns = 15'000'000'000ll);

// Runtime lifecycle. Safe to call when session recording is disabled.
void StartPlaytestSession(const std::filesystem::path& explicit_dir = {});
void StopPlaytestSession();
bool IsPlaytestSessionActive();
bool IsPlaytestSessionHeadless();
std::filesystem::path GetPlaytestSessionDir();
SessionStatusSnapshot GetPlaytestSessionStatus();

// Called periodically (~1 Hz or on state/frame updates) from the host render/UI path.
void TickPlaytestSession(const SessionTimelineSample& sample);

// Allocates a new bookmarks/BM_NNN_<ts>/ directory and increments bookmark_count.
std::filesystem::path AllocateBookmarkDir(std::string& out_id, uint64_t frame_seq);

// Writes or updates bookmark.json (used both at snap time and after Quick Tag Popup save).
bool WriteBookmarkMeta(const std::filesystem::path& bm_dir, const SessionBookmarkMeta& meta);

// Writes paired 10 s stereo WAV clips + audio_state.json into target_dir.
void CapturePairedAudioClip(const std::filesystem::path& target_dir, bool native_active,
                            bool xenos_tap_active, uint32_t frames_target = 480000u);

// Records an anomaly JSON (rate-limited <= 1 per 15 s per anomaly kind).
void RecordSessionAnomaly(std::string_view kind, uint64_t frame_seq, std::string_view world,
                          std::string_view reason, float frame_ms = 0.0f,
                          bool include_audio_clip = false);

// Forces an immediate drain of render + audio missing-event ledgers into missing_ledger.jsonl.
void FlushSessionMissingLedgers();

}  // namespace pinyon_shift::diagnostics
