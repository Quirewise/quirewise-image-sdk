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
    qwi__cache_drain_deferred(context);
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
    QwiContext *context = NULL;

    qwi__error_reset("qwi_executor_release");
    if (executor != NULL) {
        context = ((QwiHandle *)(uintptr_t)executor)->context;
    }
    qwi__release_handle(executor, QWI_HANDLE_EXECUTOR);
    if (context != NULL) {
        qwi__cache_drain_deferred(context);
    }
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
    qwi__cache_drain_deferred(resolved->context);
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

    /* M7: job metadata is session memory.  Admit it before the record is
     * allocated; an executor that cannot admit one job refuses the submit with
     * QWI_E_LIMIT instead of growing unaccounted. */
    status = qwi__memory_admit_total(resolved_view->context, (uint64_t)sizeof(*job), 1);
    if (status != QWI_OK) {
        return status;
    }
    job = (QwiJobObj *)calloc(1u, sizeof(*job));
    if (job == NULL) {
        qwi__memory_unreserve(resolved_view->context, (uint64_t)sizeof(*job));
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a job");
    }
    qwi__memory_commit(resolved_view->context, QWI_ACCT_JOB, (uint64_t)sizeof(*job));
    qwi__sync_lock(resolved_view->context);
    if (resolved_view->context->shutdown != 0u) {
        qwi__sync_unlock(resolved_view->context);
        qwi__memory_free(resolved_view->context, QWI_ACCT_JOB, (uint64_t)sizeof(*job));
        free(job);
        return qwi__fail_context_closed();
    }
    cap = qwi_executor_live_cap(resolved_view->context, resolved_executor);
    if (resolved_executor->live_jobs >= cap || resolved_executor->queued_count >=
                                                   resolved_executor->queue_depth) {
        qwi__sync_unlock(resolved_view->context);
        qwi__memory_free(resolved_view->context, QWI_ACCT_JOB, (uint64_t)sizeof(*job));
        free(job);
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
    job->context = resolved_view->context;
    job->executor = resolved_executor;
    job->view = resolved_view;
    job->request = *request;
    job->plan = plan;
    job->generation = generation;
    job->prefetch = prefetch ? 1u : 0u;
    job->state = (uint32_t)QWI_JOB_QUEUED;
    job->refs = 1u;
    handle = qwi__handle_new(job->context, QWI_HANDLE_JOB, job);
    if (handle == NULL) {
        status = qwi__last_status();
        qwi__sync_unlock(resolved_view->context);
        qwi__memory_free(resolved_view->context, QWI_ACCT_JOB, (uint64_t)sizeof(*job));
        free(job);
        return status;
    }
    __atomic_add_fetch(&resolved_view->refs, 1u, __ATOMIC_SEQ_CST); /* job ref */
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
    qwi__cache_drain_deferred(job->context);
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
        qwi__cache_drain_deferred(resolved->context);
        return QWI_OK;
    }
    if (resolved->state == (uint32_t)QWI_JOB_QUEUED) {
        QwiExecutorObj *executor = resolved->executor;
        qwi_job_cancel_queued_locked(executor, resolved);
        qwi__sync_broadcast(resolved->context);
        qwi__sync_unlock(resolved->context);
        qwi__cache_drain_deferred(resolved->context);
        return QWI_OK;
    }
    __atomic_store_n(&resolved->cancel_requested, 1, __ATOMIC_SEQ_CST);
    qwi__sync_unlock(resolved->context);
    qwi__cache_drain_deferred(resolved->context);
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
    QwiBuffer *buffer = NULL;
    int attempts = 0;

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
    if (resolved->result_taken != 0u) {
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_STATE, QWI_ERROR_STATE, "job.result_taken",
                         "the job result was already taken as an owned raster");
    }
    /* SUCCEEDED: generation check + output copy.  Every job_result returns a
     * fresh copy; those bytes are session memory and are admitted before the
     * copy is allocated.  If the budget is full, pressure (stop prefetch,
     * cancel superseded work, evict invisible cache) is tried outside the
     * lock, and the generation is re-checked after every retry. */
    for (;;) {
        size_t got_bytes = 0u;
        const uint8_t *data;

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
        if (qwi_admit_locked(resolved->context, (uint64_t)bytes) == 0) {
            qwi__sync_unlock(resolved->context);
            if (attempts < 256 && qwi_pressure_evict(resolved->context) != 0) {
                attempts++;
                qwi__sync_lock(resolved->context);
                if (resolved->generation !=
                    qwi__atomic_load64(&resolved->view->generation)) {
                    qwi__sync_unlock(resolved->context);
                    if (out_result != NULL) {
                        memset(out_result, 0, sizeof(*out_result));
                    }
                    return qwi__fail(QWI_E_STALE, QWI_ERROR_STATE, "job.stale",
                                     "the job result was superseded by a newer request on this "
                                     "view");
                }
                continue;
            }
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.total",
                             "returning a %zu-byte job result needs session budget that is not "
                             "available (live %llu bytes)",
                             bytes, (unsigned long long)qwi__memory_live(resolved->context));
        }
        copy = (uint8_t *)malloc(bytes != 0u ? bytes : 1u);
        if (copy == NULL) {
            qwi__sync_unlock(resolved->context);
            qwi__memory_unreserve(resolved->context, (uint64_t)bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "out of memory copying the job result");
        }
        data = qwi_buffer_data(resolved->result_buffer, &got_bytes);
        if (data == NULL || got_bytes < bytes) {
            free(copy);
            qwi__memory_unreserve(resolved->context, (uint64_t)bytes);
            qwi__sync_unlock(resolved->context);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "the job result buffer is missing");
        }
        memcpy(copy, data, bytes);
        qwi__sync_unlock(resolved->context);
        buffer = qwi__buffer_new_reserved(resolved->context, copy, bytes,
                                          (uint32_t)QWI_BUFFER_RGBA8, info.width, info.height,
                                          free, copy);
        if (buffer == NULL) {
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__last_status();
        }
        qwi__acct_counter(resolved->context, QWI_ACCT_CTR_COPY, 1u);
        /* A legacy copy was delivered: the owned path must not take over the
         * job result afterwards.  Legacy qwi_job_result stays repeatable as
         * before (every call returns a fresh copy). */
        resolved->result_copied = 1u;
        *out_buffer = buffer;
        break;
    }
    if (out_result != NULL) {
        memset(out_result, 0, sizeof(*out_result));
        *out_result = info;
        out_result->struct_size = (uint32_t)sizeof(*out_result);
        out_result->version = (uint32_t)QWI_BROWSE_API_VERSION;
    }
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Owned raster delivery (additive, ABI 1)                                   */
/* ------------------------------------------------------------------------- */

struct QwiOwnedRaster {
    uint8_t *data;
    size_t size;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    void (*release_fn)(void *);
    void *release_arg;
};

QwiStatus qwi_job_result_owned(QwiJob *job, QwiOwnedRaster **out_raster,
                               QwiViewResult *out_result)
{
    QwiJobObj *resolved;
    QwiViewResult info;
    QwiBufferObj *buffer_obj = NULL;
    QwiOwnedRaster *raster = NULL;
    QwiBuffer *buffer_handle = NULL;
    uint64_t generation_now;
    size_t bytes;

    qwi__error_reset("qwi_job_result_owned");
    if (out_raster == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_job_result_owned requires a non-NULL out_raster");
    }
    *out_raster = NULL;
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
                             (unsigned)out_result->version,
                             (unsigned)QWI_BROWSE_API_VERSION);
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
    if (resolved->result_taken != 0u || resolved->result_copied != 0u) {
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_STATE, QWI_ERROR_STATE, "job.result_taken",
                         "the job result was already delivered (owned raster or legacy copy)");
    }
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
    buffer_handle = resolved->result_buffer;
    if (buffer_handle == NULL) {
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "the job result buffer is missing");
    }
    buffer_obj = (QwiBufferObj *)qwi__resolve_handle(buffer_handle, QWI_HANDLE_BUFFER);
    if (buffer_obj == NULL || buffer_obj->data == NULL || buffer_obj->size < bytes) {
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "the job result buffer is missing");
    }
    raster = (QwiOwnedRaster *)malloc(sizeof(*raster));
    if (raster == NULL) {
        qwi__sync_unlock(resolved->context);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the owned raster");
    }
    raster->data = buffer_obj->data;
    raster->size = buffer_obj->size;
    raster->format = buffer_obj->format;
    raster->width = buffer_obj->width;
    raster->height = buffer_obj->height;
    raster->release_fn = buffer_obj->release_fn;
    raster->release_arg = buffer_obj->release_arg;
    /* Ownership of the pixels leaves the session output accounting. */
    if (resolved->context->magic == QWI_CONTEXT_MAGIC) {
        qwi__memory_free(resolved->context, QWI_ACCT_OUTPUT, (uint64_t)buffer_obj->size);
    }
    buffer_obj->data = NULL;
    buffer_obj->size = 0u;
    buffer_obj->format = 0u;
    buffer_obj->release_fn = NULL;
    buffer_obj->release_arg = NULL;
    resolved->result_buffer = NULL;
    resolved->result_taken = 1u;
    qwi__sync_unlock(resolved->context);
    qwi__release_handle(buffer_handle, QWI_HANDLE_BUFFER);
    if (out_result != NULL) {
        memset(out_result, 0, sizeof(*out_result));
        *out_result = info;
        out_result->struct_size = (uint32_t)sizeof(*out_result);
        out_result->version = (uint32_t)QWI_BROWSE_API_VERSION;
    }
    *out_raster = raster;
    return QWI_OK;
}

const uint8_t *qwi_raster_data(const QwiOwnedRaster *raster, size_t *out_size)
{
    qwi__error_reset("qwi_raster_data");
    if (raster == NULL || out_size == NULL) {
        (void)qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                        "qwi_raster_data requires a non-NULL raster and out_size");
        return NULL;
    }
    *out_size = raster->size;
    return raster->data;
}

void qwi_raster_release(QwiOwnedRaster *raster)
{
    if (raster == NULL) {
        return;
    }
    if (raster->release_fn != NULL) {
        raster->release_fn(raster->release_arg);
    }
    free(raster);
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
    out_accounting->flags = context->scratch_unknown != 0u
                                ? (uint32_t)QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN
                                : 0u;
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
    out_accounting->scratch_peak_bytes = context->scratch_unknown != 0u
                                             ? UINT64_MAX
                                             : context->scratch_peak_bytes;
    qwi__sync_unlock(mutable_context);
    return QWI_OK;
}
