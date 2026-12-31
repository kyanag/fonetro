#ifndef J2ME_CLASSFILE_CLASSFILE_H
#define J2ME_CLASSFILE_CLASSFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum CfError {
    CF_OK = 0,
    CF_ERR_ARGUMENT,
    CF_ERR_TRUNCATED,
    CF_ERR_MAGIC,
    CF_ERR_VERSION,
    CF_ERR_CONSTANT_POOL,
    CF_ERR_CONSTANT_POOL_TAG,
    CF_ERR_ALLOC,
    CF_ERR_LIMIT
} CfError;

typedef enum CfCpTag {
    CF_CP_UTF8 = 1,
    CF_CP_INTEGER = 3,
    CF_CP_FLOAT = 4,
    CF_CP_LONG = 5,
    CF_CP_DOUBLE = 6,
    CF_CP_CLASS = 7,
    CF_CP_STRING = 8,
    CF_CP_FIELDREF = 9,
    CF_CP_METHODREF = 10,
    CF_CP_INTERFACE_METHODREF = 11,
    CF_CP_NAME_AND_TYPE = 12,
    CF_CP_METHOD_HANDLE = 15,
    CF_CP_METHOD_TYPE = 16,
    CF_CP_DYNAMIC = 17,
    CF_CP_INVOKE_DYNAMIC = 18,
    CF_CP_MODULE = 19,
    CF_CP_PACKAGE = 20
} CfCpTag;

typedef struct CfCpEntry {
    uint8_t tag;
    union {
        struct {
            uint16_t length;
            uint8_t *bytes; /* owned, NUL-terminated for diagnostics */
        } utf8;
        uint32_t u4;
        uint64_t u8;
        struct {
            uint16_t index;
        } single; /* Class.name_index, String.string_index, MethodType.descriptor_index, Module/Package.name_index */
        struct {
            uint16_t owner;
            uint16_t name_and_type;
        } ref; /* Fieldref/Methodref/InterfaceMethodref */
        struct {
            uint16_t name;
            uint16_t descriptor;
        } name_and_type;
        struct {
            uint8_t kind;
            uint16_t index;
        } method_handle;
        struct {
            uint16_t bootstrap;
            uint16_t name_and_type;
        } dynamic;
    } u;
} CfCpEntry;

typedef struct CfAttribute {
    uint16_t name_index;
    uint32_t length;
    uint8_t *data; /* owned copy; non-NULL even for length 0 */
} CfAttribute;

typedef struct CfException {
    uint16_t start_pc;
    uint16_t end_pc;
    uint16_t handler_pc;
    uint16_t catch_type; /* 0 = catch any */
} CfException;

typedef struct CfLineNumber {
    uint16_t start_pc;
    uint16_t line;
} CfLineNumber;

/* A view into the owning method's Code attribute.  The class owns the bytes;
 * the view stays valid until cf_free(). */
typedef struct CfCode {
    uint16_t max_stack;
    uint16_t max_locals;
    uint32_t code_length;
    const uint8_t *code;

    uint16_t exception_table_length;
    const uint8_t *exception_table; /* 8 bytes per entry */

    uint16_t attributes_count;
    uint16_t line_number_count;
    const uint8_t *line_number_table; /* 4 bytes per entry */
} CfCode;

typedef struct CfRef {
    uint8_t tag; /* CF_CP_FIELDREF / METHODREF / INTERFACE_METHODREF */
    const uint8_t *owner;
    uint16_t owner_length;
    const uint8_t *name;
    uint16_t name_length;
    const uint8_t *descriptor;
    uint16_t descriptor_length;
} CfRef;

typedef struct CfMember {
    uint16_t access_flags;
    uint16_t name_index;
    uint16_t descriptor_index;

    uint16_t attributes_count;
    CfAttribute *attributes;
} CfMember;

typedef struct CfClass {
    uint32_t magic;
    uint16_t minor_version;
    uint16_t major_version;

    uint16_t constant_pool_count;
    CfCpEntry *constant_pool; /* index 0 is unused */

    uint16_t access_flags;
    uint16_t this_class;
    uint16_t super_class;

    uint16_t interfaces_count;
    uint16_t *interfaces;

    uint16_t fields_count;
    CfMember *fields;

    uint16_t methods_count;
    CfMember *methods;

    uint16_t attributes_count;
    CfAttribute *attributes;
} CfClass;

CfError cf_parse(const uint8_t *data, size_t size, CfClass **out,
                 char *errbuf, size_t errcap);
void cf_free(CfClass *cf);
const char *cf_error_name(CfError err);

const CfCpEntry *cf_cp(const CfClass *cf, uint16_t index);
const uint8_t *cf_utf8(const CfClass *cf, uint16_t index, uint16_t *length);
const uint8_t *cf_class_name(const CfClass *cf, uint16_t class_index,
                             uint16_t *length);

bool cf_ref(const CfClass *cf, uint16_t index, CfRef *out);
bool cf_int_constant(const CfClass *cf, uint16_t index, int32_t *out);
bool cf_long_constant(const CfClass *cf, uint16_t index, int64_t *out);
bool cf_float_constant(const CfClass *cf, uint16_t index, float *out);
bool cf_double_constant(const CfClass *cf, uint16_t index, double *out);

const uint8_t *cf_member_name(const CfClass *cf, const CfMember *member,
                              uint16_t *length);
const uint8_t *cf_member_descriptor(const CfClass *cf, const CfMember *member,
                                    uint16_t *length);
const CfAttribute *cf_find_attribute(const CfClass *cf,
                                     const CfAttribute *attributes,
                                     uint16_t count, const char *name);
const CfAttribute *cf_member_attribute(const CfClass *cf,
                                       const CfMember *member,
                                       const char *name);

/* Parses a method's Code attribute into a view owned by the class.
 * Returns false when the method has no Code attribute or the payload is
 * malformed/truncated. */
bool cf_method_code(const CfClass *cf, uint16_t method_index, CfCode *out);
bool cf_code_exception(const CfCode *code, uint16_t index, CfException *out);
bool cf_code_line(const CfCode *code, uint16_t index, CfLineNumber *out);

/* Returns the method/field index, or -1.  descriptor may be NULL to match by
 * name.  Field lookup is currently limited to fields declared on cf. */
int cf_find_method(const CfClass *cf, const char *name,
                   const char *descriptor);
int cf_find_field(const CfClass *cf, const char *name, const char *descriptor);

#endif
