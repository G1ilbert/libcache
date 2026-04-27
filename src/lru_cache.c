/* lru_cache.c - LRU eviction with TTL, backed by hash map + dlist + pools.
 *
 * The cache is a doubly linked list (head = MRU, tail = LRU) plus a hash
 * index keyed by string. Get moves the node to head; put on a full cache
 * evicts the tail and reuses its CacheNode struct from the node pool.
 *
 * This file exposes lower-level helpers used by cache_api.c. The locking
 * lives in cache_api.c so that the helpers can be composed (e.g. evict +
 * insert) under a single critical section.
 */
#include "lru_cache.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Internal helpers used by cache_api.c. Not in the public header. */
extern CacheNode *lru_node_alloc(LRUCache *c,
                                 const char *key,
                                 const void *value,
                                 size_t size,
                                 time_t expires_at);
extern void       lru_node_free(LRUCache *c, CacheNode *node);
extern void       lru_list_push_head(LRUCache *c, CacheNode *node);
extern void       lru_list_unlink(LRUCache *c, CacheNode *node);
extern void       lru_list_move_to_head(LRUCache *c, CacheNode *node);
extern CacheNode *lru_evict_tail(LRUCache *c);

/* ---------- doubly-linked list ops ---------- */

void lru_list_push_head(LRUCache *c, CacheNode *node) {
    node->prev = NULL;
    node->next = c->head;
    if (c->head) c->head->prev = node;
    c->head = node;
    if (!c->tail) c->tail = node;
}

void lru_list_unlink(LRUCache *c, CacheNode *node) {
    if (node->prev) node->prev->next = node->next;
    else            c->head          = node->next;
    if (node->next) node->next->prev = node->prev;
    else            c->tail          = node->prev;
    node->prev = node->next = NULL;
}

void lru_list_move_to_head(LRUCache *c, CacheNode *node) {
    if (c->head == node) return;
    lru_list_unlink(c, node);
    lru_list_push_head(c, node);
}

/* ---------- node lifecycle ---------- */

/* Allocate a node from the node pool, allocate value bytes from the value
 * pool (or fall back to malloc if value > value_block_size), copy in the
 * key and value. Returns NULL on failure (errno set). */
CacheNode *lru_node_alloc(LRUCache *c,
                          const char *key,
                          const void *value,
                          size_t size,
                          time_t expires_at) {
    CacheNode *node = (CacheNode *)pool_alloc(c->node_pool);
    if (!node) {
        errno = ENOMEM;
        return NULL;
    }
    memset(node, 0, sizeof(*node));

    node->key = strdup(key);
    if (!node->key) {
        pool_dealloc(c->node_pool, node);
        errno = ENOMEM;
        return NULL;
    }

    void *vbuf = NULL;
    size_t vcap = 0;
    if (size <= c->value_block_size) {
        vbuf = pool_alloc(c->value_pool);
        if (vbuf) vcap = c->value_block_size;
    }
    if (!vbuf) {
        /* Oversized value or pool exhausted: malloc fallback.
         * Mark capacity as `size` so dealloc knows to use free(). */
        vbuf = malloc(size ? size : 1);
        if (!vbuf) {
            free(node->key);
            pool_dealloc(c->node_pool, node);
            errno = ENOMEM;
            return NULL;
        }
        vcap = 0; /* sentinel: malloc'd, not pool'd */
    }

    if (size > 0 && value) memcpy(vbuf, value, size);
    node->value      = vbuf;
    node->value_size = size;
    node->value_cap  = vcap;
    node->expires_at = expires_at;
    return node;
}

void lru_node_free(LRUCache *c, CacheNode *node) {
    if (!node) return;
    if (node->value) {
        if (node->value_cap == 0) free(node->value);
        else                      pool_dealloc(c->value_pool, node->value);
    }
    if (node->key) free(node->key);
    pool_dealloc(c->node_pool, node);
}

/* Pop the LRU tail and return it (does NOT free; caller may reuse it).
 * The hash entry for the evicted key is also removed. Returns NULL if
 * cache is empty. */
CacheNode *lru_evict_tail(LRUCache *c) {
    CacheNode *victim = c->tail;
    if (!victim) return NULL;
    if (victim->key) {
        (void)hmap_delete(c->index, victim->key);
    }
    lru_list_unlink(c, victim);
    if (c->size > 0) c->size--;
    c->evictions++;
    return victim;
}
