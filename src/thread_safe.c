/* thread_safe.c - error-checking pthread rwlock wrappers.
 *
 * pthread functions return errno-style codes. Our wrappers abort on
 * unrecoverable errors (EINVAL = caller bug, EDEADLK = caller bug),
 * and optionally log slow lock acquisitions when DEBUG_LOCK is defined.
 */
#include "thread_safe.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void die(const char *site, const char *op, int err) {
    fprintf(stderr, "[libcache] FATAL %s/%s: %s\n",
            site ? site : "?", op, strerror(err));
    abort();
}

#ifdef DEBUG_LOCK
static long ms_diff(const struct timespec *a, const struct timespec *b) {
    long sec_ms  = (long)(b->tv_sec - a->tv_sec) * 1000L;
    long nsec_ms = (b->tv_nsec - a->tv_nsec) / 1000000L;
    return sec_ms + nsec_ms;
}
#endif

int ts_rwlock_init(pthread_rwlock_t *lock) {
    if (!lock) return EINVAL;
    return pthread_rwlock_init(lock, NULL);
}

int ts_rwlock_destroy(pthread_rwlock_t *lock) {
    if (!lock) return EINVAL;
    return pthread_rwlock_destroy(lock);
}

void ts_rdlock(pthread_rwlock_t *lock, const char *site) {
#ifdef DEBUG_LOCK
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
#endif
    int r = pthread_rwlock_rdlock(lock);
    if (r != 0) die(site, "rdlock", r);
#ifdef DEBUG_LOCK
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long held = ms_diff(&t0, &t1);
    if (held >= 1) {
        fprintf(stderr, "[libcache] rdlock %s waited %ld ms\n",
                site ? site : "?", held);
    }
#else
    (void)site;
#endif
}

void ts_wrlock(pthread_rwlock_t *lock, const char *site) {
#ifdef DEBUG_LOCK
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
#endif
    int r = pthread_rwlock_wrlock(lock);
    if (r != 0) die(site, "wrlock", r);
#ifdef DEBUG_LOCK
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long held = ms_diff(&t0, &t1);
    if (held >= 1) {
        fprintf(stderr, "[libcache] wrlock %s waited %ld ms\n",
                site ? site : "?", held);
    }
#else
    (void)site;
#endif
}

void ts_rwunlock(pthread_rwlock_t *lock, const char *site) {
    int r = pthread_rwlock_unlock(lock);
    if (r != 0) die(site, "unlock", r);
}

static int try_timed(int (*fn)(pthread_rwlock_t *, const struct timespec *),
                     pthread_rwlock_t *lock, int timeout_seconds) {
    struct timespec ts;
#if defined(CLOCK_REALTIME)
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return errno;
#else
    ts.tv_sec  = time(NULL);
    ts.tv_nsec = 0;
#endif
    ts.tv_sec += (timeout_seconds > 0 ? timeout_seconds : 1);
    return fn(lock, &ts);
}

int ts_try_wrlock_timeout(pthread_rwlock_t *lock, int timeout_seconds) {
    if (!lock) return EINVAL;
    return try_timed(pthread_rwlock_timedwrlock, lock, timeout_seconds);
}

int ts_try_rdlock_timeout(pthread_rwlock_t *lock, int timeout_seconds) {
    if (!lock) return EINVAL;
    return try_timed(pthread_rwlock_timedrdlock, lock, timeout_seconds);
}
