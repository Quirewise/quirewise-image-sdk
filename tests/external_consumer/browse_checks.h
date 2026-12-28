/*
 * M6-1 browse checks shared by the external C11 and C++17 consumers.
 *
 * This header is included by consumer.c and consumer.cpp after
 * <quirewise/image_sdk/qwi.h>.  It only uses the installed public headers and
 * the real shared library.  The corpus directory is passed as argv[1] (the
 * lead's frozen m6-c1 corpus copy, not an internal path compiled in here).
 *
 * Compiles as C11 and C++17 (no designated initializers, no compound
 * literals with C++-only constructs).
 */
#ifndef QWI_CONSUMER_BROWSE_CHECKS_H
#define QWI_CONSUMER_BROWSE_CHECKS_H

#include <quirewise/image_sdk/qwi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int qwi_consumer_browse_failures = 0;

#define QCB_CHECK(condition)                                                             \
    do {                                                                                 \
        if (!(condition)) {                                                              \
            fprintf(stderr, "external browse FAIL %s:%d: %s\n", __FILE__, __LINE__,      \
                    #condition);                                                         \
            qwi_consumer_browse_failures++;                                              \
        }                                                                                \
    } while (0)

static QwiSourceInfo qcb_source_info(void)
{
    QwiSourceInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return info;
}

static QwiFrameInfo qcb_frame_info(void)
{
    QwiFrameInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return info;
}

static QwiThumbnailInfo qcb_thumbnail_info(void)
{
    QwiThumbnailInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return info;
}

static QwiThumbnailOptions qcb_thumbnail_options(void)
{
    QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
    return options;
}

static unsigned char *qcb_load(const char *directory, const char *relative, size_t *out_size)
{
    char path[1400];
    FILE *file;
    long length;
    unsigned char *data;

    *out_size = 0u;
    (void)snprintf(path, sizeof(path), "%s/%s", directory, relative);
    file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "external browse: cannot open %s\n", path);
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    rewind(file);
    if (length < 0) {
        fclose(file);
        return NULL;
    }
    data = (unsigned char *)malloc((size_t)length > 0u ? (size_t)length : 1u);
    if (data == NULL) {
        fclose(file);
        return NULL;
    }
    if (length > 0 && fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

typedef struct QcbReader {
    const unsigned char *data;
    size_t size;
    unsigned long calls;
    unsigned long violations;
} QcbReader;

static size_t qcb_read_at(void *user, uint64_t offset, uint8_t *dst, size_t size)
{
    QcbReader *reader = (QcbReader *)user;
    size_t available;
    reader->calls++;
    if (offset > reader->size || size > reader->size - (size_t)offset) {
        reader->violations++;
        return 0u;
    }
    available = reader->size - (size_t)offset;
    if (available > size) {
        available = size;
    }
    memcpy(dst, reader->data + offset, available);
    return available;
}

/*
 * Returns the number of failures (0 = all good).  Uses connection-local
 * contexts only; nothing here is shared with the editing checks of the
 * consumer.
 */
static int qwi_consumer_browse_checks(const char *corpus_directory)
{
    QwiBrowseAbiCheck gate = QWI_BROWSE_ABI_CHECK_INIT;
    QwiFormatCaps caps;
    QwiContext *context = NULL;
    QwiContext *origin = NULL;
    QwiSourceInfo info;
    QwiFrameInfo frame;
    QwiThumbnailOptions options;
    QwiThumbnailInfo thumb_info;
    QwiSource *source = NULL;
    QwiBuffer *buffer = NULL;
    QwiBufferInfo buffer_info;
    QwiStatus status;
    QwiErrorInfo error;
    size_t size = 0u;
    unsigned char *bytes;
    int loaded;

    qwi_consumer_browse_failures = 0;
    QCB_CHECK(qwi_browse_abi_check(&gate) == QWI_OK);
    QCB_CHECK(QWI_BROWSE_API_VERSION == 1u);
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = (uint32_t)sizeof(caps);
    caps.version = (uint32_t)QWI_BROWSE_API_VERSION;
    QCB_CHECK(qwi_format_capabilities("png", &caps) == QWI_OK);
    QCB_CHECK(strcmp(caps.format, "png") == 0);
    QCB_CHECK(qwi_context_create(NULL, &context) == QWI_OK);
    if (context == NULL) {
        return qwi_consumer_browse_failures + 1;
    }

    /* --- static PNG: probe, open, frame facts, thumbnail, lifetime --- */
    bytes = qcb_load(corpus_directory, "png/rgba-pattern-9x7.png", &size);
    QCB_CHECK(bytes != NULL);
    loaded = bytes != NULL;
    if (loaded) {
        info = qcb_source_info();
        QCB_CHECK(qwi_probe_bytes(bytes, size, &info) == QWI_OK);
        QCB_CHECK(info.detect == (uint32_t)QWI_DETECT_SUPPORTED);
        QCB_CHECK(strcmp(info.format, "png") == 0);
        QCB_CHECK(info.stored_width == 9u && info.stored_height == 7u);
        QCB_CHECK(info.display_width == 9u && info.display_height == 7u);
        QCB_CHECK(info.frame_count == 1u && info.alpha == (uint32_t)QWI_ALPHA_STRAIGHT);
        QCB_CHECK(qwi_context_create(NULL, &origin) == QWI_OK);
        if (origin != NULL) {
            QCB_CHECK(qwi_source_open_bytes(origin, bytes, size, NULL, &source) == QWI_OK);
        }
        QCB_CHECK(source != NULL);
        if (source != NULL) {
            QwiSource *shared = NULL;
            QwiSourceInfo again = qcb_source_info();
            QCB_CHECK(qwi_source_info(source, &again) == QWI_OK);
            QCB_CHECK(again.total_bytes == (uint64_t)size);
            QCB_CHECK(again.requested_bytes == (uint64_t)size);
            QCB_CHECK(again.content_tag != 0u);
            frame = qcb_frame_info();
            QCB_CHECK(qwi_source_frame_info(source, 0u, &frame) == QWI_OK);
            QCB_CHECK(frame.kind == (uint32_t)QWI_FRAME_DEFAULT);
            QCB_CHECK(frame.width == 9u && frame.height == 7u);
            options = qcb_thumbnail_options();
            options.box_width = 256u;
            options.box_height = 256u;
            thumb_info = qcb_thumbnail_info();
            QCB_CHECK(qwi_source_thumbnail(source, &options, &buffer, &thumb_info) == QWI_OK);
            QCB_CHECK(buffer != NULL);
            if (buffer != NULL) {
                QCB_CHECK(thumb_info.width == 9u && thumb_info.height == 7u);
                QCB_CHECK(thumb_info.source == (uint32_t)QWI_THUMB_FULL_DECODE_SAMPLED);
                QCB_CHECK(qwi_buffer_info(buffer, &buffer_info) == QWI_OK);
                QCB_CHECK(buffer_info.format == (uint32_t)QWI_BUFFER_RGBA8);
                QCB_CHECK(buffer_info.size == 9u * 7u * 4u);
            }
            QCB_CHECK(qwi_source_share(source, context, &shared) == QWI_OK);
            QCB_CHECK(shared != NULL);
            if (shared != NULL) {
                QwiSourceInfo shared_info = qcb_source_info();
                QCB_CHECK(qwi_source_info(shared, &shared_info) == QWI_OK);
                QCB_CHECK(shared_info.requested_bytes == 0u && shared_info.read_bytes == 0u);
                QCB_CHECK(shared_info.content_tag == again.content_tag);
            }
            qwi_source_release(source);
            source = NULL;
            qwi_source_release(source); /* NULL release is a no-op */
            /* a returned buffer survives source release (it is context-owned) */
            if (buffer != NULL) {
                size_t data_size = 0u;
                const uint8_t *data = qwi_buffer_data(buffer, &data_size);
                QCB_CHECK(data != NULL && data_size == 9u * 7u * 4u);
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
            /* the shared handle (owned by `context`) survives release of the
             * context that owned the original source */
            qwi_context_release(origin);
            origin = NULL;
            if (shared != NULL) {
                QwiSourceInfo survivor = qcb_source_info();
                QCB_CHECK(qwi_source_info(shared, &survivor) == QWI_OK);
                QCB_CHECK(survivor.stored_width == 9u);
                QCB_CHECK(survivor.requested_bytes == 0u);
                qwi_source_release(shared);
            }
        }
        /* unknown / corrupt / over-limit classification */
        {
            QwiSource *bad = NULL;
            size_t bad_size = 0u;
            unsigned char *unknown = qcb_load(corpus_directory, "bad/unknown.bin", &bad_size);
            unsigned char *huge = qcb_load(corpus_directory,
                                          "bad/huge-100000x100000.png", &bad_size);
            size_t empty_size = 0u;
            unsigned char *empty = qcb_load(corpus_directory, "bad/empty.bin", &empty_size);
            if (unknown != NULL) {
                info = qcb_source_info();
                QCB_CHECK(qwi_probe_bytes(unknown, bad_size, &info) == QWI_OK);
                QCB_CHECK(info.detect == (uint32_t)QWI_DETECT_UNKNOWN);
                QCB_CHECK(qwi_source_open_bytes(context, unknown, bad_size, NULL, &bad) ==
                          QWI_E_UNSUPPORTED);
                QCB_CHECK(qwi_error_get(&error) == QWI_E_UNSUPPORTED);
                QCB_CHECK(strcmp(error.detail, "probe.unknown_format") == 0);
                QCB_CHECK(bad == NULL);
            }
            if (empty != NULL) {
                info = qcb_source_info();
                QCB_CHECK(qwi_probe_bytes(empty, empty_size, &info) == QWI_OK);
                QCB_CHECK(info.detect == (uint32_t)QWI_DETECT_CORRUPT);
                QCB_CHECK(qwi_source_open_bytes(context, empty, empty_size, NULL, &bad) ==
                          QWI_E_CORRUPT);
                QCB_CHECK(qwi_error_get(&error) == QWI_E_CORRUPT);
                QCB_CHECK(strcmp(error.detail, "input.empty") == 0);
            }
            if (huge != NULL) {
                info = qcb_source_info();
                QCB_CHECK(qwi_probe_bytes(huge, bad_size, &info) == QWI_OK);
                QCB_CHECK(info.detect == (uint32_t)QWI_DETECT_SUPPORTED);
                QCB_CHECK(info.stored_width == 100000u && info.stored_height == 100000u);
                QCB_CHECK(qwi_source_open_bytes(context, huge, bad_size, NULL, &bad) == QWI_E_LIMIT);
                QCB_CHECK(qwi_error_get(&error) == QWI_E_LIMIT);
                QCB_CHECK(strcmp(error.detail, "limit.dimension") == 0);
                QCB_CHECK(bad == NULL);
            }
            free(unknown);
            free(huge);
            free(empty);
        }
        free(bytes);
    }

    /* --- EXIF orientation: browse display dims, thumbnail, editing unchanged --- */
    bytes = qcb_load(corpus_directory, "jpg/orient6-32x20.jpg", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        info = qcb_source_info();
        QCB_CHECK(qwi_probe_bytes(bytes, size, &info) == QWI_OK);
        QCB_CHECK(info.orientation == 6u);
        QCB_CHECK(info.stored_width == 32u && info.stored_height == 20u);
        QCB_CHECK(info.display_width == 20u && info.display_height == 32u);
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        if (source != NULL) {
            options = qcb_thumbnail_options();
            options.box_width = 64u;
            options.box_height = 64u;
            thumb_info = qcb_thumbnail_info();
            QCB_CHECK(qwi_source_thumbnail(source, &options, &buffer, &thumb_info) == QWI_OK);
            QCB_CHECK(thumb_info.width == 20u && thumb_info.height == 32u);
            QCB_CHECK(thumb_info.orientation_applied == 1u);
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
            qwi_source_release(source);
            source = NULL;
        }
        {   /* editing API keeps the stored orientation */
            QwiProject *project = NULL;
            QwiSnapshot *snapshot = NULL;
            QwiBuffer *render = NULL;
            if (qwi_open_bytes(context, bytes, size, &project) == QWI_OK &&
                qwi_snapshot(project, &snapshot) == QWI_OK &&
                qwi_render(snapshot, &render) == QWI_OK) {
                QCB_CHECK(qwi_buffer_info(render, &buffer_info) == QWI_OK);
                QCB_CHECK(buffer_info.width == 32u && buffer_info.height == 20u);
                qwi_buffer_release(render);
            } else {
                QCB_CHECK(0);
            }
            qwi_snapshot_release(snapshot);
            qwi_project_release(project);
        }
        free(bytes);
    }

    /* --- APNG cover vs animation frames --- */
    bytes = qcb_load(corpus_directory, "apng/cover-plus-anim-8x6.png", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        info = qcb_source_info();
        QCB_CHECK(qwi_probe_bytes(bytes, size, &info) == QWI_OK);
        QCB_CHECK(info.has_cover == 1u);
        QCB_CHECK(info.animation_frame_count == 2u && info.page_count == 0u);
        QCB_CHECK(info.frame_count == 3u);
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        if (source != NULL) {
            frame = qcb_frame_info();
            QCB_CHECK(qwi_source_frame_info(source, 0u, &frame) == QWI_OK);
            QCB_CHECK(frame.kind == (uint32_t)QWI_FRAME_COVER);
            QCB_CHECK(frame.delay_ms == 0u && frame.has_loop == 0u);
            frame = qcb_frame_info();
            QCB_CHECK(qwi_source_frame_info(source, 1u, &frame) == QWI_OK);
            QCB_CHECK(frame.kind == (uint32_t)QWI_FRAME_ANIMATION && frame.delay_ms == 200u);
            QCB_CHECK(frame.has_loop == 1u && frame.loops == 1u);
            options = qcb_thumbnail_options();
            options.box_width = 8u;
            options.box_height = 8u;
            options.frame = 1u;
            thumb_info = qcb_thumbnail_info();
            QCB_CHECK(qwi_source_thumbnail(source, &options, &buffer, &thumb_info) == QWI_OK);
            QCB_CHECK(thumb_info.width == 8u && thumb_info.height == 6u);
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
            qwi_source_release(source);
            source = NULL;
        }
        free(bytes);
    }

    /* --- multi-page TIFF: per-page dimensions --- */
    bytes = qcb_load(corpus_directory, "tiff/pages-3.tif", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        static const uint32_t widths[3] = { 6u, 3u, 8u };
        static const uint32_t heights[3] = { 4u, 5u, 2u };
        unsigned int k;
        info = qcb_source_info();
        QCB_CHECK(qwi_probe_bytes(bytes, size, &info) == QWI_OK);
        QCB_CHECK(info.page_count == 3u && info.animation_frame_count == 0u);
        QCB_CHECK(info.alpha == (uint32_t)QWI_ALPHA_STRAIGHT); /* m63 TIFF ExtraSamples=2 */
        QCB_CHECK((info.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        if (source != NULL) {
            for (k = 0u; k < 3u; ++k) {
                frame = qcb_frame_info();
                QCB_CHECK(qwi_source_frame_info(source, k, &frame) == QWI_OK);
                QCB_CHECK(frame.kind == (uint32_t)QWI_FRAME_PAGE);
                QCB_CHECK(frame.width == widths[k] && frame.height == heights[k]);
                QCB_CHECK(frame.display_width == widths[k] && frame.display_height == heights[k]);
            }
            options = qcb_thumbnail_options();
            options.box_width = 16u;
            options.box_height = 16u;
            options.flags = (uint32_t)QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT;
            thumb_info = qcb_thumbnail_info();
            status = qwi_source_thumbnail(source, &options, &buffer, &thumb_info);
            QCB_CHECK(status == QWI_OK); /* m63 straight-alpha TIFF: exact alpha succeeds */
            QCB_CHECK(buffer != NULL);
            QCB_CHECK((thumb_info.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
            qwi_source_release(source);
            source = NULL;
        }
        free(bytes);
    }

    /* --- GIF: straight alpha is preserved and exact-alpha requests succeed --- */
    bytes = qcb_load(corpus_directory, "gif/anim-12x8-dispose2.gif", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        info = qcb_source_info();
        QCB_CHECK(qwi_probe_bytes(bytes, size, &info) == QWI_OK);
        QCB_CHECK(info.alpha == (uint32_t)QWI_ALPHA_STRAIGHT);
        QCB_CHECK((info.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        if (source != NULL) {
            options = qcb_thumbnail_options();
            options.box_width = 16u;
            options.box_height = 16u;
            options.flags = (uint32_t)QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT;
            thumb_info = qcb_thumbnail_info();
            status = qwi_source_thumbnail(source, &options, &buffer, &thumb_info);
            QCB_CHECK(status == QWI_OK);
            QCB_CHECK(buffer != NULL);
            QCB_CHECK((thumb_info.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
            qwi_source_release(source);
            source = NULL;
        }
        free(bytes);
    }

    /* --- positional reader: bounded reads and truthful counters --- */
    bytes = qcb_load(corpus_directory, "jpg/photo-513x257-q90-420.jpg", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        QcbReader reader;
        memset(&reader, 0, sizeof(reader));
        reader.data = bytes;
        reader.size = size;
        QCB_CHECK(qwi_source_open_readat(context, (uint64_t)size, qcb_read_at, &reader, NULL,
                                         &source) == QWI_OK);
        QCB_CHECK(source != NULL);
        if (source != NULL) {
            QwiSourceInfo reader_info = qcb_source_info();
            QCB_CHECK(qwi_source_info(source, &reader_info) == QWI_OK);
            QCB_CHECK((reader_info.flags & (uint32_t)QWI_SOURCE_FLAG_READER_BACKED) != 0u);
            QCB_CHECK(reader_info.requested_bytes == (uint64_t)size);
            QCB_CHECK(reader_info.read_bytes == (uint64_t)size);
            QCB_CHECK(reader.violations == 0u);
            QCB_CHECK(reader.calls > 0u);
            options = qcb_thumbnail_options();
            options.box_width = 64u;
            options.box_height = 64u;
            thumb_info = qcb_thumbnail_info();
            QCB_CHECK(qwi_source_thumbnail(source, &options, &buffer, &thumb_info) == QWI_OK);
            QCB_CHECK(thumb_info.width == 64u && thumb_info.height == 32u);
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
            {
                QwiSource *other = NULL;
                QCB_CHECK(qwi_source_share(source, context, &other) == QWI_E_UNSUPPORTED);
                QCB_CHECK(qwi_error_get(&error) == QWI_E_UNSUPPORTED);
                QCB_CHECK(strcmp(error.detail, "source.not_shareable") == 0);
                QCB_CHECK(other == NULL);
            }
            qwi_source_release(source);
            source = NULL;
        }
        free(bytes);
    }

    qwi_context_release(origin);
    qwi_context_release(context);
    return qwi_consumer_browse_failures;
}


/* ------------------------------------------------------------------------- */
/* M6-2 view / estimate / budget (installed-prefix external checks)          */
/* ------------------------------------------------------------------------- */

static QwiViewRequest qcb_view_request(uint32_t vw, uint32_t vh)
{
    QwiViewRequest req = QWI_VIEW_REQUEST_INIT;
    req.viewport_width = vw;
    req.viewport_height = vh;
    return req;
}

static QwiViewOptions qcb_view_options(void)
{
    QwiViewOptions options = QWI_VIEW_OPTIONS_INIT;
    return options;
}

static QwiBudget qcb_budget(void)
{
    QwiBudget budget = QWI_BUDGET_INIT;
    return budget;
}

static QwiViewCost qcb_view_cost(void)
{
    QwiViewCost cost;
    memset(&cost, 0, sizeof(cost));
    cost.struct_size = (uint32_t)sizeof(cost);
    cost.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return cost;
}

static int qwi_consumer_view_checks(const char *corpus_directory)
{
    QwiContext *context = NULL;
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiViewOptions options;
    QwiViewRequest req;
    QwiViewCost cost;
    QwiViewResult result;
    QwiBuffer *buffer = NULL;
    QwiSourceInfo info;
    QwiThumbnailOptions toptions;
    QwiThumbnailInfo tinfo;
    QwiBudget budget;
    QwiErrorInfo error;
    size_t size = 0u;
    size_t n = 0u;
    unsigned char *bytes;
    const unsigned char *pixels;
    const unsigned char *tpixels;
    int failures_before = qwi_consumer_browse_failures;

    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    QCB_CHECK(qwi_context_create(NULL, &context) == QWI_OK);
    if (context == NULL) {
        return 1;
    }
    bytes = qcb_load(corpus_directory, "png/rgba-pattern-9x7.png", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        options = qcb_view_options();
        QCB_CHECK(options.orientation == (uint32_t)QWI_ORIENTATION_APPLY);
        QCB_CHECK(options.colour_policy == (uint32_t)QWI_COLOUR_CODEC_RGBA8);
        QCB_CHECK(qwi_view_create(context, source, NULL, &view) == QWI_OK);
        if (view != NULL) {
            req = qcb_view_request(9u, 7u);
            memset(&cost, 0, sizeof(cost));
            cost.struct_size = (uint32_t)sizeof(cost);
            cost.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_estimate(view, &req, &cost) == QWI_OK);
            QCB_CHECK(cost.decoded_bytes == 9u * 7u * 4u);
            QCB_CHECK(cost.working_bytes == 9u * 7u * 4u);
            QCB_CHECK(cost.output_bytes == 9u * 7u * 4u);
            QCB_CHECK(cost.flags == (uint32_t)QWI_VIEW_FLAG_POST_CROP);
            memset(&result, 0, sizeof(result));
            result.struct_size = (uint32_t)sizeof(result);
            result.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_render(view, &req, &buffer, &result) == QWI_OK);
            QCB_CHECK(buffer != NULL);
            QCB_CHECK(result.width == 9u && result.height == 7u);
            QCB_CHECK(result.flags == (uint32_t)QWI_VIEW_FLAG_POST_CROP);
            QCB_CHECK(result.decoded_bytes == cost.decoded_bytes);
            QCB_CHECK(result.working_bytes == cost.working_bytes);
            QCB_CHECK(result.output_bytes == cost.output_bytes);
            QCB_CHECK(result.generation == 1u);
            pixels = qwi_buffer_data(buffer, &n);
            QCB_CHECK(pixels != NULL && n == 9u * 7u * 4u);
            /* same raster as the M6-1 thumbnail at the exact display dims */
            toptions = qcb_thumbnail_options();
            toptions.box_width = 9u;
            toptions.box_height = 7u;
            memset(&tinfo, 0, sizeof(tinfo));
            tinfo.struct_size = (uint32_t)sizeof(tinfo);
            tinfo.version = (uint32_t)QWI_BROWSE_API_VERSION;
            {
                QwiBuffer *tb = NULL;
                size_t tn = 0u;
                QCB_CHECK(qwi_source_thumbnail(source, &toptions, &tb, &tinfo) == QWI_OK);
                if (tb != NULL) {
                    tpixels = qwi_buffer_data(tb, &tn);
                    QCB_CHECK(tpixels != NULL && tn == n &&
                              (pixels == NULL || memcmp(pixels, tpixels, n) == 0));
                    qwi_buffer_release(tb);
                }
            }
            /* one partial tile equals the matching crop of the whole render */
            {
                QwiViewRequest tile = req;
                QwiViewResult tr;
                size_t tn = 0u;
                const unsigned char *tile_pixels;
                QwiBuffer *tile_buffer = NULL;
                tile.tile_x = 3u;
                tile.tile_y = 2u;
                tile.tile_width = 4u;
                tile.tile_height = 3u;
                memset(&tr, 0, sizeof(tr));
                tr.struct_size = (uint32_t)sizeof(tr);
                tr.version = (uint32_t)QWI_BROWSE_API_VERSION;
                QCB_CHECK(qwi_view_render(view, &tile, &tile_buffer, &tr) == QWI_OK);
                QCB_CHECK(tile_buffer != NULL && tr.width == 4u && tr.height == 3u);
                tile_pixels = tile_buffer != NULL ? qwi_buffer_data(tile_buffer, &tn) : NULL;
                QCB_CHECK(tr.generation == 2u);
                QCB_CHECK(tn == 4u * 3u * 4u);
                if (tile_pixels != NULL && pixels != NULL) {
                    QCB_CHECK(memcmp(tile_pixels, pixels + (2u * 9u + 3u) * 4u, 4u * 4u) == 0);
                    QCB_CHECK(memcmp(tile_pixels + 2u * 4u * 4u,
                                     pixels + (4u * 9u + 3u) * 4u, 4u * 4u) == 0);
                }
                qwi_buffer_release(tile_buffer);
            }
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
            /* scale 2/1: scaled dims and SCALED flag; estimate/render parity */
            {
                QwiViewRequest sreq = qcb_view_request(18u, 14u);
                QwiViewCost scost;
                QwiViewResult sres;
                QwiBuffer *sb = NULL;
                sreq.scale_num = 2u;
                sreq.scale_den = 1u;
                memset(&scost, 0, sizeof(scost));
                scost.struct_size = (uint32_t)sizeof(scost);
                scost.version = (uint32_t)QWI_BROWSE_API_VERSION;
                QCB_CHECK(qwi_view_estimate(view, &sreq, &scost) == QWI_OK);
                QCB_CHECK(scost.flags == ((uint32_t)QWI_VIEW_FLAG_POST_CROP |
                                          (uint32_t)QWI_VIEW_FLAG_SCALED));
                QCB_CHECK(scost.scaled_width == 18u && scost.scaled_height == 14u);
                memset(&sres, 0, sizeof(sres));
                sres.struct_size = (uint32_t)sizeof(sres);
                sres.version = (uint32_t)QWI_BROWSE_API_VERSION;
                QCB_CHECK(qwi_view_render(view, &sreq, &sb, &sres) == QWI_OK);
                QCB_CHECK(sb != NULL && sres.width == 18u && sres.height == 14u);
                QCB_CHECK(sres.decoded_bytes == scost.decoded_bytes);
                QCB_CHECK(sres.output_bytes == scost.output_bytes);
                QCB_CHECK(sres.output_bytes == 18u * 14u * 4u);
                if (sb != NULL) {
                    qwi_buffer_release(sb);
                }
            }
            /* frozen error details */
            {
                QwiViewRequest bad = qcb_view_request(9u, 7u);
                bad.frame = 1u;
                QCB_CHECK((cost = qcb_view_cost(), qwi_view_estimate(view, &bad, &cost)) == QWI_E_OUT_OF_RANGE);
                QCB_CHECK(qwi_error_get(&error) == QWI_E_OUT_OF_RANGE);
                QCB_CHECK(strcmp(error.detail, "frame.index") == 0);
                bad = qcb_view_request(9u, 7u);
                bad.tile_x = 8u;
                bad.tile_width = 2u;
                bad.tile_height = 1u;
                QCB_CHECK((cost = qcb_view_cost(), qwi_view_estimate(view, &bad, &cost)) == QWI_E_OUT_OF_RANGE);
                QCB_CHECK(strcmp(error.detail, "view.tile") == 0);
                bad = qcb_view_request(9u, 7u);
                bad.scale_den = 0u;
                QCB_CHECK((cost = qcb_view_cost(), qwi_view_estimate(view, &bad, &cost)) == QWI_E_OUT_OF_RANGE);
                QCB_CHECK(strcmp(error.detail, "view.scale") == 0);
                bad = qcb_view_request(9u, 7u);
                bad.flags = 1u;
                QCB_CHECK((cost = qcb_view_cost(), qwi_view_estimate(view, &bad, &cost)) == QWI_E_INVALID_ARGUMENT);
                QCB_CHECK(strcmp(error.detail, "argument.enum") == 0);
            }
            /* view survives source release */
            qwi_source_release(source);
            source = NULL;
            req = qcb_view_request(9u, 7u);
            memset(&result, 0, sizeof(result));
            result.struct_size = (uint32_t)sizeof(result);
            result.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_render(view, &req, &buffer, &result) == QWI_OK);
            QCB_CHECK(buffer != NULL && result.width == 9u && result.height == 7u);
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
            qwi_view_release(view);
            QCB_CHECK((cost = qcb_view_cost(), qwi_view_estimate(view, &req, &cost)) == QWI_E_CLOSED);
            view = NULL;
        }
        free(bytes);
    }

    /* orientation: APPLY vs STORED */
    bytes = qcb_load(corpus_directory, "jpg/orient6-32x20.jpg", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        QCB_CHECK(qwi_view_create(context, source, NULL, &view) == QWI_OK);
        if (view != NULL) {
            QwiViewCost ocost;
            QwiViewResult ores;
            QwiBuffer *ob = NULL;
            req = qcb_view_request(20u, 32u);
            memset(&ocost, 0, sizeof(ocost));
            ocost.struct_size = (uint32_t)sizeof(ocost);
            ocost.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_estimate(view, &req, &ocost) == QWI_OK);
            QCB_CHECK(ocost.decoded_bytes == 32u * 20u * 3u);
            QCB_CHECK(ocost.working_bytes == 20u * 32u * 4u);
            QCB_CHECK(ocost.decoded_width == 32u && ocost.decoded_height == 20u);
            QCB_CHECK(ocost.display_width == 20u && ocost.display_height == 32u);
            QCB_CHECK((ocost.flags & (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED) != 0u);
            memset(&ores, 0, sizeof(ores));
            ores.struct_size = (uint32_t)sizeof(ores);
            ores.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_render(view, &req, &ob, &ores) == QWI_OK);
            QCB_CHECK(ob != NULL && ores.width == 20u && ores.height == 32u);
            QCB_CHECK(ores.decoded_bytes == ocost.decoded_bytes);
            if (ob != NULL) {
                qwi_buffer_release(ob);
            }
            qwi_view_release(view);
            view = NULL;
        }
        options = qcb_view_options();
        options.orientation = (uint32_t)QWI_ORIENTATION_STORED;
        QCB_CHECK(qwi_view_create(context, source, &options, &view) == QWI_OK);
        if (view != NULL) {
            QwiViewCost scost;
            QwiViewResult sres;
            QwiBuffer *sb = NULL;
            req = qcb_view_request(32u, 20u);
            memset(&scost, 0, sizeof(scost));
            scost.struct_size = (uint32_t)sizeof(scost);
            scost.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_estimate(view, &req, &scost) == QWI_OK);
            QCB_CHECK(scost.flags == (uint32_t)QWI_VIEW_FLAG_POST_CROP);
            memset(&sres, 0, sizeof(sres));
            sres.struct_size = (uint32_t)sizeof(sres);
            sres.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_render(view, &req, &sb, &sres) == QWI_OK);
            QCB_CHECK(sb != NULL && sres.width == 32u && sres.height == 20u);
            QCB_CHECK((sres.flags & (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED) == 0u);
            if (sb != NULL) {
                qwi_buffer_release(sb);
            }
            qwi_view_release(view);
            view = NULL;
        }
        qwi_source_release(source);
        source = NULL;
        free(bytes);
    }

    /* frames: cover APNG index 0 is the cover, 1.. are animation frames */
    bytes = qcb_load(corpus_directory, "apng/cover-plus-anim-8x6.png", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        QCB_CHECK(qwi_view_create(context, source, NULL, &view) == QWI_OK);
        if (view != NULL) {
            unsigned int k;
            for (k = 0u; k < 3u; ++k) {
                QwiViewResult fr;
                QwiBuffer *fb = NULL;
                size_t fn = 0u;
                const unsigned char *fp = NULL;
                req = qcb_view_request(8u, 6u);
                req.frame = k;
                memset(&fr, 0, sizeof(fr));
                fr.struct_size = (uint32_t)sizeof(fr);
                fr.version = (uint32_t)QWI_BROWSE_API_VERSION;
                QCB_CHECK(qwi_view_render(view, &req, &fb, &fr) == QWI_OK);
                QCB_CHECK(fb != NULL && fr.width == 8u && fr.height == 6u);
                QCB_CHECK(fr.frame == k);
                fp = fb != NULL ? qwi_buffer_data(fb, &fn) : NULL;
                {
                    QwiThumbnailOptions ft = QWI_THUMBNAIL_OPTIONS_INIT;
                    QwiThumbnailInfo fti;
                    QwiBuffer *tb = NULL;
                    ft.box_width = 8u;
                    ft.box_height = 6u;
                    ft.frame = k;
                    memset(&fti, 0, sizeof(fti));
                    fti.struct_size = (uint32_t)sizeof(fti);
                    fti.version = (uint32_t)QWI_BROWSE_API_VERSION;
                    QCB_CHECK(qwi_source_thumbnail(source, &ft, &tb, &fti) == QWI_OK);
                    if (tb != NULL) {
                        size_t tn = 0u;
                        const unsigned char *tp = qwi_buffer_data(tb, &tn);
                        QCB_CHECK(tp != NULL && tn == fn &&
                                  (fp == NULL || memcmp(fp, tp, fn) == 0));
                        qwi_buffer_release(tb);
                    }
                }
                if (fb != NULL) {
                    qwi_buffer_release(fb);
                }
            }
            {
                QwiViewRequest oob = qcb_view_request(8u, 6u);
                oob.frame = 3u;
                QCB_CHECK((cost = qcb_view_cost(), qwi_view_estimate(view, &oob, &cost)) == QWI_E_OUT_OF_RANGE);
            }
            qwi_view_release(view);
            view = NULL;
        }
        qwi_source_release(source);
        source = NULL;
        free(bytes);
    }

    /* TIFF pages differ per frame; 3x5 page viewport is exact */
    bytes = qcb_load(corpus_directory, "tiff/pages-3.tif", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        QCB_CHECK(qwi_view_create(context, source, NULL, &view) == QWI_OK);
        if (view != NULL) {
            QwiViewRequest treq = qcb_view_request(3u, 5u);
            QwiViewCost tcost;
            QwiViewResult tres;
            QwiBuffer *tb = NULL;
            treq.frame = 1u;
            memset(&tcost, 0, sizeof(tcost));
            tcost.struct_size = (uint32_t)sizeof(tcost);
            tcost.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_estimate(view, &treq, &tcost) == QWI_OK);
            QCB_CHECK(tcost.decoded_bytes == 60u && tcost.working_bytes == 60u); /* m63 RGBA32 */
            QCB_CHECK(tcost.decoded_width == 3u && tcost.decoded_height == 5u);
            memset(&tres, 0, sizeof(tres));
            tres.struct_size = (uint32_t)sizeof(tres);
            tres.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_render(view, &treq, &tb, &tres) == QWI_OK);
            QCB_CHECK(tb != NULL && tres.width == 3u && tres.height == 5u);
            QCB_CHECK(tres.decoded_bytes == 60u);
            if (tb != NULL) {
                qwi_buffer_release(tb);
            }
            qwi_view_release(view);
            view = NULL;
        }
        qwi_source_release(source);
        source = NULL;
        free(bytes);
    }

    /* budget: refusal before decode, then success after restoring defaults */
    bytes = qcb_load(corpus_directory, "jpg/photo-513x257-q90-420.jpg", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        QCB_CHECK(qwi_view_create(context, source, NULL, &view) == QWI_OK);
        if (view != NULL) {
            req = qcb_view_request(64u, 64u);
            memset(&cost, 0, sizeof(cost));
            cost.struct_size = (uint32_t)sizeof(cost);
            cost.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_estimate(view, &req, &cost) == QWI_OK);
            QCB_CHECK(cost.decoded_bytes == 395523u);
            memset(&budget, 0, sizeof(budget));
            budget.struct_size = (uint32_t)sizeof(budget);
            budget.version = (uint32_t)QWI_BROWSE_API_VERSION;
            budget.max_decoded_bytes = 395522u;
            QCB_CHECK(qwi_context_set_budget(context, &budget) == QWI_OK);
            QCB_CHECK(qwi_view_estimate(view, &req, &cost) == QWI_E_LIMIT);
            QCB_CHECK(qwi_error_get(&error) == QWI_E_LIMIT);
            QCB_CHECK(strcmp(error.detail, "budget.decoded") == 0);
            QCB_CHECK(cost.struct_size == 0u);
            QCB_CHECK(qwi_view_render(view, &req, &buffer, &result) == QWI_E_LIMIT);
            QCB_CHECK(buffer == NULL);
            budget = qcb_budget();
            QCB_CHECK(qwi_context_set_budget(context, &budget) == QWI_OK);
            memset(&result, 0, sizeof(result));
            result.struct_size = (uint32_t)sizeof(result);
            result.version = (uint32_t)QWI_BROWSE_API_VERSION;
            QCB_CHECK(qwi_view_render(view, &req, &buffer, &result) == QWI_OK);
            QCB_CHECK(buffer != NULL && result.width == 64u && result.height == 64u);
            if (buffer != NULL) {
                qwi_buffer_release(buffer);
                buffer = NULL;
            }
            qwi_view_release(view);
            view = NULL;
        }
        qwi_source_release(source);
        source = NULL;
        free(bytes);
    }

    qwi_context_release(context);
    return qwi_consumer_browse_failures - failures_before;
}


static QwiTimelineInfo qcb_timeline_info(void)
{
    QwiTimelineInfo info = QWI_TIMELINE_INFO_INIT;
    return info;
}

static QwiTimelineFrame qcb_timeline_frame(void)
{
    QwiTimelineFrame frame = QWI_TIMELINE_FRAME_INIT;
    return frame;
}

static QwiTimelinePosition qcb_timeline_position(void)
{
    QwiTimelinePosition position = QWI_TIMELINE_POSITION_INIT;
    return position;
}

/* M6-4: host-clocked timeline via the installed shared library. */
static int qwi_consumer_timeline_checks(const char *corpus_directory)
{
    int failures_before = qwi_consumer_browse_failures;
    QwiContext *context = NULL;
    QwiSource *source = NULL;
    QwiTimeline *timeline = NULL;
    QwiTimeline *not_animated = NULL;
    QwiTimelineInfo info = qcb_timeline_info();
    QwiTimelineFrame frame = qcb_timeline_frame();
    QwiTimelinePosition pos = qcb_timeline_position();
    QwiErrorInfo error;
    uint8_t *bytes;
    size_t size = 0u;
    QwiStatus status;

    QCB_CHECK(qwi_context_create(NULL, &context) == QWI_OK);
    if (context == NULL) {
        return qwi_consumer_browse_failures - failures_before;
    }

    bytes = qcb_load(corpus_directory, "apng/anim-blend-dispose-8x6.png", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        QCB_CHECK(qwi_timeline_create(source, &timeline) == QWI_OK);
        if (timeline != NULL) {
            QCB_CHECK(qwi_timeline_info(timeline, &info) == QWI_OK);
            QCB_CHECK(info.frame_count == 5u && info.total_duration_ms == 750u);
            QCB_CHECK(info.has_loop == 1u && info.loops == 3u);
            QCB_CHECK(qwi_timeline_frame(timeline, 0u, &frame) == QWI_OK);
            QCB_CHECK(frame.delay_ms == 100u && frame.view_frame_index == 0u &&
                      frame.start_ms == 0u);
            pos = qcb_timeline_position();
            QCB_CHECK(qwi_timeline_at(timeline, 2249u, &pos) == QWI_OK);
            QCB_CHECK(pos.frame_index == 4u && pos.iteration == 2u && pos.local_ms == 749u);
            QCB_CHECK(pos.frame_start_ms == 700u && pos.frame_local_ms == 49u &&
                      pos.iteration_start_ms == 1500u);
            pos = qcb_timeline_position();
            status = qwi_timeline_at(timeline, 2250u, &pos);
            QCB_CHECK(status == QWI_E_OUT_OF_RANGE);
            QCB_CHECK(qwi_error_get(&error) == QWI_E_OUT_OF_RANGE);
            QCB_CHECK(strcmp(error.detail, "timeline.time") == 0);
            pos = qcb_timeline_position();
            QCB_CHECK(qwi_timeline_seek_index(timeline, 1u, &pos) == QWI_OK);
            QCB_CHECK(pos.frame_index == 1u && pos.iteration == 0u && pos.local_ms == 100u &&
                      pos.frame_local_ms == 0u);
            QCB_CHECK(qwi_timeline_seek_index(timeline, 5u, &pos) == QWI_E_OUT_OF_RANGE);
            QCB_CHECK(qwi_error_get(&error) == QWI_E_OUT_OF_RANGE);
            QCB_CHECK(strcmp(error.detail, "frame.index") == 0);
        }
        qwi_timeline_release(timeline);
        timeline = NULL;
        qwi_source_release(source);
        source = NULL;
        free(bytes);
    }

    /* Multi-page TIFF is not an animation: timeline_create is refused. */
    size = 0u;
    bytes = qcb_load(corpus_directory, "tiff/pages-3.tif", &size);
    QCB_CHECK(bytes != NULL);
    if (bytes != NULL) {
        QCB_CHECK(qwi_source_open_bytes(context, bytes, size, NULL, &source) == QWI_OK);
        QCB_CHECK(qwi_timeline_create(source, &not_animated) == QWI_E_UNSUPPORTED);
        QCB_CHECK(qwi_error_get(&error) == QWI_E_UNSUPPORTED);
        QCB_CHECK(strcmp(error.detail, "timeline.not_animated") == 0);
        QCB_CHECK(not_animated == NULL);
        qwi_source_release(source);
        source = NULL;
        free(bytes);
    }

    qwi_context_release(context);
    return qwi_consumer_browse_failures - failures_before;
}

#endif /* QWI_CONSUMER_BROWSE_CHECKS_H */
