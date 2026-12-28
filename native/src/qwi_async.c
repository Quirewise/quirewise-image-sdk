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
        qwi__view_unref(job->view);
        job->view = NULL;
    }
    if (job->result_buffer != NULL) {
        qwi__release_handle(job->result_buffer, QWI_HANDLE_BUFFER);
        job->result_buffer = NULL;
    }
    if (job->context != NULL) {
        qwi__acct_sub(job->context, QWI_ACCT_JOB, (uint64_t)sizeof(*job));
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
    if (!drained) {
        return qwi__fail(QWI_E_TIMEOUT, QWI_ERROR_STATE, "context.timeout",
                         "the context did not drain within the timeout");
    }
    return QWI_OK;
}

/* ---- worker ------------------------------------------------------------- */

static int qwi_job_cancel_cb(void *argument)
{
    QwiJobObj *job = (QwiJobObj *)argument;
    return __atomic_load_n(&job->cancel_requested, __ATOMIC_SEQ_CST) != 0;
}

static void qwi_job_capture_error_locked(QwiJobObj *job, QwiStatus status)
{
    QwiErrorInfo info;
    memset(&info, 0, sizeof(info));
    (void)qwi_error_get(&info);
    job->error_status = status;
    job->error_category = info.category;
    job->error_detail[0] = '\0';
    job->error_message[0] = '\0';
    if (info.detail != NULL) {
        strncpy(job->error_detail, info.detail, QWI_ERROR_DETAIL_MAX - 1u);
        job->error_detail[QWI_ERROR_DETAIL_MAX - 1u] = '\0';
    }
    if (info.message != NULL) {
        strncpy(job->error_message, info.message, QWI_ERROR_MESSAGE_MAX - 1u);
        job->error_message[QWI_ERROR_MESSAGE_MAX - 1u] = '\0';
    }
}

static void qwi_job_run(QwiJobObj *job)
{
    QwiContext *context = job->context;
    QwiBuffer *buffer = NULL;
    QwiViewResult result;
    QwiStatus status;
    int cancelled = 0;

    memset(&result, 0, sizeof(result));
    result.struct_size = (uint32_t)sizeof(result);
    result.version = (uint32_t)QWI_BROWSE_API_VERSION;
    cancelled = __atomic_load_n(&job->cancel_requested, __ATOMIC_SEQ_CST) != 0;
    if (!cancelled) {
        status = qwi__view_execute(job->view, &job->request, &job->plan, job->generation,
                                   qwi_job_cancel_cb, job, &buffer, &result);
    } else {
        status = QWI_E_CANCELLED;
    }
    if (__atomic_load_n(&job->cancel_requested, __ATOMIC_SEQ_CST) != 0) {
        cancelled = 1;
    }

    qwi__sync_lock(context);
    if (cancelled || status == QWI_E_CANCELLED) {
        job->state = (uint32_t)QWI_JOB_CANCELLED;
        job->status = QWI_E_CANCELLED;
        if (buffer != NULL) {
            qwi__release_handle(buffer, QWI_HANDLE_BUFFER);
            buffer = NULL;
        }
    } else if (status == QWI_OK) {
        job->state = (uint32_t)QWI_JOB_SUCCEEDED;
        job->status = QWI_OK;
        job->result_buffer = buffer;
        job->result_info = result;
        buffer = NULL;
    } else {
        job->state = (uint32_t)QWI_JOB_FAILED;
        job->status = status;
        qwi_job_capture_error_locked(job, status);
        if (buffer != NULL) {
            qwi__release_handle(buffer, QWI_HANDLE_BUFFER);
            buffer = NULL;
        }
    }
    if (job->executor != NULL) {
        QwiExecutorObj *executor = job->executor;
        if (executor->live_jobs > 0u) {
            executor->live_jobs--;
        }
        qwi_executor_unlink_job_locked(executor, job);
    }
    qwi__sync_broadcast(context);
    qwi_job_unref_locked(job); /* drop the queue/worker reference */
    qwi__sync_unlock(context);
}

#if defined(_WIN32)
static DWORD WINAPI qwi_executor_worker(LPVOID argument)
#else
static void *qwi_executor_worker(void *argument)
#endif
{
    QwiExecutorObj *executor = (QwiExecutorObj *)argument;
    QwiContext *context = executor->context;

    for (;;) {
        QwiJobObj *job = NULL;
        qwi__sync_lock(context);
        for (;;) {
            if (executor->queue_head != NULL) {
                job = executor->queue_head;
                executor->queue_head = job->qnext;
                job->qnext = NULL;
                if (executor->queued_count > 0u) {
                    executor->queued_count--;
                }
                break;
            }
            if (executor->pref_head != NULL) {
                job = executor->pref_head;
                executor->pref_head = job->qnext;
                job->qnext = NULL;
                if (executor->queued_count > 0u) {
                    executor->queued_count--;
                }
                break;
            }
            if (executor->stop != 0u) {
                qwi__sync_unlock(context);
                return 0;
            }
            (void)qwi__sync_wait_ms(context, QWI_WAIT_INFINITE);
        }
        job->state = (uint32_t)QWI_JOB_RUNNING;
        qwi__sync_unlock(context);
        qwi_job_run(job);
    }
}

static void qwi_executor_join_threads(QwiExecutorObj *executor)
{
    uint32_t i;
    for (i = 0u; i < executor->thread_count; ++i) {
#if defined(_WIN32)
        if (executor->threads[i] != NULL) {
            qwi_thread_join(executor->threads[i]);
            executor->threads[i] = NULL;
        }
#else
        /* Only successfully started workers are counted. pthread_t has no null value. */
        qwi_thread_join(executor->threads[i]);
#endif
    }
    executor->thread_count = 0u;
}

void qwi__executor_payload_free(void *payload)
{
    QwiExecutorObj *executor = (QwiExecutorObj *)payload;
    QwiContext *context;
    if (executor == NULL) {
        return;
    }
    context = executor->context;
    qwi__sync_lock(context);
    qwi_executor_begin_stop_locked(executor);
    qwi__sync_unlock(context);
    qwi_executor_join_threads(executor);
    free(executor);
}

static QwiStatus qwi_executor_check_options(const QwiExecutorOptions *options,
                                            QwiExecutorOptions *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->version = (uint32_t)QWI_BROWSE_API_VERSION;
    if (options != NULL) {
        if (options->struct_size != (uint32_t)sizeof(*options)) {
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                             "QwiExecutorOptions struct_size is %u, library expects %u",
                             (unsigned)options->struct_size, (unsigned)sizeof(*options));
        }
        if (options->version != (uint32_t)QWI_BROWSE_API_VERSION) {
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                             "QwiExecutorOptions version is %u, library expects %u",
                             (unsigned)options->version, (unsigned)QWI_BROWSE_API_VERSION);
        }
        if (options->reserved[0] != 0u || options->reserved[1] != 0u) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                             "QwiExecutorOptions.reserved must be 0");
        }
        if (options->prefetch_enabled > 1u) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                             "QwiExecutorOptions.prefetch_enabled must be 0 or 1");
        }
        if (options->worker_count > 64u || options->queue_depth > 4096u ||
            options->max_live_jobs > 4096u) {
            return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "executor.options",
                             "worker_count/queue_depth/max_live_jobs above the allowed ceiling");
        }
        *out = *options;
    }
    if (out->worker_count == 0u) {
        out->worker_count = 1u;
    }
    if (out->queue_depth == 0u) {
        out->queue_depth = 32u;
    }
    return QWI_OK;
}

QwiStatus qwi_executor_create(QwiContext *context, const QwiExecutorOptions *options,
                              QwiExecutor **out_executor)
{
    QwiExecutorOptions parsed;
    QwiExecutorObj *executor;
    QwiHandle *handle;
    QwiStatus status;
    uint32_t i;

    qwi__error_reset("qwi_executor_create");
    if (out_executor != NULL) {
        *out_executor = NULL;
    }
    if (context == NULL || out_executor == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_executor_create requires a context and an out_executor");
    }
    if (qwi__context_is_shutdown(context)) {
        return qwi__fail_context_closed();
    }
    status = qwi_executor_check_options(options, &parsed);
    if (status != QWI_OK) {
        return status;
    }
    executor = (QwiExecutorObj *)calloc(1u, sizeof(*executor));
    if (executor == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating an executor");
    }
    executor->context = context;
    executor->worker_count = parsed.worker_count;
    executor->queue_depth = parsed.queue_depth;
    executor->prefetch_enabled = parsed.prefetch_enabled;
    executor->max_live_jobs = parsed.max_live_jobs;
    handle = qwi__handle_new(context, QWI_HANDLE_EXECUTOR, executor);
    if (handle == NULL) {
        free(executor);
        return qwi__last_status();
    }
    for (i = 0u; i < parsed.worker_count; ++i) {
#if defined(_WIN32)
        QwiThread thread = NULL;
#else
        QwiThread thread;
#endif
        if (!qwi_thread_start(&thread, (QwiWorkerFn)qwi_executor_worker, executor)) {
            status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                               "could not start an executor worker thread");
            qwi__sync_lock(context);
            qwi_executor_begin_stop_locked(executor);
            qwi__sync_unlock(context);
            qwi_executor_join_threads(executor);
            qwi__release_handle(handle, QWI_HANDLE_EXECUTOR);
            return status;
        }
        executor->threads[executor->thread_count++] = thread;
    }
    *out_executor = (QwiExecutor *)handle;
    return QWI_OK;
}

void qwi_executor_release(QwiExecutor *executor)
{
    qwi__error_reset("qwi_executor_release");
    qwi__release_handle(executor, QWI_HANDLE_EXECUTOR);
}

QwiStatus qwi_executor_set_prefetch(QwiExecutor *executor, int enabled)
{
    QwiExecutorObj *resolved;
    qwi__error_reset("qwi_executor_set_prefetch");
    resolved = (QwiExecutorObj *)qwi__resolve_handle(executor, QWI_HANDLE_EXECUTOR);
    if (resolved == NULL) {
        return qwi__last_status();
    }
    qwi__sync_lock(resolved->context);
    resolved->prefetch_enabled = enabled != 0 ? 1u : 0u;
    if (resolved->prefetch_enabled == 0u) {
        qwi_executor_cancel_queued_prefetch_locked(resolved);
        qwi__sync_broadcast(resolved->context);
    }
    qwi__sync_unlock(resolved->context);
    return QWI_OK;
}

QwiStatus qwi_executor_drain(QwiExecutor *executor, uint32_t timeout_ms)
{
    QwiExecutorObj *resolved;
    int drained;
    uint64_t start;
    qwi__error_reset("qwi_executor_drain");
    resolved = (QwiExecutorObj *)qwi__resolve_handle(executor, QWI_HANDLE_EXECUTOR);
    if (resolved == NULL) {
        return qwi__last_status();
    }
    qwi__sync_lock(resolved->context);
    start = qwi_now_ms();
    for (;;) {
        if (resolved->live_jobs == 0u) {
            drained = 1;
            break;
        }
        if (timeout_ms == 0u) {
            drained = 0;
            break;
        }
        if (timeout_ms == QWI_WAIT_INFINITE) {
            (void)qwi__sync_wait_ms(resolved->context, QWI_WAIT_INFINITE);
        } else {
            uint64_t elapsed = qwi_now_ms() - start;
            if (elapsed >= (uint64_t)timeout_ms) {
                drained = 0;
                break;
            }
            if (!qwi__sync_wait_ms(resolved->context,
                                   (uint32_t)((uint64_t)timeout_ms - elapsed))) {
                drained = 0;
                break;
            }
        }
    }
    qwi__sync_unlock(resolved->context);
    if (!drained) {
        return qwi__fail(QWI_E_TIMEOUT, QWI_ERROR_STATE, "executor.timeout",
                         "the executor did not drain within the timeout");
    }
    return QWI_OK;
}

QwiStatus qwi_executor_submit(QwiExecutor *executor, QwiView *view,
                              const QwiViewRequest *request, QwiJob **out_job)
{
    QwiExecutorObj *resolved_executor;
    QwiViewObj *resolved_view;
    QwiViewPlan plan;
    QwiJobObj *job;
    QwiHandle *handle;
    QwiStatus status;
    uint32_t flags;
    int prefetch;
    uint64_t generation;
    uint32_t cap;

    qwi__error_reset("qwi_executor_submit");
    if (out_job != NULL) {
        *out_job = NULL;
    }
    if (executor == NULL || view == NULL || request == NULL || out_job == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_executor_submit requires executor, view, request and out_job");
    }
    resolved_executor = (QwiExecutorObj *)qwi__resolve_handle(executor, QWI_HANDLE_EXECUTOR);
    if (resolved_executor == NULL) {
        return qwi__last_status();
    }
    resolved_view = (QwiViewObj *)qwi__resolve_handle(view, QWI_HANDLE_VIEW);
    if (resolved_view == NULL) {
        return qwi__last_status();
    }
    if (qwi__context_is_shutdown(resolved_view->context)) {
        return qwi__fail_context_closed();
    }
    flags = request->flags;
    if ((flags & ~(uint32_t)QWI_VIEW_REQUEST_PREFETCH) != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown QwiViewRequest flags %u", (unsigned)flags);
    }
    prefetch = (flags & (uint32_t)QWI_VIEW_REQUEST_PREFETCH) != 0;
    if (prefetch && resolved_executor->prefetch_enabled == 0u) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "view.prefetch_disabled",
                         "this executor has prefetch disabled");
    }
    status = qwi__view_plan(resolved_view, request, &plan);
    if (status != QWI_OK) {
        return status;
    }

    qwi__sync_lock(resolved_view->context);
    if (resolved_view->context->shutdown != 0u) {
        qwi__sync_unlock(resolved_view->context);
        return qwi__fail_context_closed();
    }
    cap = qwi_executor_live_cap(resolved_view->context, resolved_executor);
    if (resolved_executor->live_jobs >= cap || resolved_executor->queued_count >=
                                                   resolved_executor->queue_depth) {
        qwi__sync_unlock(resolved_view->context);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.live_jobs",
                         "the executor live-jobs cap (%u) or queue depth (%u) is reached",
                         (unsigned)cap, (unsigned)resolved_executor->queue_depth);
    }
    if (prefetch) {
        generation = qwi__atomic_load64(&resolved_view->generation);
    } else {
        generation = qwi__atomic_inc64(&resolved_view->generation);
        qwi_executor_cancel_queued_prefetch_locked(resolved_executor);
        qwi__sync_broadcast(resolved_view->context);
    }
    job = (QwiJobObj *)calloc(1u, sizeof(*job));
    if (job == NULL) {
        qwi__sync_unlock(resolved_view->context);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a job");
    }
    job->context = resolved_view->context;
    job->executor = resolved_executor;
    job->view = resolved_view;
    job->request = *request;
    job->plan = plan;
    job->generation = generation;
    job->prefetch = prefetch ? 1u : 0u;
    job->state = (uint32_t)QWI_JOB_QUEUED;
    job->refs = 1u;
    __atomic_add_fetch(&resolved_view->refs, 1u, __ATOMIC_SEQ_CST); /* job ref */
    handle = qwi__handle_new(job->context, QWI_HANDLE_JOB, job);
    if (handle == NULL) {
        status = qwi__last_status();
        qwi__view_unref(resolved_view);
        free(job);
        qwi__sync_unlock(resolved_view->context);
        return status;
    }
    qwi__acct_add(job->context, QWI_ACCT_JOB, (uint64_t)sizeof(*job));
    job->jprev = NULL;
    job->jnext = resolved_executor->jobs;
    if (resolved_executor->jobs != NULL) {
        resolved_executor->jobs->jprev = job;
    }
    resolved_executor->jobs = job;
    job->refs++; /* queue/worker reference */
    resolved_executor->live_jobs++;
    resolved_executor->queued_count++;
    if (prefetch) {
        qwi_executor_queue_append(&resolved_executor->pref_head, job);
    } else {
        qwi_executor_queue_append(&resolved_executor->queue_head, job);
    }
    qwi__sync_broadcast(job->context);
    qwi__sync_unlock(job->context);
    *out_job = (QwiJob *)handle;
    return QWI_OK;
}

QwiStatus qwi_job_poll(const QwiJob *job, QwiJobState *out_state)
{
    QwiJobObj *resolved;
    qwi__error_reset("qwi_job_poll");
    resolved = (QwiJobObj *)qwi__resolve_handle(job, QWI_HANDLE_JOB);
    if (resolved == NULL) {
        return qwi__last_status();
    }
    qwi__sync_lock(resolved->context);
    if (out_state != NULL) {
        *out_state = (QwiJobState)resolved->state;
    }
    qwi__sync_unlock(resolved->context);
    return QWI_OK;
}

static int qwi_job_is_terminal(uint32_t state)
{
    return state == (uint32_t)QWI_JOB_SUCCEEDED || state == (uint32_t)QWI_JOB_FAILED ||
           state == (uint32_t)QWI_JOB_CANCELLED;
}

QwiStatus qwi_job_wait(QwiJob *job, uint32_t timeout_ms, QwiJobState *out_state)
{
    QwiJobObj *resolved;
    uint64_t start;
    int finished = 0;

    qwi__error_reset("qwi_job_wait");
    resolved = (QwiJobObj *)qwi__resolve_handle(job, QWI_HANDLE_JOB);
    if (resolved == NULL) {
        return qwi__last_status();
    }
    qwi__sync_lock(resolved->context);
    start = qwi_now_ms();
    for (;;) {
        if (qwi_job_is_terminal(resolved->state)) {
            finished = 1;
            break;
        }
        if (timeout_ms == 0u) {
            break;
        }
        if (timeout_ms == QWI_WAIT_INFINITE) {
            (void)qwi__sync_wait_ms(resolved->context, QWI_WAIT_INFINITE);
        } else {
            uint64_t elapsed = qwi_now_ms() - start;
            if (elapsed >= (uint64_t)timeout_ms) {
                break;
            }
            if (!qwi__sync_wait_ms(resolved->context,
                                   (uint32_t)((uint64_t)timeout_ms - elapsed))) {
                break;
            }
        }
    }
    if (out_state != NULL) {
        *out_state = (QwiJobState)resolved->state;
    }
    qwi__sync_unlock(resolved->context);
    if (!finished) {
        return qwi__fail(QWI_E_TIMEOUT, QWI_ERROR_STATE, "job.timeout",
                         "the job did not finish within the timeout");
    }
    return QWI_OK;
}

QwiStatus qwi_job_cancel(QwiJob *job)
{
    QwiJobObj *resolved;
    qwi__error_reset("qwi_job_cancel");
    resolved = (QwiJobObj *)qwi__resolve_handle(job, QWI_HANDLE_JOB);
    if (resolved == NULL) {
        return qwi__last_status();
    }
    qwi__sync_lock(resolved->context);
    if (qwi_job_is_terminal(resolved->state)) {
        qwi__sync_unlock(resolved->context);
        return QWI_OK;
    }
    if (resolved->state == (uint32_t)QWI_JOB_QUEUED) {
        QwiExecutorObj *executor = resolved->executor;
        qwi_job_cancel_queued_locked(executor, resolved);
        qwi__sync_broadcast(resolved->context);
        qwi__sync_unlock(resolved->context);
        return QWI_OK;
    }
    __atomic_store_n(&resolved->cancel_requested, 1, __ATOMIC_SEQ_CST);
    qwi__sync_unlock(resolved->context);
    return QWI_OK;
}

void qwi_job_release(QwiJob *job)
{
    qwi__error_reset("qwi_job_release");
    qwi__release_handle(job, QWI_HANDLE_JOB);
}

QwiStatus qwi_job_result(QwiJob *job, QwiBuffer **out_buffer, QwiViewResult *out_result)
{
    QwiJobObj *resolved;
    uint64_t generation_now;
    uint8_t *copy;
    size_t bytes;
    QwiViewResult info;

    qwi__error_reset("qwi_job_result");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_job_result requires a non-NULL out_buffer");
    }
    *out_buffer = NULL;
    if (out_result != NULL) {
        if (out_result->struct_size != (uint32_t)sizeof(*out_result)) {
            memset(out_result, 0, sizeof(*out_result));
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                             "QwiViewResult struct_size is %u, library expects %u",
                             (unsigned)out_result->struct_size, (unsigned)sizeof(*out_result));
        }
        if (out_result->version != (uint32_t)QWI_BROWSE_API_VERSION) {
            memset(out_result, 0, sizeof(*out_result));
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                             "QwiViewResult version is %u, library expects %u",
                             (unsigned)out_result->version, (unsigned)QWI_BROWSE_API_VERSION);
        }
    }
    resolved = (QwiJobObj *)qwi__resolve_handle(job, QWI_HANDLE_JOB);
    if (resolved == NULL) {
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__last_status();
    }
    qwi__sync_lock(resolved->context);
    if (!qwi_job_is_terminal(resolved->state)) {
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_STATE, QWI_ERROR_STATE, "job.not_ready",
                         "the job is still queued or running");
    }
    if (resolved->state == (uint32_t)QWI_JOB_CANCELLED) {
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "job.cancelled",
                         "the job was cancelled");
    }
    if (resolved->state == (uint32_t)QWI_JOB_FAILED) {
        QwiStatus failed = resolved->error_status != QWI_OK ? resolved->error_status
                                                             : resolved->status;
        QwiErrorCategory category = resolved->error_category;
        char detail[QWI_ERROR_DETAIL_MAX];
        char message[QWI_ERROR_MESSAGE_MAX];
        detail[0] = '\0';
        message[0] = '\0';
        strncpy(detail, resolved->error_detail, sizeof(detail) - 1u);
        detail[sizeof(detail) - 1u] = '\0';
        strncpy(message, resolved->error_message, sizeof(message) - 1u);
        message[sizeof(message) - 1u] = '\0';
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(failed, category, detail[0] != '\0' ? detail : "job.failed", "%s",
                         message[0] != '\0' ? message : "the job failed");
    }
    /* SUCCEEDED: generation check */
    generation_now = qwi__atomic_load64(&resolved->view->generation);
    if (resolved->generation != generation_now) {
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_STALE, QWI_ERROR_STATE, "job.stale",
                         "the job result was superseded by a newer request on this view");
    }
    info = resolved->result_info;
    bytes = (size_t)info.output_bytes;
    copy = (uint8_t *)malloc(bytes != 0u ? bytes : 1u);
    if (copy == NULL) {
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory copying the job result");
    }
    {
        size_t got_bytes = 0u;
        const uint8_t *data = qwi_buffer_data(resolved->result_buffer, &got_bytes);
        if (data != NULL && got_bytes < bytes) {
            data = NULL;
        }
        if (data == NULL) {
            free(copy);
            qwi__sync_unlock(resolved->context);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "the job result buffer is missing");
        }
        memcpy(copy, data, bytes);
    }
    qwi__sync_unlock(resolved->context);

    {
        QwiBuffer *buffer = qwi__buffer_new(resolved->context, copy, bytes,
                                            (uint32_t)QWI_BUFFER_RGBA8, info.width, info.height,
                                            free, copy);
        if (buffer == NULL) {
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__last_status();
        }
        qwi__acct_counter(resolved->context, QWI_ACCT_CTR_COPY, 1u);
        *out_buffer = buffer;
    }
    if (out_result != NULL) {
        memset(out_result, 0, sizeof(*out_result));
        *out_result = info;
        out_result->struct_size = (uint32_t)sizeof(*out_result);
        out_result->version = (uint32_t)QWI_BROWSE_API_VERSION;
    }
    return QWI_OK;
}

QwiStatus qwi_context_accounting(const QwiContext *context, QwiAccounting *out_accounting)
{
    QwiContext *mutable_context = (QwiContext *)(uintptr_t)context;

    qwi__error_reset("qwi_context_accounting");
    if (out_accounting == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_context_accounting requires a non-NULL QwiAccounting");
    }
    if (out_accounting->struct_size != (uint32_t)sizeof(*out_accounting)) {
        memset(out_accounting, 0, sizeof(*out_accounting));
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "QwiAccounting struct_size is %u, library expects %u",
                         (unsigned)out_accounting->struct_size, (unsigned)sizeof(*out_accounting));
    }
    if (out_accounting->version != (uint32_t)QWI_BROWSE_API_VERSION) {
        memset(out_accounting, 0, sizeof(*out_accounting));
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "QwiAccounting version is %u, library expects %u",
                         (unsigned)out_accounting->version, (unsigned)QWI_BROWSE_API_VERSION);
    }
    if (context == NULL) {
        memset(out_accounting, 0, sizeof(*out_accounting));
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_context_accounting requires a context");
    }
    qwi__sync_lock(mutable_context);
    memset(out_accounting, 0, sizeof(*out_accounting));
    out_accounting->struct_size = (uint32_t)sizeof(*out_accounting);
    out_accounting->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out_accounting->flags = (uint32_t)QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN;
    out_accounting->source_live = context->acct_live[QWI_ACCT_SOURCE];
    out_accounting->source_peak = context->acct_peak[QWI_ACCT_SOURCE];
    out_accounting->decoded_live = context->acct_live[QWI_ACCT_DECODED];
    out_accounting->decoded_peak = context->acct_peak[QWI_ACCT_DECODED];
    out_accounting->working_live = context->acct_live[QWI_ACCT_WORKING];
    out_accounting->working_peak = context->acct_peak[QWI_ACCT_WORKING];
    out_accounting->cache_live = context->acct_live[QWI_ACCT_CACHE];
    out_accounting->cache_peak = context->acct_peak[QWI_ACCT_CACHE];
    out_accounting->output_live = context->acct_live[QWI_ACCT_OUTPUT];
    out_accounting->output_peak = context->acct_peak[QWI_ACCT_OUTPUT];
    out_accounting->job_metadata_live = context->acct_live[QWI_ACCT_JOB];
    out_accounting->job_metadata_peak = context->acct_peak[QWI_ACCT_JOB];
    out_accounting->cache_hits = context->acct_cache_hits;
    out_accounting->cache_misses = context->acct_cache_misses;
    out_accounting->cache_evictions = context->acct_cache_evictions;
    out_accounting->decode_calls = context->acct_decode_calls;
    out_accounting->copy_calls = context->acct_copy_calls;
    out_accounting->scratch_peak_bytes = UINT64_MAX;
    qwi__sync_unlock(mutable_context);
    return QWI_OK;
}
