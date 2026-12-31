#ifndef _WIN32

#include "hal/platform/stub/stub.h"

#include <stddef.h>
#include <stdio.h>

static bool stub_display_init(void *ctx, const SmDisplayInfo *info,
                              char *errbuf, size_t errcap)
{
    (void)ctx;
    (void)info;
    (void)snprintf(errbuf, errcap,
                   "stub profile has no display (--window unavailable)");
    return false;
}

static bool stub_display_present(void *ctx, const uint32_t *argb,
                                 const SmRect *dirty)
{
    (void)ctx;
    (void)argb;
    (void)dirty;
    return false;
}

static void stub_display_shutdown(void *ctx)
{
    (void)ctx;
}

static bool stub_input_start(void *ctx, SmInputPushFn push, void *user,
                             char *errbuf, size_t errcap)
{
    (void)ctx;
    (void)push;
    (void)user;
    (void)snprintf(errbuf, errcap,
                   "stub profile has no input source (--window unavailable)");
    return false;
}

static void stub_input_stop(void *ctx)
{
    (void)ctx;
}

void sm_stub_display_init(SmHalDisplay *display)
{
    display->ctx = NULL;
    display->init = stub_display_init;
    display->present = stub_display_present;
    display->shutdown = stub_display_shutdown;
}

void sm_stub_input_init(SmHalInput *input)
{
    input->ctx = NULL;
    input->start = stub_input_start;
    input->stop = stub_input_stop;
}

#endif
