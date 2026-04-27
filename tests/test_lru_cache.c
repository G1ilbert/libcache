/* test_lru_cache.c - put / get / eviction / stats. */
#include "cache_api.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static LRUCache *make(size_t cap, int ttl) {
    CacheConfig cfg = {
        .capacity       = cap,
        .avg_value_size = 64,
        .ttl_seconds    = ttl,
        .thread_safe    = 0,
    };
    LRUCache *c = cache_create(cfg);
    assert(c);
    return c;
}

static void test_put_get_basic(void) {
    LRUCache *c = make(8, 0);
    const char *v = "hello";
    assert(cache_put(c, "k1", v, strlen(v) + 1) == 0);
    size_t n = 0;
    char *got = (char *)cache_get(c, "k1", &n);
    assert(got);
    assert(strcmp(got, "hello") == 0);
    assert(n == strlen(v) + 1);
    free(got);

    assert(cache_get(c, "missing", NULL) == NULL);

    cache_destroy(c);
    printf("[PASS] test_put_get_basic\n");
}

static void test_overwrite_updates_value(void) {
    LRUCache *c = make(8, 0);
    cache_put(c, "k", "first",  6);
    cache_put(c, "k", "second", 7);
    char *got = (char *)cache_get(c, "k", NULL);
    assert(got && strcmp(got, "second") == 0);
    free(got);
    cache_destroy(c);
    printf("[PASS] test_overwrite_updates_value\n");
}

static void test_lru_eviction(void) {
    LRUCache *c = make(3, 0);
    cache_put(c, "a", "1", 2);
    cache_put(c, "b", "2", 2);
    cache_put(c, "c", "3", 2);

    /* Touch "a" so it becomes MRU; b is now LRU. */
    char *got = (char *)cache_get(c, "a", NULL);
    assert(got); free(got);

    /* Insert "d" -> should evict "b" (LRU). */
    cache_put(c, "d", "4", 2);

    assert(cache_exists(c, "a") == 1);
    assert(cache_exists(c, "b") == 0);  /* evicted */
    assert(cache_exists(c, "c") == 1);
    assert(cache_exists(c, "d") == 1);

    CacheStats s = cache_stats(c);
    assert(s.evictions >= 1);

    cache_destroy(c);
    printf("[PASS] test_lru_eviction\n");
}

static void test_delete(void) {
    LRUCache *c = make(8, 0);
    cache_put(c, "k", "v", 2);
    assert(cache_delete(c, "k") == 0);
    assert(cache_get(c, "k", NULL) == NULL);
    assert(cache_delete(c, "k") == -1); /* second delete fails */
    cache_destroy(c);
    printf("[PASS] test_delete\n");
}

static void test_flush(void) {
    LRUCache *c = make(8, 0);
    for (int i = 0; i < 5; ++i) {
        char k[8]; snprintf(k, sizeof(k), "k%d", i);
        cache_put(c, k, "v", 2);
    }
    cache_flush(c);
    for (int i = 0; i < 5; ++i) {
        char k[8]; snprintf(k, sizeof(k), "k%d", i);
        assert(cache_get(c, k, NULL) == NULL);
    }
    cache_destroy(c);
    printf("[PASS] test_flush\n");
}

static void test_stats_hit_rate(void) {
    LRUCache *c = make(8, 0);
    cache_put(c, "k", "v", 2);
    void *x;
    x = cache_get(c, "k", NULL); free(x);   /* hit */
    x = cache_get(c, "k", NULL); free(x);   /* hit */
    x = cache_get(c, "missing", NULL);      /* miss */
    (void)x;
    CacheStats s = cache_stats(c);
    assert(s.hits == 2 && s.misses == 1);
    assert(s.hit_rate > 0.66f && s.hit_rate < 0.67f);
    cache_destroy(c);
    printf("[PASS] test_stats_hit_rate\n");
}

static void test_json_helpers(void) {
    LRUCache *c = make(8, 0);
    const char *json = "{\"a\":1,\"b\":[2,3]}";
    assert(cache_put_json(c, "obj", json) == 0);
    char *got = cache_get_json(c, "obj");
    assert(got && strcmp(got, json) == 0);
    free(got);
    cache_destroy(c);
    printf("[PASS] test_json_helpers\n");
}

static void test_invalid_inputs(void) {
    LRUCache *c = make(4, 0);
    assert(cache_put(c, NULL, "v", 1) == -1);
    assert(cache_get(c, NULL, NULL) == NULL);
    assert(cache_delete(c, NULL) == -1);
    assert(cache_exists(c, NULL) == 0);
    cache_destroy(c);
    cache_destroy(NULL);
    printf("[PASS] test_invalid_inputs\n");
}

int main(void) {
    test_put_get_basic();
    test_overwrite_updates_value();
    test_lru_eviction();
    test_delete();
    test_flush();
    test_stats_hit_rate();
    test_json_helpers();
    test_invalid_inputs();
    printf("test_lru_cache: all passed\n");
    return 0;
}
