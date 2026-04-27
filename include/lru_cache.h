/* lru_cache.h - LRU cache with TTL, memory pools, and rwlock concurrency.
 *
 * - HashMap index: O(1) average lookup
 * - Doubly linked list: head = MRU, tail = LRU
 * - Two memory pools: one for CacheNode structs, one for value bytes
 * - pthread_rwlock_t: many concurrent readers, exclusive writers
 */
#ifndef LIBCACHE_LRU_CACHE_H
#define LIBCACHE_LRU_CACHE_H
#include <pthread.h>

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "hash_map.h"
#include "memory_pool.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CacheNode {
    char             *key;          /* heap-allocated copy           */
    void             *value;        /* pool-allocated bytes          */
    size_t            value_size;
    size_t            value_cap;    /* capacity of pool block        */
    time_t            expires_at;   /* 0 = no expiry                 */
    struct CacheNode *prev, *next;  /* MRU <-> LRU                   */
} CacheNode;

typedef struct {
    HashMap         *index;
    CacheNode       *head;          /* MRU end */
    CacheNode       *tail;          /* LRU end */
    MemoryPool      *node_pool;     /* CacheNode struct allocations  */
    MemoryPool      *value_pool;    /* value byte allocations        */
    size_t           capacity;
    size_t           size;
    size_t           value_block_size;
    int              default_ttl;   /* seconds; 0 = no expiry        */
    int              thread_safe;
    uint64_t         hits;
    uint64_t         misses;
    uint64_t         evictions;
    pthread_rwlock_t rwlock;
} LRUCache;

#ifdef __cplusplus
}
#endif

#endif /* LIBCACHE_LRU_CACHE_H */
