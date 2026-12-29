#pragma once

#include <functional>
#include <string>
#include <vector>

namespace rex::ui {
class Presenter;
}

namespace pinyon_shift::ui {

using BugReportToastFn = std::function<void(std::string heading, std::string title, std::string detail)>;

// Captures a same-frame lockstep pair of Xenos + Native ForzaTech PNGs (plus a
// side-by-side comparison PNG and metadata.json) under <state_root>/bug_reports/.
// When a playtest session is active, SaveSessionBookmark writes the full triage
// packet under <session_dir>/bookmarks/BM_NNN_<ts>/ and queues the Quick Tag Popup
// (unless headless). Runs asynchronously on a worker thread.
void SaveBugReportPair(rex::ui::Presenter* presenter, BugReportToastFn post_toast = {});
void SaveSessionBookmark(rex::ui::Presenter* presenter, bool deep, bool audio_only,
                         BugReportToastFn post_toast = {});

// Waits for any in-flight dual-capture worker to finish before presenter teardown.
void WaitForBugReportCapture();

// Quick Tag Popup state shared with SessionOverlay (opened strictly AFTER snap finishes).
struct PendingQuickTagInfo {
  bool open = false;
  std::string bookmark_id;
  std::string bookmark_dir;
  bool deep = false;
  bool audio_only = false;
};
PendingQuickTagInfo GetPendingQuickTagInfo();
void CommitPendingQuickTag(const std::vector<std::string>& tags, const std::string& note);
void DismissPendingQuickTag();

}  // namespace pinyon_shift::ui