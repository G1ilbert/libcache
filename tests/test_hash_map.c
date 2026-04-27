/* test_hash_map.c - put / get / delete / resize / collision handling. */
#include "hash_map.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_put_get(void) {
    HashMap *m = hmap_create(16, NULL);
    assert(m);
    int v1 = 1, v2 = 2, v3 = 3;
    assert(hmap_put(m, "alpha", &v1) == 0);
    assert(hmap_put(m, "beta",  &v2) == 0);
    assert(hmap_put(m, "gamma", &v3) == 0);

    assert(hmap_get(m, "alpha") == &v1);
    assert(hmap_get(m, "beta")  == &v2);
    assert(hmap_get(m, "gamma") == &v3);
    assert(hmap_get(m, "missing") == NULL);

    hmap_destroy(m);
    printf("[PASS] test_put_get\n");
}

static void test_overwrite(void) {
    HashMap *m = hmap_create(16, NULL);
    int v1 = 1, v2 = 2;
    assert(hmap_put(m, "k", &v1) == 0);
    assert(hmap_get(m, "k") == &v1);
    assert(hmap_put(m, "k", &v2) == 0); /* overwrite */
    assert(hmap_get(m, "k") == &v2);
    assert(m->count == 1);
    hmap_destroy(m);
    printf("[PASS] test_overwrite\n");
}

static void test_delete_and_tombstone(void) {
    HashMap *m = hmap_create(16, NULL);
    int v = 7;
    assert(hmap_put(m, "x", &v) == 0);
    assert(hmap_delete(m, "x") == 0);
    assert(hmap_get(m, "x") == NULL);
    assert(hmap_delete(m, "x") == -1); /* second delete fails */

    /* Tombstone must not break a chain: insert several keys, delete the
     * middle one, then verify the others still resolve. */
    int vals[10];
    char key[32];
    for (int i = 0; i < 10; ++i) {
        vals[i] = i;
        snprintf(key, sizeof(key), "key%d", i);
        assert(hmap_put(m, key, &vals[i]) == 0);
    }
    snprintf(key, sizeof(key), "key%d", 5);
    assert(hmap_delete(m, key) == 0);
    for (int i = 0; i < 10; ++i) {
        snprintf(key, sizeof(key), "key%d", i);
        void *v_ = hmap_get(m, key);
        if (i == 5) assert(v_ == NULL);
        else        assert(v_ == &vals[i]);
    }
    hmap_destroy(m);
    printf("[PASS] test_delete_and_tombstone\n");
}

static void test_resize(void) {
    HashMap *m = hmap_create(16, NULL);
    /* Insert enough to trigger several resizes. */
    int *values = (int *)calloc(2000, sizeof(int));
    char key[32];
    for (int i = 0; i < 2000; ++i) {
        values[i] = i * 3 + 1;
        snprintf(key, sizeof(key), "item-%d", i);
        assert(hmap_put(m, key, &values[i]) == 0);
    }
    assert(m->count == 2000);
    assert(m->capacity >= 2048);

    /* Spot-check retrievals. */
    for (int i = 0; i < 2000; i += 17) {
        snprintf(key, sizeof(key), "item-%d", i);
        int *v = (int *)hmap_get(m, key);
        assert(v && *v == i * 3 + 1);
    }
    hmap_destroy(m);
    free(values);
    printf("[PASS] test_resize\n");
}

static void test_invalid(void) {
    assert(hmap_put(NULL, "k", (void*)1) == -1);
    HashMap *m = hmap_create(16, NULL);
    assert(hmap_put(m, NULL, (void*)1) == -1);
    assert(hmap_get(m, NULL) == NULL);
    assert(hmap_delete(m, NULL) == -1);
    hmap_destroy(m);
    hmap_destroy(NULL);
    printf("[PASS] test_invalid\n");
}

int main(void) {
    test_put_get();
    test_overwrite();
    test_delete_and_tombstone();
    test_resize();
    test_invalid();
    printf("test_hash_map: all passed\n");
    return 0;
}
