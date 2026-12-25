// SPDX-License-Identifier: MIT
// C++23 go/no-go for the PS4: exercises the standard-library features the ReXGlue runtime relies
// on, plus the PS4-specific fixes in toolchain/ (locale, filesystem copy, signal numbers).
//
// Each result is written and flushed as soon as it is known, so a crash (or the known crash on
// closing the app) never hides earlier results. Signals run last because a wrong signal number can
// kill the process.
//
// Output: /data/ps4-recomp-test/cxx23.txt on the PS4 (plus a notification), stdout on a host.
// Exit code on a host: 0 when every required check passes, 1 otherwise.

#include <algorithm>
#include <atomic>
#include <bit>
#include <charconv>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <locale>
#include <mutex>
#include <random>
#include <print>
#include <ranges>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <unistd.h>
#include <unwind.h>

#include "../common/harness.h"

namespace fs = std::filesystem;

namespace {

using harness::check;
using harness::info;
using harness::Result;

std::expected<int, std::string> parse_positive(std::string_view s) {
  int v = 0;
  auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (ec != std::errc{} || p != s.data() + s.size()) return std::unexpected("not a number");
  if (v <= 0) return std::unexpected("not positive");
  return v;
}

[[noreturn]] void throw_deep(int depth) {
  if (depth == 0) throw std::runtime_error("from depth 0");
  throw_deep(depth - 1);
}

// ---- unwinding, step by step: a throw crashed the PS4 once, and these say which step fails ----
#if defined(__ORBIS__)
// The SDK's libunwind finds unwind info through these, from the SDK's linker script.
extern "C" const unsigned char __eh_frame_hdr_start[], __eh_frame_hdr_end[];
struct EhBases {
  void *tbase, *dbase, *func;
};
extern "C" const void* _Unwind_Find_FDE(const void* pc, EhBases* bases);
#endif

_Unwind_Reason_Code count_frame(_Unwind_Context*, void* n) {
  ++*static_cast<int*>(n);
  return _URC_NO_REASON;
}
[[gnu::noinline]] int walk_stack(int depth) {
  if (depth > 0) {
    const int r = walk_stack(depth - 1);
    asm volatile("" ::: "memory");  // work after the call: not a tail call, so the frame stays
    return r;
  }
  int frames = 0;
  _Unwind_Backtrace(count_frame, &frames);
  return frames;
}

thread_local int t_value = 0;

volatile std::sig_atomic_t g_sig_seen = 0;
volatile std::sig_atomic_t g_sig_info_signo = 0;
void on_signal(int sig, siginfo_t* info, void*) {
  g_sig_seen = sig;
  g_sig_info_signo = info ? info->si_signo : -1;
}

}  // namespace

int main() {
  harness::open("cxx23", std::format("ps4-recomp cxx23 test, __cplusplus={}, libc++ {}", __cplusplus, _LIBCPP_VERSION));

  check("expected", [] {
    auto good = parse_positive("42");
    auto bad = parse_positive("-3");
    auto junk = parse_positive("4x");
    bool ok = good && *good == 42 && !bad && bad.error() == "not positive" && !junk;
    auto doubled = good.transform([](int v) { return v * 2; });  // C++23 monadic op
    ok = ok && doubled && *doubled == 84;
    return Result{ok, ok ? "value, error and transform behave" : "unexpected result"};
  });

  check("format+print", [] {
    std::string s = std::format("{:>6}|{:08.3f}|{:#x}|{}", "ab", 3.14159, 255, std::vector{1, 2, 3});
    const std::string want = "    ab|0003.142|0xff|[1, 2, 3]";
    char buf[64] = {};
    FILE* mem = fmemopen(buf, sizeof buf - 1, "w");
    if (!mem) return Result{false, "fmemopen failed"};
    std::print(mem, "{}-{}", "print", 23);
    std::fclose(mem);
    bool ok = s == want && std::string_view(buf) == "print-23";
    return Result{ok, ok ? s : std::format("got '{}' and '{}'", s, buf)};
  });

  check("ranges", [] {
    auto v = std::views::iota(1, 11) | std::views::filter([](int x) { return x % 2 == 0; }) |
             std::views::transform([](int x) { return x * x; }) | std::ranges::to<std::vector>();
    const std::vector<int> want{4, 16, 36, 64, 100};
    int dot = 0;
    for (auto [x, y] : std::views::zip(v, want)) dot += x * y;
    bool ok = v == want && dot == 16 + 256 + 1296 + 4096 + 10000;
    return Result{ok, ok ? "filter/transform/zip/to" : "wrong output"};
  });

  check("bit (byteswap for big-endian guest memory)", [] {
    bool ok = std::byteswap(std::uint32_t{0x11223344}) == 0x44332211u &&
              std::byteswap(std::uint16_t{0xBEEF}) == 0xEFBE &&
              std::byteswap(std::uint64_t{0x0102030405060708ull}) == 0x0807060504030201ull &&
              std::bit_cast<std::uint32_t>(1.0f) == 0x3F800000u && std::popcount(0xF0F0u) == 8;
    return Result{ok, ok ? "byteswap/bit_cast/popcount" : "wrong value"};
  });

  check("threads", [] {
    constexpr int kThreads = 8, kIters = 10000;
    std::atomic<int> counter{0};
    int guarded = 0;
    std::mutex m;
    {
      std::vector<std::jthread> pool;
      for (int i = 0; i < kThreads; ++i)
        pool.emplace_back([&] {
          for (int j = 0; j < kIters; ++j) {
            counter.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard lk(m);
            ++guarded;
          }
        });
    }  // jthreads join here
    // stop_token + condition_variable_any: a worker that waits until asked to stop.
    std::condition_variable_any cv;
    std::mutex cm;
    bool stopped_cleanly = false;
    {
      std::jthread waiter([&](std::stop_token st) {
        std::unique_lock lk(cm);
        cv.wait(lk, st, [] { return false; });
        stopped_cleanly = st.stop_requested();
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      waiter.request_stop();
    }
    bool ok = counter == kThreads * kIters && guarded == kThreads * kIters && stopped_cleanly;
    return Result{ok, std::format("atomic={} mutex={} stop_token={}", counter.load(), guarded, stopped_cleanly)};
  });

  check("thread_local", [] {
    t_value = 1;
    int other = -1;
    std::jthread([&] {
      t_value = 2;
      other = t_value;
    }).join();
    bool ok = t_value == 1 && other == 2;
    return Result{ok, std::format("main={} other={}", t_value, other)};
  });

#if defined(__ORBIS__)
  {
    const unsigned char* h = __eh_frame_hdr_start;
    const long size = __eh_frame_hdr_end - __eh_frame_hdr_start;
    uint32_t fdes = 0;
    if (size >= 12) std::memcpy(&fdes, h + 8, 4);  // fde_count, when fde_count_enc is udata4 (0x03)
    info("unwind table", std::format("eh_frame_hdr {} bytes: version {} enc {:#04x} {:#04x} {:#04x}, {} entries",
                                     size, size > 0 ? h[0] : -1, size > 1 ? h[1] : 0, size > 2 ? h[2] : 0,
                                     size > 3 ? h[3] : 0, fdes));
  }
  harness::running("unwind: look up one function's entry (a crash here: the table is unreadable)");
  check("unwind: find this function's entry", [] {
    EhBases bases{};
    const void* fde = _Unwind_Find_FDE(reinterpret_cast<const void*>(&walk_stack), &bases);
    return Result{fde != nullptr, std::format("entry {} for walk_stack, function start {}",
                                              fde ? "found" : "NOT found", bases.func)};
  });
#endif
  harness::running("unwind: walk the stack without throwing");
  check("unwind: walk the stack", [] {
    const int frames = walk_stack(8);
    return Result{frames >= 10, std::format("{} frames (8 nested calls under main)", frames)};
  });
  harness::running("exceptions: throw and catch in one frame");
  check("exceptions: one frame", [] {
    std::string what;
    try {
      throw std::runtime_error("here");
    } catch (const std::runtime_error& e) {
      what = e.what();
    }
    return Result{what == "here", what == "here" ? "thrown and caught" : "wrong what(): " + what};
  });
  harness::running("exceptions: 16 frames deep");
  check("exceptions", [] {
    std::string what;
    try {
      throw_deep(16);
    } catch (const std::runtime_error& e) {
      what = e.what();
    }
    bool ok = what == "from depth 0";
    return Result{ok, ok ? "thrown 16 frames deep and caught" : "wrong what(): " + what};
  });

  check("locale number parsing (strtod_l path)", [] {
    std::istringstream in("2.5 1e3 -0.125");
    in.imbue(std::locale::classic());
    double a = 0, b = 0, c = 0;
    in >> a >> b >> c;
    double d = 0;
    const char* s = "6.25";
    auto [p, ec] = std::from_chars(s, s + 4, d);
    bool ok = !in.fail() && a == 2.5 && b == 1000.0 && c == -0.125 && ec == std::errc{} && d == 6.25;
    return Result{ok, std::format("{} {} {} {}", a, b, c, d)};
  });

  const fs::path dir = harness::test_dir();
  std::error_code ec;
  check("filesystem (copy_file uses the fstream path on PS4)", [&] {
    const fs::path a = dir / "a.bin", b = dir / "b.bin";
    fs::remove(b, ec);
    std::string payload(100000, '\0');
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = char(i * 31 + 7);
    std::ofstream(a, std::ios::binary).write(payload.data(), std::streamsize(payload.size()));
    fs::copy_file(a, b, fs::copy_options::overwrite_existing);
    std::ifstream in(b, std::ios::binary);
    std::string back((std::istreambuf_iterator<char>(in)), {});
    auto n = std::ranges::distance(fs::directory_iterator(dir));
    bool ok = back == payload && fs::file_size(b) == payload.size() && n >= 2;
    fs::remove(a, ec);
    fs::remove(b, ec);
    return Result{ok, std::format("copied {} bytes, {} entries listed", back.size(), n)};
  });

  check("random_device", [] {
    std::random_device rd;  // libc++ reads /dev/urandom on this platform
    unsigned a = rd(), b = rd(), c = rd();
    bool ok = !(a == b && b == c);
    return Result{ok, std::format("{:08x} {:08x} {:08x}", a, b, c)};
  });

  // ---- signals: last, because a wrong number can terminate the process.
  info("signal numbers", std::format("SIGBUS={} SIGUSR1={} SIGUSR2={} SIGCHLD={} SIGSYS={}", SIGBUS, SIGUSR1,
                                     SIGUSR2, SIGCHLD, SIGSYS));
  harness::running("signals (if nothing follows, raise(SIGUSR1) killed the process: wrong signal number)");

  check("signal handler (SIGUSR1 + SA_SIGINFO)", [] {
    struct sigaction sa{};
    sa.sa_sigaction = on_signal;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGUSR1, &sa, nullptr) != 0) return Result{false, std::format("sigaction errno {}", errno)};
    g_sig_seen = 0;
    std::raise(SIGUSR1);
    // A second raise checks the handler was not installed one-shot (wrong SA_* values do that).
    int first = g_sig_seen;
    g_sig_seen = 0;
    std::raise(SIGUSR1);
    bool ok = first == SIGUSR1 && g_sig_seen == SIGUSR1 && g_sig_info_signo == SIGUSR1;
    return Result{ok, std::format("handler got {} then {}, si_signo={}", first, int(g_sig_seen), int(g_sig_info_signo))};
  });

  {
    sigset_t set, old;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    int rc = sigprocmask(SIG_BLOCK, &set, &old);
    int err = rc ? errno : 0;
    g_sig_seen = 0;
    if (rc == 0) std::raise(SIGUSR1);
    int while_blocked = g_sig_seen;
    int rc2 = sigprocmask(SIG_SETMASK, &old, nullptr);
    info("sigprocmask (SIG_BLOCK value check)",
         std::format("SIG_BLOCK={} rc={} errno={} delivered_while_blocked={} delivered_after_unblock={} restore_rc={}",
                     SIG_BLOCK, rc, err, while_blocked, int(g_sig_seen), rc2));
  }

  return harness::finish("C++23 test");
}
