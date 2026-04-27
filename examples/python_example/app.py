"""
FastAPI / Flask-friendly example using the libcache Python binding.

Run with FastAPI:
    pip install fastapi uvicorn
    LIBCACHE_PATH=../../build/libcache.so uvicorn app:app --reload

Or use the cache directly without a framework:
    python app.py
"""
from __future__ import annotations

import json
import os
import sys
import time
from typing import Any

# Make the binding importable when run from this directory.
sys.path.insert(
    0, os.path.normpath(os.path.join(os.path.dirname(__file__), "..", "..", "bindings", "python")),
)
from cache_py import LRUCache  # noqa: E402

cache = LRUCache(capacity=10_000, ttl_seconds=60, thread_safe=True)


def expensive_user_lookup(user_id: int) -> dict[str, Any]:
    """Pretend this hits a real DB."""
    time.sleep(0.05)  # 50ms simulated query
    return {"id": user_id, "name": f"user-{user_id}", "score": user_id * 7}


def get_user(user_id: int) -> dict[str, Any]:
    key = f"user:{user_id}"
    cached = cache.get(key)
    if cached is not None:
        return json.loads(cached)
    user = expensive_user_lookup(user_id)
    cache.put(key, json.dumps(user))
    return user


# ---------- FastAPI integration (optional) ----------
try:
    from fastapi import FastAPI
    app = FastAPI()

    @app.get("/users/{user_id}")
    def read_user(user_id: int) -> dict[str, Any]:
        return get_user(user_id)

    @app.get("/cache/stats")
    def stats() -> dict[str, Any]:
        return cache.stats()
except ImportError:
    app = None  # FastAPI is optional


# ---------- CLI demo ----------
def main() -> None:
    t0 = time.time()
    for i in range(1000):
        get_user(i % 50)  # 50 distinct keys, 1000 lookups -> high hit rate
    elapsed = time.time() - t0

    s = cache.stats()
    print(f"1000 lookups in {elapsed:.3f}s")
    print(f"hits={s['hits']} misses={s['misses']} "
          f"hit_rate={s['hit_rate'] * 100:.1f}%")


if __name__ == "__main__":
    main()
