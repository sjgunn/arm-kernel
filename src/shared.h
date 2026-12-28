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
#define SHARED_REGION_MAX_WIDTH 320
#define SHARED_REGION_MAX_HEIGHT 320
#define SHARED_REGION_CAPACITY (240u * 320u * 2u)
#define SHARED_REGION_HEADER_SIZE 64
#define SHARED_REGION_SIZE (SHARED_REGION_HEADER_SIZE + SHARED_REGION_CAPACITY)
#define SHARED_REGION_TILE 32
#define SHARED_REGION_TILE_COLUMNS ((SHARED_REGION_MAX_WIDTH + SHARED_REGION_TILE - 1) / SHARED_REGION_TILE)
#define SHARED_REGION_TILE_ROWS ((SHARED_REGION_MAX_HEIGHT + SHARED_REGION_TILE - 1) / SHARED_REGION_TILE)
#define SHARED_REGION_TILE_WORDS ((SHARED_REGION_TILE_COLUMNS * SHARED_REGION_TILE_ROWS + 31) / 32)

struct thread;

/** Thread mutex and kernel-managed ownership chain. */
struct kernel_mutex
{
    struct thread *owner;
    struct kernel_mutex *next_owned;
};

/** Named, writable RGB565 framebuffer; pixels follow the aligned header. */
struct shared_region
{
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t format;
    uint32_t generation;
    uint32_t brightness;
    uint32_t active;
    uint32_t frames;
    union
    {
        struct kernel_mutex mutex;
        uint64_t alignment[2];
    };
    uint32_t dirty[SHARED_REGION_TILE_WORDS];
    uint16_t pixels[];
};

/** Dirty rectangle in pixels, with width and height rather than end coordinates. */
struct shared_region_rect
{
    uint16_t x;
    uint16_t y;
    uint16_t width;
    uint16_t height;
};

#define SHARED_REGION_RGB565 1

_Static_assert(sizeof(struct shared_region) == SHARED_REGION_HEADER_SIZE, "shared region pixels must be aligned");
_Static_assert(offsetof(struct shared_region, pixels) == SHARED_REGION_HEADER_SIZE, "shared region pixels must follow the header");
_Static_assert(SHARED_REGION_SIZE % 32 == 0, "shared region must be MPU aligned");
_Static_assert(sizeof(struct kernel_mutex) <= sizeof(uint64_t) * 2, "shared mutex must fit in the region header");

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

/** Claim the one framebuffer for the calling process; dimensions are logical pixels. */
struct shared_region *shared_region_claim(const char *name, uint32_t width, uint32_t height);
/** Look up an active region by name, or return NULL while it is unclaimed. */
struct shared_region *shared_region_lookup(const char *name);
/** Release a region owned by the calling process. */
bool shared_region_release(struct shared_region *region);

bool kernel_mutex_lock_cancelable(struct kernel_mutex *mutex);
void kernel_mutex_unlock(struct kernel_mutex *mutex);

/** Lock pixels cancelably using the existing mutex SVC; cleanup releases it on thread exit. */
static inline bool shared_region_lock(struct shared_region *region)
{
    if (!region || !__atomic_load_n(&region->active, __ATOMIC_ACQUIRE))
    {
        return false;
    }

    uint32_t generation = __atomic_load_n(&region->generation, __ATOMIC_ACQUIRE);
    if (!kernel_mutex_lock_cancelable(&region->mutex))
    {
        return false;
    }

    if (!__atomic_load_n(&region->active, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&region->generation, __ATOMIC_ACQUIRE) != generation)
    {
        kernel_mutex_unlock(&region->mutex);
        return false;
    }

    return true;
}

static inline bool shared_region_unlock(struct shared_region *region)
{
    if (!region)
    {
        return false;
    }

    kernel_mutex_unlock(&region->mutex);
    return true;
}

/** Mark changed tiles directly in shared RAM; no SVC is required. */
static inline bool shared_region_dirty(struct shared_region *region, const struct shared_region_rect *rect)
{
    if (!region || !__atomic_load_n(&region->active, __ATOMIC_ACQUIRE) || !rect || !rect->width || !rect->height || rect->x >= region->width ||
        rect->y >= region->height || rect->width > region->width - rect->x ||
        rect->height > region->height - rect->y)
    {
        return false;
    }

    unsigned first_x = rect->x / SHARED_REGION_TILE;
    unsigned last_x = (rect->x + rect->width - 1) / SHARED_REGION_TILE;
    unsigned first_y = rect->y / SHARED_REGION_TILE;
    unsigned last_y = (rect->y + rect->height - 1) / SHARED_REGION_TILE;
    for (unsigned y = first_y; y <= last_y; y++)
    {
        for (unsigned x = first_x; x <= last_x; x++)
        {
            unsigned tile = y * SHARED_REGION_TILE_COLUMNS + x;
            __atomic_fetch_or(&region->dirty[tile / 32], 1u << (tile % 32), __ATOMIC_RELEASE);
        }
    }

    return true;
}

/** Consume pending tiles and return their clipped bounding rectangle; no SVC is required. */
static inline bool shared_region_take_dirty(struct shared_region *region, struct shared_region_rect *rect)
{
    if (!region || !rect)
    {
        return false;
    }

    uint32_t left = region->width, top = region->height, right = 0, bottom = 0;
    for (unsigned word = 0; word < SHARED_REGION_TILE_WORDS; word++)
    {
        uint32_t bits = __atomic_exchange_n(&region->dirty[word], 0, __ATOMIC_ACQ_REL);
        while (bits)
        {
            unsigned bit = __builtin_ctz(bits);
            unsigned tile = word * 32 + bit;
            unsigned x = (tile % SHARED_REGION_TILE_COLUMNS) * SHARED_REGION_TILE;
            unsigned y = (tile / SHARED_REGION_TILE_COLUMNS) * SHARED_REGION_TILE;
            if (x < region->width && y < region->height)
            {
                unsigned xend = x + SHARED_REGION_TILE < region->width ? x + SHARED_REGION_TILE : region->width;
                unsigned yend = y + SHARED_REGION_TILE < region->height ? y + SHARED_REGION_TILE : region->height;
                left = x < left ? x : left;
                top = y < top ? y : top;
                right = xend > right ? xend : right;
                bottom = yend > bottom ? yend : bottom;
            }

            bits &= bits - 1;
        }
    }

    if (right <= left || bottom <= top)
    {
        return false;
    }

    *rect = (struct shared_region_rect){.x = left, .y = top, .width = right - left, .height = bottom - top};
    return true;
}

/** Set backlight brightness (0 off, 255 maximum) without an SVC. */
static inline bool shared_region_set_brightness(struct shared_region *region, uint32_t brightness)
{
    if (!region || !__atomic_load_n(&region->active, __ATOMIC_ACQUIRE) || brightness > 255)
    {
        return false;
    }

    __atomic_store_n(&region->brightness, brightness, __ATOMIC_RELEASE);
    return true;
}

static inline uint32_t shared_region_brightness(struct shared_region *region)
{
    return region ? __atomic_load_n(&region->brightness, __ATOMIC_ACQUIRE) : 0;
}

static inline uint16_t shared_region_color(uint8_t red, uint8_t green, uint8_t blue)
{
    return (uint16_t)(((red & 0xf8u) << 8) | ((green & 0xfcu) << 3) | (blue >> 3));
}

static inline uint16_t *shared_region_pixel(struct shared_region *region, uint32_t x, uint32_t y)
{
    if (!region || x >= region->width || y >= region->height)
    {
        return NULL;
    }

    return (uint16_t *)((uint8_t *)region->pixels + y * region->stride) + x;
}

/**
 * @brief Copy a consistent value from a shared view without a syscall.
 * @param view Pointer returned by shared_lookup.
 * @param out Destination for the payload.
 * @param capacity Destination capacity in bytes.
 * @param length Destination for the published length; zero means unpublished.
 * @param count Optional publication count from the same consistent snapshot.
 * @returns True when a stable value fits; false for invalid arguments or insufficient capacity.
 */
static inline bool shared_view_read_count(const struct shared_view *view, void *out, size_t capacity, size_t *length, uint32_t *count)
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
        uint32_t published = count ? __atomic_load_n(&view->count, __ATOMIC_ACQUIRE) : 0;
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
            if (count)
            {
                *count = published;
            }

            return true;
        }
    }
}

/** Copy a consistent value without returning its publication count. */
static inline bool shared_view_read(const struct shared_view *view, void *out, size_t capacity, size_t *length)
{
    return shared_view_read_count(view, out, capacity, length, NULL);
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
