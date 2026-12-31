#ifndef MCP3008_H
#define MCP3008_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "../../kernel.h"

#define MCP3008_RING_CAPACITY 480
#define MCP3008_RING_HEADER_SIZE 64
#define MCP3008_RING_SIZE (MCP3008_RING_HEADER_SIZE + MCP3008_RING_CAPACITY * 4)
#define MCP3008_RING_OFFSET (KERNEL_SHARED_REGION_OFFSET - KERNEL_SHARED_RESERVED_SIZE - MCP3008_RING_SIZE)
#define MCP3008_SAMPLE_ERROR 1u

struct mcp3008_sample
{
    uint16_t value;
    uint8_t channel;
    uint8_t flags;
};

struct mcp3008_ring
{
    char name[SHARED_KEY_SIZE];
    uint8_t reserved[3];
    uint32_t owner;
    uint32_t generation;
    uint32_t active;
    uint32_t capacity;
    uint32_t entry_size;
    uint32_t mask;
    uint32_t rate;
    uint32_t sequence;
    uint32_t errors;
    uint32_t samples[];
};

_Static_assert(sizeof(struct mcp3008_ring) == MCP3008_RING_HEADER_SIZE, "MCP3008 ring samples must be aligned");
_Static_assert(offsetof(struct mcp3008_ring, samples) == MCP3008_RING_HEADER_SIZE, "MCP3008 ring samples must follow the header");
_Static_assert(MCP3008_RING_OFFSET >= 0 && MCP3008_RING_OFFSET % 32 == 0, "MCP3008 ring must fit in public shared RAM");

static inline struct mcp3008_ring *mcp3008_ring_memory(void)
{
    return (struct mcp3008_ring *)((uint8_t *)kernel_shared_memory(NULL) + MCP3008_RING_OFFSET);
}

static inline struct mcp3008_ring *mcp3008_ring_claim(const char *name, uint32_t mask, uint32_t rate)
{
    if (!name || !*name || strlen(name) >= SHARED_KEY_SIZE || !mask || mask > 0xff || !rate || rate > 200000)
    {
        return NULL;
    }

    struct mcp3008_ring *ring = mcp3008_ring_memory();
    uint32_t owner = process_current_id();
    if (!owner)
    {
        return NULL;
    }

    uint32_t previous = __atomic_load_n(&ring->owner, __ATOMIC_ACQUIRE);
    if (previous && previous != owner && !process_exists(previous))
    {
        __atomic_compare_exchange_n(&ring->owner, &previous, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
        previous = __atomic_load_n(&ring->owner, __ATOMIC_ACQUIRE);
    }

    if (previous && previous != owner)
    {
        return NULL;
    }

    if (!previous && !__atomic_compare_exchange_n(&ring->owner, &previous, owner, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    {
        return NULL;
    }

    if (previous && __atomic_load_n(&ring->active, __ATOMIC_ACQUIRE) && strcmp(ring->name, name) == 0)
    {
        return ring;
    }

    if (previous && __atomic_load_n(&ring->active, __ATOMIC_ACQUIRE))
    {
        return NULL;
    }

    __atomic_store_n(&ring->active, 0, __ATOMIC_RELEASE);
    strcpy(ring->name, name);
    ring->capacity = MCP3008_RING_CAPACITY;
    ring->entry_size = sizeof(struct mcp3008_sample);
    ring->mask = mask;
    ring->rate = rate;
    __atomic_store_n(&ring->sequence, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ring->errors, 0, __ATOMIC_RELEASE);
    __atomic_fetch_add(&ring->generation, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&ring->active, 1, __ATOMIC_RELEASE);
    return ring;
}

static inline struct mcp3008_ring *mcp3008_ring_lookup(const char *name)
{
    struct mcp3008_ring *ring = mcp3008_ring_memory();
    uint32_t owner = __atomic_load_n(&ring->owner, __ATOMIC_ACQUIRE);
    if (!name || !*name || !owner || !__atomic_load_n(&ring->active, __ATOMIC_ACQUIRE) ||
        strcmp(ring->name, name) != 0 || !process_exists(owner))
    {
        return NULL;
    }

    return ring;
}

static inline bool mcp3008_ring_release(struct mcp3008_ring *ring)
{
    if (ring != mcp3008_ring_memory())
    {
        return false;
    }

    uint32_t owner = process_current_id();
    if (!owner || __atomic_load_n(&ring->owner, __ATOMIC_ACQUIRE) != owner)
    {
        return false;
    }

    __atomic_store_n(&ring->active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ring->owner, 0, __ATOMIC_RELEASE);
    __atomic_fetch_add(&ring->generation, 1, __ATOMIC_RELEASE);
    return true;
}

static inline bool mcp3008_ring_push(struct mcp3008_ring *ring, unsigned channel, uint16_t value, uint8_t flags)
{
    if (!ring || !__atomic_load_n(&ring->active, __ATOMIC_ACQUIRE) || channel >= 8 || ring->capacity != MCP3008_RING_CAPACITY)
    {
        return false;
    }

    uint32_t sequence = __atomic_load_n(&ring->sequence, __ATOMIC_RELAXED);
    uint32_t word = (value & 0x3ffu) | ((channel & 7u) << 10) | ((flags & 7u) << 13);
    __atomic_store_n(&ring->samples[sequence % ring->capacity], word, __ATOMIC_RELEASE);
    __atomic_store_n(&ring->sequence, sequence + 1, __ATOMIC_RELEASE);
    if (flags & MCP3008_SAMPLE_ERROR)
    {
        __atomic_fetch_add(&ring->errors, 1, __ATOMIC_RELAXED);
    }

    return true;
}

static inline uint32_t mcp3008_ring_tail(const struct mcp3008_ring *ring)
{
    return ring ? __atomic_load_n(&ring->sequence, __ATOMIC_ACQUIRE) : 0;
}

static inline unsigned mcp3008_ring_read(const struct mcp3008_ring *ring, uint32_t *cursor,
                                         struct mcp3008_sample *out, unsigned capacity, uint32_t *dropped)
{
    if (!ring || !cursor || !out || !capacity || ring->capacity != MCP3008_RING_CAPACITY)
    {
        return 0;
    }

    if (dropped)
    {
        *dropped = 0;
    }

    for (;;)
    {
        uint32_t head = mcp3008_ring_tail(ring);
        uint32_t available = head - *cursor;
        if (available > ring->capacity)
        {
            uint32_t lost = available - ring->capacity;
            *cursor = head - ring->capacity;
            available = ring->capacity;
            if (dropped)
            {
                *dropped += lost;
            }
        }

        unsigned count = available < capacity ? available : capacity;
        for (unsigned i = 0; i < count; i++)
        {
            uint32_t word = __atomic_load_n(&ring->samples[(*cursor + i) % ring->capacity], __ATOMIC_ACQUIRE);
            out[i].value = word & 0x3ffu;
            out[i].channel = (word >> 10) & 7u;
            out[i].flags = (word >> 13) & 7u;
        }

        if (mcp3008_ring_tail(ring) - *cursor > ring->capacity)
        {
            continue;
        }

        *cursor += count;
        return count;
    }
}

#endif
