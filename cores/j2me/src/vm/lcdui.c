#include "vm/lcdui.h"

#include "hal/thread.h"
#include "vm/class_registry.h"
#include "vm/heap.h"
#include "vm/interpreter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>


static const CfClass *find_class(const SmVm *vm, const char *name)
{
    return sm_class_registry_find_cstr(&vm->classes, name);
}

int32_t sm_lcdui_game_action_for_key(int32_t key_code)
{
    switch (key_code) {
    case -1: return 1;  /* UP */
    case -2: return 6;  /* DOWN */
    case -3: return 2;  /* LEFT */
    case -4: return 5;  /* RIGHT */
    case -5: return 8;  /* FIRE */
    case -6: return 9;  /* GAME_A */
    case -7: return 10; /* GAME_B */
    case -8: return 11; /* GAME_C */
    case -9: return 12; /* GAME_D */
    /* MIDP implementations conventionally map the ITU-T keys 2/4/6/8/5 to
     * the directional/fire actions too (see InputMap.GameAction in the C#
     * oracle).  Games that only expose numeric movement keys rely on this. */
    case 50: return 1;  /* '2' -> UP */
    case 56: return 6;  /* '8' -> DOWN */
    case 52: return 2;  /* '4' -> LEFT */
    case 54: return 5;  /* '6' -> RIGHT */
    case 53: return 8;  /* '5' -> FIRE */
    default: return 0;
    }
}

int32_t sm_lcdui_key_state_bit(int32_t key_code)
{
    int32_t action = sm_lcdui_game_action_for_key(key_code);
    return action != 0 ? (int32_t)(1u << (uint32_t)action) : 0;
}

int32_t sm_lcdui_read_key_states(SmVm *vm)
{
    if (vm == NULL) {
        return 0;
    }
    int32_t state = vm->key_pressed_mask | vm->key_latched_mask;
    vm->key_latched_mask = 0;
    return state;
}

void sm_lcdui_reset_key_states(SmVm *vm)
{
    if (vm != NULL) {
        vm->key_pressed_mask = 0;
        vm->key_latched_mask = 0;
    }
}

static bool is_game_key(int32_t key_code)
{
    return key_code >= -9 && key_code <= -1;
}

/* GameCanvas(suppressKeyEvents=true): game keys skip keyPressed/keyReleased
 * but still update the polled state.  Numeric/star/pound keys are never
 * suppressed (oracle DisplayEngine.DispatchKey). */
static bool suppresses_game_keys(SmVm *vm, const SmObject *displayable)
{
    const CfClass *gamecanvas =
        find_class(vm, "javax/microedition/lcdui/game/GameCanvas");
    if (gamecanvas == NULL || displayable == NULL ||
        !sm_class_is_assignable(&vm->classes, gamecanvas,
                                displayable->clazz)) {
        return false;
    }
    int field = cf_find_field(gamecanvas, "suppress", "Z");
    if (field < 0) {
        return false;
    }
    SmValue value;
    if (!sm_object_get_field(displayable, gamecanvas, (uint16_t)field,
                             &value)) {
        return false;
    }
    return sm_value_as_int(value) != 0;
}

static bool current_displayable(SmVm *vm, SmObject **out, char *errbuf,
                                size_t errcap)
{
    *out = NULL;
    if (vm->display.tag != SM_VALUE_REF || vm->display.as.ref == NULL) {
        return true;
    }
    const CfClass *display = find_class(vm, "javax/microedition/lcdui/Display");
    if (display == NULL) {
        (void)snprintf(errbuf, errcap, "Display class missing");
        return false;
    }
    int field = cf_find_field(display, "current",
                              "Ljavax/microedition/lcdui/Displayable;");
    if (field < 0) {
        (void)snprintf(errbuf, errcap, "Display.current field missing");
        return false;
    }
    SmValue value;
    if (!sm_object_get_field((SmObject *)vm->display.as.ref, display,
                             (uint16_t)field, &value)) {
        (void)snprintf(errbuf, errcap, "cannot read Display.current");
        return false;
    }
    if (value.tag == SM_VALUE_REF && value.as.ref != NULL &&
        sm_ref_is_object(value.as.ref)) {
        *out = (SmObject *)value.as.ref;
    }
    return true;
}

static bool set_int_field(SmObject *object, const CfClass *clazz,
                          const char *name, int32_t value, char *errbuf,
                          size_t errcap)
{
    int field = cf_find_field(clazz, name, "I");
    if (field < 0) {
        (void)snprintf(errbuf, errcap, "%s.%s missing",
                       (const char *)cf_class_name(clazz, clazz->this_class,
                                                   NULL),
                       name);
        return false;
    }
    return sm_object_set_field(object, clazz, (uint16_t)field,
                               sm_value_int(value));
}

static bool new_graphics(SmVm *vm, SmValue *out, char *errbuf, size_t errcap)
{
    const CfClass *graphics =
        find_class(vm, "javax/microedition/lcdui/Graphics");
    if (graphics == NULL) {
        (void)snprintf(errbuf, errcap, "Graphics class missing");
        return false;
    }
    SmObject *object = sm_heap_new_object(&vm->heap, graphics);
    if (object == NULL) {
        (void)snprintf(errbuf, errcap, "cannot allocate Graphics");
        return false;
    }
    if (!set_int_field(object, graphics, "color", 0, errbuf, errcap) ||
        !set_int_field(object, graphics, "tx", 0, errbuf, errcap) ||
        !set_int_field(object, graphics, "ty", 0, errbuf, errcap) ||
        !set_int_field(object, graphics, "clip_x", 0, errbuf, errcap) ||
        !set_int_field(object, graphics, "clip_y", 0, errbuf, errcap) ||
        !set_int_field(object, graphics, "clip_w", vm->surface_width, errbuf,
                       errcap) ||
        !set_int_field(object, graphics, "clip_h", vm->surface_height, errbuf,
                       errcap)) {
        return false;
    }
    *out = sm_value_ref(object);
    return true;
}

bool sm_lcdui_paint_current(SmVm *vm, bool *painted, char *errbuf,
                            size_t errcap)
{
    if (vm == NULL) {
        return false;
    }
    const char *trace = getenv("SHARME_TRACE");
    if (trace != NULL && strstr(trace, "paint") != NULL) {
        fprintf(stderr, "j2me: trace: paint current enter\n");
        fflush(stderr);
    }
    if (painted != NULL) {
        *painted = false;
    }
    SmObject *displayable = NULL;
    if (!current_displayable(vm, &displayable, errbuf, errcap)) {
        return false;
    }
    if (displayable == NULL) {
        return true;
    }

    SmValue graphics;
    if (!new_graphics(vm, &graphics, errbuf, errcap)) {
        return false;
    }
    const CfClass *declaring = NULL;
    uint16_t method = 0;
    if (!sm_resolve_method(&vm->classes, displayable->clazz, "paint",
                           "(Ljavax/microedition/lcdui/Graphics;)V",
                           &declaring, &method)) {
        /* A bare Displayable has no paint callback; that is not an error. */
        return true;
    }
    /* The oracle's DisplayEngine dispatches Canvas.paint into the same Frame
     * surface without clearing it first.  A game may paint only on some
     * repaint ticks (33 alternates a drawn tick with an empty one); clearing
     * here turns those ticks into a black/transparent frame. */
    SmValue args[2];
    args[0] = sm_value_ref(displayable);
    args[1] = graphics;
    if (trace != NULL && strstr(trace, "paint") != NULL) {
        fprintf(stderr, "j2me: trace: paint enter\n");
        fflush(stderr);
    }
    SmInterpResult result = sm_interpret(vm, declaring, method, args, 2);
    if (trace != NULL && strstr(trace, "paint") != NULL) {
        fprintf(stderr, "j2me: trace: paint exit %s: %s\n",
                sm_interp_status_name(result.status), result.message);
        fflush(stderr);
    }
    if (result.status != SM_INTERP_OK) {
        if (result.status == SM_INTERP_EXCEPTION &&
            result.value.tag == SM_VALUE_REF && result.value.as.ref != NULL &&
            sm_ref_is_object(result.value.as.ref)) {
            const SmObject *exception = (const SmObject *)result.value.as.ref;
            uint16_t name_length = 0;
            const uint8_t *name = cf_class_name(
                exception->clazz, exception->clazz->this_class, &name_length);
            (void)snprintf(errbuf, errcap, "paint: %s: %.*s: %s",
                           sm_interp_status_name(result.status),
                           (int)name_length,
                           name != NULL ? (const char *)name : "?",
                           result.message);
        } else {
            (void)snprintf(errbuf, errcap, "paint: %s: %s",
                           sm_interp_status_name(result.status),
                           result.message);
        }
        return false;
    }
    vm->paint_frames++;
    vm->painted_requests = vm->repaint_requests;
    if (painted != NULL) {
        *painted = true;
    }
    return true;
}

static bool trace_int_field(const SmObject *object, const CfClass *clazz,
                            const char *name, int32_t *out)
{
    int field = cf_find_field(clazz, name, "I");
    if (field < 0 || object == NULL) {
        return false;
    }
    SmValue value;
    if (!sm_object_get_field(object, clazz, (uint16_t)field, &value) ||
        value.tag != SM_VALUE_INT) {
        return false;
    }
    *out = value.as.i;
    return true;
}

static void trace_key_state(SmVm *vm, const SmObject *displayable,
                            const char *where, int32_t key_code)
{
    const char *trace = getenv("SHARME_TRACE");
    if (trace == NULL || strstr(trace, "state") == NULL ||
        displayable == NULL) {
        return;
    }
    const CfClass *clazz = displayable->clazz;
    int32_t byi = -1;
    int32_t bdi = -1;
    int32_t ui = -1;
    int32_t fori = -1;
    int32_t eci = -1;
    int32_t edi = -1;
    (void)trace_int_field(displayable, clazz, "bY", &byi);
    (void)trace_int_field(displayable, clazz, "U", &ui);
    (void)trace_int_field(displayable, clazz, "ec", &eci);
    (void)trace_int_field(displayable, clazz, "ed", &edi);
    int bdi_field = cf_find_field(clazz, "bD", "I");
    if (bdi_field >= 0) {
        SmClassState *state = sm_heap_class_state(&vm->heap, clazz);
        if (state != NULL && state->statics != NULL) {
            SmValue value = state->statics[bdi_field];
            if (value.tag == SM_VALUE_INT) {
                bdi = value.as.i;
            }
        }
    }
    int b_field = cf_find_field(clazz, "e", "Lpal/b;");
    if (b_field >= 0) {
        SmValue value;
        if (sm_object_get_field(displayable, clazz, (uint16_t)b_field,
                                &value) &&
            value.tag == SM_VALUE_REF && value.as.ref != NULL &&
            sm_ref_is_object(value.as.ref)) {
            const SmObject *b = (const SmObject *)value.as.ref;
            (void)trace_int_field(b, b->clazz, "for", &fori);
        }
    }
    uint16_t name_length = 0;
    const uint8_t *name =
        cf_class_name(clazz, clazz->this_class, &name_length);
    fprintf(stderr,
            "j2me: trace: state %s key=%d class=%.*s bYI=%d bDI=%d "
            "UI=%d forI=%d ecI=%d edI=%d\n",
            where, (int)key_code, (int)name_length,
            name != NULL ? (const char *)name : "?", (int)byi, (int)bdi,
            (int)ui, (int)fori, (int)eci, (int)edi);
    fflush(stderr);
}

bool sm_lcdui_dispatch_key(SmVm *vm, int32_t key_code, SmKeyAction action,
                           char *errbuf, size_t errcap)
{
    if (vm == NULL) {
        return false;
    }
    /* MIDP GameCanvas.getKeyStates() is updated for every key event, before
     * the guest decision to deliver it (oracle DisplayEngine.UpdatePressed).
     * A press also latches so a fast tap is not lost by a slow poll loop. */
    int32_t bit = sm_lcdui_key_state_bit(key_code);
    if (bit != 0) {
        if (action == SM_KEY_RELEASED) {
            vm->key_pressed_mask &= ~bit;
        } else {
            vm->key_pressed_mask |= bit;
            vm->key_latched_mask |= bit;
        }
    }
    SmObject *displayable = NULL;
    if (!current_displayable(vm, &displayable, errbuf, errcap)) {
        return false;
    }
    if (displayable == NULL) {
        return true;
    }
    if (action != SM_KEY_RELEASED) {
        const CfClass *form =
            find_class(vm, "javax/microedition/lcdui/Form");
        if (form != NULL &&
            sm_class_is_assignable(&vm->classes, form,
                                   displayable->clazz)) {
            return sm_lcdui_dispatch_form_key(vm, displayable, key_code,
                                              errbuf, errcap);
        }
        const CfClass *alert =
            find_class(vm, "javax/microedition/lcdui/Alert");
        if (alert != NULL &&
            sm_class_is_assignable(&vm->classes, alert,
                                   displayable->clazz)) {
            return sm_lcdui_dismiss_alert(vm, errbuf, errcap);
        }
    }
    if (is_game_key(key_code) &&
        suppresses_game_keys(vm, displayable)) {
        return true;
    }
    const char *name = "keyPressed";
    if (action == SM_KEY_RELEASED) {
        name = "keyReleased";
    } else if (action == SM_KEY_REPEATED) {
        name = "keyRepeated";
    }
    const CfClass *declaring = NULL;
    uint16_t method = 0;
    if (!sm_resolve_method(&vm->classes, displayable->clazz, name, "(I)V",
                           &declaring, &method)) {
        return true;
    }
    SmValue args[2];
    args[0] = sm_value_ref(displayable);
    args[1] = sm_value_int(key_code);
    trace_key_state(vm, displayable, "before", key_code);
    SmInterpResult result = sm_interpret(vm, declaring, method, args, 2);
    trace_key_state(vm, displayable, "after", key_code);
    if (result.status != SM_INTERP_OK) {
        (void)snprintf(errbuf, errcap, "%s: %s: %s", name,
                       sm_interp_status_name(result.status), result.message);
        return false;
    }
    return true;
}

bool sm_lcdui_drain_call_serially(SmVm *vm, int max, int *ran,
                                  char *errbuf, size_t errcap)
{
    if (ran != NULL) {
        *ran = 0;
    }
    if (vm == NULL) {
        return false;
    }
    for (int i = 0; i < max && vm->call_serially_count > 0; i++) {
        SmValue runnable = vm->call_serially[vm->call_serially_head];
        vm->call_serially[vm->call_serially_head] = sm_value_void();
        vm->call_serially_head =
            (vm->call_serially_head + 1) %
            (int)(sizeof(vm->call_serially) / sizeof(vm->call_serially[0]));
        vm->call_serially_count--;
        if (runnable.tag != SM_VALUE_REF || runnable.as.ref == NULL ||
            !sm_ref_is_object(runnable.as.ref)) {
            continue;
        }
        SmObject *object = (SmObject *)runnable.as.ref;
        const CfClass *declaring = NULL;
        uint16_t method = 0;
        if (!sm_resolve_method(&vm->classes, object->clazz, "run", "()V",
                               &declaring, &method)) {
            continue;
        }
        SmValue receiver = runnable;
        SmInterpResult result = sm_interpret(vm, declaring, method, &receiver,
                                             1);
        if (result.status != SM_INTERP_OK) {
            if (errbuf != NULL && errcap > 0) {
                (void)snprintf(errbuf, errcap, "callSerially.run: %s: %s",
                               sm_interp_status_name(result.status),
                               result.message);
            }
            return false;
        }
        if (ran != NULL) {
            (*ran)++;
        }
    }
    return true;
}

bool sm_lcdui_queue_item_state(SmVm *vm, SmValue form, SmValue item,
                               char *errbuf, size_t errcap)
{
    if (vm == NULL || form.tag != SM_VALUE_REF || form.as.ref == NULL ||
        item.tag != SM_VALUE_REF || item.as.ref == NULL) {
        return true;
    }
    size_t capacity = sizeof(vm->item_state_forms) /
                      sizeof(vm->item_state_forms[0]);
    if ((size_t)vm->item_state_count >= capacity) {
        (void)snprintf(errbuf, errcap, "ItemStateListener queue full");
        return false;
    }
    int tail = (vm->item_state_head + vm->item_state_count) % (int)capacity;
    vm->item_state_forms[tail] = form;
    vm->item_state_items[tail] = item;
    vm->item_state_count++;
    return true;
}

bool sm_lcdui_drain_item_state(SmVm *vm, int max, int *ran, char *errbuf,
                               size_t errcap)
{
    if (ran != NULL) {
        *ran = 0;
    }
    if (vm == NULL) {
        return false;
    }
    const CfClass *form_class =
        find_class(vm, "javax/microedition/lcdui/Form");
    if (form_class == NULL) {
        return true;
    }
    int listener_field = cf_find_field(
        form_class, "stateListener",
        "Ljavax/microedition/lcdui/ItemStateListener;");
    size_t capacity = sizeof(vm->item_state_forms) /
                      sizeof(vm->item_state_forms[0]);
    for (int i = 0; i < max && vm->item_state_count > 0; i++) {
        SmValue form = vm->item_state_forms[vm->item_state_head];
        SmValue item = vm->item_state_items[vm->item_state_head];
        vm->item_state_forms[vm->item_state_head] = sm_value_void();
        vm->item_state_items[vm->item_state_head] = sm_value_void();
        vm->item_state_head =
            (vm->item_state_head + 1) % (int)capacity;
        vm->item_state_count--;
        if (form.tag != SM_VALUE_REF || form.as.ref == NULL ||
            !sm_ref_is_object(form.as.ref) || item.tag != SM_VALUE_REF ||
            item.as.ref == NULL || !sm_ref_is_object(item.as.ref) ||
            listener_field < 0) {
            continue;
        }
        SmValue listener;
        if (!sm_object_get_field((SmObject *)form.as.ref, form_class,
                                 (uint16_t)listener_field, &listener) ||
            listener.tag != SM_VALUE_REF || listener.as.ref == NULL ||
            !sm_ref_is_object(listener.as.ref)) {
            continue;
        }
        SmObject *target = (SmObject *)listener.as.ref;
        const CfClass *declaring = NULL;
        uint16_t method = 0;
        if (!sm_resolve_method(&vm->classes, target->clazz,
                               "itemStateChanged",
                               "(Ljavax/microedition/lcdui/Item;)V",
                               &declaring, &method)) {
            continue;
        }
        SmValue args[2] = {listener, item};
        SmInterpResult result =
            sm_interpret(vm, declaring, method, args, 2);
        if (result.status != SM_INTERP_OK) {
            (void)snprintf(errbuf, errcap, "itemStateChanged: %s: %s",
                           sm_interp_status_name(result.status),
                           result.message);
            return false;
        }
        if (ran != NULL) {
            (*ran)++;
        }
    }
    return true;
}

uint32_t sm_lcdui_frame_hash(const SmVm *vm)
{
    if (vm == NULL || vm->surface == NULL) {
        return 0;
    }
    uint32_t hash = 2166136261u;
    const uint8_t *bytes = (const uint8_t *)vm->surface;
    size_t length = (size_t)vm->surface_width * (size_t)vm->surface_height *
                    sizeof(uint32_t);
    for (size_t i = 0; i < length; i++) {
        hash ^= bytes[i];
        hash *= 16777619u;
    }
    return hash;
}
