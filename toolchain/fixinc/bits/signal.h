/* SPDX-License-Identifier: MIT
 *
 * The PS4 kernel is FreeBSD-derived, but the OpenOrbis SDK's musl headers carry LINUX signal
 * numbers (SIGBUS 7, SIGUSR1 10, ...). raise(SIGUSR1) with the Linux value sends FreeBSD's SIGBUS.
 * Layered over the SDK header: everything else in it stays as is. orbis-compat already fixes the
 * SA_* flag values; this fixes the numbers. Unchanged between the two: 1-6, 8, 9, 11, 13-15, 21, 22,
 * 24-28.
 */
#include_next <bits/signal.h>

#ifndef _PS4_RECOMP_FIXINC_BITS_SIGNAL_H
#define _PS4_RECOMP_FIXINC_BITS_SIGNAL_H

#undef SIGBUS
#undef SIGUSR1
#undef SIGUSR2
#undef SIGCHLD
#undef SIGCONT
#undef SIGSTOP
#undef SIGTSTP
#undef SIGURG
#undef SIGIO
#undef SIGPOLL
#undef SIGSYS
#undef SIGSTKFLT
#undef SIGPWR
#undef SIGUNUSED

#define SIGEMT   7
#define SIGBUS   10
#define SIGSYS   12
#define SIGURG   16
#define SIGSTOP  17
#define SIGTSTP  18
#define SIGCONT  19
#define SIGCHLD  20
#define SIGIO    23
#define SIGPOLL  SIGIO
#define SIGINFO  29
#define SIGUSR1  30
#define SIGUSR2  31

#endif
