/* hash_map.c - Open-addressing hash map with Robin Hood probing.
 *
 * Robin Hood hashing reduces probe-length variance: when probing, if the
 * existing entry's distance-from-its-ideal-bucket is less than ours, we
 * swap and continue inserting the displaced entry. This keeps lookups
 * fast even at high load factors.
 *
 * Tombstones preserve probe chains across deletes; we count them
 * separately and grow if (count + tombstones) / capacity exceeds 0.7.
 */
#include "hash_map.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define HM_LOAD_NUM      7
#define HM_LOAD_DEN      10  /* threshold = 70% */
#define HM_MIN_CAPACITY  16u

/* FNV-1a 32-bit. Stable across architectures. */
uint32_t hmap_hash(const char *key) {
    uint32_t h = 2166136261u; /* FNV offset basis */
    for (const unsigned char *p = (const unsigned char *)key; *p; ++p) {
        h ^= (uint32_t)*p;
        h *= 16777619u;       /* FNV prime */
    }
    /* Reserve hash == 0 for sentinel use; nudge zero hashes to 1. */
    return h ? h : 1u;
}

static size_t round_up_pow2(size_t v) {
    if (v < HM_MIN_CAPACITY) return HM_MIN_CAPACITY;
    size_t r = 1;
    while (r < v) r <<= 1;
    return r;
}

static size_t probe_distance(uint32_t hash, size_t pos, size_t mask) {
    size_t ideal = (size_t)hash & mask;
    return (pos + (mask + 1) - ideal) & mask;
}

HashMap *hmap_create(size_t initial_cap, MemoryPool *pool) {
    HashMap *m = (HashMap *)calloc(1, sizeof(*m));
    if (!m) { errno = ENOMEM; return NULL; }

    m->capacity   = round_up_pow2(initial_cap);
    m->buckets    = (HMEntry *)calloc(m->capacity, sizeof(HMEntry));
    if (!m->buckets) {
        free(m);
        errno = ENOMEM;
        return NULL;
    }
    m->count      = 0;
    m->tombstones = 0;
    m->pool       = pool;
    return m;
}

/* rh_place: insert `*incoming` into `buckets`. Takes ownership of
 * incoming->key on success and sets incoming->key = NULL to signal
 * that consumption.
 *
 * Returns:
 *   0 = overwrote an existing entry; incoming->key consumed, old key freed
 *   1 = filled an HM_EMPTY slot;     incoming->key consumed (count++)
 *   2 = filled an HM_TOMBSTONE slot; incoming->key consumed (count++, tombstones--)
 *  -1 = no placement possible. *incoming may now hold a *different* key
 *       (the last entry displaced by a Robin Hood swap). The caller MUST
 *       free incoming->key to avoid leaking it. The original key may
 *       already be living in some slot in the bucket array — that's
 *       intentional (Robin Hood is irreversible), the displaced entry
 *       is the one we couldn't seat.
 *
 * Critical correctness rule: if we passed a tombstone *before* doing any
 * swap, we MUST place at that tombstone (not at a later empty slot).
 * Doing otherwise drifts the tombstone counter — the caller decrements
 * `tombstones` on return code 2, so the counter stays in sync only when
 * we actually overwrite a tombstone slot. The previous implementation
 * placed at empty and decremented tombstones anyway, slowly underflowing
 * the counter, delaying resize, and ultimately filling the table to 100%
 * occupancy where rh_place could not find a home for `incoming`.
 */
static int rh_place(HMEntry *buckets, size_t capacity, HMEntry *incoming) {
    size_t mask     = capacity - 1;
    size_t pos      = (size_t)incoming->hash & mask;
    size_t dist     = 0;
    size_t tomb_pos = SIZE_MAX;  /* first tombstone seen, before any swap */
    int    swapped  = 0;

    for (size_t probes = 0; probes < capacity; ++probes) {
        HMEntry *slot = &buckets[pos];

        if (slot->occupied == HM_EMPTY) {
            /* If we passed a tombstone before any swap, place there: it
             * gives the entry a smaller probe distance AND keeps the
             * tombstone counter honest. */
            if (!swapped && tomb_pos != SIZE_MAX) {
                buckets[tomb_pos] = *incoming;
                incoming->key = NULL;
                return 2;
            }
            *slot = *incoming;
            incoming->key = NULL;
            return 1;
        }

        if (slot->occupied == HM_OCCUPIED) {
            /* Same key -> overwrite in place. */
            if (slot->hash == incoming->hash &&
                slot->key && incoming->key &&
                strcmp(slot->key, incoming->key) == 0) {
                free(slot->key);
                slot->key       = incoming->key;
                slot->value_ptr = incoming->value_ptr;
                slot->hash      = incoming->hash;
                incoming->key   = NULL;
                return 0;
            }

            /* Robin Hood swap: steal a "richer" slot. */
            size_t slot_dist = probe_distance(slot->hash, pos, mask);
            if (slot_dist < dist) {
                HMEntry tmp = *slot;
                *slot = *incoming;
                *incoming = tmp;
                dist = slot_dist;
                /* Once swapped, our `incoming` is a different key whose
                 * probe chain may diverge from any tombstone we saw. We
                 * must NOT reuse those tombstones for the displaced
                 * entry — its probe distance from those positions could
                 * violate the Robin Hood invariant. */
                swapped = 1;
                tomb_pos = SIZE_MAX;
            }
        } else {
            /* HM_TOMBSTONE: remember the first one (only useful pre-swap). */
            if (!swapped && tomb_pos == SIZE_MAX) tomb_pos = pos;
        }

        pos = (pos + 1) & mask;
        dist++;
    }

    /* Loop exhausted: all `capacity` slots visited, no empty found.
     * Last-ditch: if we remembered a pre-swap tombstone, use it. */
    if (!swapped && tomb_pos != SIZE_MAX) {
        buckets[tomb_pos] = *incoming;
        incoming->key = NULL;
        return 2;
    }
    return -1;
}

static int hmap_resize(HashMap *m, size_t new_cap) {
    HMEntry *new_buckets = (HMEntry *)calloc(new_cap, sizeof(HMEntry));
    if (!new_buckets) { errno = ENOMEM; return -1; }

    for (size_t i = 0; i < m->capacity; ++i) {
        HMEntry *e = &m->buckets[i];
        if (e->occupied == HM_OCCUPIED) {
            HMEntry copy = { e->key, e->value_ptr, e->hash, HM_OCCUPIED };
            int rc = rh_place(new_buckets, new_cap, &copy);
            if (rc < 0) {
                /* Cannot happen: new table is at least 2x old size, and
                 * holds only `count` live entries. Defensive cleanup. */
                free(copy.key);
            }
            /* On success, ownership of e->key transferred into new_buckets. */
        }
    }

    free(m->buckets);
    m->buckets    = new_buckets;
    m->capacity   = new_cap;
    m->tombstones = 0;
    return 0;
}

int hmap_put(HashMap *m, const char *key, void *val) {
    if (!m || !key) { errno = EINVAL; return -1; }

    /* Resize when (occupied + tombstones) / capacity >= 0.7. */
    if ((m->count + m->tombstones) * HM_LOAD_DEN
        >= m->capacity * HM_LOAD_NUM) {
        if (hmap_resize(m, m->capacity * 2) != 0) return -1;
    }

    char *kdup = strdup(key);
    if (!kdup) { errno = ENOMEM; return -1; }

    HMEntry incoming = { kdup, val, hmap_hash(key), HM_OCCUPIED };
    int r = rh_place(m->buckets, m->capacity, &incoming);
    if (r < 0) {
        /* rh_place couldn't seat us. After Robin Hood swaps, `incoming`
         * may now hold a *different* key than the original kdup -- the
         * one displaced from the chain we couldn't seat. Free THAT key
         * (whatever rh_place handed back), not kdup. */
        free(incoming.key);
        errno = ENOMEM;
        return -1;
    }
    /* incoming.key was consumed and set to NULL by rh_place. */
    if (r == 0) return 0;                    /* overwrite, count unchanged */
    m->count++;
    if (r == 2 && m->tombstones > 0) m->tombstones--;
    return 0;
}

void *hmap_get(HashMap *m, const char *key) {
    if (!m || !key) { errno = EINVAL; return NULL; }

    uint32_t hash = hmap_hash(key);
    size_t   mask = m->capacity - 1;
    size_t   pos  = (size_t)hash & mask;
    size_t   dist = 0;

    for (size_t probes = 0; probes < m->capacity; ++probes) {
        HMEntry *slot = &m->buckets[pos];

        if (slot->occupied == HM_EMPTY) {
            errno = ENOENT;
            return NULL;
        }
        if (slot->occupied == HM_OCCUPIED) {
            /* Robin Hood early-out: a key ideally placed at this spot
             * would have stolen this slot back during insertion. */
            size_t slot_dist = probe_distance(slot->hash, pos, mask);
            if (dist > slot_dist) {
                errno = ENOENT;
                return NULL;
            }
            if (slot->hash == hash &&
                slot->key && strcmp(slot->key, key) == 0) {
                return slot->value_ptr;
            }
        }
        /* HM_TOMBSTONE: keep probing (chain may continue past it). */
        pos  = (pos + 1) & mask;
        dist++;
    }
    errno = ENOENT;
    return NULL;
}

int hmap_delete(HashMap *m, const char *key) {
    if (!m || !key) { errno = EINVAL; return -1; }

    uint32_t hash = hmap_hash(key);
    size_t   mask = m->capacity - 1;
    size_t   pos  = (size_t)hash & mask;
    size_t   dist = 0;

    for (size_t probes = 0; probes < m->capacity; ++probes) {
        HMEntry *slot = &m->buckets[pos];

        if (slot->occupied == HM_EMPTY) {
            errno = ENOENT;
            return -1;
        }
        if (slot->occupied == HM_OCCUPIED) {
            size_t slot_dist = probe_distance(slot->hash, pos, mask);
            if (dist > slot_dist) { errno = ENOENT; return -1; }

            if (slot->hash == hash &&
                slot->key && strcmp(slot->key, key) == 0) {
                free(slot->key);
                slot->key       = NULL;
                slot->value_ptr = NULL;
                slot->hash      = 0;
                slot->occupied  = HM_TOMBSTONE;
                m->count--;
                m->tombstones++;
                return 0;
            }
        }
        pos  = (pos + 1) & mask;
        dist++;
    }
    errno = ENOENT;
    return -1;
}

void hmap_destroy(HashMap *m) {
    if (!m) return;
    if (m->buckets) {
        for (size_t i = 0; i < m->capacity; ++i) {
            if (m->buckets[i].occupied == HM_OCCUPIED) {
                free(m->buckets[i].key);
            }
        }
        free(m->buckets);
    }
    free(m);
}
