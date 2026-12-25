// SPDX-License-Identifier: MIT
// ReXGlue core on the target: the runtime's own functions (rex::memory, rex::thread,
// rex::ExceptionHandler, rex::chrono), called the way the game's runtime calls them. Runs on Linux
// in CI (checks the test itself) and on the PS4 (the hardware answers).
//
// Order: safe first; the guest memory layout and fault handling last, each announced, so a crash
// shows where it happened. INFO lines are facts to learn; PASS/FAIL lines are requirements.
#include <array>
#include <atomic>
#include <csignal>
#include <chrono>
#include <cstdint>
#include <climits>
#include <cstring>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/chrono/clock.h>
#include <rex/exception_handler.h>
#include <rex/memory/chunked_mapping.h>
#include <rex/memory/utils.h>
#include <rex/thread.h>
#include <rex/thread/fiber.h>

#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include "../common/fault_probe.h"
#include "../common/harness.h"

#if defined(__ORBIS__)
#include <orbis/libkernel.h>
#endif

namespace {

using harness::check;
using harness::info;
using harness::Result;
using namespace std::chrono_literals;
namespace mem = rex::memory;
namespace thr = rex::thread;

constexpr long kMagic = 0xC0FFEE;
constexpr uint64_t kMiB = 1024 * 1024;

const char* access_name(mem::PageAccess a) {
  switch (a) {
    case mem::PageAccess::kNoAccess: return "none";
    case mem::PageAccess::kReadOnly: return "R";
    case mem::PageAccess::kReadWrite: return "RW";
    case mem::PageAccess::kExecuteReadOnly: return "RX";
    case mem::PageAccess::kExecuteReadWrite: return "RWX";
  }
  return "?";
}

// ---- exception handler: counts faults in a watched range, resumes the probe with rax = kMagic ----
struct Watch {
  std::atomic<uintptr_t> lo{0}, hi{0};
  std::atomic<int> faults{0};
  std::atomic<uint64_t> fault_address{0}, pc{0};
  std::atomic<bool> was_write{false};
} g_watch;

bool on_exception(rex::arch::Exception* ex, void*) {
  if (ex->code() != rex::arch::Exception::Code::kAccessViolation) return false;
  const uint64_t addr = ex->fault_address();
  if (addr < g_watch.lo || addr >= g_watch.hi) return false;
  if (ex->pc() != reinterpret_cast<uint64_t>(&ps4r_fault_probe)) return false;
  g_watch.faults++;
  g_watch.fault_address = addr;
  g_watch.pc = ex->pc();
  g_watch.was_write = ex->access_violation_operation() == rex::arch::Exception::AccessViolationOperation::kWrite;
  ex->set_resume_pc(reinterpret_cast<uint64_t>(ps4r_fault_resume));
  ex->ModifyIntRegister(0) = kMagic;  // rax
  return true;
}

// Stores through the probe; true if it faulted (and the handler resumed it).
bool probe_faults(void* target) {
  int before = g_watch.faults;
  long ret = ps4r_fault_probe(static_cast<volatile int*>(target));
  return g_watch.faults != before && ret == kMagic;
}

// ---- guest memory: the view table of ReXGlue's src/system/xmemory.cpp (Memory::Initialize) ----
struct View {
  uint64_t start, end, target;
};
constexpr View kGuestViews[] = {
    {0x00000000, 0x3FFFFFFF, 0x000000000}, {0x40000000, 0x7EFFFFFF, 0x040000000},
    {0x7F000000, 0x7FFFFFFF, 0x100000000}, {0x80000000, 0x8FFFFFFF, 0x080000000},
    {0x90000000, 0x9FFFFFFF, 0x080000000}, {0xA0000000, 0xBFFFFFFF, 0x100000000},
    {0xC0000000, 0xDFFFFFFF, 0x100000000}, {0xE0000000, 0xFFFFFFFF, 0x100001000},
    {0x100000000, 0x11FFFFFFF, 0x100000000},
};
constexpr uint64_t kGuestFileSize = 0x120000000;

struct GuestLayout {
  mem::FileMappingHandle handle = mem::kFileMappingHandleInvalid;
  uint8_t* base = nullptr;
  size_t mapped = 0;
};

void unmap_views(GuestLayout& g, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    const auto& v = kGuestViews[i];
    mem::UnmapFileView(g.handle, g.base + v.start, size_t(v.end - v.start + 1));
  }
}

bool map_views_at(GuestLayout& g, uint8_t* base) {
  const uint64_t gran_mask = ~uint64_t(mem::allocation_granularity() - 1);
  g.base = base;
  for (size_t i = 0; i < std::size(kGuestViews); ++i) {
    const auto& v = kGuestViews[i];
    void* want = base + v.start;
    void* got = mem::MapFileView(g.handle, want, size_t(v.end - v.start + 1), mem::PageAccess::kReadWrite,
                                 size_t(v.target & gran_mask));
    if (got != want) {
      if (got) mem::UnmapFileView(g.handle, got, size_t(v.end - v.start + 1));
      unmap_views(g, i);
      return false;
    }
  }
  g.mapped = std::size(kGuestViews);
  return true;
}

// ---- ChunkedMapping (the PS4's guest file mapping) against a fake backend: bookkeeping only ----
struct FakeBackend {
  struct Map {
    uint8_t* address;
    size_t size;
    uint64_t backing;
  };
  uint64_t next = 0x10000000;
  size_t largest = SIZE_MAX;  // allocations above this fail
  size_t budget = SIZE_MAX;   // total bytes it will hand out
  std::atomic<size_t> allocations{0}, allocated{0}, released{0};
  std::vector<Map> maps;
  std::vector<Map> zeroed;
  std::mutex m;

  mem::ChunkedMapping::Backend backend() {
    return {
        [this](size_t size, uint64_t* backing) {
          std::lock_guard l(m);
          if (size > largest || size > budget - allocated) return false;
          *backing = next;
          next += size;
          allocations++;
          allocated += size;
          return true;
        },
        [this](uint8_t* a, size_t size, uint64_t b) {
          std::lock_guard l(m);
          maps.push_back({a, size, b});
          return true;
        },
        [this](uint64_t, size_t size) { released += size; },
        [this](uint8_t* a, size_t size) {
          std::lock_guard l(m);
          zeroed.push_back({a, size, 0});
        },
    };
  }
};

constexpr size_t kC = mem::ChunkedMapping::kChunk;
uint8_t* const kFakeA = reinterpret_cast<uint8_t*>(uintptr_t(0x100000000));  // never dereferenced
uint8_t* const kFakeB = reinterpret_cast<uint8_t*>(uintptr_t(0x200000000));

// DumpThreadStacks: runtime threads answer with their stacks, the dumping thread says so, and a
// thread that blocks the signal is reported after the wait instead of hanging the dump.
void stack_dump_check() {
  check("thread stack dump: threads answer with their stacks, a silent one times out", [] {
    std::atomic<bool> stop{false};
    std::atomic<int> masked_ready{0};
    auto sleeper = [&] { while (!stop) thr::Sleep(1ms); };
    auto a = thr::Thread::Create({}, sleeper);
    auto b = thr::Thread::Create({}, sleeper);
    auto m = thr::Thread::Create({}, [&] {
      sigset_t prof;
      sigemptyset(&prof);
      sigaddset(&prof, SIGPROF);
      pthread_sigmask(SIG_BLOCK, &prof, nullptr);
      masked_ready = 1;
      while (!stop) thr::Sleep(1ms);
    });
    if (!a || !b || !m) return Result{false, "thread create failed"};
    a->set_name("dump-a");
    b->set_name("dump-b");
    m->set_name("dump-masked");
    while (!masked_ready) thr::Sleep(1ms);
    thr::RegisterThreadForStackDump("dump-main");
    const auto path = harness::test_dir() / "stack-dump.txt";
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return Result{false, "cannot open " + path.string()};
    thr::DumpThreadStacks(fd, 300ms);
    ::close(fd);
    stop = true;
    for (auto* t : {a.get(), b.get(), m.get()}) thr::Wait(t, false, 2000ms);
    std::string text;
    if (FILE* f = std::fopen(path.c_str(), "r")) {
      char buf[4096];
      size_t n;
      while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
      std::fclose(f);
    }
    const auto frames_of = [&](std::string_view name) {
      const size_t at = text.find(std::string(name) + ":");
      if (at == std::string::npos) return -1;
      const std::string row = text.substr(at, text.find('\n', at) - at);
      int n = 0;
      for (size_t p = row.find(" 0x"); p != std::string::npos; p = row.find(" 0x", p + 1)) ++n;
      return n;
    };
    const int fa = frames_of("dump-a"), fb = frames_of("dump-b");
    const bool self = text.find("dump-main: the thread writing this dump") != std::string::npos;
    const bool silent = text.find("dump-masked: no answer within 300 ms") != std::string::npos;
    return Result{fa >= 2 && fb >= 2 && self && silent,
                  std::format("dump-a {} frames, dump-b {} frames, self {}, silent thread {}", fa, fb,
                              self ? "ok" : "MISSING", silent ? "timed out" : "NOT reported")};
  });
}

void chunked_mapping_checks() {
  check("ChunkedMapping: a commit backs once and shows in every view of that offset", [] {
    FakeBackend f;
    mem::ChunkedMapping cm(64 * kC, f.backend());
    cm.AddView(kFakeA, 16 * kC, 0);
    cm.AddView(kFakeB, 16 * kC, 0);
    auto r = cm.Back(kFakeA + 2 * kC + 100, 10);
    const bool both = f.maps.size() == 2 && f.maps[0].address == kFakeA + 2 * kC &&
                      f.maps[1].address == kFakeB + 2 * kC && f.maps[0].backing == f.maps[1].backing;
    const bool zeroed = f.zeroed.size() == 1 && f.zeroed[0].address == kFakeA + 2 * kC && f.zeroed[0].size == kC;
    auto again = cm.Back(kFakeB + 2 * kC, kC);  // the same chunk through the other view
    const bool once = f.allocations == 1 && f.maps.size() == 2 && f.zeroed.size() == 1;
    return Result{r == true && both && zeroed && again == true && once,
                  std::format("maps {}, zeroed {}, allocations {}", f.maps.size(), f.zeroed.size(), size_t(f.allocations))};
  });
  check("ChunkedMapping: outside every view, empty ranges, removed views", [] {
    FakeBackend f;
    mem::ChunkedMapping cm(64 * kC, f.backend());
    cm.AddView(kFakeA, 16 * kC, 0);
    const bool outside = !cm.Back(kFakeB, kC).has_value() && !cm.Back(kFakeA + 16 * kC, kC).has_value() &&
                         !cm.Back(kFakeA - 1, 0).has_value();
    const bool empty = cm.Back(kFakeA + kC, 0) == true && f.allocations == 0;
    cm.RemoveView(kFakeA);
    const bool removed = !cm.Back(kFakeA, kC).has_value() && f.allocations == 0;
    return Result{outside && empty && removed, std::format("outside {}, empty {}, removed {}", outside, empty, removed)};
  });
  check("ChunkedMapping: refuses views that are unaligned or past the end of the file", [] {
    FakeBackend f;
    mem::ChunkedMapping cm(16 * kC, f.backend());
    const bool ok = !cm.AddView(kFakeA + 4096, kC, 0) && !cm.AddView(kFakeA, kC + 4096, 0) &&
                    !cm.AddView(kFakeA, kC, 4096) && !cm.AddView(kFakeA, 2 * kC, 15 * kC) &&
                    !cm.AddView(kFakeA, 0, 0) && cm.AddView(kFakeA, 16 * kC, 0);
    return Result{ok, ok ? "only the aligned, in-range view accepted" : "an invalid view was accepted"};
  });
  check("ChunkedMapping: a view added later gets what is backed already", [] {
    FakeBackend f;
    mem::ChunkedMapping cm(64 * kC, f.backend());
    cm.AddView(kFakeA, 16 * kC, 16 * kC);
    cm.Back(kFakeA + 3 * kC, kC);  // file chunk 19
    f.maps.clear();
    const bool added = cm.AddView(kFakeB, 8 * kC, 16 * kC);
    const bool ok = added && f.maps.size() == 1 && f.maps[0].address == kFakeB + 3 * kC && f.allocations == 1;
    return Result{ok, std::format("maps on add {}", f.maps.size())};
  });
  check("ChunkedMapping: a large commit is one block and one map per view", [] {
    FakeBackend f;
    mem::ChunkedMapping cm(1024 * kC, f.backend());
    cm.AddView(kFakeA, 512 * kC, 0);
    cm.AddView(kFakeB, 512 * kC, 0);
    auto r = cm.Back(kFakeA, 512 * kC);
    const bool ok = r == true && f.allocations == 1 && f.maps.size() == 2 && f.maps[0].size == 512 * kC &&
                    cm.backed_chunks() == 512;
    return Result{ok, std::format("allocations {}, maps {}", size_t(f.allocations), f.maps.size())};
  });
  check("ChunkedMapping: falls back to one chunk at a time when a block is too big", [] {
    FakeBackend f;
    f.largest = kC;
    mem::ChunkedMapping cm(64 * kC, f.backend());
    cm.AddView(kFakeA, 64 * kC, 0);
    auto r = cm.Back(kFakeA, 4 * kC);
    const bool ok = r == true && f.allocations == 4 && cm.backed_chunks() == 4 && f.zeroed.size() == 4;
    return Result{ok, std::format("allocations {}, backed {}", size_t(f.allocations), cm.backed_chunks())};
  });
  check("ChunkedMapping: out of backing fails, keeps what it had, and releases it all at the end", [] {
    FakeBackend f;
    f.budget = 3 * kC;
    size_t released = 0;
    bool ok = false;
    {
      mem::ChunkedMapping cm(64 * kC, f.backend());
      cm.AddView(kFakeA, 64 * kC, 0);
      auto r = cm.Back(kFakeA, 5 * kC);
      auto still = cm.Back(kFakeA, 2 * kC);  // already backed: needs nothing new
      ok = r == false && cm.backed_chunks() == 3 && still == true;
    }
    released = f.released;
    return Result{ok && released == f.allocated,
                  std::format("allocated {} KiB, released {} KiB", size_t(f.allocated) / 1024, released / 1024)};
  });
  check("ChunkedMapping: threads committing the same memory back each chunk once", [] {
    FakeBackend f;
    mem::ChunkedMapping cm(256 * kC, f.backend());
    cm.AddView(kFakeA, 256 * kC, 0);
    cm.AddView(kFakeB, 256 * kC, 0);
    std::vector<std::thread> ts;
    for (int t = 0; t < 8; ++t)
      ts.emplace_back([&cm, t] {
        for (int i = 0; i < 64; ++i) cm.Back((t % 2 ? kFakeB : kFakeA) + size_t((i * 7 + t) % 256) * kC, 2 * kC);
      });
    for (auto& t : ts) t.join();
    const size_t backed = cm.backed_chunks();
    return Result{f.allocated == backed * kC, std::format("{} chunks backed, {} KiB allocated", backed, size_t(f.allocated) / 1024)};
  });
}

// A game-sized static TLS block: WWE's eboot has 69 KiB of TLS, 64 KiB of it one buffer, and its
// 16th thread failed with EAGAIN on the PS4. The thread-limit probes touch it so it is kept.
thread_local std::array<char, 64 * 1024> t_big_tls;

// Writes one byte per 4 KiB page across `bytes` of this thread's stack; true if all read back.
[[gnu::noinline]] bool touch_stack(size_t bytes) {
  auto* p = static_cast<volatile char*>(__builtin_alloca(bytes));
  for (size_t i = 0; i < bytes; i += 4096) p[i] = char(i >> 12);
  for (size_t i = 0; i < bytes; i += 4096)
    if (p[i] != char(i >> 12)) return false;
  return true;
}

}  // namespace

int main() {
  harness::open("runtime", "ps4-recomp ReXGlue core runtime test");
  info("memory", std::format("page {} bytes, allocation granularity {} bytes, writable+executable {}",
                             mem::page_size(), mem::allocation_granularity(),
                             mem::IsWritableExecutableMemorySupported() ? "supported" : "not supported"));
  info("cpu", std::format("{} logical processors", thr::logical_processor_count()));

  // ---- clocks and waits ----
  check("clock: frequency set, ticks advance over a 20 ms sleep", [] {
    const uint64_t f = rex::chrono::Clock::QueryHostTickFrequency();
    const uint64_t a = rex::chrono::Clock::QueryHostTickCount();
    thr::Sleep(20ms);
    const uint64_t b = rex::chrono::Clock::QueryHostTickCount();
    const double ms = f ? double(b - a) * 1000.0 / double(f) : 0;
    return Result{f > 0 && b > a && ms >= 15 && ms < 500, std::format("{} Hz, slept {:.2f} ms", f, ms)};
  });
  {
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 50; ++i) thr::Sleep(1ms);
    const double avg = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 50;
    info("Sleep(1 ms) precision", std::format("average {:.3f} ms over 50", avg));
  }
  check("event and semaphore: signalled from another thread, timeout when not", [] {
    auto ev = thr::Event::CreateAutoResetEvent(false);
    auto sem = thr::Semaphore::Create(0, 4);
    std::thread t([&] {
      std::this_thread::sleep_for(10ms);
      ev->Set();
      sem->Release(2, nullptr);
    });
    auto r1 = thr::Wait(ev.get(), false, 2000ms);
    auto r2 = thr::Wait(sem.get(), false, 2000ms);
    auto r3 = thr::Wait(sem.get(), false, 2000ms);
    auto r4 = thr::Wait(sem.get(), false, 20ms);
    t.join();
    bool ok = r1 == thr::WaitResult::kSuccess && r2 == thr::WaitResult::kSuccess &&
              r3 == thr::WaitResult::kSuccess && r4 == thr::WaitResult::kTimeout;
    return Result{ok, ok ? "set, 2 releases, then timeout" : "wrong wait results"};
  });

  // ---- threads ----
  check("threads: 64 at once with 256 KiB stacks, named, all run", [] {
    std::atomic<int> ran{0};
    std::vector<std::unique_ptr<thr::Thread>> ts;
    thr::Thread::CreationParameters p;
    p.stack_size = 256 * 1024;
    for (int i = 0; i < 64; ++i) {
      auto t = thr::Thread::Create(p, [&] { ran++; thr::Sleep(50ms); });
      if (!t) break;
      t->set_name(std::format("rt-{}", i));
      ts.push_back(std::move(t));
    }
    const std::string name = ts.empty() ? "" : ts.back()->name();
    for (auto& t : ts) thr::Wait(t.get(), false, 5000ms);
    bool ok = ts.size() == 64 && ran == 64 && name == "rt-63";
    return Result{ok, std::format("created {}, ran {}, last name '{}'", ts.size(), int(ran), name)};
  });
  // Guest threads get 16 MiB host stacks. The PS4's pthread_create ran out of room for them after
  // about 15 (EAGAIN with memory to spare), so the PS4 allocates these stacks itself (0017).
  check("threads: 32 at once with 16 MiB stacks, 12 MiB used, 3 rounds", [] {
    thr::Thread::CreationParameters p;
    p.stack_size = 16 * 1024 * 1024;
    int created = 0, ran_total = 0;
    for (int round = 0; round < 3; ++round) {
      std::atomic<int> ran{0};
      std::vector<std::unique_ptr<thr::Thread>> ts;
      for (int i = 0; i < 32; ++i) {
        auto t = thr::Thread::Create(p, [&] {
          if (touch_stack(12 * 1024 * 1024)) ran++;
          thr::Sleep(20ms);
        });
        if (!t) break;
        ts.push_back(std::move(t));
      }
      for (auto& t : ts) thr::Wait(t.get(), false, 10000ms);
      created += int(ts.size());
      ran_total += ran;
      if (ts.size() != 32 || ran != 32) break;
    }
    const bool ok = created == 96 && ran_total == 96;
    return Result{ok, std::format("created {}, ran {} of 96", created, ran_total)};
  });
  check("thread priority set and read back", [] {
    std::atomic<bool> stop{false};
    auto t = thr::Thread::Create({}, [&] { while (!stop) thr::Sleep(1ms); });
    if (!t) return Result{false, "create failed"};
    const int before = t->priority();
    t->set_priority(1);
    const int after = t->priority();
    stop = true;
    thr::Wait(t.get(), false, 2000ms);
    return Result{true, std::format("before {}, after set 1: {} (informational)", before, after)};
  });
  check("user callback queued to an alertable thread runs on that thread", [] {
    std::atomic<bool> stop{false};
    std::atomic<uint32_t> tid{0}, cb_tid{0};
    auto t = thr::Thread::Create({}, [&] {
      tid = thr::current_thread_id();
      while (!stop) thr::AlertableSleep(10ms);
    });
    if (!t) return Result{false, "create failed"};
    while (!tid) thr::Sleep(1ms);
    t->QueueUserCallback([&] { cb_tid = thr::current_thread_id(); });
    for (int i = 0; i < 200 && !cb_tid; ++i) thr::Sleep(5ms);
    stop = true;
    thr::Wait(t.get(), false, 2000ms);
    return Result{cb_tid != 0 && cb_tid == tid, std::format("thread {}, callback ran on {}", uint32_t(tid), uint32_t(cb_tid))};
  });
  check("suspend stops a busy thread, resume restarts it", [] {
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> n{0};
    auto t = thr::Thread::Create({}, [&] { while (!stop) n++; });
    if (!t) return Result{false, "create failed"};
    thr::Sleep(20ms);
    bool s = t->Suspend();
    thr::Sleep(10ms);
    const uint64_t a = n;
    thr::Sleep(50ms);
    const uint64_t b = n;
    bool r = t->Resume();
    thr::Sleep(20ms);
    const uint64_t c = n;
    stop = true;
    thr::Wait(t.get(), false, 2000ms);
    bool ok = s && r && a == b && c > b;
    return Result{ok, std::format("suspend {}, frozen {}, resume {}, advanced {}", s, a == b, r, c > b)};
  });
  check("repeating 10 ms timer over 300 ms", [] {
    std::atomic<int> n{0};
    auto timer = thr::HighResolutionTimer::CreateRepeating(10ms, [&] { n++; });
    thr::Sleep(300ms);
    timer.reset();
    return Result{n >= 15 && n <= 45, std::format("{} callbacks (30 ideal)", int(n))};
  });
  check("fibers: convert, create, switch there and back twice", [] {
    static std::atomic<int> steps{0};
    static thr::Fiber* main_fiber = nullptr;
    main_fiber = thr::Fiber::ConvertCurrentThread();
    if (!main_fiber) return Result{false, "ConvertCurrentThread failed"};
    thr::Fiber* f = thr::Fiber::Create(256 * 1024, [](void*) {
      steps = 1;
      thr::Fiber::SwitchTo(main_fiber);
      steps = 2;
      thr::Fiber::SwitchTo(main_fiber);
    }, nullptr);
    if (!f) return Result{false, "Create failed"};
    thr::Fiber::SwitchTo(f);
    const int first = steps;
    thr::Fiber::SwitchTo(f);
    const int second = steps;
    f->Destroy();
    main_fiber->Destroy();
    return Result{first == 1 && second == 2, std::format("steps {} then {}", first, second)};
  });

  // ---- memory ----
  // In host pages (16 KiB on the PS4): AllocFixed takes whole host pages only, and the guest heaps
  // merge guest pages into host pages before calling it.
  check("reserve 64 MiB, commit host pages, recommit keeps data, protect and query", [] {
    const size_t len = 64 * kMiB, pg = mem::page_size();
    auto* base = static_cast<uint8_t*>(mem::AllocFixed(nullptr, len, mem::AllocationType::kReserve, mem::PageAccess::kNoAccess));
    if (!base) return Result{false, "reserve failed"};
    uint8_t* const at = base + pg;
    std::string t = std::format("page {} ", pg);
    bool ok = mem::AllocFixed(at, pg, mem::AllocationType::kCommit, mem::PageAccess::kReadWrite) == at;
    t += std::format("commit {} ", ok ? "ok" : "FAILED");
    if (ok) {
      std::memset(at, 0x5A, pg);
      // A commit over a committed page must not replace it (a fresh mapping would zero it).
      const bool again = mem::AllocFixed(at, pg, mem::AllocationType::kCommit, mem::PageAccess::kReadWrite) == at;
      const bool kept = again && at[0] == 0x5A && at[pg - 1] == 0x5A;
      t += std::format("recommit {} ", !again ? "FAILED" : kept ? "kept data" : "ZEROED the page");
      ok &= kept;
      mem::PageAccess old = mem::PageAccess::kNoAccess, now = mem::PageAccess::kNoAccess;
      bool p = mem::Protect(at, pg, mem::PageAccess::kReadOnly, &old);
      size_t qlen = pg;
      bool q = mem::QueryProtect(at, qlen, now);
      t += std::format("protect {} (old {}), query {} -> {} ", p, access_name(old), q, access_name(now));
      ok &= p && q && now == mem::PageAccess::kReadOnly && old == mem::PageAccess::kReadWrite;
      ok &= mem::DeallocFixed(at, pg, mem::DeallocationType::kDecommit);
    }
    ok &= mem::DeallocFixed(base, len, mem::DeallocationType::kRelease);
    return Result{ok, t};
  });

  harness::running("ReXGlue exception handler (a crash here: the signal context bridge is wrong)");
  rex::arch::ExceptionHandler::Install(on_exception, nullptr);
  auto* region = static_cast<uint8_t*>(mem::AllocFixed(nullptr, 64 * 1024, mem::AllocationType::kReserveCommit, mem::PageAccess::kReadWrite));
  if (!region) {
    check("allocate a 64 KiB region", [] { return Result{false, "AllocFixed failed"}; });
  } else {
    g_watch.lo = reinterpret_cast<uintptr_t>(region);
    g_watch.hi = reinterpret_cast<uintptr_t>(region) + 64 * 1024;
    check("exception handler: fault address, pc, write, resume with a modified rax (main thread)", [&] {
      mem::Protect(region, 64 * 1024, mem::PageAccess::kNoAccess, nullptr);
      bool f = probe_faults(region + 8);
      bool ok = f && g_watch.fault_address == reinterpret_cast<uint64_t>(region + 8) && g_watch.was_write;
      return Result{ok, std::format("faulted {}, address {}, write {}", f,
                                    g_watch.fault_address == reinterpret_cast<uint64_t>(region + 8) ? "ok" : "WRONG",
                                    bool(g_watch.was_write))};
    });
    check("exception handler: same on a rex::thread::Thread", [&] {
      std::atomic<int> f{-1};
      auto t = thr::Thread::Create({}, [&] { f = probe_faults(region + 64) ? 1 : 0; });
      if (!t) return Result{false, "create failed"};
      thr::Wait(t.get(), false, 5000ms);
      return Result{f == 1, f == 1 ? "faulted and resumed" : std::format("result {}", int(f))};
    });
    // ReXGlue's guest heaps use 4 KiB pages; the PS4's pages are 16 KiB. Protect only the second
    // 4 KiB and see whether its neighbours are still writable.
    harness::running("4 KiB protection granularity");
    mem::Protect(region, 64 * 1024, mem::PageAccess::kReadWrite, nullptr);
    mem::Protect(region + 4096, 4096, mem::PageAccess::kNoAccess, nullptr);
    const bool below = probe_faults(region), inside = probe_faults(region + 4096), above = probe_faults(region + 8192);
    info("4 KiB protection", std::format("first 4K faults {}, protected 4K faults {}, third 4K faults {} ({})",
                                         below, inside, above,
                                         !below && inside && !above ? "exact 4 KiB" : "NOT 4 KiB granular"));
    mem::Protect(region, 64 * 1024, mem::PageAccess::kReadWrite, nullptr);
    mem::DeallocFixed(region, 64 * 1024, mem::DeallocationType::kRelease);
  }
  rex::arch::ExceptionHandler::Uninstall(on_exception, nullptr);

  chunked_mapping_checks();
  stack_dump_check();

  // ---- the guest address space exactly as ReXGlue builds it ----
  harness::running("guest memory: 4.5 GiB mapping, 9 aliased views");
  check("guest memory: ReXGlue's 4.5 GiB mapping with 9 aliased views", [] {
    GuestLayout g;
    const size_t gran = mem::allocation_granularity();
    const size_t size = (kGuestFileSize + gran + gran - 1) / gran * gran;
    const std::string name = std::format("ps4r_guest_{}", rex::chrono::Clock::QueryHostTickCount());
    g.handle = mem::CreateFileMappingHandle(name, size, mem::PageAccess::kReadWrite, false);
    if (g.handle == mem::kFileMappingHandleInvalid) return Result{false, "CreateFileMappingHandle failed"};
    int bit = 0;
    for (int n = 32; n < 64 && !g.mapped; ++n)
      if (map_views_at(g, reinterpret_cast<uint8_t*>(1ull << n))) bit = n;
    if (!g.mapped) {
      mem::CloseFileMappingHandle(g.handle, name);
      return Result{false, "no base 2^32..2^63 fits all views"};
    }
    // Commit first, as the guest heaps do: on the PS4 a view has no memory until then.
    const auto commit = [&](uint64_t guest) {
      return mem::AllocFixed(g.base + guest, 64 * 1024, mem::AllocationType::kCommit, mem::PageAccess::kReadWrite) ==
             g.base + guest;
    };
    const bool committed = commit(0xA0000000) && commit(0x90000000);
    if (!committed) {
      unmap_views(g, g.mapped);
      mem::CloseFileMappingHandle(g.handle, name);
      return Result{false, std::format("base 2^{}, commit FAILED", bit)};
    }
    const bool fresh_zero = g.base[0xA0002000] == 0 && g.base[0x90000020] == 0;
    // Heaps with 4 KiB pages never commit on a 16 KiB-page host, they only protect.
    const bool protect_only = mem::Protect(g.base + 0x30000000, 64 * 1024, mem::PageAccess::kReadWrite, nullptr) &&
                              (g.base[0x30000010] = 0x11, g.base[0x30000010] == 0x11);
    // 0xA0001000 (physical 64K view), the physical 4K view at 0xE0000000 and the raw physical view at
    // 0x100001000 are the same byte. The 4K view's file offset is 0x100001000 rounded down to the
    // allocation granularity, so with pages above 4 KiB (the PS4: 16 KiB) the byte is at 0xE0001000.
    const uint64_t e0 = 0xE0000000 + 0x1000 - (0x1000 & ~uint64_t(gran - 1));
    g.base[0xA0001000] = 0x5A;
    const bool alias = g.base[e0] == 0x5A && g.base[0x100001000] == 0x5A;
    g.base[0x90000010] = 0x3C;  // xex 4K view aliases the xex 64K view
    const bool alias2 = g.base[0x80000010] == 0x3C;
    // Decommit is a protection change: the data is still there after a recommit.
    const bool kept = mem::DeallocFixed(g.base + 0xA0000000, 64 * 1024, mem::DeallocationType::kDecommit) &&
                      commit(0xA0000000) && g.base[0xA0001000] == 0x5A;
    unmap_views(g, g.mapped);
    mem::CloseFileMappingHandle(g.handle, name);
    return Result{alias && alias2 && fresh_zero && kept && protect_only,
                  std::format("base 2^{}, physical aliases {}, xex aliases {}, fresh memory {}, decommit {}, protect "
                              "without commit {}",
                              bit, alias ? "ok" : "WRONG", alias2 ? "ok" : "WRONG", fresh_zero ? "zero" : "NOT zero",
                              kept ? "keeps data" : "LOST data", protect_only ? "writable" : "FAILED")};
  });

#if defined(__ORBIS__)
  // The PS4's own way to see one memory at two addresses, if ReXGlue's way is not available.
  harness::running("PS4 direct memory mapped twice");
  {
    info("PS4 memory", std::format("direct memory {} MiB", sceKernelGetDirectMemorySize() / kMiB));
    off_t phys = 0;
    const size_t len = 16 * kMiB;
    int rc = sceKernelAllocateDirectMemory(0, off_t(sceKernelGetDirectMemorySize()), len, 64 * 1024, ORBIS_KERNEL_WB_ONION, &phys);
    std::string r = std::format("allocate rc {:#x}", uint32_t(rc));
    if (rc == 0) {
      void* a = nullptr;
      void* b = nullptr;
      int ra = sceKernelMapDirectMemory(&a, len, ORBIS_KERNEL_PROT_CPU_RW, 0, phys, 64 * 1024);
      int rb = sceKernelMapDirectMemory(&b, len, ORBIS_KERNEL_PROT_CPU_RW, 0, phys, 64 * 1024);
      r += std::format(", map 1 rc {:#x}, map 2 rc {:#x}", uint32_t(ra), uint32_t(rb));
      if (ra == 0 && rb == 0 && a != b) {
        static_cast<volatile uint8_t*>(a)[123] = 0x77;
        r += static_cast<volatile uint8_t*>(b)[123] == 0x77 ? ", the two mappings ALIAS" : ", the two mappings do not alias";
      }
      if (ra == 0) sceKernelMunmap(a, len);
      if (rb == 0) sceKernelMunmap(b, len);
      sceKernelReleaseDirectMemory(phys, len);
    }
    info("PS4 direct memory mapped twice", r);
  }
#endif

  // Last: it creates threads until the system refuses, and the checks after it on the PS4 could
  // then not create one ("create failed" on every rex::thread::Thread check, 2026-12-25).
  for (const size_t stack : {size_t(256 * 1024), size_t(16 * 1024 * 1024)}) {
    std::atomic<bool> stop{false};
    std::vector<std::unique_ptr<thr::Thread>> ts;
    thr::Thread::CreationParameters p;
    p.stack_size = stack;
    while (ts.size() < 512) {
      auto t = thr::Thread::Create(p, [&] {
        t_big_tls[t_big_tls.size() - 1] = 1;
        while (!stop) thr::Sleep(5ms);
      });
      if (!t) break;
      ts.push_back(std::move(t));
    }
    stop = true;
    for (auto& t : ts) thr::Wait(t.get(), false, 5000ms);
    info(std::format("thread limit, {} KiB stacks, 64 KiB TLS", stack / 1024),
         std::format("{} threads alive at once (stopped trying at 512)", ts.size()));
  }
  {
    auto after = thr::Thread::Create({}, [] {});
    if (after) thr::Wait(after.get(), false, 2000ms);
    info("thread create after the limit probe", after ? "ok" : "FAILED (threads are released late or not at all)");
  }

  return harness::finish("runtime test");
}
