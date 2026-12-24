/* SPDX-License-Identifier: MIT
 *
 * STREAMS (stropts.h) is Linux and System V; FreeBSD, and so the PS4, has none. The SDK ships the
 * header anyway, and its ioctl() declaration conflicts with sys/ioctl.h's (curl's if2ip.c includes
 * both). Failing here makes configure checks (check_include_file, HAVE_STROPTS_H) report it absent.
 */
#error "stropts.h: STREAMS does not exist on the PS4 (FreeBSD-derived kernel)"
