#ifndef J2ME_HAL_PLATFORM_WIN32_KEYS_H
#define J2ME_HAL_PLATFORM_WIN32_KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Win32 VK <-> launcher key-name conversion.  The names are the ones stored
 * in config/<gameHash>/input.ini; they are intentionally independent of the
 * MIDP key codes. */
bool sm_win32_key_from_name(const char *name, uint32_t *vk);
bool sm_win32_key_name(uint32_t vk, char *out, size_t cap);
bool sm_win32_key_is_bindable(uint32_t vk);

#endif
