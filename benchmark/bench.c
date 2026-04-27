/* bench.c - micro-benchmarks for libcache.
 *
 * Measures:
 *   1. cache_put throughput (warm cache, no evictions)
 *   2. cache_get hit latency (single-threaded)
 *   3. cache_get with mixed hit/miss ratio
 *   4. simulated "DB" miss path (sleep 100us) vs cache hit
 *
 * The Redis comparison cell is filled in by the user from `redis-benchmark`
 * results -- this binary doesn't link Redis.
 */
#include "cache_api.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define WARMUP_KEYS  10000
#define ITERATIONS   1000000

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void fill_cache(LRUCache *c, size_t n) {
    char k[32];
    char v[64];
    memset(v, 'x', sizeof(v) - 1);
    v[sizeof(v) - 1] = '\0';
    for (size_t i = 0; i < n; ++i) {
        snprintf(k, sizeof(k), "key:%zu", i);
        cache_put(c, k, v, sizeof(v));
    }
}

static double bench_put(LRUCache *c) {
    char k[32];
    char v[64];
    memset(v, 'y', sizeof(v) - 1);
    v[sizeof(v) - 1] = '\0';

    uint64_t t0 = now_ns();
    for (int i = 0; i < ITERATIONS; ++i) {
        snprintf(k, sizeof(k), "key:%d", i % WARMUP_KEYS);
        cache_put(c, k, v, sizeof(v));
    }
    uint64_t t1 = now_ns();
    return (double)(t1 - t0) / ITERATIONS;
}

static double bench_get_hit(LRUCache *c) {
    char k[32];
    uint64_t t0 = now_ns();
    for (int i = 0; i < ITERATIONS; ++i) {
        snprintf(k, sizeof(k), "key:%d", i % WARMUP_KEYS);
        void *v = cache_get(c, k, NULL);
        free(v);
    }
    uint64_t t1 = now_ns();
    return (double)(t1 - t0) / ITERATIONS;
}

static double bench_get_mixed(LRUCache *c) {
    char k[32];
    uint64_t t0 = now_ns();
    for (int i = 0; i < ITERATIONS; ++i) {
        /* 50% hit, 50% miss */
        int id = (i & 1) ? (i % WARMUP_KEYS) : (i + 999999);
        snprintf(k, sizeof(k), "key:%d", id);
        void *v = cache_get(c, k, NULL);
        free(v);
    }
    uint64_t t1 = now_ns();
    return (double)(t1 - t0) / ITERATIONS;
}

/* Simulate a DB call: 100 microseconds. Compare cache hit vs always-fetch. */
static double simulated_db_call(void) {
    uint64_t t0 = now_ns();
    /* busy spin ~100us so we don't depend on usleep granularity */
    while (now_ns() - t0 < 100000ull) { /* spin */ }
    return 100000.0;
}

static void bench_db_vs_cache(LRUCache *c) {
    const int N = 1000;

    /* No-cache path: every request hits the "DB". */
    uint64_t t0 = now_ns();
    for (int i = 0; i < N; ++i) (void)simulated_db_call();
    uint64_t t1 = now_ns();
    double no_cache_us = (double)(t1 - t0) / N / 1000.0;

    /* libcache path: first miss -> DB, subsequent -> cache. */
    t0 = now_ns();
    char k[32];
    for (int i = 0; i < N; ++i) {
        snprintf(k, sizeof(k), "dbkey:%d", i % 16); /* 16 hot keys */
        void *v = cache_get(c, k, NULL);
        if (!v) {
            (void)simulated_db_call();
            cache_put(c, k, "result", 7);
        } else {
            free(v);
        }
    }
    t1 = now_ns();
    double libcache_us = (double)(t1 - t0) / N / 1000.0;

    printf("\n--- DB vs Cache (simulated 100us DB call) ---\n");
    printf("| Operation       | No Cache  | libcache  | Redis (fill in) |\n");
    printf("| --------------- | --------- | --------- | --------------- |\n");
    printf("| GET (mostly hit)| %7.2f us | %7.2f us |          ~50 us |\n",
           no_cache_us, libcache_us);
}

int main(void) {
    printf("libcache benchmark v%s\n", cache_version());
    CacheConfig cfg = {
        .capacity       = WARMUP_KEYS * 2,
        .avg_value_size = 64,
        .ttl_seconds    = 0,
        .thread_safe    = 1,
    };
    LRUCache *c = cache_create(cfg);
    if (!c) { perror("cache_create"); return 1; }

    fill_cache(c, WARMUP_KEYS);

    double put_ns   = bench_put(c);
    double get_ns   = bench_get_hit(c);
    double mixed_ns = bench_get_mixed(c);

    printf("\n--- Single-threaded micro-benchmarks ---\n");
    printf("cache_put           : %8.0f ns/op  (%.2f Mops/s)\n",
           put_ns, 1000.0 / put_ns);
    printf("cache_get (hit)     : %8.0f ns/op  (%.2f Mops/s)\n",
           get_ns, 1000.0 / get_ns);
    printf("cache_get (50%% hit) : %8.0f ns/op\n", mixed_ns);

    bench_db_vs_cache(c);

    CacheStats s = cache_stats(c);
    printf("\nfinal stats: hits=%" PRIu64 " misses=%" PRIu64
           " evictions=%" PRIu64 " hit_rate=%.2f%%\n",
           s.hits, s.misses, s.evictions, s.hit_rate * 100.0f);

    cache_destroy(c);
    return 0;
}
