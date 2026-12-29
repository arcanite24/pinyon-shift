#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include <rex/kernel/xam/ui_provider.h>
#include <rex/rex_app.h>
#include <rex/ui/window_listener.h>

#include "achievements/fh1_achievements.h"
#include "save_sync.h"

namespace pinyon_shift::config {
class HostConfig;
}
namespace pinyon_shift {
class SaveBackups;
}
namespace pinyon_shift::hostui {
class HostUi;
class MenuScreen;
}
namespace pinyon_shift::ui {
class AchievementIcons;
class AchievementUiState;
class FrameInspector;
}
namespace rex::ui::vulkan {
class VulkanDevice;
}

class PinyonShiftApp final : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;
  ~PinyonShiftApp() override;

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& context);

 protected:
  void OnConfigurePaths(rex::PathConfig& paths) override;
  std::optional<rex::PathConfig> OnFinalizePaths(
      const rex::PathConfig& defaults,
      std::function<void(rex::PathConfig)> resume) override;
  void OnPostInitLogging() override;
  void OnConfigureFonts(ImFontAtlas* atlas) override;
  void OnConfigureStyle(ImGuiStyle& imgui_style, rex::ui::Style& ui_style) override;
  void OnPreSetup(rex::RuntimeConfig& config) override;
  // A failed graphics start explains itself and exits 1308 rather than
  // returning 1, which the launcher reported as a crash (#402, #404).
  bool SetupPresentation() override;
  void OnPostLoadXexImage() override;
  void OnPostSetup() override;
  void OnPreLaunchModule() override;
  void OnPostLaunchModule(rex::system::XThread* thread) override;
  bool ShouldStartModuleThread() override;
  void OnGuestThreadExit(rex::system::XThread* thread) override;
  bool OnWindowCloseRequested() override;
  // RETURN TO LAUNCHER: flushes saves/shutdown and returns to the launcher.
  void ReturnToLauncherFromMenu();
  // QUIT GAME / EXIT APP and the quit key: closes cleanly.
  void QuitFromMenu();
  void OnShutdown() override;
  // Achievements use the host UI: F7 toggles its list, unlocks show its
  // toast, so the ImGui overlay and toast are not created.
  std::unique_ptr<rex::ui::ImGuiDialog> CreateAchievementsOverlay() override;
  std::unique_ptr<rex::ui::AchievementNotificationDialog> CreateAchievementNotificationDialog()
      override {
    return nullptr;
  }

 private:
  void RecordShutdownOnce();
  void ToggleGameMenu();
  // Opens the settings screen unless it is open; UI thread.
  void OpenSettingsMenu();
  // The achievements screen (AC-2) and its notifications (AC-3); UI thread.
  std::unique_ptr<pinyon_shift::hostui::MenuScreen> CreateAchievementsMenu();
  bool EnsureAchievementUi();
  void ShowUnlock(const rex::system::AchievementInfo& achievement);
  void ShowProgress(pinyon_shift::achievements::ProgressSource source, uint32_t previous,
                    uint32_t current);
  // Creates the host UI and installs its XAM dialogs once presentation is
  // ready; UI thread.
  bool EnsureHostUi();
#if !defined(__ANDROID__)
  void ToggleFrameInspector();
  std::unique_ptr<pinyon_shift::ui::FrameInspector> frame_inspector_;
#endif
  // NP-4.4 Hor+: the title's aspect for the window's (pinyon_shift_hor_plus).
  void UpdateHorPlus();
  // Under Hor+, present frames without the gameplay view 16:9 letterboxed.
  void ApplyMapView(bool open);
  bool map_view_open_ = false;
  // LS-1.5: on the launch that created the config, raise LOW-SPEC 60 to
  // PERFORMANCE 120 on a capable machine.
  void ApplyFirstRunHardwareDefaults(const rex::ui::vulkan::VulkanDevice& device);
  bool config_created_ = false;

  // Recomputes Hor+ when the window changes size.
  class ResizeListener final : public rex::ui::WindowListener {
   public:
    explicit ResizeListener(PinyonShiftApp& app) : app_(app) {}
    void OnResize(rex::ui::UISetupEvent&) override { app_.UpdateHorPlus(); }

   private:
    PinyonShiftApp& app_;
  };
  ResizeListener resize_listener_{*this};
  bool resize_listener_added_ = false;

  std::atomic_bool shutdown_recorded_{false};
  // Created on first use: the presenter and input system it needs exist only
  // after runtime setup.
  std::unique_ptr<pinyon_shift::hostui::HostUi> host_ui_;
  std::unique_ptr<rex::ui::ImGuiDialog> session_overlay_;
  std::unique_ptr<rex::ui::ImGuiDialog> cpu_profiler_overlay_;
  // The XAM message box and keyboard drawn by host_ui_ (NP-5.2).
  std::unique_ptr<rex::kernel::xam::XamUiProvider> xam_dialogs_;
  // The achievements screen's icons (with grey copies and the packages'
  // own) and remembered state; created with the host UI.
  std::unique_ptr<pinyon_shift::ui::AchievementIcons> achievement_icons_;
  std::unique_ptr<pinyon_shift::ui::AchievementUiState> achievement_ui_state_;
  uint64_t achievement_listener_ = 0;
  std::unique_ptr<pinyon_shift::SaveBackups> save_backups_;
  // Save sync through a folder a sync app shares (docs/SAVE_SYNC.md); null
  // when no folder is set.
  std::unique_ptr<pinyon_shift::SaveSync> save_sync_;
  pinyon_shift::SaveSync::StartupResult sync_startup_;
  // A plain notification from any thread, shown by the host UI.
  void PostToast(std::string heading, std::string title, std::string detail);
  // Publishes the player's own save as the title left it (at exit).
  void ExportSaveSync();
  // enabled_mods as the settings file had it at start (NP-7).
  std::string enabled_mods_;
  // The settings file the in-game settings screen edits.
  std::unique_ptr<pinyon_shift::config::HostConfig> host_config_;
  // Worker awaiting Vulkan AOT pipeline precompilation before exiting.
  std::thread aot_precompile_thread_;
};
