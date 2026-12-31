#ifndef J2ME_HAL_PLATFORM_WIN32_NET_H
#define J2ME_HAL_PLATFORM_WIN32_NET_H

#include "hal/net.h"

#include <stdbool.h>

/* Winsock-backed raw TCP client.  WSAStartup() is paired with
 * sm_win32_net_shutdown(). */
bool sm_win32_net_init(SmHalNet *net);
void sm_win32_net_shutdown(SmHalNet *net);

#endif
