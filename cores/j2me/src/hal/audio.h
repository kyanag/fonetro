#ifndef J2ME_HAL_AUDIO_H
#define J2ME_HAL_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Audio output seam.
 *
 * The portable mixer (src/common/audio.c) always produces mono signed 16-bit
 * samples at SM_AUDIO_RATE (22050 Hz).  A backend only owns the device side:
 * open it, accept samples, and close it.  Volume/mute belong to the mixer
 * (javax.microedition.media.control.VolumeControl), not to this seam.
 *
 * write() may block until the device has room (WinMM queue / I2S DMA).  It
 * must not read flash/SD, allocate, run guest code or take the VM lock.
 */

typedef struct SmHalAudio {
    void *ctx;
    /* Opens the output device.  Returns false when no device is available;
     * the VM keeps running silently (the caller falls back to a clock pump). */
    bool (*init)(void *ctx, int sample_rate);
    /* Writes up to `frames` mono s16 samples.  Returns the number of frames
     * accepted; 0 means the device is gone or the buffer was dropped. */
    size_t (*write)(void *ctx, const int16_t *samples, size_t frames);
    void (*shutdown)(void *ctx);
} SmHalAudio;

#endif
