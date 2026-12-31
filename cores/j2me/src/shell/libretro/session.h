#ifndef J2ME_SHELL_LIBRETRO_SESSION_H
#define J2ME_SHELL_LIBRETRO_SESSION_H

#include "engine/engine.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One libretro content session: jar + manifest + SmEngine + RMS.
 *
 * The libretro shell owns this object for the lifetime of retro_load_game();
 * retro_run() only asks it to step one frame.  It never creates a window or
 * an audio device. */
typedef struct SmLibretroOptions {
    int midlet_index;
    int fps;
    bool frame_clock;
    /* 0 = endless (INT_MAX); a positive value is a test/diagnostic bound. */
    int frames;
    /* Poll the libretro keyboard device in addition to the joypad.  Default
     * off because RetroArch already maps keyboard keys to RetroPad buttons. */
    bool keyboard;
    /* Enable the platform HTTP(S)/TCP backends.  Default off so content never
     * touches the network unless the user opts in. */
    bool network;
    /* SmLibretroSoftkeyMode: 0 = X/Y softkeys, 1 = L/R softkeys. */
    int softkeys;
    /* Use the Windows GDI font instead of the embedded 10x10 table.  Ignored
     * on non-Windows hosts. */
    bool system_font;
} SmLibretroOptions;

typedef struct SmLibretroSession SmLibretroSession;

/* Opens `jar_path`, reads MIDlet-<midlet_index> (falling back to MIDlet-1),
 * creates the engine and calls startApp().  `save_root` is the RMS directory;
 * NULL/empty disables persistence for this session. */
SmLibretroSession *sm_lr_session_create(const char *jar_path,
                                        const char *save_root,
                                        const SmLibretroOptions *options,
                                        char *errbuf, size_t errcap);
void sm_lr_session_destroy(SmLibretroSession *session);

bool sm_lr_session_step(SmLibretroSession *session, int frame,
                        SmEngineFrame *out, char *errbuf, size_t errcap);
const uint32_t *sm_lr_session_surface(const SmLibretroSession *session);
int sm_lr_session_width(const SmLibretroSession *session);
int sm_lr_session_height(const SmLibretroSession *session);

SmEngine *sm_lr_session_engine(SmLibretroSession *session);
SmAudioMixer *sm_lr_session_mixer(SmLibretroSession *session);
const char *sm_lr_session_class(const SmLibretroSession *session);
void sm_lr_session_status(const SmLibretroSession *session, SmEngineStatus *out);

#endif
