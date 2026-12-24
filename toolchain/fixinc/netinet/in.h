/* SPDX-License-Identifier: MIT
 *
 * IP_BIND_ADDRESS_NO_PORT is a Linux socket option (24). The SDK's netinet/in.h defines it, but on
 * the PS4's FreeBSD-derived kernel IPPROTO_IP option 24 is IP_BINDANY, a different option. Code
 * that sets it under #ifdef (curl's cf-socket.c) would ask for the wrong thing, so it is removed.
 * The rest of the SDK's socket constants are FreeBSD's (SOL_SOCKET 0xffff, SO_REUSEADDR 4).
 */
#include_next <netinet/in.h>

#undef IP_BIND_ADDRESS_NO_PORT
