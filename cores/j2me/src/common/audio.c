#include "common/audio.h"

#include "hal/thread.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SM_MIDI_MAX_VOICES 32
#define SM_TONE_PI 3.14159265358979323846

typedef enum SmAudioKind {
    SM_AUDIO_SAMPLE = 0,
    SM_AUDIO_MIDI = 1
} SmAudioKind;

typedef struct SmMidiEvent {
    int64_t sample;
    uint8_t status;
    uint8_t data1;
    uint8_t data2;
} SmMidiEvent;

typedef struct SmMidiVoice {
    bool active;
    bool releasing;
    bool percussion;
    int channel;
    int key;
    float phase;
    float freq;
    float level;
    float current;
    float attack_step;
    float release_step;
} SmMidiVoice;

struct SmAudioSource {
    SmOsMutex *lock;
    SmAudioKind kind;
    int loops;
    int remaining;
    bool ended;
    int64_t duration_us;
    union {
        struct {
            int16_t *samples;
            uint32_t count;
            uint32_t position;
        } sample;
        struct {
            SmMidiEvent *events;
            uint32_t count;
            uint32_t cursor;
            int64_t sample_position;
            int64_t duration_samples;
            SmMidiVoice voices[SM_MIDI_MAX_VOICES];
            float channel_volume[16];
            float channel_expression[16];
            uint32_t noise;
            bool final_tail;
        } midi;
    } u;
};

typedef struct SmAudioVoice {
    SmAudioSource *source;
    const void *owner;
    float gain;
    bool owned;
} SmAudioVoice;

static void midi_apply(SmAudioSource *source, const SmMidiEvent *event);
static int64_t midi_us_to_samples(int64_t micros);

struct SmAudioMixer {
    SmOsMutex *lock;
    SmAudioVoice voices[16];
    int count;
};

static bool audio_lock(SmAudioSource *source)
{
    if (source == NULL || source->lock == NULL) {
        return false;
    }
    sm_os_mutex_lock(source->lock);
    return true;
}

static void audio_unlock(SmAudioSource *source)
{
    if (source != NULL && source->lock != NULL) {
        sm_os_mutex_unlock(source->lock);
    }
}

static uint16_t read_u16le(const uint8_t *b)
{
    return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}

static uint32_t read_u32le(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static uint16_t read_u16be(const uint8_t *b)
{
    return (uint16_t)(((uint16_t)b[0] << 8) | (uint16_t)b[1]);
}

static uint32_t read_u32be(const uint8_t *b)
{
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
           ((uint32_t)b[2] << 8) | (uint32_t)b[3];
}

static bool tag_is(const uint8_t *bytes, size_t length, size_t at,
                   const char *tag)
{
    return at + 4 <= length && memcmp(bytes + at, tag, 4) == 0;
}

/* -------------------------------------------------------------------------
 * Source lifetime and shared operations
 * ---------------------------------------------------------------------- */

static SmAudioSource *source_new(SmAudioKind kind)
{
    SmAudioSource *source = (SmAudioSource *)calloc(1, sizeof(*source));
    if (source == NULL) {
        return NULL;
    }
    source->lock = sm_os_mutex_create();
    if (source->lock == NULL) {
        free(source);
        return NULL;
    }
    source->kind = kind;
    source->loops = 1;
    source->remaining = 1;
    return source;
}

void sm_audio_source_free(SmAudioSource *source)
{
    if (source == NULL) {
        return;
    }
    if (source->kind == SM_AUDIO_SAMPLE) {
        free(source->u.sample.samples);
    } else {
        free(source->u.midi.events);
    }
    sm_os_mutex_destroy(source->lock);
    free(source);
}

int64_t sm_audio_source_duration_us(const SmAudioSource *source)
{
    return source != NULL ? source->duration_us : -1;
}

int64_t sm_audio_source_position_us(const SmAudioSource *source)
{
    if (source == NULL) {
        return 0;
    }
    if (!audio_lock((SmAudioSource *)source)) {
        return 0;
    }
    int64_t position = 0;
    if (source->kind == SM_AUDIO_SAMPLE) {
        position = (int64_t)source->u.sample.position * 1000000LL /
                   SM_AUDIO_RATE;
    } else {
        int64_t at = source->u.midi.sample_position;
        if (at > source->u.midi.duration_samples) {
            at = source->u.midi.duration_samples;
        }
        position = at * 1000000LL / SM_AUDIO_RATE;
    }
    audio_unlock((SmAudioSource *)source);
    return position;
}

bool sm_audio_source_ended(const SmAudioSource *source)
{
    if (source == NULL) {
        return true;
    }
    if (!audio_lock((SmAudioSource *)source)) {
        return true;
    }
    bool ended = source->ended;
    audio_unlock((SmAudioSource *)source);
    return ended;
}

void sm_audio_source_set_loops(SmAudioSource *source, int loops)
{
    if (source == NULL || !audio_lock(source)) {
        return;
    }
    source->loops = loops < 0 ? -1 : (loops < 1 ? 1 : loops);
    source->remaining = source->loops;
    audio_unlock(source);
}

int sm_audio_source_loops(const SmAudioSource *source)
{
    return source != NULL ? source->loops : 1;
}

void sm_audio_source_rewind(SmAudioSource *source)
{
    if (source == NULL || !audio_lock(source)) {
        return;
    }
    source->ended = false;
    source->remaining = source->loops;
    if (source->kind == SM_AUDIO_SAMPLE) {
        source->u.sample.position = 0;
    } else {
        source->u.midi.sample_position = 0;
        source->u.midi.cursor = 0;
        source->u.midi.final_tail = false;
        memset(source->u.midi.voices, 0, sizeof(source->u.midi.voices));
        for (int i = 0; i < 16; i++) {
            source->u.midi.channel_volume[i] = 100.0f / 127.0f;
            source->u.midi.channel_expression[i] = 1.0f;
        }
    }
    audio_unlock(source);
}

void sm_audio_source_seek(SmAudioSource *source, int64_t micros)
{
    if (source == NULL || !audio_lock(source)) {
        return;
    }
    if (source->kind == SM_AUDIO_SAMPLE) {
        int64_t at = micros * SM_AUDIO_RATE / 1000000LL;
        if (at < 0) {
            at = 0;
        }
        if (at > (int64_t)source->u.sample.count) {
            at = source->u.sample.count;
        }
        source->u.sample.position = (uint32_t)at;
        source->ended = false;
        source->remaining = source->loops;
    } else {
        int64_t at = midi_us_to_samples(micros);
        if (at < 0) {
            at = 0;
        }
        if (at > source->u.midi.duration_samples) {
            at = source->u.midi.duration_samples;
        }
        source->u.midi.sample_position = at;
        source->u.midi.cursor = 0;
        source->u.midi.final_tail = false;
        source->ended = false;
        source->remaining = source->loops;
        memset(source->u.midi.voices, 0, sizeof(source->u.midi.voices));
        while (source->u.midi.cursor < source->u.midi.count &&
               source->u.midi.events[source->u.midi.cursor].sample <= at) {
            midi_apply(source,
                       &source->u.midi.events[source->u.midi.cursor]);
            source->u.midi.cursor++;
        }
    }
    audio_unlock(source);
}

bool sm_audio_source_is_midi(const SmAudioSource *source)
{
    return source != NULL && source->kind == SM_AUDIO_MIDI;
}

void sm_audio_source_set_channel_volume(SmAudioSource *source, int channel,
                                        float level)
{
    if (source == NULL || source->kind != SM_AUDIO_MIDI ||
        channel < 0 || channel >= 16 || !audio_lock(source)) {
        return;
    }
    if (level < 0.0f) {
        level = 0.0f;
    }
    if (level > 1.0f) {
        level = 1.0f;
    }
    source->u.midi.channel_volume[channel] = level;
    audio_unlock(source);
}

/* -------------------------------------------------------------------------
 * Sample / tone source
 * ---------------------------------------------------------------------- */

static int sample_render_locked(SmAudioSource *source, int16_t *out,
                                int frames)
{
    int written = 0;
    while (written < frames && !source->ended) {
        uint32_t available = source->u.sample.count -
                             source->u.sample.position;
        int take = frames - written;
        if ((uint32_t)take > available) {
            take = (int)available;
        }
        if (take > 0) {
            memcpy(out + written,
                   source->u.sample.samples + source->u.sample.position,
                   (size_t)take * sizeof(int16_t));
            source->u.sample.position += (uint32_t)take;
            written += take;
        }
        if (source->u.sample.position >= source->u.sample.count) {
            if (source->remaining < 0 || --source->remaining > 0) {
                source->u.sample.position = 0;
            } else {
                source->ended = true;
            }
        }
        if (available == 0 && take == 0) {
            break;
        }
    }
    return written;
}

static int64_t midi_tick_to_us(int64_t tick, int division,
                               const int64_t *tempo_ticks,
                               const int32_t *tempo_values,
                               size_t tempo_count)
{
    int64_t micros = 0;
    int64_t segment_start = 0;
    int32_t tempo = 500000;
    for (size_t i = 0; i < tempo_count; i++) {
        int64_t next = i + 1 < tempo_count ? tempo_ticks[i + 1] : INT64_MAX;
        tempo = tempo_values[i];
        int64_t stop = tick < next ? tick : next;
        if (stop > segment_start) {
            micros += (stop - segment_start) * (int64_t)tempo / division;
        }
        segment_start = stop;
        if (stop >= tick) {
            break;
        }
    }
    return micros;
}

static int64_t midi_us_to_samples(int64_t micros)
{
    if (micros <= 0) {
        return 0;
    }
    int64_t samples = micros / 1000000LL * SM_AUDIO_RATE +
                      micros % 1000000LL * SM_AUDIO_RATE / 1000000LL;
    if (samples > INT32_MAX) {
        samples = INT32_MAX;
    }
    return samples;
}

static void midi_reset_channels(SmAudioSource *source)
{
    for (int i = 0; i < 16; i++) {
        source->u.midi.channel_volume[i] = 100.0f / 127.0f;
        source->u.midi.channel_expression[i] = 1.0f;
    }
}

static void midi_apply(SmAudioSource *source, const SmMidiEvent *event)
{
    uint8_t kind = (uint8_t)(event->status & 0xF0);
    int channel = event->status & 0x0F;
    switch (kind) {
    case 0x90:
        if (event->data2 == 0) {
            for (int i = 0; i < SM_MIDI_MAX_VOICES; i++) {
                if (source->u.midi.voices[i].active &&
                    source->u.midi.voices[i].channel == channel &&
                    source->u.midi.voices[i].key == event->data1) {
                    source->u.midi.voices[i].releasing = true;
                }
            }
        } else {
            for (int i = 0; i < SM_MIDI_MAX_VOICES; i++) {
                if (source->u.midi.voices[i].active &&
                    source->u.midi.voices[i].channel == channel &&
                    source->u.midi.voices[i].key == event->data1) {
                    source->u.midi.voices[i].releasing = true;
                }
            }
            int slot = -1;
            for (int i = 0; i < SM_MIDI_MAX_VOICES; i++) {
                if (!source->u.midi.voices[i].active) {
                    slot = i;
                    break;
                }
                if (source->u.midi.voices[i].releasing &&
                    (slot < 0 || source->u.midi.voices[i].current <
                                       source->u.midi.voices[slot].current)) {
                    slot = i;
                }
            }
            if (slot < 0) {
                slot = 0;
            }
            SmMidiVoice *voice = &source->u.midi.voices[slot];
            bool percussion = channel == 9;
            float level = (float)event->data2 / 127.0f *
                          source->u.midi.channel_volume[channel] *
                          source->u.midi.channel_expression[channel] * 0.33f;
            memset(voice, 0, sizeof(*voice));
            voice->active = true;
            voice->releasing = percussion;
            voice->percussion = percussion;
            voice->channel = channel;
            voice->key = event->data1;
            voice->freq = percussion
                              ? 0.0f
                              : (float)(440.0 * pow(2.0,
                                                   (event->data1 - 69) / 12.0));
            voice->level = level;
            voice->current = percussion ? level : 0.0f;
            voice->attack_step =
                percussion ? 1.0f : level / (0.003f * SM_AUDIO_RATE);
            voice->release_step =
                percussion ? level / (0.080f * SM_AUDIO_RATE)
                           : level / (0.030f * SM_AUDIO_RATE);
        }
        break;
    case 0x80:
        for (int i = 0; i < SM_MIDI_MAX_VOICES; i++) {
            if (source->u.midi.voices[i].active &&
                source->u.midi.voices[i].channel == channel &&
                source->u.midi.voices[i].key == event->data1) {
                source->u.midi.voices[i].releasing = true;
            }
        }
        break;
    case 0xB0:
        if (event->data1 == 7) {
            source->u.midi.channel_volume[channel] =
                (float)event->data2 / 127.0f;
        } else if (event->data1 == 11) {
            source->u.midi.channel_expression[channel] =
                (float)event->data2 / 127.0f;
        } else if (event->data1 == 120 || event->data1 == 123) {
            for (int i = 0; i < SM_MIDI_MAX_VOICES; i++) {
                if (source->u.midi.voices[i].active &&
                    source->u.midi.voices[i].channel == channel) {
                    source->u.midi.voices[i].releasing = true;
                }
            }
        }
        break;
    default:
        break;
    }
}

static bool midi_all_released(const SmAudioSource *source)
{
    for (int i = 0; i < SM_MIDI_MAX_VOICES; i++) {
        if (source->u.midi.voices[i].active) {
            return false;
        }
    }
    return true;
}

static void midi_render_voices(SmAudioSource *source, int16_t *out,
                               int frames)
{
    const float two_pi = 6.28318530717958647692f;
    for (int i = 0; i < frames; i++) {
        float mix = 0.0f;
        for (int v = 0; v < SM_MIDI_MAX_VOICES; v++) {
            SmMidiVoice *voice = &source->u.midi.voices[v];
            if (!voice->active) {
                continue;
            }
            voice->current += voice->releasing ? -voice->release_step
                                               : voice->attack_step;
            if (voice->current <= 0.0f) {
                if (voice->releasing) {
                    voice->active = false;
                    continue;
                }
                voice->current = voice->level;
            } else if (!voice->releasing && voice->current > voice->level) {
                voice->current = voice->level;
            }
            if (voice->percussion) {
                source->u.midi.noise =
                    source->u.midi.noise * 1103515245u + 12345u;
                float noise =
                    (float)((source->u.midi.noise >> 16) & 0x7FFF) /
                        32767.0f * 2.0f - 1.0f;
                mix += noise * voice->current;
            } else {
                float phase = voice->phase;
                mix += (sinf(phase) + 0.35f * sinf(2.0f * phase) +
                        0.15f * sinf(3.0f * phase)) *
                       0.6f * voice->current;
                voice->phase += voice->freq * two_pi / SM_AUDIO_RATE;
                if (voice->phase > two_pi) {
                    voice->phase -= two_pi;
                }
            }
        }
        float value = mix * 32767.0f;
        if (value > 32767.0f) {
            value = 32767.0f;
        }
        if (value < -32768.0f) {
            value = -32768.0f;
        }
        out[i] = (int16_t)value;
    }
}

static int midi_render_locked(SmAudioSource *source, int16_t *out,
                              int frames)
{
    int written = 0;
    while (written < frames && !source->ended) {
        int64_t boundary = source->u.midi.duration_samples;
        if (boundary <= 0) {
            source->ended = true;
            break;
        }
        int64_t target = source->u.midi.final_tail
                             ? INT64_MAX
                             : boundary;
        if (!source->u.midi.final_tail &&
            source->u.midi.cursor < source->u.midi.count) {
            int64_t next =
                source->u.midi.events[source->u.midi.cursor].sample;
            if (next < target) {
                target = next;
            }
        }
        int chunk = frames - written;
        if (target <= source->u.midi.sample_position) {
            chunk = 0;
        } else if (target - source->u.midi.sample_position < chunk) {
            chunk = (int)(target - source->u.midi.sample_position);
        }
        if (chunk > 0) {
            midi_render_voices(source, out + written, chunk);
            source->u.midi.sample_position += chunk;
            written += chunk;
        }
        while (source->u.midi.cursor < source->u.midi.count &&
               source->u.midi.events[source->u.midi.cursor].sample <=
                   source->u.midi.sample_position) {
            midi_apply(source,
                       &source->u.midi.events[source->u.midi.cursor]);
            source->u.midi.cursor++;
        }
        if (!source->u.midi.final_tail &&
            source->u.midi.sample_position >= boundary &&
            source->u.midi.cursor >= source->u.midi.count) {
            if (source->remaining < 0 || --source->remaining > 0) {
                source->u.midi.sample_position = 0;
                source->u.midi.cursor = 0;
            } else {
                source->u.midi.final_tail = true;
            }
        }
        if (source->u.midi.final_tail && midi_all_released(source)) {
            source->ended = true;
        }

    }
    return written;
}

int sm_audio_source_render(SmAudioSource *source, int16_t *out, int frames)
{
    if (source == NULL || out == NULL || frames <= 0 ||
        !audio_lock(source)) {
        return 0;
    }
    int written = source->kind == SM_AUDIO_SAMPLE
                      ? sample_render_locked(source, out, frames)
                      : midi_render_locked(source, out, frames);
    audio_unlock(source);
    return written;
}

/* -------------------------------------------------------------------------
 * RIFF/WAVE PCM decoding
 * ---------------------------------------------------------------------- */

static SmAudioSource *source_from_samples(int16_t *samples, uint32_t count)
{
    SmAudioSource *source = source_new(SM_AUDIO_SAMPLE);
    if (source == NULL) {
        free(samples);
        return NULL;
    }
    source->u.sample.samples = samples;
    source->u.sample.count = count;
    source->duration_us =
        (int64_t)count * 1000000LL / SM_AUDIO_RATE;
    return source;
}

SmAudioSource *sm_audio_source_from_wave(const uint8_t *bytes, size_t length)
{
    if (bytes == NULL || length < 44 || !tag_is(bytes, length, 0, "RIFF") ||
        !tag_is(bytes, length, 8, "WAVE")) {
        return NULL;
    }
    int channels = 0;
    int rate = 0;
    int bits = 0;
    const uint8_t *data = NULL;
    uint32_t data_size = 0;
    size_t at = 12;
    while (at + 8 <= length) {
        uint32_t size = read_u32le(bytes + at + 4);
        size_t body = at + 8;
        if (tag_is(bytes, length, at, "fmt ") && size >= 16 &&
            body + 16 <= length) {
            if (read_u16le(bytes + body) != 1) {
                return NULL;
            }
            channels = read_u16le(bytes + body + 2);
            rate = (int)read_u32le(bytes + body + 4);
            bits = read_u16le(bytes + body + 14);
        } else if (tag_is(bytes, length, at, "data") &&
                   body + size <= length) {
            data = bytes + body;
            data_size = size;
        }
        if (size > length - body) {
            break;
        }
        at = body + size + (size & 1u);
    }
    if (data == NULL || channels <= 0 || channels > 2 ||
        rate <= 0 || (bits != 8 && bits != 16)) {
        return NULL;
    }
    int frame_bytes = channels * (bits / 8);
    if (frame_bytes <= 0) {
        return NULL;
    }
    uint32_t frames = data_size / (uint32_t)frame_bytes;
    if (frames == 0) {
        return NULL;
    }
    int16_t *decoded = (int16_t *)malloc((size_t)frames * sizeof(int16_t));
    if (decoded == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < frames; i++) {
        int sum = 0;
        for (int c = 0; c < channels; c++) {
            size_t p = (size_t)i * (size_t)frame_bytes +
                       (size_t)c * (size_t)(bits / 8);
            sum += bits == 16
                       ? (int16_t)read_u16le(data + p)
                       : ((int)data[p] - 128) << 8;
        }
        decoded[i] = (int16_t)(sum / channels);
    }
    if (rate == SM_AUDIO_RATE) {
        return source_from_samples(decoded, frames);
    }
    uint32_t out_count =
        (uint32_t)((int64_t)frames * SM_AUDIO_RATE / rate);
    if (out_count == 0) {
        out_count = 1;
    }
    int16_t *resampled =
        (int16_t *)malloc((size_t)out_count * sizeof(int16_t));
    if (resampled == NULL) {
        free(decoded);
        return NULL;
    }
    double step = frames > 1 ? (double)(frames - 1) / (out_count - 1) : 0.0;
    for (uint32_t i = 0; i < out_count; i++) {
        double at_pos = i * step;
        uint32_t lo = (uint32_t)at_pos;
        uint32_t hi = lo + 1 < frames ? lo + 1 : frames - 1;
        double frac = at_pos - lo;
        resampled[i] = (int16_t)(decoded[lo] +
                                 (decoded[hi] - decoded[lo]) * frac);
    }
    free(decoded);
    return source_from_samples(resampled, out_count);
}

/* -------------------------------------------------------------------------
 * SMF parsing
 * ---------------------------------------------------------------------- */

typedef struct RawMidiEvent {
    int64_t tick;
    uint8_t status;
    uint8_t data1;
    uint8_t data2;
} RawMidiEvent;

typedef struct MidiTempo {
    int64_t tick;
    int32_t micros_per_qn;
} MidiTempo;

static bool grow(void **ptr, size_t *capacity, size_t count,
                 size_t element_size)
{
    if (count < *capacity) {
        return true;
    }
    size_t next = *capacity == 0 ? 64 : *capacity * 2;
    void *grown = realloc(*ptr, next * element_size);
    if (grown == NULL) {
        return false;
    }
    *ptr = grown;
    *capacity = next;
    return true;
}

static bool read_vlq(const uint8_t *bytes, size_t length, size_t *at,
                     int64_t *value)
{
    int64_t result = 0;
    for (int i = 0; i < 4 && *at < length; i++) {
        uint8_t next = bytes[(*at)++];
        result = (result << 7) | (int64_t)(next & 0x7F);
        if ((next & 0x80u) == 0) {
            *value = result;
            return true;
        }
    }
    return false;
}

static bool raw_push(RawMidiEvent **events, size_t *count, size_t *capacity,
                     RawMidiEvent event)
{
    if (!grow((void **)events, capacity, *count, sizeof(**events))) {
        return false;
    }
    (*events)[(*count)++] = event;
    return true;
}

static bool tempo_push(MidiTempo **tempos, size_t *count, size_t *capacity,
                       MidiTempo tempo)
{
    if (!grow((void **)tempos, capacity, *count, sizeof(**tempos))) {
        return false;
    }
    (*tempos)[(*count)++] = tempo;
    return true;
}

static bool parse_track(const uint8_t *bytes, size_t at, size_t end,
                        RawMidiEvent **events, size_t *event_count,
                        size_t *event_capacity, MidiTempo **tempos,
                        size_t *tempo_count, size_t *tempo_capacity,
                        int64_t *max_tick)
{
    int64_t tick = 0;
    uint8_t running = 0;
    while (at < end) {
        int64_t delta = 0;
        if (!read_vlq(bytes, end, &at, &delta)) {
            break;
        }
        tick += delta;
        if (tick > *max_tick) {
            *max_tick = tick;
        }
        if (at >= end) {
            break;
        }
        uint8_t status = bytes[at];
        if (status >= 0x80u) {
            at++;
            if (status < 0xF0u) {
                running = status;
            }
        } else {
            if (running == 0) {
                break;
            }
            status = running;
        }
        if (status == 0xFFu) {
            if (at >= end) {
                break;
            }
            uint8_t type = bytes[at++];
            int64_t length = 0;
            if (!read_vlq(bytes, end, &at, &length) || length < 0 ||
                (uint64_t)length > end - at) {
                break;
            }
            if (type == 0x51 && length == 3) {
                MidiTempo tempo;
                tempo.tick = tick;
                tempo.micros_per_qn =
                    ((int32_t)bytes[at] << 16) |
                    ((int32_t)bytes[at + 1] << 8) | bytes[at + 2];
                if (!tempo_push(tempos, tempo_count, tempo_capacity,
                                tempo)) {
                    return false;
                }
            }
            at += (size_t)length;
            if (type == 0x2F) {
                break;
            }
        } else if (status == 0xF0u || status == 0xF7u) {
            int64_t length = 0;
            if (!read_vlq(bytes, end, &at, &length) || length < 0 ||
                (uint64_t)length > end - at) {
                break;
            }
            at += (size_t)length;
        } else {
            uint8_t kind = (uint8_t)(status & 0xF0u);
            int data_bytes = (kind == 0xC0u || kind == 0xD0u) ? 1 : 2;
            if ((size_t)data_bytes > end - at) {
                break;
            }
            uint8_t d1 = bytes[at++];
            uint8_t d2 = data_bytes == 2 ? bytes[at++] : 0;
            if (kind == 0x90u && d2 == 0) {
                kind = 0x80u;
            }
            if (kind == 0x80u || kind == 0x90u || kind == 0xB0u ||
                kind == 0xC0u) {
                RawMidiEvent event;
                event.tick = tick;
                event.status = (uint8_t)(kind | (status & 0x0Fu));
                event.data1 = d1;
                event.data2 = d2;
                if (!raw_push(events, event_count, event_capacity, event)) {
                    return false;
                }
            }
        }
    }
    return true;
}

static int compare_tempo(const void *a, const void *b)
{
    const MidiTempo *ta = (const MidiTempo *)a;
    const MidiTempo *tb = (const MidiTempo *)b;
    if (ta->tick < tb->tick) {
        return -1;
    }
    if (ta->tick > tb->tick) {
        return 1;
    }
    return 0;
}

static int compare_event(const void *a, const void *b)
{
    const SmMidiEvent *ea = (const SmMidiEvent *)a;
    const SmMidiEvent *eb = (const SmMidiEvent *)b;
    if (ea->sample < eb->sample) {
        return -1;
    }
    if (ea->sample > eb->sample) {
        return 1;
    }
    return 0;
}

SmAudioSource *sm_audio_source_from_midi(const uint8_t *bytes, size_t length)
{
    if (bytes == NULL || length < 14 || !tag_is(bytes, length, 0, "MThd")) {
        return NULL;
    }
    int header_length = (int)read_u32be(bytes + 4);
    int format = read_u16be(bytes + 8);
    int tracks = read_u16be(bytes + 10);
    int division = read_u16be(bytes + 12);
    if (header_length < 6 || tracks <= 0 || format > 2 || division == 0 ||
        (division & 0x8000) != 0 || (size_t)(8 + header_length) > length) {
        return NULL;
    }
    RawMidiEvent *raw = NULL;
    size_t raw_count = 0;
    size_t raw_capacity = 0;
    MidiTempo *tempos = NULL;
    size_t tempo_count = 0;
    size_t tempo_capacity = 0;
    MidiTempo initial = {0, 500000};
    if (!tempo_push(&tempos, &tempo_count, &tempo_capacity, initial)) {
        return NULL;
    }
    int64_t max_tick = 0;
    size_t at = (size_t)8 + (size_t)header_length;
    for (int t = 0; t < tracks && at + 8 <= length; t++) {
        if (!tag_is(bytes, length, at, "MTrk")) {
            break;
        }
        uint32_t track_length = read_u32be(bytes + at + 4);
        size_t end = at + 8 + track_length;
        if (end > length) {
            end = length;
        }
        if (!parse_track(bytes, at + 8, end, &raw, &raw_count,
                         &raw_capacity, &tempos, &tempo_count,
                         &tempo_capacity, &max_tick)) {
            free(raw);
            free(tempos);
            return NULL;
        }
        at = end;
    }
    if (raw_count == 0) {
        free(raw);
        free(tempos);
        return NULL;
    }
    qsort(tempos, tempo_count, sizeof(*tempos), compare_tempo);
    int64_t *tempo_ticks = (int64_t *)malloc(tempo_count * sizeof(int64_t));
    int32_t *tempo_values = (int32_t *)malloc(tempo_count * sizeof(int32_t));
    if (tempo_ticks == NULL || tempo_values == NULL) {
        free(raw);
        free(tempos);
        free(tempo_ticks);
        free(tempo_values);
        return NULL;
    }
    for (size_t i = 0; i < tempo_count; i++) {
        tempo_ticks[i] = tempos[i].tick;
        tempo_values[i] = tempos[i].micros_per_qn;
    }
    SmMidiEvent *events =
        (SmMidiEvent *)malloc(raw_count * sizeof(*events));
    if (events == NULL) {
        free(raw);
        free(tempos);
        free(tempo_ticks);
        free(tempo_values);
        return NULL;
    }
    for (size_t i = 0; i < raw_count; i++) {
        int64_t micros = midi_tick_to_us(raw[i].tick, division, tempo_ticks,
                                         tempo_values, tempo_count);
        events[i].sample = midi_us_to_samples(micros);
        events[i].status = raw[i].status;
        events[i].data1 = raw[i].data1;
        events[i].data2 = raw[i].data2;
    }
    qsort(events, raw_count, sizeof(*events), compare_event);
    int64_t duration_us =
        midi_tick_to_us(max_tick, division, tempo_ticks, tempo_values,
                        tempo_count);
    free(raw);
    free(tempos);
    free(tempo_ticks);
    free(tempo_values);

    SmAudioSource *source = source_new(SM_AUDIO_MIDI);
    if (source == NULL) {
        free(events);
        return NULL;
    }
    source->u.midi.events = events;
    source->u.midi.count = (uint32_t)raw_count;
    source->u.midi.duration_samples = midi_us_to_samples(duration_us);
    source->u.midi.noise = 0x2545F491u;
    source->duration_us = duration_us;
    midi_reset_channels(source);
    return source;
}

/* -------------------------------------------------------------------------
 * Tone synthesis
 * ---------------------------------------------------------------------- */

SmAudioSource *sm_audio_source_tone(int note, int duration_ms, int volume)
{
    if (note < 0 || note > 127 || duration_ms < 0 || volume < 0 ||
        volume > 100) {
        return NULL;
    }
    int64_t count64 =
        (int64_t)duration_ms * SM_AUDIO_RATE / 1000;
    if (count64 < 1) {
        count64 = 1;
    }
    if (count64 > INT32_MAX) {
        count64 = INT32_MAX;
    }
    uint32_t count = (uint32_t)count64;
    int16_t *samples = (int16_t *)malloc((size_t)count * sizeof(int16_t));
    if (samples == NULL) {
        return NULL;
    }
    double freq = 440.0 * pow(2.0, (note - 69) / 12.0);
    double amplitude = 0.4 * (double)volume / 100.0 * 32767.0;
    int attack = count < (uint32_t)(SM_AUDIO_RATE / 200)
                     ? (int)count
                     : SM_AUDIO_RATE / 200;
    int release = count < (uint32_t)(SM_AUDIO_RATE / 50)
                      ? (int)count
                      : SM_AUDIO_RATE / 50;
    double phase = 0.0;
    double step = 2.0 * SM_TONE_PI * freq / SM_AUDIO_RATE;
    for (uint32_t i = 0; i < count; i++) {
        double envelope = 1.0;
        if (i < (uint32_t)attack) {
            envelope = (double)(i + 1) / attack;
        }
        int from_end = (int)(count - i);
        if (from_end < release) {
            double tail = (double)from_end / release;
            if (tail < envelope) {
                envelope = tail;
            }
        }
        double value = sin(phase) * amplitude * envelope;
        samples[i] = (int16_t)(value < -32768.0 ? -32768.0
                                                : value > 32767.0 ? 32767.0
                                                                  : value);
        phase += step;
    }
    return source_from_samples(samples, count);
}

/* -------------------------------------------------------------------------
 * Mixer
 * ---------------------------------------------------------------------- */

SmAudioMixer *sm_audio_mixer_create(void)
{
    SmAudioMixer *mixer = (SmAudioMixer *)calloc(1, sizeof(*mixer));
    if (mixer == NULL) {
        return NULL;
    }
    mixer->lock = sm_os_mutex_create();
    if (mixer->lock == NULL) {
        free(mixer);
        return NULL;
    }
    return mixer;
}

void sm_audio_mixer_destroy(SmAudioMixer *mixer)
{
    if (mixer == NULL) {
        return;
    }
    if (mixer->lock != NULL) {
        sm_os_mutex_lock(mixer->lock);
    }
    for (int i = 0; i < mixer->count; i++) {
        if (mixer->voices[i].owned) {
            sm_audio_source_free(mixer->voices[i].source);
        }
    }
    mixer->count = 0;
    if (mixer->lock != NULL) {
        sm_os_mutex_unlock(mixer->lock);
        sm_os_mutex_destroy(mixer->lock);
    }
    free(mixer);
}

void sm_audio_mixer_play(SmAudioMixer *mixer, SmAudioSource *source,
                         const void *owner, float gain, bool owned)
{
    if (mixer == NULL || mixer->lock == NULL || source == NULL) {
        return;
    }
    if (gain < 0.0f) {
        gain = 0.0f;
    }
    if (gain > 1.0f) {
        gain = 1.0f;
    }
    sm_os_mutex_lock(mixer->lock);
    if (owner != NULL) {
        for (int i = 0; i < mixer->count; i++) {
            if (mixer->voices[i].owner == owner) {
                if (mixer->voices[i].owned) {
                    sm_audio_source_free(mixer->voices[i].source);
                }
                memmove(&mixer->voices[i], &mixer->voices[i + 1],
                        (size_t)(mixer->count - i - 1) *
                            sizeof(mixer->voices[0]));
                mixer->count--;
                i--;
            }
        }
    } else if (mixer->count >= 16) {
        if (mixer->voices[0].owned) {
            sm_audio_source_free(mixer->voices[0].source);
        }
        memmove(&mixer->voices[0], &mixer->voices[1],
                (size_t)(mixer->count - 1) * sizeof(mixer->voices[0]));
        mixer->count--;
    }
    mixer->voices[mixer->count].source = source;
    mixer->voices[mixer->count].owner = owner;
    mixer->voices[mixer->count].gain = gain;
    mixer->voices[mixer->count].owned = owned;
    mixer->count++;
    sm_os_mutex_unlock(mixer->lock);
}

void sm_audio_mixer_stop(SmAudioMixer *mixer, const void *owner)
{
    if (mixer == NULL || mixer->lock == NULL) {
        return;
    }
    sm_os_mutex_lock(mixer->lock);
    for (int i = 0; i < mixer->count; i++) {
        if (mixer->voices[i].owner == owner) {
            if (mixer->voices[i].owned) {
                sm_audio_source_free(mixer->voices[i].source);
            }
            memmove(&mixer->voices[i], &mixer->voices[i + 1],
                    (size_t)(mixer->count - i - 1) *
                        sizeof(mixer->voices[0]));
            mixer->count--;
            i--;
        }
    }
    sm_os_mutex_unlock(mixer->lock);
}

void sm_audio_mixer_set_gain(SmAudioMixer *mixer, const void *owner, float gain)
{
    if (mixer == NULL || mixer->lock == NULL) {
        return;
    }
    if (gain < 0.0f) {
        gain = 0.0f;
    }
    if (gain > 1.0f) {
        gain = 1.0f;
    }
    sm_os_mutex_lock(mixer->lock);
    for (int i = 0; i < mixer->count; i++) {
        if (mixer->voices[i].owner == owner) {
            mixer->voices[i].gain = gain;
        }
    }
    sm_os_mutex_unlock(mixer->lock);
}

void sm_audio_mixer_mix(SmAudioMixer *mixer, int16_t *out, int frames)
{
    if (out == NULL || frames <= 0) {
        return;
    }
    memset(out, 0, (size_t)frames * sizeof(int16_t));
    if (mixer == NULL || mixer->lock == NULL) {
        return;
    }
    int16_t temp[256];
    int done = 0;
    while (done < frames) {
        int chunk = frames - done;
        if (chunk > (int)(sizeof(temp) / sizeof(temp[0]))) {
            chunk = (int)(sizeof(temp) / sizeof(temp[0]));
        }
        sm_os_mutex_lock(mixer->lock);
        for (int i = 0; i < mixer->count; i++) {
            memset(temp, 0, (size_t)chunk * sizeof(int16_t));
            int n = sm_audio_source_render(mixer->voices[i].source, temp,
                                           chunk);
            float gain = mixer->voices[i].gain;
            for (int k = 0; k < n; k++) {
                int mixed = out[done + k] + (int)(temp[k] * gain);
                if (mixed > 32767) {
                    mixed = 32767;
                }
                if (mixed < -32768) {
                    mixed = -32768;
                }
                out[done + k] = (int16_t)mixed;
            }
            if (sm_audio_source_ended(mixer->voices[i].source)) {
                if (mixer->voices[i].owned) {
                    sm_audio_source_free(mixer->voices[i].source);
                }
                memmove(&mixer->voices[i], &mixer->voices[i + 1],
                        (size_t)(mixer->count - i - 1) *
                            sizeof(mixer->voices[0]));
                mixer->count--;
                i--;
            }
        }
        sm_os_mutex_unlock(mixer->lock);
        done += chunk;
    }
}

int sm_audio_mixer_voice_count(const SmAudioMixer *mixer)
{
    return mixer != NULL ? mixer->count : 0;
}
