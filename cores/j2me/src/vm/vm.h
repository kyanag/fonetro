#ifndef J2ME_VM_VM_H
#define J2ME_VM_VM_H

#include "common/audio.h"
#include "hal/charset.h"
#include "hal/font.h"
#include "hal/fs.h"
#include "hal/http.h"
#include "hal/net.h"
#include "hal/rms.h"
#include "vm/class_registry.h"
#include "vm/heap.h"
#include "vm/native.h"

#define SM_SCREEN_WIDTH 240
#define SM_SCREEN_HEIGHT 320

struct SmScheduler;
struct SmOsMutex;

/* Open-store identity table.  RecordStore.openRecordStore() must return the
 * same object for the same name while it is open.  The VM owns the nodes; the
 * heap owns the store objects. */
typedef struct SmRmsOpenStore {
    char *name;
    SmObject *store;
    struct SmRmsOpenStore *next;
} SmRmsOpenStore;

#define SM_STRING_INTERN_BUCKETS 1024
typedef struct SmInternedString {
    struct SmInternedString *next;
    uint32_t hash;
    uint32_t length;
    SmArray *chars;
    SmValue value;
} SmInternedString;

typedef struct SmVm {
    SmHeap heap;
    SmClassRegistry classes;
    SmNativeRegistry natives;
    CfClass *builtin_classes[256];
    size_t builtin_count;
    bool has_pending_exception;
    SmValue pending_exception;
    SmAudioMixer *audio;
    bool midlet_destroyed;
    bool midlet_paused;
    bool midlet_resume_requested;

    /* Headless LCDUI surface.  The PC host paints into this buffer; the
     * device HAL will eventually present it. */
    uint32_t *surface;
    int surface_width;
    int surface_height;
    SmValue display; /* javax/microedition/lcdui/Display singleton */
    /* GameCanvas.getKeyStates() state.  Updated by every key event before it
     * reaches the guest; the latch survives until a read (or a screen show,
     * which starts with all keys up per the GameCanvas javadoc). */
    int32_t key_pressed_mask;
    int32_t key_latched_mask;
    /* Host/device resource resolver used by Class.getResourceAsStream(). */
    void *resource_user;
    bool (*resource_read)(void *user, const char *name, uint8_t **data,
                          size_t *size, char *errbuf, size_t errcap);
    /* Host/device MIDlet property resolver used by MIDlet.getAppProperty(). */
    void *property_user;
    const char *(*property_get)(void *user, const char *name);
    /* Optional RMS persistence backend.  Core keeps the record objects in
     * memory; the host/device supplies a store blob for open/save. */
    void *rms_user;
    SmRmsLoadFn rms_load;
    SmRmsSaveFn rms_save;
    SmRmsDeleteFn rms_delete;
    SmRmsListFn rms_list;
    SmRmsOpenStore *rms_open_stores;
    /* Optional high-level HTTP(S) backend for javax.microedition.io. */
    SmHalHttp http;
    /* Optional raw TCP backend for javax.microedition.io.SocketConnection. */
    SmHalNet net;
    /* Optional JSR-75 filesystem backend (sandbox path operations). */
    SmHalFs fs;
    /* Optional CJK charset backend for java.lang.String encodings. */
    SmHalCharset charset;
    /* JVM string-literal pool (ldc and String.intern). */
    SmInternedString **string_intern;
    uint32_t string_intern_count;
    /* Optional CJK font backend; see hal/font.h. */
    void *font_user;
    SmFontGlyphFn font_glyph;
    uint32_t paint_frames;
    uint32_t repaint_requests;
    uint32_t painted_requests;
    uint32_t repaint_waiting;
    /* Guest-visible time source.  Wall mode uses the HAL clock plus a per-VM
     * epoch; frame mode is driven by the host frame loop (see vm/clock.h). */
    bool clock_frame_mode;
    bool clock_frame_driven;
    bool clock_main_guest;
    int clock_fps;
    int64_t clock_epoch_offset_ms;
    int64_t clock_ms;
    int64_t clock_main_guest_ms;
    uint32_t clock_frame;
    struct SmOsMutex *clock_mutex;
    /* Run-once queue behind Display.callSerially().  The host event loop
     * drains it between frames; a real device HAL will drive the same seam. */
    SmValue call_serially[32];
    int call_serially_head;
    int call_serially_count;
    /* ItemStateListener callbacks are posted, not delivered inside the key
     * handler (C# oracle DisplayEngine.PostItemState).  The engine drains this
     * after input dispatch and before painting. */
    SmValue item_state_forms[32];
    SmValue item_state_items[32];
    int item_state_head;
    int item_state_count;
    struct SmScheduler *scheduler;
    bool stopping;
} SmVm;

void sm_vm_init(SmVm *vm);
void sm_vm_destroy(SmVm *vm);
bool sm_builtins_install(SmVm *vm);
bool sm_builtins_class_literal(SmVm *vm, const char *internal_name,
                               SmValue *result);
void sm_builtins_destroy(SmVm *vm);
void sm_builtins_run_due_timers(SmVm *vm);
bool sm_vm_new_exception(SmVm *vm, const char *class_name, SmValue *out);
bool sm_vm_raise_exception(SmVm *vm, const char *class_name);
bool sm_vm_new_string(SmVm *vm, const uint8_t *bytes, uint16_t length,
                      SmValue *out);
bool sm_vm_intern_string(SmVm *vm, const uint8_t *bytes, uint16_t length,
                         SmValue *out);
bool sm_vm_intern_value(SmVm *vm, SmValue value, SmValue *out);
void sm_vm_string_intern_destroy(SmVm *vm);
void sm_vm_clear_pending_exception(SmVm *vm);

#endif
