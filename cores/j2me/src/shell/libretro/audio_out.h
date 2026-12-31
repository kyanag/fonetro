#ifndef J2ME_SHELL_LIBRETRO_AUDIO_OUT_H
#define J2ME_SHELL_LIBRETRO_AUDIO_OUT_H

#include "common/audio.h"

#include <stddef.h>
#include <stdint.h>

#define SM_LR_AUDIO_MAX_FRAMES 2048

typedef struct SmLibretroAudio {
    int fps;
    unsigned accumulator;
    int16_t mono[SM_LR_AUDIO_MAX_FRAMES];
    int16_t stereo[SM_LR_AUDIO_MAX_FRAMES * 2];
} SmLibretroAudio;

void sm_lr_audio_init(SmLibretroAudio *audio, int fps);

/* Pulls exactly one frontend frame worth of mono mixer output and duplicates
 * it to interleaved stereo.  Returns the sample-frame count and points
 * `*stereo` at the internal buffer. */
size_t sm_lr_audio_produce(SmLibretroAudio *audio, SmAudioMixer *mixer,
                           const int16_t **stereo);

#endif
