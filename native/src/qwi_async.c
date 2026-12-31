/* M6-3: async executor / jobs, output cache, accounting and context shutdown.
 *
 * Threading model: a context has one recursive lock + condition variable
 * (QwiSync).  All executor/job/cache/accounting state is protected by the
 * context lock; workers decode while NOT holding the lock.  Only job
 * poll/wait/result/cancel, executor drain/release, context shutdown and
 * accounting may be called while workers run. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "qwi_internal.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
typedef CRITICAL_SECTION QwiLock;
typedef CONDITION_VARIABLE QwiCond;
typedef HANDLE QwiThread;
typedef DWORD(WINAPI *QwiWorkerFn)(LPVOID);
#else
#include <pthread.h>
#include <time.h>
#include <errno.h>
typedef pthread_mutex_t QwiLock;
typedef pthread_cond_t QwiCond;
typedef pthread_t QwiThread;
typedef void *(*QwiWorkerFn)(void *);
#endif

typedef struct QwiSync {
    QwiLock lock;
    QwiCond cond;
} QwiSync;

/* ------------------------------------------------------------------------- */
/* platform helpers                                                          */
/* ------------------------------------------------------------------------- */

static void qwi_lock_init(QwiLock *lock)
{
#if defined(_WIN32)
    InitializeCriticalSection(lock);
#else
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(lock, &attr);
    pthread_mutexattr_destroy(&attr);
#endif
}

static void qwi_lock_destroy(QwiLock *lock)
{
#if defined(_WIN32)
    DeleteCriticalSection(lock);
#else
    pthread_mutex_destroy(lock);
#endif
}

static void qwi_lock_acquire(QwiLock *lock)
{
#if defined(_WIN32)
    EnterCriticalSection(lock);
#else
    pthread_mutex_lock(lock);
#endif
}

static void qwi_lock_release(QwiLock *lock)
{
#if defined(_WIN32)
    LeaveCriticalSection(lock);
#else
    pthread_mutex_unlock(lock);
#endif
}

static void qwi_cond_init(QwiCond *cond)
{
#if defined(_WIN32)
    InitializeConditionVariable(cond);
#else
    pthread_cond_init(cond, NULL);
#endif
}

static void qwi_cond_destroy(QwiCond *cond)
{
#if defined(_WIN32)
    (void)cond;
#else
    pthread_cond_destroy(cond);
#endif
}

static void qwi_cond_broadcast(QwiCond *cond)
{
#if defined(_WIN32)
    WakeAllConditionVariable(cond);
#else
    pthread_cond_broadcast(cond);
#endif
}

static int qwi_cond_wait_ms(QwiCond *cond, QwiLock *lock, uint32_t ms)
{
#if defined(_WIN32)
    if (ms == QWI_WAIT_INFINITE) {
        (void)SleepConditionVariableCS(cond, lock, INFINITE);
        return 1;
    }
    if (SleepConditionVariableCS(cond, lock, ms)) {
        return 1;
    }
    return 0;
#else
    if (ms == QWI_WAIT_INFINITE) {
        pthread_cond_wait(cond, lock);
        return 1;
    }
    {
        struct timespec ts;
        int rc;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += (time_t)(ms / 1000u);
        ts.tv_nsec += (long)(ms % 1000u) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        rc = pthread_cond_timedwait(cond, lock, &ts);
        return rc != ETIMEDOUT;
    }
#endif
}

static uint64_t qwi_now_ms(void)
{
#if defined(_WIN32)
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

static int qwi_thread_start(QwiThread *thread, QwiWorkerFn fn, void *arg)
{
#if defined(_WIN32)
    *thread = CreateThread(NULL, 0, fn, arg, 0, NULL);
    return *thread != NULL;
#else
    return pthread_create(thread, NULL, fn, arg) == 0;
#endif
}

static void qwi_thread_join(QwiThread thread)
{
#if defined(_WIN32)
    if (thread != NULL) {
        (void)WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
#else
    (void)pthread_join(thread, NULL);
#endif
}

/* ------------------------------------------------------------------------- */
/* context sync + accounting                                                 */
/* ------------------------------------------------------------------------- */

int qwi__sync_init(QwiContext *context)
{
    QwiSync *sync = (QwiSync *)calloc(1u, sizeof(*sync));
    if (sync == NULL) {
        return -1;
    }
    qwi_lock_init(&sync->lock);
    qwi_cond_init(&sync->cond);
    context->sync = sync;
    return 0;
}

void qwi__sync_free(QwiContext *context)
{
    QwiSync *sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return;
    }
    qwi_lock_destroy(&sync->lock);
    qwi_cond_destroy(&sync->cond);
    free(sync);
    context->sync = NULL;
}

void qwi__sync_lock(QwiContext *context)
{
    qwi_lock_acquire(&((QwiSync *)context->sync)->lock);
}

void qwi__sync_unlock(QwiContext *context)
{
    qwi_lock_release(&((QwiSync *)context->sync)->lock);
}

int qwi__sync_wait_ms(QwiContext *context, uint32_t timeout_ms)
{
    QwiSync *sync = (QwiSync *)context->sync;
    return qwi_cond_wait_ms(&sync->cond, &sync->lock, timeout_ms);
}

void qwi__sync_broadcast(QwiContext *context)
{
    qwi_cond_broadcast(&((QwiSync *)context->sync)->cond);
}

uint64_t qwi__atomic_inc64(uint64_t *value)
{
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_add_fetch(value, 1u, __ATOMIC_SEQ_CST);
#else
    return (uint64_t)InterlockedIncrement64((volatile LONG64 *)value);
#endif
}

uint64_t qwi__atomic_load64(const uint64_t *value)
{
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(value, __ATOMIC_SEQ_CST);
#else
    return (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)value, 0, 0);
#endif
}

void qwi__acct_add(QwiContext *context, uint32_t category, uint64_t bytes)
{
    QwiSync *sync;
    if (context == NULL || category >= (uint32_t)QWI_ACCT_CATEGORIES) {
        return;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return;
    }
    qwi_lock_acquire(&sync->lock);
    context->acct_live[category] += bytes;
    if (context->acct_live[category] > context->acct_peak[category]) {
        context->acct_peak[category] = context->acct_live[category];
    }
    {
        uint64_t total = context->reserved_bytes;
        uint32_t i;
        for (i = 0u; i < (uint32_t)QWI_ACCT_CATEGORIES; ++i) {
            total += context->acct_live[i];
        }
        if (total > context->total_peak_bytes) {
            context->total_peak_bytes = total;
        }
    }
    qwi_lock_release(&sync->lock);
}

void qwi__acct_sub(QwiContext *context, uint32_t category, uint64_t bytes)
{
    QwiSync *sync;
    if (context == NULL || category >= (uint32_t)QWI_ACCT_CATEGORIES) {
        return;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return;
    }
    qwi_lock_acquire(&sync->lock);
    if (context->acct_live[category] >= bytes) {
        context->acct_live[category] -= bytes;
    } else {
        context->acct_live[category] = 0u;
    }
    qwi_lock_release(&sync->lock);
}

void qwi__acct_counter(QwiContext *context, uint32_t counter, uint64_t delta)
{
    QwiSync *sync;
    if (context == NULL) {
        return;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return;
    }
    qwi_lock_acquire(&sync->lock);
    switch (counter) {
    case (uint32_t)QWI_ACCT_CTR_HIT:
        context->acct_cache_hits += delta;
        break;
    case (uint32_t)QWI_ACCT_CTR_MISS:
        context->acct_cache_misses += delta;
        break;
    case (uint32_t)QWI_ACCT_CTR_EVICT:
        context->acct_cache_evictions += delta;
        break;
    case (uint32_t)QWI_ACCT_CTR_DECODE:
        context->acct_decode_calls += delta;
        break;
    case (uint32_t)QWI_ACCT_CTR_COPY:
        context->acct_copy_calls += delta;
        break;
    default:
        break;
    }
    qwi_lock_release(&sync->lock);
}

/* M7 unified session budget.  All helpers take the context lock exactly once;
 * the lock is never held while a cache is touched (the pressure path collects
 * cache handles under the lock and evicts after releasing it), so the
 * cache->sync lock order used by cache accounting cannot deadlock. */

static int qwi_pressure_evict(QwiContext *context);

/* Total live bytes (accounted categories + in-flight reservations).  Lock held. */
static uint64_t qwi_total_live_locked(const QwiContext *context)
{
    uint64_t total = context->reserved_bytes;
    uint32_t i;

    for (i = 0u; i < (uint32_t)QWI_ACCT_CATEGORIES; ++i) {
        uint64_t live = context->acct_live[i];
        if (total > UINT64_MAX - live) {
            return UINT64_MAX;
        }
        total += live;
    }
    return total;
}

/* Admit bytes without releasing the context lock (for callers that already
 * hold it and cannot run the pressure path).  No cache eviction; the caller
 * must retry outside the lock when this returns 0. */
static int qwi_admit_locked(QwiContext *context, uint64_t bytes)
{
    uint64_t total;
    uint64_t budget;

    if (bytes == 0u) {
        return 1;
    }
    total = qwi_total_live_locked(context);
    budget = context->budget_total_bytes;
    if (budget != 0u && (total > budget || bytes > budget - total)) {
        return 0;
    }
    if (bytes > UINT64_MAX - context->reserved_bytes) {
        return 0;
    }
    context->reserved_bytes += bytes;
    if (context->reserved_bytes > context->reserved_peak_bytes) {
        context->reserved_peak_bytes = context->reserved_bytes;
    }
    total = qwi_total_live_locked(context);
    if (total > context->total_peak_bytes) {
        context->total_peak_bytes = total;
    }
    return 1;
}

QwiStatus qwi__memory_admit_total(QwiContext *context, uint64_t bytes, int reclaim)
{
    QwiSync *sync;
    int attempts;

    if (bytes == 0u) {
        return QWI_OK;
    }
    if (context == NULL) {
        return QWI_OK;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return QWI_OK;
    }
    for (attempts = 0;; ++attempts) {
        uint64_t total;
        uint64_t budget;
        uint64_t available;

        qwi_lock_acquire(&sync->lock);
        total = qwi_total_live_locked(context);
        budget = context->budget_total_bytes;
        if (budget == 0u || (total <= budget && bytes <= budget - total)) {
            if (bytes > UINT64_MAX - context->reserved_bytes) {
                qwi_lock_release(&sync->lock);
                return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.total",
                                 "the required session reservation overflows 64 bits");
            }
            context->reserved_bytes += bytes;
            if (context->reserved_bytes > context->reserved_peak_bytes) {
                context->reserved_peak_bytes = context->reserved_bytes;
            }
            total = qwi_total_live_locked(context);
            if (total > context->total_peak_bytes) {
                context->total_peak_bytes = total;
            }
            qwi_lock_release(&sync->lock);
            return QWI_OK;
        }
        available = total >= budget ? 0u : budget - total;
        qwi_lock_release(&sync->lock);
        /* Pressure: stop prefetch, cancel stale work, evict invisible cache
         * entries (one round), then retry admission.  Bounded so a fully
         * pinned session refuses instead of spinning. */
        if (reclaim != 0 && attempts < 256 && qwi_pressure_evict(context) != 0) {
            continue;
        }
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.total",
                         "session needs %llu more bytes; total budget is %llu with "
                         "%llu bytes available",
                         (unsigned long long)bytes, (unsigned long long)budget,
                         (unsigned long long)available);
    }
}

void qwi__memory_unreserve(QwiContext *context, uint64_t bytes)
{
    QwiSync *sync;

    if (context == NULL || bytes == 0u) {
        return;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return;
    }
    qwi_lock_acquire(&sync->lock);
    if (context->reserved_bytes >= bytes) {
        context->reserved_bytes -= bytes;
    } else {
        context->reserved_bytes = 0u;
    }
    qwi_lock_release(&sync->lock);
}

void qwi__memory_commit(QwiContext *context, uint32_t category, uint64_t bytes)
{
    QwiSync *sync;

    if (context == NULL || category >= (uint32_t)QWI_ACCT_CATEGORIES || bytes == 0u) {
        return;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return;
    }
    qwi_lock_acquire(&sync->lock);
    if (context->reserved_bytes >= bytes) {
        context->reserved_bytes -= bytes;
    } else {
        context->reserved_bytes = 0u;
    }
    if (bytes > UINT64_MAX - context->acct_live[category]) {
        context->acct_live[category] = UINT64_MAX;
    } else {
        context->acct_live[category] += bytes;
    }
    if (context->acct_live[category] > context->acct_peak[category]) {
        context->acct_peak[category] = context->acct_live[category];
    }
    qwi_lock_release(&sync->lock);
}

void qwi__memory_free(QwiContext *context, uint32_t category, uint64_t bytes)
{
    QwiSync *sync;

    if (context == NULL || category >= (uint32_t)QWI_ACCT_CATEGORIES || bytes == 0u) {
        return;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return;
    }
    qwi_lock_acquire(&sync->lock);
    if (context->acct_live[category] >= bytes) {
        context->acct_live[category] -= bytes;
    } else {
        context->acct_live[category] = 0u;
    }
    qwi_lock_release(&sync->lock);
}

uint64_t qwi__memory_live(const QwiContext *context)
{
    QwiSync *sync;
    uint64_t total;

    if (context == NULL) {
        return 0u;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return 0u;
    }
    qwi_lock_acquire(&sync->lock);
    total = qwi_total_live_locked(context);
    qwi_lock_release(&sync->lock);
    return total;
}

void qwi__scratch_observe(QwiContext *context, uint64_t bytes, int known)
{
    QwiSync *sync;

    if (context == NULL) {
        return;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return;
    }
    qwi_lock_acquire(&sync->lock);
    if (known != 0) {
        if (bytes > context->scratch_peak_bytes) {
            context->scratch_peak_bytes = bytes;
        }
        if (context->scratch_unknown_observed == 0u) {
            context->scratch_unknown = 0u;
        }
    } else {
        context->scratch_unknown_observed = 1u;
        context->scratch_unknown = 1u;
    }
    qwi_lock_release(&sync->lock);
}

QwiStatus qwi__memory_admit(QwiContext *context, uint64_t work_bytes,
                            uint64_t output_bytes)
{
    QwiStatus status;

    if (work_bytes > UINT64_MAX - output_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.total",
                         "the required session memory overflows 64 bits");
    }
    status = qwi__memory_admit_total(context, work_bytes + output_bytes, 1);
    if (status != QWI_OK) {
        return status;
    }
    qwi__memory_commit(context, QWI_ACCT_WORKING, work_bytes);
    return QWI_OK;
}

void qwi__memory_release_reserved(QwiContext *context, uint64_t bytes)
{
    qwi__memory_unreserve(context, bytes);
}

/* ---- deferred internal-cache release ------------------------------------ */

void qwi__cache_defer_release_locked(QwiContext *context, QwiCache *cache_handle)
{
    QwiHandle *handle = (QwiHandle *)(uintptr_t)cache_handle;

    if (context == NULL || handle == NULL) {
        return;
    }
    handle->deferred_next = (QwiHandle *)context->deferred_caches;
    context->deferred_caches = handle;
}

void qwi__cache_defer_release(QwiContext *context, QwiCache *cache_handle)
{
    QwiSync *sync;

    if (context == NULL || cache_handle == NULL) {
        return;
    }
    sync = (QwiSync *)context->sync;
    if (sync == NULL) {
        return;
    }
    qwi_lock_acquire(&sync->lock);
    qwi__cache_defer_release_locked(context, cache_handle);
    qwi_lock_release(&sync->lock);
}

void qwi__cache_drain_deferred(QwiContext *context)
{
    if (context == NULL) {
        return;
    }
    for (;;) {
        QwiSync *sync = (QwiSync *)context->sync;
        QwiHandle *handle = NULL;

        if (sync == NULL) {
            return;
        }
        qwi_lock_acquire(&sync->lock);
        handle = (QwiHandle *)context->deferred_caches;
        if (handle != NULL) {
            context->deferred_caches = handle->deferred_next;
            handle->deferred_next = NULL;
        }
        qwi_lock_release(&sync->lock);
        if (handle == NULL) {
            return;
        }
        qwi_cache_release((QwiCache *)(void *)handle);
    }
}

QwiStatus qwi_context_set_memory_budget(QwiContext *context,
                                        const QwiMemoryBudget *budget)
{
    uint64_t bytes;
    qwi__error_reset("qwi_context_set_memory_budget");
    if (context == NULL || budget == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null",
                         "qwi_context_set_memory_budget requires a context and budget");
    }
    if (budget->struct_size != (uint32_t)sizeof(*budget) ||
        budget->version != (uint32_t)QWI_BROWSE_API_VERSION) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                         "browse.struct_size",
                         "QwiMemoryBudget has an incompatible size or version");
    }
    if (budget->reserved[0] != 0u || budget->reserved[1] != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "browse.reserved", "QwiMemoryBudget.reserved must be 0");
    }
    bytes = budget->max_total_bytes != 0u ? budget->max_total_bytes
                                          : (uint64_t)QWI_BROWSE_DEFAULT_TOTAL_BYTES;
    if (bytes > (uint64_t)QWI_BROWSE_HARD_MAX_TOTAL_BYTES) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                         "budget.total",
                         "max_total_bytes %llu exceeds the hard ceiling %llu",
                         (unsigned long long)bytes,
                         (unsigned long long)QWI_BROWSE_HARD_MAX_TOTAL_BYTES);
    }
    qwi__sync_lock(context);
    context->budget_total_bytes = bytes;
    qwi__sync_unlock(context);
    return QWI_OK;
}

QwiStatus qwi_context_memory_usage(const QwiContext *context,
                                   QwiMemoryUsage *out_usage)
{
    QwiContext *mutable_context = (QwiContext *)(uintptr_t)context;
    uint64_t live;
    uint32_t i;
    size_t legacy_size = offsetof(QwiMemoryUsage, source_live);
    size_t write_size;

    qwi__error_reset("qwi_context_memory_usage");
    if (out_usage == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null",
                         "qwi_context_memory_usage requires a non-NULL output");
    }
    if ((out_usage->struct_size != (uint32_t)sizeof(*out_usage) &&
         out_usage->struct_size != (uint32_t)legacy_size) ||
        out_usage->version != (uint32_t)QWI_BROWSE_API_VERSION) {
        if (out_usage->struct_size == (uint32_t)sizeof(*out_usage) ||
            out_usage->struct_size == (uint32_t)legacy_size) {
            memset(out_usage, 0, out_usage->struct_size);
        } else {
            memset(out_usage, 0, sizeof(*out_usage));
        }
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                         "browse.struct_size",
                         "QwiMemoryUsage has an incompatible size or version");
    }
    write_size = (size_t)out_usage->struct_size;
    if (context == NULL) {
        memset(out_usage, 0, write_size);
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null",
                         "qwi_context_memory_usage requires a context");
    }
    qwi__sync_lock(mutable_context);
    live = mutable_context->reserved_bytes;
    for (i = 0u; i < (uint32_t)QWI_ACCT_CATEGORIES; ++i) {
        live += mutable_context->acct_live[i];
    }
    memset(out_usage, 0, write_size);
    out_usage->struct_size = (uint32_t)write_size;
    out_usage->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out_usage->flags = mutable_context->scratch_unknown != 0u
                           ? (uint32_t)QWI_MEMORY_USAGE_FLAG_SCRATCH_UNKNOWN
                           : 0u;
    out_usage->budget_bytes = mutable_context->budget_total_bytes;
    out_usage->total_live = live;
    out_usage->total_peak = mutable_context->total_peak_bytes;
    out_usage->reserved_live = mutable_context->reserved_bytes;
    out_usage->reserved_peak = mutable_context->reserved_peak_bytes;
    if (write_size >= sizeof(*out_usage)) {
        out_usage->source_live = mutable_context->acct_live[QWI_ACCT_SOURCE];
        out_usage->decoded_live = mutable_context->acct_live[QWI_ACCT_DECODED];
        out_usage->working_live = mutable_context->acct_live[QWI_ACCT_WORKING];
        out_usage->cache_live = mutable_context->acct_live[QWI_ACCT_CACHE];
        out_usage->output_live = mutable_context->acct_live[QWI_ACCT_OUTPUT];
        out_usage->job_live = mutable_context->acct_live[QWI_ACCT_JOB];
        out_usage->source_peak = mutable_context->acct_peak[QWI_ACCT_SOURCE];
        out_usage->decoded_peak = mutable_context->acct_peak[QWI_ACCT_DECODED];
        out_usage->working_peak = mutable_context->acct_peak[QWI_ACCT_WORKING];
        out_usage->cache_peak = mutable_context->acct_peak[QWI_ACCT_CACHE];
        out_usage->output_peak = mutable_context->acct_peak[QWI_ACCT_OUTPUT];
        out_usage->job_peak = mutable_context->acct_peak[QWI_ACCT_JOB];
        out_usage->scratch_peak_bytes = mutable_context->scratch_unknown != 0u
                                            ? UINT64_MAX
                                            : mutable_context->scratch_peak_bytes;
    }
    qwi__sync_unlock(mutable_context);
    return QWI_OK;
}

int qwi__context_is_shutdown(const QwiContext *context)
{
    return context != NULL && context->shutdown != 0u;
}

QwiStatus qwi__fail_context_closed(void)
{
    return qwi__fail(QWI_E_CLOSED, QWI_ERROR_CLOSED, "context.closed",
                     "the context has been shut down; no new work is accepted");
}

/* ------------------------------------------------------------------------- */
/* Executor and job                                                          */
/* ------------------------------------------------------------------------- */

typedef struct QwiJobObj QwiJobObj;

typedef struct QwiExecutorObj {
    QwiContext *context;
    uint32_t worker_count;
    uint32_t queue_depth;
    uint32_t prefetch_enabled;
    uint32_t max_live_jobs;
    uint32_t live_jobs;
    uint32_t queued_count;
    uint32_t stop;
    uint32_t thread_count;
    QwiThread threads[64];
    QwiJobObj *queue_head;
    QwiJobObj *pref_head;
    QwiJobObj *jobs; /* all non-terminal jobs (jprev/jnext links) */
} QwiExecutorObj;

struct QwiJobObj {
    QwiContext *context;
    QwiExecutorObj *executor;
    QwiViewObj *view;
    QwiViewRequest request;
    QwiViewPlan plan;
    uint64_t generation;
    uint32_t prefetch;
    uint32_t state;   /* QwiJobState */
    QwiStatus status; /* terminal status */
    QwiBuffer *result_buffer;
    uint32_t result_taken; /* owned raster taken; legacy qwi_job_result is STATE */
    uint32_t result_copied; /* legacy qwi_job_result succeeded; owned delivery is STATE */
    QwiViewResult result_info;
    uint32_t refs;
    int cancel_requested;
    QwiStatus error_status;
    QwiErrorCategory error_category;
    char error_detail[QWI_ERROR_DETAIL_MAX];
    char error_message[QWI_ERROR_MESSAGE_MAX];
    QwiJobObj *qnext;         /* queue link */
    QwiJobObj *jprev, *jnext; /* executor->jobs list */
};

void qwi__job_payload_free(void *payload);

static void qwi_job_unref_locked(QwiJobObj *job)
{
    if (job == NULL) {
        return;
    }
    if (job->refs > 1u) {
        job->refs--;
        return;
    }
    if (job->view != NULL) {
        qwi__view_unref_locked(job->view);
        job->view = NULL;
    }
    if (job->result_buffer != NULL) {
        qwi__release_handle(job->result_buffer, QWI_HANDLE_BUFFER);
        job->result_buffer = NULL;
    }
    if (job->context != NULL) {
        qwi__memory_free(job->context, QWI_ACCT_JOB, (uint64_t)sizeof(*job));
    }
    free(job);
}

void qwi__job_payload_free(void *payload)
{
    QwiJobObj *job = (QwiJobObj *)payload;
    QwiContext *context;
    if (job == NULL) {
        return;
    }
    context = job->context;
    if (context == NULL || context->sync == NULL) {
        return;
    }
    qwi__sync_lock(context);
    qwi_job_unref_locked(job);
    qwi__sync_unlock(context);
    qwi__cache_drain_deferred(context);
}

static void qwi_executor_unlink_job_locked(QwiExecutorObj *executor, QwiJobObj *job)
{
    if (job->jprev != NULL) {
        job->jprev->jnext = job->jnext;
    } else if (executor->jobs == job) {
        executor->jobs = job->jnext;
    }
    if (job->jnext != NULL) {
        job->jnext->jprev = job->jprev;
    }
    job->jprev = NULL;
    job->jnext = NULL;
}

static void qwi_executor_queue_append(QwiJobObj **head, QwiJobObj *job)
{
    job->qnext = NULL;
    while (*head != NULL) {
        head = &(*head)->qnext;
    }
    *head = job;
}

static uint32_t qwi_executor_live_cap(const QwiContext *context, const QwiExecutorObj *executor)
{
    uint64_t cap = executor->max_live_jobs != 0u
                       ? (uint64_t)executor->max_live_jobs
                       : (uint64_t)executor->worker_count + (uint64_t)executor->queue_depth;
    if (context->budget_live_jobs != 0u && context->budget_live_jobs < cap) {
        cap = context->budget_live_jobs;
    }
    if (cap == 0u) {
        cap = 1u;
    }
    return (uint32_t)(cap > 0xffffffffu ? 0xffffffffu : cap);
}

/* Cancel one queued job (unqueue + terminal CANCELLED).  Lock held. */
static void qwi_job_cancel_queued_locked(QwiExecutorObj *executor, QwiJobObj *job)
{
    QwiJobObj **link;
    if (job->prefetch != 0u) {
        link = &executor->pref_head;
    } else {
        link = &executor->queue_head;
    }
    while (*link != NULL) {
        if (*link == job) {
            *link = job->qnext;
            break;
        }
        link = &(*link)->qnext;
    }
    job->qnext = NULL;
    if (executor->queued_count > 0u) {
        executor->queued_count--;
    }
    if (executor->live_jobs > 0u) {
        executor->live_jobs--;
    }
    job->state = (uint32_t)QWI_JOB_CANCELLED;
    job->status = QWI_E_CANCELLED;
    qwi_executor_unlink_job_locked(executor, job);
    qwi_job_unref_locked(job);
}

static void qwi_executor_cancel_queued_prefetch_locked(QwiExecutorObj *executor)
{
    while (executor->pref_head != NULL) {
        QwiJobObj *job = executor->pref_head;
        qwi_job_cancel_queued_locked(executor, job);
    }
}

static void qwi_executor_cancel_all_queued_locked(QwiExecutorObj *executor)
{
    while (executor->queue_head != NULL) {
        QwiJobObj *job = executor->queue_head;
        qwi_job_cancel_queued_locked(executor, job);
    }
    qwi_executor_cancel_queued_prefetch_locked(executor);
}

static void qwi_executor_begin_stop_locked(QwiExecutorObj *executor)
{
    QwiJobObj *job;
    executor->stop = 1u;
    qwi_executor_cancel_all_queued_locked(executor);
    for (job = executor->jobs; job != NULL; job = job->jnext) {
        if (job->state == (uint32_t)QWI_JOB_RUNNING) {
            __atomic_store_n(&job->cancel_requested, 1, __ATOMIC_SEQ_CST);
        }
    }
    qwi__sync_broadcast(executor->context);
}

/* Pressure policy, part 1: stop prefetch and cancel queued prefetch work on
 * every executor of the context.  Lock held.  Running jobs on the same view
 * that are already superseded (older generation) are stale: cancel them too
 * so their working set is released before anything else is considered. */
static int qwi_executor_cancel_superseded_locked(QwiContext *context)
{
    QwiHandle *handle;
    int changed = 0;

    for (handle = context->handles; handle != NULL; handle = handle->next) {
        QwiExecutorObj *executor;
        QwiJobObj *job;
        if (handle->kind != (uint32_t)QWI_HANDLE_EXECUTOR || handle->released != 0u ||
            handle->payload == NULL) {
            continue;
        }
        executor = (QwiExecutorObj *)handle->payload;
        if (executor->pref_head != NULL) {
            qwi_executor_cancel_queued_prefetch_locked(executor);
            changed = 1;
        }
        for (job = executor->jobs; job != NULL; job = job->jnext) {
            if (job->state == (uint32_t)QWI_JOB_RUNNING && job->prefetch == 0u &&
                job->view != NULL &&
                job->generation < qwi__atomic_load64(&job->view->generation)) {
                __atomic_store_n(&job->cancel_requested, 1, __ATOMIC_SEQ_CST);
                changed = 1;
            }
        }
    }
    return changed;
}

/* Pressure policy, part 2: evict the least-recently-used (invisible) cache
 * entries of every context cache.  A cache contributes at most one eviction
 * per round so one large cache cannot starve the others.  Lock not held. */
static int qwi_pressure_evict(QwiContext *context)
{
    QwiHandle *caches[64];
    uint32_t count = 0u;
    uint32_t i;
    QwiHandle *handle;
    uint64_t freed = 0u;

    if (context == NULL || context->sync == NULL) {
        return 0;
    }
    qwi__sync_lock(context);
    if (qwi_executor_cancel_superseded_locked(context) != 0) {
        /* Queued prefetch jobs were dropped and stale running jobs were asked
         * to stop; let the caller retry admission while they drain. */
        qwi__sync_broadcast(context);
    }
    for (handle = context->handles; handle != NULL && count < 64u; handle = handle->next) {
        if (handle->kind == (uint32_t)QWI_HANDLE_CACHE && handle->released == 0u &&
            handle->payload != NULL) {
            caches[count++] = handle;
        }
    }
    qwi__sync_unlock(context);
    qwi__cache_drain_deferred(context);
    for (i = 0u; i < count; ++i) {
        freed += qwi__cache_evict_one_pressure((QwiCache *)(void *)caches[i]);
    }
    return freed != 0u ? 1 : 0;
}

static int qwi_executor_any_live_locked(QwiContext *context)
{
    QwiHandle *handle;
    for (handle = context->handles; handle != NULL; handle = handle->next) {
        if (handle->kind == (uint32_t)QWI_HANDLE_EXECUTOR && handle->released == 0u &&
            handle->payload != NULL) {
            QwiExecutorObj *executor = (QwiExecutorObj *)handle->payload;
            if (executor->live_jobs != 0u) {
                return 1;
            }
        }
    }
    return 0;
}

/* Wait for the context's executors to drain.  Lock held on entry/exit. */
static int qwi_context_wait_drained_locked(QwiContext *context, uint32_t timeout_ms)
{
    uint64_t start = qwi_now_ms();
    for (;;) {
        if (!qwi_executor_any_live_locked(context)) {
            return 1;
        }
        if (timeout_ms == 0u) {
            return 0;
        }
        if (timeout_ms == QWI_WAIT_INFINITE) {
            (void)qwi__sync_wait_ms(context, QWI_WAIT_INFINITE);
        } else {
            uint64_t elapsed = qwi_now_ms() - start;
            if (elapsed >= (uint64_t)timeout_ms) {
                return 0;
            }
            if (!qwi__sync_wait_ms(context, (uint32_t)((uint64_t)timeout_ms - elapsed))) {
                return 0;
            }
        }
    }
}

/* Stop every executor of the context and wait.  Lock held. */
static int qwi_context_stop_locked(QwiContext *context, uint32_t timeout_ms)
{
    QwiHandle *handle;
    context->shutdown = 1u;
    for (handle = context->handles; handle != NULL; handle = handle->next) {
        if (handle->kind == (uint32_t)QWI_HANDLE_EXECUTOR && handle->released == 0u &&
            handle->payload != NULL) {
            qwi_executor_begin_stop_locked((QwiExecutorObj *)handle->payload);
        }
    }
    return qwi_context_wait_drained_locked(context, timeout_ms);
}

void qwi__context_shutdown_sync(QwiContext *context)
{
    if (context == NULL || context->sync == NULL) {
        return;
    }
    qwi__sync_lock(context);
    (void)qwi_context_stop_locked(context, QWI_WAIT_INFINITE);
    qwi__sync_unlock(context);
}

QwiStatus qwi_context_shutdown(QwiContext *context, uint32_t timeout_ms)
{
    int drained;

    qwi__error_reset("qwi_context_shutdown");
    if (context == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_context_shutdown requires a context");
    }
    qwi__sync_lock(context);
    drained = qwi_context_stop_locked(context, timeout_ms);
    qwi__sync_unlock(context);
    qwi__cache_drain_deferred(context);
    if (!drained) {
        return qwi__fail(QWI_E_TIMEOUT, QWI_ERROR_STATE, "context.timeout",
                         "the context did not drain within the timeout");
    }
    return QWI_OK;
}

#include "qwi_async_worker.inc"
