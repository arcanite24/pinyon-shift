#pragma once

#include <functional>
#include <string>

namespace rex::ui {
class Presenter;
}

namespace pinyon_shift::ui {

using BugReportToastFn = std::function<void(std::string heading, std::string title, std::string detail)>;

// Captures a same-frame lockstep pair of Xenos + Native ForzaTech PNGs (plus a
// side-by-side comparison PNG and metadata.json) under <state_root>/bug_reports/.
// Runs asynchronously on a worker thread; ignores overlapping requests.
void SaveBugReportPair(rex::ui::Presenter* presenter, BugReportToastFn post_toast = {});

// Waits for any in-flight dual-capture worker to finish before presenter teardown.
void WaitForBugReportCapture();

}  // namespace pinyon_shift::ui
