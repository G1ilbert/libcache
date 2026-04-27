/* memory_pool.h - Fixed-size block memory pool allocator.
 *
 * Backed by mmap'd anonymous memory; intrusive free list; O(1) alloc/free.
 * Thread-safe via an internal pthread_mutex_t.
 */
#ifndef LIBCACHE_MEMORY_POOL_H
#define LIBCACHE_MEMORY_POOL_H

#include <stddef.h>
#include <stdint.h>
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Intrusive free-list node. Sits at the start of every free block. */
typedef struct Block {
    struct Block *next;
} Block;

typedef struct {
    void            *arena;        /* mmap'd contiguous region          */
    Block           *free_list;    /* head of available blocks          */
    size_t           block_size;   /* fixed size per block (rounded up) */
    size_t           total_blocks;
    size_t           used_blocks;
    size_t           arena_bytes;  /* total mmap size, for munmap       */
    pthread_mutex_t  lock;
} MemoryPool;

/* Create a pool of `count` blocks of `block_size` bytes.
 * block_size is rounded up to at least sizeof(Block) and 8-byte aligned.
 * Returns NULL on failure (errno set). */
MemoryPool *pool_create(size_t block_size, size_t count);

/* Pop a block from the free list. Returns NULL when exhausted (errno=ENOMEM). */
void       *pool_alloc(MemoryPool *pool);

/* Return a block to the free list. ptr must have come from pool_alloc on the
 * same pool, and must not be deallocated twice. */
void        pool_dealloc(MemoryPool *pool, void *ptr);

/* munmap the arena, destroy the mutex, free the descriptor. */
void        pool_destroy(MemoryPool *pool);

/* Snapshot of current usage. Either out parameter may be NULL. */
void        pool_stats(MemoryPool *pool, size_t *used, size_t *total);

#ifdef __cplusplus
}
#endif

#endif /* LIBCACHE_MEMORY_POOL_H */
