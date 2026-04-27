/* main.c - SQLite CRUD demo with libcache write-through reads.
 *
 * Build (after `make` in the project root):
 *   cc -std=c11 -O2 -I../../include main.c -L../../build -lcache -lsqlite3 -lpthread -o demo
 *
 * Demonstrates:
 *   1. Open SQLite, create products table, insert 10k rows
 *   2. Run 100k random SELECT-by-id, populating the cache on miss
 *   3. Print final CacheStats and a "no cache" baseline timing
 */
#include "cache_api.h"

#include <inttypes.h>
#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ROWS         10000
#define LOOKUPS     100000

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void check(int rc, sqlite3 *db, const char *op) {
    if (rc != SQLITE_OK && rc != SQLITE_DONE && rc != SQLITE_ROW) {
        fprintf(stderr, "sqlite %s failed: %s\n", op, sqlite3_errmsg(db));
        exit(1);
    }
}

static void seed_database(sqlite3 *db) {
    char *err = NULL;
    sqlite3_exec(db,
        "CREATE TABLE products ("
        " id INTEGER PRIMARY KEY,"
        " name TEXT NOT NULL,"
        " price REAL NOT NULL,"
        " stock INTEGER NOT NULL"
        ");", NULL, NULL, &err);

    sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
    sqlite3_stmt *st;
    check(sqlite3_prepare_v2(db,
        "INSERT INTO products(id,name,price,stock) VALUES(?,?,?,?)",
        -1, &st, NULL), db, "prepare insert");

    char name[32];
    for (int i = 1; i <= ROWS; ++i) {
        snprintf(name, sizeof(name), "product-%d", i);
        sqlite3_bind_int   (st, 1, i);
        sqlite3_bind_text  (st, 2, name, -1, SQLITE_TRANSIENT);
        sqlite3_bind_double(st, 3, (i * 13) % 1000 / 10.0);
        sqlite3_bind_int   (st, 4, (i * 7) % 200);
        check(sqlite3_step(st), db, "step insert");
        sqlite3_reset(st);
    }
    sqlite3_finalize(st);
    sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
}

static char *select_product_json(sqlite3 *db, sqlite3_stmt *st, int id) {
    sqlite3_reset(st);
    sqlite3_bind_int(st, 1, id);
    if (sqlite3_step(st) != SQLITE_ROW) return NULL;

    const unsigned char *name = sqlite3_column_text  (st, 1);
    double               price = sqlite3_column_double(st, 2);
    int                  stock = sqlite3_column_int   (st, 3);

    char *buf = (char *)malloc(160);
    if (!buf) return NULL;
    snprintf(buf, 160,
        "{\"id\":%d,\"name\":\"%s\",\"price\":%.2f,\"stock\":%d}",
        id, name ? (const char *)name : "", price, stock);
    return buf;
}

int main(void) {
    sqlite3 *db;
    if (sqlite3_open(":memory:", &db) != SQLITE_OK) {
        fprintf(stderr, "sqlite open failed\n"); return 1;
    }
    seed_database(db);

    sqlite3_stmt *select_stmt;
    check(sqlite3_prepare_v2(db,
        "SELECT id,name,price,stock FROM products WHERE id=?",
        -1, &select_stmt, NULL), db, "prepare select");

    /* ---------- baseline: no cache ---------- */
    srand(42);
    uint64_t t0 = now_ns();
    for (int i = 0; i < LOOKUPS; ++i) {
        int id = (rand() % ROWS) + 1;
        char *json = select_product_json(db, select_stmt, id);
        free(json);
    }
    uint64_t t1 = now_ns();
    double no_cache_sec = (double)(t1 - t0) / 1e9;

    /* ---------- with libcache ---------- */
    LRUCache *c = cache_create((CacheConfig){
        .capacity       = 2048,
        .avg_value_size = 160,
        .ttl_seconds    = 0,
        .thread_safe    = 0,
    });
    if (!c) { perror("cache_create"); return 1; }

    srand(42);
    char keybuf[32];
    t0 = now_ns();
    for (int i = 0; i < LOOKUPS; ++i) {
        int id = (rand() % ROWS) + 1;
        snprintf(keybuf, sizeof(keybuf), "p:%d", id);

        char *json = cache_get_json(c, keybuf);
        if (!json) {
            json = select_product_json(db, select_stmt, id);
            if (json) cache_put_json(c, keybuf, json);
        }
        free(json);
    }
    t1 = now_ns();
    double cached_sec = (double)(t1 - t0) / 1e9;

    CacheStats s = cache_stats(c);
    printf("\n=== SQLite CRUD demo (%d rows, %d lookups) ===\n", ROWS, LOOKUPS);
    printf("no cache: %.3fs   (%.0f lookups/sec)\n",
           no_cache_sec, LOOKUPS / no_cache_sec);
    printf("libcache: %.3fs   (%.0f lookups/sec)   speedup %.1fx\n",
           cached_sec, LOOKUPS / cached_sec, no_cache_sec / cached_sec);
    printf("hits=%" PRIu64 " misses=%" PRIu64
           " evictions=%" PRIu64 " hit_rate=%.1f%%\n",
           s.hits, s.misses, s.evictions, s.hit_rate * 100.0f);

    cache_destroy(c);
    sqlite3_finalize(select_stmt);
    sqlite3_close(db);
    return 0;
}
