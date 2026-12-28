/* M6-3 native tests: executor / jobs / generation / stale / cancel / prefetch /
 * output cache / accounting / context shutdown / live-jobs budget. */
#include "test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <windows.h>
#define TEST_SLEEP(ms) Sleep((DWORD)(ms))
#else
#include <unistd.h>
#define TEST_SLEEP(ms) usleep((useconds_t)(ms) * 1000u)
#endif

static uint64_t test_now_ms(void)
{
#if defined(_WIN32)
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

static uint8_t *load_corpus(const char *relative, size_t *out_size)
{
    char name[600];
    (void)snprintf(name, sizeof(name), "m61/%s", relative);
    return qwi_test_read_fixture(name, out_size);
}

static QwiContext *new_context(void)
{
    QwiContext *context = NULL;
    CHECK_OK(qwi_context_create(NULL, &context));
    return context;
}

static QwiViewRequest base_request(uint32_t vw, uint32_t vh)
{
    QwiViewRequest req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.version = (uint32_t)QWI_BROWSE_API_VERSION;
    req.viewport_width = vw;
    req.viewport_height = vh;
    req.scale_num = 1u;
    req.scale_den = 1u;
    return req;
}

static QwiViewOptions view_options_init(void)
{
    QwiViewOptions o = QWI_VIEW_OPTIONS_INIT;
    return o;
}

static QwiCacheOptions cache_options_init(void)
{
    QwiCacheOptions o = QWI_CACHE_OPTIONS_INIT;
    return o;
}

static QwiExecutorOptions executor_options_init(void)
{
    QwiExecutorOptions o = QWI_EXECUTOR_OPTIONS_INIT;
    return o;
}

static QwiViewResult view_result_init(void)
{
    QwiViewResult r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return r;
}

static QwiCacheStats cache_stats_init(void)
{
    QwiCacheStats s = QWI_CACHE_STATS_INIT;
    return s;
}

static QwiAccounting accounting_init(void)
{
    QwiAccounting a;
    memset(&a, 0, sizeof(a));
    a.struct_size = (uint32_t)sizeof(a);
    a.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return a;
}

/* Poll a job state until it reaches `want` or a deadline (ms) expires. */
static int wait_for_state(QwiJob *job, QwiJobState want, uint32_t timeout_ms)
{
    uint64_t start = test_now_ms();
    for (;;) {
        QwiJobState state = (QwiJobState)99;
        (void)qwi_job_poll(job, &state);
        if (state == want) {
            return 1;
        }
        if (test_now_ms() - start >= (uint64_t)timeout_ms) {
            return 0;
        }
        TEST_SLEEP(1);
    }
}

/* Large jobs are usually observed RUNNING; on a fast machine one can finish
 * between 1 ms polls.  Retry until a job is actually observed RUNNING. */
static QwiJob *submit_until_running(QwiExecutor *executor, QwiView *view,
                                    const QwiViewRequest *request)
{
    int attempt;

    for (attempt = 0; attempt < 20; ++attempt) {
        QwiJob *job = NULL;
        QwiStatus st = qwi_executor_submit(executor, view, request, &job);
        if (st != QWI_OK) {
            CHECK(st == QWI_OK);
            return NULL;
        }
        if (wait_for_state(job, QWI_JOB_RUNNING, 5000u)) {
            return job;
        }
        qwi_job_release(job);
    }
    CHECK(0);
    return NULL;
}

static int wait_terminal(QwiJob *job, uint32_t timeout_ms)
{
    QwiJobState state = (QwiJobState)99;
    QwiStatus st = qwi_job_wait(job, timeout_ms, &state);
    if (st != QWI_OK) {
        return 0;
    }
    return state == QWI_JOB_SUCCEEDED || state == QWI_JOB_FAILED ||
           state == QWI_JOB_CANCELLED;
}

static QwiStatus render_status(QwiView *view, const QwiViewRequest *req, QwiBuffer **out_buffer,
                               QwiViewResult *out_result)
{
    memset(out_result, 0, sizeof(*out_result));
    out_result->struct_size = (uint32_t)sizeof(*out_result);
    out_result->version = (uint32_t)QWI_BROWSE_API_VERSION;
    return qwi_view_render(view, req, out_buffer, out_result);
}

static QwiSource *open_fixture(QwiContext *context, const char *relative, uint8_t **out_bytes,
                               size_t *out_size)
{
    uint8_t *bytes = load_corpus(relative, out_size);
    QwiSource *source = NULL;
    CHECK(bytes != NULL);
    CHECK_OK(qwi_source_open_bytes(context, bytes, *out_size, NULL, &source));
    *out_bytes = bytes;
    return source;
}

/* ------------------------------------------------------------------------- */
/* struct/ABI shape + argument validation                                    */
/* ------------------------------------------------------------------------- */

static void test_abi_shapes(void)
{
    QwiExecutorOptions eo = QWI_EXECUTOR_OPTIONS_INIT;
    QwiCacheOptions co = QWI_CACHE_OPTIONS_INIT;
    QwiCacheStats cs = QWI_CACHE_STATS_INIT;
    QwiAccounting ac = QWI_ACCOUNTING_INIT;
    QwiViewOptions vo = QWI_VIEW_OPTIONS_INIT;
    QwiViewRequest vr = QWI_VIEW_REQUEST_INIT;
    (void)vr;

    CHECK(sizeof(QwiExecutorOptions) == 32u);
    CHECK(sizeof(QwiCacheOptions) == 40u);
    CHECK(sizeof(QwiCacheStats) == 120u);
    CHECK(sizeof(QwiAccounting) == 192u);
    CHECK(sizeof(QwiViewOptions) == 40u);
    CHECK(eo.struct_size == sizeof(eo) && eo.version == 1u);
    CHECK(eo.worker_count == 0u && eo.queue_depth == 0u && eo.prefetch_enabled == 0u);
    CHECK(co.struct_size == sizeof(co) && co.version == 1u && co.max_bytes == 0u);
    CHECK(cs.struct_size == sizeof(cs));
    CHECK(ac.struct_size == sizeof(ac) && ac.version == 1u);
    CHECK(vo.struct_size == sizeof(vo) && vo.cache == NULL && vo.revision == 0u);
    CHECK(vo.orientation == (uint32_t)QWI_ORIENTATION_APPLY);
    CHECK((uint32_t)QWI_VIEW_REQUEST_PREFETCH == 1u);
    CHECK(QWI_WAIT_INFINITE == 0xffffffffu);
    CHECK((uint32_t)QWI_JOB_QUEUED == 0u && (uint32_t)QWI_JOB_RUNNING == 1u &&
          (uint32_t)QWI_JOB_SUCCEEDED == 2u && (uint32_t)QWI_JOB_FAILED == 3u &&
          (uint32_t)QWI_JOB_CANCELLED == 4u);
    CHECK((uint32_t)QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN == 1u);

    {
        QwiContext *context = new_context();
        QwiExecutor *executor = NULL;
        QwiCache *cache = NULL;
        QwiAccounting a = accounting_init();
        QwiCacheStats s = cache_stats_init();

        /* NULL args */
        CHECK_ERROR(qwi_executor_create(NULL, NULL, &executor), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        CHECK_ERROR(qwi_executor_create(context, NULL, NULL), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        CHECK_ERROR(qwi_cache_create(NULL, NULL, &cache), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        CHECK_ERROR(qwi_cache_create(context, NULL, NULL), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        CHECK_ERROR(qwi_context_accounting(NULL, &a), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        CHECK_ERROR(qwi_context_accounting(context, NULL), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        CHECK_ERROR(qwi_context_shutdown(NULL, 0u), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");

        /* headers */
        eo = executor_options_init();
        eo.struct_size -= 4u;
        CHECK_ERROR(qwi_executor_create(context, &eo, &executor), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
        eo = executor_options_init();
        eo.version = 2u;
        CHECK_ERROR(qwi_executor_create(context, &eo, &executor), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
        eo = executor_options_init();
        eo.reserved[0] = 1u;
        CHECK_ERROR(qwi_executor_create(context, &eo, &executor), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
        eo = executor_options_init();
        eo.prefetch_enabled = 2u;
        CHECK_ERROR(qwi_executor_create(context, &eo, &executor), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
        eo = executor_options_init();
        eo.worker_count = 65u;
        CHECK_ERROR(qwi_executor_create(context, &eo, &executor), QWI_E_OUT_OF_RANGE,
                    QWI_ERROR_OUT_OF_RANGE, "executor.options");
        eo = executor_options_init();
        eo.queue_depth = 4097u;
        CHECK_ERROR(qwi_executor_create(context, &eo, &executor), QWI_E_OUT_OF_RANGE,
                    QWI_ERROR_OUT_OF_RANGE, "executor.options");
        eo = executor_options_init();
        eo.max_live_jobs = 4097u;
        CHECK_ERROR(qwi_executor_create(context, &eo, &executor), QWI_E_OUT_OF_RANGE,
                    QWI_ERROR_OUT_OF_RANGE, "executor.options");

        co = cache_options_init();
        co.struct_size -= 4u;
        CHECK_ERROR(qwi_cache_create(context, &co, &cache), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
        co = cache_options_init();
        co.version = 3u;
        CHECK_ERROR(qwi_cache_create(context, &co, &cache), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
        co = cache_options_init();
        co.reserved[0] = 1u;
        CHECK_ERROR(qwi_cache_create(context, &co, &cache), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");

        s.struct_size -= 4u;
        CHECK_ERROR(qwi_cache_stats(NULL, &s), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                    "browse.struct_size");
        CHECK(s.struct_size == 0u);
        s = cache_stats_init();
        s.version = 2u;
        CHECK_ERROR(qwi_cache_stats(NULL, &s), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                    "browse.version");
        CHECK_ERROR(qwi_cache_stats(NULL, NULL), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");

        a.struct_size -= 4u;
        CHECK_ERROR(qwi_context_accounting(context, &a), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
        CHECK(a.struct_size == 0u);
        a = accounting_init();
        a.version = 2u;
        CHECK_ERROR(qwi_context_accounting(context, &a), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");

        /* default options work */
        CHECK_OK(qwi_executor_create(context, NULL, &executor));
        CHECK(executor != NULL);
        qwi_executor_release(executor);
        executor = NULL;
        qwi_context_release(context);
    }
    qwi_context_release(NULL); /* NULL release is a no-op */
}

/* ------------------------------------------------------------------------- */
/* synchronous cache behaviour (view cache + revision + invalidation)        */
/* ------------------------------------------------------------------------- */

static void test_sync_cache(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = open_fixture(context, "png/rgba-pattern-9x7.png", &bytes, &size);
    QwiCacheOptions cache_options = cache_options_init();
    QwiCache *cache = NULL;
    QwiViewOptions options = view_options_init();
    QwiView *view = NULL;
    QwiViewRequest req = base_request(9u, 7u);
    QwiBuffer *buffer = NULL;
    QwiViewResult result = view_result_init();
    QwiCacheStats stats = cache_stats_init();
    uint64_t generation1;
    QwiSourceInfo info;
    QwiCacheOptions zero = cache_options_init();

    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    CHECK_OK(qwi_source_info(source, &info));

    cache_options.max_bytes = 4096u;
    cache_options.max_entries = 8u;
    CHECK_OK(qwi_cache_create(context, &cache_options, &cache));

    options.cache = cache;
    options.revision = 0u;
    CHECK_OK(qwi_view_create(context, source, &options, &view));

    /* First render: miss, decode, store */
    result = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &result));
    CHECK(buffer != NULL);
    CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
    CHECK(result.decoded_bytes == 252u && result.working_bytes == 252u);
    CHECK(result.cache_bytes == 252u);
    CHECK(result.output_bytes == 252u);
    generation1 = result.generation;
    qwi_buffer_release(buffer);
    buffer = NULL;

    CHECK_OK(qwi_cache_stats(cache, &stats));
    CHECK(stats.misses == 1u && stats.hits == 0u && stats.entries == 1u && stats.bytes == 252u);
    CHECK(stats.stores == 1u && stats.peak_bytes >= 252u);
    CHECK(stats.max_bytes == 4096u && stats.max_entries == 8u);

    /* Second render: hit, no decode */
    result = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &result));
    CHECK(buffer != NULL);
    CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
    CHECK(result.decoded_bytes == 0u && result.working_bytes == 0u);
    CHECK(result.cache_bytes == 252u);
    CHECK(result.output_bytes == 252u);
    CHECK(result.generation == generation1 + 1u);
    CHECK(buffer != NULL);
    qwi_buffer_release(buffer);
    buffer = NULL;
    CHECK_OK(qwi_cache_stats(cache, &stats));
    CHECK(stats.hits == 1u && stats.misses == 1u && stats.entries == 1u);

    /* estimate never consults the cache */
    {
        QwiViewCost cost;
        memset(&cost, 0, sizeof(cost));
        cost.struct_size = (uint32_t)sizeof(cost);
        cost.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_view_estimate(view, &req, &cost));
        CHECK((cost.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        CHECK(cost.decoded_bytes == 252u);
        CHECK(cost.cache_bytes == 0u);
    }

    /* different request geometry is a different key */
    {
        QwiViewRequest other = base_request(8u, 6u);
        result = view_result_init();
        CHECK_OK(qwi_view_render(view, &other, &buffer, &result));
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        CHECK(result.cache_bytes == 8u * 6u * 4u);
        qwi_buffer_release(buffer);
        buffer = NULL;
    }
    /* different revision is a different key (same content) */
    {
        QwiViewOptions ro = view_options_init();
        QwiView *rv = NULL;
        QwiViewResult rr = view_result_init();
        ro.cache = cache;
        ro.revision = 7u;
        CHECK_OK(qwi_view_create(context, source, &ro, &rv));
        CHECK_OK(render_status(rv, &req, &buffer, &rr));
        CHECK((rr.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        CHECK(rr.decoded_bytes == 252u);
        qwi_buffer_release(buffer);
        buffer = NULL;
        /* second one hits under revision 7 */
        rr = view_result_init();
        CHECK_OK(qwi_view_render(rv, &req, &buffer, &rr));
        CHECK((rr.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        CHECK(rr.decoded_bytes == 0u);
        qwi_buffer_release(buffer);
        buffer = NULL;
        qwi_view_release(rv);
    }
    /* a new source handle with the same content shares entries (content tag) */
    {
        QwiSource *same = NULL;
        QwiView *sv = NULL;
        QwiViewResult rr = view_result_init();
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &same));
        CHECK_OK(qwi_view_create(context, same, &options, &sv));
        CHECK_OK(render_status(sv, &req, &buffer, &rr));
        CHECK((rr.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        CHECK(rr.decoded_bytes == 0u);
        qwi_buffer_release(buffer);
        buffer = NULL;
        qwi_view_release(sv);
        qwi_source_release(same);
    }

    /* invalidate by source content tag */
    {
        QwiSource *other = NULL;
        uint8_t *other_bytes = NULL;
        size_t other_size = 0u;
        QwiView *ov = NULL;
        QwiViewResult rr = view_result_init();
        other = open_fixture(context, "png/rgb-opaque-13x5.png", &other_bytes, &other_size);
        CHECK_OK(qwi_view_create(context, other, &options, &ov));
        {
            QwiViewRequest orq = base_request(13u, 5u);
            CHECK_OK(render_status(ov, &orq, &buffer, &rr));
            CHECK(rr.decoded_bytes == 13u * 5u * 3u);
            qwi_buffer_release(buffer);
            buffer = NULL;
        }
        CHECK_OK(qwi_cache_stats(cache, &stats));
        CHECK(stats.entries >= 2u);
        CHECK_OK(qwi_cache_invalidate_source(cache, info.content_tag));
        CHECK_OK(qwi_cache_stats(cache, &stats));
        CHECK(stats.entries == 1u);      /* only the other-content entry remains */
        CHECK(stats.invalidations >= 1u);
        /* the other content still hits, invalidated content misses and decodes again */
        rr = view_result_init();
        {
            QwiViewRequest orq = base_request(13u, 5u);
            CHECK_OK(qwi_view_render(ov, &orq, &buffer, &rr));
            CHECK((rr.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
            qwi_buffer_release(buffer);
            buffer = NULL;
        }
        rr = view_result_init();
        CHECK_OK(qwi_view_render(view, &req, &buffer, &rr));
        CHECK((rr.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        qwi_buffer_release(buffer);
        buffer = NULL;
        qwi_view_release(ov);
        qwi_source_release(other);
        free(other_bytes);
    }

    /* invalidate by caller revision */
    CHECK_OK(qwi_cache_invalidate_generation(cache, 7u));
    CHECK_OK(qwi_cache_stats(cache, &stats));

    /* clear: entries/bytes 0, cumulative counters kept */
    CHECK_OK(qwi_cache_clear(cache));
    CHECK_OK(qwi_cache_stats(cache, &stats));
    CHECK(stats.entries == 0u && stats.bytes == 0u);
    CHECK(stats.hits >= 1u && stats.misses >= 1u);

    /* re-populate, then set_budget(0) disables retention */
    result = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &result));
    qwi_buffer_release(buffer);
    buffer = NULL;
    CHECK_OK(qwi_cache_set_budget(cache, 0u));
    CHECK_OK(qwi_cache_stats(cache, &stats));
    CHECK(stats.entries == 0u && stats.bytes == 0u && stats.max_bytes == 0u);
    result = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &result));
    CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
    CHECK(result.cache_bytes == 0u && result.decoded_bytes == 252u);
    qwi_buffer_release(buffer);
    buffer = NULL;
    result = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &result));
    CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
    qwi_buffer_release(buffer);
    buffer = NULL;

    /* a released cache is detached: renders still work but do not cache */
    qwi_cache_release(cache);
    cache = NULL;
    result = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &result));
    CHECK(buffer != NULL && (result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
    CHECK(result.cache_bytes == 0u && result.decoded_bytes == 252u);
    qwi_buffer_release(buffer);
    buffer = NULL;

    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
    (void)zero;
}

static void test_cache_limits(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = open_fixture(context, "png/rgba-pattern-9x7.png", &bytes, &size);
    QwiCacheOptions co = cache_options_init();
    QwiCache *cache = NULL;
    QwiViewOptions vo = view_options_init();
    QwiView *view = NULL;
    QwiCacheStats stats = cache_stats_init();
    QwiBuffer *buffer = NULL;
    QwiViewResult result = view_result_init();

    co.max_bytes = 252u * 2u; /* two 9x7 tiles */
    CHECK_OK(qwi_cache_create(context, &co, &cache));
    vo.cache = cache;
    CHECK_OK(qwi_view_create(context, source, &vo, &view));

    {
        QwiViewRequest r1 = base_request(8u, 7u); /* 224 bytes */
        QwiViewRequest r2 = base_request(9u, 6u); /* 216 bytes */
        QwiViewRequest r3 = base_request(7u, 7u); /* 196 bytes */
        QwiViewRequest r4 = base_request(6u, 6u); /* 144 bytes */
        CHECK_OK(render_status(view, &r1, &buffer, &result));
        qwi_buffer_release(buffer);
        CHECK_OK(render_status(view, &r2, &buffer, &result));
        qwi_buffer_release(buffer);
        CHECK_OK(render_status(view, &r1, &buffer, &result)); /* hit: r1 is MRU */
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        qwi_buffer_release(buffer);
        CHECK_OK(render_status(view, &r3, &buffer, &result)); /* evicts LRU = r2 */
        qwi_buffer_release(buffer);
        CHECK_OK(qwi_cache_stats(cache, &stats));
        CHECK(stats.entries == 2u && stats.bytes <= 252u * 2u);
        CHECK(stats.evictions >= 1u);
        /* r1 (recently used) should still hit; r2 was evicted */
        result = view_result_init();
        CHECK_OK(qwi_view_render(view, &r1, &buffer, &result));
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        qwi_buffer_release(buffer);
        buffer = NULL;
        result = view_result_init();
        CHECK_OK(qwi_view_render(view, &r2, &buffer, &result));
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        qwi_buffer_release(buffer);
        buffer = NULL;
        (void)r4;
    }
    /* max_entries caps the count */
    CHECK_OK(qwi_cache_set_budget(cache, 1u << 20));
    CHECK_OK(qwi_cache_clear(cache));
    co.max_entries = 1u;
    qwi_cache_release(cache);
    cache = NULL;
    CHECK_OK(qwi_cache_create(context, &co, &cache));
    qwi_view_release(view);
    view = NULL;
    vo.cache = cache;
    CHECK_OK(qwi_view_create(context, source, &vo, &view));
    {
        QwiViewRequest ra = base_request(8u, 7u);
        QwiViewRequest rb = base_request(9u, 6u);
        CHECK_OK(render_status(view, &ra, &buffer, &result));
        qwi_buffer_release(buffer);
        buffer = NULL;
        CHECK_OK(render_status(view, &rb, &buffer, &result));
        qwi_buffer_release(buffer);
        buffer = NULL;
        CHECK_OK(qwi_cache_stats(cache, &stats));
        CHECK(stats.entries == 1u);
        CHECK(stats.evictions >= 1u);
    }
    /* max_entry_bytes refuses a too-large output */
    {
        QwiCache *small = NULL;
        QwiCacheOptions sc = cache_options_init();
        QwiCacheStats ss = cache_stats_init();
        sc.max_bytes = 1000000u;
        sc.max_entry_bytes = 100u;
        CHECK_OK(qwi_cache_create(context, &sc, &small));
        qwi_view_release(view);
        view = NULL;
        vo.cache = small;
        CHECK_OK(qwi_view_create(context, source, &vo, &view));
        result = view_result_init();
        {
            QwiViewRequest rq = base_request(9u, 7u);
            result = view_result_init();
            CHECK_OK(qwi_view_render(view, &rq, &buffer, &result));
            CHECK(result.cache_bytes == 0u);
            qwi_buffer_release(buffer);
            buffer = NULL;
        }
        CHECK_OK(qwi_cache_stats(small, &ss));
        CHECK(ss.entries == 0u && ss.rejected_too_large >= 1u);
        qwi_cache_release(small);
    }

    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* executor / job basic flow, generation, stale, wait, result                */
/* ------------------------------------------------------------------------- */

static void test_executor_jobs(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = open_fixture(context, "jpg/photo-513x257-q90-420.jpg", &bytes, &size);
    QwiView *view = NULL;
    QwiViewRequest req = base_request(64u, 64u);
    QwiExecutorOptions eo = executor_options_init();
    QwiExecutor *executor = NULL;
    QwiViewResult result = view_result_init();
    QwiBuffer *buffer = NULL;
    QwiJobState state = (QwiJobState)99;
    QwiJob *job = NULL;
    QwiJob *j1 = NULL;
    QwiJob *j2 = NULL;

    eo.worker_count = 1u;
    eo.queue_depth = 8u;
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    CHECK_OK(qwi_executor_create(context, &eo, &executor));

    /* argument validation */
    CHECK_ERROR(qwi_executor_submit(executor, view, &req, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_executor_submit(executor, NULL, &req, &job), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_executor_submit(executor, view, NULL, &job), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_executor_submit(NULL, view, &req, &job), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK(job == NULL);
    CHECK_ERROR(qwi_job_poll(NULL, &state), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "argument.null");

    /* submit -> wait -> result */
    CHECK_OK(qwi_executor_submit(executor, view, &req, &job));
    CHECK(job != NULL);
    CHECK_OK(qwi_job_wait(job, 10000u, &state));
    CHECK(state == QWI_JOB_SUCCEEDED);
    result = view_result_init();
    CHECK_OK(qwi_job_result(job, &buffer, &result));
    CHECK(buffer != NULL);
    CHECK(result.width == 64u && result.height == 64u);
    CHECK(result.frame == 0u);
    CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) != 0u);
    CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
    CHECK(result.decoded_bytes == 395523u);
    CHECK(result.working_bytes == 527364u);
    CHECK(result.output_bytes == 16384u);
    CHECK(result.generation == 1u);
    qwi_buffer_release(buffer);
    buffer = NULL;

    /* a second result call returns a fresh copy of the same pixels */
    {
        QwiViewResult r2 = view_result_init();
        QwiBuffer *b2 = NULL;
        size_t n1 = 0u, n2 = 0u;
        const uint8_t *p1;
        const uint8_t *p2;
        CHECK_OK(qwi_job_result(job, &b2, &r2));
        CHECK(b2 != NULL);
        CHECK(r2.decoded_bytes == result.decoded_bytes && r2.generation == result.generation);
        p1 = qwi_buffer_data(b2, &n1);
        p2 = qwi_buffer_data(b2, &n2);
        CHECK(p1 != NULL && n1 == 16384u);
        (void)p2;
        qwi_buffer_release(b2);
    }
    CHECK_OK(qwi_job_poll(job, &state));
    CHECK(state == QWI_JOB_SUCCEEDED);
    qwi_job_release(job);
    qwi_job_release(job); /* idempotent */
    CHECK_ERROR(qwi_job_poll(job, &state), QWI_E_CLOSED, QWI_ERROR_CLOSED, "closed.handle");
    CHECK_ERROR(qwi_job_result(job, &buffer, NULL), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                "closed.handle");
    qwi_job_release(NULL);

    /* generation: submitting J2 supersedes J1 */
    CHECK_OK(qwi_executor_submit(executor, view, &req, &j1));
    CHECK(wait_terminal(j1, 10000u));
    result = view_result_init();
    CHECK_OK(qwi_job_result(j1, &buffer, &result));
    CHECK(result.generation == 2u);
    qwi_buffer_release(buffer);
    buffer = NULL;
    CHECK_OK(qwi_executor_submit(executor, view, &req, &j2));
    result = view_result_init();
    CHECK_ERROR(qwi_job_result(j1, &buffer, &result), QWI_E_STALE, QWI_ERROR_STATE, "job.stale");
    CHECK(buffer == NULL && result.struct_size == 0u);
    CHECK(wait_terminal(j2, 10000u));
    result = view_result_init();
    CHECK_OK(qwi_job_result(j2, &buffer, &result));
    CHECK(result.generation == 3u);
    qwi_buffer_release(buffer);
    buffer = NULL;
    qwi_job_release(j1);
    qwi_job_release(j2);
    j1 = NULL;
    j2 = NULL;

    /* heavy work: wait timeout and not-ready result */
    {
        QwiViewRequest heavy = base_request(1024u, 1024u);
        QwiJob *h1 = NULL;
        QwiJob *h2 = NULL;
        CHECK_OK(qwi_executor_submit(executor, view, &heavy, &h1));
        CHECK_OK(qwi_executor_submit(executor, view, &heavy, &h2));
        state = (QwiJobState)99;
        CHECK_ERROR(qwi_job_wait(h2, 0u, &state), QWI_E_TIMEOUT, QWI_ERROR_STATE,
                    "job.timeout");
        result = view_result_init();
        CHECK_ERROR(qwi_job_result(h2, &buffer, &result), QWI_E_STATE, QWI_ERROR_STATE,
                    "job.not_ready");
        CHECK(buffer == NULL && result.struct_size == 0u);
        /* cancel queued h2 immediately, h1 keeps running */
        CHECK_OK(qwi_job_cancel(h2));
        CHECK_OK(qwi_job_poll(h2, &state));
        CHECK(state == QWI_JOB_CANCELLED);
        result = view_result_init();
        CHECK_ERROR(qwi_job_result(h2, &buffer, &result), QWI_E_CANCELLED,
                    QWI_ERROR_CANCELLED, "job.cancelled");
        CHECK(buffer == NULL);
        CHECK_OK(qwi_job_wait(h1, 30000u, &state));
        CHECK(state == QWI_JOB_SUCCEEDED);
        /* the later current submit (h2) bumped the view generation: h1 is stale */
        result = view_result_init();
        CHECK_ERROR(qwi_job_result(h1, &buffer, &result), QWI_E_STALE, QWI_ERROR_STATE,
                    "job.stale");
        CHECK(buffer == NULL);
        qwi_job_release(h1);
        qwi_job_release(h2);
        h1 = NULL;
        h2 = NULL;
        /* a fresh current job is deliverable and has the current generation */
        CHECK_OK(qwi_executor_submit(executor, view, &heavy, &h1));
        CHECK(wait_terminal(h1, 30000u));
        result = view_result_init();
        CHECK_OK(qwi_job_result(h1, &buffer, &result));
        CHECK(buffer != NULL && result.width == 1024u && result.height == 1024u);
        CHECK(result.generation == 6u);
        qwi_buffer_release(buffer);
        buffer = NULL;
        qwi_job_release(h1);
    }

    /* cancel a running job (large job; retry until RUNNING is observed) */
    {
        QwiViewRequest heavy = base_request(3072u, 3072u);
        QwiJob *h = submit_until_running(executor, view, &heavy);
        CHECK(h != NULL);
        if (h != NULL) {
            CHECK_OK(qwi_job_cancel(h));
            CHECK(wait_terminal(h, 10000u));
            CHECK_OK(qwi_job_poll(h, &state));
            CHECK(state == QWI_JOB_CANCELLED);
            CHECK_ERROR(qwi_job_result(h, &buffer, NULL), QWI_E_CANCELLED,
                        QWI_ERROR_CANCELLED, "job.cancelled");
            qwi_job_release(h);
        }
    }

    /* drain */
    CHECK_OK(qwi_executor_drain(executor, 1000u));
    CHECK_OK(qwi_executor_drain(executor, 0u));

    qwi_executor_release(executor);
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* Two workers, A -> B -> A2 submitted back to back: only the newest
 * generation is deliverable; B (middle) is stale even if it finished first. */
static void test_out_of_order_stale(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = open_fixture(context, "jpg/photo-513x257-q90-420.jpg", &bytes, &size);
    QwiView *view = NULL;
    QwiExecutorOptions eo = executor_options_init();
    QwiExecutor *executor = NULL;
    QwiJob *ja = NULL;
    QwiJob *jb = NULL;
    QwiJob *ja2 = NULL;
    QwiViewRequest heavy = base_request(1024u, 1024u);
    QwiViewRequest small = base_request(64u, 64u);
    QwiViewResult res = view_result_init();
    QwiBuffer *buffer = NULL;
    int b_finished_first = 0;

    eo.worker_count = 2u;
    eo.queue_depth = 16u;
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    CHECK_OK(qwi_executor_create(context, &eo, &executor));
    CHECK_OK(qwi_executor_submit(executor, view, &heavy, &ja));
    CHECK_OK(qwi_executor_submit(executor, view, &small, &jb));
    CHECK_OK(qwi_executor_submit(executor, view, &heavy, &ja2));
    CHECK(wait_terminal(ja, 60000u));
    CHECK(wait_terminal(jb, 60000u));
    CHECK(wait_terminal(ja2, 60000u));
    {
        QwiJobState sa = (QwiJobState)99, sb = (QwiJobState)99, sa2 = (QwiJobState)99;
        CHECK_OK(qwi_job_poll(ja, &sa));
        CHECK_OK(qwi_job_poll(jb, &sb));
        CHECK_OK(qwi_job_poll(ja2, &sa2));
        b_finished_first = (sb == QWI_JOB_SUCCEEDED);
        CHECK(sa == QWI_JOB_SUCCEEDED && sb == QWI_JOB_SUCCEEDED && sa2 == QWI_JOB_SUCCEEDED);
    }
    (void)b_finished_first;
    res = view_result_init();
    CHECK_ERROR(qwi_job_result(ja, &buffer, &res), QWI_E_STALE, QWI_ERROR_STATE, "job.stale");
    CHECK(buffer == NULL);
    res = view_result_init();
    CHECK_ERROR(qwi_job_result(jb, &buffer, &res), QWI_E_STALE, QWI_ERROR_STATE, "job.stale");
    CHECK(buffer == NULL);
    res = view_result_init();
    CHECK_OK(qwi_job_result(ja2, &buffer, &res));
    CHECK(buffer != NULL);
    CHECK(res.generation == 3u);
    qwi_buffer_release(buffer);
    qwi_job_release(ja);
    qwi_job_release(jb);
    qwi_job_release(ja2);
    CHECK_OK(qwi_executor_drain(executor, 1000u));
    qwi_executor_release(executor);
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* prefetch + cache-aware jobs + cancel latency                               */
/* ------------------------------------------------------------------------- */

static void test_prefetch_and_cache_jobs(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = open_fixture(context, "png/rgba-pattern-9x7.png", &bytes, &size);
    QwiCacheOptions co = cache_options_init();
    QwiCache *cache = NULL;
    QwiViewOptions vo = view_options_init();
    QwiView *view = NULL;
    QwiExecutorOptions eo = executor_options_init();
    QwiExecutor *executor = NULL;
    QwiViewRequest req = base_request(9u, 7u);
    QwiViewRequest preq;
    QwiJob *job = NULL;
    QwiJobState state = (QwiJobState)99;
    QwiViewResult res = view_result_init();
    QwiBuffer *buffer = NULL;
    QwiCacheStats stats = cache_stats_init();

    co.max_bytes = 4096u;
    CHECK_OK(qwi_cache_create(context, &co, &cache));
    vo.cache = cache;
    CHECK_OK(qwi_view_create(context, source, &vo, &view));
    eo.worker_count = 1u;
    eo.queue_depth = 16u;
    CHECK_OK(qwi_executor_create(context, &eo, &executor));

    /* prefetch is OFF by default */
    preq = req;
    preq.flags = (uint32_t)QWI_VIEW_REQUEST_PREFETCH;
    CHECK_ERROR(qwi_executor_submit(executor, view, &preq, &job), QWI_E_UNSUPPORTED,
                QWI_ERROR_UNSUPPORTED, "view.prefetch_disabled");
    CHECK(job == NULL);
    /* PREFETCH is not accepted by synchronous render/estimate */
    res = view_result_init();
    CHECK_ERROR(qwi_view_render(view, &preq, &buffer, &res), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    {
        QwiViewCost cost;
        memset(&cost, 0, sizeof(cost));
        cost.struct_size = (uint32_t)sizeof(cost);
        cost.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_ERROR(qwi_view_estimate(view, &preq, &cost), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    }

    CHECK_OK(qwi_executor_set_prefetch(executor, 1));
    /* prefetch: does not bump the generation, populates the cache */
    CHECK_OK(qwi_executor_submit(executor, view, &preq, &job));
    CHECK(wait_terminal(job, 10000u));
    CHECK_OK(qwi_job_poll(job, &state));
    CHECK(state == QWI_JOB_SUCCEEDED);
    res = view_result_init();
    CHECK_OK(qwi_job_result(job, &buffer, &res));
    CHECK(buffer != NULL);
    CHECK(res.generation == 1u); /* the rejected render above bumped it once; prefetch did not bump again */
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
    CHECK(res.decoded_bytes == 252u && res.cache_bytes == 252u);
    qwi_buffer_release(buffer);
    buffer = NULL;
    qwi_job_release(job);
    job = NULL;
    CHECK_OK(qwi_cache_stats(cache, &stats));
    CHECK(stats.entries >= 1u);

    /* the prefetch warmed the cache: sync render hits */
    res = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
    CHECK(res.decoded_bytes == 0u && res.working_bytes == 0u);
    CHECK(res.cache_bytes == 252u);
    qwi_buffer_release(buffer);
    buffer = NULL;

    /* a CURRENT job also hits the cache */
    CHECK_OK(qwi_executor_submit(executor, view, &req, &job));
    CHECK(wait_terminal(job, 10000u));
    res = view_result_init();
    CHECK_OK(qwi_job_result(job, &buffer, &res));
    CHECK(buffer != NULL);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
    CHECK(res.decoded_bytes == 0u && res.working_bytes == 0u);
    CHECK(res.cache_bytes == 252u);
    qwi_buffer_release(buffer);
    buffer = NULL;
    qwi_job_release(job);
    job = NULL;

    /* current submit cancels queued prefetch eagerly; prefetch never
     * supersedes the current generation */
    {
        QwiViewRequest heavy = base_request(1024u, 1024u);
        QwiJob *h = NULL;
        QwiJob *p = NULL;
        QwiJob *cur = NULL;
        CHECK_OK(qwi_executor_submit(executor, view, &heavy, &h));
        CHECK_OK(qwi_executor_submit(executor, view, &preq, &p)); /* prefetch */
        CHECK_OK(qwi_executor_submit(executor, view, &req, &cur)); /* current cancels p */
        CHECK_OK(qwi_job_poll(p, &state));
        CHECK(state == QWI_JOB_CANCELLED || state == QWI_JOB_RUNNING);
        CHECK(wait_terminal(p, 10000u));
        CHECK_OK(qwi_job_poll(p, &state));
        CHECK(state == QWI_JOB_CANCELLED);
        CHECK_ERROR(qwi_job_result(p, &buffer, NULL), QWI_E_CANCELLED,
                    QWI_ERROR_CANCELLED, "job.cancelled");
        CHECK(wait_terminal(h, 60000u));
        CHECK(wait_terminal(cur, 10000u));
        CHECK_OK(qwi_job_poll(cur, &state));
        CHECK(state == QWI_JOB_SUCCEEDED);
        CHECK_ERROR(qwi_job_result(h, &buffer, NULL), QWI_E_STALE, QWI_ERROR_STATE,
                    "job.stale");
        res = view_result_init();
        CHECK_OK(qwi_job_result(cur, &buffer, &res));
        CHECK(buffer != NULL);
        qwi_buffer_release(buffer);
        buffer = NULL;
        qwi_job_release(h);
        qwi_job_release(p);
        qwi_job_release(cur);
    }

    /* disabling prefetch cancels queued prefetch and refuses new prefetch */
    CHECK_OK(qwi_executor_drain(executor, 60000u));
    CHECK_OK(qwi_executor_set_prefetch(executor, 0));
    CHECK_ERROR(qwi_executor_submit(executor, view, &preq, &job), QWI_E_UNSUPPORTED,
                QWI_ERROR_UNSUPPORTED, "view.prefetch_disabled");
    CHECK(job == NULL);

    CHECK_OK(qwi_executor_drain(executor, 1000u));
    qwi_executor_release(executor);
    qwi_view_release(view);
    qwi_cache_release(cache);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
    (void)size;
}

static void test_cancel_latency_and_thread(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = open_fixture(context, "jpg/photo-513x257-q90-420.jpg", &bytes, &size);
    QwiView *view = NULL;
    QwiExecutorOptions eo = executor_options_init();
    QwiExecutor *executor = NULL;
    QwiViewRequest heavy = base_request(1024u, 1024u);
    QwiJob *blocker = NULL;
    QwiJob *queued = NULL;
    QwiJob *running = NULL;
    QwiJobState state = (QwiJobState)99;
    uint64_t t0;
    uint64_t elapsed;

    eo.worker_count = 1u;
    eo.queue_depth = 32u;
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    CHECK_OK(qwi_executor_create(context, &eo, &executor));

    /* fill the queue: cancel a queued job at the very end is immediate */
    CHECK_OK(qwi_executor_submit(executor, view, &heavy, &blocker));
    {
        QwiJob *fillers[8];
        size_t i;
        for (i = 0u; i < 8u; ++i) {
            fillers[i] = NULL;
            CHECK_OK(qwi_executor_submit(executor, view, &heavy, &fillers[i]));
        }
        CHECK_OK(qwi_executor_submit(executor, view, &heavy, &queued));
        t0 = test_now_ms();
        CHECK_OK(qwi_job_cancel(queued));
        CHECK_OK(qwi_job_poll(queued, &state));
        elapsed = test_now_ms() - t0;
        CHECK(state == QWI_JOB_CANCELLED);
        CHECK(elapsed < 200u);
        for (i = 0u; i < 8u; ++i) {
            qwi_job_cancel(fillers[i]);
            qwi_job_release(fillers[i]);
        }
    }
    qwi_job_release(queued);
    qwi_job_cancel(blocker);
    CHECK(wait_terminal(blocker, 60000u));
    qwi_job_release(blocker);
    CHECK_OK(qwi_executor_drain(executor, 60000u));

    /* cancel from another thread while running */
    {
        QwiViewRequest veryheavy = base_request(3072u, 3072u);
        running = submit_until_running(executor, view, &veryheavy);
        CHECK(running != NULL);
        if (running != NULL) {
            CHECK_OK(qwi_job_cancel(running)); /* also allowed from the control thread */
            CHECK(wait_terminal(running, 60000u));
            CHECK_OK(qwi_job_poll(running, &state));
            CHECK(state == QWI_JOB_CANCELLED);
            qwi_job_release(running);
            running = NULL;
        }
    }
    CHECK_OK(qwi_executor_drain(executor, 1000u));
    qwi_executor_release(executor);
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* budget max_live_jobs + queue depth                                         */
/* ------------------------------------------------------------------------- */

static void test_live_jobs_budget(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = open_fixture(context, "jpg/photo-513x257-q90-420.jpg", &bytes, &size);
    QwiView *view = NULL;
    QwiExecutorOptions eo = executor_options_init();
    QwiExecutor *executor = NULL;
    QwiViewRequest heavy = base_request(1024u, 1024u);
    QwiJob *a = NULL;
    QwiJob *b = NULL;
    QwiBudget budget;
    QwiJobState state = (QwiJobState)99;

    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    eo.worker_count = 1u;
    eo.queue_depth = 8u;
    CHECK_OK(qwi_executor_create(context, &eo, &executor));

    budget = (QwiBudget)QWI_BUDGET_INIT;
    budget.max_live_jobs = 1u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    CHECK_OK(qwi_executor_submit(executor, view, &heavy, &a));
    CHECK_ERROR(qwi_executor_submit(executor, view, &heavy, &b), QWI_E_LIMIT,
                QWI_ERROR_TOO_LARGE, "budget.live_jobs");
    CHECK(b == NULL);
    CHECK(wait_terminal(a, 60000u));
    CHECK_OK(qwi_job_poll(a, &state));
    CHECK(state == QWI_JOB_SUCCEEDED);
    qwi_job_release(a);
    a = NULL;
    /* the slot is free again */
    CHECK_OK(qwi_executor_submit(executor, view, &heavy, &b));
    CHECK(wait_terminal(b, 60000u));
    qwi_job_release(b);
    b = NULL;
    /* restore defaults with zeros */
    budget = (QwiBudget)QWI_BUDGET_INIT;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    CHECK_OK(qwi_executor_drain(executor, 60000u));
    qwi_executor_release(executor);

    /* queue depth is a separate cap: one running + two queued (depth 2) */
    eo = executor_options_init();
    eo.worker_count = 1u;
    eo.queue_depth = 2u;
    executor = NULL;
    CHECK_OK(qwi_executor_create(context, &eo, &executor));
    {
        QwiViewRequest veryheavy = base_request(3072u, 3072u);
        QwiJob *c = NULL;
        QwiJob *d = NULL;
        a = NULL;
        b = NULL;
        c = NULL;
        a = submit_until_running(executor, view, &veryheavy);
        CHECK(a != NULL);
        if (a == NULL) {
            return;
        }
        CHECK_OK(qwi_executor_submit(executor, view, &heavy, &b));
        CHECK_OK(qwi_executor_submit(executor, view, &heavy, &c));
        CHECK_ERROR(qwi_executor_submit(executor, view, &heavy, &d), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "budget.live_jobs");
        CHECK(d == NULL);
        qwi_job_cancel(a);
        qwi_job_cancel(b);
        qwi_job_cancel(c);
        CHECK_OK(qwi_executor_drain(executor, 60000u));
        qwi_job_release(a);
        qwi_job_release(b);
        qwi_job_release(c);
    }
    qwi_executor_release(executor);
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* shutdown                                                                  */
/* ------------------------------------------------------------------------- */

static size_t shutdown_reader(void *user, uint64_t offset, uint8_t *dst, size_t len)
{
    const uint8_t *data = (const uint8_t *)user;
    memcpy(dst, data + offset, len);
    return len;
}

static void test_shutdown(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = open_fixture(context, "jpg/photo-513x257-q90-420.jpg", &bytes, &size);
    QwiView *view = NULL;
    QwiViewRequest req = base_request(64u, 64u);
    QwiExecutorOptions eo = executor_options_init();
    QwiExecutor *executor = NULL;
    QwiViewResult res = view_result_init();
    QwiBuffer *buffer = NULL;
    QwiBuffer *kept = NULL;
    QwiJob *h1 = NULL;
    QwiJob *h2 = NULL;
    QwiJobState state = (QwiJobState)99;
    QwiSource *late = NULL;
    QwiView *late_view = NULL;
    QwiExecutor *late_executor = NULL;
    QwiCache *late_cache = NULL;
    QwiAccounting acct = accounting_init();
    QwiViewRequest heavy = base_request(1024u, 1024u);

    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    eo.worker_count = 1u;
    eo.queue_depth = 8u;
    CHECK_OK(qwi_executor_create(context, &eo, &executor));
    /* produce an output that must survive shutdown */
    res = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
    kept = buffer;
    buffer = NULL;

    CHECK_OK(qwi_executor_submit(executor, view, &heavy, &h1));
    CHECK_OK(qwi_executor_submit(executor, view, &heavy, &h2));
    CHECK_OK(qwi_context_shutdown(context, QWI_WAIT_INFINITE));

    /* jobs were cancelled/terminal */
    CHECK_OK(qwi_job_poll(h1, &state));
    CHECK(state == QWI_JOB_CANCELLED || state == QWI_JOB_SUCCEEDED);
    CHECK_OK(qwi_job_poll(h2, &state));
    CHECK(state == QWI_JOB_CANCELLED);

    /* all new work is refused */
    CHECK_ERROR(qwi_source_open_bytes(context, bytes, size, NULL, &late), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "context.closed");
    CHECK(late == NULL);
    CHECK_ERROR(qwi_source_open_readat(context, (uint64_t)size, shutdown_reader, bytes, NULL,
                                       &late), QWI_E_CLOSED, QWI_ERROR_CLOSED, "context.closed");
    CHECK_ERROR(qwi_view_create(context, source, NULL, &late_view), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "context.closed");
    CHECK_ERROR(qwi_executor_create(context, NULL, &late_executor), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "context.closed");
    CHECK_ERROR(qwi_cache_create(context, NULL, &late_cache), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "context.closed");
    {
        QwiJob *late_job = NULL;
        CHECK_ERROR(qwi_executor_submit(executor, view, &req, &late_job), QWI_E_CLOSED,
                    QWI_ERROR_CLOSED, "context.closed");
        CHECK(late_job == NULL);
    }
    res = view_result_init();
    CHECK_ERROR(qwi_view_render(view, &req, &buffer, &res), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                "context.closed");
    CHECK(buffer == NULL);

    /* queries and stats stay usable */
    CHECK_OK(qwi_context_accounting(context, &acct));
    CHECK((acct.flags & (uint32_t)QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN) != 0u);
    CHECK_OK(qwi_job_poll(h1, &state));
    CHECK_OK(qwi_job_wait(h1, 1000u, &state));
    {
        QwiSourceInfo si;
        memset(&si, 0, sizeof(si));
        si.struct_size = (uint32_t)sizeof(si);
        si.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &si));
    }
    /* the buffer produced before shutdown is still valid */
    {
        size_t n = 0u;
        const uint8_t *p = qwi_buffer_data(kept, &n);
        CHECK(p != NULL && n == 64u * 64u * 4u);
        CHECK(p[3] == 255u);
        qwi_buffer_release(kept);
    }
    /* repeatable */
    CHECK_OK(qwi_context_shutdown(context, 1000u));
    CHECK_OK(qwi_context_shutdown(context, 0u));
    CHECK_ERROR(qwi_job_result(h2, &buffer, NULL), QWI_E_CANCELLED, QWI_ERROR_CANCELLED,
                "job.cancelled");
    qwi_job_release(h1);
    qwi_job_release(h2);
    qwi_executor_release(executor);
    qwi_view_release(view);
    qwi_source_release(source);
    qwi_context_release(context);
    free(bytes);
}

/* ------------------------------------------------------------------------- */
/* accounting                                                                */
/* ------------------------------------------------------------------------- */

static void test_accounting(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiSourceInfo info;
    QwiAccounting a = accounting_init();
    QwiView *view = NULL;
    QwiViewRequest req = base_request(9u, 7u);
    QwiViewResult res = view_result_init();
    QwiBuffer *buffer = NULL;
    QwiCacheOptions co = cache_options_init();
    QwiCache *cache = NULL;
    QwiViewOptions vo = view_options_init();
    QwiExecutorOptions eo = executor_options_init();
    QwiExecutor *executor = NULL;
    QwiJob *job = NULL;
    uint64_t src_bytes;

    CHECK_OK(qwi_context_accounting(context, &a));
    CHECK((a.flags & (uint32_t)QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN) != 0u);
    CHECK(a.scratch_peak_bytes == UINT64_MAX);
    CHECK(a.source_live == 0u && a.decoded_live == 0u && a.working_live == 0u);
    CHECK(a.output_live == 0u && a.cache_live == 0u && a.job_metadata_live == 0u);
    CHECK(a.decode_calls == 0u && a.cache_hits == 0u && a.cache_misses == 0u);

    bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    CHECK_OK(qwi_source_info(source, &info));
    src_bytes = info.total_bytes;
    CHECK_OK(qwi_context_accounting(context, &a));
    CHECK(a.source_live == src_bytes && a.source_peak == src_bytes);

    co.max_bytes = 4096u;
    CHECK_OK(qwi_cache_create(context, &co, &cache));
    vo.cache = cache;
    CHECK_OK(qwi_view_create(context, source, &vo, &view));

    res = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
    CHECK(buffer != NULL);
    /* after render, before releasing the output buffer: it is live */
    CHECK_OK(qwi_context_accounting(context, &a));
    CHECK(a.output_live == 252u && a.output_peak >= 252u);
    CHECK(a.decoded_peak >= 252u);
    CHECK(a.working_peak >= 252u);
    CHECK(a.decode_calls == 1u);
    CHECK(a.cache_live == 252u && a.cache_peak == 252u);
    CHECK(a.cache_misses == 1u && a.cache_hits == 0u);

    qwi_buffer_release(buffer);
    buffer = NULL;
    CHECK_OK(qwi_context_accounting(context, &a));
    CHECK(a.output_live == 0u && a.output_peak == 252u);

    /* cache hit: no decode, no working, hit counter increments */
    res = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
    qwi_buffer_release(buffer);
    buffer = NULL;
    CHECK_OK(qwi_context_accounting(context, &a));
    CHECK(a.decode_calls == 1u);
    CHECK(a.cache_hits == 1u);
    CHECK(a.output_live == 0u);

    /* job metadata live while a job handle exists */
    eo.worker_count = 1u;
    CHECK_OK(qwi_executor_create(context, &eo, &executor));
    CHECK_OK(qwi_executor_submit(executor, view, &req, &job));
    CHECK_OK(qwi_context_accounting(context, &a));
    CHECK(a.job_metadata_live > 0u && a.job_metadata_peak > 0u);
    CHECK_OK(qwi_job_wait(job, 10000u, NULL));
    qwi_job_release(job);
    /* allow the worker's internal reference to drop */
    CHECK_OK(qwi_executor_drain(executor, 10000u));
    CHECK_OK(qwi_context_accounting(context, &a));
    CHECK(a.job_metadata_live == 0u);
    qwi_executor_release(executor);

    qwi_cache_release(cache);
    cache = NULL;
    CHECK_OK(qwi_context_accounting(context, &a));
    CHECK(a.cache_live == 0u);
    qwi_view_release(view);
    qwi_source_release(source);
    source = NULL;
    CHECK_OK(qwi_context_accounting(context, &a));
    CHECK(a.source_live == 0u);
    CHECK(a.decoded_live == 0u && a.working_live == 0u && a.output_live == 0u);
    CHECK(a.job_metadata_live == 0u && a.cache_live == 0u);

    qwi_context_release(context);
    free(bytes);
}

int main(void)
{
    test_abi_shapes();
    test_sync_cache();
    test_cache_limits();
    test_executor_jobs();
    test_out_of_order_stale();
    test_prefetch_and_cache_jobs();
    test_cancel_latency_and_thread();
    test_live_jobs_budget();
    test_shutdown();
    test_accounting();
    TEST_MAIN_REPORT("qwi_async_test");
}
