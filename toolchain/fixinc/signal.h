/* SPDX-License-Identifier: MIT
 *
 * Real-time signals on the FreeBSD-derived PS4 kernel start at 65, not musl's runtime Linux value.
 * The numbers themselves are fixed in bits/signal.h next to this file. Chain: this header ->
 * orbis-compat's signal.h (SA_* flag fixes) -> the SDK's signal.h.
 */
#include_next <signal.h>

#ifndef _PS4_RECOMP_FIXINC_SIGNAL_H
#define _PS4_RECOMP_FIXINC_SIGNAL_H

#undef SIGRTMIN
#undef SIGRTMAX
#define SIGRTMIN 65
#define SIGRTMAX 126

#endif
