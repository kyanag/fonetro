#ifndef J2ME_COMMON_HASH_H
#define J2ME_COMMON_HASH_H

#include <stddef.h>
#include <stdint.h>

/* FNV-1a, matching the golden frame-hash protocol used by the C# runtime. */
uint32_t sm_fnv1a32(const void *data, size_t size);
uint64_t sm_fnv1a64(const void *data, size_t size);

#endif
