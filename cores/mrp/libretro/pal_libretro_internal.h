#ifndef PAL_LIBRETRO_INTERNAL_H
#define PAL_LIBRETRO_INTERNAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Internal hooks shared by libretro.c and pal_libretro.c. */
typedef void (*pal_log_sink_t)(const char *line);
void pal_libretro_set_log_sink(pal_log_sink_t sink);

void pal_libretro_reset_frame(void);
const uint16_t *pal_libretro_frame(void);

uint64_t pal_libretro_get_ms(void);
void pal_libretro_add_ms(uint64_t ms);
void pal_libretro_reset_clock(void);

/* Absolute runtime root registered through pal_set_cwd(). */
const char *pal_libretro_cwd(void);

#ifdef __cplusplus
}
#endif

#endif /* PAL_LIBRETRO_INTERNAL_H */
