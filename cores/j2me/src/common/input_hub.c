#include "hal/input.h"

#include "hal/thread.h"

#include <stdlib.h>
#include <string.h>

/* Portable input hub: one ordered stream for all sources.
 *
 * The queue is a fixed ring.  Press/release state is tracked per MIDP key as
 * a 64-bit mask of (source, source_id) holders, so two sources can hold the
 * same key without generating a duplicate press or an early release.
 *
 * Push is safe from any source task/callback.  Drain is VM-thread only.
 */

#define SM_INPUT_HUB_DEFAULT_CAPACITY 128
#define SM_INPUT_HUB_MAX_CAPACITY 4096
#define SM_INPUT_HUB_MAX_KEYS 64
#define SM_INPUT_HUB_SOURCE_IDS 8

typedef struct SmInputSlot {
    int32_t key_code;
    uint64_t held;
} SmInputSlot;

struct SmInputHub {
    SmOsMutex *lock;
    SmInputEvent *events;
    int capacity;
    int head;
    int count;
    SmInputSlot slots[SM_INPUT_HUB_MAX_KEYS];
    int slot_count;
    uint32_t seq;
    uint64_t dropped;
    bool visible;
};

static SmInputEvent *queue_at(SmInputHub *hub, int index)
{
    return &hub->events[(hub->head + index) % hub->capacity];
}

static void queue_remove_at(SmInputHub *hub, int index)
{
    for (int i = index; i + 1 < hub->count; i++) {
        *queue_at(hub, i) = *queue_at(hub, i + 1);
    }
    hub->count--;
}

static void queue_assign_seq(SmInputHub *hub, SmInputEvent *event)
{
    hub->seq++;
    event->seq = hub->seq;
}

/* Under hub->lock.  Returns false only for an incoming press that had to be
 * dropped (the caller rolls the held bit back so a later release stays
 * matched).  Releases force room by dropping the oldest queued event: a lost
 * release is worse than a lost press (it leaves a key stuck). */
static bool queue_enqueue_locked(SmInputHub *hub, SmInputEvent event)
{
    if (hub->count < hub->capacity) {
        queue_assign_seq(hub, &event);
        *queue_at(hub, hub->count) = event;
        hub->count++;
        return true;
    }
    hub->dropped++;
    if (event.action == SM_KEY_REPEATED) {
        return true;
    }
    if (event.action == SM_KEY_RELEASED) {
        queue_remove_at(hub, 0);
        queue_assign_seq(hub, &event);
        *queue_at(hub, hub->count) = event;
        hub->count++;
        return true;
    }
    return false;
}

static SmInputSlot *slot_find_or_add_locked(SmInputHub *hub, int32_t key_code)
{
    for (int i = 0; i < hub->slot_count; i++) {
        if (hub->slots[i].key_code == key_code) {
            return &hub->slots[i];
        }
    }
    if (hub->slot_count >= SM_INPUT_HUB_MAX_KEYS) {
        return NULL;
    }
    SmInputSlot *slot = &hub->slots[hub->slot_count++];
    slot->key_code = key_code;
    slot->held = 0;
    return slot;
}

static uint64_t source_bit(uint8_t source, uint8_t source_id)
{
    return 1ULL << (unsigned)(source * SM_INPUT_HUB_SOURCE_IDS + source_id);
}

SmInputHub *sm_input_hub_create(int queue_capacity)
{
    if (queue_capacity <= 0) {
        queue_capacity = SM_INPUT_HUB_DEFAULT_CAPACITY;
    }
    if (queue_capacity > SM_INPUT_HUB_MAX_CAPACITY) {
        queue_capacity = SM_INPUT_HUB_MAX_CAPACITY;
    }
    SmInputHub *hub = (SmInputHub *)calloc(1, sizeof(*hub));
    if (hub == NULL) {
        return NULL;
    }
    hub->events =
        (SmInputEvent *)calloc((size_t)queue_capacity, sizeof(SmInputEvent));
    if (hub->events == NULL) {
        free(hub);
        return NULL;
    }
    hub->lock = sm_os_mutex_create();
    if (hub->lock == NULL) {
        free(hub->events);
        free(hub);
        return NULL;
    }
    hub->capacity = queue_capacity;
    hub->visible = true;
    return hub;
}

void sm_input_hub_destroy(SmInputHub *hub)
{
    if (hub == NULL) {
        return;
    }
    if (hub->lock != NULL) {
        sm_os_mutex_destroy(hub->lock);
    }
    free(hub->events);
    free(hub);
}

bool sm_input_hub_push(SmInputHub *hub, const SmInputEvent *event)
{
    if (hub == NULL || event == NULL) {
        return false;
    }
    if (event->source >= (uint8_t)SM_KEY_SOURCE_COUNT ||
        event->source_id >= SM_INPUT_HUB_SOURCE_IDS) {
        return false;
    }
    if (event->action < SM_KEY_PRESSED || event->action > SM_KEY_REPEATED) {
        return false;
    }

    sm_os_mutex_lock(hub->lock);
    if (!hub->visible) {
        sm_os_mutex_unlock(hub->lock);
        return true; /* Hidden app: source events are intentionally ignored. */
    }

    SmInputSlot *slot = slot_find_or_add_locked(hub, event->key_code);
    if (slot == NULL) {
        /* Key table full: forward without merge rather than losing input. */
        (void)queue_enqueue_locked(hub, *event);
        sm_os_mutex_unlock(hub->lock);
        return true;
    }

    const uint64_t bit = source_bit(event->source, event->source_id);
    if (event->action == SM_KEY_PRESSED) {
        if ((slot->held & bit) == 0) {
            const bool was_empty = slot->held == 0;
            slot->held |= bit;
            if (was_empty && !queue_enqueue_locked(hub, *event)) {
                /* Queue full: undo the held bit so the matching release does
                 * not produce a release-only event later. */
                slot->held &= ~bit;
            }
        }
    } else if (event->action == SM_KEY_RELEASED) {
        if ((slot->held & bit) != 0) {
            slot->held &= ~bit;
            if (slot->held == 0) {
                (void)queue_enqueue_locked(hub, *event);
            }
        }
    } else if (slot->held != 0) {
        (void)queue_enqueue_locked(hub, *event);
    }

    sm_os_mutex_unlock(hub->lock);
    return true;
}

int sm_input_hub_drain(SmInputHub *hub, SmInputEvent *out, int max)
{
    if (hub == NULL || out == NULL || max <= 0) {
        return 0;
    }
    sm_os_mutex_lock(hub->lock);
    int n = hub->count < max ? hub->count : max;
    for (int i = 0; i < n; i++) {
        out[i] = *queue_at(hub, i);
    }
    hub->head = (hub->head + n) % hub->capacity;
    hub->count -= n;
    sm_os_mutex_unlock(hub->lock);
    return n;
}

static int append_release(SmInputEvent *out, int count, int32_t key_code,
                          uint8_t source, uint8_t source_id)
{
    if (count >= SM_INPUT_HUB_MAX_KEYS) {
        return count;
    }
    SmInputEvent event;
    memset(&event, 0, sizeof(event));
    event.key_code = key_code;
    event.action = SM_KEY_RELEASED;
    event.source = source;
    event.source_id = source_id;
    event.time_ms = (uint32_t)sm_os_now_ms();
    out[count++] = event;
    return count;
}

static void sort_releases(SmInputEvent *events, int count)
{
    for (int i = 1; i < count; i++) {
        SmInputEvent value = events[i];
        int j = i - 1;
        while (j >= 0 && events[j].key_code > value.key_code) {
            events[j + 1] = events[j];
            j--;
        }
        events[j + 1] = value;
    }
}

void sm_input_hub_release_instance(SmInputHub *hub, uint8_t source,
                                   uint8_t source_id)
{
    if (hub == NULL || source >= (uint8_t)SM_KEY_SOURCE_COUNT ||
        source_id >= SM_INPUT_HUB_SOURCE_IDS) {
        return;
    }
    const uint64_t bit = source_bit(source, source_id);
    SmInputEvent releases[SM_INPUT_HUB_MAX_KEYS];
    int count = 0;

    sm_os_mutex_lock(hub->lock);
    for (int i = 0; i < hub->slot_count; i++) {
        SmInputSlot *slot = &hub->slots[i];
        if ((slot->held & bit) == 0) {
            continue;
        }
        slot->held &= ~bit;
        if (slot->held == 0) {
            count = append_release(releases, count, slot->key_code, source,
                                   source_id);
        }
    }
    sort_releases(releases, count);
    for (int i = 0; i < count; i++) {
        (void)queue_enqueue_locked(hub, releases[i]);
    }
    sm_os_mutex_unlock(hub->lock);
}

void sm_input_hub_release_all(SmInputHub *hub)
{
    if (hub == NULL) {
        return;
    }
    SmInputEvent releases[SM_INPUT_HUB_MAX_KEYS];
    int count = 0;

    sm_os_mutex_lock(hub->lock);
    for (int i = 0; i < hub->slot_count; i++) {
        SmInputSlot *slot = &hub->slots[i];
        if (slot->held == 0) {
            continue;
        }
        int bit_index = 0;
        while (((slot->held >> bit_index) & 1ULL) == 0) {
            bit_index++;
        }
        uint8_t source = (uint8_t)(bit_index / SM_INPUT_HUB_SOURCE_IDS);
        uint8_t source_id = (uint8_t)(bit_index % SM_INPUT_HUB_SOURCE_IDS);
        slot->held = 0;
        count = append_release(releases, count, slot->key_code, source,
                               source_id);
    }
    sort_releases(releases, count);
    for (int i = 0; i < count; i++) {
        (void)queue_enqueue_locked(hub, releases[i]);
    }
    sm_os_mutex_unlock(hub->lock);
}

void sm_input_hub_set_visible(SmInputHub *hub, bool visible)
{
    if (hub == NULL) {
        return;
    }
    sm_os_mutex_lock(hub->lock);
    if (!visible) {
        for (int i = 0; i < hub->slot_count; i++) {
            hub->slots[i].held = 0;
        }
        hub->head = 0;
        hub->count = 0;
    }
    hub->visible = visible;
    sm_os_mutex_unlock(hub->lock);
}

uint64_t sm_input_hub_dropped(const SmInputHub *hub)
{
    if (hub == NULL) {
        return 0;
    }
    SmInputHub *mutable_hub = (SmInputHub *)hub;
    sm_os_mutex_lock(mutable_hub->lock);
    uint64_t dropped = mutable_hub->dropped;
    sm_os_mutex_unlock(mutable_hub->lock);
    return dropped;
}
