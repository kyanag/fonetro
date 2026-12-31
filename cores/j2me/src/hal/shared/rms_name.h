#ifndef J2ME_HAL_RMS_NAME_H
#define J2ME_HAL_RMS_NAME_H

#include <stdbool.h>
#include <stddef.h>

/* RMS store names are Java strings (up to 32 UTF-16 code units), so their
 * UTF-8 form can contain bytes that are not portable filename characters.
 * Host/device backends use this reversible mapping before appending ".rms".
 *
 * Safe legacy names ([A-Za-z0-9_.-], not starting with '~') are kept verbatim
 * so existing save files keep working.  Everything else is written as
 * '~' + lowercase RFC 4648 base32 of the original UTF-8 bytes.  The alphabet
 * is case-insensitive, which keeps encoded names distinct on FAT/Windows
 * volumes. */
#define SM_RMS_NAME_CAP 256u

/* Encodes a store name for use as one filename component.  Returns false if
 * the name is NULL, empty, or the output buffer is too small. */
bool sm_rms_encode_name(const char *name, char *out, size_t cap);

/* Decodes a filename component returned by sm_rms_encode_name.  Legacy names
 * are copied unchanged.  Returns false for malformed '~' encodings. */
bool sm_rms_decode_name(const char *file_name, char *out, size_t cap);

#endif
