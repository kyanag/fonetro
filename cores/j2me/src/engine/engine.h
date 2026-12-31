#ifndef J2ME_ENGINE_ENGINE_H
#define J2ME_ENGINE_ENGINE_H

#include "common/audio.h"
#include "hal/charset.h"
#include "hal/font.h"
#include "hal/fs.h"
#include "hal/http.h"
#include "hal/input.h"
#include "hal/net.h"
#include "hal/rms.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Engine facade (layer 1c).
 *
 * The shell owns the platform product: OS window/message loop, app lifecycle,
 * jar selection, settings, permissions and HAL assembly.  It must not touch
 * SmVm, SmClassLoader or sm_interpret.  SmEngine owns those, plus the input
 * hub, MIDlet lifecycle, frame clock/barrier, paint/callSerially/timer
 * ordering, and exposes only a frame step plus surface/status accessors.
 *
 * SmEngine is still a library object: it never creates a window, pumps OS
 * events, sleeps for frame pacing or writes screenshots.  The shell does
 * those around sm_engine_step().
 */

typedef struct SmEngine SmEngine;

typedef bool (*SmEngineClassReadFn)(void *user, const uint8_t *name,
                                    uint16_t name_length, uint8_t **data,
                                    size_t *size, char *errbuf, size_t errcap);
typedef bool (*SmEngineResourceReadFn)(void *user, const char *name,
                                       uint8_t **data, size_t *size,
                                       char *errbuf, size_t errcap);
typedef const char *(*SmEnginePropertyGetFn)(void *user, const char *name);

typedef struct SmEngineConfig {
    /* MIDlet class name; dots are normalized to slashes by the engine. */
    const char *main_class;
    /* Number of frames the shell intends to run.  Used only to decide whether
     * the frame clock should tick after the last step. */
    int frames;
    int fps;
    bool frame_clock;
    /* True for --clock frame --no-sleep: gate guest threads per frame. */
    bool no_sleep;
    int frame_quanta;
    /* Window/shell presentation forces a paint every frame. */
    bool paint_every_frame;

    void *class_user;
    SmEngineClassReadFn class_read;
    void *resource_user;
    SmEngineResourceReadFn resource_read;
    void *property_user;
    SmEnginePropertyGetFn property_get;
    void *rms_user;
    SmRmsLoadFn rms_load;
    SmRmsSaveFn rms_save;
    SmRmsDeleteFn rms_delete;
    SmRmsListFn rms_list;
} SmEngineConfig;

/* CLI/scripted key event.  action: 0 = press, 1 = release, 2 = tap (press
 * before paint, release after paint), matching --keys. */
typedef struct SmEngineKey {
    int frame;
    int32_t key;
    int action;
} SmEngineKey;

typedef struct SmEngineFrame {
    bool painted;
    bool need_paint;
    uint64_t paint_ms;
    bool stopping;
    bool destroyed;
    bool paused;
} SmEngineFrame;

typedef struct SmEngineStatus {
    bool destroyed;
    bool paused;
    bool stopping;
    bool painted_any;
    int frames_executed;
    uint32_t frame_hash;
} SmEngineStatus;

SmEngine *sm_engine_create(const SmEngineConfig *config, char *errbuf,
                           size_t errcap);
bool sm_engine_start(SmEngine *engine, char *errbuf, size_t errcap);
bool sm_engine_step(SmEngine *engine, int frame, const SmEngineKey *keys,
                    int key_count, SmEngineFrame *out, char *errbuf,
                    size_t errcap);

/* MIDlet lifecycle transitions.  pauseApp()/startApp() run on the host thread
 * as guest callbacks; a missing override is a no-op (the base MIDlet methods
 * are already no-ops).  Resume also covers notifyPaused()/resumeRequest():
 * startApp() is called again, matching MIDP 2.0.  The frame pump pause is a
 * separate session concern; these functions only drive guest lifecycle. */
bool sm_engine_pause(SmEngine *engine, char *errbuf, size_t errcap);
bool sm_engine_resume(SmEngine *engine, char *errbuf, size_t errcap);

/* SmHalInput push sink; `user` is the SmEngine. */
bool sm_engine_input_push(void *user, const SmInputEvent *event);
void sm_engine_set_font(SmEngine *engine, void *user, SmFontGlyphFn glyph);
/* Optional; must be called before sm_engine_start(). */
void sm_engine_set_http(SmEngine *engine, const SmHalHttp *http);
/* Optional raw TCP backend for SocketConnection; before start. */
void sm_engine_set_net(SmEngine *engine, const SmHalNet *net);
/* Optional JSR-75 filesystem backend; must be called before start. */
void sm_engine_set_fs(SmEngine *engine, const SmHalFs *fs);
/* Optional CJK charset backend; must be called before start. */
void sm_engine_set_charset(SmEngine *engine, const SmHalCharset *charset);
SmAudioMixer *sm_engine_audio_mixer(SmEngine *engine);
void sm_engine_stop(SmEngine *engine);

const uint32_t *sm_engine_surface(const SmEngine *engine);
int sm_engine_surface_width(const SmEngine *engine);
int sm_engine_surface_height(const SmEngine *engine);
void sm_engine_status(const SmEngine *engine, SmEngineStatus *out);
void sm_engine_destroy(SmEngine *engine);

#endif
