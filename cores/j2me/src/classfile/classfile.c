#include "classfile/classfile.h"

#include "common/bytes.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void cf_set_error(char *errbuf, size_t errcap, const char *fmt, ...)
{
    if (errbuf == NULL || errcap == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(errbuf, errcap, fmt, ap);
    va_end(ap);
}

static void cf_free_attributes(CfAttribute *attrs, uint16_t count)
{
    if (attrs == NULL) {
        return;
    }
    for (uint16_t i = 0; i < count; i++) {
        free(attrs[i].data);
    }
    free(attrs);
}

static bool cf_parse_attributes(SmReader *r, uint16_t *out_count,
                                CfAttribute **out, CfError *err)
{
    *out_count = 0;
    *out = NULL;

    uint16_t count = 0;
    if (!sm_reader_u2(r, &count)) {
        *err = CF_ERR_TRUNCATED;
        return false;
    }
    if (count == 0) {
        return true;
    }

    CfAttribute *attrs = (CfAttribute *)calloc(count, sizeof(*attrs));
    if (attrs == NULL) {
        *err = CF_ERR_ALLOC;
        return false;
    }
    for (uint16_t i = 0; i < count; i++) {
        CfAttribute *attr = &attrs[i];
        if (!sm_reader_u2(r, &attr->name_index) ||
            !sm_reader_u4(r, &attr->length)) {
            *err = CF_ERR_TRUNCATED;
            cf_free_attributes(attrs, count);
            return false;
        }
        const uint8_t *bytes = sm_reader_take(r, (size_t)attr->length);
        if (bytes == NULL) {
            *err = CF_ERR_TRUNCATED;
            cf_free_attributes(attrs, count);
            return false;
        }
        size_t alloc = attr->length == 0 ? 1u : (size_t)attr->length;
        attr->data = (uint8_t *)malloc(alloc);
        if (attr->data == NULL) {
            *err = CF_ERR_ALLOC;
            cf_free_attributes(attrs, count);
            return false;
        }
        memcpy(attr->data, bytes, attr->length);
    }
    *out_count = count;
    *out = attrs;
    return true;
}

static void cf_free_members(CfMember *members, uint16_t count)
{
    if (members == NULL) {
        return;
    }
    for (uint16_t i = 0; i < count; i++) {
        cf_free_attributes(members[i].attributes, members[i].attributes_count);
    }
    free(members);
}

static bool cf_parse_members(SmReader *r, uint16_t count, CfMember **out,
                             CfError *err)
{
    *out = NULL;
    if (count == 0) {
        return true;
    }
    CfMember *members = (CfMember *)calloc(count, sizeof(*members));
    if (members == NULL) {
        *err = CF_ERR_ALLOC;
        return false;
    }
    for (uint16_t i = 0; i < count; i++) {
        CfMember *m = &members[i];
        if (!sm_reader_u2(r, &m->access_flags) ||
            !sm_reader_u2(r, &m->name_index) ||
            !sm_reader_u2(r, &m->descriptor_index) ||
            !cf_parse_attributes(r, &m->attributes_count, &m->attributes,
                                 err)) {
            if (*err == CF_OK) {
                *err = CF_ERR_TRUNCATED;
            }
            cf_free_members(members, count);
            return false;
        }
    }
    *out = members;
    return true;
}

static bool cf_parse_interfaces(SmReader *r, uint16_t count, uint16_t **out,
                                CfError *err)
{
    *out = NULL;
    if (count == 0) {
        return true;
    }
    uint16_t *interfaces = (uint16_t *)calloc(count, sizeof(*interfaces));
    if (interfaces == NULL) {
        *err = CF_ERR_ALLOC;
        return false;
    }
    for (uint16_t i = 0; i < count; i++) {
        if (!sm_reader_u2(r, &interfaces[i])) {
            *err = CF_ERR_TRUNCATED;
            free(interfaces);
            return false;
        }
    }
    *out = interfaces;
    return true;
}

static bool cf_parse_constant_pool(SmReader *r, CfClass *cf, CfError *err)
{
    uint16_t count = 0;
    if (!sm_reader_u2(r, &count)) {
        *err = CF_ERR_TRUNCATED;
        return false;
    }
    if (count == 0) {
        *err = CF_ERR_CONSTANT_POOL;
        return false;
    }
    cf->constant_pool_count = count;
    cf->constant_pool = (CfCpEntry *)calloc(count, sizeof(*cf->constant_pool));
    if (cf->constant_pool == NULL) {
        *err = CF_ERR_ALLOC;
        return false;
    }

    for (uint16_t i = 1; i < count; i++) {
        CfCpEntry *entry = &cf->constant_pool[i];
        uint8_t tag = 0;
        if (!sm_reader_u1(r, &tag)) {
            *err = CF_ERR_TRUNCATED;
            return false;
        }
        entry->tag = tag;
        switch (tag) {
        case CF_CP_UTF8: {
            uint16_t length = 0;
            if (!sm_reader_u2(r, &length)) {
                *err = CF_ERR_TRUNCATED;
                return false;
            }
            const uint8_t *bytes = sm_reader_take(r, length);
            if (bytes == NULL) {
                *err = CF_ERR_TRUNCATED;
                return false;
            }
            uint8_t *copy = (uint8_t *)malloc((size_t)length + 1u);
            if (copy == NULL) {
                *err = CF_ERR_ALLOC;
                return false;
            }
            memcpy(copy, bytes, length);
            copy[length] = 0;
            entry->u.utf8.length = length;
            entry->u.utf8.bytes = copy;
            break;
        }
        case CF_CP_INTEGER:
        case CF_CP_FLOAT:
            if (!sm_reader_u4(r, &entry->u.u4)) {
                *err = CF_ERR_TRUNCATED;
                return false;
            }
            break;
        case CF_CP_LONG:
        case CF_CP_DOUBLE: {
            uint32_t high = 0;
            uint32_t low = 0;
            if (!sm_reader_u4(r, &high) || !sm_reader_u4(r, &low)) {
                *err = CF_ERR_TRUNCATED;
                return false;
            }
            entry->u.u8 = ((uint64_t)high << 32) | low;
            if (i + 1u >= count) {
                *err = CF_ERR_CONSTANT_POOL;
                return false;
            }
            cf->constant_pool[i + 1u].tag = 0; /* second slot is reserved */
            i++;
            break;
        }
        case CF_CP_CLASS:
        case CF_CP_STRING:
        case CF_CP_METHOD_TYPE:
        case CF_CP_MODULE:
        case CF_CP_PACKAGE:
            if (!sm_reader_u2(r, &entry->u.single.index)) {
                *err = CF_ERR_TRUNCATED;
                return false;
            }
            break;
        case CF_CP_FIELDREF:
        case CF_CP_METHODREF:
        case CF_CP_INTERFACE_METHODREF:
            if (!sm_reader_u2(r, &entry->u.ref.owner) ||
                !sm_reader_u2(r, &entry->u.ref.name_and_type)) {
                *err = CF_ERR_TRUNCATED;
                return false;
            }
            break;
        case CF_CP_NAME_AND_TYPE:
            if (!sm_reader_u2(r, &entry->u.name_and_type.name) ||
                !sm_reader_u2(r, &entry->u.name_and_type.descriptor)) {
                *err = CF_ERR_TRUNCATED;
                return false;
            }
            break;
        case CF_CP_METHOD_HANDLE:
            if (!sm_reader_u1(r, &entry->u.method_handle.kind) ||
                !sm_reader_u2(r, &entry->u.method_handle.index)) {
                *err = CF_ERR_TRUNCATED;
                return false;
            }
            break;
        case CF_CP_DYNAMIC:
        case CF_CP_INVOKE_DYNAMIC:
            if (!sm_reader_u2(r, &entry->u.dynamic.bootstrap) ||
                !sm_reader_u2(r, &entry->u.dynamic.name_and_type)) {
                *err = CF_ERR_TRUNCATED;
                return false;
            }
            break;
        default:
            *err = CF_ERR_CONSTANT_POOL_TAG;
            return false;
        }
    }
    return true;
}

CfError cf_parse(const uint8_t *data, size_t size, CfClass **out,
                 char *errbuf, size_t errcap)
{
    if (out == NULL) {
        return CF_ERR_ARGUMENT;
    }
    *out = NULL;
    if (errbuf != NULL && errcap > 0) {
        errbuf[0] = '\0';
    }
    if (data == NULL) {
        cf_set_error(errbuf, errcap, "null class data");
        return CF_ERR_ARGUMENT;
    }

    CfError err = CF_ERR_TRUNCATED;
    CfClass *cf = (CfClass *)calloc(1, sizeof(*cf));
    if (cf == NULL) {
        cf_set_error(errbuf, errcap, "out of memory");
        return CF_ERR_ALLOC;
    }

    SmReader r;
    sm_reader_init(&r, data, size);

    if (!sm_reader_u4(&r, &cf->magic) ||
        !sm_reader_u2(&r, &cf->minor_version) ||
        !sm_reader_u2(&r, &cf->major_version)) {
        cf_set_error(errbuf, errcap, "truncated class header");
        goto fail;
    }
    if (cf->magic != 0xCAFEBABEu) {
        err = CF_ERR_MAGIC;
        cf_set_error(errbuf, errcap, "bad magic 0x%08lx",
                     (unsigned long)cf->magic);
        goto fail;
    }
    if (cf->major_version < 45) {
        err = CF_ERR_VERSION;
        cf_set_error(errbuf, errcap, "unsupported class version %u.%u",
                     cf->major_version, cf->minor_version);
        goto fail;
    }

    if (!cf_parse_constant_pool(&r, cf, &err)) {
        cf_set_error(errbuf, errcap, "constant pool: %s",
                     cf_error_name(err));
        goto fail;
    }

    if (!sm_reader_u2(&r, &cf->access_flags) ||
        !sm_reader_u2(&r, &cf->this_class) ||
        !sm_reader_u2(&r, &cf->super_class)) {
        cf_set_error(errbuf, errcap, "truncated class declaration");
        goto fail;
    }

    uint16_t interfaces_count = 0;
    if (!sm_reader_u2(&r, &interfaces_count) ||
        !cf_parse_interfaces(&r, interfaces_count, &cf->interfaces, &err)) {
        if (err == CF_OK) {
            err = CF_ERR_TRUNCATED;
        }
        cf_set_error(errbuf, errcap, "interfaces: %s", cf_error_name(err));
        goto fail;
    }
    cf->interfaces_count = interfaces_count;

    uint16_t fields_count = 0;
    if (!sm_reader_u2(&r, &fields_count) ||
        !cf_parse_members(&r, fields_count, &cf->fields, &err)) {
        if (err == CF_OK) {
            err = CF_ERR_TRUNCATED;
        }
        cf_set_error(errbuf, errcap, "fields: %s", cf_error_name(err));
        goto fail;
    }
    cf->fields_count = fields_count;

    uint16_t methods_count = 0;
    if (!sm_reader_u2(&r, &methods_count) ||
        !cf_parse_members(&r, methods_count, &cf->methods, &err)) {
        if (err == CF_OK) {
            err = CF_ERR_TRUNCATED;
        }
        cf_set_error(errbuf, errcap, "methods: %s", cf_error_name(err));
        goto fail;
    }
    cf->methods_count = methods_count;

    if (!cf_parse_attributes(&r, &cf->attributes_count, &cf->attributes,
                             &err)) {
        cf_set_error(errbuf, errcap, "class attributes: %s",
                    cf_error_name(err));
        goto fail;
    }

    if (r.error) {
        err = CF_ERR_TRUNCATED;
        cf_set_error(errbuf, errcap, "truncated class");
        goto fail;
    }

    uint16_t name_length = 0;
    if (cf_class_name(cf, cf->this_class, &name_length) == NULL) {
        err = CF_ERR_CONSTANT_POOL;
        cf_set_error(errbuf, errcap, "invalid this_class %u", cf->this_class);
        goto fail;
    }
    if (cf->super_class != 0 &&
        cf_class_name(cf, cf->super_class, &name_length) == NULL) {
        err = CF_ERR_CONSTANT_POOL;
        cf_set_error(errbuf, errcap, "invalid super_class %u", cf->super_class);
        goto fail;
    }

    *out = cf;
    return CF_OK;

fail:
    cf_free(cf);
    return err;
}

void cf_free(CfClass *cf)
{
    if (cf == NULL) {
        return;
    }
    if (cf->constant_pool != NULL) {
        for (uint16_t i = 1; i < cf->constant_pool_count; i++) {
            if (cf->constant_pool[i].tag == CF_CP_UTF8) {
                free(cf->constant_pool[i].u.utf8.bytes);
            }
        }
        free(cf->constant_pool);
    }
    free(cf->interfaces);
    cf_free_members(cf->fields, cf->fields_count);
    cf_free_members(cf->methods, cf->methods_count);
    cf_free_attributes(cf->attributes, cf->attributes_count);
    free(cf);
}

const char *cf_error_name(CfError err)
{
    switch (err) {
    case CF_OK:
        return "ok";
    case CF_ERR_ARGUMENT:
        return "argument";
    case CF_ERR_TRUNCATED:
        return "truncated";
    case CF_ERR_MAGIC:
        return "bad magic";
    case CF_ERR_VERSION:
        return "unsupported version";
    case CF_ERR_CONSTANT_POOL:
        return "bad constant pool";
    case CF_ERR_CONSTANT_POOL_TAG:
        return "bad constant pool tag";
    case CF_ERR_ALLOC:
        return "out of memory";
    case CF_ERR_LIMIT:
        return "limit exceeded";
    default:
        return "unknown";
    }
}

const CfCpEntry *cf_cp(const CfClass *cf, uint16_t index)
{
    if (cf == NULL || index == 0 || index >= cf->constant_pool_count) {
        return NULL;
    }
    const CfCpEntry *entry = &cf->constant_pool[index];
    return entry->tag == 0 ? NULL : entry;
}

const uint8_t *cf_utf8(const CfClass *cf, uint16_t index, uint16_t *length)
{
    const CfCpEntry *entry = cf_cp(cf, index);
    if (entry == NULL || entry->tag != CF_CP_UTF8) {
        return NULL;
    }
    if (length != NULL) {
        *length = entry->u.utf8.length;
    }
    return entry->u.utf8.bytes;
}

const uint8_t *cf_class_name(const CfClass *cf, uint16_t class_index,
                             uint16_t *length)
{
    const CfCpEntry *entry = cf_cp(cf, class_index);
    if (entry == NULL || entry->tag != CF_CP_CLASS) {
        return NULL;
    }
    return cf_utf8(cf, entry->u.single.index, length);
}

bool cf_ref(const CfClass *cf, uint16_t index, CfRef *out)
{
    if (cf == NULL || out == NULL) {
        return false;
    }
    const CfCpEntry *entry = cf_cp(cf, index);
    if (entry == NULL ||
        (entry->tag != CF_CP_FIELDREF &&
         entry->tag != CF_CP_METHODREF &&
         entry->tag != CF_CP_INTERFACE_METHODREF)) {
        return false;
    }
    const CfCpEntry *owner = cf_cp(cf, entry->u.ref.owner);
    const CfCpEntry *nat = cf_cp(cf, entry->u.ref.name_and_type);
    if (owner == NULL || owner->tag != CF_CP_CLASS ||
        nat == NULL || nat->tag != CF_CP_NAME_AND_TYPE) {
        return false;
    }
    uint16_t owner_length = 0;
    uint16_t name_length = 0;
    uint16_t descriptor_length = 0;
    const uint8_t *owner_name =
        cf_utf8(cf, owner->u.single.index, &owner_length);
    const uint8_t *name = cf_utf8(cf, nat->u.name_and_type.name, &name_length);
    const uint8_t *descriptor =
        cf_utf8(cf, nat->u.name_and_type.descriptor, &descriptor_length);
    if (owner_name == NULL || name == NULL || descriptor == NULL) {
        return false;
    }
    out->tag = entry->tag;
    out->owner = owner_name;
    out->owner_length = owner_length;
    out->name = name;
    out->name_length = name_length;
    out->descriptor = descriptor;
    out->descriptor_length = descriptor_length;
    return true;
}

bool cf_int_constant(const CfClass *cf, uint16_t index, int32_t *out)
{
    const CfCpEntry *entry = cf_cp(cf, index);
    if (entry == NULL || entry->tag != CF_CP_INTEGER || out == NULL) {
        return false;
    }
    *out = (int32_t)entry->u.u4;
    return true;
}

bool cf_long_constant(const CfClass *cf, uint16_t index, int64_t *out)
{
    const CfCpEntry *entry = cf_cp(cf, index);
    if (entry == NULL || entry->tag != CF_CP_LONG || out == NULL) {
        return false;
    }
    *out = (int64_t)entry->u.u8;
    return true;
}

bool cf_float_constant(const CfClass *cf, uint16_t index, float *out)
{
    const CfCpEntry *entry = cf_cp(cf, index);
    if (entry == NULL || entry->tag != CF_CP_FLOAT || out == NULL) {
        return false;
    }
    uint32_t bits = entry->u.u4;
    memcpy(out, &bits, sizeof(bits));
    return true;
}

bool cf_double_constant(const CfClass *cf, uint16_t index, double *out)
{
    const CfCpEntry *entry = cf_cp(cf, index);
    if (entry == NULL || entry->tag != CF_CP_DOUBLE || out == NULL) {
        return false;
    }
    uint64_t bits = entry->u.u8;
    memcpy(out, &bits, sizeof(bits));
    return true;
}

static bool cf_utf8_eq(const CfClass *cf, uint16_t index, const char *text)
{
    if (text == NULL) {
        return false;
    }
    uint16_t length = 0;
    const uint8_t *bytes = cf_utf8(cf, index, &length);
    size_t want = strlen(text);
    return bytes != NULL && (size_t)length == want &&
           memcmp(bytes, text, want) == 0;
}

const uint8_t *cf_member_name(const CfClass *cf, const CfMember *member,
                              uint16_t *length)
{
    if (cf == NULL || member == NULL) {
        return NULL;
    }
    return cf_utf8(cf, member->name_index, length);
}

const uint8_t *cf_member_descriptor(const CfClass *cf, const CfMember *member,
                                    uint16_t *length)
{
    if (cf == NULL || member == NULL) {
        return NULL;
    }
    return cf_utf8(cf, member->descriptor_index, length);
}

const CfAttribute *cf_find_attribute(const CfClass *cf,
                                     const CfAttribute *attributes,
                                     uint16_t count, const char *name)
{
    if (cf == NULL || attributes == NULL || name == NULL) {
        return NULL;
    }
    for (uint16_t i = 0; i < count; i++) {
        if (cf_utf8_eq(cf, attributes[i].name_index, name)) {
            return &attributes[i];
        }
    }
    return NULL;
}

const CfAttribute *cf_member_attribute(const CfClass *cf,
                                       const CfMember *member,
                                       const char *name)
{
    if (member == NULL) {
        return NULL;
    }
    return cf_find_attribute(cf, member->attributes,
                             member->attributes_count, name);
}

static uint16_t cf_read_u2(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

bool cf_method_code(const CfClass *cf, uint16_t method_index, CfCode *out)
{
    if (cf == NULL || out == NULL || method_index >= cf->methods_count) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    const CfAttribute *attr =
        cf_member_attribute(cf, &cf->methods[method_index], "Code");
    if (attr == NULL) {
        return false;
    }

    SmReader r;
    sm_reader_init(&r, attr->data, attr->length);

    uint16_t max_stack = 0;
    uint16_t max_locals = 0;
    uint32_t code_length = 0;
    const uint8_t *code = NULL;
    if (!sm_reader_u2(&r, &max_stack) ||
        !sm_reader_u2(&r, &max_locals) ||
        !sm_reader_u4(&r, &code_length) ||
        (code = sm_reader_take(&r, (size_t)code_length)) == NULL) {
        return false;
    }

    uint16_t exception_count = 0;
    if (!sm_reader_u2(&r, &exception_count)) {
        return false;
    }
    const uint8_t *exception_table =
        sm_reader_take(&r, (size_t)exception_count * 8u);
    if (exception_table == NULL) {
        return false;
    }

    uint16_t nested_count = 0;
    if (!sm_reader_u2(&r, &nested_count)) {
        return false;
    }
    const uint8_t *line_table = NULL;
    uint16_t line_count = 0;
    for (uint16_t i = 0; i < nested_count; i++) {
        uint16_t name_index = 0;
        uint32_t length = 0;
        if (!sm_reader_u2(&r, &name_index) || !sm_reader_u4(&r, &length)) {
            return false;
        }
        const uint8_t *payload = sm_reader_take(&r, (size_t)length);
        if (payload == NULL) {
            return false;
        }
        if (cf_utf8_eq(cf, name_index, "LineNumberTable")) {
            SmReader lines;
            sm_reader_init(&lines, payload, length);
            uint16_t count = 0;
            if (!sm_reader_u2(&lines, &count)) {
                return false;
            }
            const uint8_t *entries =
                sm_reader_take(&lines, (size_t)count * 4u);
            if (entries == NULL || lines.pos != length) {
                return false;
            }
            line_table = entries;
            line_count = count;
        }
    }
    if (r.error || r.pos != attr->length) {
        return false;
    }

    out->max_stack = max_stack;
    out->max_locals = max_locals;
    out->code_length = code_length;
    out->code = code;
    out->exception_table_length = exception_count;
    out->exception_table = exception_table;
    out->attributes_count = nested_count;
    out->line_number_count = line_count;
    out->line_number_table = line_table;
    return true;
}

bool cf_code_exception(const CfCode *code, uint16_t index, CfException *out)
{
    if (code == NULL || out == NULL || code->exception_table == NULL ||
        index >= code->exception_table_length) {
        return false;
    }
    const uint8_t *p = code->exception_table + (size_t)index * 8u;
    out->start_pc = cf_read_u2(p);
    out->end_pc = cf_read_u2(p + 2);
    out->handler_pc = cf_read_u2(p + 4);
    out->catch_type = cf_read_u2(p + 6);
    return true;
}

bool cf_code_line(const CfCode *code, uint16_t index, CfLineNumber *out)
{
    if (code == NULL || out == NULL || code->line_number_table == NULL ||
        index >= code->line_number_count) {
        return false;
    }
    const uint8_t *p = code->line_number_table + (size_t)index * 4u;
    out->start_pc = cf_read_u2(p);
    out->line = cf_read_u2(p + 2);
    return true;
}

static int cf_find_member(const CfClass *cf, const CfMember *members,
                          uint16_t count, const char *name,
                          const char *descriptor)
{
    if (cf == NULL || name == NULL) {
        return -1;
    }
    for (uint16_t i = 0; i < count; i++) {
        const CfMember *m = &members[i];
        if (!cf_utf8_eq(cf, m->name_index, name)) {
            continue;
        }
        if (descriptor == NULL ||
            cf_utf8_eq(cf, m->descriptor_index, descriptor)) {
            return (int)i;
        }
    }
    return -1;
}

int cf_find_method(const CfClass *cf, const char *name, const char *descriptor)
{
    if (cf == NULL) {
        return -1;
    }
    return cf_find_member(cf, cf->methods, cf->methods_count, name, descriptor);
}

int cf_find_field(const CfClass *cf, const char *name, const char *descriptor)
{
    if (cf == NULL) {
        return -1;
    }
    return cf_find_member(cf, cf->fields, cf->fields_count, name, descriptor);
}
