// Opt-in passive hook & guest-memory decoder bridge for Wave P2-2 Anark UI4
// command-stream capture. Disabled by default (pinyon_shift_ui4_passive_capture=false)
// so FH1 runtime behavior is 100% unchanged until explicitly enabled.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>

#include "native_renderer/ui4_bridge/ui4_command_recorder.h"
#include "native_renderer/ui4_bridge/ui4_texture_registry.h"

namespace pinyon_shift::native_renderer::ui4_bridge {

// Clean-room big-endian guest struct decoders matching Wave P2-0 verified TU4 layouts.
struct DecodedGuestLight9 {
  uint32_t light_type = 0;  // 1=POINT, 2=SPOT, 3=DIRECTIONAL
  float diffuse[4]{};
  float specular[4]{};
  float ambient[4]{};
  float pos[3]{};
  float dir[3]{};
  float falloff = 1.0f;
  float atten[3]{1.0f, 0.0f, 0.0f};
  float theta = 0.0f;
  float phi = 0.0f;
};

// Decodes a 64-byte big-endian row-major float4x4 matrix.
bool DecodeBigEndianMat44(const uint8_t* guest_bytes, size_t available_bytes,
                          float out_mat[16]) noexcept;

// Decodes a 104-byte big-endian D3DLIGHT9 struct.
bool DecodeBigEndianLight9(const uint8_t* guest_bytes, size_t available_bytes,
                           DecodedGuestLight9& out) noexcept;

// Decodes a 184-byte big-endian TextRenderInfo struct (including the unpacked
// 59-byte FBF drop-shadow / outline / bevel effect block at +136..+179 and
// optional external UTF-8/UTF-16 string buffers when SSO capacity is exceeded).
bool DecodeBigEndianTextRenderInfo(const uint8_t* guest_bytes, size_t available_bytes,
                                   const char* resolved_font_name,
                                   const uint16_t* resolved_utf16be_text,
                                   size_t utf16_code_units,
                                   RecordedTextDraw& out) noexcept;

// Clean-room metadata decoded from a guest CTextureResource object (+40/+41 state,
// +76 kind, +84 path std::string, +120/+124 dimensions, +144 flags, +168 CTexture*).
struct DecodedGuestTextureResource {
  bool ready = false;
  uint32_t resource_mode = 0;  // 1=file(.xds/.xpr), 2=memory, 3=render_target
  uint16_t width = 0;
  uint16_t height = 0;
  bool is_srgb = false;
  uint32_t ctexture_ptr = 0;
  std::string path;
};

bool DecodeBigEndianTextureResource(const uint8_t* guest_bytes, size_t available_bytes,
                                    const char* resolved_heap_path,
                                    DecodedGuestTextureResource& out) noexcept;

class Ui4PassiveBridge {
 public:
  static Ui4PassiveBridge& Instance();

  bool IsCaptureEnabled() const noexcept;
  bool IsNativeElideEnabled() const noexcept;
  std::filesystem::path DumpDirectory() const;

  void SetUserDataRoot(const std::filesystem::path& root) {
    std::lock_guard<std::mutex> lock(path_mutex_);
    user_data_root_ = root;
  }
  std::filesystem::path UserDataRoot() const {
    std::lock_guard<std::mutex> lock(path_mutex_);
    return user_data_root_;
  }

  void SetNativeExecutorReady(bool ready) noexcept {
    native_executor_ready_.store(ready, std::memory_order_release);
  }
  // Test-only override: -1 = use cvar, 0 = force false, 1 = force true.
  void SetNativeElideOverrideForTests(int mode) noexcept {
    elide_override_for_tests_.store(mode, std::memory_order_release);
  }

  // Called by elidable Xenos UI4 draw hooks after recording into Ui4CommandRecorder.
  // Returns true iff the guest Xenos D3D9 draw should be skipped (Wave P2-4).
  bool ShouldElideXenosUi4Draw() noexcept;
  uint64_t xenos_ui4_draws_elided() const noexcept {
    return xenos_ui4_draws_elided_.load(std::memory_order_relaxed);
  }
  uint64_t xenos_ui4_draws_submitted() const noexcept {
    return xenos_ui4_draws_submitted_.load(std::memory_order_relaxed);
  }
  void ResetElideCounters() noexcept {
    xenos_ui4_draws_elided_.store(0u, std::memory_order_relaxed);
    xenos_ui4_draws_submitted_.store(0u, std::memory_order_relaxed);
  }

  Ui4TextureRegistry& textures() noexcept { return textures_; }
  Ui4CommandRecorder& recorder() noexcept { return recorder_; }

  // Called once per frame boundary when passive capture is enabled; writes
  // frame_XXXX/xenos_ui4_stream.json + ui4_stream.bin and appends ui4_frames.jsonl.
  bool FlushFrameDump(uint32_t frame_index, uint8_t projection_mode = 0);

 private:
  Ui4PassiveBridge();
  Ui4TextureRegistry textures_;
  Ui4CommandRecorder recorder_;
  std::atomic<bool> native_executor_ready_{false};
  std::atomic<int> elide_override_for_tests_{-1};
  std::atomic<uint64_t> xenos_ui4_draws_elided_{0u};
  std::atomic<uint64_t> xenos_ui4_draws_submitted_{0u};
  mutable std::mutex path_mutex_;
  std::filesystem::path user_data_root_;
};

}  // namespace pinyon_shift::native_renderer::ui4_bridge
