<?php
/**
 * libcache PHP binding via FFI (PHP 8.0+).
 *
 * Usage:
 *   require_once 'cache_php.php';
 *   $cache = new \Libcache\CacheFFI(capacity: 1024, ttlSeconds: 60);
 *   $cache->put('user:1', '{"name":"alice"}');
 *   echo $cache->get('user:1');
 *   var_dump($cache->stats());
 *
 * The shared library path is auto-detected; override with the
 * LIBCACHE_PATH environment variable if needed.
 */
declare(strict_types=1);

namespace Libcache;

use FFI;
use FFI\CData;
use RuntimeException;

final class CacheFFI
{
    private const HEADER = <<<CDEF
    typedef struct {
        size_t capacity;
        size_t avg_value_size;
        int    ttl_seconds;
        int    thread_safe;
    } CacheConfig;

    typedef struct {
        uint64_t hits;
        uint64_t misses;
        uint64_t evictions;
        float    hit_rate;
        size_t   memory_used;
        size_t   entries;
        size_t   capacity;
    } CacheStats;

    void *cache_create(CacheConfig cfg);
    void  cache_destroy(void *c);
    int   cache_put(void *c, const char *key, const void *value, size_t size);
    int   cache_put_ttl(void *c, const char *key, const void *value, size_t size, int ttl);
    void *cache_get(void *c, const char *key, size_t *out_size);
    int   cache_delete(void *c, const char *key);
    int   cache_exists(void *c, const char *key);
    void  cache_flush(void *c);
    CacheStats cache_stats(void *c);

    void free(void *ptr);
    CDEF;

    private FFI $ffi;
    private ?CData $handle = null;

    public function __construct(
        int $capacity = 1024,
        int $avgValueSize = 256,
        int $ttlSeconds = 0,
        bool $threadSafe = true,
    ) {
        if (!extension_loaded('ffi')) {
            throw new RuntimeException('PHP FFI extension is required');
        }
        if ($capacity <= 0) {
            throw new \InvalidArgumentException('capacity must be positive');
        }

        $libPath = self::findLibrary();
        $this->ffi = FFI::cdef(self::HEADER, $libPath);

        $cfg = $this->ffi->new('CacheConfig');
        $cfg->capacity       = $capacity;
        $cfg->avg_value_size = $avgValueSize;
        $cfg->ttl_seconds    = $ttlSeconds;
        $cfg->thread_safe    = $threadSafe ? 1 : 0;

        $h = $this->ffi->cache_create($cfg);
        if (FFI::isNull($h)) {
            throw new RuntimeException('cache_create failed');
        }
        $this->handle = $h;
    }

    public function put(string $key, string $value, ?int $ttlSeconds = null): bool
    {
        if ($this->handle === null) return false;
        $len = strlen($value);
        $buf = $this->ffi->new("char[$len]", false);
        FFI::memcpy($buf, $value, $len);
        try {
            if ($ttlSeconds === null) {
                $rc = $this->ffi->cache_put($this->handle, $key, $buf, $len);
            } else {
                $rc = $this->ffi->cache_put_ttl(
                    $this->handle, $key, $buf, $len, $ttlSeconds
                );
            }
        } finally {
            FFI::free($buf);
        }
        return $rc === 0;
    }

    public function get(string $key): ?string
    {
        if ($this->handle === null) return null;
        $sz  = $this->ffi->new('size_t');
        $ptr = $this->ffi->cache_get($this->handle, $key, FFI::addr($sz));
        if (FFI::isNull($ptr)) return null;
        try {
            $n = (int)$sz->cdata;
            if ($n <= 0) return '';
            $bytes = FFI::string($ptr, $n);
        } finally {
            $this->ffi->free($ptr);
        }
        // cache_put_json stores the trailing NUL; trim it for callers.
        if ($bytes !== '' && $bytes[strlen($bytes) - 1] === "\0") {
            $bytes = substr($bytes, 0, -1);
        }
        return $bytes;
    }

    public function delete(string $key): bool
    {
        if ($this->handle === null) return false;
        return $this->ffi->cache_delete($this->handle, $key) === 0;
    }

    public function exists(string $key): bool
    {
        if ($this->handle === null) return false;
        return $this->ffi->cache_exists($this->handle, $key) === 1;
    }

    public function flush(): void
    {
        if ($this->handle !== null) {
            $this->ffi->cache_flush($this->handle);
        }
    }

    /** @return array<string, int|float> */
    public function stats(): array
    {
        if ($this->handle === null) return [];
        $s = $this->ffi->cache_stats($this->handle);
        return [
            'hits'        => (int)$s->hits,
            'misses'      => (int)$s->misses,
            'evictions'   => (int)$s->evictions,
            'hit_rate'    => (float)$s->hit_rate,
            'memory_used' => (int)$s->memory_used,
            'entries'     => (int)$s->entries,
            'capacity'    => (int)$s->capacity,
        ];
    }

    public function close(): void
    {
        if ($this->handle !== null) {
            $this->ffi->cache_destroy($this->handle);
            $this->handle = null;
        }
    }

    public function __destruct()
    {
        $this->close();
    }

    private static function findLibrary(): string
    {
        $env = getenv('LIBCACHE_PATH');
        if (is_string($env) && $env !== '' && is_file($env)) {
            return $env;
        }
        $names = match (PHP_OS_FAMILY) {
            'Windows' => ['libcache.dll', 'cache.dll'],
            'Darwin'  => ['libcache.dylib', 'libcache.so'],
            default   => ['libcache.so'],
        };
        $here = __DIR__;
        for ($up = 0; $up < 5; $up++) {
            $base = realpath($here . str_repeat('/..', $up)) ?: $here;
            foreach (['', 'build', 'lib', 'out'] as $sub) {
                foreach ($names as $name) {
                    $p = rtrim($base . '/' . $sub, '/') . '/' . $name;
                    if (is_file($p)) return $p;
                }
            }
        }
        throw new RuntimeException(
            'libcache shared library not found. Build the project first '
            . '(`make`) or set LIBCACHE_PATH.'
        );
    }
}
