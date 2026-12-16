#include "platform/host_platform.h"

#include <cstdio>
#include <cstdlib>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <pthread.h>
#include <unistd.h>
#else
#include <sys/syscall.h>
#include <unistd.h>
#if defined(__ANDROID__)
#include <dlfcn.h>
#include <malloc.h>
#include <sched.h>
#include <sys/resource.h>
#include <mutex>
#endif
#endif

namespace pinyon_shift::platform {

bool ReplaceFileAtomically(const std::filesystem::path& temporary,
                           const std::filesystem::path& destination) {
  std::error_code error;
#if defined(_WIN32)
  if (MoveFileExW(temporary.c_str(), destination.c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    return true;
  }
#else
  // rename(2) replaces the destination atomically on POSIX file systems.
  std::filesystem::rename(temporary, destination, error);
  if (!error) {
    return true;
  }
#endif
  std::filesystem::remove(temporary, error);
  return false;
}

std::optional<std::string> EnvironmentVariable(const char* name) {
#if defined(_WIN32)
  const int name_length = MultiByteToWideChar(CP_UTF8, 0, name, -1, nullptr, 0);
  if (name_length <= 0) {
    return std::nullopt;
  }
  std::wstring wide_name(size_t(name_length), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, name, -1, wide_name.data(), name_length);
  // The size includes the terminator, so a variable set to "" gives 1.
  const DWORD size = GetEnvironmentVariableW(wide_name.c_str(), nullptr, 0);
  if (!size) {
    return std::nullopt;
  }
  std::wstring value(size, L'\0');
  const DWORD length = GetEnvironmentVariableW(wide_name.c_str(), value.data(), size);
  if (length >= size) {
    return std::nullopt;
  }
  value.resize(length);
  const int utf8_length =
      WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr,
                          nullptr);
  std::string result(size_t(utf8_length), '\0');
  WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), result.data(), utf8_length,
                      nullptr, nullptr);
  return result;
#else
  const char* value = std::getenv(name);
  if (!value) {
    return std::nullopt;
  }
  return std::string(value);
#endif
}

bool EnvironmentFlag(const char* name) {
  const auto value = EnvironmentVariable(name);
  return value && *value == "1";
}

std::optional<std::filesystem::path> EnvironmentPath(const char* name) {
  const auto value = EnvironmentVariable(name);
  if (!value || value->empty()) {
    return std::nullopt;
  }
  const std::filesystem::path path(
      std::u8string(reinterpret_cast<const char8_t*>(value->data()), value->size()));
  std::error_code error;
  const auto absolute = std::filesystem::absolute(path, error);
  return (error ? path : absolute).lexically_normal();
}

std::filesystem::path ExecutablePath() {
#if defined(_WIN32)
  std::vector<wchar_t> buffer(MAX_PATH);
  for (;;) {
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!length) {
      return {};
    }
    if (length < buffer.size()) {
      return std::filesystem::path(std::wstring(buffer.data(), length));
    }
    buffer.resize(buffer.size() * 2);
  }
#elif defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string buffer(size, '\0');
  if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
    return {};
  }
  std::error_code error;
  auto path = std::filesystem::canonical(buffer.c_str(), error);
  return error ? std::filesystem::path(buffer.c_str()) : path;
#else
  std::error_code error;
  auto path = std::filesystem::read_symlink("/proc/self/exe", error);
  return error ? std::filesystem::path() : path;
#endif
}

uint64_t ProcessId() {
#if defined(_WIN32)
  return GetCurrentProcessId();
#else
  return uint64_t(getpid());
#endif
}

uint64_t ThreadId() {
#if defined(_WIN32)
  return GetCurrentThreadId();
#elif defined(__APPLE__)
  uint64_t id = 0;
  pthread_threadid_np(nullptr, &id);
  return id;
#else
  return uint64_t(syscall(SYS_gettid));
#endif
}

#if defined(_WIN32)
namespace {
std::wstring Widen(std::string_view text) {
  const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
  std::wstring result(size_t(length), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), result.data(), length);
  return result;
}
}  // namespace
#endif

void ShowFatalError(std::string_view title, std::string_view text) {
#if defined(_WIN32)
  MessageBoxW(nullptr, Widen(text).c_str(), Widen(title).c_str(), MB_OK | MB_ICONERROR);
#else
  std::fprintf(stderr, "%.*s: %.*s\n", int(title.size()), title.data(), int(text.size()),
               text.data());
#endif
}

void ExitImmediately(uint32_t code) {
#if defined(_WIN32)
  ExitProcess(code);
#else
  _exit(int(code));
#endif
}

std::optional<uint32_t> DisplayRefreshRate(void* native_window) {
#if defined(_WIN32)
  const HWND hwnd = static_cast<HWND>(native_window);
  const HMONITOR monitor = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
  MONITORINFOEXW monitor_info{};
  monitor_info.cbSize = sizeof(monitor_info);
  DEVMODEW mode{};
  mode.dmSize = sizeof(mode);
  if (monitor && GetMonitorInfoW(monitor, &monitor_info) &&
      EnumDisplaySettingsW(monitor_info.szDevice, ENUM_CURRENT_SETTINGS, &mode) &&
      mode.dmDisplayFrequency > 1) {
    return uint32_t(mode.dmDisplayFrequency);
  }
  return std::nullopt;
#else
  (void)native_window;
  return std::nullopt;
#endif
}

#if defined(__ANDROID__)
namespace {
struct AdpfApi {
  void* (*get_manager)() = nullptr;
  void* (*create_session)(void* manager, const int32_t* thread_ids, size_t size,
                          int64_t initial_target_ns) = nullptr;
  int (*update_target)(void* session, int64_t target_ns) = nullptr;
  int (*report_actual)(void* session, int64_t actual_ns) = nullptr;
  std::mutex mutex;
  void* manager = nullptr;
  void* session = nullptr;
  int64_t last_target_ns = 0;
  bool loaded = false;
};

AdpfApi& GetAdpf() {
  static AdpfApi api;
  return api;
}
}  // namespace
#endif

void ApplyProcessPerformancePolicy(bool disable_eco_qos) {
#if defined(_WIN32)
  if (disable_eco_qos) {
    // Disable Windows 11 EcoQoS so background GPU recorder/worker threads are
    // not relegated to throttled efficiency states.
    PROCESS_POWER_THROTTLING_STATE throttling{};
    throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    throttling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    throttling.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttling,
                          sizeof(throttling));
  }
  // Ensure 1 ms multimedia timer resolution for frame-pacing waits.
  if (HMODULE winmm = LoadLibraryW(L"winmm.dll")) {
    using TimeBeginPeriodFn = UINT(WINAPI*)(UINT);
    if (auto* begin_period =
            reinterpret_cast<TimeBeginPeriodFn>(GetProcAddress(winmm, "timeBeginPeriod"))) {
      begin_period(1);
    }
  }
#elif defined(__ANDROID__)
  (void)disable_eco_qos;
#ifdef M_DECAY_TIME
  mallopt(M_DECAY_TIME, 1);
#endif
  AdpfApi& adpf = GetAdpf();
  std::lock_guard<std::mutex> lock(adpf.mutex);
  if (!adpf.loaded) {
    adpf.loaded = true;
    void* lib = dlopen("libandroid.so", RTLD_LAZY | RTLD_LOCAL);
    if (lib) {
      adpf.get_manager =
          reinterpret_cast<void* (*)()>(dlsym(lib, "APerformanceHint_getManager"));
      adpf.create_session = reinterpret_cast<void* (*)(void*, const int32_t*, size_t, int64_t)>(
          dlsym(lib, "APerformanceHint_createSession"));
      adpf.update_target = reinterpret_cast<int (*)(void*, int64_t)>(
          dlsym(lib, "APerformanceHint_updateTargetWorkDuration"));
      adpf.report_actual = reinterpret_cast<int (*)(void*, int64_t)>(
          dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
      if (adpf.get_manager) {
        adpf.manager = adpf.get_manager();
      }
    }
  }
#else
  (void)disable_eco_qos;
#endif
}

void PurgeHostAllocator() {
#if defined(__ANDROID__) && defined(M_PURGE_ALL)
  mallopt(M_PURGE_ALL, 0);
#endif
}

void ReportAndroidFrameWorkDurationNs(int64_t work_duration_ns, int64_t target_duration_ns) {
#if defined(__ANDROID__)
  if (work_duration_ns <= 0 || target_duration_ns <= 0) return;
  AdpfApi& adpf = GetAdpf();
  std::lock_guard<std::mutex> lock(adpf.mutex);
  if (!adpf.manager || !adpf.create_session || !adpf.report_actual) return;
  if (!adpf.session) {
    const int32_t tid = static_cast<int32_t>(syscall(SYS_gettid));
    adpf.session = adpf.create_session(adpf.manager, &tid, 1, target_duration_ns);
    adpf.last_target_ns = target_duration_ns;
  }
  if (!adpf.session) return;
  if (adpf.update_target && adpf.last_target_ns != target_duration_ns) {
    adpf.update_target(adpf.session, target_duration_ns);
    adpf.last_target_ns = target_duration_ns;
  }
  adpf.report_actual(adpf.session, work_duration_ns);
#else
  (void)work_duration_ns;
  (void)target_duration_ns;
#endif
}

void ApplyAndroidThreadQoS(bool latency_critical) {
#if defined(__ANDROID__)
  const long cpu_count = sysconf(_SC_NPROCESSORS_CONF);
  if (cpu_count >= 8) {
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    const int first = latency_critical ? 3 : 0;
    const int last = latency_critical ? int(cpu_count) - 1 : int(cpu_count) - 2;
    for (int cpu = first; cpu <= last; ++cpu) {
      CPU_SET(cpu, &cpuset);
    }
    sched_setaffinity(0, sizeof(cpuset), &cpuset);
  }
  setpriority(PRIO_PROCESS, 0, latency_critical ? -4 : 4);
#else
  (void)latency_critical;
#endif
}

}  // namespace pinyon_shift::platform
