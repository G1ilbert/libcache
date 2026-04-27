/* cache_api.c - Public API for libcache.
 *
 * Owns the locking discipline:
 *   - read paths (get, exists, stats) take rdlock
 *   - write paths (put, delete, flush) take wrlock
 *   - get() is technically a write (it moves nodes to head and may evict
 *     expired entries), so it takes wrlock too. A future optimization
 *     would be to store the LRU position elsewhere (e.g., a clock-style
 *     reference bit) so reads could be lock-free for hits.
 */
#include "cache_api.h"
#include "thread_safe.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Forward decls for the lru_cache.c helpers. */
extern CacheNode *lru_node_alloc(LRUCache *c, const char *key,
                                 const void *value, size_t size,
                                 time_t expires_at);
extern void       lru_node_free(LRUCache *c, CacheNode *node);
extern void       lru_list_push_head(LRUCache *c, CacheNode *node);
extern void       lru_list_unlink(LRUCache *c, CacheNode *node);
extern void       lru_list_move_to_head(LRUCache *c, CacheNode *node);
extern CacheNode *lru_evict_tail(LRUCache *c);

#define VERSION_STR_(a, b, c) #a "." #b "." #c
#define VERSION_STR(a, b, c)  VERSION_STR_(a, b, c)
static const char kVersion[] =
    VERSION_STR(LIBCACHE_VERSION_MAJOR,
                LIBCACHE_VERSION_MINOR,
                LIBCACHE_VERSION_PATCH);

const char *cache_version(void) { return kVersion; }

/* ---------- create / destroy ---------- */

LRUCache *cache_create(CacheConfig cfg) {
    if (cfg.capacity == 0) { errno = EINVAL; return NULL; }

    LRUCache *c = (LRUCache *)calloc(1, sizeof(*c));
    if (!c) { errno = ENOMEM; return NULL; }

    c->capacity         = cfg.capacity;
    c->default_ttl      = cfg.ttl_seconds;
    c->thread_safe      = cfg.thread_safe ? 1 : 0;
    c->value_block_size = cfg.avg_value_size ? cfg.avg_value_size : 256;

    /* The hash index needs to be larger than capacity to keep load factor
     * under 0.7. Round up to the next pow2 of (capacity * 2). */
    size_t idx_cap = cfg.capacity * 2;
    if (idx_cap < 16) idx_cap = 16;

    c->node_pool  = pool_create(sizeof(CacheNode), cfg.capacity);
    if (!c->node_pool) goto fail;

    c->value_pool = pool_create(c->value_block_size, cfg.capacity);
    if (!c->value_pool) goto fail;

    c->index = hmap_create(idx_cap, NULL);
    if (!c->index) goto fail;

    if (c->thread_safe) {
        if (ts_rwlock_init(&c->rwlock) != 0) goto fail;
    }
    return c;

fail: {
    int saved = errno;
    if (c->index)      hmap_destroy(c->index);
    if (c->value_pool) pool_destroy(c->value_pool);
    if (c->node_pool)  pool_destroy(c->node_pool);
    free(c);
    errno = saved ? saved : ENOMEM;
    return NULL;
}
}

void cache_destroy(LRUCache *c) {
    if (!c) return;
    /* Walk the list and free every node's key + value. The pools will be
     * destroyed below, freeing the underlying memory wholesale -- but we
     * still need to free per-node heap allocations (key strdup, malloc'd
     * oversized values). */
    CacheNode *n = c->head;
    while (n) {
        CacheNode *next = n->next;
        if (n->key) free(n->key);
        if (n->value && n->value_cap == 0) free(n->value);
        n = next;
    }
    if (c->index)      hmap_destroy(c->index);
    if (c->node_pool)  pool_destroy(c->node_pool);
    if (c->value_pool) pool_destroy(c->value_pool);
    if (c->thread_safe) ts_rwlock_destroy(&c->rwlock);
    free(c);
}

/* ---------- internals ---------- */

static inline time_t compute_expires(LRUCache *c, int per_call_ttl) {
    int ttl = (per_call_ttl < 0) ? c->default_ttl : per_call_ttl;
    if (ttl <= 0) return 0;
    return time(NULL) + ttl;
}

/* Insert a fresh node for `key` (caller holds wrlock and has verified key
 * not present). Evicts if needed. Returns 0 on success, -1 on failure. */
static int do_insert(LRUCache *c, const char *key,
                     const void *value, size_t size, time_t expires_at) {
    if (c->size >= c->capacity) {
        CacheNode *victim = lru_evict_tail(c);
        if (victim) lru_node_free(c, victim);
    }
    CacheNode *node = lru_node_alloc(c, key, value, size, expires_at);
    if (!node) return -1;

    if (hmap_put(c->index, key, node) != 0) {
        lru_node_free(c, node);
        return -1;
    }
    lru_list_push_head(c, node);
    c->size++;
    return 0;
}

/* ---------- get / exists ---------- */

static void *get_impl(LRUCache *c, const char *key, size_t *out_size) {
    CacheNode *node = (CacheNode *)hmap_get(c->index, key);
    if (!node) {
        c->misses++;
        return NULL;
    }

    /* TTL check. */
    if (node->expires_at != 0 && time(NULL) > node->expires_at) {
        (void)hmap_delete(c->index, node->key);
        lru_list_unlink(c, node);
        if (c->size > 0) c->size--;
        c->evictions++;
        lru_node_free(c, node);
        c->misses++;
        return NULL;
    }

    lru_list_move_to_head(c, node);
    c->hits++;

    /* Return a heap copy: we may release the lock as soon as we return,
     * and another thread could evict this node before the caller reads
     * the bytes. */
    void *copy = malloc(node->value_size ? node->value_size : 1);
    if (!copy) { errno = ENOMEM; return NULL; }
    if (node->value_size > 0) memcpy(copy, node->value, node->value_size);
    if (out_size) *out_size = node->value_size;
    return copy;
}

void *cache_get(LRUCache *c, const char *key, size_t *out_size) {
    if (!c || !key) { errno = EINVAL; return NULL; }
    if (out_size) *out_size = 0;

    if (c->thread_safe) TS_WRLOCK(&c->rwlock);
    void *r = get_impl(c, key, out_size);
    if (c->thread_safe) TS_UNLOCK(&c->rwlock);
    return r;
}

int cache_exists(LRUCache *c, const char *key) {
    if (!c || !key) { errno = EINVAL; return 0; }

    int present = 0;
    if (c->thread_safe) TS_WRLOCK(&c->rwlock);
    CacheNode *node = (CacheNode *)hmap_get(c->index, key);
    if (node) {
        if (node->expires_at != 0 && time(NULL) > node->expires_at) {
            (void)hmap_delete(c->index, node->key);
            lru_list_unlink(c, node);
            if (c->size > 0) c->size--;
            c->evictions++;
            lru_node_free(c, node);
        } else {
            present = 1;
        }
    }
    if (c->thread_safe) TS_UNLOCK(&c->rwlock);
    return present;
}

/* ---------- put / put_ttl ---------- */

static int put_impl(LRUCache *c, const char *key,
                    const void *value, size_t size, int ttl_seconds) {
    time_t expires = compute_expires(c, ttl_seconds);

    /* Existing key? Update in place + move to head. */
    CacheNode *existing = (CacheNode *)hmap_get(c->index, key);
    if (existing) {
        /* Reallocate value buffer if the new size exceeds the current cap. */
        if (size <= existing->value_cap && existing->value_cap > 0) {
            if (size > 0) memcpy(existing->value, value, size);
            existing->value_size = size;
        } else {
            void *new_buf;
            size_t new_cap;
            if (size <= c->value_block_size) {
                new_buf = pool_alloc(c->value_pool);
                new_cap = new_buf ? c->value_block_size : 0;
            } else {
                new_buf = NULL;
                new_cap = 0;
            }
            if (!new_buf) {
                new_buf = malloc(size ? size : 1);
                if (!new_buf) { errno = ENOMEM; return -1; }
                new_cap = 0;
            }
            if (size > 0) memcpy(new_buf, value, size);

            /* Release old buffer. */
            if (existing->value_cap == 0) free(existing->value);
            else pool_dealloc(c->value_pool, existing->value);

            existing->value      = new_buf;
            existing->value_size = size;
            existing->value_cap  = new_cap;
        }
        existing->expires_at = expires;
        lru_list_move_to_head(c, existing);
        return 0;
    }

    return do_insert(c, key, value, size, expires);
}

int cache_put(LRUCache *c, const char *key, const void *value, size_t size) {
    return cache_put_ttl(c, key, value, size, -1);
}

int cache_put_ttl(LRUCache *c, const char *key,
                  const void *value, size_t size, int ttl_seconds) {
    if (!c || !key) { errno = EINVAL; return -1; }

    if (c->thread_safe) TS_WRLOCK(&c->rwlock);
    int r = put_impl(c, key, value, size, ttl_seconds);
    if (c->thread_safe) TS_UNLOCK(&c->rwlock);
    return r;
}

/* ---------- delete / flush ---------- */

int cache_delete(LRUCache *c, const char *key) {
    if (!c || !key) { errno = EINVAL; return -1; }

    int rc;
    if (c->thread_safe) TS_WRLOCK(&c->rwlock);
    CacheNode *node = (CacheNode *)hmap_get(c->index, key);
    if (!node) {
        rc = -1;
        errno = ENOENT;
    } else {
        (void)hmap_delete(c->index, key);
        lru_list_unlink(c, node);
        if (c->size > 0) c->size--;
        lru_node_free(c, node);
        rc = 0;
    }
    if (c->thread_safe) TS_UNLOCK(&c->rwlock);
    return rc;
}

void cache_flush(LRUCache *c) {
    if (!c) return;
    if (c->thread_safe) TS_WRLOCK(&c->rwlock);

    CacheNode *n = c->head;
    while (n) {
        CacheNode *next = n->next;
        if (n->key) (void)hmap_delete(c->index, n->key);
        lru_node_free(c, n);
        n = next;
    }
    c->head = c->tail = NULL;
    c->size = 0;

    if (c->thread_safe) TS_UNLOCK(&c->rwlock);
}

/* ---------- stats ---------- */

CacheStats cache_stats(LRUCache *c) {
    CacheStats s = (CacheStats){0};
    if (!c) return s;

    if (c->thread_safe) TS_RDLOCK(&c->rwlock);
    s.hits      = c->hits;
    s.misses    = c->misses;
    s.evictions = c->evictions;
    s.entries   = c->size;
    s.capacity  = c->capacity;

    uint64_t total = c->hits + c->misses;
    s.hit_rate = total ? (float)c->hits / (float)total : 0.0f;

    /* Approximate bytes in use. */
    size_t used_nodes = 0, used_values = 0;
    pool_stats(c->node_pool, &used_nodes, NULL);
    pool_stats(c->value_pool, &used_values, NULL);
    s.memory_used = used_nodes * sizeof(CacheNode)
                  + used_values * c->value_block_size;

    if (c->thread_safe) TS_UNLOCK(&c->rwlock);
    return s;
}

/* ---------- JSON helpers ---------- */

int cache_put_json(LRUCache *c, const char *key, const char *json) {
    if (!json) { errno = EINVAL; return -1; }
    /* Store including the NUL terminator so cache_get_json can return it
     * directly without an extra strlen+alloc. */
    return cache_put(c, key, json, strlen(json) + 1);
}

char *cache_get_json(LRUCache *c, const char *key) {
    size_t n = 0;
    void *raw = cache_get(c, key, &n);
    if (!raw) return NULL;
    /* Defensive: ensure NUL termination even if caller stored raw bytes. */
    if (n == 0 || ((char *)raw)[n - 1] != '\0') {
        char *fixed = (char *)realloc(raw, n + 1);
        if (!fixed) { free(raw); errno = ENOMEM; return NULL; }
        fixed[n] = '\0';
        return fixed;
    }
    return (char *)raw;
}
