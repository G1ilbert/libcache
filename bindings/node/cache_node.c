/* cache_node.c - N-API binding for libcache.
 *
 * Exports (synchronous):
 *   createCache(capacity: number, ttlSeconds: number) -> external handle
 *   put(handle, key: string, value: string)           -> boolean
 *   get(handle, key: string)                          -> string | null
 *   del(handle, key: string)                          -> boolean
 *   stats(handle)                                     -> {hits, misses, hitRate, evictions}
 *   destroy(handle)                                   -> undefined
 *
 * The handle is a napi_external wrapping LRUCache*; its finalizer calls
 * cache_destroy so the cache is released when the JS handle is GC'd.
 */
#define NAPI_VERSION 6
#include <node_api.h>

#include "cache_api.h"

#include <stdlib.h>
#include <string.h>

#define NAPI_CHECK(env, status)                                       \
    do {                                                              \
        if ((status) != napi_ok) {                                    \
            const napi_extended_error_info *e;                        \
            napi_get_last_error_info((env), &e);                      \
            napi_throw_error((env), NULL,                             \
                e->error_message ? e->error_message : "napi error");  \
            return NULL;                                              \
        }                                                             \
    } while (0)

/* The external wraps a pointer-to-pointer so destroy() and the GC
 * finalizer can each null out the slot without double-freeing. */
typedef struct { LRUCache *cache; } HandleSlot;

static void cache_finalize(napi_env env, void *data, void *hint) {
    (void)env; (void)hint;
    HandleSlot *h = (HandleSlot *)data;
    if (h) {
        if (h->cache) cache_destroy(h->cache);
        free(h);
    }
}

static HandleSlot *unwrap_slot(napi_env env, napi_value v) {
    void *p = NULL;
    if (napi_get_value_external(env, v, &p) != napi_ok || !p) {
        napi_throw_type_error(env, NULL, "expected cache handle");
        return NULL;
    }
    return (HandleSlot *)p;
}

static LRUCache *unwrap_cache(napi_env env, napi_value v) {
    HandleSlot *h = unwrap_slot(env, v);
    if (!h || !h->cache) {
        napi_throw_error(env, NULL, "cache handle has been destroyed");
        return NULL;
    }
    return h->cache;
}

static char *get_string_utf8(napi_env env, napi_value v) {
    size_t len = 0;
    if (napi_get_value_string_utf8(env, v, NULL, 0, &len) != napi_ok) {
        napi_throw_type_error(env, NULL, "expected string");
        return NULL;
    }
    char *buf = (char *)malloc(len + 1);
    if (!buf) {
        napi_throw_error(env, NULL, "out of memory");
        return NULL;
    }
    napi_get_value_string_utf8(env, v, buf, len + 1, &len);
    return buf;
}

/* ---------- exported functions ---------- */

static napi_value js_createCache(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    NAPI_CHECK(env, napi_get_cb_info(env, info, &argc, argv, NULL, NULL));
    if (argc < 2) {
        napi_throw_type_error(env, NULL, "createCache(capacity, ttlSeconds)");
        return NULL;
    }
    int64_t capacity = 0, ttl = 0;
    NAPI_CHECK(env, napi_get_value_int64(env, argv[0], &capacity));
    NAPI_CHECK(env, napi_get_value_int64(env, argv[1], &ttl));

    CacheConfig cfg = {
        .capacity       = (size_t)(capacity > 0 ? capacity : 1),
        .avg_value_size = 256,
        .ttl_seconds    = (int)ttl,
        .thread_safe    = 1,
    };
    LRUCache *c = cache_create(cfg);
    if (!c) {
        napi_throw_error(env, NULL, "cache_create failed");
        return NULL;
    }
    HandleSlot *h = (HandleSlot *)malloc(sizeof(*h));
    if (!h) { cache_destroy(c); napi_throw_error(env, NULL, "oom"); return NULL; }
    h->cache = c;
    napi_value ext;
    NAPI_CHECK(env, napi_create_external(env, h, cache_finalize, NULL, &ext));
    return ext;
}

static napi_value js_put(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value argv[3];
    NAPI_CHECK(env, napi_get_cb_info(env, info, &argc, argv, NULL, NULL));
    if (argc < 3) {
        napi_throw_type_error(env, NULL, "put(handle, key, value)");
        return NULL;
    }
    LRUCache *c = unwrap_cache(env, argv[0]);
    if (!c) return NULL;

    char *key = get_string_utf8(env, argv[1]);
    if (!key) return NULL;
    char *val = get_string_utf8(env, argv[2]);
    if (!val) { free(key); return NULL; }

    int rc = cache_put(c, key, val, strlen(val) + 1);
    free(key);
    free(val);

    napi_value result;
    napi_get_boolean(env, rc == 0, &result);
    return result;
}

static napi_value js_get(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    NAPI_CHECK(env, napi_get_cb_info(env, info, &argc, argv, NULL, NULL));
    if (argc < 2) {
        napi_throw_type_error(env, NULL, "get(handle, key)");
        return NULL;
    }
    LRUCache *c = unwrap_cache(env, argv[0]);
    if (!c) return NULL;
    char *key = get_string_utf8(env, argv[1]);
    if (!key) return NULL;

    char *val = cache_get_json(c, key);
    free(key);
    if (!val) {
        napi_value n;
        napi_get_null(env, &n);
        return n;
    }
    napi_value s;
    NAPI_CHECK(env, napi_create_string_utf8(env, val, NAPI_AUTO_LENGTH, &s));
    free(val);
    return s;
}

static napi_value js_del(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value argv[2];
    NAPI_CHECK(env, napi_get_cb_info(env, info, &argc, argv, NULL, NULL));
    if (argc < 2) {
        napi_throw_type_error(env, NULL, "del(handle, key)");
        return NULL;
    }
    LRUCache *c = unwrap_cache(env, argv[0]);
    if (!c) return NULL;
    char *key = get_string_utf8(env, argv[1]);
    if (!key) return NULL;

    int rc = cache_delete(c, key);
    free(key);
    napi_value result;
    napi_get_boolean(env, rc == 0, &result);
    return result;
}

static napi_value js_stats(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    NAPI_CHECK(env, napi_get_cb_info(env, info, &argc, argv, NULL, NULL));
    if (argc < 1) {
        napi_throw_type_error(env, NULL, "stats(handle)");
        return NULL;
    }
    LRUCache *c = unwrap_cache(env, argv[0]);
    if (!c) return NULL;

    CacheStats s = cache_stats(c);
    napi_value obj, v;
    napi_create_object(env, &obj);

    napi_create_int64(env, (int64_t)s.hits, &v);
    napi_set_named_property(env, obj, "hits", v);
    napi_create_int64(env, (int64_t)s.misses, &v);
    napi_set_named_property(env, obj, "misses", v);
    napi_create_int64(env, (int64_t)s.evictions, &v);
    napi_set_named_property(env, obj, "evictions", v);
    napi_create_double(env, (double)s.hit_rate, &v);
    napi_set_named_property(env, obj, "hitRate", v);
    napi_create_int64(env, (int64_t)s.entries, &v);
    napi_set_named_property(env, obj, "entries", v);
    napi_create_int64(env, (int64_t)s.capacity, &v);
    napi_set_named_property(env, obj, "capacity", v);
    return obj;
}

static napi_value js_destroy(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    NAPI_CHECK(env, napi_get_cb_info(env, info, &argc, argv, NULL, NULL));
    if (argc >= 1) {
        HandleSlot *h = unwrap_slot(env, argv[0]);
        if (h && h->cache) {
            cache_destroy(h->cache);
            h->cache = NULL; /* finalizer becomes a no-op */
        }
    }
    napi_value undef;
    napi_get_undefined(env, &undef);
    return undef;
}

/* ---------- module init ---------- */

#define EXPORT_FN(name, fn)                                              \
    do {                                                                 \
        napi_value f;                                                    \
        napi_create_function(env, NULL, 0, fn, NULL, &f);                \
        napi_set_named_property(env, exports, name, f);                  \
    } while (0)

NAPI_MODULE_INIT(/* env, exports */) {
    EXPORT_FN("createCache", js_createCache);
    EXPORT_FN("put",         js_put);
    EXPORT_FN("get",         js_get);
    EXPORT_FN("del",         js_del);
    EXPORT_FN("stats",       js_stats);
    EXPORT_FN("destroy",     js_destroy);
    return exports;
}
