/* test_thread_safety.c - 12 readers + 4 writers hammer the cache for 5s.
 *
 * Each value is a 32-byte payload whose first 4 bytes are a CRC32-style
 * checksum of the rest. Readers verify the checksum on every hit; any
 * corruption fails the test. The deadlock guard uses pthread_rwlock_
 * timedwrlock with a 1s timeout from a watchdog thread that takes the
 * lock for itself periodically.
 */
#include "cache_api.h"
#include "thread_safe.h"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define READERS       12
#define WRITERS       4
#define DURATION_SEC  5
#define KEYSPACE      512
#define VALUE_BYTES   32

static LRUCache         *g_cache;
static atomic_int        g_stop;
static atomic_uint_fast64_t g_reads, g_writes, g_hits, g_misses, g_corrupt;

static uint32_t crc32_simple(const uint8_t *p, size_t n) {
    /* Tiny CRC-ish; sufficient for corruption detection in tests. */
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int j = 0; j < 8; ++j)
            c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}

static void make_value(uint8_t *buf, int seed) {
    for (size_t i = 4; i < VALUE_BYTES; ++i) buf[i] = (uint8_t)(seed + i);
    uint32_t crc = crc32_simple(buf + 4, VALUE_BYTES - 4);
    memcpy(buf, &crc, 4);
}

static int verify_value(const uint8_t *buf) {
    uint32_t expected, actual;
    memcpy(&expected, buf, 4);
    actual = crc32_simple(buf + 4, VALUE_BYTES - 4);
    return expected == actual;
}

static void key_for(int id, char *out, size_t n) {
    snprintf(out, n, "key:%d", id);
}

static void *reader_thread(void *arg) {
    unsigned int seed = (unsigned int)(uintptr_t)arg;
    char k[32];
    while (!atomic_load_explicit(&g_stop, memory_order_relaxed)) {
        int id = rand_r(&seed) % KEYSPACE;
        key_for(id, k, sizeof(k));
        size_t n = 0;
        uint8_t *v = (uint8_t *)cache_get(g_cache, k, &n);
        atomic_fetch_add_explicit(&g_reads, 1, memory_order_relaxed);
        if (v) {
            atomic_fetch_add_explicit(&g_hits, 1, memory_order_relaxed);
            if (n != VALUE_BYTES || !verify_value(v)) {
                atomic_fetch_add_explicit(&g_corrupt, 1,
                                          memory_order_relaxed);
            }
            free(v);
        } else {
            atomic_fetch_add_explicit(&g_misses, 1, memory_order_relaxed);
        }
    }
    return NULL;
}

static void *writer_thread(void *arg) {
    unsigned int seed = (unsigned int)(uintptr_t)arg;
    char k[32];
    uint8_t v[VALUE_BYTES];
    while (!atomic_load_explicit(&g_stop, memory_order_relaxed)) {
        int id = rand_r(&seed) % KEYSPACE;
        key_for(id, k, sizeof(k));
        make_value(v, id);
        if (cache_put(g_cache, k, v, sizeof(v)) == 0) {
            atomic_fetch_add_explicit(&g_writes, 1, memory_order_relaxed);
        }
    }
    return NULL;
}

/* Watchdog: every 500ms try to grab the wrlock with a 1-second timeout.
 * If we time out, that's a deadlock signal. */
static void *watchdog_thread(void *arg) {
    (void)arg;
    while (!atomic_load_explicit(&g_stop, memory_order_relaxed)) {
        usleep(500 * 1000);
        int r = ts_try_wrlock_timeout(&g_cache->rwlock, 1);
        if (r == 0) {
            ts_rwunlock(&g_cache->rwlock, "watchdog");
        } else {
            fprintf(stderr,
                    "[FAIL] test_thread_safety: watchdog timeout (errno=%d)\n",
                    r);
            exit(1);
        }
    }
    return NULL;
}

int main(void) {
    CacheConfig cfg = {
        .capacity       = KEYSPACE / 2, /* force evictions */
        .avg_value_size = VALUE_BYTES,
        .ttl_seconds    = 0,
        .thread_safe    = 1,
    };
    g_cache = cache_create(cfg);
    assert(g_cache);

    atomic_store(&g_stop, 0);
    atomic_store(&g_reads, 0);
    atomic_store(&g_writes, 0);
    atomic_store(&g_hits, 0);
    atomic_store(&g_misses, 0);
    atomic_store(&g_corrupt, 0);

    pthread_t readers[READERS], writers[WRITERS], watch;
    for (int i = 0; i < READERS; ++i)
        pthread_create(&readers[i], NULL, reader_thread,
                       (void *)(uintptr_t)(0xA000u + i));
    for (int i = 0; i < WRITERS; ++i)
        pthread_create(&writers[i], NULL, writer_thread,
                       (void *)(uintptr_t)(0xB000u + i));
    pthread_create(&watch, NULL, watchdog_thread, NULL);

    sleep(DURATION_SEC);
    atomic_store(&g_stop, 1);

    for (int i = 0; i < READERS; ++i) pthread_join(readers[i], NULL);
    for (int i = 0; i < WRITERS; ++i) pthread_join(writers[i], NULL);
    pthread_join(watch, NULL);

    uint64_t reads   = atomic_load(&g_reads);
    uint64_t writes  = atomic_load(&g_writes);
    uint64_t hits    = atomic_load(&g_hits);
    uint64_t misses  = atomic_load(&g_misses);
    uint64_t corrupt = atomic_load(&g_corrupt);

    printf("reads=%llu writes=%llu hits=%llu misses=%llu corrupt=%llu\n",
           (unsigned long long)reads,  (unsigned long long)writes,
           (unsigned long long)hits,   (unsigned long long)misses,
           (unsigned long long)corrupt);
    printf("ops/sec = %.0f\n",
           (double)(reads + writes) / (double)DURATION_SEC);

    if (corrupt != 0) {
        printf("[FAIL] test_thread_safety: %llu corrupt reads\n",
               (unsigned long long)corrupt);
        cache_destroy(g_cache);
        return 1;
    }

    cache_destroy(g_cache);
    printf("[PASS] test_thread_safety\n");
    return 0;
}
