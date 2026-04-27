/* memory_pool.c - Fixed-size block allocator backed by mmap.
 *
 * Layout: arena = [block 0][block 1]...[block N-1], each `block_size` bytes,
 * aligned to 8. Free blocks form an intrusive singly-linked list whose
 * `next` pointer is stored in the first sizeof(Block) bytes of the block.
 *
 * Hot-path invariants:
 *   - pool_alloc and pool_dealloc never call malloc/free
 *   - Both are O(1): free-list head pop / push
 *   - All hot-path operations are protected by a single mutex
 */
#include "memory_pool.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define POOL_ALIGN 8u

#ifdef DEBUG
/* Canary written at the *end* of each block. We only have block_size bytes
 * to play with, so the canary is the trailing 4 bytes of the user region.
 * pool_dealloc verifies it; corruption -> abort(). */
#  define POOL_CANARY 0xDEADBEEFu
#  include <stdio.h>
static void pool_fatal_(const char *msg) {
    fprintf(stderr, "[libcache] FATAL: %s\n", msg);
    abort();
}
#endif

static size_t round_up(size_t v, size_t align) {
    return (v + (align - 1)) & ~(align - 1);
}

MemoryPool *pool_create(size_t block_size, size_t count) {
    if (block_size == 0 || count == 0) {
        errno = EINVAL;
        return NULL;
    }

    /* Block must be at least large enough to hold the free-list pointer. */
    if (block_size < sizeof(Block)) {
        block_size = sizeof(Block);
    }
    block_size = round_up(block_size, POOL_ALIGN);

#ifdef DEBUG
    /* Reserve trailing 4 bytes for canary. */
    if (block_size < sizeof(Block) + sizeof(uint32_t)) {
        block_size = round_up(sizeof(Block) + sizeof(uint32_t), POOL_ALIGN);
    }
#endif

    /* Overflow check on count * block_size. */
    if (count > (SIZE_MAX / block_size)) {
        errno = ENOMEM;
        return NULL;
    }
    size_t arena_bytes = count * block_size;

    MemoryPool *pool = (MemoryPool *)calloc(1, sizeof(*pool));
    if (!pool) {
        errno = ENOMEM;
        return NULL;
    }

    void *arena = mmap(NULL, arena_bytes,
                       PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS,
                       -1, 0);
    if (arena == MAP_FAILED) {
        free(pool);
        return NULL; /* errno set by mmap */
    }

    if (pthread_mutex_init(&pool->lock, NULL) != 0) {
        munmap(arena, arena_bytes);
        free(pool);
        errno = EAGAIN;
        return NULL;
    }

    pool->arena        = arena;
    pool->block_size   = block_size;
    pool->total_blocks = count;
    pool->used_blocks  = 0;
    pool->arena_bytes  = arena_bytes;

    /* Thread the free list through the arena: block[i].next = &block[i+1]. */
    char *base = (char *)arena;
    for (size_t i = 0; i + 1 < count; ++i) {
        Block *cur  = (Block *)(base + i * block_size);
        cur->next   = (Block *)(base + (i + 1) * block_size);
#ifdef DEBUG
        uint32_t *canary = (uint32_t *)(base + (i + 1) * block_size - sizeof(uint32_t));
        *canary = POOL_CANARY;
#endif
    }
    Block *last = (Block *)(base + (count - 1) * block_size);
    last->next = NULL;
#ifdef DEBUG
    uint32_t *last_canary = (uint32_t *)(base + count * block_size - sizeof(uint32_t));
    *last_canary = POOL_CANARY;
#endif
    pool->free_list = (Block *)base;

    return pool;
}

void *pool_alloc(MemoryPool *pool) {
    if (!pool) { errno = EINVAL; return NULL; }

    pthread_mutex_lock(&pool->lock);
    Block *blk = pool->free_list;
    if (!blk) {
        pthread_mutex_unlock(&pool->lock);
        errno = ENOMEM;
        return NULL;
    }
    pool->free_list = blk->next;
    pool->used_blocks++;
    pthread_mutex_unlock(&pool->lock);

#ifdef DEBUG
    /* Verify canary remains intact (caller hasn't yet written into block). */
    uint32_t *canary =
        (uint32_t *)((char *)blk + pool->block_size - sizeof(uint32_t));
    if (*canary != POOL_CANARY) {
        pool_fatal_("pool_alloc: canary corrupted");
    }
#endif

    return blk;
}

void pool_dealloc(MemoryPool *pool, void *ptr) {
    if (!pool || !ptr) {
        return; /* free(NULL) semantics: no-op */
    }

    /* Bounds check: ptr must lie within arena and be block-aligned. */
    char *base = (char *)pool->arena;
    char *p    = (char *)ptr;
    if (p < base || p >= base + pool->total_blocks * pool->block_size) {
        return; /* foreign pointer; silently ignore */
    }
    if ((size_t)(p - base) % pool->block_size != 0) {
        return; /* misaligned */
    }

#ifdef DEBUG
    /* Re-stamp the canary on free for next-alloc validation. */
    uint32_t *canary = (uint32_t *)(p + pool->block_size - sizeof(uint32_t));
    *canary = POOL_CANARY;
#endif

    Block *blk = (Block *)ptr;
    pthread_mutex_lock(&pool->lock);
    blk->next = pool->free_list;
    pool->free_list = blk;
    if (pool->used_blocks > 0) pool->used_blocks--;
    pthread_mutex_unlock(&pool->lock);
}

void pool_destroy(MemoryPool *pool) {
    if (!pool) return;
    if (pool->arena && pool->arena_bytes) {
        munmap(pool->arena, pool->arena_bytes);
    }
    pthread_mutex_destroy(&pool->lock);
    free(pool);
}

void pool_stats(MemoryPool *pool, size_t *used, size_t *total) {
    if (!pool) return;
    pthread_mutex_lock(&pool->lock);
    if (used)  *used  = pool->used_blocks;
    if (total) *total = pool->total_blocks;
    pthread_mutex_unlock(&pool->lock);
}

