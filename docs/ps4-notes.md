# PS4 recomp notes

Read this before a new port or a long debug session. Each trap below cost at least one PS4 round
trip; the fix is already in a patch here, so a new port should not hit it again.

## Checklist before the first PS4 run

1. Every patch in `rexglue/patches/` applies strictly (`git apply`, as `apply-patches.sh` does) both
   to plain ReXGlue and after the game's own SDK patches. A hunk whose context lines the game's
   patches change fails only in the second order: anchor it on lines both trees share (fewer
   context lines are fine). Check both orders before committing a patch.
2. The codegen output was regenerated *after* the patches (the template in 0014 changes
   generated code; an old generated `*_pch.h` keeps the bug).
3. The eboot's last RW `LOAD` segment has `filesz == memsz` (`ps4-data-in-file.ld`; CI checks it).
4. The host suite passes (`tests/suite`), and the hardware suite passed once on the console.
5. Logging is rate-limited for anything that can repeat (0015) and a hang watchdog writes a
   thread dump (0013), so the first run gives a cause, not just a black screen.
6. Game files stay on the PC, USB or console. Nothing game-derived in git, CI or this repo.

## Traps

| Symptom on the PS4 | Cause | Fix |
|---|---|---|
| eboot refused, rtld `reloc_non_plt`, `PRX_INVALID_IMAGE` | RELATIVE relocations into `.bss` past the end of the file | `toolchain/ps4-data-in-file.ld` gives `.bss` file bytes |
| Guest time runs N times fast | `clock_getres` on FreeBSD is not 1 ns | 0006 |
| Wrong `fma` sign of zero | PS4 SDK libm | 0008 |
| Signal handler reads garbage registers | PS4 `ucontext` layout differs from FreeBSD (rip at byte 224) | 0010 |
| Commit at sub-page address fails / zeroes data | `mmap(MAP_FIXED)` commit path | 0011 (mprotect, whole 16 KiB pages) |
| "Unable to reserve the guest address space" | No `shm_open` on the PS4 | 0012: guest "file" on direct memory, 64 KiB chunks, mapped into every view |
| SIGSEGV in a libkernel mutex right after mapping | `MAP_FIXED` reserve overwrote memory already at 2^32 | 0012: `sceKernelVirtualQuery` first; the arena lands at 2^34 |
| Endless access violations on a 4 KiB guest heap | Heaps with pages smaller than 16 KiB never commit, only Protect | 0012: Protect also backs memory |
| Game waits forever on GPU progress, GPU idle | `0xE0000000` heap is mapped 4 KiB shifted on 16 KiB-page hosts but generated code added no shift on the PS4 | 0014 (runtime helper + codegen template; startup refuses a mismatch) |
| Log rotates away the start of the run | A retried faulting store logs forever | 0015 (first 10, then every 10000th, with host pc) |
| Gameplay loads, then `Failed to create a ... render target`, `Failed to allocate ... upload buffer memory`, `VK_ERROR_DEVICE_LOST` | The RADV driver's GPU arena is too small. Its default costs 1 GiB of direct memory (the Vulkan heaps it reports are twice that) | Set `ORBIS_ARENA_MIB` before the first Vulkan call (patch 0025/0027: 2048). It costs what it says: 2816 left 8 MiB for guest memory and stacks and broke boot. Halving rex's texture cache limits did not help |
| FIFO swapchain, yet the game runs at 80+ FPS | The RADV ORBIS WSI does not hold FIFO presents to vblank | Rex cvar `swap_rate_limit` (patch 0028) sleeps after each guest swap; PS4 default 60. Title screen went 80+ to about 62 |
| Game dies 1-2 min in, no error in its log; klog: `exception: 0xa0d0c007 (GPU_FAULT_SUBMITDONE_TIMEOUT_IN_RUN_ASYNC)`, "Async exception from GPU/system. No thread information." | The system watchdog: no `sceGnmSubmitDone` for too long. The WSI calls it per present only when `ORBIS_SUBMIT_DONE` is set (it was not until 0033), so likely this is the same gap as the Home close crash below. Seen only with the native renderer (shader pack present), while it built its pipeline libraries; the render thread most likely hangs on GPU work that never finishes | Not the SubmitDone gap: retested with 0033 on 2026-12-26 and it still dies (this time the console rebooted). The klog GPU status shows a real hang mid-draw: `GPU failed to become idle within 500 ms after submitDone`; CP, PA, SC, SPI, SX, VGT and the depth buffer units busy, CB and TA idle; then `submitDone() is not called for 45 seconds`. A converted shader or draw that never finishes on RADV ORBIS. Open; shelved. Workaround: rename the pack so the game runs Emulated. Find it with GoldHEN klog (`nc <ps4> 3232`): the crash header is the `#` block above the module list |
| Match load sits on the loading screen forever; log: `Thread creation: sceKernelAllocateDirectMemory (stack) failed`, then `Guest memory: no direct memory left`, then millions of `Unhandled guest access violation ... write of guest 0x00000000` | Direct memory (4608 MiB) is used up. Measured at the failure (patches 0029 census, 0030 caller table): GPU arena 2048, driver GARLIC surface backing outside the arena (`orbis_backing_map_locked`) 875, guest 774, SDK `__mmap` (anonymous mmap is served from direct memory) 512, thread stacks 16 MiB each, about 400. Flexible memory (250 MiB) sits unused | Fixed by 0031: PS4 thread stacks capped at 4 MiB (measured deepest use 156 KiB; stacks are zero filled and the census reports depth). A match then held 170 MiB free after 2.5 min. The 512 MiB is musl's heap (orbis-compat `orbis_mmap.cpp`, on direct memory on purpose: flexible overflowed before), so moving it is no free win. Further levers if needed: 1 MiB stacks, a smaller arena. `ORBIS_VRAM_GARLIC=0` puts surfaces back in the arena but the driver says it costs two thirds of the frame rate |
| Addresses from the PS4 do not symbolize, or name nonsense | The eboot is linked at 0 and loaded at 0x400000 | Subtract 0x400000, then `llvm-addr2line -f -C -e build-ps4/wweallstars` |
| Anything logged from inside a wrapped allocator hangs the game on a black screen before its log file exists | The SDK's libc and early init allocate before rex logging is up | Record into a fixed table in the wrapper; log the table later (0030) |
| `CreateThread failed`, `C0000017`, then null writes; `pthread_create` gives `0x80020023` (EAGAIN) with plenty of memory and only about 20 threads | Static TLS too big: libkernel refuses new threads once their TLS adds up past its limit. WWE had 69 KiB per thread, 64 KiB of it one `thread_local` buffer | Check `llvm-readelf -lW <eboot> \| grep TLS` (MemSiz). Keep big buffers off `thread_local` (heap, made on first use). Not the stack size, stack placement (0017), priority, affinity, the mapping count or a thread count: each was ruled out on hardware |
| Quitting shows CE-34878-0 (SIGSYS on exit) | An app may not end its own process: libkernel `_exit` is refused | 0032 wraps `_exit` (so `exit`, `_Exit`, `std::_Exit` too) to call `sceSystemServiceLoadExec("exit", nullptr)`, then waits. klog then shows `Exit spawn failed : 0x80aa001a ELF path=exit`, `onAppExit()`, `ProcessTerm()`: expected, the clean close. The app must also reach `_exit`: a headless UI has no native window, so a game's close-by-posting-WM_CLOSE never arrives; close rex's window (`Window::RequestClose`) instead |
| PS button > Close Application shows CE-34878-0; klog: `Can't suspend pid:N. submitDone() is not called`, `exception: 0xa0d0c00a (CPU_FAULT_SUBMITDONE_TIMEOUT_IN_SUSPEND_ASYNC)` | The system suspends an app before closing it, and suspend needs `sceGnmSubmitDone`. The RADV ORBIS WSI calls it per present only when env `ORBIS_SUBMIT_DONE` is set | 0033 sets `ORBIS_SUBMIT_DONE=1` (not overriding a user value) beside `ORBIS_ARENA_MIB`. Verified: suspend took 110 ms (was 8.6 s and a crash), then `ProcessTerm()`, `onAppExit()`, no dialog |
| GoldHEN FTP (port 2121) stops answering right after a check like `nc -z <ps4> 2121`; toggling it off in GoldHEN > Servers Settings will not turn it back on | Unknown. It died right after an `nc -z` check twice, after a game crash once, and once mid-session during plain `curl` list/download (no probe), so `nc -z` is at most one trigger | Check with a real FTP command (`curl --list-only ftp://<ps4>:2121/`), not `nc -z`. Do not toggle FTP off; once dead, only a reboot brings it back. Batch FTP work right after a reboot |
| One frame per thread in a stack dump | libunwind from signal context on the PS4 | 0013 scans the stack for text addresses |

## Debugging kit

- **Hang watchdog + thread dump (0013):** `rex::thread::DumpThreadStacks(fd, wait)` signals every
  registered thread (SIGPROF) and writes each thread's pcs. Pair it with an app watchdog that
  dumps when the log folder stops changing. Symbolize on the PC with the eboot's load bias
  (`0x400000` on the PS4: link address + bias = runtime address).
- **Clock check:** read `Clock::QueryHostTickCount` / `QueryGuestTickCount` 100 ms apart; guest
  ticks at 50 MHz should move about 5,000,000.
- **Fault pc (0015):** `MMIOHandler::fault_pc()` gives the host pc of the fault being handled.
- **GPU waits:** `WAIT_REG_MEM` warns once after 5 s (0013), so a GPU-side stall shows in the log.
- **Compare with Linux headless:** run the same build on Linux with the same cvars
  (`--gpu_plugin=xenos`). If Linux passes the point where the PS4 stops, the cause is
  PS4-specific: page size (16 KiB), memory pools, signals, or missing syscalls.

## Workflow traps

- The PS4's FTP server dies when an app crashes; GoldHEN klog is on port 3232 (`nc <ps4> 3232`).
- WSL kills background (`nohup`) jobs when the SSH session ends: hold long builds open from the
  client side.
- Over SSH into WSL, run script files; inline `bash -c` with spaces or parentheses in paths breaks.
- ninja does not relink when only a linker script changes: delete the binary first.
- A full codegen-header change rebuilds every generated file (long); SDK-only changes are quick.
