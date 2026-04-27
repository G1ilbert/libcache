{
  "targets": [
    {
      "target_name": "libcache_node",
      "sources": [
        "cache_node.c",
        "../../src/memory_pool.c",
        "../../src/hash_map.c",
        "../../src/lru_cache.c",
        "../../src/cache_api.c",
        "../../src/thread_safe.c"
      ],
      "include_dirs": [
        "../../include"
      ],
      "cflags": [
        "-std=c11", "-O2", "-Wall", "-Wextra", "-Wpedantic",
        "-fvisibility=hidden", "-pthread"
      ],
      "libraries": ["-lpthread"],
      "defines": [ "NAPI_VERSION=6" ]
    }
  ]
}
