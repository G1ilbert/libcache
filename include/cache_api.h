/* cache_api.h - PUBLIC API for libcache.
 *
 * This is the only header consumers of libcache need to include.
 *
 *   #include <cache_api.h>
 *   LRUCache *c = cache_create((CacheConfig){
 *       .capacity = 10000,
 *       .avg_value_size = 256,
 *       .ttl_seconds = 60,
 *       .thread_safe = 1,
 *   });
 *
 * All functions return error codes (negative on failure) or NULL pointers
 * on failure. errno is set when meaningful (ENOMEM, EINVAL, ENOENT).
 *
 * Thread safety: when CacheConfig.thread_safe is non-zero, every public
 * function takes the cache's pthread_rwlock_t internally and is safe
 * to call concurrently.
 */
#ifndef LIBCACHE_CACHE_API_H
#define LIBCACHE_CACHE_API_H

#include <stddef.h>
#include <stdint.h>

#include "lru_cache.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef LIBCACHE_API
#  if defined(_WIN32)
#    define LIBCACHE_API __declspec(dllexport)
#  else
#    define LIBCACHE_API __attribute__((visibility("default")))
#  endif
#endif

#define LIBCACHE_VERSION_MAJOR 1
#define LIBCACHE_VERSION_MINOR 0
#define LIBCACHE_VERSION_PATCH 0

typedef struct {
    size_t capacity;        /* max entries; required, > 0       */
    size_t avg_value_size;  /* hint for value-pool block size   */
    int    ttl_seconds;     /* default TTL; 0 = never expire    */
    int    thread_safe;     /* 1 = take rwlock; 0 = no locking  */
} CacheConfig;

typedef struct {
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
    float    hit_rate;      /* hits / (hits + misses); 0 if both 0 */
    size_t   memory_used;   /* approximate bytes in use            */
    size_t   entries;       /* current entry count                 */
    size_t   capacity;      /* configured capacity                 */
} CacheStats;

/* Create cache. Returns NULL on EINVAL/ENOMEM. */
LIBCACHE_API LRUCache  *cache_create(CacheConfig cfg);

/* Insert/replace. Returns 0 on success, -1 on failure.
 * The value bytes are copied into the cache. */
LIBCACHE_API int        cache_put(LRUCache *c,
                                  const char *key,
                                  const void *value,
                                  size_t size);

/* Like cache_put, but with a per-entry TTL override (seconds).
 * ttl_seconds = 0 means no expiry; < 0 means use cache default. */
LIBCACHE_API int        cache_put_ttl(LRUCache *c,
                                      const char *key,
                                      const void *value,
                                      size_t size,
                                      int ttl_seconds);

/* Lookup. Returns a NEWLY ALLOCATED copy of the value (caller frees with free()).
 * On miss returns NULL. *out_size is set on hit if non-NULL.
 *
 * Why a copy? In a thread-safe cache we cannot safely return a pointer into
 * the cache's storage: another thread could evict it between get() returning
 * and the caller reading the bytes. */
LIBCACHE_API void      *cache_get(LRUCache *c,
                                  const char *key,
                                  size_t *out_size);

/* Remove a key. Returns 0 if removed, -1 if not present. */
LIBCACHE_API int        cache_delete(LRUCache *c, const char *key);

/* Returns 1 if present (and not expired), 0 otherwise. */
LIBCACHE_API int        cache_exists(LRUCache *c, const char *key);

/* Remove every entry. Stats counters are preserved. */
LIBCACHE_API void       cache_flush(LRUCache *c);

/* Snapshot of stats. Cheap; takes the rwlock briefly in thread-safe mode. */
LIBCACHE_API CacheStats cache_stats(LRUCache *c);

/* Tear down the cache and release all memory. */
LIBCACHE_API void       cache_destroy(LRUCache *c);

/* CRUD helpers: store a NUL-terminated JSON string.
 * cache_get_json returns a heap-allocated NUL-terminated string;
 * caller must free() it. Returns NULL on miss. */
LIBCACHE_API int        cache_put_json(LRUCache *c,
                                       const char *key,
                                       const char *json);
LIBCACHE_API char      *cache_get_json(LRUCache *c, const char *key);

/* Library version string, e.g. "1.0.0". */
LIBCACHE_API const char *cache_version(void);

#ifdef __cplusplus
}
#endif

#endif /* LIBCACHE_CACHE_API_H */
