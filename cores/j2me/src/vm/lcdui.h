#ifndef J2ME_VM_LCDUI_H
#define J2ME_VM_LCDUI_H

#include "hal/input.h"
#include "vm/vm.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* SmKeyAction is defined by hal/input.h so the backend sources, the hub and
 * the LCDUI dispatcher all use the same enum. */

/* MIDP game action for a key code, reusing the same device key map as
 * Canvas.getGameAction(): game keys -1..-9 plus the ITU-T 2/4/6/8/5 keys.
 * Returns 0 when the key has no game action. */
int32_t sm_lcdui_game_action_for_key(int32_t key_code);

/* GameCanvas state bit (1 << game action) for a key code; 0 when the key has
 * no game action.  GameCanvas javadoc defines these bits as 1 << action. */
int32_t sm_lcdui_key_state_bit(int32_t key_code);

/* GameCanvas.getKeyStates() lock-step read: returns pressed|latched and
 * clears the latch.  Callers must first verify the canvas is shown; hidden
 * reads return 0 without consuming the latch. */
int32_t sm_lcdui_read_key_states(SmVm *vm);

/* Drops pressed/latched state (screen shown or app resumed).  Held keys must
 * be pressed again to register, per the GameCanvas javadoc. */
void sm_lcdui_reset_key_states(SmVm *vm);

/* Runs per-frame LCDUI housekeeping (Alert timeout).  Called before the
 * engine decides whether a repaint is needed. */
bool sm_lcdui_tick(SmVm *vm, char *errbuf, size_t errcap);

/* High-level screen key routing (no guest-visible keyPressed native):
 * Form focuses/actuates items and forwards to CustomItem.keyPressed;
 * Alert dismisses on any key. */
bool sm_lcdui_dispatch_form_key(SmVm *vm, SmObject *form, int32_t key,
                                char *errbuf, size_t errcap);
bool sm_lcdui_dismiss_alert(SmVm *vm, char *errbuf, size_t errcap);

/* Paints the current Displayable once into vm->surface.  When no Display or
 * current Displayable exists, returns true with *painted = false. */
bool sm_lcdui_paint_current(SmVm *vm, bool *painted, char *errbuf,
                            size_t errcap);

/* Delivers one key to the current Displayable.  Missing handlers are a no-op,
 * matching MIDP's protected callback defaults for our minimal Canvas. */
bool sm_lcdui_dispatch_key(SmVm *vm, int32_t key_code, SmKeyAction action,
                           char *errbuf, size_t errcap);

/* Drains up to max queued Display.callSerially(Runnable) targets.  This is
 * the host/device event-loop seam; returns the number actually invoked. */
bool sm_lcdui_drain_call_serially(SmVm *vm, int max, int *ran,
                                  char *errbuf, size_t errcap);

/* Queues the Form's ItemStateListener callback (C# oracle posts this to the
 * engine event queue; it must not run inside Form.keyPressed). */
bool sm_lcdui_queue_item_state(SmVm *vm, SmValue form, SmValue item,
                               char *errbuf, size_t errcap);
bool sm_lcdui_drain_item_state(SmVm *vm, int max, int *ran, char *errbuf,
                               size_t errcap);

uint32_t sm_lcdui_frame_hash(const SmVm *vm);

#endif
