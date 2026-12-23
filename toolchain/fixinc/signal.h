/* SPDX-License-Identifier: MIT
 *
 * Real-time signals on the FreeBSD-derived PS4 kernel start at 65, not musl's runtime Linux value.
 * The numbers themselves are fixed in bits/signal.h next to this file. Chain: this header ->
 * orbis-compat's signal.h (SA_* flag fixes) -> the SDK's signal.h.
 *
 * sigprocmask/pthread_sigmask "how" values are FreeBSD's too: the SDK's sigprocmask forwards to
 * libkernel's pthread_sigmask, which passes them to the kernel unchecked. With musl's 0/1/2,
 * SIG_BLOCK failed with EINVAL on hardware (FW 9.00), SIG_UNBLOCK would block and SIG_SETMASK
 * would unblock. Not fixable here: SDK libc objects compiled with musl's values (abort, system,
 * sighold, sigpause, posix_spawn) still pass the old numbers.
 */
#include_next <signal.h>

#ifndef _PS4_RECOMP_FIXINC_SIGNAL_H
#define _PS4_RECOMP_FIXINC_SIGNAL_H

#undef SIGRTMIN
#undef SIGRTMAX
#define SIGRTMIN 65
#define SIGRTMAX 126

#undef SIG_BLOCK
#undef SIG_UNBLOCK
#undef SIG_SETMASK
#define SIG_BLOCK 1
#define SIG_UNBLOCK 2
#define SIG_SETMASK 3

#endif
