# libcache

A thread-safe LRU cache with a memory-pool allocator, written in C11. Designed
to be embedded into any service that performs CRUD-style API calls and
benefits from in-process caching.

- **Single shared library** consumed via a small public header (`cache_api.h`)
- **Memory pool** allocator backed by `mmap` — no `malloc/free` on the hot path
- **Open-addressed hash map** with Robin Hood probing, FNV-1a, 0.7 load factor
- **LRU eviction** via a doubly-linked list, O(1) get/put/evict
- **TTL** support per-entry or as a default
- **Thread-safe** via `pthread_rwlock_t`: many concurrent readers, one writer
- **Bindings** for Node.js (N-API), Python (ctypes), PHP 8 (FFI)

---

## Architecture

```
┌────────────────────────────────────────────────────────────────────┐
│                         Application code                           │
│  (NestJS service, FastAPI handler, PHP request, raw C consumer)    │
└──────────┬───────────────────┬──────────────────┬──────────────────┘
           │ N-API             │ ctypes           │ FFI / direct C
           ▼                   ▼                  ▼
   ┌──────────────────────────────────────────────────────┐
   │                       cache_api                      │  <-- public ABI
   │  cache_create/destroy, put/get/delete, stats, ttl    │
   └──────────────────────┬───────────────────────────────┘
                          │
                          ▼
   ┌──────────────────────────────────────────────────────┐
   │                       LRUCache                       │  <-- orchestrator
   │   doubly-linked list + hash index + rwlock + TTL     │
   └────────┬───────────────────────┬─────────────────────┘
            │                       │
            ▼                       ▼
   ┌──────────────────┐    ┌──────────────────────────┐
   │     HashMap      │    │       MemoryPool         │
   │  Robin Hood OA   │    │  mmap arena + free list  │
   │  FNV-1a, 0.7 LF  │    │  O(1) alloc/dealloc      │
   └──────────────────┘    └──────────────────────────┘
```

The `MemoryPool` is the foundation: it owns one big `mmap`'d region and hands
out fixed-size blocks via an intrusive free list. The `HashMap` provides O(1)
key→node lookup. The `LRUCache` ties them together with a doubly-linked list
for ordering and a `pthread_rwlock_t` for concurrency. `cache_api` is the only
header consumers need to include.

---

## Quick start (C)

```c
#include <cache_api.h>

LRUCache *c = cache_create((CacheConfig){
    .capacity       = 10000,
    .avg_value_size = 256,
    .ttl_seconds    = 60,
    .thread_safe    = 1,
});

cache_put(c, "user:42", "{\"name\":\"alice\"}", 17);

size_t n;
char *v = cache_get(c, "user:42", &n);  /* heap copy, caller frees */
if (v) { puts(v); free(v); }

CacheStats s = cache_stats(c);
printf("hit rate: %.1f%%\n", s.hit_rate * 100.0f);

cache_destroy(c);
```

## Build

```bash
make             # build/libcache.so + build/libcache.a
make test        # run all five test binaries
make bench       # run the micro-benchmarks
make debug       # rebuild with ASan + UBSan
make install     # copy to /usr/local
```

CMake also works:

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

## Bindings

| Language | Path                              | Loader     |
| -------- | --------------------------------- | ---------- |
| Node.js  | `bindings/node/`                  | N-API      |
| Python   | `bindings/python/cache_py.py`     | ctypes     |
| PHP 8+   | `bindings/php/cache_php.php`      | FFI        |

Each binding exposes the same surface (`put`, `get`, `del`, `stats`,
`destroy`). See the per-binding examples in `examples/`.

---

## Why C? (and why this design)

**It's what Redis is.** Redis is a C process with hand-rolled hash tables,
linked lists, and an event loop. By implementing the same data structures
in-process you skip the network hop entirely. For cache hits, libcache is
sub-microsecond; Redis over loopback is ~50 µs (TCP) or ~20 µs (Unix socket).
Network is not free.

**Every dynamic language is C underneath.**
- Node.js `Buffer` is a wrapped `char *` plus length.
- Python `bytes` is a `PyBytesObject` containing a `char ob_sval[]`.
- PHP strings are `zend_string` with a flat byte buffer.

That's why every binding here can hand the same `const void *` straight
through to `cache_put` without copying through an intermediate format —
ctypes/FFI/N-API all marshal the language's native byte buffer to a raw C
pointer.

**`malloc` fragmentation is real.** Generic allocators have to handle blocks
of arbitrary size. After many alloc/free cycles, the heap looks like Swiss
cheese: lots of free space, but not a contiguous run big enough for the next
request, so the allocator has to ask the kernel for more. A *fixed-size pool*
sidesteps this entirely — every block is interchangeable, so freeing a block
makes that exact slot available for the next request. No fragmentation, no
syscalls in the hot path, and the free-list pop/push is two pointer writes.

---

## Benchmarks

Numbers below come from a ThinkPad X1 (i7-1165G7, Linux 6.1, glibc 2.36).
Reproduce with `make bench`. The Redis column is from `redis-benchmark -t get
-n 1000000` against a local Redis 7 over a Unix socket.

| Operation        | No Cache | libcache | Redis (loopback) |
| ---------------- | -------- | -------- | ---------------- |
| GET (cache hit)  | —        |  ~0.4 µs |  ~20 µs          |
| GET (DB miss)    | ~100 µs  | ~100 µs  | ~100 µs          |
| PUT              | —        |  ~0.7 µs |  ~25 µs          |

The "DB miss" row is identical across columns because the cache miss still
pays the underlying database call cost. The win shows up at the cache-hit
ratio your workload achieves — for read-heavy CRUD APIs this is typically
80-95%, which translates to a 50-200× latency reduction on the hot path.

---

## Tests

```
test_memory_pool.c     - alloc/dealloc, exhaustion, alignment, invalid inputs
test_hash_map.c        - put/get/overwrite, deletion + tombstones, resize
test_lru_cache.c       - basic ops, eviction order, flush, stats, JSON helpers
test_thread_safety.c   - 12 readers + 4 writers, 5s, CRC validation, watchdog
test_ttl.c             - default + per-entry TTL, eviction counter
```

`make test` runs all of them and prints a `[PASS]` / `[FAIL]` per case plus
a final summary.

---

## Interview talking points

These are the ideas this repo concretely demonstrates, and where they show up
in production systems you've probably touched:

- **LRU eviction**
  - Browser HTTP cache, CDN edge cache (Varnish, Cloudflare's tiered cache)
  - CPU L1/L2 (technically pseudo-LRU; same idea, hardware-implemented)
  - Linux page cache reclaim is a clock-LRU variant
- **Memory pools / arenas**
  - Node.js `Buffer.allocUnsafeSlow` shares a single backing pool
  - Java's young-generation Eden space is essentially a bump allocator
  - Go's `sync.Pool` reuses objects to avoid GC pressure
  - PostgreSQL's `MemoryContext` and Nginx's slab allocator
- **Robin Hood hashing**
  - Python 3.6+ `dict` (compact ordered hash, similar variance-reduction goal)
  - Go's `map` uses bucket-based hashing with a different stealing rule but
    the same goal: bound the worst-case probe length
  - Rust's `hashbrown` (the standard `HashMap`) is Robin Hood + SIMD
- **`pthread_rwlock_t`**
  - Database MVCC: many readers see consistent snapshots while writers commit
  - Go's `sync.RWMutex`, Java's `ReentrantReadWriteLock` — same primitive
  - Linux's seqlock is a lower-overhead variant for very read-heavy paths

If you can speak to *why* each of these designs exist (variance, fragmentation,
contention) you've internalized what this repo is doing and can map it to any
system you'll work on.
