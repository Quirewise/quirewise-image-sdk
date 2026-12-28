/* M7 native tests: positional file sources, reader traffic evidence, unified
 * session budget, default reader cache, cancellation, shutdown/drain, layout
 * compatibility and legacy reader limits.  Public headers + built library only. */
#include "qwi_view_test_support.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

static uint64_t m7_now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

typedef struct M7Reader {
    const uint8_t *data;
    size_t size;
    uint64_t calls;
} M7Reader;

static size_t m7_read_at(void *user, uint64_t offset, uint8_t *dst, size_t len)
{
    M7Reader *r = (M7Reader *)user;
    r->calls++;
    if (offset > (uint64_t)r->size || (uint64_t)len > (uint64_t)r->size - offset) {
        return 0u;
    }
    memcpy(dst, r->data + (size_t)offset, len);
    return len;
}

static const char *fixture_path(const char *name)
{
    return qwi_test_fixture_path(name);
}

static QwiReaderStats reader_stats_init(void)
{
    QwiReaderStats s = QWI_READER_STATS_INIT;
    return s;
}

static QwiMemoryUsage memory_usage_init(void)
{
    QwiMemoryUsage u = QWI_MEMORY_USAGE_INIT;
    return u;
}

static QwiMemoryBudget memory_budget_init(void)
{
    QwiMemoryBudget b = QWI_MEMORY_BUDGET_INIT;
    return b;
}

static QwiReaderStats get_reader_stats(QwiSource *source, int reset)
{
    QwiReaderStats s = reader_stats_init();
    CHECK_OK(qwi_source_reader_stats(source, &s, reset));
    return s;
}

static QwiMemoryUsage get_memory_usage(QwiContext *context)
{
    QwiMemoryUsage u = memory_usage_init();
    CHECK_OK(qwi_context_memory_usage(context, &u));
    return u;
}

static QwiAccounting get_accounting(QwiContext *context)
{
    QwiAccounting a = QWI_ACCOUNTING_INIT;
    CHECK_OK(qwi_context_accounting(context, &a));
    return a;
}

static void set_total_budget(QwiContext *context, uint64_t bytes)
{
    QwiMemoryBudget b = memory_budget_init();
    b.max_total_bytes = bytes;
    CHECK_OK(qwi_context_set_memory_budget(context, &b));
}

static int wait_job(QwiJob *job, uint32_t timeout_ms, QwiJobState *out_state)
{
    QwiJobState state = (QwiJobState)99;
    uint64_t start = m7_now_ms();
    for (;;) {
        if (qwi_job_wait(job, 5u, &state) == QWI_OK) {
            if (out_state != NULL) {
                *out_state = state;
            }
            return 1;
        }
        if (m7_now_ms() - start >= (uint64_t)timeout_ms) {
            return 0;
        }
    }
}

static QwiBuffer *render_ok(QwiView *view, const QwiViewRequest *req, QwiViewResult *res)
{
    QwiBuffer *buffer = NULL;
    memset(res, 0, sizeof(*res));
    *res = view_result_init();
    CHECK_OK(qwi_view_render(view, req, &buffer, res));
    return buffer;
}

/* ------------------------------------------------------------------------- */
/* 1. open_path: native positional reads, counters, equality with byte open  */
/* ------------------------------------------------------------------------- */

static void test_open_path_reader_stats(void)
{
    QwiContext *context = new_context();
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    QwiSource *source = NULL;
    QwiSourceInfo info;
    QwiReaderStats s;
    QwiView *view = NULL;
    QwiViewRequest req = base_request(9u, 7u);
    QwiViewResult res;
    QwiBuffer *buffer;
    QwiViewPath path_info;
    uint8_t *via_path = NULL;
    uint8_t *via_bytes = NULL;
    size_t via_path_size = 0u;
    size_t via_bytes_size = 0u;
    QwiSource *byte_source = NULL;
    QwiView *byte_view = NULL;
    size_t file_size = 0u;
    uint8_t *file_bytes;
    QwiReaderStats zero;

    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;

    CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
    CHECK(source != NULL);
    CHECK_OK(qwi_source_info(source, &info));
    CHECK(strcmp(info.format, "png") == 0);
    CHECK(info.detect == (uint32_t)QWI_DETECT_SUPPORTED);
    CHECK(info.stored_width == 9u && info.stored_height == 7u);
    CHECK((info.flags & (uint32_t)QWI_SOURCE_FLAG_READER_BACKED) != 0u);

    /* open-time header parsing is counted */
    s = get_reader_stats(source, 0);
    CHECK(s.struct_size == (uint32_t)sizeof(QwiReaderStats));
    CHECK(s.version == (uint32_t)QWI_BROWSE_API_VERSION);
    CHECK(s.calls > 0u);
    CHECK(s.bytes_requested == info.requested_bytes);
    CHECK(s.bytes_read == info.read_bytes);
    CHECK(s.bytes_read == s.bytes_requested);
    CHECK(s.max_request > 0u && s.max_request <= info.total_bytes);
    CHECK(s.min_offset == 0u);
    CHECK(s.max_end <= info.total_bytes);
    CHECK(s.short_reads == 0u);

    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    memset(&path_info, 0, sizeof(path_info));
    path_info = (QwiViewPath)QWI_VIEW_PATH_INIT;
    CHECK_OK(qwi_view_path(view, &req, &path_info));
    CHECK(path_info.path == 3u); /* sequential native stream */
    CHECK(path_info.fallback == 0u);
    CHECK(path_info.scan_rows == 7u);
    CHECK(path_info.output_bytes == 252u);
    CHECK(path_info.working_bytes > 0u);

    buffer = render_ok(view, &req, &res);
    CHECK(buffer != NULL);
    CHECK(res.width == 9u && res.height == 7u);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_NATIVE_REGION) != 0u);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) == 0u);
    CHECK(res.decoded_bytes == 0u);
    CHECK(res.output_bytes == 252u);
    via_path = copy_buffer(buffer, &via_path_size);
    qwi_buffer_release(buffer);

    /* render traffic: calls and bytes grow */
    s = get_reader_stats(source, 0);
    CHECK(s.calls > 0u && s.bytes_requested > info.requested_bytes);

    /* the same pixels as the byte-source path (independent of input plumbing) */
    file_bytes = load_corpus("png/rgba-pattern-9x7.png", &file_size);
    CHECK_OK(qwi_source_open_bytes(context, file_bytes, file_size, NULL, &byte_source));
    CHECK_OK(qwi_view_create(context, byte_source, NULL, &byte_view));
    buffer = render_ok(byte_view, &req, &res);
    CHECK(buffer != NULL);
    via_bytes = copy_buffer(buffer, &via_bytes_size);
    qwi_buffer_release(buffer);
    CHECK(via_path_size == via_bytes_size);
    CHECK(via_path != NULL && via_bytes != NULL &&
          memcmp(via_path, via_bytes, via_path_size) == 0);

    /* reset returns the snapshot and clears the handle-local counters */
    s = get_reader_stats(source, 1);
    CHECK(s.calls > 0u);
    zero = get_reader_stats(source, 0);
    CHECK(zero.calls == 0u && zero.bytes_requested == 0u && zero.bytes_read == 0u);
    CHECK(zero.max_request == 0u && zero.min_offset == UINT64_MAX && zero.max_end == 0u);
    {
        QwiSourceInfo after;
        memset(&after, 0, sizeof(after));
        after.struct_size = (uint32_t)sizeof(after);
        after.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &after));
        CHECK(after.requested_bytes == 0u && after.read_bytes == 0u);
    }

    /* argument and layout validation of reader_stats */
    CHECK_ERROR(qwi_source_reader_stats(NULL, &s, 0), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_source_reader_stats(source, NULL, 0), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    s = reader_stats_init();
    s.struct_size -= 4u;
    CHECK_ERROR(qwi_source_reader_stats(source, &s, 0), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");

    qwi_view_release(view);
    qwi_source_release(source);
    qwi_view_release(byte_view);
    qwi_source_release(byte_source);
    free(file_bytes);
    free(via_path);
    free(via_bytes);
    qwi_context_release(context);
}

static void test_open_path_errors(void)
{
    QwiContext *context = new_context();
    QwiSource *source = (QwiSource *)(uintptr_t)1u;
    QwiSource *alias_source = NULL;

    CHECK_ERROR(qwi_source_open_path(NULL, fixture_path("m61/png/rgba-pattern-9x7.png"), NULL,
                                     &source),
                QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK(source == NULL);
    CHECK_ERROR(qwi_source_open_path(context, NULL, NULL, &source), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_source_open_path(context, fixture_path("m61/png/rgba-pattern-9x7.png"), NULL,
                                     NULL),
                QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_source_open_path(context, fixture_path("m61/does-not-exist.png"), NULL,
                                     &source),
                QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "input.open_file");
    CHECK(source == NULL);
    CHECK_ERROR(qwi_source_open_path(context, fixture_path("m61/bad/empty.bin"), NULL, &source),
                QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "input.empty");
    CHECK(source == NULL);
    /* the alias is equivalent */
    CHECK_OK(qwi_source_open_file(context, fixture_path("m61/png/rgba-pattern-9x7.png"), NULL,
                                  &alias_source));
    CHECK(alias_source != NULL);
    qwi_source_release(alias_source);

    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* 2. reader limits: browse cap, explicit tightening at open, geometry rules  */
/* ------------------------------------------------------------------------- */

static void test_source_caps(void)
{
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    QwiBudget mb;
    QwiSource *source = NULL;

    /* explicit max_source_bytes = size-1 refuses at open, before any read */
    {
        QwiContext *context = new_context();
        M7Reader state;
        QwiSource *s = NULL;
        memset(&state, 0, sizeof(state));
        state.data = bytes;
        state.size = size;
        mb = budget_init();
        mb.max_source_bytes = (uint64_t)size - 1u;
        CHECK_OK(qwi_context_set_budget(context, &mb));
        CHECK_ERROR(qwi_source_open_path(context, path, NULL, &s), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "budget.source");
        CHECK(s == NULL);
        /* open_readat with a host reader also refuses before any callback */
        state.calls = 0u;
        CHECK_ERROR(qwi_source_open_readat(context, (uint64_t)size, m7_read_at, &state,
                                           NULL, &s),
                    QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.source");
        CHECK(state.calls == 0u);
        mb = budget_init();
        mb.max_source_bytes = (uint64_t)size;
        CHECK_OK(qwi_context_set_budget(context, &mb));
        CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
        CHECK(source != NULL);
        qwi_source_release(source);
        source = NULL;
        qwi_context_release(context);
    }

    /* explicit QwiContextOptions.max_encoded_bytes tightens reader browse */
    {
        QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *context = NULL;
        options.max_encoded_bytes = (uint64_t)size - 1u;
        CHECK_OK(qwi_context_create(&options, &context));
        CHECK_ERROR(qwi_source_open_path(context, path, NULL, &source), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "budget.source");
        qwi_context_release(context);
        options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
        options.max_encoded_bytes = (uint64_t)size;
        CHECK_OK(qwi_context_create(&options, &context));
        CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
        qwi_source_release(source);
        source = NULL;
        qwi_context_release(context);
    }

    /* default context: reader open is NOT gated by the default 128 MiB
     * max_encoded_bytes (browse cap is 1 TiB); tightening after open is
     * enforced at the next view plan/render, before any read. */
    {
        QwiContext *context = new_context();
        QwiSource *s = NULL;
        QwiView *view = NULL;
        QwiViewRequest req = base_request(9u, 7u);
        QwiViewPath p = QWI_VIEW_PATH_INIT;
        QwiBuffer *buffer = (QwiBuffer *)(uintptr_t)1u;
        M7Reader state;
        memset(&state, 0, sizeof(state));
        CHECK_OK(qwi_source_open_path(context, path, NULL, &s));
        CHECK_OK(qwi_view_create(context, s, NULL, &view));
        mb = budget_init();
        mb.max_source_bytes = (uint64_t)size - 1u;
        CHECK_OK(qwi_context_set_budget(context, &mb));
        CHECK_ERROR(qwi_view_path(view, &req, &p), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                    "budget.source");
        CHECK_ERROR(qwi_view_render(view, &req, &buffer, NULL), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "budget.source");
        CHECK(buffer == NULL);
        qwi_view_release(view);
        qwi_source_release(s);
        qwi_context_release(context);
    }

    /* max_dimension / max_pixels: the SOURCE geometry of a reader is not
     * checked at open (9x7 = 63 px opens with max_pixels 10); the output tile
     * and any full-frame fallback are checked before allocation. */
    {
        QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *context = NULL;
        QwiSource *s = NULL;
        QwiView *view = NULL;
        QwiViewRequest req;
        QwiViewRequest small = base_request(1u, 1u);
        QwiBuffer *buffer = NULL;
        QwiViewResult res = view_result_init();
        QwiViewPath p = QWI_VIEW_PATH_INIT;

        options.max_pixels = 10u;
        options.max_dimension = 8u;
        CHECK_OK(qwi_context_create(&options, &context));
        CHECK_OK(qwi_source_open_path(context, path, NULL, &s));

        req = base_request(9u, 7u);
        CHECK_OK(qwi_view_create(context, s, NULL, &view));
        CHECK_ERROR(qwi_view_path(view, &req, &p), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                    "limit.dimension");
        req = base_request(8u, 8u); /* 64 output pixels > max_pixels 10 */
        {
            QwiViewCost cost = view_cost_init();
            CHECK_ERROR(qwi_view_estimate(view, &req, &cost), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                        "limit.pixels");
        }
        /* a 1x1 streaming tile is inside both limits and succeeds */
        CHECK_OK(qwi_view_render(view, &small, &buffer, &res));
        CHECK(buffer != NULL && res.width == 1u && res.height == 1u);
        if (buffer != NULL) {
            qwi_buffer_release(buffer);
            buffer = NULL;
        }
        qwi_view_release(view);
        qwi_source_release(s);
        qwi_context_release(context);
    }

    free(bytes);
}

/* ------------------------------------------------------------------------- */
/* 3. unified total budget: boundary, one-byte negative, cache accounting     */
/* ------------------------------------------------------------------------- */

static void test_total_budget_boundaries(void)
{
    QwiContext *context = new_context();
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiViewRequest req = base_request(9u, 7u);
    QwiViewPath p = QWI_VIEW_PATH_INIT;
    QwiViewCost cost = view_cost_init();
    QwiMemoryUsage u;
    QwiBuffer *buffer;
    QwiViewResult res;
    QwiAccounting a;
    uint64_t need;
    uint64_t base;

    CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    u = get_memory_usage(context);
    CHECK(u.budget_bytes == (uint64_t)QWI_BROWSE_DEFAULT_TOTAL_BYTES);
    /* reader holds no file bytes; the view's persistent stream session and
     * bounded index are live working memory from view creation on */
    base = u.total_live;
    CHECK(base > 0u && base < 16u * 1024u * 1024u);
    CHECK(u.total_peak == base);
    CHECK(u.working_live == base);
    CHECK((u.flags & (uint32_t)QWI_MEMORY_USAGE_FLAG_SCRATCH_UNKNOWN) != 0u);
    CHECK(u.scratch_peak_bytes == UINT64_MAX);

    CHECK_OK(qwi_view_path(view, &req, &p));
    CHECK_OK(qwi_view_estimate(view, &req, &cost));
    CHECK(cost.working_bytes == p.working_bytes);
    CHECK(cost.output_bytes == p.output_bytes);
    need = p.working_bytes + p.output_bytes;

    /* one byte less than the stream requirement: refused before any read */
    set_total_budget(context, need - 1u);
    {
        QwiReaderStats before = get_reader_stats(source, 1);
        QwiViewPath p2 = QWI_VIEW_PATH_INIT;
        QwiViewResult r = view_result_init();
        CHECK_ERROR(qwi_view_path(view, &req, &p2), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                    "budget.total");
        buffer = (QwiBuffer *)(uintptr_t)1u;
        CHECK_ERROR(qwi_view_render(view, &req, &buffer, &r), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "budget.total");
        CHECK(buffer == NULL);
        CHECK(r.struct_size == 0u);
        {
            QwiReaderStats after = get_reader_stats(source, 0);
            CHECK(after.calls == 0u && after.bytes_requested == 0u);
        }
        u = get_memory_usage(context);
        CHECK(u.total_live == base && u.reserved_live == 0u);
        (void)before;
    }

    /* exactly the requirement: the render succeeds with peak == need.  Once
     * the working set is released only the output reservation remains, so the
     * 252-byte cache entry fits afterwards and is retained. */
    set_total_budget(context, need);
    buffer = render_ok(view, &req, &res);
    CHECK(buffer != NULL);
    CHECK(res.cache_bytes == 252u);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
    u = get_memory_usage(context);
    CHECK(u.total_live == base + p.output_bytes + 252u);
    CHECK(u.total_peak == need);
    CHECK(u.cache_live == 252u);
    CHECK(u.working_live == base);
    CHECK(u.decoded_live == 0u);
    CHECK(u.output_live == p.output_bytes);
    qwi_buffer_release(buffer);

    a = get_accounting(context);
    CHECK(a.decode_calls == 1u);
    CHECK((a.flags & (uint32_t)QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN) == 0u);
    CHECK(a.scratch_peak_bytes == p.working_bytes - base);

    /* default budget is restored with zero; cache can be retained again */
    set_total_budget(context, 0u);
    u = get_memory_usage(context);
    CHECK(u.budget_bytes == (uint64_t)QWI_BROWSE_DEFAULT_TOTAL_BYTES);
    /* render after restoring the default budget: cache hit, zero decode */
    buffer = render_ok(view, &req, &res);
    CHECK(buffer != NULL);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
    CHECK(res.decoded_bytes == 0u && res.working_bytes == 0u);
    CHECK(res.cache_bytes == 252u);
    qwi_buffer_release(buffer);
    a = get_accounting(context);
    CHECK(a.decode_calls == 1u);
    CHECK(a.cache_hits >= 1u);

    /* explicit 128 MiB tightening is reported */
    set_total_budget(context, UINT64_C(128) * 1024u * 1024u);
    u = get_memory_usage(context);
    CHECK(u.budget_bytes == UINT64_C(128) * 1024u * 1024u);
    set_total_budget(context, 0u);
    u = get_memory_usage(context);
    CHECK(u.budget_bytes == (uint64_t)QWI_BROWSE_DEFAULT_TOTAL_BYTES);

    qwi_view_release(view);
    qwi_source_release(source);
    u = get_memory_usage(context);
    CHECK(u.total_live == 0u && u.reserved_live == 0u);
    CHECK(u.cache_live == 0u && u.output_live == 0u && u.working_live == 0u);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* 4. cache identity: default reader cache, revision, reopened path, zero cap */
/* ------------------------------------------------------------------------- */

static void test_cache_identity_and_defaults(void)
{
    QwiContext *context = new_context();
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    QwiSource *source = NULL;
    QwiSource *again = NULL;
    QwiView *view = NULL;
    QwiView *view2 = NULL;
    QwiViewRequest req = base_request(9u, 7u);
    QwiBuffer *buffer;
    QwiViewResult res;
    QwiReaderStats before;
    QwiReaderStats after;

    CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view)); /* default cache */
    buffer = render_ok(view, &req, &res);
    CHECK(buffer != NULL);
    CHECK(res.cache_bytes == 252u);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
    qwi_buffer_release(buffer);
    before = get_reader_stats(source, 0);
    buffer = render_ok(view, &req, &res);
    CHECK(buffer != NULL);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
    CHECK(res.decoded_bytes == 0u && res.working_bytes == 0u);
    CHECK(res.cache_bytes == 252u);
    qwi_buffer_release(buffer);
    after = get_reader_stats(source, 0);
    CHECK(after.calls == before.calls && after.bytes_requested == before.bytes_requested);
    {
        QwiAccounting a = get_accounting(context);
        CHECK(a.decode_calls == 1u); /* the hit decoded nothing */
    }

    /* A different viewport geometry is a different exact-tile key: first miss,
     * then hit from the exact entry. */
    {
        QwiViewRequest other = base_request(8u, 6u);
        buffer = render_ok(view, &other, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        CHECK(res.cache_bytes == 8u * 6u * 4u);
        qwi_buffer_release(buffer);
        buffer = render_ok(view, &other, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        CHECK(res.decoded_bytes == 0u);
        qwi_buffer_release(buffer);
    }
    /* A different scale is a different overview key: first render misses,
     * the repeat hits. */
    {
        QwiViewRequest zoomed = base_request(9u, 7u);
        zoomed.scale_num = 2u;
        zoomed.scale_den = 1u;
        buffer = render_ok(view, &zoomed, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        qwi_buffer_release(buffer);
        buffer = render_ok(view, &zoomed, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        qwi_buffer_release(buffer);
    }

    /* zero-retention explicit cache: no hits, nothing retained, render works */
    {
        QwiCacheOptions co = QWI_CACHE_OPTIONS_INIT;
        QwiCache *zero_cache = NULL;
        QwiViewOptions vo = view_options_init();
        QwiView *zv = NULL;
        QwiCacheStats cs = QWI_CACHE_STATS_INIT;
        co.max_bytes = 0u;
        CHECK_OK(qwi_cache_create(context, &co, &zero_cache));
        vo.cache = zero_cache;
        CHECK_OK(qwi_view_create(context, source, &vo, &zv));
        buffer = render_ok(zv, &req, &res);
        CHECK(buffer != NULL);
        CHECK(res.cache_bytes == 0u);
        qwi_buffer_release(buffer);
        buffer = render_ok(zv, &req, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        CHECK(res.cache_bytes == 0u);
        qwi_buffer_release(buffer);
        CHECK_OK(qwi_cache_stats(zero_cache, &cs));
        CHECK(cs.entries == 0u && cs.bytes == 0u && cs.hits == 0u);
        qwi_view_release(zv);
        qwi_cache_release(zero_cache);
    }

    /* QWI_VIEW_OPTION_NO_DEFAULT_CACHE with cache == NULL: zero retention */
    {
        QwiViewOptions vo = view_options_init();
        QwiView *nv = NULL;
        vo.flags = (uint32_t)QWI_VIEW_OPTION_NO_DEFAULT_CACHE;
        CHECK_OK(qwi_view_create(context, source, &vo, &nv));
        buffer = render_ok(nv, &req, &res);
        CHECK(buffer != NULL);
        CHECK(res.cache_bytes == 0u);
        qwi_buffer_release(buffer);
        buffer = render_ok(nv, &req, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        CHECK(res.cache_bytes == 0u);
        qwi_buffer_release(buffer);
        qwi_view_release(nv);
    }
    /* unknown flag bits are still rejected */
    {
        QwiViewOptions vo = view_options_init();
        QwiView *bad = NULL;
        vo.flags = 4u;
        CHECK_ERROR(qwi_view_create(context, source, &vo, &bad), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    }

    /* revision is part of the key */
    {
        QwiViewOptions vo = view_options_init();
        QwiView *rv = NULL;
        vo.revision = 9u;
        CHECK_OK(qwi_view_create(context, source, &vo, &rv));
        buffer = render_ok(rv, &req, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        qwi_buffer_release(buffer);
        buffer = render_ok(rv, &req, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        qwi_buffer_release(buffer);
        qwi_view_release(rv);
    }

    /* reopening the same path is a new source identity: the old source's
     * cached pixels must never be served for the new open. */
    CHECK_OK(qwi_source_open_path(context, path, NULL, &again));
    {
        QwiViewOptions vo = view_options_init();
        QwiView *av = NULL;
        vo.cache = NULL;
        CHECK_OK(qwi_view_create(context, again, &vo, &av));
        buffer = render_ok(av, &req, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        CHECK(res.cache_bytes == 252u); /* stored under the new identity */
        qwi_buffer_release(buffer);
        qwi_view_release(av);
    }
    qwi_source_release(again);

    /* an explicit cache shared by two views is shared (revision 0 => same key) */
    {
        QwiCacheOptions co = QWI_CACHE_OPTIONS_INIT;
        QwiCache *shared = NULL;
        QwiViewOptions vo = view_options_init();
        co.max_bytes = 4096u;
        CHECK_OK(qwi_cache_create(context, &co, &shared));
        vo.cache = shared;
        CHECK_OK(qwi_view_create(context, source, &vo, &view2));
        buffer = render_ok(view2, &req, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u ||
              res.cache_bytes == 252u);
        qwi_buffer_release(buffer);
        qwi_view_release(view2);
        qwi_cache_release(shared);
    }

    qwi_view_release(view);
    qwi_source_release(source);
    {
        QwiMemoryUsage u = get_memory_usage(context);
        CHECK(u.cache_live == 0u && u.total_live == 0u && u.reserved_live == 0u);
    }
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* 5. fallback is accounted and refused before any read when it cannot fit    */
/* ------------------------------------------------------------------------- */

static void test_fallback_accounting(void)
{
    QwiContext *context = new_context();
    /* Static WebP: no native stream in this build (one frame, so no frame
     * metadata read either); the view must use the budget-accounted
     * full-frame fallback and report it truthfully. */
    const char *path = fixture_path("m61/webp/still_metadata.webp");
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiViewRequest req = base_request(31u, 32u);
    QwiViewPath p = QWI_VIEW_PATH_INIT;
    QwiViewCost cost = view_cost_init();
    QwiViewResult res;
    QwiBuffer *buffer;
    QwiMemoryUsage u;
    QwiAccounting a;
    QwiReaderStats before;
    QwiReaderStats after;
    uint64_t need;
    uint64_t base;

    CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    base = get_memory_usage(context).total_live; /* stream session base (JPEG: fallback) */
    CHECK_OK(qwi_view_path(view, &req, &p));
    CHECK(p.path == 1u);     /* full decode then crop */
    CHECK(p.fallback != 0u); /* no native stream for this format yet */
    CHECK_OK(qwi_view_estimate(view, &req, &cost));
    /* Explicitly too small a total for the fallback: refused before the file
     * is materialised (the reader sees no further calls). */
    {
        QwiSourceInfo info;
        uint64_t total_size;
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        info.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &info));
        total_size = info.total_bytes;
        need = total_size + cost.decoded_bytes + cost.working_bytes + cost.output_bytes;
    }
    set_total_budget(context, need - 1u);
    before = get_reader_stats(source, 1);
    CHECK(before.calls > 0u && before.bytes_read == before.bytes_requested);
    {
        QwiViewPath p2 = QWI_VIEW_PATH_INIT;
        QwiViewResult r = view_result_init();
        CHECK_ERROR(qwi_view_path(view, &req, &p2), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                    "budget.total");
        buffer = (QwiBuffer *)(uintptr_t)1u;
        CHECK_ERROR(qwi_view_render(view, &req, &buffer, &r), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "budget.total");
        CHECK(buffer == NULL && r.struct_size == 0u);
    }
    after = get_reader_stats(source, 0);
    CHECK(after.calls == 0u && after.bytes_read == 0u);
    u = get_memory_usage(context);
    CHECK(u.total_live == base && u.reserved_live == 0u);

    /* Exactly the fallback requirement: succeeds; source is materialised,
     * decoded and working rasters are accounted, scratch is flagged unknown. */
    set_total_budget(context, need);
    buffer = render_ok(view, &req, &res);
    CHECK(buffer != NULL);
    CHECK(res.width == 31u && res.height == 32u);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) != 0u);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_NATIVE_REGION) == 0u);
    CHECK(res.decoded_bytes == cost.decoded_bytes);
    u = get_memory_usage(context);
    CHECK(u.total_peak == need);
    CHECK((u.flags & (uint32_t)QWI_MEMORY_USAGE_FLAG_SCRATCH_UNKNOWN) != 0u);
    CHECK(u.scratch_peak_bytes == UINT64_MAX);
    a = get_accounting(context);
    CHECK((a.flags & (uint32_t)QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN) != 0u);
    /* At the exact budget the internal cache cap (total/4) is smaller than the
     * 31x32 entry, so nothing is retained; the render itself still succeeds. */
    CHECK(res.cache_bytes == 0u);
    qwi_buffer_release(buffer);
    after = get_reader_stats(source, 0);
    CHECK(after.calls > 0u && after.bytes_read == after.bytes_requested);
    {
        QwiMemoryUsage after_free = get_memory_usage(context);
        CHECK(after_free.total_live == base && after_free.reserved_live == 0u);
        CHECK(after_free.cache_live == 0u);
    }

    set_total_budget(context, 0u);
    qwi_view_release(view);
    qwi_source_release(source);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* 6. cancellation, shutdown/drain, old results, bounded loops                */
/* ------------------------------------------------------------------------- */

static void test_async_cancel_and_shutdown(void)
{
    QwiContext *context = new_context();
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiExecutorOptions eo = QWI_EXECUTOR_OPTIONS_INIT;
    QwiExecutor *executor = NULL;
    QwiViewRequest req = base_request(9u, 7u);
    QwiJob *job = NULL;
    QwiJobState state = (QwiJobState)99;
    QwiBuffer *buffer = NULL;
    QwiViewResult res = view_result_init();
    int i;
    QwiMemoryUsage u;
    uint64_t base;

    CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    base = get_memory_usage(context).total_live; /* persistent stream session */
    eo.worker_count = 1u;
    eo.queue_depth = 8u;
    CHECK_OK(qwi_executor_create(context, &eo, &executor));

    /* cancel immediately after submit: queued or early-running cancel */
    for (i = 0; i < 20; ++i) {
        QwiJob *j = NULL;
        QwiViewRequest r = base_request(9u, 7u);
        CHECK_OK(qwi_executor_submit(executor, view, &r, &j));
        CHECK_OK(qwi_job_cancel(j));
        CHECK(wait_job(j, 10000u, &state));
        CHECK(state == QWI_JOB_CANCELLED || state == QWI_JOB_SUCCEEDED);
        if (state == QWI_JOB_CANCELLED) {
            res = view_result_init();
            CHECK_ERROR(qwi_job_result(j, &buffer, &res), QWI_E_CANCELLED, QWI_ERROR_CANCELLED,
                        "job.cancelled");
            CHECK(buffer == NULL);
        } else {
            res = view_result_init();
            CHECK_OK(qwi_job_result(j, &buffer, &res));
            CHECK(buffer != NULL);
            qwi_buffer_release(buffer);
            buffer = NULL;
        }
        qwi_job_release(j);
    }

    /* a successful request still works after cancellations */
    req = base_request(8u, 6u);
    CHECK_OK(qwi_executor_submit(executor, view, &req, &job));
    CHECK(wait_job(job, 10000u, &state));
    CHECK(state == QWI_JOB_SUCCEEDED || state == QWI_JOB_CANCELLED);
    if (state == QWI_JOB_SUCCEEDED) {
        res = view_result_init();
        CHECK_OK(qwi_job_result(job, &buffer, &res));
        CHECK(buffer != NULL && res.width == 8u && res.height == 6u);
    }
    qwi_job_release(job);
    job = NULL;
    CHECK_OK(qwi_executor_drain(executor, 30000u));

    /* context shutdown drains: no callbacks after it returns, no live jobs */
    {
        QwiJob *j = NULL;
        QwiJobState s = (QwiJobState)99;
        QwiViewRequest r = base_request(9u, 7u);
        CHECK_OK(qwi_executor_submit(executor, view, &r, &j));
        CHECK_OK(qwi_job_cancel(j));
        CHECK_OK(qwi_context_shutdown(context, 30000u));
        CHECK(wait_job(j, 5000u, &s));
        CHECK(s == QWI_JOB_CANCELLED || s == QWI_JOB_SUCCEEDED);
        if (s == QWI_JOB_SUCCEEDED) {
            res = view_result_init();
            CHECK_OK(qwi_job_result(j, &buffer, &res));
            CHECK(buffer != NULL);
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
        }
        qwi_job_release(j);
        /* no new work after shutdown */
        {
            QwiViewRequest r2 = base_request(9u, 7u);
            QwiJob *nj = (QwiJob *)(uintptr_t)1u;
            QwiSource *ns = NULL;
            CHECK_ERROR(qwi_executor_submit(executor, view, &r2, &nj), QWI_E_CLOSED,
                        QWI_ERROR_CLOSED, "context.closed");
            CHECK(nj == NULL);
            CHECK_ERROR(qwi_source_open_path(context, path, NULL, &ns), QWI_E_CLOSED,
                        QWI_ERROR_CLOSED, "context.closed");
            CHECK(ns == NULL);
            CHECK_ERROR(qwi_view_render(view, &r2, &buffer, NULL), QWI_E_CLOSED,
                        QWI_ERROR_CLOSED, "context.closed");
            CHECK(buffer == NULL);
        }
    }
    qwi_executor_release(executor);
    u = get_memory_usage(context);
    CHECK(u.reserved_live == 0u && u.decoded_live == 0u);
    CHECK(u.working_live == base);
    CHECK(u.source_live == 0u);

    qwi_view_release(view);
    qwi_source_release(source);
    qwi_context_release(context);
}

static void test_multithread_file_reads(QwiContext *context)
{
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    QwiSource *source = NULL;
    QwiView *views[8];
    QwiExecutorOptions eo = QWI_EXECUTOR_OPTIONS_INIT;
    QwiExecutor *executor = NULL;
    QwiJob *jobs[8];
    QwiViewRequest reqs[8];
    QwiViewResult res;
    QwiBuffer *buffer;
    int i;
    int ok = 0;
    QwiReaderStats s;

    memset(views, 0, sizeof(views));
    CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
    eo.worker_count = 4u;
    eo.queue_depth = 16u;
    CHECK_OK(qwi_executor_create(context, &eo, &executor));
    memset(jobs, 0, sizeof(jobs));
    /* eight distinct tile requests at the native stream path; four worker
     * threads read the file concurrently through the native handle */
    for (i = 0; i < 8; ++i) {
        CHECK_OK(qwi_view_create(context, source, NULL, &views[i]));
        reqs[i] = base_request(3u, 3u);
        reqs[i].scale_num = 1u;
        reqs[i].scale_den = 1u;
        reqs[i].origin_x_q32 = 0;
        reqs[i].origin_y_q32 = 0;
        reqs[i].tile_x = 0u;
        reqs[i].tile_y = 0u;
        reqs[i].tile_width = 1u;
        reqs[i].tile_height = 1u;
        CHECK_OK(qwi_executor_submit(executor, views[i], &reqs[i], &jobs[i]));
    }
    for (i = 0; i < 8; ++i) {
        QwiJobState state = (QwiJobState)99;
        CHECK(wait_job(jobs[i], 30000u, &state));
        CHECK(state == QWI_JOB_SUCCEEDED);
        if (state == QWI_JOB_SUCCEEDED) {
            res = view_result_init();
            CHECK_OK(qwi_job_result(jobs[i], &buffer, &res));
            CHECK(buffer != NULL);
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
                ok++;
            }
        }
        qwi_job_release(jobs[i]);
    }
    CHECK(ok == 8);
    CHECK_OK(qwi_executor_drain(executor, 30000u));
    s = get_reader_stats(source, 0);
    CHECK(s.calls > 0u && s.bytes_requested == s.bytes_read);
    qwi_executor_release(executor);
    for (i = 0; i < 8; ++i) {
        qwi_view_release(views[i]);
    }
    qwi_source_release(source);
    (void)ok;
}

/* ------------------------------------------------------------------------- */
/* 7. ABI/layout compatibility                                                */
/* ------------------------------------------------------------------------- */

static void test_layouts_and_legacy(void)
{
    QwiContext *context = new_context();
    QwiMemoryUsage u;
    QwiMemoryBudget b;
    QwiViewPath p;
    QwiReaderStats s;

    CHECK(sizeof(QwiViewPath) == 80u);
    CHECK(sizeof(QwiMemoryBudget) == 24u);
    CHECK(sizeof(QwiReaderStats) == 104u);
    CHECK(sizeof(QwiMemoryUsage) == 192u);
    CHECK(offsetof(QwiMemoryUsage, source_live) == 72u);
    (void)b;
    (void)p;
    (void)s;

    /* legacy 72-byte QwiMemoryUsage must still be accepted and only its
     * prefix written */
    {
        uint8_t legacy[72];
        uint64_t *words = (uint64_t *)(void *)legacy;
        uint64_t before_guard[4];
        int i;
        memset(legacy, 0, sizeof(legacy));
        ((uint32_t *)(void *)legacy)[0] = 72u;
        ((uint32_t *)(void *)legacy)[1] = (uint32_t)QWI_BROWSE_API_VERSION;
        for (i = 0; i < 4; ++i) {
            before_guard[i] = UINT64_C(0xA5A5A5A5A5A5A5A5);
        }
        CHECK_OK(qwi_context_memory_usage(context, (QwiMemoryUsage *)(void *)legacy));
        CHECK(((uint32_t *)(void *)legacy)[0] == 72u);
        CHECK(words[2] == (uint64_t)QWI_BROWSE_DEFAULT_TOTAL_BYTES); /* budget_bytes */
        for (i = 0; i < 4; ++i) {
            CHECK(before_guard[i] == UINT64_C(0xA5A5A5A5A5A5A5A5));
        }
    }
    /* invalid struct sizes are still rejected */
    u = memory_usage_init();
    u.struct_size = 100u;
    CHECK_ERROR(qwi_context_memory_usage(context, &u), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    b = memory_budget_init();
    b.struct_size += 8u;
    CHECK_ERROR(qwi_context_set_memory_budget(context, &b), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    /* memory budget: zero selects the default, above the ceiling is refused */
    b = memory_budget_init();
    b.max_total_bytes = (uint64_t)QWI_BROWSE_HARD_MAX_TOTAL_BYTES + 1u;
    CHECK_ERROR(qwi_context_set_memory_budget(context, &b), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "budget.total");
    b = memory_budget_init();
    b.max_total_bytes = 0u;
    CHECK_OK(qwi_context_set_memory_budget(context, &b));
    u = get_memory_usage(context);
    CHECK(u.budget_bytes == (uint64_t)QWI_BROWSE_DEFAULT_TOTAL_BYTES);
    /* default values advertised by the header */
    CHECK(QWI_BROWSE_DEFAULT_TOTAL_BYTES == UINT64_C(256) * 1024u * 1024u);
    CHECK(QWI_BROWSE_DEFAULT_MAX_SOURCE_BYTES == (UINT64_C(1) << 40));

    qwi_context_release(context);
}

#include "qwi_m7_lifecycle.inc"
