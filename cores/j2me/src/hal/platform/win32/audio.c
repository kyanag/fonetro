#ifdef _WIN32

#include "hal/platform/win32/platform_internal.h"

#include "hal/thread.h"

#include <windows.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SM_AUDIO_PUMP_FRAMES 512
/* Keep a few buffers queued in WinMM.  One 512-frame buffer is only ~23 ms;
 * waiting for it to finish before writing the next one leaves a scheduling
 * gap at every buffer boundary (audible as "卡一卡").  Three buffers give
 * the device ~70 ms of look-ahead. */
#define SM_AUDIO_BUFFERS 3

typedef struct WinAudio {
    HWAVEOUT device;
    WAVEHDR headers[SM_AUDIO_BUFFERS];
    int16_t buffers[SM_AUDIO_BUFFERS][SM_AUDIO_PUMP_FRAMES];
    bool prepared[SM_AUDIO_BUFFERS];
    int sample_rate;
} WinAudio;

static bool win_init(void *ctx, int sample_rate)
{
    WinAudio *audio = (WinAudio *)ctx;
    if (audio == NULL || sample_rate <= 0) {
        return false;
    }
    audio->sample_rate = sample_rate;
    WAVEFORMATEX format;
    memset(&format, 0, sizeof(format));
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = (DWORD)sample_rate;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = (DWORD)sample_rate * 2;
    MMRESULT result = waveOutOpen(&audio->device, WAVE_MAPPER, &format, 0, 0,
                                  CALLBACK_NULL);
    if (result != MMSYSERR_NOERROR) {
        audio->device = NULL;
        return false;
    }
    for (int i = 0; i < SM_AUDIO_BUFFERS; i++) {
        memset(&audio->headers[i], 0, sizeof(audio->headers[i]));
        audio->headers[i].lpData = (LPSTR)audio->buffers[i];
        audio->headers[i].dwBufferLength = sizeof(audio->buffers[i]);
        result = waveOutPrepareHeader(audio->device, &audio->headers[i],
                                      sizeof(audio->headers[i]));
        if (result != MMSYSERR_NOERROR) {
            for (int j = 0; j < i; j++) {
                waveOutUnprepareHeader(audio->device, &audio->headers[j],
                                       sizeof(audio->headers[j]));
                audio->prepared[j] = false;
            }
            waveOutClose(audio->device);
            audio->device = NULL;
            return false;
        }
        audio->prepared[i] = true;
    }
    return true;
}

static size_t win_write(void *ctx, const int16_t *samples, size_t frames)
{
    WinAudio *audio = (WinAudio *)ctx;
    if (audio == NULL || samples == NULL || frames == 0) {
        return 0;
    }
    if (frames > SM_AUDIO_PUMP_FRAMES) {
        frames = SM_AUDIO_PUMP_FRAMES;
    }
    if (audio->device == NULL) {
        int rate = audio->sample_rate > 0 ? audio->sample_rate : 22050;
        sm_os_sleep_ms((uint32_t)((frames * 1000 + (size_t)rate - 1) /
                                  (size_t)rate));
        return frames;
    }
    WAVEHDR *header = NULL;
    for (;;) {
        for (int i = 0; i < SM_AUDIO_BUFFERS; i++) {
            if ((audio->headers[i].dwFlags & WHDR_INQUEUE) == 0) {
                header = &audio->headers[i];
                break;
            }
        }
        if (header != NULL) {
            break;
        }
        /* All buffers are still owned by the device; wait for one to
         * complete.  The other queued buffers keep the device fed. */
        sm_os_sleep_ms(1);
    }
    memcpy(header->lpData, samples, frames * sizeof(int16_t));
    header->dwBufferLength = (DWORD)(frames * sizeof(int16_t));
    MMRESULT result =
        waveOutWrite(audio->device, header, sizeof(*header));
    if (result != MMSYSERR_NOERROR) {
        return 0;
    }
    return frames;
}

static void win_shutdown(void *ctx)
{
    WinAudio *audio = (WinAudio *)ctx;
    if (audio == NULL) {
        return;
    }
    if (audio->device != NULL) {
        waveOutReset(audio->device);
        for (int i = 0; i < SM_AUDIO_BUFFERS; i++) {
            if (audio->prepared[i]) {
                waveOutUnprepareHeader(audio->device, &audio->headers[i],
                                       sizeof(audio->headers[i]));
                audio->prepared[i] = false;
            }
        }
        waveOutClose(audio->device);
        audio->device = NULL;
    }
}

bool sm_win32_audio_create(SmHalAudio *audio, char *errbuf, size_t errcap)
{
    if (audio == NULL) {
        (void)snprintf(errbuf, errcap, "invalid audio context");
        return false;
    }
    WinAudio *backend = (WinAudio *)calloc(1, sizeof(*backend));
    if (backend == NULL) {
        (void)snprintf(errbuf, errcap, "audio allocation");
        return false;
    }
    audio->ctx = backend;
    audio->init = win_init;
    audio->write = win_write;
    audio->shutdown = win_shutdown;
    return true;
}

void sm_win32_audio_destroy(SmHalAudio *audio)
{
    if (audio == NULL || audio->ctx == NULL) {
        return;
    }
    if (audio->shutdown != NULL) {
        audio->shutdown(audio->ctx);
    }
    free(audio->ctx);
    memset(audio, 0, sizeof(*audio));
}

#endif
