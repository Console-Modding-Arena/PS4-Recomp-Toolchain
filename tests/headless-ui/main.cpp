// SPDX-License-Identifier: MIT
// The headless UI loop (ReXGlue patch 0002) without graphics: UI calls from many threads, the
// window lifecycle, a window destroyed from a queued call, and quitting from another thread.
// Painting needs a Vulkan presenter and is checked where one exists (the PC run with Mesa).
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <format>
#include <memory>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>
#include <rex/ui/windowed_app_context_headless.h>

#include "../common/harness.h"

using harness::check;
using harness::Result;
using namespace std::chrono_literals;

namespace {

struct Recorder : rex::ui::WindowListener {
  int opened = 0, closing = 0;
  void OnOpened(rex::ui::UISetupEvent&) override { ++opened; }
  void OnClosing(rex::ui::UIEvent&) override { ++closing; }
};

}  // namespace

int main(int argc, char** argv) {
  rex::cvar::Init(argc, argv);
  rex::InitLoggingEarly();
  harness::open("headless-ui", "ReXGlue headless UI loop");

  // A hung loop must fail the test, not the CI job's timeout.
  std::thread([] {
    std::this_thread::sleep_for(60s);
    harness::emit("FAIL watchdog: the UI loop did not finish in 60 s");
    std::_Exit(2);
  }).detach();

  rex::ui::HeadlessWindowedAppContext ctx;
  const auto ui_thread = std::this_thread::get_id();

  check("a UI call on the UI thread before the loop runs at once", [&] {
    bool ran = false;
    ctx.CallInUIThread([&] { ran = true; });
    return Result{ran, ran ? "ran inline" : "was deferred"};
  });

  std::vector<Result> loop_results;  // filled on the driver thread, reported after the loop
  std::thread driver([&] {
    auto record = [&](std::string name, Result r) {
      r.detail = std::format("{}: {}", name, r.detail);
      loop_results.push_back(r);
    };

    // 1. Many UI calls from four threads: all run, each on the UI thread.
    int count = 0;  // touched only on the UI thread
    std::atomic<int> off_thread{0};
    std::vector<std::thread> workers;
    for (int w = 0; w < 4; ++w) {
      workers.emplace_back([&] {
        for (int i = 0; i < 2000; ++i) {
          ctx.CallInUIThreadDeferred([&] {
            ++count;
            if (std::this_thread::get_id() != ui_thread) off_thread++;
          });
        }
      });
    }
    for (auto& t : workers) t.join();
    int seen = -1;
    ctx.CallInUIThreadSynchronous([&] { seen = count; });  // FIFO: after all of the above
    record("8000 UI calls from 4 threads all run on the UI thread",
           {seen == 8000 && off_thread == 0, std::format("{} ran, {} off the UI thread", seen, int(off_thread))});

    // 2. A window opens at its requested size, focused, and tells its listeners.
    std::unique_ptr<rex::ui::Window> window;
    Recorder rec;
    bool opened = false;
    ctx.CallInUIThreadSynchronous([&] {
      window = rex::ui::Window::Create(ctx, "headless test", 640, 360);
      window->AddListener(&rec);
      opened = window->Open();
    });
    uint32_t w = 0, h = 0;
    bool focus = false;
    ctx.CallInUIThreadSynchronous([&] {
      w = window->GetActualPhysicalWidth();
      h = window->GetActualPhysicalHeight();
      focus = window->HasFocus();
    });
    record("window opens at the requested size with focus",
           {opened && w == 640 && h == 360 && focus && rec.opened == 1,
            std::format("open {} size {}x{} focus {} OnOpened x{}", opened, w, h, focus, rec.opened)});

    // 3. Closing it runs OnClosing once and leaves it closed (and reopenable).
    bool closed = false;
    ctx.CallInUIThreadSynchronous([&] {
      window->RequestClose();
      closed = window->phase() == rex::ui::Window::Phase::kClosedOpenable;
    });
    record("window close runs OnClosing once and closes",
           {rec.closing == 1 && closed, std::format("OnClosing x{}, closed {}", rec.closing, closed)});
    ctx.CallInUIThreadSynchronous([&] {
      window->RemoveListener(&rec);
      window.reset();
    });

    // 4. A window destroyed from a queued call while open: later calls still run.
    std::unique_ptr<rex::ui::Window> w2;
    ctx.CallInUIThreadSynchronous([&] {
      w2 = rex::ui::Window::Create(ctx, "doomed", 320, 200);
      w2->Open();
    });
    bool after = false;
    ctx.CallInUIThreadDeferred([&] { w2.reset(); });
    ctx.CallInUIThreadDeferred([&] { after = true; });
    ctx.CallInUIThreadSynchronous([&] {});
    record("an open window destroyed from a queued call", {after && !w2, after ? "later calls ran" : "later calls lost"});

    // 5. Quit from this (non-UI) thread.
    ctx.RequestDeferredQuit();
  });

  const int rc = ctx.RunMainMessageLoop();
  driver.join();
  for (auto& r : loop_results) {
    const auto name = r.detail.substr(0, r.detail.find(": "));
    check(name, [&] { return Result{r.ok, r.detail.substr(r.detail.find(": ") + 2)}; });
  }
  check("quit from another thread ends the loop", [&] {
    return Result{rc == EXIT_SUCCESS && loop_results.size() == 4, std::format("loop returned {}", rc)};
  });
  check("UI calls after quit are refused", [&] {
    const bool queued = ctx.CallInUIThreadDeferred([] {});
    return Result{!queued, queued ? "accepted (would never run)" : "refused"};
  });
  return harness::finish("headless UI test");
}
