/* test_memory_pool.c - exercises pool_create / alloc / dealloc / destroy. */
#include "memory_pool.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define BLK   64
#define COUNT 128

static void test_alloc_dealloc_basic(void) {
    MemoryPool *p = pool_create(BLK, COUNT);
    assert(p);

    void *blocks[COUNT];
    for (int i = 0; i < COUNT; ++i) {
        blocks[i] = pool_alloc(p);
        assert(blocks[i]);
        memset(blocks[i], (unsigned char)i, BLK);
    }
    /* Pool should be exhausted now. */
    assert(pool_alloc(p) == NULL);

    size_t used = 0, total = 0;
    pool_stats(p, &used, &total);
    assert(used == COUNT && total == COUNT);

    /* Free everything back. */
    for (int i = 0; i < COUNT; ++i) pool_dealloc(p, blocks[i]);
    pool_stats(p, &used, NULL);
    assert(used == 0);

    /* Realloc-then-free cycle to ensure free list is healthy. */
    void *b = pool_alloc(p);
    assert(b);
    pool_dealloc(p, b);

    pool_destroy(p);
    printf("[PASS] test_alloc_dealloc_basic\n");
}

static void test_alloc_returns_distinct_blocks(void) {
    MemoryPool *p = pool_create(BLK, 4);
    assert(p);
    void *a = pool_alloc(p);
    void *b = pool_alloc(p);
    void *c = pool_alloc(p);
    void *d = pool_alloc(p);
    assert(a && b && c && d);
    assert(a != b && b != c && c != d && a != c && a != d && b != d);
    pool_destroy(p);
    printf("[PASS] test_alloc_returns_distinct_blocks\n");
}

static void test_invalid_inputs(void) {
    assert(pool_create(0, 10) == NULL);
    assert(pool_create(64, 0) == NULL);
    assert(pool_alloc(NULL) == NULL);
    pool_dealloc(NULL, (void*)0x1); /* must not crash */
    pool_destroy(NULL);             /* must not crash */
    printf("[PASS] test_invalid_inputs\n");
}

static void test_block_size_rounding(void) {
    /* Asking for a 1-byte block should still work; pool rounds up to
     * at least sizeof(Block) so the free list pointer fits. */
    MemoryPool *p = pool_create(1, 8);
    assert(p);
    void *blocks[8];
    for (int i = 0; i < 8; ++i) {
        blocks[i] = pool_alloc(p);
        assert(blocks[i]);
    }
    for (int i = 0; i < 8; ++i) pool_dealloc(p, blocks[i]);
    pool_destroy(p);
    printf("[PASS] test_block_size_rounding\n");
}

int main(void) {
    test_alloc_dealloc_basic();
    test_alloc_returns_distinct_blocks();
    test_invalid_inputs();
    test_block_size_rounding();
    printf("test_memory_pool: all passed\n");
    return 0;
}
