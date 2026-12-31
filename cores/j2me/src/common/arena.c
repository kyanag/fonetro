#include "common/arena.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct SmArenaBlock {
    SmArenaBlock *next;
    size_t used;
    size_t cap;
    unsigned char *data;
};

static size_t sm_align_up(size_t value, size_t align)
{
    return (value + align - 1u) & ~(align - 1u);
}

static SmArenaBlock *sm_arena_block_new(size_t cap)
{
    SmArenaBlock *block = (SmArenaBlock *)calloc(1, sizeof(*block));
    if (block == NULL) {
        return NULL;
    }
    block->data = (unsigned char *)malloc(cap);
    if (block->data == NULL) {
        free(block);
        return NULL;
    }
    block->cap = cap;
    return block;
}

void sm_arena_init(SmArena *arena, size_t default_block_size)
{
    arena->head = NULL;
    arena->default_block_size = default_block_size < 256u ? 256u : default_block_size;
}

void *sm_arena_alloc(SmArena *arena, size_t size, size_t align)
{
    if (size == 0) {
        size = 1;
    }
    if (align == 0) {
        align = 1;
    }
    if ((align & (align - 1u)) != 0) {
        return NULL; /* alignment must be a power of two */
    }

    for (SmArenaBlock *block = arena->head; block != NULL; block = block->next) {
        uintptr_t base = (uintptr_t)block->data;
        size_t aligned = sm_align_up((size_t)(base + block->used), align) - base;
        if (aligned <= block->cap && size <= block->cap - aligned) {
            block->used = aligned + size;
            return block->data + aligned;
        }
    }

    size_t cap = arena->default_block_size;
    if (cap < size + align) {
        cap = size + align;
    }
    SmArenaBlock *block = sm_arena_block_new(cap);
    if (block == NULL) {
        return NULL;
    }
    block->next = arena->head;
    arena->head = block;

    uintptr_t base = (uintptr_t)block->data;
    size_t aligned = sm_align_up((size_t)(base), align) - base;
    block->used = aligned + size;
    return block->data + aligned;
}

void sm_arena_reset(SmArena *arena)
{
    for (SmArenaBlock *block = arena->head; block != NULL; block = block->next) {
        block->used = 0;
    }
}

void sm_arena_destroy(SmArena *arena)
{
    SmArenaBlock *block = arena->head;
    while (block != NULL) {
        SmArenaBlock *next = block->next;
        free(block->data);
        free(block);
        block = next;
    }
    arena->head = NULL;
}
