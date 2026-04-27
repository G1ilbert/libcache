/* thread_safe.h - error-checking wrappers around pthread rwlock/mutex.
 *
 * Compile with -DDEBUG_LOCK to enable contention logging.
 */
#ifndef LIBCACHE_THREAD_SAFE_H
#define LIBCACHE_THREAD_SAFE_H
#include <pthread.h>

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize / destroy. Both return 0 on success, errno-style code otherwise. */
int ts_rwlock_init(pthread_rwlock_t *lock);
int ts_rwlock_destroy(pthread_rwlock_t *lock);

/* Standard lock/unlock. Aborts on hard failures (EINVAL, EDEADLK).
 * In DEBUG_LOCK mode, logs to stderr if a lock blocks for > 1 ms. */
void ts_rdlock(pthread_rwlock_t *lock, const char *site);
void ts_wrlock(pthread_rwlock_t *lock, const char *site);
void ts_rwunlock(pthread_rwlock_t *lock, const char *site);

/* Try-lock with absolute timeout (seconds from now). Returns 0 on success,
 * ETIMEDOUT on timeout, other errno on failure. Useful for deadlock probes. */
int  ts_try_wrlock_timeout(pthread_rwlock_t *lock, int timeout_seconds);
int  ts_try_rdlock_timeout(pthread_rwlock_t *lock, int timeout_seconds);

/* Convenience macros: pass __func__ as the lock site for log messages. */
#define TS_RDLOCK(L)   ts_rdlock((L),   __func__)
#define TS_WRLOCK(L)   ts_wrlock((L),   __func__)
#define TS_UNLOCK(L)   ts_rwunlock((L), __func__)

#ifdef __cplusplus
}
#endif

#endif /* LIBCACHE_THREAD_SAFE_H */
