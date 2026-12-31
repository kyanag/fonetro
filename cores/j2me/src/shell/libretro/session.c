#include "shell/libretro/session.h"

#include "common/manifest.h"
#include "hal/http.h"
#include "hal/net.h"
#include "hal/shared/font_cjk.h"
#include "hal/shared/charset_gbk.h"
#include "hal/shared/fs_stdio.h"
#include "hal/shared/rms_stdio.h"
#include "host/jar.h"

#ifdef _WIN32
#include "hal/platform/win32/font.h"
#include "hal/platform/win32/http_win32.h"
#include "hal/platform/win32/net_win32.h"
#endif

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct SmLibretroSession {
    SmJar jar;
    SmManifest manifest;
    bool manifest_open;
    char main_class[256];

    SmEngine *engine;
    SmAudioMixer *mixer;
    SmStdioRms *rms;

    SmHalCharset charset;
    SmHalFont font;
    SmHalFs fs;
    bool fs_active;
    SmHalHttp http;
    SmHalNet net;
    bool net_active;
};

static void session_error(char *errbuf, size_t errcap, const char *fmt, ...)
{
    if (errbuf == NULL || errcap == 0) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    (void)vsnprintf(errbuf, errcap, fmt, args);
    va_end(args);
}

static const char *session_property(void *user, const char *name)
{
    SmLibretroSession *session = (SmLibretroSession *)user;
    if (session == NULL || !session->manifest_open || name == NULL) {
        return NULL;
    }
    return sm_manifest_get(&session->manifest, name);
}

static SmCharsetStatus session_charset_decode(
    void *ctx, const char *encoding, const uint8_t *bytes, size_t byte_count,
    uint8_t **utf8, size_t *utf8_length, char *errbuf, size_t errcap)
{
    (void)ctx;
    if (encoding == NULL || !sm_gbk_supported_encoding(encoding)) {
        return SM_CHARSET_UNSUPPORTED;
    }
    return sm_gbk_decode_utf8(encoding, bytes, byte_count, utf8, utf8_length,
                              errbuf, errcap)
               ? SM_CHARSET_OK
               : SM_CHARSET_ERROR;
}

static SmCharsetStatus session_charset_encode(
    void *ctx, const char *encoding, const uint8_t *utf8, size_t utf8_length,
    uint8_t **bytes, size_t *byte_count, char *errbuf, size_t errcap)
{
    (void)ctx;
    if (encoding == NULL || !sm_gbk_supported_encoding(encoding)) {
        return SM_CHARSET_UNSUPPORTED;
    }
    return sm_gbk_encode_utf8(encoding, utf8, utf8_length, bytes, byte_count,
                              errbuf, errcap)
               ? SM_CHARSET_OK
               : SM_CHARSET_ERROR;
}

static bool session_read_manifest(SmLibretroSession *session, char *errbuf,
                                  size_t errcap)
{
    uint8_t *manifest_data = NULL;
    size_t manifest_size = 0;
    if (!sm_jar_read_entry(&session->jar, "META-INF/MANIFEST.MF",
                           &manifest_data, &manifest_size, errbuf, errcap)) {
        return false;
    }
    bool ok = sm_manifest_parse(manifest_data, manifest_size, &session->manifest,
                                errbuf, errcap);
    free(manifest_data);
    if (!ok) {
        return false;
    }
    session->manifest_open = true;
    return true;
}

static bool session_pick_class(SmLibretroSession *session, int midlet_index,
                               char *errbuf, size_t errcap)
{
    const char *value = NULL;
    if (midlet_index > 0) {
        char key[32];
        (void)snprintf(key, sizeof(key), "MIDlet-%d", midlet_index);
        value = sm_manifest_get(&session->manifest, key);
    }
    if (value == NULL) {
        value = sm_manifest_get(&session->manifest, "MIDlet-1");
    }
    if (value == NULL || value[0] == '\0') {
        session_error(errbuf, errcap, "manifest has no MIDlet entry");
        return false;
    }

    /* MIDlet-1: <name>, <vendor>, <class> -- the class is the last field. */
    const char *comma = strrchr(value, ',');
    const char *name = comma != NULL ? comma + 1 : value;
    while (*name == ' ' || *name == '\t') {
        name++;
    }
    size_t length = strlen(name);
    while (length > 0 &&
           (name[length - 1] == ' ' || name[length - 1] == '\t' ||
            name[length - 1] == '\r' || name[length - 1] == '\n')) {
        length--;
    }
    if (length == 0 || length >= sizeof(session->main_class)) {
        session_error(errbuf, errcap, "invalid MIDlet class name");
        return false;
    }
    memcpy(session->main_class, name, length);
    session->main_class[length] = '\0';
    for (char *p = session->main_class; *p != '\0'; p++) {
        if (*p == '.') {
            *p = '/';
        }
    }
    return true;
}

SmLibretroSession *sm_lr_session_create(const char *jar_path,
                                        const char *save_root,
                                        const SmLibretroOptions *options,
                                        char *errbuf, size_t errcap)
{
    if (jar_path == NULL || options == NULL) {
        session_error(errbuf, errcap, "invalid session options");
        return NULL;
    }

    SmLibretroSession *session =
        (SmLibretroSession *)calloc(1, sizeof(*session));
    if (session == NULL) {
        session_error(errbuf, errcap, "out of memory");
        return NULL;
    }

    if (!sm_jar_open(&session->jar, jar_path, errbuf, errcap)) {
        free(session);
        return NULL;
    }
    if (!session_read_manifest(session, errbuf, errcap) ||
        !session_pick_class(session, options->midlet_index, errbuf, errcap)) {
        sm_lr_session_destroy(session);
        return NULL;
    }

    if (save_root != NULL && save_root[0] != '\0') {
        session->rms = sm_stdio_rms_create_at(save_root);

        /* JSR-75 sandbox: MIDP sees C:/ and E:/, stored under the game's
         * save directory.  A failure is non-fatal (file URLs then report
         * ConnectionNotFound, matching the headless default). */
        char files_root[1024];
        int written =
            snprintf(files_root, sizeof(files_root), "%s/files", save_root);
        if (written > 0 && (size_t)written < sizeof(files_root)) {
            sm_stdio_fs_init_at(&session->fs, files_root);
            if (session->fs.init == NULL ||
                session->fs.init(session->fs.ctx, errbuf, errcap)) {
                session->fs_active = true;
            } else if (errbuf != NULL && errcap > 0) {
                errbuf[0] = '\0';
            }
        }
    }

    session->charset.decode = session_charset_decode;
    session->charset.encode = session_charset_encode;
    const char *font_setting = getenv("SHARME_FONT");
    if (font_setting == NULL || strcmp(font_setting, "0") != 0) {
#ifdef _WIN32
        if (options->system_font &&
            (session->font.ctx = sm_win32_font_create()) != NULL) {
            session->font.glyph = sm_win32_font_glyph;
            session->font.shutdown = sm_win32_font_destroy;
        } else
#endif
        {
            sm_cjk_font_init(&session->font);
        }
    }

    SmEngineConfig config;
    memset(&config, 0, sizeof(config));
    config.main_class = session->main_class;
    /* engine.c only advances the frame clock while frame + 1 < frames.  An
     * endless frontend session needs a large bound (the Win32 launcher uses
     * the same value); a positive test bound keeps CLI/golden parity exact. */
    config.frames = options->frames > 0 ? options->frames : INT_MAX;
    config.fps = options->fps;
    config.frame_clock = options->frame_clock;
    config.no_sleep = options->frame_clock;
    /* Match the deterministic CLI baseline (`--clock frame --no-sleep`):
     * each background guest thread gets 8 quanta per host frame. */
    config.frame_quanta = 8;
    /* The libretro frontend may present the same surface repeatedly; there is
     * no need to force a guest paint.  Keep the headless/golden policy so a
     * deterministic run matches `runmidlet --clock frame --no-sleep`. */
    config.paint_every_frame = false;

    config.class_user = &session->jar;
    config.class_read = sm_jar_read_class;
    config.resource_user = &session->jar;
    config.resource_read = sm_jar_read_resource;
    config.property_user = session;
    config.property_get = session_property;

    if (session->rms != NULL) {
        config.rms_user = session->rms;
        config.rms_load = sm_stdio_rms_load;
        config.rms_save = sm_stdio_rms_save;
        config.rms_delete = sm_stdio_rms_delete;
        config.rms_list = sm_stdio_rms_list;
    }

    session->engine = sm_engine_create(&config, errbuf, errcap);
    if (session->engine == NULL) {
        sm_lr_session_destroy(session);
        return NULL;
    }
    session->mixer = sm_engine_audio_mixer(session->engine);
    sm_engine_set_charset(session->engine, &session->charset);
    sm_engine_set_font(session->engine, session->font.ctx,
                       session->font.glyph);
    if (session->fs_active) {
        sm_engine_set_fs(session->engine, &session->fs);
    }
    if (options->network) {
#ifdef _WIN32
        sm_win32_http_init(&session->http);
        sm_engine_set_http(session->engine, &session->http);
        if (sm_win32_net_init(&session->net)) {
            session->net_active = true;
            sm_engine_set_net(session->engine, &session->net);
        }
#endif
    }

    if (!sm_engine_start(session->engine, errbuf, errcap)) {
        sm_lr_session_destroy(session);
        return NULL;
    }
    return session;
}

void sm_lr_session_destroy(SmLibretroSession *session)
{
    if (session == NULL) {
        return;
    }
    if (session->engine != NULL) {
        sm_engine_destroy(session->engine);
        session->engine = NULL;
    }
    if (session->font.shutdown != NULL) {
        session->font.shutdown(session->font.ctx);
        session->font.shutdown = NULL;
        session->font.ctx = NULL;
        session->font.glyph = NULL;
    }
#ifdef _WIN32
    if (session->net_active) {
        sm_win32_net_shutdown(&session->net);
        session->net_active = false;
    }
#endif
    if (session->fs_active && session->fs.shutdown != NULL) {
        session->fs.shutdown(session->fs.ctx);
        session->fs_active = false;
    }
    if (session->rms != NULL) {
        sm_stdio_rms_destroy(session->rms);
        session->rms = NULL;
    }
    if (session->manifest_open) {
        sm_manifest_close(&session->manifest);
        session->manifest_open = false;
    }
    sm_jar_close(&session->jar);
    free(session);
}

bool sm_lr_session_step(SmLibretroSession *session, int frame,
                        SmEngineFrame *out, char *errbuf, size_t errcap)
{
    if (session == NULL || session->engine == NULL || out == NULL) {
        session_error(errbuf, errcap, "no active session");
        return false;
    }
    return sm_engine_step(session->engine, frame, NULL, 0, out, errbuf, errcap);
}

const uint32_t *sm_lr_session_surface(const SmLibretroSession *session)
{
    return session != NULL ? sm_engine_surface(session->engine) : NULL;
}

int sm_lr_session_width(const SmLibretroSession *session)
{
    return session != NULL ? sm_engine_surface_width(session->engine) : 0;
}

int sm_lr_session_height(const SmLibretroSession *session)
{
    return session != NULL ? sm_engine_surface_height(session->engine) : 0;
}

SmEngine *sm_lr_session_engine(SmLibretroSession *session)
{
    return session != NULL ? session->engine : NULL;
}

SmAudioMixer *sm_lr_session_mixer(SmLibretroSession *session)
{
    return session != NULL ? session->mixer : NULL;
}

const char *sm_lr_session_class(const SmLibretroSession *session)
{
    return session != NULL ? session->main_class : NULL;
}

void sm_lr_session_status(const SmLibretroSession *session, SmEngineStatus *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (session != NULL && session->engine != NULL) {
        sm_engine_status(session->engine, out);
    }
}
