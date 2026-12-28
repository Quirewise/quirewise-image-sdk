/* M6-4 native tests: host-clocked animation timeline.
 * Frozen timing points are from the lead corpus (APNG blend/dispose, APNG
 * cover, GIF dispose2, GIF optimized, animated WebP) plus static/TIFF
 * rejection and readback against the lead reference composed frames. */
#include "test_util.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *load_corpus(const char *relative, size_t *out_size)
{
    char name[600];
    (void)snprintf(name, sizeof(name), "m61/%s", relative);
    return qwi_test_read_fixture(name, out_size);
}

static uint8_t *load_ref(const char *name, size_t *out_size)
{
    char full[600];
    (void)snprintf(full, sizeof(full), "m64refs/%s", name);
    return qwi_test_read_fixture(full, out_size);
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

static QwiViewResult view_result_init(void)
{
    QwiViewResult r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return r;
}

static QwiTimelineInfo info_init(void)
{
    QwiTimelineInfo v = QWI_TIMELINE_INFO_INIT;
    return v;
}

static QwiTimelineFrame frame_init(void)
{
    QwiTimelineFrame v = QWI_TIMELINE_FRAME_INIT;
    return v;
}

static QwiTimelinePosition pos_init(void)
{
    QwiTimelinePosition v = QWI_TIMELINE_POSITION_INIT;
    return v;
}

/* Open a fixture source and create its timeline; leaves both for the caller. */
static QwiTimeline *open_timeline(QwiContext *context, const char *relative, QwiSource **out_source,
                                  uint8_t **out_bytes, size_t *out_size)
{
    uint8_t *bytes = load_corpus(relative, out_size);
    QwiSource *source = NULL;
    QwiTimeline *timeline = NULL;

    *out_bytes = bytes;
    *out_source = NULL;
    CHECK(bytes != NULL);
    if (bytes == NULL) {
        return NULL;
    }
    CHECK_OK(qwi_source_open_bytes(context, bytes, *out_size, NULL, &source));
    *out_source = source;
    CHECK_OK(qwi_timeline_create(source, &timeline));
    return timeline;
}

/* Check + at() on a frozen point while also verifying the absolute fields. */
static void check_at(QwiTimeline *timeline, uint64_t time_ms, uint32_t frame, uint64_t iteration,
                     uint64_t local, uint64_t total)
{
    QwiTimelinePosition pos = pos_init();
    QwiStatus status = qwi_timeline_at(timeline, time_ms, &pos);

    CHECK(status == QWI_OK);
    if (status != QWI_OK) {
        return;
    }
    CHECK(pos.frame_index == frame);
    CHECK(pos.iteration == iteration);
    CHECK(pos.local_ms == local);
    CHECK(pos.iteration_start_ms == iteration * total);
    CHECK(pos.frame_local_ms == local - pos.frame_start_ms);
    CHECK(pos.local_ms >= pos.frame_start_ms);
    CHECK(pos.local_ms < pos.frame_start_ms + pos.frame_delay_ms);
}

static void check_at_error(QwiTimeline *timeline, uint64_t time_ms)
{
    QwiTimelinePosition pos = pos_init();
    CHECK_ERROR(qwi_timeline_at(timeline, time_ms, &pos), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "timeline.time");
    CHECK(pos.struct_size == 0u); /* outputs cleared on failure */
}

static void check_frame(QwiTimeline *timeline, uint32_t index, uint32_t delay, uint64_t start,
                        uint32_t view_index)
{
    QwiTimelineFrame fr = frame_init();
    CHECK_OK(qwi_timeline_frame(timeline, index, &fr));
    CHECK(fr.struct_size == (uint32_t)sizeof(fr));
    CHECK(fr.frame_index == index);
    CHECK(fr.delay_ms == delay);
    CHECK(fr.start_ms == start);
    CHECK(fr.view_frame_index == view_index);
}

static void check_seek(QwiTimeline *timeline, uint32_t index, uint64_t start, uint32_t delay)
{
    QwiTimelinePosition pos = pos_init();
    CHECK_OK(qwi_timeline_seek_index(timeline, index, &pos));
    CHECK(pos.struct_size == (uint32_t)sizeof(pos));
    CHECK(pos.frame_index == index);
    CHECK(pos.iteration == 0u);
    CHECK(pos.local_ms == start);
    CHECK(pos.frame_start_ms == start);
    CHECK(pos.frame_local_ms == 0u);
    CHECK(pos.iteration_start_ms == 0u);
    CHECK(pos.frame_delay_ms == delay);
}

static void check_seek_error(QwiTimeline *timeline, uint32_t index)
{
    QwiTimelinePosition pos = pos_init();
    CHECK_ERROR(qwi_timeline_seek_index(timeline, index, &pos), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "frame.index");
    CHECK(pos.struct_size == 0u);
}

/* ------------------------------------------------------------------------- */

static void test_layout_and_arguments(void)
{
    QwiTimelineInfo info = info_init();
    QwiTimelineFrame fr = frame_init();
    QwiTimelinePosition pos = pos_init();
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    QwiSource *source = NULL;
    QwiTimeline *timeline = NULL;

    CHECK(sizeof(QwiTimelineInfo) == 48u);
    CHECK(sizeof(QwiTimelineFrame) == 48u);
    CHECK(sizeof(QwiTimelinePosition) == 64u);
    CHECK(offsetof(QwiTimelineInfo, frame_count) == 8u);
    CHECK(offsetof(QwiTimelineInfo, has_loop) == 12u);
    CHECK(offsetof(QwiTimelineInfo, loops) == 16u);
    CHECK(offsetof(QwiTimelineInfo, total_duration_ms) == 24u);
    CHECK(offsetof(QwiTimelineFrame, frame_index) == 8u);
    CHECK(offsetof(QwiTimelineFrame, delay_ms) == 12u);
    CHECK(offsetof(QwiTimelineFrame, view_frame_index) == 16u);
    CHECK(offsetof(QwiTimelineFrame, start_ms) == 24u);
    CHECK(offsetof(QwiTimelinePosition, frame_index) == 8u);
    CHECK(offsetof(QwiTimelinePosition, frame_delay_ms) == 12u);
    CHECK(offsetof(QwiTimelinePosition, iteration) == 16u);
    CHECK(offsetof(QwiTimelinePosition, local_ms) == 24u);
    CHECK(offsetof(QwiTimelinePosition, frame_start_ms) == 32u);
    CHECK(offsetof(QwiTimelinePosition, iteration_start_ms) == 40u);
    CHECK(offsetof(QwiTimelinePosition, frame_local_ms) == 48u);
    CHECK(offsetof(QwiTimelinePosition, reserved0) == 56u);

    CHECK(info.struct_size == sizeof(info) && info.version == 1u);
    CHECK(fr.struct_size == sizeof(fr) && fr.version == 1u);
    CHECK(pos.struct_size == sizeof(pos) && pos.version == 1u);
    CHECK(info.total_duration_ms == 0u && fr.delay_ms == 0u && pos.local_ms == 0u);

    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));

    CHECK_ERROR(qwi_timeline_create(NULL, &timeline), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_timeline_create(source, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    /* static PNG is not animated */
    CHECK_ERROR(qwi_timeline_create(source, &timeline), QWI_E_UNSUPPORTED,
                QWI_ERROR_UNSUPPORTED, "timeline.not_animated");
    CHECK(timeline == NULL);

    /* NULL out arguments for the queries (on a not-animated source there is no
     * handle to query yet; use argument validation order: NULL is checked
     * first, before resolving the handle). */
    CHECK_ERROR(qwi_timeline_info(NULL, NULL), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "argument.null");
    CHECK_ERROR(qwi_timeline_frame(NULL, 0u, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_timeline_at(NULL, 0u, NULL), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "argument.null");
    CHECK_ERROR(qwi_timeline_seek_index(NULL, 0u, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_timeline_seek_index(NULL, 0u, &pos), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    pos = pos_init(); /* the failed call cleared the output */
    CHECK_ERROR(qwi_timeline_at(NULL, 0u, &pos), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");

    qwi_timeline_release(NULL); /* no-op */
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);

    /* invalid handle -> closed.handle (a released handle stays reserved) */
    {
        QwiTimeline *stale = NULL;
        bytes = load_corpus("apng/anim-blend-dispose-8x6.png", &size);
        CHECK_OK(qwi_context_create(NULL, &context));
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK_OK(qwi_timeline_create(source, &stale));
        CHECK(stale != NULL);
        qwi_timeline_release(stale);
        qwi_timeline_release(stale); /* idempotent */
        CHECK_ERROR(qwi_timeline_info(stale, &info), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                    "closed.handle");
        pos = pos_init(); /* info's failure cleared info, not pos; but start clean */
        CHECK_ERROR(qwi_timeline_at(stale, 0u, &pos), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                    "closed.handle");
        qwi_source_release(source);
        free(bytes);
        qwi_context_release(context);
    }
}

/* APNG blend/dispose: delays 100/200/300/100/50, total 750, loops 3, has_loop 1. */
static void test_apng_blend_dispose(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiTimeline *timeline = open_timeline(context, "apng/anim-blend-dispose-8x6.png", &source,
                                          &bytes, &size);
    QwiTimelineInfo info = info_init();
    QwiSourceInfo si;
    QwiTimelineFrame fr = frame_init();
    static const uint32_t delays[5] = { 100u, 200u, 300u, 100u, 50u };
    static const uint64_t starts[5] = { 0u, 100u, 300u, 600u, 700u };
    uint32_t i;

    memset(&si, 0, sizeof(si));
    si.struct_size = (uint32_t)sizeof(si);
    si.version = (uint32_t)QWI_BROWSE_API_VERSION;
    CHECK_OK(qwi_source_info(source, &si));
    CHECK(si.has_cover == 0u && si.animation_frame_count == 5u);

    CHECK_OK(qwi_timeline_info(timeline, &info));
    CHECK(info.frame_count == 5u);
    CHECK(info.total_duration_ms == 750u);
    CHECK(info.has_loop == 1u && info.loops == 3u);
    CHECK(info.struct_size == (uint32_t)sizeof(info));

    for (i = 0u; i < 5u; ++i) {
        check_frame(timeline, i, delays[i], starts[i], i); /* no cover -> equal */
        check_seek(timeline, i, starts[i], delays[i]);
    }

    check_at(timeline, 0u, 0u, 0u, 0u, 750u);
    check_at(timeline, 99u, 0u, 0u, 99u, 750u);
    check_at(timeline, 100u, 1u, 0u, 100u, 750u);
    check_at(timeline, 299u, 1u, 0u, 299u, 750u);
    check_at(timeline, 300u, 2u, 0u, 300u, 750u);
    check_at(timeline, 599u, 2u, 0u, 599u, 750u);
    check_at(timeline, 600u, 3u, 0u, 600u, 750u);
    check_at(timeline, 700u, 4u, 0u, 700u, 750u);
    check_at(timeline, 749u, 4u, 0u, 749u, 750u);
    check_at(timeline, 750u, 0u, 1u, 0u, 750u);
    check_at(timeline, 1500u, 0u, 2u, 0u, 750u);
    check_at(timeline, 2249u, 4u, 2u, 749u, 750u);
    check_at_error(timeline, 2250u);
    check_at_error(timeline, 2251u);
    check_at_error(timeline, 100000u);
    check_at_error(timeline, UINT64_MAX);

    /* derived fields at the frozen 2249 point */
    {
        QwiTimelinePosition pos = pos_init();
        CHECK_OK(qwi_timeline_at(timeline, 2249u, &pos));
        CHECK(pos.iteration == 2u);
        CHECK(pos.local_ms == 749u);
        CHECK(pos.frame_start_ms == 700u);
        CHECK(pos.frame_local_ms == 49u);
        CHECK(pos.iteration_start_ms == 1500u);
        CHECK(pos.frame_delay_ms == 50u);
    }

    /* frame accessor bounds and output clearing */
    CHECK_ERROR(qwi_timeline_frame(timeline, 5u, &fr), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "frame.index");
    CHECK(fr.struct_size == 0u);
    fr = frame_init(); /* the failed call cleared the output */
    CHECK_ERROR(qwi_timeline_frame(timeline, 999u, &fr), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "frame.index");
    check_seek_error(timeline, 5u);
    check_seek_error(timeline, 999u);

    qwi_timeline_release(timeline);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* APNG with a separate cover: animation frames 2 (delays 200/300, total 500,
 * loops 1), cover excluded; view_frame_index = animation index + 1. */
static void test_apng_cover(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiTimeline *timeline = open_timeline(context, "apng/cover-plus-anim-8x6.png", &source,
                                          &bytes, &size);
    QwiTimelineInfo info = info_init();
    QwiSourceInfo si;
    QwiFrameInfo fi;
    QwiTimelinePosition pos = pos_init();

    memset(&si, 0, sizeof(si));
    si.struct_size = (uint32_t)sizeof(si);
    si.version = (uint32_t)QWI_BROWSE_API_VERSION;
    CHECK_OK(qwi_source_info(source, &si));
    CHECK(si.has_cover == 1u);
    CHECK(si.frame_count == 3u && si.animation_frame_count == 2u);

    memset(&fi, 0, sizeof(fi));
    fi.struct_size = (uint32_t)sizeof(fi);
    fi.version = (uint32_t)QWI_BROWSE_API_VERSION;
    CHECK_OK(qwi_source_frame_info(source, 0u, &fi));
    CHECK(fi.kind == (uint32_t)QWI_FRAME_COVER);
    CHECK(fi.delay_ms == 0u && fi.has_loop == 0u);

    CHECK_OK(qwi_timeline_info(timeline, &info));
    CHECK(info.frame_count == 2u); /* cover excluded */
    CHECK(info.total_duration_ms == 500u);
    CHECK(info.has_loop == 1u && info.loops == 1u);

    check_frame(timeline, 0u, 200u, 0u, 1u);
    check_frame(timeline, 1u, 300u, 200u, 2u);
    check_seek(timeline, 0u, 0u, 200u);
    check_seek(timeline, 1u, 200u, 300u);

    check_at(timeline, 0u, 0u, 0u, 0u, 500u);
    check_at(timeline, 199u, 0u, 0u, 199u, 500u);
    check_at(timeline, 200u, 1u, 0u, 200u, 500u);
    check_at(timeline, 499u, 1u, 0u, 499u, 500u);
    check_at_error(timeline, 500u);
    check_at_error(timeline, 501u);
    check_at_error(timeline, 1000u);
    CHECK_OK(qwi_timeline_seek_index(timeline, 1u, &pos));
    CHECK(pos.frame_index == 1u && pos.frame_delay_ms == 300u && pos.local_ms == 200u);
    check_seek_error(timeline, 2u);

    qwi_timeline_release(timeline);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* GIF dispose2: delays 80/160/240/100, total 580, loops 3. */
static void test_gif_dispose2(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiTimeline *timeline = open_timeline(context, "gif/anim-12x8-dispose2.gif", &source, &bytes,
                                          &size);
    QwiTimelineInfo info = info_init();
    static const uint32_t delays[4] = { 80u, 160u, 240u, 100u };
    static const uint64_t starts[4] = { 0u, 80u, 240u, 480u };
    uint32_t i;

    CHECK_OK(qwi_timeline_info(timeline, &info));
    CHECK(info.frame_count == 4u);
    CHECK(info.total_duration_ms == 580u);
    CHECK(info.has_loop == 1u && info.loops == 3u);
    for (i = 0u; i < 4u; ++i) {
        check_frame(timeline, i, delays[i], starts[i], i); /* no cover */
        check_seek(timeline, i, starts[i], delays[i]);
    }
    check_at(timeline, 0u, 0u, 0u, 0u, 580u);
    check_at(timeline, 79u, 0u, 0u, 79u, 580u);
    check_at(timeline, 80u, 1u, 0u, 80u, 580u);
    check_at(timeline, 240u, 2u, 0u, 240u, 580u);
    check_at(timeline, 480u, 3u, 0u, 480u, 580u);
    check_at(timeline, 579u, 3u, 0u, 579u, 580u); /* 579 is iteration 0 */
    check_at(timeline, 580u, 0u, 1u, 0u, 580u);
    check_at(timeline, 1160u, 0u, 2u, 0u, 580u);
    check_at(timeline, 1739u, 3u, 2u, 579u, 580u);
    check_at_error(timeline, 1740u);
    check_at_error(timeline, UINT64_MAX);
    {
        QwiTimelinePosition pos = pos_init();
        CHECK_OK(qwi_timeline_at(timeline, 1739u, &pos));
        CHECK(pos.frame_index == 3u && pos.iteration == 2u && pos.frame_local_ms == 99u);
        CHECK(pos.local_ms == 579u && pos.iteration_start_ms == 1160u);
    }
    qwi_timeline_release(timeline);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* GIF optimized: delays 60/120/180/90, total 450, loops 0/has_loop 1 = infinite. */
static void test_gif_optimized_infinite(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiTimeline *timeline = open_timeline(context, "gif/anim-12x8-optimized.gif", &source, &bytes,
                                          &size);
    QwiTimelineInfo info = info_init();
    static const uint32_t delays[4] = { 60u, 120u, 180u, 90u };
    static const uint64_t starts[4] = { 0u, 60u, 180u, 360u };
    QwiTimelinePosition pos = pos_init();
    uint32_t i;

    CHECK_OK(qwi_timeline_info(timeline, &info));
    CHECK(info.frame_count == 4u);
    CHECK(info.total_duration_ms == 450u);
    CHECK(info.has_loop == 1u && info.loops == 0u); /* infinite */
    for (i = 0u; i < 4u; ++i) {
        check_frame(timeline, i, delays[i], starts[i], i);
    }
    check_at(timeline, 0u, 0u, 0u, 0u, 450u);
    check_at(timeline, 10000u, 1u, 22u, 100u, 450u); /* lead tuple (1,22,40): 40 is frame-local */
    {
        QwiTimelinePosition p10 = pos_init();
        CHECK_OK(qwi_timeline_at(timeline, 10000u, &p10));
        CHECK(p10.frame_index == 1u && p10.iteration == 22u);
        CHECK(p10.local_ms == 100u && p10.frame_start_ms == 60u && p10.frame_local_ms == 40u);
        CHECK(p10.iteration_start_ms == 9900u);
    }
    check_at(timeline, 450u, 0u, 1u, 0u, 450u);
    check_at(timeline, 451u, 0u, 1u, 1u, 450u);
    /* infinite: no finite limit, any uint64 time wraps */
    CHECK_OK(qwi_timeline_at(timeline, UINT64_MAX, &pos));
    CHECK(pos.frame_index == 0u);
    CHECK(pos.iteration == UINT64_MAX / 450u);
    CHECK(pos.local_ms == UINT64_MAX % 450u);
    CHECK(pos.iteration_start_ms == (UINT64_MAX / 450u) * 450u);
    CHECK(pos.local_ms == 15u);
    /* another very large point with a non-zero frame */
    CHECK_OK(qwi_timeline_at(timeline, UINT64_MAX - 449u, &pos));
    CHECK(pos.frame_index == 0u);
    CHECK(pos.local_ms == 16u);
    qwi_timeline_release(timeline);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* Animated WebP: delays 70/140/210/280, total 700, loops 2. */
static void test_webp(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiTimeline *timeline = open_timeline(context, "webp/anim-12x8-lossless.webp", &source,
                                          &bytes, &size);
    QwiTimelineInfo info = info_init();
    static const uint32_t delays[4] = { 70u, 140u, 210u, 280u };
    static const uint64_t starts[4] = { 0u, 70u, 210u, 420u };
    uint32_t i;

    CHECK_OK(qwi_timeline_info(timeline, &info));
    CHECK(info.frame_count == 4u);
    CHECK(info.total_duration_ms == 700u);
    CHECK(info.has_loop == 1u && info.loops == 2u);
    for (i = 0u; i < 4u; ++i) {
        check_frame(timeline, i, delays[i], starts[i], i);
        check_seek(timeline, i, starts[i], delays[i]);
    }
    check_at(timeline, 0u, 0u, 0u, 0u, 700u);
    check_at(timeline, 69u, 0u, 0u, 69u, 700u);
    check_at(timeline, 70u, 1u, 0u, 70u, 700u);
    check_at(timeline, 210u, 2u, 0u, 210u, 700u);
    check_at(timeline, 420u, 3u, 0u, 420u, 700u);
    check_at(timeline, 700u, 0u, 1u, 0u, 700u);
    check_at(timeline, 1399u, 3u, 1u, 699u, 700u);
    check_at_error(timeline, 1400u);
    check_at_error(timeline, 1401u);
    check_at_error(timeline, UINT64_MAX);

    qwi_timeline_release(timeline);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

static void test_not_animated(void)
{
    QwiContext *context = new_context();
    static const char *const files[] = {
        "png/rgba-pattern-9x7.png",
        "jpg/photo-513x257-q90-420.jpg",
        "tiff/pages-3.tif"
    };
    size_t f;

    for (f = 0u; f < sizeof(files) / sizeof(files[0]); ++f) {
        size_t size = 0u;
        uint8_t *bytes = load_corpus(files[f], &size);
        QwiSource *source = NULL;
        QwiTimeline *timeline = NULL;
        CHECK(bytes != NULL);
        if (bytes == NULL) {
            continue;
        }
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK_ERROR(qwi_timeline_create(source, &timeline), QWI_E_UNSUPPORTED,
                    QWI_ERROR_UNSUPPORTED, "timeline.not_animated");
        CHECK(timeline == NULL);
        /* the source still works: frame facts remain available (TIFF pages). */
        if (f == 2u) {
            QwiFrameInfo fi;
            memset(&fi, 0, sizeof(fi));
            fi.struct_size = (uint32_t)sizeof(fi);
            fi.version = (uint32_t)QWI_BROWSE_API_VERSION;
            CHECK_OK(qwi_source_frame_info(source, 0u, &fi));
            CHECK(fi.kind == (uint32_t)QWI_FRAME_PAGE);
        }
        qwi_source_release(source);
        free(bytes);
    }
    qwi_context_release(context);
}

/* Render a view frame and compare it byte-exactly with the lead reference. */
static void readback_check(QwiSource *source, QwiView *view, uint32_t view_frame,
                           const char *reference_name)
{
    QwiFrameInfo fi;
    QwiViewRequest req;
    QwiViewResult res = view_result_init();
    QwiBuffer *buffer = NULL;
    size_t ref_size = 0u;
    uint8_t *ref = NULL;

    memset(&fi, 0, sizeof(fi));
    fi.struct_size = (uint32_t)sizeof(fi);
    fi.version = (uint32_t)QWI_BROWSE_API_VERSION;
    CHECK_OK(qwi_source_frame_info(source, view_frame, &fi));

    req = base_request(fi.display_width, fi.display_height);
    req.frame = view_frame;
    CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
    CHECK(buffer != NULL);
    ref = load_ref(reference_name, &ref_size);
    CHECK(ref != NULL);
    if (buffer != NULL && ref != NULL) {
        size_t got = 0u;
        const uint8_t *pixels = qwi_buffer_data(buffer, &got);
        CHECK(pixels != NULL);
        CHECK(got == ref_size);
        CHECK(got == (size_t)fi.display_width * (size_t)fi.display_height * 4u);
        CHECK(pixels != NULL && memcmp(pixels, ref, ref_size) == 0);
    }
    free(ref);
    qwi_buffer_release(buffer);
}

static void readback_animation(QwiContext *context, const char *relative,
                               const char *const *reference_names, uint32_t reference_count,
                               int cover)
{
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiTimeline *timeline = NULL;
    QwiView *view = NULL;
    QwiTimelineInfo info = info_init();
    uint32_t i;
    QwiSourceInfo si;

    timeline = open_timeline(context, relative, &source, &bytes, &size);
    CHECK(timeline != NULL);
    if (timeline == NULL) {
        return;
    }
    CHECK_OK(qwi_timeline_info(timeline, &info));
    CHECK(info.frame_count == reference_count);
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    memset(&si, 0, sizeof(si));
    si.struct_size = (uint32_t)sizeof(si);
    si.version = (uint32_t)QWI_BROWSE_API_VERSION;
    CHECK_OK(qwi_source_info(source, &si));

    if (cover) {
        /* cover is view frame 0 and excluded from the timeline */
        CHECK(si.has_cover == 1u);
        CHECK(si.frame_count == info.frame_count + 1u);
        readback_check(source, view, 0u, "apng-cover.rgba");
    } else {
        CHECK(si.has_cover == 0u);
        CHECK(si.frame_count == info.frame_count);
    }
    for (i = 0u; i < reference_count; ++i) {
        QwiTimelineFrame fr = frame_init();
        CHECK_OK(qwi_timeline_frame(timeline, i, &fr));
        if (cover) {
            CHECK(fr.view_frame_index == i + 1u); /* mapping: animation index + 1 */
        } else {
            CHECK(fr.view_frame_index == i);
        }
        readback_check(source, view, fr.view_frame_index, reference_names[i]);
    }
    qwi_view_release(view);
    qwi_timeline_release(timeline);
    qwi_source_release(source);
    free(bytes);
}

static void test_reference_readback(void)
{
    QwiContext *context = new_context();
    static const char *const apng_refs[5] = {
        "apng-frame0.rgba", "apng-frame1.rgba", "apng-frame2.rgba", "apng-frame3.rgba",
        "apng-frame4.rgba"
    };
    static const char *const cover_refs[2] = { "apng-cover-frame0.rgba",
                                               "apng-cover-frame1.rgba" };
    static const char *const gif_refs[4] = { "gif-frame0.rgba", "gif-frame1.rgba",
                                             "gif-frame2.rgba", "gif-frame3.rgba" };
    static const char *const gif_opt_refs[4] = { "gif-opt-frame0.rgba", "gif-opt-frame1.rgba",
                                                 "gif-opt-frame2.rgba", "gif-opt-frame3.rgba" };
    static const char *const webp_refs[4] = { "webp-frame0.rgba", "webp-frame1.rgba",
                                              "webp-frame2.rgba", "webp-frame3.rgba" };
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiView *view = NULL;
    uint32_t i;

    readback_animation(context, "apng/anim-blend-dispose-8x6.png", apng_refs, 5u, 0);
    readback_animation(context, "apng/cover-plus-anim-8x6.png", cover_refs, 2u, 1);
    readback_animation(context, "gif/anim-12x8-dispose2.gif", gif_refs, 4u, 0);
    readback_animation(context, "gif/anim-12x8-optimized.gif", gif_opt_refs, 4u, 0);
    readback_animation(context, "webp/anim-12x8-lossless.webp", webp_refs, 4u, 0);

    /* multi-page TIFF: no timeline, but pages 0..2 read back exactly through
     * the view (pages are addressed via source frame_info). */
    bytes = load_corpus("tiff/pages-3.tif", &size);
    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    for (i = 0u; i < 3u; ++i) {
        static const char *const tiff_refs[3] = { "tiff-page0.rgba", "tiff-page1.rgba",
                                                  "tiff-page2.rgba" };
        readback_check(source, view, i, tiff_refs[i]);
    }
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

static void test_reserved_and_headers(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiTimeline *timeline = open_timeline(context, "apng/anim-blend-dispose-8x6.png", &source,
                                          &bytes, &size);
    QwiTimelineInfo info = info_init();
    QwiTimelineFrame fr = frame_init();
    QwiTimelinePosition pos = pos_init();

    /* struct_size / version headers */
    info = info_init();
    info.struct_size -= 4u;
    CHECK_ERROR(qwi_timeline_info(timeline, &info), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.struct_size");
    CHECK(info.struct_size == 0u);
    info = info_init();
    info.version = 9u;
    CHECK_ERROR(qwi_timeline_info(timeline, &info), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.version");
    fr = frame_init();
    fr.struct_size -= 4u;
    CHECK_ERROR(qwi_timeline_frame(timeline, 0u, &fr), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.struct_size");
    fr = frame_init();
    fr.version = 2u;
    CHECK_ERROR(qwi_timeline_frame(timeline, 0u, &fr), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.version");
    pos = pos_init();
    pos.struct_size -= 4u;
    CHECK_ERROR(qwi_timeline_at(timeline, 0u, &pos), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.struct_size");
    pos = pos_init();
    pos.version = 2u;
    CHECK_ERROR(qwi_timeline_at(timeline, 0u, &pos), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.version");
    pos = pos_init();
    pos.struct_size -= 4u;
    CHECK_ERROR(qwi_timeline_seek_index(timeline, 0u, &pos), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    pos = pos_init();
    pos.version = 2u;
    CHECK_ERROR(qwi_timeline_seek_index(timeline, 0u, &pos), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");

    /* reserved words must be 0 */
    info = info_init();
    info.reserved0 = 1u;
    CHECK_ERROR(qwi_timeline_info(timeline, &info), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
    info = info_init();
    info.reserved[0] = 1u;
    CHECK_ERROR(qwi_timeline_info(timeline, &info), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
    fr = frame_init();
    fr.reserved0 = 1u;
    CHECK_ERROR(qwi_timeline_frame(timeline, 0u, &fr), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
    fr = frame_init();
    fr.reserved[0] = 1u;
    CHECK_ERROR(qwi_timeline_frame(timeline, 0u, &fr), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
    pos = pos_init();
    pos.reserved0 = 1u;
    CHECK_ERROR(qwi_timeline_at(timeline, 0u, &pos), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
    pos = pos_init();
    pos.reserved0 = 1u;
    CHECK_ERROR(qwi_timeline_seek_index(timeline, 0u, &pos), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");

    qwi_timeline_release(timeline);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

static void test_source_reference_and_shutdown(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = NULL;
    QwiSource *source = NULL;
    QwiTimeline *timeline = open_timeline(context, "webp/anim-12x8-lossless.webp", &source, &bytes,
                                          &size);
    QwiTimelineInfo info = info_init();
    QwiTimelinePosition pos = pos_init();
    QwiSource *late_source = NULL;
    QwiTimeline *late_timeline = NULL;

    /* releasing the source does not invalidate the timeline (source ref held) */
    qwi_source_release(source);
    source = NULL;
    CHECK_OK(qwi_timeline_info(timeline, &info));
    CHECK(info.frame_count == 4u && info.total_duration_ms == 700u);
    CHECK_OK(qwi_timeline_at(timeline, 700u, &pos));
    CHECK(pos.frame_index == 0u && pos.iteration == 1u);

    /* shutdown: timeline_create is new work -> context.closed; queries work */
    CHECK_OK(qwi_context_shutdown(context, QWI_WAIT_INFINITE));
    CHECK_ERROR(qwi_timeline_create(NULL, &late_timeline), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_source_open_bytes(context, bytes, size, NULL, &late_source), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "context.closed");
    CHECK_OK(qwi_timeline_info(timeline, &info));
    CHECK(info.total_duration_ms == 700u);
    CHECK_ERROR(qwi_timeline_frame(timeline, 0u, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    {
        QwiTimelineFrame fr = frame_init();
        CHECK_OK(qwi_timeline_frame(timeline, 0u, &fr));
        CHECK(fr.delay_ms == 70u);
    }
    CHECK_OK(qwi_timeline_at(timeline, 0u, &pos));
    CHECK_OK(qwi_timeline_seek_index(timeline, 2u, &pos));
    CHECK(pos.frame_index == 2u && pos.local_ms == 210u);
    qwi_timeline_release(timeline);
    qwi_context_release(context);
    free(bytes);
    (void)late_timeline;
}

int main(void)
{
    test_layout_and_arguments();
    test_apng_blend_dispose();
    test_apng_cover();
    test_gif_dispose2();
    test_gif_optimized_infinite();
    test_webp();
    test_not_animated();
    test_reference_readback();
    test_reserved_and_headers();
    test_source_reference_and_shutdown();
    TEST_MAIN_REPORT("qwi_timeline_test");
}
