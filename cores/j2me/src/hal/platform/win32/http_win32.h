#ifndef J2ME_HAL_PLATFORM_WIN32_HTTP_WIN32_H
#define J2ME_HAL_PLATFORM_WIN32_HTTP_WIN32_H

#include "hal/http.h"

/* Fill a SmHalHttp with the WinHTTP-backed request/open_writer callbacks. */
void sm_win32_http_init(SmHalHttp *http);

#endif
