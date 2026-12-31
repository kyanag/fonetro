#ifndef J2ME_COMMON_ARENA_H
#define J2ME_COMMON_ARENA_H

#include <stddef.h>

typedef struct SmArenaBlock SmArenaBlock;

typedef struct SmArena {
    SmArenaBlock *head;
    size_t default_block_size;
} SmArena;

void sm_arena_init(SmArena *arena, size_t default_block_size);
void *sm_arena_alloc(SmArena *arena, size_t size, size_t align);
void sm_arena_reset(SmArena *arena);
void sm_arena_destroy(SmArena *arena);

#endif
