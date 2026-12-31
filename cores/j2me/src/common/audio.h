#ifndef J2ME_COMMON_AUDIO_H
#define J2ME_COMMON_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Portable software audio for the JSR-135 subset.
 *
 * Sources are decoded/rendered at a fixed mono s16 rate.  The host/device
 * output seam lives in hal/hal.h; this layer only produces samples. */

#define SM_AUDIO_RATE 22050

typedef struct SmAudioSource SmAudioSource;
typedef struct SmAudioMixer SmAudioMixer;

/* Content sniffing: MIDI (SMF) first, then RIFF/WAVE PCM.  Returns NULL for
 * undecodable data; callers use a silent player in that case. */
SmAudioSource *sm_audio_source_from_midi(const uint8_t *bytes, size_t length);
SmAudioSource *sm_audio_source_from_wave(const uint8_t *bytes, size_t length);
SmAudioSource *sm_audio_source_tone(int note, int duration_ms, int volume);

void sm_audio_source_free(SmAudioSource *source);
int64_t sm_audio_source_duration_us(const SmAudioSource *source);
int64_t sm_audio_source_position_us(const SmAudioSource *source);
bool sm_audio_source_ended(const SmAudioSource *source);
void sm_audio_source_set_loops(SmAudioSource *source, int loops);
int sm_audio_source_loops(const SmAudioSource *source);
void sm_audio_source_rewind(SmAudioSource *source);
void sm_audio_source_seek(SmAudioSource *source, int64_t micros);
bool sm_audio_source_is_midi(const SmAudioSource *source);
void sm_audio_source_set_channel_volume(SmAudioSource *source, int channel,
                                        float level);
/* Renders up to frames mono samples and returns the number written. */
int sm_audio_source_render(SmAudioSource *source, int16_t *out, int frames);

SmAudioMixer *sm_audio_mixer_create(void);
void sm_audio_mixer_destroy(SmAudioMixer *mixer);
void sm_audio_mixer_play(SmAudioMixer *mixer, SmAudioSource *source,
                         const void *owner, float gain, bool owned);
void sm_audio_mixer_stop(SmAudioMixer *mixer, const void *owner);
void sm_audio_mixer_set_gain(SmAudioMixer *mixer, const void *owner,
                             float gain);
void sm_audio_mixer_mix(SmAudioMixer *mixer, int16_t *out, int frames);
int sm_audio_mixer_voice_count(const SmAudioMixer *mixer);

#endif
