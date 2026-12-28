/* M6-3 output cache: rendered-output-tile LRU, keyed cache lookup/store,
 * stats, clear, set_budget and invalidation.  Split out of qwi_async.c for
 * the P01 source-size limit (M6-5); behavior is unchanged. */
#include "qwi_internal.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
typedef CRITICAL_SECTION QwiCacheLock;

static void qwi_cache_lock_init(QwiCacheLock *lock)
{
    InitializeCriticalSection(lock);
}

static void qwi_cache_lock_destroy(QwiCacheLock *lock)
{
    DeleteCriticalSection(lock);
}

static void qwi_cache_lock_acquire(QwiCacheLock *lock)
{
    EnterCriticalSection(lock);
}

static void qwi_cache_lock_release(QwiCacheLock *lock)
{
    LeaveCriticalSection(lock);
}
#else
#include <pthread.h>
typedef pthread_mutex_t QwiCacheLock;

static void qwi_cache_lock_init(QwiCacheLock *lock)
{
    (void)pthread_mutex_init(lock, NULL);
}

static void qwi_cache_lock_destroy(QwiCacheLock *lock)
{
    (void)pthread_mutex_destroy(lock);
}

static void qwi_cache_lock_acquire(QwiCacheLock *lock)
{
    (void)pthread_mutex_lock(lock);
}

static void qwi_cache_lock_release(QwiCacheLock *lock)
{
    (void)pthread_mutex_unlock(lock);
}
#endif

/* ------------------------------------------------------------------------- */
/* Cache                                                                     */
/* ------------------------------------------------------------------------- */

#define QWI_CACHE_BUCKETS 128u

typedef struct QwiCacheEntry {
    struct QwiCacheEntry *hash_next;
    struct QwiCacheEntry *lru_prev;
    struct QwiCacheEntry *lru_next;
    uint64_t hash;
    QwiCacheKey key;
    uint8_t *pixels;
    size_t bytes;
} QwiCacheEntry;

typedef struct QwiCacheObj {
    QwiContext *context;
    QwiCacheLock lock;
    uint64_t max_bytes;
    uint64_t max_entries;
    uint64_t max_entry_bytes;
    QwiCacheEntry *buckets[QWI_CACHE_BUCKETS];
    QwiCacheEntry *lru_head; /* most recently used */
    QwiCacheEntry *lru_tail; /* least recently used */
    uint64_t entries;
    uint64_t bytes;
    uint64_t peak_bytes;
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
    uint64_t stores;
    uint64_t rejected_too_large;
    uint64_t invalidations;
} QwiCacheObj;

static uint64_t qwi_cache_hash_key(const QwiCacheKey *key)
{
    const uint8_t *bytes = (const uint8_t *)(const void *)key;
    uint64_t hash = UINT64_C(14695981039346656037);
    size_t i;
    for (i = 0u; i < sizeof(*key); ++i) {
        hash ^= (uint64_t)bytes[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static void qwi_cache_lru_unlink(QwiCacheObj *cache, QwiCacheEntry *entry)
{
    if (entry->lru_prev != NULL) {
        entry->lru_prev->lru_next = entry->lru_next;
    } else if (cache->lru_head == entry) {
        cache->lru_head = entry->lru_next;
    }
    if (entry->lru_next != NULL) {
        entry->lru_next->lru_prev = entry->lru_prev;
    } else if (cache->lru_tail == entry) {
        cache->lru_tail = entry->lru_prev;
    }
    entry->lru_prev = NULL;
    entry->lru_next = NULL;
}

static void qwi_cache_lru_push_front(QwiCacheObj *cache, QwiCacheEntry *entry)
{
    entry->lru_prev = NULL;
    entry->lru_next = cache->lru_head;
    if (cache->lru_head != NULL) {
        cache->lru_head->lru_prev = entry;
    }
    cache->lru_head = entry;
    if (cache->lru_tail == NULL) {
        cache->lru_tail = entry;
    }
}

static void qwi_cache_hash_remove(QwiCacheObj *cache, QwiCacheEntry *entry)
{
    QwiCacheEntry **link = &cache->buckets[entry->hash % QWI_CACHE_BUCKETS];
    while (*link != NULL) {
        if (*link == entry) {
            *link = entry->hash_next;
            break;
        }
        link = &(*link)->hash_next;
    }
    entry->hash_next = NULL;
}

static void qwi_cache_entry_free_locked(QwiCacheObj *cache, QwiCacheEntry *entry)
{
    qwi_cache_hash_remove(cache, entry);
    qwi_cache_lru_unlink(cache, entry);
    cache->entries--;
    if (cache->bytes >= entry->bytes) {
        cache->bytes -= entry->bytes;
    } else {
        cache->bytes = 0u;
    }
    qwi__memory_free(cache->context, QWI_ACCT_CACHE, (uint64_t)entry->bytes);
    free(entry->pixels);
    free(entry);
}

/* Evict the least recently used entry; returns 1 when one was evicted. */
static int qwi_cache_evict_one_locked(QwiCacheObj *cache)
{
    QwiCacheEntry *entry = cache->lru_tail;
    if (entry == NULL) {
        return 0;
    }
    cache->evictions++;
    qwi__acct_counter(cache->context, QWI_ACCT_CTR_EVICT, 1u);
    qwi_cache_entry_free_locked(cache, entry);
    return 1;
}

static QwiCacheObj *qwi_cache_obj_from_handle(QwiCache *handle)
{
    QwiHandle *resolved = (QwiHandle *)(uintptr_t)handle;
    if (resolved == NULL || resolved->released != 0u ||
        resolved->kind != (uint32_t)QWI_HANDLE_CACHE || resolved->payload == NULL) {
        return NULL;
    }
    return (QwiCacheObj *)resolved->payload;
}

int qwi__cache_lookup(QwiCache *cache_handle, const QwiCacheKey *key, uint8_t **out_pixels,
                      size_t *out_bytes)
{
    QwiCacheObj *cache = qwi_cache_obj_from_handle(cache_handle);
    QwiCacheEntry *entry;
    uint64_t hash;
    uint8_t *copy;

    *out_pixels = NULL;
    *out_bytes = 0u;
    if (cache == NULL) {
        return 0;
    }
    qwi_cache_lock_acquire(&cache->lock);
    hash = qwi_cache_hash_key(key);
    entry = cache->buckets[hash % QWI_CACHE_BUCKETS];
    while (entry != NULL) {
        if (entry->hash == hash && memcmp(&entry->key, key, sizeof(*key)) == 0) {
            break;
        }
        entry = entry->hash_next;
    }
    if (entry == NULL) {
        cache->misses++;
        qwi_cache_lock_release(&cache->lock);
        qwi__acct_counter(cache->context, QWI_ACCT_CTR_MISS, 1u);
        return 0;
    }
    /* The returned buffer's bytes must be admitted before the copy is
     * allocated.  This runs under the cache lock and without eviction
     * (qwi__cache_evict_one_pressure takes this lock), so the entry cannot be
     * freed underneath the copy and no lock cycle is possible.  When the
     * session cannot admit the output the lookup degrades to a miss and the
     * normal decode path (which may reclaim pressure) decides. */
    if (qwi__memory_admit_total(cache->context, entry->bytes, 0) != QWI_OK) {
        cache->misses++;
        qwi_cache_lock_release(&cache->lock);
        qwi__acct_counter(cache->context, QWI_ACCT_CTR_MISS, 1u);
        return 0;
    }
    copy = (uint8_t *)malloc(entry->bytes > 0u ? entry->bytes : 1u);
    if (copy == NULL) {
        qwi__memory_unreserve(cache->context, entry->bytes);
        qwi_cache_lock_release(&cache->lock);
        return 0;
    }
    memcpy(copy, entry->pixels, entry->bytes);
    *out_bytes = entry->bytes;
    qwi_cache_lru_unlink(cache, entry);
    qwi_cache_lru_push_front(cache, entry);
    cache->hits++;
    qwi_cache_lock_release(&cache->lock);
    qwi__acct_counter(cache->context, QWI_ACCT_CTR_HIT, 1u);
    *out_pixels = copy;
    return 1;
}

uint64_t qwi__cache_store(QwiCache *cache_handle, const QwiCacheKey *key, const uint8_t *pixels,
                          size_t bytes)
{
    QwiCacheObj *cache = qwi_cache_obj_from_handle(cache_handle);
    uint64_t limit;
    uint64_t hash;
    QwiCacheEntry *entry;
    QwiCacheEntry *existing;

    if (cache == NULL || key == NULL || pixels == NULL) {
        return 0u;
    }
    /* Reserve the retained copy before any cache allocation.  Under pressure
     * the admission may evict other (invisible LRU) entries of this or another
     * cache of the session.  A cache that cannot be admitted simply does not
     * retain the output: the render itself is not failed by cache pressure. */
    if (qwi__memory_admit_total(cache->context, (uint64_t)bytes, 1) != QWI_OK) {
        qwi_cache_lock_acquire(&cache->lock);
        cache->rejected_too_large++;
        qwi_cache_lock_release(&cache->lock);
        return 0u;
    }
    qwi_cache_lock_acquire(&cache->lock);
    limit = cache->max_bytes;
    if (cache->context->budget_cache_bytes != 0u && cache->context->budget_cache_bytes < limit) {
        limit = cache->context->budget_cache_bytes;
    }
    if (limit == 0u) {
        qwi_cache_lock_release(&cache->lock);
        qwi__memory_unreserve(cache->context, (uint64_t)bytes);
        return 0u;
    }
    if (bytes == 0u || (uint64_t)bytes > limit ||
        (cache->max_entry_bytes != 0u && (uint64_t)bytes > cache->max_entry_bytes)) {
        cache->rejected_too_large++;
        qwi_cache_lock_release(&cache->lock);
        qwi__memory_unreserve(cache->context, (uint64_t)bytes);
        return 0u;
    }
    hash = qwi_cache_hash_key(key);
    existing = cache->buckets[hash % QWI_CACHE_BUCKETS];
    while (existing != NULL) {
        if (existing->hash == hash && memcmp(&existing->key, key, sizeof(*key)) == 0) {
            qwi_cache_lock_release(&cache->lock);
            qwi__memory_unreserve(cache->context, (uint64_t)bytes);
            return 0u; /* already cached */
        }
        existing = existing->hash_next;
    }
    while (cache->max_entries != 0u && cache->entries >= cache->max_entries) {
        if (!qwi_cache_evict_one_locked(cache)) {
            break;
        }
    }
    while (cache->bytes + (uint64_t)bytes > limit) {
        if (!qwi_cache_evict_one_locked(cache)) {
            break;
        }
    }
    if (cache->bytes + (uint64_t)bytes > limit) {
        cache->rejected_too_large++;
        qwi_cache_lock_release(&cache->lock);
        qwi__memory_unreserve(cache->context, (uint64_t)bytes);
        return 0u;
    }
    entry = (QwiCacheEntry *)calloc(1u, sizeof(*entry));
    if (entry == NULL) {
        qwi_cache_lock_release(&cache->lock);
        qwi__memory_unreserve(cache->context, (uint64_t)bytes);
        return 0u;
    }
    entry->pixels = (uint8_t *)malloc(bytes);
    if (entry->pixels == NULL) {
        free(entry);
        qwi_cache_lock_release(&cache->lock);
        qwi__memory_unreserve(cache->context, (uint64_t)bytes);
        return 0u;
    }
    memcpy(entry->pixels, pixels, bytes);
    entry->bytes = bytes;
    entry->hash = hash;
    entry->key = *key;
    entry->hash_next = cache->buckets[hash % QWI_CACHE_BUCKETS];
    cache->buckets[hash % QWI_CACHE_BUCKETS] = entry;
    qwi_cache_lru_push_front(cache, entry);
    cache->entries++;
    cache->bytes += (uint64_t)bytes;
    if (cache->bytes > cache->peak_bytes) {
        cache->peak_bytes = cache->bytes;
    }
    cache->stores++;
    qwi__memory_commit(cache->context, QWI_ACCT_CACHE, (uint64_t)bytes);
    qwi_cache_lock_release(&cache->lock);
    return (uint64_t)bytes;
}

int qwi__cache_lookup_window(QwiCache *cache_handle, const QwiCacheKey *state_key,
                             int64_t need_x0, int64_t need_y0, int64_t need_x1, int64_t need_y1,
                             uint8_t **out_pixels, size_t *out_bytes, int64_t *out_window_x,
                             int64_t *out_window_y, uint32_t *out_window_w,
                             uint32_t *out_window_h)
{
    QwiCacheObj *cache = qwi_cache_obj_from_handle(cache_handle);
    QwiCacheEntry *entry;
    QwiCacheEntry *found = NULL;
    uint8_t *copy;
    unsigned int bucket;

    *out_pixels = NULL;
    *out_bytes = 0u;
    if (cache == NULL || state_key == NULL) {
        return 0;
    }
    qwi_cache_lock_acquire(&cache->lock);
    for (bucket = 0u; bucket < QWI_CACHE_BUCKETS && found == NULL; ++bucket) {
        entry = cache->buckets[bucket];
        while (entry != NULL) {
            if (entry->key.kind == 3u &&
                entry->key.content_tag == state_key->content_tag &&
                entry->key.total_size == state_key->total_size &&
                entry->key.source_id == state_key->source_id &&
                entry->key.revision == state_key->revision &&
                entry->key.frame == state_key->frame &&
                entry->key.orientation == state_key->orientation &&
                entry->key.colour_policy == state_key->colour_policy &&
                entry->key.scale_num == state_key->scale_num &&
                entry->key.scale_den == state_key->scale_den &&
                entry->key.origin_x <= need_x0 && entry->key.origin_y <= need_y0 &&
                (int64_t)entry->key.origin_x + (int64_t)entry->key.viewport_w >= need_x1 &&
                (int64_t)entry->key.origin_y + (int64_t)entry->key.viewport_h >= need_y1) {
                found = entry;
                break;
            }
            entry = entry->hash_next;
        }
    }
    if (found == NULL) {
        cache->misses++;
        qwi_cache_lock_release(&cache->lock);
        qwi__acct_counter(cache->context, QWI_ACCT_CTR_MISS, 1u);
        return 0;
    }
    if (qwi__memory_admit_total(cache->context, (uint64_t)found->bytes, 0) != QWI_OK) {
        cache->misses++;
        qwi_cache_lock_release(&cache->lock);
        qwi__acct_counter(cache->context, QWI_ACCT_CTR_MISS, 1u);
        return 0;
    }
    copy = (uint8_t *)malloc(found->bytes > 0u ? found->bytes : 1u);
    if (copy == NULL) {
        qwi__memory_unreserve(cache->context, (uint64_t)found->bytes);
        qwi_cache_lock_release(&cache->lock);
        return 0;
    }
    memcpy(copy, found->pixels, found->bytes);
    *out_bytes = found->bytes;
    *out_window_x = found->key.origin_x;
    *out_window_y = found->key.origin_y;
    *out_window_w = found->key.viewport_w;
    *out_window_h = found->key.viewport_h;
    qwi_cache_lru_unlink(cache, found);
    qwi_cache_lru_push_front(cache, found);
    cache->hits++;
    qwi_cache_lock_release(&cache->lock);
    qwi__acct_counter(cache->context, QWI_ACCT_CTR_HIT, 1u);
    *out_pixels = copy;
    return 1;
}

uint64_t qwi__cache_evict_one_pressure(QwiCache *cache_handle)
{
    QwiCacheObj *cache = qwi_cache_obj_from_handle(cache_handle);
    QwiCacheEntry *entry;
    uint64_t freed;

    if (cache == NULL) {
        return 0u;
    }
    qwi_cache_lock_acquire(&cache->lock);
    entry = cache->lru_tail;
    if (entry == NULL) {
        qwi_cache_lock_release(&cache->lock);
        return 0u;
    }
    freed = (uint64_t)entry->bytes;
    cache->evictions++;
    qwi__acct_counter(cache->context, QWI_ACCT_CTR_EVICT, 1u);
    qwi_cache_entry_free_locked(cache, entry);
    qwi_cache_lock_release(&cache->lock);
    return freed;
}

uint64_t qwi__cache_entry_limit(QwiCache *cache_handle)
{
    QwiCacheObj *cache = qwi_cache_obj_from_handle(cache_handle);
    uint64_t limit;

    if (cache == NULL) {
        return 0u;
    }
    qwi_cache_lock_acquire(&cache->lock);
    limit = cache->max_bytes;
    if (cache->context->budget_cache_bytes != 0u &&
        cache->context->budget_cache_bytes < limit) {
        limit = cache->context->budget_cache_bytes;
    }
    if (cache->max_entry_bytes != 0u && cache->max_entry_bytes < limit) {
        limit = cache->max_entry_bytes;
    }
    qwi_cache_lock_release(&cache->lock);
    return limit;
}

QwiStatus qwi_cache_create(QwiContext *context, const QwiCacheOptions *options,
                           QwiCache **out_cache)
{
    QwiCacheOptions defaults;
    QwiCacheObj *cache;
    QwiHandle *handle;

    qwi__error_reset("qwi_cache_create");
    if (out_cache != NULL) {
        *out_cache = NULL;
    }
    if (context == NULL || out_cache == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_cache_create requires a context and an out_cache");
    }
    if (qwi__context_is_shutdown(context)) {
        return qwi__fail_context_closed();
    }
    memset(&defaults, 0, sizeof(defaults));
    defaults.struct_size = (uint32_t)sizeof(defaults);
    defaults.version = (uint32_t)QWI_BROWSE_API_VERSION;
    if (options != NULL) {
        if (options->struct_size != (uint32_t)sizeof(*options)) {
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                             "QwiCacheOptions struct_size is %u, library expects %u",
                             (unsigned)options->struct_size, (unsigned)sizeof(*options));
        }
        if (options->version != (uint32_t)QWI_BROWSE_API_VERSION) {
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                             "QwiCacheOptions version is %u, library expects %u",
                             (unsigned)options->version, (unsigned)QWI_BROWSE_API_VERSION);
        }
        if (options->reserved[0] != 0u || options->reserved[1] != 0u) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                             "QwiCacheOptions.reserved must be 0");
        }
        defaults = *options;
    }
    cache = (QwiCacheObj *)calloc(1u, sizeof(*cache));
    if (cache == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a cache");
    }
    cache->context = context;
    qwi_cache_lock_init(&cache->lock);
    cache->max_bytes = defaults.max_bytes;
    cache->max_entries = defaults.max_entries;
    cache->max_entry_bytes = defaults.max_entry_bytes;
    handle = qwi__handle_new(context, QWI_HANDLE_CACHE, cache);
    if (handle == NULL) {
        qwi_cache_lock_destroy(&cache->lock);
        free(cache);
        return qwi__last_status();
    }
    *out_cache = (QwiCache *)handle;
    return QWI_OK;
}

void qwi__cache_payload_free(void *payload)
{
    QwiCacheObj *cache = (QwiCacheObj *)payload;
    if (cache == NULL) {
        return;
    }
    qwi_cache_lock_acquire(&cache->lock);
    while (cache->lru_tail != NULL) {
        qwi_cache_entry_free_locked(cache, cache->lru_tail);
    }
    qwi_cache_lock_release(&cache->lock);
    qwi_cache_lock_destroy(&cache->lock);
    free(cache);
}

void qwi_cache_release(QwiCache *cache)
{
    qwi__error_reset("qwi_cache_release");
    qwi__release_handle(cache, QWI_HANDLE_CACHE);
}

QwiStatus qwi_cache_stats(const QwiCache *cache, QwiCacheStats *out_stats)
{
    QwiCacheObj *resolved;
    if (out_stats == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_cache_stats requires a non-NULL QwiCacheStats");
    }
    if (out_stats->struct_size != (uint32_t)sizeof(*out_stats)) {
        memset(out_stats, 0, sizeof(*out_stats));
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "QwiCacheStats struct_size is %u, library expects %u",
                         (unsigned)out_stats->struct_size, (unsigned)sizeof(*out_stats));
    }
    if (out_stats->version != (uint32_t)QWI_BROWSE_API_VERSION) {
        memset(out_stats, 0, sizeof(*out_stats));
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "QwiCacheStats version is %u, library expects %u",
                         (unsigned)out_stats->version, (unsigned)QWI_BROWSE_API_VERSION);
    }
    resolved = (QwiCacheObj *)qwi__resolve_handle(cache, QWI_HANDLE_CACHE);
    if (resolved == NULL) {
        memset(out_stats, 0, sizeof(*out_stats));
        return qwi__last_status();
    }
    qwi_cache_lock_acquire(&resolved->lock);
    memset(out_stats, 0, sizeof(*out_stats));
    out_stats->struct_size = (uint32_t)sizeof(*out_stats);
    out_stats->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out_stats->hits = resolved->hits;
    out_stats->misses = resolved->misses;
    out_stats->evictions = resolved->evictions;
    out_stats->entries = resolved->entries;
    out_stats->bytes = resolved->bytes;
    out_stats->peak_bytes = resolved->peak_bytes;
    out_stats->stores = resolved->stores;
    out_stats->rejected_too_large = resolved->rejected_too_large;
    out_stats->invalidations = resolved->invalidations;
    out_stats->max_bytes = resolved->max_bytes;
    out_stats->max_entries = resolved->max_entries;
    out_stats->max_entry_bytes = resolved->max_entry_bytes;
    qwi_cache_lock_release(&resolved->lock);
    return QWI_OK;
}

QwiStatus qwi_cache_clear(QwiCache *cache)
{
    QwiCacheObj *resolved = (QwiCacheObj *)qwi__resolve_handle(cache, QWI_HANDLE_CACHE);
    qwi__error_reset("qwi_cache_clear");
    if (resolved == NULL) {
        return qwi__last_status();
    }
    qwi_cache_lock_acquire(&resolved->lock);
    while (resolved->lru_tail != NULL) {
        resolved->invalidations++;
        qwi_cache_entry_free_locked(resolved, resolved->lru_tail);
    }
    qwi_cache_lock_release(&resolved->lock);
    return QWI_OK;
}

QwiStatus qwi_cache_set_budget(QwiCache *cache, uint64_t max_bytes)
{
    QwiCacheObj *resolved = (QwiCacheObj *)qwi__resolve_handle(cache, QWI_HANDLE_CACHE);
    qwi__error_reset("qwi_cache_set_budget");
    if (resolved == NULL) {
        return qwi__last_status();
    }
    qwi_cache_lock_acquire(&resolved->lock);
    resolved->max_bytes = max_bytes;
    while (resolved->bytes > max_bytes && resolved->lru_tail != NULL) {
        qwi_cache_evict_one_locked(resolved);
    }
    qwi_cache_lock_release(&resolved->lock);
    return QWI_OK;
}

static QwiStatus qwi_cache_invalidate(QwiCache *cache, int by_source, uint64_t value)
{
    QwiCacheObj *resolved = (QwiCacheObj *)qwi__resolve_handle(cache, QWI_HANDLE_CACHE);
    unsigned int bucket;
    if (resolved == NULL) {
        return qwi__last_status();
    }
    qwi_cache_lock_acquire(&resolved->lock);
    for (bucket = 0u; bucket < QWI_CACHE_BUCKETS; ++bucket) {
        QwiCacheEntry *entry = resolved->buckets[bucket];
        while (entry != NULL) {
            QwiCacheEntry *next = entry->hash_next;
            int match = by_source ? entry->key.content_tag == value
                                  : entry->key.revision == value;
            if (match) {
                resolved->invalidations++;
                qwi_cache_entry_free_locked(resolved, entry);
            }
            entry = next;
        }
    }
    qwi_cache_lock_release(&resolved->lock);
    return QWI_OK;
}

QwiStatus qwi_cache_invalidate_source(QwiCache *cache, uint64_t content_tag)
{
    qwi__error_reset("qwi_cache_invalidate_source");
    return qwi_cache_invalidate(cache, 1, content_tag);
}

QwiStatus qwi_cache_invalidate_generation(QwiCache *cache, uint64_t generation)
{
    qwi__error_reset("qwi_cache_invalidate_generation");
    return qwi_cache_invalidate(cache, 0, generation);
}
