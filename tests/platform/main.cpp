// SPDX-License-Identifier: MIT
// Platform facts the ReXGlue runtime relies on, checked the same way on Linux, FreeBSD (CI VM) and
// the PS4. FreeBSD matters because the PS4 kernel is FreeBSD-derived while the SDK's headers are
// Linux's (musl): the FreeBSD run checks our layout of the kernel's structures against the real
// thing before the console sees it.
//
//   signal masks   block / unblock / set, through sigprocmask and pthread_sigmask
//   semaphores     unnamed sem_t posted from a signal handler (ReXGlue's thread suspend)
//   faults         a write to a protected page: handler reads rip, the fault address and rdi from
//                  the signal context, redirects rip and sets rax, and execution resumes there
//   fibers         getcontext/makecontext/swapcontext with the FreeBSD layout on FreeBSD (makecontext
//                  is not linked on the PS4: only Sony's libc has it),
//                  and StartContext, the makecontext the PS4 fiber backend writes out
//   thread_local   destructors run when a thread exits
//
// Risky checks run last, each announced first, so a crash shows where it happened.
#include <atomic>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <format>
#include <string>
#include <thread>
#include <vector>

#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include "../common/fault_probe.h"
#include "../common/harness.h"

#if defined(__linux__)
#define PLATFORM_LINUX_CONTEXT 1
#elif defined(__FreeBSD__) || defined(__ORBIS__)
#define PLATFORM_LINUX_CONTEXT 0
// The layout ReXGlue's PS4 patch uses (rexglue/patches); on real FreeBSD it is checked against the
// system's own ucontext_t below, and used for the fiber check so the real libc reads our struct.
#include <rex/platform/freebsd_ucontext.h>
namespace bsd = rex::arch::freebsd;
#else
#error unsupported platform
#endif

#if defined(__FreeBSD__) && !defined(__ORBIS__)
#define S(f) static_assert(offsetof(ucontext_t, uc_mcontext.f) == offsetof(bsd::Ucontext, uc_mcontext.f), #f)
S(mc_rdi); S(mc_rax); S(mc_r15); S(mc_trapno); S(mc_addr); S(mc_err); S(mc_rip); S(mc_rflags);
S(mc_rsp); S(mc_fpstate); S(mc_fsbase); S(mc_xfpustate_len);
#undef S
static_assert(sizeof(mcontext_t) == sizeof(bsd::Mcontext));
static_assert(offsetof(ucontext_t, uc_mcontext) == offsetof(bsd::Ucontext, uc_mcontext));
static_assert(offsetof(ucontext_t, uc_link) == offsetof(bsd::Ucontext, uc_link));
static_assert(offsetof(ucontext_t, uc_stack) == offsetof(bsd::Ucontext, uc_stack));
static_assert(offsetof(ucontext_t, uc_stack.ss_sp) == offsetof(bsd::Ucontext, uc_stack.ss_sp));
static_assert(offsetof(ucontext_t, uc_stack.ss_size) == offsetof(bsd::Ucontext, uc_stack.ss_size));
static_assert(offsetof(ucontext_t, uc_flags) == offsetof(bsd::Ucontext, uc_flags));
static_assert(sizeof(ucontext_t) == sizeof(bsd::Ucontext));
#endif


namespace {

using harness::check;
using harness::info;
using harness::Result;

constexpr long kMagic = 0xC0FFEE;

// ---- signal context access: Linux gregs, or the FreeBSD layout (FreeBSD and PS4) ----
struct Regs {
  uintptr_t rip, rdi, addr;
};
Regs read_regs(void* ctx) {
#if PLATFORM_LINUX_CONTEXT
  auto& g = static_cast<ucontext_t*>(ctx)->uc_mcontext.gregs;
  return {uintptr_t(g[REG_RIP]), uintptr_t(g[REG_RDI]), uintptr_t(g[REG_CR2])};
#else
  auto& m = static_cast<bsd::Ucontext*>(ctx)->uc_mcontext;
  return {uintptr_t(m.mc_rip), uintptr_t(m.mc_rdi), uintptr_t(m.mc_addr)};
#endif
}
void resume_at(void* ctx, uintptr_t rip, long rax) {
#if PLATFORM_LINUX_CONTEXT
  auto& g = static_cast<ucontext_t*>(ctx)->uc_mcontext.gregs;
  g[REG_RIP] = greg_t(rip);
  g[REG_RAX] = greg_t(rax);
#else
  auto& m = static_cast<bsd::Ucontext*>(ctx)->uc_mcontext;
  m.mc_rip = int64_t(rip);
  m.mc_rax = rax;
#endif
}

// ---- faults ----
struct FaultSeen {
  std::atomic<int> signo{0};
  std::atomic<uintptr_t> rip{0}, rdi{0}, ctx_addr{0}, info_addr{0};
  // Where rip was found when the named field did not hold it: -2 the named field did, -1 nowhere.
  std::atomic<long> rip_offset{-2};
} g_fault;

#if !PLATFORM_LINUX_CONTEXT
constexpr long kRipOffset = offsetof(bsd::Ucontext, uc_mcontext) + offsetof(bsd::Mcontext, mc_rip);

// The kernel's layout is checked here, not trusted: find the probe's address among the context's
// words, so a wrong layout is reported with the right offset and survived instead of killing the app.
bool resume_by_search(void* ctx) {
  auto* w = static_cast<uintptr_t*>(ctx);
  const auto probe = reinterpret_cast<uintptr_t>(&ps4r_fault_probe);
  for (size_t i = 0; i < sizeof(bsd::Ucontext) / 8; ++i) {
    if (w[i] != probe || i < offsetof(bsd::Mcontext, mc_rip) / 8) continue;
    g_fault.rip_offset = long(i * 8);
    const size_t mc = i - offsetof(bsd::Mcontext, mc_rip) / 8;  // registers keep their order
    w[i] = reinterpret_cast<uintptr_t>(ps4r_fault_resume);
    w[mc + offsetof(bsd::Mcontext, mc_rax) / 8] = uintptr_t(kMagic);
    return true;
  }
  g_fault.rip_offset = -1;
  return false;
}
#endif

void on_fault(int sig, siginfo_t* si, void* ctx) {
  Regs r = read_regs(ctx);
  if (r.rip != reinterpret_cast<uintptr_t>(&ps4r_fault_probe)) {
#if !PLATFORM_LINUX_CONTEXT
    if (resume_by_search(ctx)) {
      g_fault.signo = sig;
      g_fault.info_addr = reinterpret_cast<uintptr_t>(si->si_addr);
      return;
    }
#endif
    // Not our probe (or the context is read wrong): let the default action report it.
    signal(sig, SIG_DFL);
    return;
  }
  g_fault.signo = sig;
  g_fault.rip = r.rip;
  g_fault.rdi = r.rdi;
  g_fault.ctx_addr = r.addr;
  g_fault.info_addr = reinterpret_cast<uintptr_t>(si->si_addr);
  resume_at(ctx, reinterpret_cast<uintptr_t>(ps4r_fault_resume), kMagic);
}

Result fault_once(volatile int* page) {
  g_fault.signo = 0;
  g_fault.rip_offset = -2;
  long ret = ps4r_fault_probe(page);
  const auto want = reinterpret_cast<uintptr_t>(page);
#if !PLATFORM_LINUX_CONTEXT
  if (g_fault.rip_offset != -2)
    return {false, std::format("rip is at context byte {}, this layout says {}: the ucontext layout is wrong "
                               "(signal {}, si_addr {}, resumed rax={:#x})",
                               long(g_fault.rip_offset), kRipOffset, int(g_fault.signo),
                               g_fault.info_addr == want ? "ok" : "WRONG", ret)};
#endif
  bool ok = ret == kMagic && g_fault.rdi == want && g_fault.info_addr == want && g_fault.ctx_addr == want;
  return {ok, std::format("signal {} rip=probe rdi {} si_addr {} context addr {} resumed rax={:#x}",
                          int(g_fault.signo), g_fault.rdi == want ? "ok" : "WRONG",
                          g_fault.info_addr == want ? "ok" : "WRONG", g_fault.ctx_addr == want ? "ok" : "WRONG",
                          ret)};
}

// ---- signal masks ----
std::atomic<int> g_usr2{0};
void on_usr2(int) { g_usr2++; }

bool is_blocked(int (*mask)(int, const sigset_t*, sigset_t*), int sig) {
  sigset_t cur;
  sigemptyset(&cur);
  return mask(SIG_BLOCK, nullptr, &cur) == 0 && sigismember(&cur, sig) == 1;
}

int pthread_mask(int how, const sigset_t* set, sigset_t* old) {
  int e = pthread_sigmask(how, set, old);
  if (e) {
    errno = e;
    return -1;
  }
  return 0;
}

Result mask_round_trip(int (*mask)(int, const sigset_t*, sigset_t*)) {
  sigset_t usr2, old, none;
  sigemptyset(&usr2);
  sigaddset(&usr2, SIGUSR2);
  sigemptyset(&none);
  std::string trace;
  auto step = [&](const char* what, bool ok) {
    trace += std::format("{}={} ", what, ok ? "ok" : "NO");
    return ok;
  };
  if (mask(SIG_SETMASK, &none, &old) != 0) return {false, std::format("SIG_SETMASK(empty) errno {}", errno)};
  g_usr2 = 0;
  bool ok = true;
  ok &= step("block", mask(SIG_BLOCK, &usr2, nullptr) == 0 && is_blocked(mask, SIGUSR2));
  pthread_kill(pthread_self(), SIGUSR2);
  ok &= step("held", g_usr2 == 0);
  sigset_t pend;
  sigemptyset(&pend);
  ok &= step("pending", sigpending(&pend) == 0 && sigismember(&pend, SIGUSR2) == 1);
  ok &= step("unblock", mask(SIG_UNBLOCK, &usr2, nullptr) == 0 && !is_blocked(mask, SIGUSR2));
  ok &= step("delivered", g_usr2 == 1);
  ok &= step("setmask", mask(SIG_SETMASK, &usr2, nullptr) == 0 && is_blocked(mask, SIGUSR2));
  pthread_kill(pthread_self(), SIGUSR2);
  ok &= step("held2", g_usr2 == 1);
  ok &= step("setmask-empty", mask(SIG_SETMASK, &none, nullptr) == 0 && !is_blocked(mask, SIGUSR2));
  ok &= step("delivered2", g_usr2 == 2);
  mask(SIG_SETMASK, &old, nullptr);
  return {ok, std::format("SIG_BLOCK={} SIG_UNBLOCK={} SIG_SETMASK={}: {}", SIG_BLOCK, SIG_UNBLOCK, SIG_SETMASK, trace)};
}

// ---- thread_local destructors (needs __cxa_thread_atexit) ----
std::atomic<int> g_tls_dtors{0};
struct TlsProbe {
  int touched = 0;
  ~TlsProbe() { g_tls_dtors++; }
};
thread_local TlsProbe t_probe;

// ---- semaphore posted from a signal handler ----
sem_t g_sem;
void on_usr1_post(int) { sem_post(&g_sem); }

// ---- fibers ----
#if PLATFORM_LINUX_CONTEXT
using Ctx = ucontext_t;
ucontext_t* sys(Ctx* c) { return c; }
#else
using Ctx = bsd::Ucontext;  // the kernel's layout, passed to the SDK's/libc's functions as-is
ucontext_t* sys(Ctx* c) { return reinterpret_cast<ucontext_t*>(c); }
#endif
Ctx g_main_ctx, g_fiber_ctx;
std::atomic<int> g_fiber_steps{0};
std::atomic<uintptr_t> g_fiber_local{0};
[[maybe_unused]] void fiber_entry() {
  int local = 0;
  g_fiber_local = reinterpret_cast<uintptr_t>(&local);
  g_fiber_steps = 1;
  swapcontext(sys(&g_fiber_ctx), sys(&g_main_ctx));
  g_fiber_steps = 2;
  swapcontext(sys(&g_fiber_ctx), sys(&g_main_ctx));
}

#if !PLATFORM_LINUX_CONTEXT
// bsd::StartContext, the makecontext the PS4 fiber backend uses (libkernel exports none).
Ctx g_returned_ctx;
std::atomic<int> g_start_steps{0};
std::atomic<uintptr_t> g_start_local{0};
std::atomic<bool> g_start_aligned{false}, g_start_returned{false};
void start_entry() {
  alignas(16) volatile unsigned char probe[16] = {};  // the compiler trusts rsp to be aligned
  probe[0] = 1;
  g_start_local = reinterpret_cast<uintptr_t>(&probe[0]);
  g_start_aligned = reinterpret_cast<uintptr_t>(&probe[0]) % 16 == 0;
  g_start_steps = 1;
  swapcontext(sys(&g_fiber_ctx), sys(&g_main_ctx));
  g_start_steps = 2;
}  // returns: into start_returned
__attribute__((force_align_arg_pointer)) void start_returned() {
  g_start_returned = true;
  swapcontext(sys(&g_returned_ctx), sys(&g_main_ctx));
  __builtin_trap();  // never resumed
}
#endif

}  // namespace

int main() {
  harness::open("platform", std::format("ps4-recomp platform test, page size {}", sysconf(_SC_PAGESIZE)));
  info("signal numbers", std::format("SIGSEGV={} SIGBUS={} SIGUSR1={} SIGUSR2={} SIG_BLOCK={} SIG_UNBLOCK={} SIG_SETMASK={}",
                                     SIGSEGV, SIGBUS, SIGUSR1, SIGUSR2, SIG_BLOCK, SIG_UNBLOCK, SIG_SETMASK));

  struct sigaction sa{};
  sa.sa_handler = on_usr2;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGUSR2, &sa, nullptr);
  check("signal mask via sigprocmask", [] { return mask_round_trip(sigprocmask); });
  check("signal mask via pthread_sigmask", [] { return mask_round_trip(pthread_mask); });

  check("unnamed semaphore posted from a signal handler", [] {
    if (sem_init(&g_sem, 0, 0) != 0) return Result{false, std::format("sem_init errno {}", errno)};
    struct sigaction s{};
    s.sa_handler = on_usr1_post;
    sigemptyset(&s.sa_mask);
    sigaction(SIGUSR1, &s, nullptr);
    pthread_kill(pthread_self(), SIGUSR1);
    timespec deadline{};
    const int clock_rc = clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 2;
    int rc = sem_timedwait(&g_sem, &deadline);
    int err = rc ? errno : 0;
    // errno 22 (EINVAL) on the PS4 once: say what it was given, and whether the post landed at all.
    const int posted = rc ? sem_trywait(&g_sem) : 0;
    sem_destroy(&g_sem);
    return Result{rc == 0, rc == 0 ? "posted and received"
                                   : std::format("sem_timedwait errno {} (clock_gettime rc {}, deadline {}.{:09}"
                                                 ", sem_trywait afterwards rc {})",
                                                 err, clock_rc, long(deadline.tv_sec), long(deadline.tv_nsec), posted)};
  });

  check("thread_local destructors run at thread exit", [] {
    g_tls_dtors = 0;
    for (int i = 0; i < 4; ++i) std::thread([] { t_probe.touched = 1; }).join();
    return Result{g_tls_dtors == 4, std::format("{} of 4 destructors ran", int(g_tls_dtors))};
  });

  // ---- risky from here ----
  const size_t page_size = size_t(sysconf(_SC_PAGESIZE));
  void* page = mmap(nullptr, page_size, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (page == MAP_FAILED) {
    check("map a protected page", [] { return Result{false, std::format("mmap errno {}", errno)}; });
  } else {
    struct sigaction f{};
    f.sa_sigaction = on_fault;
    f.sa_flags = SA_SIGINFO;
    sigemptyset(&f.sa_mask);
    sigaction(SIGSEGV, &f, nullptr);
    sigaction(SIGBUS, &f, nullptr);
    harness::running("fault on a protected page (a crash here: the signal context layout is wrong)");
    check("fault: read context, redirect rip, resume (main thread)",
          [&] { return fault_once(static_cast<volatile int*>(page)); });
    info("protection fault signal", g_fault.signo == SIGBUS ? "SIGBUS" : g_fault.signo == SIGSEGV ? "SIGSEGV" : "other");
    harness::running("fault on another thread");
    check("fault: read context, redirect rip, resume (second thread)", [&] {
      Result r{false, "thread did not run"};
      std::thread([&] { r = fault_once(static_cast<volatile int*>(page)); }).join();
      return r;
    });
  }

  harness::running("fibers (a crash here: the ucontext layout is wrong)");
#if defined(__ORBIS__)
  // makecontext is only in Sony's libc, which is not linked: it takes over malloc, stdio and the
  // C++ runtime. The fiber backend uses StartContext instead, checked below.
  info("fiber: libc makecontext", "skipped on the PS4 (only Sony's libc has it)");
#else
  check("fiber: getcontext/makecontext/swapcontext there and back twice", [] {
    constexpr size_t kStack = 256 * 1024;
    std::vector<unsigned char> stack(kStack);
    std::memset(&g_fiber_ctx, 0, sizeof g_fiber_ctx);
    if (getcontext(sys(&g_fiber_ctx)) != 0) return Result{false, std::format("getcontext errno {}", errno)};
    g_fiber_ctx.uc_stack.ss_sp = stack.data();
    g_fiber_ctx.uc_stack.ss_size = kStack;
    g_fiber_ctx.uc_link = &g_main_ctx;
    makecontext(sys(&g_fiber_ctx), fiber_entry, 0);
    g_fiber_steps = 0;
    swapcontext(sys(&g_main_ctx), sys(&g_fiber_ctx));
    int first = g_fiber_steps;
    swapcontext(sys(&g_main_ctx), sys(&g_fiber_ctx));
    int second = g_fiber_steps;
    const auto lo = reinterpret_cast<uintptr_t>(stack.data()), local = uintptr_t(g_fiber_local);
    bool on_stack = local >= lo && local < lo + kStack;
    return Result{first == 1 && second == 2 && on_stack,
                  std::format("steps {} then {}, fiber ran on {} stack", first, second, on_stack ? "its own" : "the WRONG")};
  });
#endif

#if !PLATFORM_LINUX_CONTEXT
  check("fiber: StartContext (no makecontext) runs, aligns, switches and returns", [] {
    constexpr size_t kStack = 256 * 1024;
    std::vector<unsigned char> stack(kStack + 8);  // +8: an unaligned end, which StartContext rounds
    std::memset(&g_fiber_ctx, 0, sizeof g_fiber_ctx);
    if (getcontext(sys(&g_fiber_ctx)) != 0) return Result{false, std::format("getcontext errno {}", errno)};
    bsd::StartContext(&g_fiber_ctx, stack.data() + 3, kStack, start_entry, start_returned);
    g_start_steps = 0;
    swapcontext(sys(&g_main_ctx), sys(&g_fiber_ctx));
    int first = g_start_steps;
    swapcontext(sys(&g_main_ctx), sys(&g_fiber_ctx));  // runs to the end, returns, comes back
    int second = g_start_steps;
    const auto lo = reinterpret_cast<uintptr_t>(stack.data()), local = uintptr_t(g_start_local);
    bool on_stack = local >= lo && local < lo + kStack + 8;
    bool ok = first == 1 && second == 2 && on_stack && g_start_aligned && g_start_returned;
    return Result{ok, std::format("steps {} then {}, {} stack, local {}aligned, return {}reached", first,
                                  second, on_stack ? "own" : "WRONG", g_start_aligned ? "" : "MIS",
                                  g_start_returned ? "" : "NOT ")};
  });
#endif

  return harness::finish("platform test");
}
