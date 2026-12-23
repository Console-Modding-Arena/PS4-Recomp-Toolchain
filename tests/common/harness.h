// SPDX-License-Identifier: MIT
// Shared by the hardware tests: each result is written and flushed as soon as it is known, so a
// crash never hides earlier results. On the PS4 the log goes to /data/ps4-recomp-test/<name>.txt
// (plus a notification at the end); on a host, to stdout with a 0/1 exit code.
#pragma once

#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <string>
#include <string_view>

#include <unistd.h>

#if defined(__ORBIS__)
#include <orbis/libkernel.h>
#endif

namespace harness {

struct Result {
  bool ok;
  std::string detail;
};

inline FILE* g_log = nullptr;
inline int g_pass = 0, g_fail = 0;
inline std::string g_name;

inline std::filesystem::path test_dir() {
#if defined(__ORBIS__)
  return "/data/ps4-recomp-test";
#else
  return std::filesystem::temp_directory_path() / "ps4-recomp-test";
#endif
}

inline void emit(std::string_view line) {
  std::fputs(std::string(line).c_str(), g_log);
  std::fputc('\n', g_log);
  std::fflush(g_log);
  if (g_log != stdout) {
    fsync(fileno(g_log));
    std::puts(std::string(line).c_str());  // also to stdout (klog on the PS4)
  }
}

inline void open(std::string_view name, std::string_view banner) {
  if (g_log && g_log != stdout) std::fclose(g_log);  // the suite runs several tests in turn
  g_log = nullptr;
  g_pass = g_fail = 0;
  g_name = name;
  std::error_code ec;
  std::filesystem::create_directories(test_dir(), ec);
#if defined(__ORBIS__)
  g_log = std::fopen((test_dir() / (g_name + ".txt")).c_str(), "w");
#endif
  if (!g_log) g_log = stdout;
  emit(banner);
}

inline void check(std::string_view name, const std::function<Result()>& fn) {
  Result r;
  try {
    r = fn();
  } catch (const std::exception& e) {
    r = {false, std::format("threw: {}", e.what())};
  } catch (...) {
    r = {false, "threw a non-std exception"};
  }
  (r.ok ? g_pass : g_fail)++;
  emit(std::format("{} {}: {}", r.ok ? "PASS" : "FAIL", name, r.detail));
}

// Reported but not counted: facts about the platform we want to learn, not requirements yet.
inline void info(std::string_view name, const std::string& detail) {
  emit(std::format("INFO {}: {}", name, detail));
}

// Announces a step that may kill the process, so the log shows where it died.
inline void running(std::string_view what) { emit(std::format("RUNNING {}", what)); }

inline void notify(const std::string& msg) {
#if defined(__ORBIS__)
  OrbisNotificationRequest req{};
  req.type = NotificationRequest;
  req.targetId = -1;
  std::snprintf(req.message, sizeof req.message, "%s", msg.c_str());
  sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
#else
  (void)msg;
#endif
}

// Prints the summary and returns 0/1. A standalone test on the PS4 then stays alive so the
// notification shows (close from the PS button); inside the suite (HARNESS_SUITE) the suite does.
inline int finish(std::string_view title) {
  const std::string summary = std::format("{}: {} passed, {} failed", title, g_pass, g_fail);
  emit(std::format("DONE {}", summary));
  notify(std::format("{} (log: {}/{}.txt)", summary, test_dir().string(), g_name));
#if defined(__ORBIS__) && !defined(HARNESS_SUITE)
  for (;;) sleep(1);
#else
  return g_fail == 0 ? 0 : 1;
#endif
}

}  // namespace harness
