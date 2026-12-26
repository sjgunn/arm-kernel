#ifndef SHARED_H
#define SHARED_H // Include guard.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef SHARED_POOL_SIZE
#define SHARED_POOL_SIZE 4096 // Packed shared dictionary pool size.
#endif

#define SHARED_KEY_SIZE 25          // Shared key capacity including terminator.
#define SHARED_VALUE_MAX_SIZE 256   // Maximum shared payload length.
#define SHARED_VALUE_HEADER_SIZE 43 // Packed shared header size.
#define SHARED_VIEW_HEADER_SIZE 32  // Aligned, directly readable shared-view header size.
#define SHARED_CACHE_REGION_SIZE ((SHARED_POOL_SIZE + 31) / 32 * 32) // MPU-aligned cache backing size.

/**
 * @brief Supported packed shared-value types.
 */
enum shared_type
{
    SHARED_TYPE_BOOL = 1,                  // Shared value type bool.
    SHARED_TYPE_I8,                        // Shared value type i8.
    SHARED_TYPE_U8,                        // Shared value type u8.
    SHARED_TYPE_I16,                       // Shared value type i16.
    SHARED_TYPE_U16,                       // Shared value type u16.
    SHARED_TYPE_I32,                       // Shared value type i32.
    SHARED_TYPE_U32,                       // Shared value type u32.
    SHARED_TYPE_I64,                       // Shared value type i64.
    SHARED_TYPE_U64,                       // Shared value type u64.
    SHARED_TYPE_F32,                       // Shared value type f32.
    SHARED_TYPE_F64,                       // Shared value type f64.
    SHARED_TYPE_STRING,                    // Shared value type string.
    SHARED_TYPE_BYTES,                     // Shared value type bytes.
    SHARED_TYPE_ARRAY = SHARED_TYPE_BYTES, // Shared value type array.
    SHARED_TYPE_INT = SHARED_TYPE_I32,     // Shared value type int.
    SHARED_TYPE_UINT = SHARED_TYPE_U32,    // Shared value type uint.
    SHARED_TYPE_FLOAT = SHARED_TYPE_F32,   // Shared value type float.
    SHARED_TYPE_DOUBLE = SHARED_TYPE_F64,  // Shared value type double.
};

/**
 * @brief Result codes for shared-value operations.
 */
enum shared_status
{
    SHARED_INVALID = 0,   // Shared dictionary result: invalid.
    SHARED_OK = 1,        // Shared dictionary result: ok.
    SHARED_EXISTS,        // Shared dictionary result: exists.
    SHARED_FULL,          // Shared dictionary result: full.
    SHARED_NOT_FOUND,     // Shared dictionary result: not found.
    SHARED_TOO_LARGE,     // Shared dictionary result: too large.
    SHARED_TYPE_MISMATCH, // Shared value type mismatch.
    SHARED_TOO_SMALL,     // Shared dictionary result: too small.
};

/**
 * @brief Packed shared-value header and inline payload.
 */
struct __attribute__((packed)) shared_memory_value
{
    char key[SHARED_KEY_SIZE]; // NUL-terminated shared value key.
    uint64_t timestamp;        // Publication timestamp in microseconds.
    uint8_t index;             // zero-based registration order in the pool
    uint16_t max_len;          // Registered payload capacity in bytes.
    uint16_t len;              // Current payload length in bytes.
    uint8_t type;              // shared_type
    uint32_t count;            // successful publications; zero means unpublished
    uint8_t value[];           // Inline packed payload bytes.
};

typedef struct shared_memory_value shared_memory_value_t;

_Static_assert(sizeof(struct shared_memory_value) == SHARED_VALUE_HEADER_SIZE, "shared value header must stay packed");
_Static_assert(offsetof(struct shared_memory_value, value) == SHARED_VALUE_HEADER_SIZE, "shared value payload must follow the header");

/**
 * @brief Aligned, read-only-by-convention snapshot exposed to processes.
 */
struct shared_view
{
    uint32_t sequence; // Even when stable, odd while the kernel is publishing.
    uint32_t count; // Successful publications.
    uint64_t timestamp; // Publication timestamp in microseconds.
    uint32_t len; // Current published payload length.
    uint32_t max_len; // Registered payload capacity.
    uint32_t type; // Shared value type.
    uint32_t reserved; // Reserved for future metadata.
    uint8_t value[]; // Aligned payload; use shared_view_read for a consistent copy.
};

_Static_assert(sizeof(struct shared_view) == SHARED_VIEW_HEADER_SIZE, "shared view header must stay aligned");
_Static_assert(offsetof(struct shared_view, value) == SHARED_VIEW_HEADER_SIZE, "shared view payload must be aligned");

/**
 * @brief Shared dictionary capacity and usage snapshot.
 */
struct shared_pool_info
{
    uint32_t capacity; // Pool capacity in bytes.
    uint32_t used;     // Whether an entry is present or how many bytes are used.
    uint32_t count;    // Successful publications, or number of entries according to context.
    uint64_t now_us;   // Uptime in microseconds when the pool was sampled.
};

/**
 * @brief Return the fixed payload size of a scalar shared type.
 * @param type Shared value type.
 * @returns Size in bytes, or zero for variable-size or unknown types.
 */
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

/**
 * @brief Return a printable shared type name.
 * @param type Shared value type.
 * @returns Static type name, or "unknown" for an unsupported type.
 */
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

/**
 * @brief Handle register result for the packed shared-value pool.
 * @param key Shared value key.
 * @param type Shared value type.
 * @param max_len Registered maximum payload length.
 * @returns Status code describing the result.
 */
enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len);

/**
 * @brief Handle publish result for the packed shared-value pool.
 * @param key Shared value key.
 * @param value Value to publish or assign.
 * @param len Payload length in bytes.
 * @returns Status code describing the result.
 */
enum shared_status shared_publish_result(const char *key, const void *value, size_t len);

/**
 * @brief Handle read result for the packed shared-value pool.
 * @param key Shared value key.
 * @param out Destination populated on success.
 * @param capacity Destination capacity in bytes.
 * @returns Status code describing the result.
 */
enum shared_status shared_read_result(const char *key, struct shared_memory_value *out, size_t capacity);

/**
 * @brief Resolve a registered key to a stable, directly readable shared view.
 * @param key Shared value key.
 * @returns Stable view pointer, or NULL when the key is invalid or unregistered.
 */
const struct shared_view *shared_lookup(const char *key);

/**
 * @brief Copy a consistent value from a shared view without a syscall.
 * @param view Pointer returned by shared_lookup.
 * @param out Destination for the payload.
 * @param capacity Destination capacity in bytes.
 * @param length Destination for the published length; zero means unpublished.
 * @returns True when a stable value fits; false for invalid arguments or insufficient capacity.
 */
static inline bool shared_view_read(const struct shared_view *view, void *out, size_t capacity, size_t *length)
{
    if (!view || !out || !length)
    {
        return false;
    }

    for (;;)
    {
        uint32_t sequence = __atomic_load_n(&view->sequence, __ATOMIC_ACQUIRE);
        if (sequence & 1u)
        {
            continue;
        }

        size_t len = view->len;
        size_t fixed = shared_type_size((enum shared_type)view->type);
        size_t copy = len ? len : fixed;
        if (view->type < SHARED_TYPE_BOOL || view->type > SHARED_TYPE_BYTES || view->max_len > SHARED_VALUE_MAX_SIZE ||
            len > view->max_len || (fixed && view->max_len != fixed))
        {
            if (sequence == __atomic_load_n(&view->sequence, __ATOMIC_SEQ_CST))
            {
                return false;
            }

            continue;
        }

        if (copy > capacity)
        {
            if (sequence == __atomic_load_n(&view->sequence, __ATOMIC_SEQ_CST))
            {
                return false;
            }

            continue;
        }

        if (copy)
        {
            for (size_t i = 0; i < copy; i++)
            {
                ((uint8_t *)out)[i] = len ? view->value[i] : 0;
            }
        }

        if (sequence == __atomic_load_n(&view->sequence, __ATOMIC_SEQ_CST))
        {
            *length = len;
            return true;
        }
    }
}

/**
 * @brief Handle snapshot result for the packed shared-value pool.
 * @param index Zero-based index.
 * @param out Destination populated on success.
 * @param capacity Destination capacity in bytes.
 * @returns Status code describing the result.
 */
enum shared_status shared_snapshot_result(uint32_t index, struct shared_memory_value *out, size_t capacity);

/**
 * @brief Handle info result for the packed shared-value pool.
 * @param info Destination for a snapshot or information structure.
 * @returns Status code describing the result.
 */
enum shared_status shared_info_result(struct shared_pool_info *info);

/**
 * @brief Handle count for the packed shared-value pool.
 * @returns Number of entries or items.
 */
uint32_t shared_count(void);

/**
 * @brief Register a shared value using the boolean convenience API.
 * @param key Shared value key.
 * @param type Shared value type.
 * @param max_len Maximum payload length.
 * @returns True when registration succeeds.
 */
static inline bool shared_register(const char *key, enum shared_type type, size_t max_len)
{
    return shared_register_result(key, type, max_len) == SHARED_OK;
}

/**
 * @brief Publish a shared value using the boolean convenience API.
 * @param key Shared value key.
 * @param value Payload to publish.
 * @param len Payload length in bytes.
 * @returns True when publication succeeds.
 */
static inline bool shared_publish(const char *key, const void *value, size_t len)
{
    return shared_publish_result(key, value, len) == SHARED_OK;
}

/**
 * @brief Read a shared value using the boolean convenience API.
 * @param key Shared value key.
 * @param out Destination for the packed value.
 * @param capacity Destination capacity in bytes.
 * @returns True when the value fits and exists.
 */
static inline bool shared_read(const char *key, struct shared_memory_value *out, size_t capacity)
{
    return shared_read_result(key, out, capacity) == SHARED_OK;
}

/**
 * @brief Read a shared value by index using the boolean convenience API.
 * @param index Zero-based registration index.
 * @param out Destination for the packed value.
 * @param capacity Destination capacity in bytes.
 * @returns True when the entry fits and exists.
 */
static inline bool shared_snapshot(uint32_t index, struct shared_memory_value *out, size_t capacity)
{
    return shared_snapshot_result(index, out, capacity) == SHARED_OK;
}

/**
 * @brief Read pool information using the boolean convenience API.
 * @param info Destination for pool information.
 * @returns True when information is available.
 */
static inline bool shared_info(struct shared_pool_info *info)
{
    return shared_info_result(info) == SHARED_OK;
}

#endif
