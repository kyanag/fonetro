#ifndef _WIN32

#include "hal/platform/stub/stub.h"

#include "common/audio.h"
#include "hal/thread.h"

#include <stdint.h>

static bool stub_audio_init(void *ctx, int sample_rate)
{
    (void)ctx;
    (void)sample_rate;
    return false;
}

static size_t stub_audio_write(void *ctx, const int16_t *samples,
                               size_t frames)
{
    (void)ctx;
    (void)samples;
    if (frames == 0) {
        return 0;
    }
    sm_os_sleep_ms((uint32_t)((frames * 1000 + (SM_AUDIO_RATE - 1)) /
                              SM_AUDIO_RATE));
    return frames;
}

static void stub_audio_shutdown(void *ctx)
{
    (void)ctx;
}

void sm_stub_audio_init(SmHalAudio *audio)
{
    audio->ctx = NULL;
    audio->init = stub_audio_init;
    audio->write = stub_audio_write;
    audio->shutdown = stub_audio_shutdown;
}

#endif
