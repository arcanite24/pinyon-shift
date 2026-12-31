// Unit tests & negative controls for Wave 2 Checkpoint 2 (Item #13):
// Qualcomm Hexagon HTP NPU & Adreno Neural Fusion upscaling / frame-gen.

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <rex/ui/presenter.h>
#include <rex/ui/vulkan/ahwb_vk_bridge.h>
#include <rex/ui/vulkan/frame_generator.h>
#include <rex/ui/vulkan/npu_device_probe.h>
#include <rex/ui/vulkan/qnn_htp_backend.h>
#include <rex/ui/vulkan/upscaler.h>

namespace {

int g_failures = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::cerr << "FAIL: " << msg << "\n";
    ++g_failures;
  }
}

void WriteBinary(const std::filesystem::path& p, const std::vector<uint8_t>& bytes) {
  std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
  ofs.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
}

void WriteText(const std::filesystem::path& p, const std::string& text) {
  std::ofstream ofs(p, std::ios::trunc);
  ofs << text;
}

void TestHexagonArchDetection() {
  using namespace rex::ui::vulkan;
  Expect(DetectHexagonArchFromSocModel("SM8550") == HexagonArch::kV73,
         "SM8550 maps to Hexagon V73");
  Expect(DetectHexagonArchFromSocModel("QCS8550") == HexagonArch::kV73,
         "QCS8550 maps to Hexagon V73");
  Expect(DetectHexagonArchFromSocModel("SM8650") == HexagonArch::kV75,
         "SM8650 maps to Hexagon V75");
  Expect(DetectHexagonArchFromSocModel("SM8750") == HexagonArch::kV79,
         "SM8750 (RedMagic Astra 8 Elite) maps to Hexagon V79");
  Expect(DetectHexagonArchFromSocModel("", "Adreno (TM) 830") == HexagonArch::kV79,
         "Adreno 830 GPU string maps to Hexagon V79");
  Expect(DetectHexagonArchFromSocModel("SM8850") == HexagonArch::kV81,
         "SM8850 maps to Hexagon V81");
  Expect(DetectHexagonArchFromSocModel("", "Adreno (TM) 840") == HexagonArch::kV81,
         "Adreno 840 GPU string maps to Hexagon V81");
  Expect(DetectHexagonArchFromSocModel("", "Adreno (TM) 850") == HexagonArch::kV85,
         "Adreno 850 GPU string maps to Hexagon V85");
  Expect(DetectHexagonArchFromSocModel("", "Adreno (TM) 740") == HexagonArch::kV73,
         "Adreno 740 GPU string maps to Hexagon V73");
  Expect(DetectHexagonArchFromSocModel("Exynos2400", "NVIDIA GeForce RTX 4080") ==
             HexagonArch::kUnknown,
         "Non-Qualcomm hardware maps to kUnknown");
  Expect(std::string(HexagonQnnStubLibraryName(HexagonArch::kV79)) == "libQnnHtpV79Stub.so",
         "V79 stub library name matches libQnnHtpV79Stub.so");
  Expect(std::string(HexagonQnnSkelLibraryName(HexagonArch::kV79)) == "libQnnHtpV79Skel.so",
         "V79 skel library name matches libQnnHtpV79Skel.so");
  Expect(std::string(HexagonQnnStubLibraryName(HexagonArch::kV81)) == "libQnnHtpV81Stub.so",
         "V81 stub library name matches libQnnHtpV81Stub.so");
  Expect(std::string(HexagonQnnSkelLibraryName(HexagonArch::kV85)) == "libQnnHtpV85Skel.so",
         "V85 skel library name matches libQnnHtpV85Skel.so");
}

void TestModelPackValidationAndNegativeControls() {
  using namespace rex::ui::vulkan;
  namespace fs = std::filesystem;

  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path tmp_dir =
      fs::temp_directory_path() / ("pinyon_npu_test_" + std::to_string(stamp));
  std::error_code ec;
  fs::create_directories(tmp_dir, ec);

  // 1. Valid QNN context binary + companion manifest (QuickSRNet-Small SR pack).
  const fs::path valid_qnn = tmp_dir / "quicksrnet_small_int8.qnn.bin";
  std::vector<uint8_t> qnn_bytes(128, 0xA5);
  std::memcpy(qnn_bytes.data(), "QNNB", 4);
  WriteBinary(valid_qnn, qnn_bytes);
  WriteText(tmp_dir / "quicksrnet_small_int8.qnn.bin.json",
            R"({"role":"sr","scale_factor":2,"input_width":960,"input_height":540,"input_channels":3,"output_channels":3})");

  const NpuModelPack ok_qnn = ValidateModelPackFile(valid_qnn, 960, 540, 3);
  Expect(ok_qnn.valid && ok_qnn.role == "sr" && ok_qnn.format == "qnn_bin" &&
             ok_qnn.scale_factor == 2,
         "Valid QNN SR model pack with matching tensor dims passes validation");

  // 2. Valid TFLite FlatBuffer ("TFL3" at offset 4..7) FG pack.
  const fs::path valid_tflite = tmp_dir / "rife_lite_fg_int8.tflite";
  std::vector<uint8_t> tflite_bytes(128, 0x11);
  std::memcpy(tflite_bytes.data() + 4, "TFL3", 4);
  WriteBinary(valid_tflite, tflite_bytes);
  const NpuModelPack ok_tfl = ValidateModelPackFile(valid_tflite);
  Expect(ok_tfl.valid && ok_tfl.role == "fg" && ok_tfl.format == "tflite",
         "Valid TFLite FG model pack passes validation");

  // 3. Negative control: corrupt .qnn.bin header rejected loudly.
  const fs::path corrupt_qnn = tmp_dir / "corrupt_sr.qnn.bin";
  std::vector<uint8_t> bad_bytes(128, 0xDE);
  WriteBinary(corrupt_qnn, bad_bytes);
  const NpuModelPack bad_qnn = ValidateModelPackFile(corrupt_qnn);
  Expect(!bad_qnn.valid && !bad_qnn.error.empty(),
         "Negative control: corrupt .qnn.bin header rejected loudly");

  // 4. Negative control: truncated .tflite rejected loudly.
  const fs::path trunc_tfl = tmp_dir / "truncated_sr.tflite";
  WriteBinary(trunc_tfl, {0, 0, 0, 0, 'T', 'F', 'L', '3'});
  const NpuModelPack bad_tfl = ValidateModelPackFile(trunc_tfl);
  Expect(!bad_tfl.valid && !bad_tfl.error.empty(),
         "Negative control: truncated .tflite rejected loudly");

  // 5. Negative control: mismatched tensor dimensions rejected loudly.
  const NpuModelPack mismatch = ValidateModelPackFile(valid_qnn, 1280, 720, 3);
  Expect(!mismatch.valid && mismatch.error.find("mismatch") != std::string::npos,
         "Negative control: mismatched tensor dims rejected loudly with mismatch error");

  // 6. Discovery filters role cleanly and excludes corrupt packs.
  const auto sr_packs = DiscoverNpuModelPacks(tmp_dir, "sr");
  const auto fg_packs = DiscoverNpuModelPacks(tmp_dir, "fg");
  Expect(sr_packs.size() == 1u && sr_packs[0].name == "quicksrnet_small_int8.qnn.bin",
         "DiscoverNpuModelPacks('sr') returns only valid SR pack");
  Expect(fg_packs.size() == 1u && fg_packs[0].name == "rife_lite_fg_int8.tflite",
         "DiscoverNpuModelPacks('fg') returns only valid FG pack");

  // 7. QnnHtpBackend rejects corrupt binary loudly without crashing.
  NpuCapabilities fake_caps{};
  fake_caps.arch = HexagonArch::kV79;
  QnnHtpBackend backend;
  std::string err;
  Expect(!backend.Initialize(fake_caps, corrupt_qnn, 0, 0, 0, &err) && !err.empty(),
         "QnnHtpBackend rejects corrupt model pack with explicit error");
  Expect(!backend.IsReady() && !backend.HasExecutableGraph(),
         "QnnHtpBackend stays unready with no executable graph after failed init");

  // 8. Negative control (#147): even if stub/fake libQnnHtp.so + stub + libanf.so
  // and a valid QNNB model pack exist on disk without a materialized executable
  // graph, ProbeNpuCapabilities detects the files while backend/providers keep
  // available == false and route cleanly to sgsr2 / mvfg (never bilinear/off).
  const fs::path fake_rt = tmp_dir / "fake_runtime";
  fs::create_directories(fake_rt, ec);
  WriteBinary(fake_rt / "libQnnHtp.so", {0x7F, 'E', 'L', 'F', 2, 1, 1, 0});
  WriteBinary(fake_rt / "libQnnHtpV79Stub.so", {0x7F, 'E', 'L', 'F', 2, 1, 1, 0});
  WriteBinary(fake_rt / "libanf.so", {0x7F, 'E', 'L', 'F', 2, 1, 1, 0});
  const NpuCapabilities probed_fake = ProbeNpuCapabilities(nullptr, fake_rt);
  Expect(probed_fake.has_qnn_htp && probed_fake.has_anf,
         "ProbeNpuCapabilities locates stub libQnnHtp.so + libanf.so in search root");
  QnnHtpBackend fake_rt_backend;
  std::string fake_err;
  Expect(!fake_rt_backend.Initialize(probed_fake, valid_qnn, 960, 540, 3, &fake_err) &&
             !fake_rt_backend.HasExecutableGraph() && !fake_err.empty(),
         "Negative control: stub runtime without materialized graph keeps backend unready");
  Expect(ResolveUpscalerFallbackId("qnn_sr", fake_rt_backend.HasExecutableGraph()) == "sgsr2",
         "Negative control: unmaterialized qnn_sr routes to sgsr2");
  Expect(ResolveFrameGenFallbackId("qnn_fg", fake_rt_backend.HasExecutableGraph()) == "mvfg",
         "Negative control: unmaterialized qnn_fg routes to mvfg");

  fs::remove_all(tmp_dir, ec);
}

void TestGracefulFallbackAndProviders() {
  using namespace rex::ui::vulkan;
  using Effect = rex::ui::Presenter::GuestOutputPaintConfig::Effect;

  // Fallback contract: qnn_sr / anf_sr -> sgsr2; qnn_fg / anf_fg -> mvfg.
  Expect(ResolveUpscalerFallbackId("qnn_sr", false) == "sgsr2",
         "Unavailable qnn_sr falls back to sgsr2");
  Expect(ResolveUpscalerFallbackId("anf_sr", false) == "sgsr2",
         "Unavailable anf_sr falls back to sgsr2");
  Expect(ResolveUpscalerFallbackId("qnn_sr", true) == "qnn_sr",
         "Available qnn_sr stays qnn_sr");
  Expect(ResolveFrameGenFallbackId("qnn_fg", false) == "mvfg",
         "Unavailable qnn_fg falls back to mvfg");
  Expect(ResolveFrameGenFallbackId("anf_fg", false) == "mvfg",
         "Unavailable anf_fg falls back to mvfg");

  // Temporal effect recognition in GuestOutputPaintConfig.
  Expect(rex::ui::Presenter::GuestOutputPaintConfig::IsTemporalEffect(Effect::kQnnSr),
         "GuestOutputPaintConfig::IsTemporalEffect recognizes kQnnSr");
  Expect(rex::ui::Presenter::GuestOutputPaintConfig::IsTemporalEffect(Effect::kAnfSr),
         "GuestOutputPaintConfig::IsTemporalEffect recognizes kAnfSr");

  // Probing providers without Qualcomm runtime/model pack reports unavailable
  // with non-empty reason and never crashes.
  auto qnn_sr = CreateVulkanQnnUpscaler(nullptr);
  Expect(qnn_sr && qnn_sr->info().id == "qnn_sr" && !qnn_sr->info().available &&
             !qnn_sr->info().unavailable_reason.empty(),
         "VulkanQnnUpscaler reports unavailable with non-empty reason when absent");

  auto anf_sr = CreateVulkanAnfUpscaler(nullptr);
  Expect(anf_sr && anf_sr->info().id == "anf_sr" && !anf_sr->info().available &&
             !anf_sr->info().unavailable_reason.empty(),
         "VulkanAnfUpscaler reports unavailable with non-empty reason when absent");

  auto qnn_fg = CreateVulkanQnnFrameGenerator(nullptr);
  Expect(qnn_fg && qnn_fg->info().id == "qnn_fg" && !qnn_fg->info().available &&
             !qnn_fg->info().unavailable_reason.empty(),
         "VulkanQnnFrameGenerator reports unavailable with non-empty reason when absent");

  auto anf_fg = CreateVulkanAnfFrameGenerator(nullptr);
  Expect(anf_fg && anf_fg->info().id == "anf_fg" && !anf_fg->info().available &&
             !anf_fg->info().unavailable_reason.empty(),
         "VulkanAnfFrameGenerator reports unavailable with non-empty reason when absent");

  // AhwbVkBridge portable staging ring fallback & telemetry.
  AhwbVkBridge bridge;
  Expect(bridge.Initialize(nullptr, 4096u), "AhwbVkBridge initializes staging ring on desktop");
  const auto telem = bridge.GetTelemetry();
  Expect(telem.active_mode == AhwbBridgeMode::kHostStaging && telem.staging_fallbacks == 1u &&
             telem.slot_count == AhwbVkBridge::kRingSlots && telem.slot_bytes == 4096u,
         "AhwbVkBridge reports explicit kHostStaging telemetry on non-AHWB device");
  auto& slot0 = bridge.AcquireNextSlot();
  auto& slot1 = bridge.AcquireNextSlot();
  Expect(slot0.mapped_ptr != nullptr && slot1.mapped_ptr != nullptr &&
             slot0.mapped_ptr != slot1.mapped_ptr,
         "AhwbVkBridge cycles distinct ring buffer slots");
  bridge.Release();
  Expect(!bridge.IsInitialized(), "AhwbVkBridge Release cleans up cleanly");
}

}  // namespace

int main() {
  TestHexagonArchDetection();
  TestModelPackValidationAndNegativeControls();
  TestGracefulFallbackAndProviders();

  if (g_failures != 0) {
    std::cerr << g_failures << " NPU backend check(s) failed\n";
    return 1;
  }
  std::cout << "All Qualcomm NPU / ANF backend tests passed.\n";
  return 0;
}
