#ifndef SHARED_H
#define SHARED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef SHARED_POOL_SIZE
#define SHARED_POOL_SIZE 4096
#endif

#define SHARED_KEY_SIZE 25
#define SHARED_VALUE_MAX_SIZE 256
#define SHARED_VALUE_HEADER_SIZE 43

enum shared_type
{
    SHARED_TYPE_BOOL = 1,
    SHARED_TYPE_I8,
    SHARED_TYPE_U8,
    SHARED_TYPE_I16,
    SHARED_TYPE_U16,
    SHARED_TYPE_I32,
    SHARED_TYPE_U32,
    SHARED_TYPE_I64,
    SHARED_TYPE_U64,
    SHARED_TYPE_F32,
    SHARED_TYPE_F64,
    SHARED_TYPE_STRING,
    SHARED_TYPE_BYTES,
    SHARED_TYPE_ARRAY = SHARED_TYPE_BYTES,
    SHARED_TYPE_INT = SHARED_TYPE_I32,
    SHARED_TYPE_UINT = SHARED_TYPE_U32,
    SHARED_TYPE_FLOAT = SHARED_TYPE_F32,
    SHARED_TYPE_DOUBLE = SHARED_TYPE_F64,
};

enum shared_status
{
    SHARED_INVALID = 0,
    SHARED_OK = 1,
    SHARED_EXISTS,
    SHARED_FULL,
    SHARED_NOT_FOUND,
    SHARED_TOO_LARGE,
    SHARED_TYPE_MISMATCH,
    SHARED_TOO_SMALL,
};

// Packed wire layout: little-endian scalar fields and scalar values, followed
// by exactly len payload bytes. The pool stores max_len bytes per entry.
struct __attribute__((packed)) shared_memory_value
{
    char key[SHARED_KEY_SIZE];
    uint64_t timestamp;
    uint8_t index; // zero-based registration order in the pool
    uint16_t max_len;
    uint16_t len;
    uint8_t type; // shared_type
    uint32_t count; // successful publications; zero means unpublished
    uint8_t value[];
};

typedef struct shared_memory_value shared_memory_value_t;

_Static_assert(sizeof(struct shared_memory_value) == SHARED_VALUE_HEADER_SIZE, "shared value header must stay packed");
_Static_assert(offsetof(struct shared_memory_value, value) == SHARED_VALUE_HEADER_SIZE, "shared value payload must follow the header");

struct shared_pool_info
{
    uint32_t capacity;
    uint32_t used;
    uint32_t count;
    uint64_t now_us;
};

static inline size_t shared_type_size(enum shared_type type)
{
    switch (type)
    {
    case SHARED_TYPE_BOOL:
    case SHARED_TYPE_I8:
    case SHARED_TYPE_U8:
        return 1;

    case SHARED_TYPE_I16:
    case SHARED_TYPE_U16:
        return 2;

    case SHARED_TYPE_I32:
    case SHARED_TYPE_U32:
    case SHARED_TYPE_F32:
        return 4;

    case SHARED_TYPE_I64:
    case SHARED_TYPE_U64:
    case SHARED_TYPE_F64:
        return 8;

    default:
        return 0;
    }
}

static inline const char *shared_type_name(enum shared_type type)
{
    switch (type)
    {
    case SHARED_TYPE_BOOL:
        return "bool";

    case SHARED_TYPE_I8:
        return "i8";

    case SHARED_TYPE_U8:
        return "u8";

    case SHARED_TYPE_I16:
        return "i16";

    case SHARED_TYPE_U16:
        return "u16";

    case SHARED_TYPE_I32:
        return "i32";

    case SHARED_TYPE_U32:
        return "u32";

    case SHARED_TYPE_I64:
        return "i64";

    case SHARED_TYPE_U64:
        return "u64";

    case SHARED_TYPE_F32:
        return "f32";

    case SHARED_TYPE_F64:
        return "f64";

    case SHARED_TYPE_STRING:
        return "string";

    case SHARED_TYPE_BYTES:
        return "bytes";

    default:
        return "unknown";
    }
}

// Registration is idempotent for the same key/type/capacity. Scalar capacity
// may be zero to use its fixed size; strings and bytes require 1..256.
enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len);
enum shared_status shared_publish_result(const char *key, const void *value, size_t len);
enum shared_status shared_read_result(const char *key, struct shared_memory_value *out, size_t capacity);
enum shared_status shared_snapshot_result(uint32_t index, struct shared_memory_value *out, size_t capacity);
enum shared_status shared_info_result(struct shared_pool_info *info);
uint32_t shared_count(void);

static inline bool shared_register(const char *key, enum shared_type type, size_t max_len)
{
    return shared_register_result(key, type, max_len) == SHARED_OK;
}

static inline bool shared_publish(const char *key, const void *value, size_t len)
{
    return shared_publish_result(key, value, len) == SHARED_OK;
}

static inline bool shared_read(const char *key, struct shared_memory_value *out, size_t capacity)
{
    return shared_read_result(key, out, capacity) == SHARED_OK;
}

static inline bool shared_snapshot(uint32_t index, struct shared_memory_value *out, size_t capacity)
{
    return shared_snapshot_result(index, out, capacity) == SHARED_OK;
}

static inline bool shared_info(struct shared_pool_info *info)
{
    return shared_info_result(info) == SHARED_OK;
}

#endif
