#include "engine/engine.h"

#include "classfile/classfile.h"
#include "hal/thread.h"
#include "vm/class_loader.h"
#include "vm/clock.h"
#include "vm/interpreter.h"
#include "vm/lcdui.h"
#include "vm/thread.h"
#include "vm/vm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct SmEngine {
    SmVm vm;
    SmClassLoader loader;
    SmInputHub *input_hub;
    SmEngineConfig config;
    char main_class[256];
    bool vm_initialized;
    bool loader_initialized;
    bool started;
    bool paused;
    bool frame_barrier;
    SmObject *midlet_object;
    const CfClass *midlet_class;
    uint32_t last_repaint;
    bool painted_any;
    int frames_executed;
};

static void engine_print_exception(SmVm *vm, SmValue value)
{
    if (vm == NULL || value.tag != SM_VALUE_REF || value.as.ref == NULL ||
        !sm_ref_is_object(value.as.ref)) {
        return;
    }
    SmObject *object = (SmObject *)value.as.ref;
    uint16_t class_length = 0;
    const uint8_t *class_name =
        cf_class_name(object->clazz, object->clazz->this_class,
                      &class_length);
    fprintf(stderr, "j2me: exception class=%.*s",
            (int)class_length,
            class_name != NULL ? (const char *)class_name : "?");
    const CfClass *throwable = sm_class_registry_find_cstr(
        &vm->classes, "java/lang/Throwable");
    if (throwable != NULL) {
        int field = cf_find_field(throwable, "message",
                                  "Ljava/lang/String;");
        SmValue message;
        if (field >= 0 &&
            sm_object_get_field(object, throwable, (uint16_t)field,
                                &message) &&
            message.tag == SM_VALUE_REF && message.as.ref != NULL &&
            sm_ref_is_object(message.as.ref)) {
            const CfClass *string = sm_class_registry_find_cstr(
                &vm->classes, "java/lang/String");
            int value_field =
                string != NULL ? cf_find_field(string, "value", "[C") : -1;
            SmValue chars_value;
            if (value_field >= 0 &&
                sm_object_get_field((SmObject *)message.as.ref, string,
                                    (uint16_t)value_field, &chars_value) &&
                chars_value.tag == SM_VALUE_REF &&
                sm_ref_is_array(chars_value.as.ref)) {
                SmArray *chars = (SmArray *)chars_value.as.ref;
                fprintf(stderr, " message=\"");
                for (uint32_t i = 0; i < chars->length; i++) {
                    int32_t ch = sm_value_as_int(chars->elements[i]);
                    fputc(ch >= 0x20 && ch < 0x7f ? (int)ch : '?', stderr);
                }
                fputc('"', stderr);
            }
        }
    }
    fputc('\n', stderr);
}

/* Invoke a no-argument MIDlet lifecycle callback on the guest world.  A class
 * that does not extend MIDlet (headless fixtures) simply has no callback; the
 * base javax.microedition.midlet.MIDlet methods are already no-ops. */
static bool engine_invoke_midlet(SmEngine *engine, const char *name,
                                 char *errbuf, size_t errcap)
{
    if (engine == NULL || engine->midlet_object == NULL ||
        engine->midlet_class == NULL) {
        return true;
    }
    const CfClass *declaring = NULL;
    uint16_t method = 0;
    if (!sm_resolve_method(&engine->vm.classes, engine->midlet_class, name,
                           "()V", &declaring, &method)) {
        return true;
    }
    const char *trace = getenv("SHARME_TRACE");
    if (trace != NULL && strstr(trace, "main") != NULL) {
        fprintf(stderr, "j2me: trace: %s enter\n", name);
        fflush(stderr);
    }
    SmValue receiver = sm_value_ref(engine->midlet_object);
    /* Keep the historical startApp() path exactly as it was: it runs while the
     * engine is still starting, before the first frame barrier wait.  Pause and
     * resume are host callbacks from the running world, so suspend the frame
     * gate for them like other host-driven guest callbacks. */
    bool entered = engine->started;
    bool previous = false;
    if (entered) {
        previous = sm_clock_enter_main_guest(&engine->vm);
    }
    SmInterpResult call =
        sm_interpret(&engine->vm, declaring, method, &receiver, 1);
    if (entered) {
        sm_clock_leave_main_guest(&engine->vm, previous);
    }
    if (trace != NULL && strstr(trace, "main") != NULL) {
        fprintf(stderr, "j2me: trace: %s exit %s\n", name,
                sm_interp_status_name(call.status));
        fflush(stderr);
    }
    if (call.status != SM_INTERP_OK) {
        if (call.status == SM_INTERP_EXCEPTION) {
            engine_print_exception(&engine->vm, call.value);
        }
        (void)snprintf(errbuf, errcap, "%s: %s: %s", name,
                       sm_interp_status_name(call.status), call.message);
        return false;
    }
    return true;
}

static bool engine_push_key(SmEngine *engine, int32_t key,
                            SmKeyAction action)
{
    if (engine == NULL || engine->input_hub == NULL) {
        return false;
    }
    SmInputEvent event;
    memset(&event, 0, sizeof(event));
    event.key_code = key;
    event.action = action;
    event.source = SM_KEY_SOURCE_SCRIPT;
    event.source_id = 0;
    event.time_ms = (uint32_t)sm_os_now_ms();
    return sm_input_hub_push(engine->input_hub, &event);
}

static bool engine_dispatch_pending_input(SmEngine *engine, char *errbuf,
                                          size_t errcap)
{
    SmInputEvent events[32];
    for (;;) {
        int count = sm_input_hub_drain(engine->input_hub, events, 32);
        for (int i = 0; i < count; i++) {
            if (!sm_lcdui_dispatch_key(&engine->vm, events[i].key_code,
                                       events[i].action, errbuf, errcap)) {
                return false;
            }
        }
        if (count < 32) {
            return true;
        }
    }
}

static bool engine_fail(char *errbuf, size_t errcap, const char *message)
{
    (void)snprintf(errbuf, errcap, "%s", message);
    return false;
}

SmEngine *sm_engine_create(const SmEngineConfig *config, char *errbuf,
                           size_t errcap)
{
    if (config == NULL || config->main_class == NULL ||
        config->main_class[0] == '\0' || config->class_read == NULL) {
        (void)snprintf(errbuf, errcap, "invalid engine config");
        return NULL;
    }
    size_t class_length = strlen(config->main_class);
    if (class_length >= sizeof(((SmEngine *)0)->main_class)) {
        (void)snprintf(errbuf, errcap, "MIDlet class name too long");
        return NULL;
    }
    SmEngine *engine = (SmEngine *)calloc(1, sizeof(*engine));
    if (engine == NULL) {
        (void)snprintf(errbuf, errcap, "engine allocation");
        return NULL;
    }
    engine->config = *config;
    if (engine->config.frames <= 0) {
        engine->config.frames = 1;
    }
    if (engine->config.fps <= 0) {
        engine->config.fps = 30;
    }
    (void)snprintf(engine->main_class, sizeof(engine->main_class), "%s",
                   config->main_class);
    for (char *p = engine->main_class; *p != '\0'; p++) {
        if (*p == '.') {
            *p = '/';
        }
    }

    sm_vm_init(&engine->vm);
    engine->vm_initialized = true;
    engine->input_hub = sm_input_hub_create(128);
    if (engine->input_hub == NULL) {
        sm_engine_destroy(engine);
        (void)snprintf(errbuf, errcap, "input hub allocation");
        return NULL;
    }

    engine->frame_barrier =
        engine->config.frame_clock && engine->config.no_sleep;
    if (engine->config.frame_clock) {
        sm_clock_set_frame_mode(&engine->vm, true, engine->config.fps);
        if (engine->frame_barrier) {
            /* Gate guest threads from the very first class initializer; a
             * MIDlet constructor or <clinit> may already start a thread. */
            sm_sched_frame_begin(&engine->vm, engine->config.frame_quanta);
        }
    }
    engine->vm.resource_user = config->resource_user;
    engine->vm.resource_read = config->resource_read;
    engine->vm.property_user = config->property_user;
    engine->vm.property_get = config->property_get;
    engine->vm.rms_user = config->rms_user;
    engine->vm.rms_load = config->rms_load;
    engine->vm.rms_save = config->rms_save;
    engine->vm.rms_delete = config->rms_delete;
    engine->vm.rms_list = config->rms_list;

    sm_class_loader_init(&engine->loader, &engine->vm, config->class_read,
                         config->class_user);
    engine->loader_initialized = true;
    engine->last_repaint = engine->vm.repaint_requests;
    return engine;
}

bool sm_engine_start(SmEngine *engine, char *errbuf, size_t errcap)
{
    if (engine == NULL || !engine->vm_initialized) {
        return engine_fail(errbuf, errcap, "engine is not initialized");
    }
    if (engine->started) {
        return true;
    }
    SmVm *vm = &engine->vm;
    const CfClass *midlet =
        sm_class_loader_load_cstr(&engine->loader, engine->main_class);
    if (midlet == NULL) {
        (void)snprintf(errbuf, errcap, "MIDlet class '%s' not found",
                       engine->main_class);
        return false;
    }
    SmInterpResult init = sm_ensure_class_initialized(vm, midlet);
    if (init.status != SM_INTERP_OK) {
        (void)snprintf(errbuf, errcap, "<clinit>: %s: %s",
                       sm_interp_status_name(init.status), init.message);
        return false;
    }
    SmObject *object = sm_heap_new_object(&vm->heap, midlet);
    if (object == NULL) {
        return engine_fail(errbuf, errcap, "out of memory creating MIDlet");
    }
    SmValue receiver = sm_value_ref(object);
    const CfClass *declaring = NULL;
    uint16_t method = 0;
    if (sm_resolve_method(&vm->classes, midlet, "<init>", "()V", &declaring,
                          &method)) {
        SmInterpResult call =
            sm_interpret(vm, declaring, method, &receiver, 1);
        if (call.status != SM_INTERP_OK) {
            (void)snprintf(errbuf, errcap, "<init>: %s: %s",
                           sm_interp_status_name(call.status), call.message);
            return false;
        }
    }
    engine->midlet_object = object;
    engine->midlet_class = midlet;
    if (!engine_invoke_midlet(engine, "startApp", errbuf, errcap)) {
        return false;
    }

    if (engine->config.frame_clock) {
        sm_clock_set_frame_driven(vm, true);
        sm_clock_tick(vm, 0);
        bool timer_previous = sm_clock_enter_main_guest(vm);
        sm_builtins_run_due_timers(vm);
        sm_clock_leave_main_guest(vm, timer_previous);
        if (engine->frame_barrier) {
            sm_sched_frame_wait(vm);
        }
    }
    engine->started = true;
    engine->paused = vm->midlet_paused && !vm->midlet_destroyed;
    engine->last_repaint = vm->repaint_requests;
    return true;
}

bool sm_engine_pause(SmEngine *engine, char *errbuf, size_t errcap)
{
    if (engine == NULL || !engine->started) {
        return engine_fail(errbuf, errcap, "engine is not started");
    }
    if (engine->vm.midlet_destroyed || engine->vm.stopping ||
        engine->paused || engine->vm.midlet_paused) {
        return true;
    }
    if (!engine_invoke_midlet(engine, "pauseApp", errbuf, errcap)) {
        return false;
    }
    if (engine->vm.midlet_destroyed) {
        engine->paused = false;
        return true;
    }
    engine->paused = true;
    engine->vm.midlet_paused = true;
    return true;
}

bool sm_engine_resume(SmEngine *engine, char *errbuf, size_t errcap)
{
    if (engine == NULL || !engine->started) {
        return engine_fail(errbuf, errcap, "engine is not started");
    }
    if (engine->vm.midlet_destroyed || engine->vm.stopping ||
        (!engine->paused && !engine->vm.midlet_paused)) {
        return true;
    }
    /* startApp() is the MIDP resume entry point.  Clear the paused latch
     * before the callback so a guest that calls notifyPaused() again ends up
     * paused; a guest that does nothing becomes active. */
    engine->paused = false;
    engine->vm.midlet_paused = false;
    engine->vm.midlet_resume_requested = false;
    if (!engine_invoke_midlet(engine, "startApp", errbuf, errcap)) {
        engine->paused = true;
        engine->vm.midlet_paused = true;
        return false;
    }
    if (engine->vm.midlet_destroyed) {
        return true;
    }
    engine->paused = engine->vm.midlet_paused;
    return true;
}

bool sm_engine_step(SmEngine *engine, int frame, const SmEngineKey *keys,
                    int key_count, SmEngineFrame *out, char *errbuf,
                    size_t errcap)
{
    if (engine == NULL || !engine->started || out == NULL) {
        return engine_fail(errbuf, errcap, "engine is not started");
    }
    memset(out, 0, sizeof(*out));
    if (keys == NULL) {
        key_count = 0;
    }
    SmVm *vm = &engine->vm;
    /* A guest thread may call resumeRequest() while the MIDlet is paused
     * (e.g. after notifyPaused()).  MIDP applies it by running startApp()
     * again; the frame pump keeps running, so do this before input dispatch. */
    if (vm->midlet_resume_requested && !vm->midlet_destroyed &&
        !vm->stopping) {
        if (engine->paused || vm->midlet_paused) {
            if (!sm_engine_resume(engine, errbuf, errcap)) {
                return false;
            }
        } else {
            /* A resumeRequest() while already active is a no-op, just like
             * MidletLifecycle.Start(); consume it so a later pause does not
             * replay a stale request. */
            vm->midlet_resume_requested = false;
        }
    }
    const uint64_t frame_started = sm_os_now_ms();
    uint64_t paint_ms = 0;
    const char *frame_trace = getenv("SHARME_TRACE");
    if (frame_trace != NULL && strstr(frame_trace, "main") != NULL) {
        fprintf(stderr, "j2me: trace: frame %d enter\n", frame);
        fflush(stderr);
    }
    if (frame_trace != NULL && strstr(frame_trace, "main") != NULL &&
        frame % 2000 == 0) {
        int monitors = 0;
        int threads = 0;
        unsigned long long handoffs = 0;
        int objects = 0;
        int arrays = 0;
        sm_sched_debug_counts(vm, &monitors, &threads, &handoffs);
        for (SmObject *o = vm->heap.objects; o != NULL; o = o->next) {
            objects++;
        }
        for (SmArray *a = vm->heap.arrays; a != NULL; a = a->next) {
            arrays++;
        }
        fprintf(stderr,
                "j2me: trace: frame %d counts objects=%d arrays=%d "
                "monitors=%d threads=%d handoffs=%llu\n",
                frame, objects, arrays, monitors, threads, handoffs);
        fflush(stderr);
    }

    bool frame_key = false;
    bool main_guest_previous = sm_clock_enter_main_guest(vm);
    for (int k = 0; k < key_count; k++) {
        if (keys[k].frame != frame) {
            continue;
        }
        frame_key = true;
        if (keys[k].action == 0 || keys[k].action == 2) {
            (void)engine_push_key(engine, keys[k].key, SM_KEY_PRESSED);
        }
        if (keys[k].action == 1) {
            (void)engine_push_key(engine, keys[k].key, SM_KEY_RELEASED);
        }
    }
    bool dispatch_ok =
        engine_dispatch_pending_input(engine, errbuf, errcap);
    sm_clock_leave_main_guest(vm, main_guest_previous);
    if (!dispatch_ok) {
        return false;
    }

    int ran = 0;
    bool drain_previous = sm_clock_enter_main_guest(vm);
    bool drain_ok = sm_lcdui_drain_call_serially(vm, 16, &ran, errbuf,
                                                 errcap);
    sm_clock_leave_main_guest(vm, drain_previous);
    if (!drain_ok) {
        return false;
    }
    if (frame_trace != NULL && strstr(frame_trace, "main") != NULL) {
        fprintf(stderr, "j2me: trace: frame %d serially=%d\n", frame, ran);
        fflush(stderr);
    }

    int item_state_ran = 0;
    bool item_state_previous = sm_clock_enter_main_guest(vm);
    bool item_state_ok = sm_lcdui_drain_item_state(
        vm, 16, &item_state_ran, errbuf, errcap);
    sm_clock_leave_main_guest(vm, item_state_previous);
    if (!item_state_ok) {
        return false;
    }
    if (frame_trace != NULL && strstr(frame_trace, "main") != NULL) {
        fprintf(stderr, "j2me: trace: frame %d item_state=%d\n", frame,
                item_state_ran);
        fflush(stderr);
    }

    bool tick_previous = sm_clock_enter_main_guest(vm);
    bool tick_ok = sm_lcdui_tick(vm, errbuf, errcap);
    sm_clock_leave_main_guest(vm, tick_previous);
    if (!tick_ok) {
        return false;
    }

    bool need_paint = frame == 0 || frame_key ||
                      engine->config.paint_every_frame ||
                      vm->repaint_requests != engine->last_repaint ||
                      vm->repaint_waiting != 0;
    if (need_paint) {
        if (engine->frame_barrier) {
            int quiesce_budget = 2048;
            const char *quiesce_env = getenv("SHARME_QUIESCE");
            if (quiesce_env != NULL && atoi(quiesce_env) > 0) {
                quiesce_budget = atoi(quiesce_env);
            }
            sm_sched_frame_quiesce(vm, quiesce_budget);
        }
        bool painted = false;
        uint32_t repaint_before_paint = vm->repaint_requests;
        bool paint_previous = sm_clock_enter_main_guest(vm);
        uint64_t paint_started = sm_os_now_ms();
        bool paint_ok =
            sm_lcdui_paint_current(vm, &painted, errbuf, errcap);
        paint_ms = sm_os_now_ms() - paint_started;
        sm_clock_leave_main_guest(vm, paint_previous);
        if (!paint_ok) {
            return false;
        }
        /* A repaint() issued from inside paint() must stay pending for the
         * next frame. */
        engine->last_repaint = repaint_before_paint;
        engine->painted_any = engine->painted_any || painted;
        out->painted = painted;
    }
    out->need_paint = need_paint;
    out->paint_ms = paint_ms;

    bool release_previous = sm_clock_enter_main_guest(vm);
    for (int k = 0; k < key_count; k++) {
        if (keys[k].frame == frame && keys[k].action == 2) {
            (void)engine_push_key(engine, keys[k].key, SM_KEY_RELEASED);
        }
    }
    bool release_ok =
        engine_dispatch_pending_input(engine, errbuf, errcap);
    sm_clock_leave_main_guest(vm, release_previous);
    if (!release_ok) {
        return false;
    }

    if (frame_trace != NULL && strstr(frame_trace, "main") != NULL) {
        fprintf(stderr, "j2me: trace: frame %d painted=%d\n", frame,
                need_paint ? 1 : 0);
        fflush(stderr);
    }
    engine->frames_executed = frame + 1;
    out->stopping = vm->stopping;
    out->destroyed = vm->midlet_destroyed;
    out->paused = engine->paused || vm->midlet_paused;
    if (vm->midlet_destroyed || vm->stopping) {
        return true;
    }
    if (engine->config.frame_clock &&
        frame + 1 < engine->config.frames) {
        sm_clock_tick(vm, (uint32_t)(frame + 1));
        bool timer_previous = sm_clock_enter_main_guest(vm);
        sm_builtins_run_due_timers(vm);
        sm_clock_leave_main_guest(vm, timer_previous);
        if (engine->frame_barrier) {
            sm_sched_frame_advance(vm);
        }
    }
    if (frame_trace != NULL && strstr(frame_trace, "perf") != NULL &&
        frame % 60 == 0) {
        fprintf(stderr,
                "j2me: perf frame=%d work_ms=%llu paint_ms=%llu\n",
                frame, (unsigned long long)(sm_os_now_ms() - frame_started),
                (unsigned long long)paint_ms);
        fflush(stderr);
    }
    return true;
}

bool sm_engine_input_push(void *user, const SmInputEvent *event)
{
    SmEngine *engine = (SmEngine *)user;
    if (engine == NULL || engine->input_hub == NULL || event == NULL) {
        return false;
    }
    return sm_input_hub_push(engine->input_hub, event);
}

void sm_engine_set_font(SmEngine *engine, void *user, SmFontGlyphFn glyph)
{
    if (engine == NULL) {
        return;
    }
    engine->vm.font_user = user;
    engine->vm.font_glyph = glyph;
}

void sm_engine_set_http(SmEngine *engine, const SmHalHttp *http)
{
    if (engine == NULL) {
        return;
    }
    if (http != NULL) {
        engine->vm.http = *http;
    } else {
        memset(&engine->vm.http, 0, sizeof(engine->vm.http));
    }
}

void sm_engine_set_net(SmEngine *engine, const SmHalNet *net)
{
    if (engine == NULL) {
        return;
    }
    if (net != NULL) {
        engine->vm.net = *net;
    } else {
        memset(&engine->vm.net, 0, sizeof(engine->vm.net));
    }
}

void sm_engine_set_fs(SmEngine *engine, const SmHalFs *fs)
{
    if (engine == NULL) {
        return;
    }
    if (fs != NULL) {
        engine->vm.fs = *fs;
    } else {
        memset(&engine->vm.fs, 0, sizeof(engine->vm.fs));
    }
}

void sm_engine_set_charset(SmEngine *engine, const SmHalCharset *charset)
{
    if (engine == NULL) {
        return;
    }
    if (charset != NULL) {
        engine->vm.charset = *charset;
    } else {
        memset(&engine->vm.charset, 0, sizeof(engine->vm.charset));
    }
}

SmAudioMixer *sm_engine_audio_mixer(SmEngine *engine)
{
    return engine != NULL ? engine->vm.audio : NULL;
}

void sm_engine_stop(SmEngine *engine)
{
    if (engine != NULL) {
        engine->vm.stopping = true;
    }
}

const uint32_t *sm_engine_surface(const SmEngine *engine)
{
    return engine != NULL ? engine->vm.surface : NULL;
}

int sm_engine_surface_width(const SmEngine *engine)
{
    return engine != NULL ? engine->vm.surface_width : 0;
}

int sm_engine_surface_height(const SmEngine *engine)
{
    return engine != NULL ? engine->vm.surface_height : 0;
}

void sm_engine_status(const SmEngine *engine, SmEngineStatus *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (engine == NULL) {
        return;
    }
    out->destroyed = engine->vm.midlet_destroyed;
    out->paused = engine->paused || engine->vm.midlet_paused;
    out->stopping = engine->vm.stopping;
    out->painted_any = engine->painted_any;
    out->frames_executed = engine->frames_executed;
    out->frame_hash = sm_lcdui_frame_hash(&engine->vm);
}

void sm_engine_destroy(SmEngine *engine)
{
    if (engine == NULL) {
        return;
    }
    if (engine->vm_initialized) {
        if (engine->config.frame_clock) {
            if (engine->frame_barrier) {
                sm_sched_frame_end(&engine->vm);
            }
            sm_clock_set_frame_driven(&engine->vm, false);
        }
        sm_sched_destroy(&engine->vm);
        if (engine->loader_initialized) {
            sm_class_loader_destroy(&engine->loader);
        }
        sm_vm_destroy(&engine->vm);
    }
    if (engine->input_hub != NULL) {
        sm_input_hub_destroy(engine->input_hub);
    }
    free(engine);
}
