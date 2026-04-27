/* hash_map.h - Open-addressing hash map with Robin Hood probing.
 *
 * - FNV-1a 32-bit hash
 * - Power-of-two capacity (mask = capacity - 1)
 * - Load factor threshold 0.7, doubles on grow
 * - Tombstone deletion to preserve probe chains
 * - Optional MemoryPool for value storage (entries themselves live in `buckets`)
 */
#ifndef LIBCACHE_HASH_MAP_H
#define LIBCACHE_HASH_MAP_H

#include <stddef.h>
#include <stdint.h>

#include "memory_pool.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Slot states encoded in `occupied`. */
enum {
    HM_EMPTY     = 0,
    HM_OCCUPIED  = 1,
    HM_TOMBSTONE = 2
};

typedef struct {
    char    *key;        /* heap-allocated copy (strdup'd)              */
    void    *value_ptr;  /* opaque value pointer (typically pool block) */
    uint32_t hash;       /* FNV-1a of key                               */
    uint8_t  occupied;   /* HM_EMPTY | HM_OCCUPIED | HM_TOMBSTONE       */
} HMEntry;

typedef struct {
    HMEntry    *buckets;
    size_t      capacity;  /* always power of 2 */
    size_t      count;     /* live entries (excludes tombstones) */
    size_t      tombstones;
    MemoryPool *pool;      /* optional: used by callers, not by hmap itself */
} HashMap;

/* Create a hash map. initial_cap is rounded up to the next power of two,
 * with a minimum of 16. `pool` may be NULL; it is stored for caller
 * convenience and is not used by hmap itself. */
HashMap *hmap_create(size_t initial_cap, MemoryPool *pool);

/* Insert or replace. Returns 0 on success, -1 on allocation failure. */
int      hmap_put(HashMap *m, const char *key, void *val);

/* Lookup. Returns the stored value pointer, or NULL if absent. */
void    *hmap_get(HashMap *m, const char *key);

/* Remove. Returns 0 if removed, -1 if not present. */
int      hmap_delete(HashMap *m, const char *key);

/* Free buckets, keys, and the map descriptor. The MemoryPool is NOT
 * destroyed (the caller owns it). */
void     hmap_destroy(HashMap *m);

/* FNV-1a 32-bit, exposed for tests. */
uint32_t hmap_hash(const char *key);

#ifdef __cplusplus
}
#endif

#endif /* LIBCACHE_HASH_MAP_H */
