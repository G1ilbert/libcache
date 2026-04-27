"""
libcache Python binding via ctypes.

Usage:
    from cache_py import LRUCache

    cache = LRUCache(capacity=1000, ttl_seconds=60)
    cache.put("user:1", '{"name":"alice"}')
    print(cache.get("user:1"))     # -> '{"name":"alice"}'
    print(cache.stats())           # -> {'hits': 1, ...}
    del cache                      # cache_destroy called automatically

The module auto-locates libcache.so / libcache.dylib / libcache.dll
relative to this file, then walks up the tree looking for a build
directory. Override with the LIBCACHE_PATH environment variable.
"""
from __future__ import annotations

import ctypes
import os
import sys
from ctypes import (
    POINTER,
    Structure,
    c_char_p,
    c_float,
    c_int,
    c_size_t,
    c_uint64,
    c_void_p,
)
from typing import Any, Optional


# ---------- locate the shared library ----------

def _candidate_names() -> list[str]:
    if sys.platform == "darwin":
        return ["libcache.dylib", "libcache.so"]
    if sys.platform.startswith("win"):
        return ["libcache.dll", "cache.dll"]
    return ["libcache.so"]


def _find_library() -> str:
    env = os.environ.get("LIBCACHE_PATH")
    if env and os.path.isfile(env):
        return env

    here = os.path.abspath(os.path.dirname(__file__))
    # Walk up to project root, look in common build locations.
    candidates: list[str] = []
    for up in range(0, 5):
        base = os.path.normpath(os.path.join(here, *([".."] * up)))
        for sub in ("", "build", "lib", "out"):
            for name in _candidate_names():
                candidates.append(os.path.join(base, sub, name))
    for c in candidates:
        if os.path.isfile(c):
            return c
    raise FileNotFoundError(
        "libcache shared library not found. Build the project first "
        "(`make`) or set LIBCACHE_PATH."
    )


_lib = ctypes.CDLL(_find_library())


# ---------- ctypes signatures ----------

class _CacheConfig(Structure):
    _fields_ = [
        ("capacity",       c_size_t),
        ("avg_value_size", c_size_t),
        ("ttl_seconds",    c_int),
        ("thread_safe",    c_int),
    ]


class _CacheStats(Structure):
    _fields_ = [
        ("hits",        c_uint64),
        ("misses",      c_uint64),
        ("evictions",   c_uint64),
        ("hit_rate",    c_float),
        ("memory_used", c_size_t),
        ("entries",     c_size_t),
        ("capacity",    c_size_t),
    ]


_lib.cache_create.argtypes  = [_CacheConfig]
_lib.cache_create.restype   = c_void_p

_lib.cache_destroy.argtypes = [c_void_p]
_lib.cache_destroy.restype  = None

_lib.cache_put.argtypes     = [c_void_p, c_char_p, c_void_p, c_size_t]
_lib.cache_put.restype      = c_int

_lib.cache_put_ttl.argtypes = [c_void_p, c_char_p, c_void_p, c_size_t, c_int]
_lib.cache_put_ttl.restype  = c_int

_lib.cache_get.argtypes     = [c_void_p, c_char_p, POINTER(c_size_t)]
_lib.cache_get.restype      = c_void_p

_lib.cache_delete.argtypes  = [c_void_p, c_char_p]
_lib.cache_delete.restype   = c_int

_lib.cache_exists.argtypes  = [c_void_p, c_char_p]
_lib.cache_exists.restype   = c_int

_lib.cache_flush.argtypes   = [c_void_p]
_lib.cache_flush.restype    = None

_lib.cache_stats.argtypes   = [c_void_p]
_lib.cache_stats.restype    = _CacheStats

# libc free, used to release buffers cache_get hands back.
_libc_name = "msvcrt" if sys.platform.startswith("win") else None
_libc = ctypes.CDLL(_libc_name) if _libc_name else ctypes.CDLL(None)
_libc.free.argtypes = [c_void_p]
_libc.free.restype  = None


# ---------- Python-friendly wrapper ----------

class LRUCache:
    """Thread-safe LRU cache with TTL, backed by a C memory pool.

    Args:
        capacity:        max number of entries before eviction kicks in
        avg_value_size:  hint for value-pool block size (bytes)
        ttl_seconds:     default TTL; 0 = never expire
        thread_safe:     take the rwlock on every call (default True)
    """

    def __init__(
        self,
        capacity: int = 1024,
        avg_value_size: int = 256,
        ttl_seconds: int = 0,
        thread_safe: bool = True,
    ) -> None:
        if capacity <= 0:
            raise ValueError("capacity must be positive")
        cfg = _CacheConfig(
            capacity       = capacity,
            avg_value_size = avg_value_size,
            ttl_seconds    = ttl_seconds,
            thread_safe    = 1 if thread_safe else 0,
        )
        self._handle: Optional[int] = _lib.cache_create(cfg)
        if not self._handle:
            raise MemoryError("cache_create failed")

    def put(self, key: str, value: str | bytes, ttl_seconds: int | None = None) -> bool:
        """Insert/replace. Returns True on success."""
        if self._handle is None:
            return False
        kb = key.encode("utf-8")
        if isinstance(value, str):
            vb = value.encode("utf-8")
        else:
            vb = value
        if ttl_seconds is None:
            rc = _lib.cache_put(self._handle, kb, vb, len(vb))
        else:
            rc = _lib.cache_put_ttl(self._handle, kb, vb, len(vb), ttl_seconds)
        return rc == 0

    def get(self, key: str) -> Optional[str]:
        """Look up by key. Returns the decoded UTF-8 string, or None on miss."""
        if self._handle is None:
            return None
        size = c_size_t(0)
        ptr = _lib.cache_get(self._handle, key.encode("utf-8"), ctypes.byref(size))
        if not ptr:
            return None
        try:
            buf = (ctypes.c_char * size.value).from_address(ptr)
            data = bytes(buf.raw)
        finally:
            _libc.free(ptr)
        # Strip trailing NUL if cache_put_json was used.
        if data.endswith(b"\x00"):
            data = data[:-1]
        return data.decode("utf-8", errors="replace")

    def delete(self, key: str) -> bool:
        if self._handle is None:
            return False
        return _lib.cache_delete(self._handle, key.encode("utf-8")) == 0

    def exists(self, key: str) -> bool:
        if self._handle is None:
            return False
        return _lib.cache_exists(self._handle, key.encode("utf-8")) == 1

    def flush(self) -> None:
        if self._handle is not None:
            _lib.cache_flush(self._handle)

    def stats(self) -> dict[str, Any]:
        if self._handle is None:
            return {}
        s = _lib.cache_stats(self._handle)
        return {
            "hits":        int(s.hits),
            "misses":      int(s.misses),
            "evictions":   int(s.evictions),
            "hit_rate":    float(s.hit_rate),
            "memory_used": int(s.memory_used),
            "entries":     int(s.entries),
            "capacity":    int(s.capacity),
        }

    def close(self) -> None:
        if self._handle is not None:
            _lib.cache_destroy(self._handle)
            self._handle = None

    def __del__(self) -> None:
        # __del__ may run during interpreter shutdown when _lib is gone.
        try:
            self.close()
        except Exception:
            pass

    def __enter__(self) -> "LRUCache": return self
    def __exit__(self, *exc: Any) -> None: self.close()
