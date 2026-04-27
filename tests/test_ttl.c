/* test_ttl.c - per-entry TTL expiry behavior. */
#include "cache_api.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_ttl_default(void) {
    CacheConfig cfg = {
        .capacity       = 8,
        .avg_value_size = 32,
        .ttl_seconds    = 1,   /* default TTL: 1s */
        .thread_safe    = 0,
    };
    LRUCache *c = cache_create(cfg);
    assert(c);

    cache_put(c, "k", "v", 2);

    char *got = (char *)cache_get(c, "k", NULL);
    assert(got && strcmp(got, "v") == 0);
    free(got);

    sleep(2);

    /* After TTL: should miss, eviction counter should grow. */
    void *v2 = cache_get(c, "k", NULL);
    assert(v2 == NULL);

    CacheStats s = cache_stats(c);
    assert(s.evictions >= 1);
    assert(s.misses >= 1);

    cache_destroy(c);
    printf("[PASS] test_ttl_default\n");
}

static void test_ttl_per_entry_override(void) {
    CacheConfig cfg = {
        .capacity = 8, .avg_value_size = 32,
        .ttl_seconds = 0, .thread_safe = 0,
    };
    LRUCache *c = cache_create(cfg);
    assert(c);

    /* Override default (no expiry) with per-entry 1s TTL. */
    assert(cache_put_ttl(c, "k", "v", 2, 1) == 0);
    assert(cache_exists(c, "k") == 1);
    sleep(2);
    assert(cache_exists(c, "k") == 0);

    /* And: a no-TTL put should outlive a sleep. */
    assert(cache_put_ttl(c, "perm", "v", 2, 0) == 0);
    sleep(1);
    assert(cache_exists(c, "perm") == 1);

    cache_destroy(c);
    printf("[PASS] test_ttl_per_entry_override\n");
}

int main(void) {
    test_ttl_default();
    test_ttl_per_entry_override();
    printf("test_ttl: all passed\n");
    return 0;
}
