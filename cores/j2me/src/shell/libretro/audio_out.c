#include "shell/libretro/audio_out.h"

#include <string.h>

void sm_lr_audio_init(SmLibretroAudio *audio, int fps)
{
    if (audio == NULL) {
        return;
    }
    memset(audio, 0, sizeof(*audio));
    audio->fps = fps > 0 ? fps : 60;
}

size_t sm_lr_audio_produce(SmLibretroAudio *audio, SmAudioMixer *mixer,
                           const int16_t **stereo)
{
    if (stereo != NULL) {
        *stereo = NULL;
    }
    if (audio == NULL) {
        return 0;
    }

    /* 22050 / 60 is not an integer.  Carry the remainder so the long-run
     * average is exact: 367, 368, 367, 368, ... at 60 fps. */
    audio->accumulator += SM_AUDIO_RATE;
    size_t frames = audio->accumulator / (unsigned)audio->fps;
    audio->accumulator %= (unsigned)audio->fps;
    if (frames > SM_LR_AUDIO_MAX_FRAMES) {
        frames = SM_LR_AUDIO_MAX_FRAMES;
    }

    if (mixer != NULL && frames > 0) {
        sm_audio_mixer_mix(mixer, audio->mono, (int)frames);
    } else if (frames > 0) {
        memset(audio->mono, 0, frames * sizeof(audio->mono[0]));
    }

    for (size_t i = 0; i < frames; i++) {
        int16_t sample = audio->mono[i];
        audio->stereo[i * 2] = sample;
        audio->stereo[i * 2 + 1] = sample;
    }
    if (stereo != NULL) {
        *stereo = audio->stereo;
    }
    return frames;
}
