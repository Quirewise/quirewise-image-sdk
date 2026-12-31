/* M6-1 native tests: browse ABI gate, format capabilities, classification of
 * the frozen 31-item corpus, source/probe/frame facts, orientation, thumbnail
 * geometry and pixel mapping, sharing/lifetime and the positional reader.
 * Uses only the public headers and the built library. */
#include "test_util.h"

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

static QwiContext *new_context(void)
{
    QwiContext *context = NULL;
    CHECK_OK(qwi_context_create(NULL, &context));
    return context;
}

static QwiSourceInfo source_info_init(void)
{
    QwiSourceInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return info;
}

static QwiFrameInfo frame_info_init(void)
{
    QwiFrameInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return info;
}

static QwiThumbnailInfo thumbnail_info_init(void)
{
    QwiThumbnailInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return info;
}

static QwiFormatCaps format_caps_init(void)
{
    QwiFormatCaps caps;
    memset(&caps, 0, sizeof(caps));
    caps.struct_size = (uint32_t)sizeof(caps);
    caps.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return caps;
}

/* ------------------------------------------------------------------------- */
/* ABI gate                                                                  */
/* ------------------------------------------------------------------------- */

static void test_browse_abi_gate(void)
{
    QwiBrowseAbiCheck check = QWI_BROWSE_ABI_CHECK_INIT;
    QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
    QwiSourceOptions source_options = QWI_SOURCE_OPTIONS_INIT;

    CHECK(QWI_ABI_VERSION == 1u);
    CHECK(QWI_BROWSE_API_VERSION == 1u);
    CHECK_OK(qwi_browse_abi_check(&check));
    CHECK(check.struct_size == (uint32_t)sizeof(QwiBrowseAbiCheck));
    CHECK(check.base_abi_version == 1u);
    CHECK(options.interpolation == (uint32_t)QWI_THUMB_NEAREST);
    CHECK(options.orientation == (uint32_t)QWI_ORIENTATION_APPLY);
    CHECK(options.colour_policy == (uint32_t)QWI_COLOUR_CODEC_RGBA8);
    CHECK(source_options.flags == 0u);

    check = (QwiBrowseAbiCheck)QWI_BROWSE_ABI_CHECK_INIT;
    check.struct_size -= 4u;
    CHECK_ERROR(qwi_browse_abi_check(&check), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.struct_size");
    check = (QwiBrowseAbiCheck)QWI_BROWSE_ABI_CHECK_INIT;
    check.version = 2u;
    CHECK_ERROR(qwi_browse_abi_check(&check), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.version");
    check = (QwiBrowseAbiCheck)QWI_BROWSE_ABI_CHECK_INIT;
    check.base_abi_version = 2u;
    CHECK_ERROR(qwi_browse_abi_check(&check), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.base_abi");
    check = (QwiBrowseAbiCheck)QWI_BROWSE_ABI_CHECK_INIT;
    check.reserved = 1u;
    CHECK_ERROR(qwi_browse_abi_check(&check), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
    check = (QwiBrowseAbiCheck)QWI_BROWSE_ABI_CHECK_INIT;
    check.layout.source_info_size += 4u;
    CHECK_ERROR(qwi_browse_abi_check(&check), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.layout");
    check = (QwiBrowseAbiCheck)QWI_BROWSE_ABI_CHECK_INIT;
    check.layout.thumbnail_options_align += 4u;
    CHECK_ERROR(qwi_browse_abi_check(&check), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "browse.layout");
    CHECK_ERROR(qwi_browse_abi_check(NULL), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "argument.null");

    /* The original gate still works and the seven original structures are
     * untouched. */
    {
        QwiAbiCheck base = QWI_ABI_CHECK_INIT;
        QwiAbiInfo info;
        CHECK_OK(qwi_abi_check(&base, &info));
        CHECK(info.abi_version == 1u);
        CHECK(info.version_major == 0u && info.version_minor == 4u);
        CHECK(sizeof(QwiContextOptions) == 48u);
        CHECK(sizeof(QwiSourceInfo) == 152u);
        CHECK(sizeof(QwiFrameInfo) == 60u);
        CHECK(sizeof(QwiThumbnailOptions) == 44u);
        CHECK(sizeof(QwiThumbnailInfo) == 64u);
        CHECK(sizeof(QwiFormatCaps) == 48u);
        CHECK(sizeof(QwiBrowseAbiCheck) == 72u);
        CHECK(sizeof(QwiSourceOptions) == 24u);
    }
}

/* ------------------------------------------------------------------------- */
/* Format capability records                                                 */
/* ------------------------------------------------------------------------- */

static void test_format_capabilities(void)
{
    QwiFormatCaps caps;
    static const char *const formats[] = { "png", "apng", "jpg", "gif", "webp", "tiff" };
    size_t index;

    for (index = 0u; index < sizeof(formats) / sizeof(formats[0]); ++index) {
        caps = format_caps_init();
        CHECK_OK(qwi_format_capabilities(formats[index], &caps));
        CHECK(strcmp(caps.format, formats[index]) == 0);
        CHECK(caps.colour_policy == (uint32_t)QWI_COLOUR_CODEC_RGBA8);
        CHECK((caps.operations & (uint32_t)QWI_OP_THUMBNAIL) != 0u);
        CHECK((caps.limitations & (uint32_t)QWI_LIMIT_COLOUR_UNMANAGED) != 0u);
        CHECK((caps.operations & (uint32_t)QWI_OP_REGION_NATIVE) == 0u);
    }
    caps = format_caps_init();
    CHECK_OK(qwi_format_capabilities("jpeg", &caps));
    CHECK(strcmp(caps.format, "jpg") == 0);
    caps = format_caps_init();
    CHECK_OK(qwi_format_capabilities("tif", &caps));
    CHECK(strcmp(caps.format, "tiff") == 0);

    caps = format_caps_init();
    CHECK_OK(qwi_format_capabilities("apng", &caps));
    CHECK((caps.flags & (uint32_t)QWI_SOURCE_FLAG_ANIMATED) != 0u);
    CHECK((caps.flags & (uint32_t)QWI_SOURCE_FLAG_HAS_COVER) != 0u);
    caps = format_caps_init();
    CHECK_OK(qwi_format_capabilities("gif", &caps));
    CHECK((caps.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
    caps = format_caps_init();
    CHECK_OK(qwi_format_capabilities("tiff", &caps));
    CHECK((caps.flags & (uint32_t)QWI_SOURCE_FLAG_MULTI_PAGE) != 0u);
    CHECK((caps.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) != 0u);
    caps = format_caps_init();
    CHECK_OK(qwi_format_capabilities("jpg", &caps));
    CHECK((caps.operations & (uint32_t)QWI_OP_ORIENTATION) != 0u);
    CHECK((caps.flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_WILL_APPLY) != 0u);

    caps = format_caps_init();
    CHECK_ERROR(qwi_format_capabilities("no-such-format", &caps), QWI_E_NOT_FOUND,
                QWI_ERROR_NOT_FOUND, "format.unknown");
    CHECK(caps.struct_size == (uint32_t)sizeof(QwiFormatCaps));
    caps = format_caps_init();
    CHECK_ERROR(qwi_format_capabilities(NULL, &caps), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_format_capabilities("png", NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    caps = format_caps_init();
    caps.struct_size -= 4u;
    CHECK_ERROR(qwi_format_capabilities("png", &caps), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    caps = format_caps_init();
    caps.version = 9u;
    CHECK_ERROR(qwi_format_capabilities("png", &caps), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
    caps = format_caps_init();
    caps.reserved[0] = 1u;
    CHECK_ERROR(qwi_format_capabilities("png", &caps), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
}

/* ------------------------------------------------------------------------- */
/* Corpus classification, source facts and frame facts                       */
/* ------------------------------------------------------------------------- */

typedef struct CorpusCase {
    const char *path;
    uint32_t detect;
    const char *format;
    uint32_t stored_w, stored_h, display_w, display_h;
    uint32_t orientation;
    uint32_t frames, animation_frames, pages, layers, cover;
    uint32_t sequence_kind, default_role, alpha, bit_depth;
} CorpusCase;

static const CorpusCase corpus[] = {
    { "png/rgba-pattern-9x7.png", 1u, "png", 9u, 7u, 9u, 7u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 8u },
    { "png/rgba-large-257x193.png", 1u, "png", 257u, 193u, 257u, 193u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 8u },
    { "png/rgb-opaque-13x5.png", 1u, "png", 13u, 5u, 13u, 5u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "png/indexed-trns-11x5.png", 1u, "png", 11u, 5u, 11u, 5u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 4u },
    { "png/gray-alpha-5x3.png", 1u, "png", 5u, 3u, 5u, 3u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 8u },
    { "png/rgba-1x1.png", 1u, "png", 1u, 1u, 1u, 1u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 8u },
    { "jpg/orient1-32x20.jpg", 1u, "jpg", 32u, 20u, 32u, 20u, 1u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "jpg/orient2-32x20.jpg", 1u, "jpg", 32u, 20u, 32u, 20u, 2u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "jpg/orient3-32x20.jpg", 1u, "jpg", 32u, 20u, 32u, 20u, 3u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "jpg/orient4-32x20.jpg", 1u, "jpg", 32u, 20u, 32u, 20u, 4u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "jpg/orient5-32x20.jpg", 1u, "jpg", 32u, 20u, 20u, 32u, 5u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "jpg/orient6-32x20.jpg", 1u, "jpg", 32u, 20u, 20u, 32u, 6u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "jpg/orient7-32x20.jpg", 1u, "jpg", 32u, 20u, 20u, 32u, 7u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "jpg/orient8-32x20.jpg", 1u, "jpg", 32u, 20u, 20u, 32u, 8u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "jpg/photo-513x257-q90-420.jpg", 1u, "jpg", 513u, 257u, 513u, 257u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "apng/anim-blend-dispose-8x6.png", 1u, "apng", 8u, 6u, 8u, 6u, 0u, 5u, 5u, 0u, 0u, 0u, 1u, 1u, 1u, 8u },
    { "apng/cover-plus-anim-8x6.png", 1u, "apng", 8u, 6u, 8u, 6u, 0u, 3u, 2u, 0u, 0u, 1u, 1u, 2u, 1u, 8u },
    { "gif/anim-12x8-dispose2.gif", 1u, "gif", 12u, 8u, 12u, 8u, 0u, 4u, 4u, 0u, 0u, 0u, 1u, 1u, 1u, 8u },
    { "gif/anim-12x8-optimized.gif", 1u, "gif", 12u, 8u, 12u, 8u, 0u, 4u, 4u, 0u, 0u, 0u, 1u, 1u, 1u, 8u },
    { "webp/anim-12x8-lossless.webp", 1u, "webp", 12u, 8u, 12u, 8u, 0u, 4u, 4u, 0u, 0u, 0u, 1u, 1u, 1u, 8u },
    { "tiff/pages-3.tif", 1u, "tiff", 6u, 4u, 6u, 4u, 1u, 3u, 0u, 3u, 0u, 0u, 2u, 4u, 1u, 8u },
    { "bad/empty.bin", 3u, "", 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u },
    { "bad/unknown.bin", 0u, "", 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u },
    { "bad/png-signature-only.bin", 3u, "", 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u },
    { "bad/truncated.png", 3u, "", 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u },
    { "bad/truncated.jpg", 3u, "", 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u },
    { "bad/huge-100000x100000.png", 1u, "png", 100000u, 100000u, 100000u, 100000u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 8u },
    { "bad/zero-dim.png", 3u, "", 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u },
    { "dup/png-bytes-named.jpg", 1u, "png", 9u, 7u, 9u, 7u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 8u },
    { "dup/jpeg-bytes-named.png", 1u, "jpg", 513u, 257u, 513u, 257u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 8u },
    { "dup/png-copy-different-name.bin", 1u, "png", 9u, 7u, 9u, 7u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 8u },
};

static void check_frame_kinds(const CorpusCase *e, const QwiSourceInfo *info, const QwiSource *source)
{
    uint32_t k;
    for (k = 0; k < e->frames; ++k) {
        QwiFrameInfo frame = frame_info_init();
        CHECK_OK(qwi_source_frame_info(source, k, &frame));
        CHECK(frame.index == k);
        CHECK(frame.struct_size == (uint32_t)sizeof(QwiFrameInfo));
        if (e->sequence_kind == 2u) {
            CHECK(frame.kind == (uint32_t)QWI_FRAME_PAGE);
            CHECK(frame.display_width == frame.width && frame.display_height == frame.height);
        } else if (e->sequence_kind == 1u) {
            if (e->cover != 0u && k == 0u) {
                CHECK(frame.kind == (uint32_t)QWI_FRAME_COVER);
                CHECK(frame.delay_ms == 0u && frame.has_loop == 0u && frame.loops == 0u);
            } else {
                CHECK(frame.kind == (uint32_t)QWI_FRAME_ANIMATION);
            }
        } else {
            CHECK(frame.kind == (uint32_t)QWI_FRAME_DEFAULT);
        }
        if (e->pages != 0u) {
            static const uint32_t pw[3] = { 6u, 3u, 8u };
            static const uint32_t ph[3] = { 4u, 5u, 2u };
            CHECK(k < 3u && frame.width == pw[k] && frame.height == ph[k]);
            CHECK(frame.x == 0u && frame.y == 0u);
            CHECK(frame.delay_ms == 0u && frame.has_loop == 0u);
        } else {
            CHECK(frame.display_width == e->display_w && frame.display_height == e->display_h);
        }
        if (k > 0u && e->pages == 0u && e->cover != 0u) {
            /* cover index is 0; animation frames follow */
        }
    }
    (void)info;
    {
        QwiFrameInfo bad = frame_info_init();
        CHECK_ERROR(qwi_source_frame_info(source, e->frames, &bad), QWI_E_OUT_OF_RANGE,
                    QWI_ERROR_OUT_OF_RANGE, "frame.index");
        CHECK(bad.struct_size == 0u);
        bad = frame_info_init();
        CHECK_ERROR(qwi_source_frame_info(source, UINT32_MAX, &bad), QWI_E_OUT_OF_RANGE,
                    QWI_ERROR_OUT_OF_RANGE, "frame.index");
    }
}

static void test_corpus_classification(void)
{
    QwiContext *context = new_context();
    size_t item;
    uint64_t png_pattern_tag = 0u;
    uint64_t jpeg_photo_tag = 0u;
    int have_png_pattern = 0;
    int have_jpeg_photo = 0;

    for (item = 0u; item < sizeof(corpus) / sizeof(corpus[0]); ++item) {
        const CorpusCase *e = &corpus[item];
        size_t size = 0u;
        uint8_t *bytes = load_corpus(e->path, &size);
        QwiSourceInfo info = source_info_init();
        QwiSource *source = NULL;
        QwiStatus status;
        QwiErrorInfo error;

        CHECK(bytes != NULL);
        if (bytes == NULL) {
            continue;
        }
        CHECK_OK(qwi_probe_bytes(bytes, size, &info));
        CHECK(info.detect == e->detect);
        if (e->detect == 1u) {
            CHECK(strcmp(info.format, e->format) == 0);
            CHECK(info.stored_width == e->stored_w && info.stored_height == e->stored_h);
            CHECK(info.display_width == e->display_w && info.display_height == e->display_h);
            CHECK(info.orientation == e->orientation);
            CHECK(info.frame_count == e->frames);
            CHECK(info.animation_frame_count == e->animation_frames);
            CHECK(info.page_count == e->pages);
            CHECK(info.layer_count == e->layers);
            CHECK(info.has_cover == e->cover);
            CHECK(info.sequence_kind == e->sequence_kind);
            CHECK(info.default_role == e->default_role);
            CHECK(info.alpha == e->alpha);
            CHECK(info.bit_depth == e->bit_depth);
            CHECK(info.total_bytes == (uint64_t)size);
            CHECK((info.flags & (uint32_t)QWI_SOURCE_FLAG_CONTENT_TAG_KNOWN) != 0u);
            CHECK(info.operations != 0u);
            CHECK((info.operations & (uint32_t)QWI_OP_THUMBNAIL) != 0u);
            CHECK((info.operations & (uint32_t)QWI_OP_REGION_NATIVE) == 0u);
            CHECK((info.limitations & (uint32_t)QWI_LIMIT_COLOUR_UNMANAGED) != 0u);
            if (strcmp(e->format, "tiff") == 0) {
                /* m63 TIFF: ExtraSamples=2 RGBA32 straight alpha is preserved. */
                CHECK((info.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
                CHECK((info.flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_APPLIED) != 0u);
            }
        } else {
            CHECK(info.frame_count == 0u);
        }

        status = qwi_source_open_bytes(context, bytes, size, NULL, &source);
        if (e->detect == 1u && strcmp(e->path, "bad/huge-100000x100000.png") != 0) {
            CHECK_OK(status);
            CHECK(source != NULL);
            if (source != NULL) {
                QwiSourceInfo again = source_info_init();
                QwiFrameInfo frame = frame_info_init();
                CHECK_OK(qwi_source_info(source, &again));
                CHECK(again.detect == 1u);
                CHECK(strcmp(again.format, e->format) == 0);
                CHECK(again.stored_width == e->stored_w && again.stored_height == e->stored_h);
                CHECK(again.display_width == e->display_w && again.display_height == e->display_h);
                CHECK(again.frame_count == e->frames);
                CHECK(again.animation_frame_count == e->animation_frames);
                CHECK(again.page_count == e->pages);
                CHECK(again.has_cover == e->cover);
                CHECK(again.total_bytes == (uint64_t)size);
                if (e->frames > 0u) {
                    CHECK_OK(qwi_source_frame_info(source, 0u, &frame));
                }
                check_frame_kinds(e, &again, source);

                if (strcmp(e->path, "png/rgba-pattern-9x7.png") == 0 ||
                    strcmp(e->path, "dup/png-bytes-named.jpg") == 0 ||
                    strcmp(e->path, "dup/png-copy-different-name.bin") == 0) {
                    if (!have_png_pattern) {
                        png_pattern_tag = again.content_tag;
                        have_png_pattern = 1;
                    } else {
                        CHECK(again.content_tag == png_pattern_tag);
                    }
                }
                if (strcmp(e->path, "jpg/photo-513x257-q90-420.jpg") == 0 ||
                    strcmp(e->path, "dup/jpeg-bytes-named.png") == 0) {
                    if (!have_jpeg_photo) {
                        jpeg_photo_tag = again.content_tag;
                        have_jpeg_photo = 1;
                    } else {
                        CHECK(again.content_tag == jpeg_photo_tag);
                    }
                }
                qwi_source_release(source);
                /* Double release is tolerated; operations on it are closed. */
                qwi_source_release(source);
                {
                    QwiSourceInfo closed = source_info_init();
                    CHECK_ERROR(qwi_source_info(source, &closed), QWI_E_CLOSED,
                                QWI_ERROR_CLOSED, "closed.handle");
                    CHECK(closed.struct_size == 0u);
                }
            }
        } else {
            CHECK(source == NULL);
            status = status;
            {
                QwiErrorInfo ei;
                (void)qwi_error_get(&ei);
                error = ei;
            }
            if (e->detect == 3u) {
                info = source_info_init();
                CHECK_OK(qwi_probe_bytes(bytes, size, &info));
                CHECK(info.detect == 3u);
                /* re-open to check the failure record without the probe call */
                source = NULL;
                status = qwi_source_open_bytes(context, bytes, size, NULL, &source);
                CHECK(status == QWI_E_CORRUPT);
                CHECK(source == NULL);
                {
                    QwiErrorInfo ei;
                    qwi_error_get(&ei);
                    CHECK(ei.category == QWI_ERROR_MALFORMED);
                    CHECK(strcmp(ei.detail, strcmp(e->path, "bad/empty.bin") == 0 ? "input.empty"
                                                                                  : "probe.corrupt") == 0);
                }
            } else if (e->detect == 0u) {
                CHECK(status == QWI_E_UNSUPPORTED);
                CHECK_ERROR(qwi_source_open_bytes(context, bytes, size, NULL, &source),
                            QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "probe.unknown_format");
            } else {
                /* the huge PNG: header-valid but above the default context limits */
                CHECK(status == QWI_E_LIMIT);
                {
                    QwiErrorInfo ei;
                    qwi_error_get(&ei);
                    CHECK(ei.category == QWI_ERROR_TOO_LARGE);
                    CHECK(strcmp(ei.detail, "limit.dimension") == 0);
                }
            }
        }
        (void)error;
        (void)status;
        free(bytes);
    }
    CHECK(have_png_pattern);
    CHECK(have_jpeg_photo);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* Frame timing facts (APNG/GIF/WebP), cover, pages                          */
/* ------------------------------------------------------------------------- */

static void check_delays(const char *path, const uint32_t *delays, const uint32_t *loops,
                         uint32_t has_loop, uint32_t first_index)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus(path, &size);
    QwiSource *source = NULL;
    QwiSourceInfo info = source_info_init();
    uint32_t k;

    CHECK(bytes != NULL);
    if (bytes == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    CHECK_OK(qwi_source_info(source, &info));
    CHECK(source != NULL);
    for (k = first_index; k < info.frame_count; ++k) {
        QwiFrameInfo frame = frame_info_init();
        CHECK_OK(qwi_source_frame_info(source, k, &frame));
        CHECK(frame.kind == (uint32_t)QWI_FRAME_ANIMATION);
        CHECK(frame.delay_ms == delays[k - first_index]);
        CHECK(frame.has_loop == has_loop);
        CHECK(frame.loops == loops[k - first_index]);
    }
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

static void test_frame_timing(void)
{
    static const uint32_t apng_delays[5] = { 100u, 200u, 300u, 100u, 50u };
    static const uint32_t loops3[5] = { 3u, 3u, 3u, 3u, 3u };
    static const uint32_t gif_delays[4] = { 80u, 160u, 240u, 100u };
    static const uint32_t gif_opt_delays[4] = { 60u, 120u, 180u, 90u };
    static const uint32_t zeros4[4] = { 0u, 0u, 0u, 0u };
    static const uint32_t webp_delays[4] = { 70u, 140u, 210u, 280u };
    static const uint32_t loops2[4] = { 2u, 2u, 2u, 2u };
    static const uint32_t cover_delays[2] = { 200u, 300u };
    static const uint32_t loops1[2] = { 1u, 1u };

    check_delays("apng/anim-blend-dispose-8x6.png", apng_delays, loops3, 1u, 0u);
    check_delays("gif/anim-12x8-dispose2.gif", gif_delays, loops3, 1u, 0u);
    check_delays("gif/anim-12x8-optimized.gif", gif_opt_delays, zeros4, 1u, 0u);
    check_delays("webp/anim-12x8-lossless.webp", webp_delays, loops2, 1u, 0u);
    check_delays("apng/cover-plus-anim-8x6.png", cover_delays, loops1, 1u, 1u);

    /* Detailed APNG frame rectangles and the cover at index 0. */
    {
        QwiContext *context = new_context();
        size_t size = 0u;
        uint8_t *bytes = load_corpus("apng/anim-blend-dispose-8x6.png", &size);
        QwiSource *source = NULL;
        QwiFrameInfo f = frame_info_init();
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK_OK(qwi_source_frame_info(source, 1u, &f));
        CHECK(f.x == 1u && f.y == 1u && f.width == 4u && f.height == 3u);
        CHECK(f.display_width == 8u && f.display_height == 6u);
        CHECK_OK(qwi_source_frame_info(source, 2u, &f));
        CHECK(f.x == 3u && f.y == 2u && f.width == 4u && f.height == 3u);
        CHECK_OK(qwi_source_frame_info(source, 4u, &f));
        CHECK(f.x == 0u && f.y == 0u && f.width == 3u && f.height == 2u);
        qwi_source_release(source);
        free(bytes);

        bytes = load_corpus("apng/cover-plus-anim-8x6.png", &size);
        source = NULL;
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK_OK(qwi_source_frame_info(source, 0u, &f));
        CHECK(f.kind == (uint32_t)QWI_FRAME_COVER);
        CHECK(f.delay_ms == 0u && f.has_loop == 0u && f.loops == 0u);
        CHECK_OK(qwi_source_frame_info(source, 1u, &f));
        CHECK(f.kind == (uint32_t)QWI_FRAME_ANIMATION);
        CHECK(f.delay_ms == 200u && f.x == 0u && f.y == 0u);
        CHECK_OK(qwi_source_frame_info(source, 2u, &f));
        CHECK(f.kind == (uint32_t)QWI_FRAME_ANIMATION);
        CHECK(f.delay_ms == 300u && f.x == 2u && f.y == 1u && f.width == 4u && f.height == 3u);
        qwi_source_release(source);
        free(bytes);
        qwi_context_release(context);
    }

    /* TIFF page facts (6x4, 3x5, 8x2). */
    {
        QwiContext *context = new_context();
        size_t size = 0u;
        uint8_t *bytes = load_corpus("tiff/pages-3.tif", &size);
        QwiSource *source = NULL;
        QwiFrameInfo f = frame_info_init();
        QwiSourceInfo info = source_info_init();
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK_OK(qwi_source_info(source, &info));
        CHECK(info.page_count == 3u && info.animation_frame_count == 0u);
        CHECK(info.default_role == (uint32_t)QWI_DEFAULT_PAGE0);
        CHECK((info.flags & (uint32_t)QWI_SOURCE_FLAG_MULTI_PAGE) != 0u);
        CHECK_OK(qwi_source_frame_info(source, 0u, &f));
        CHECK(f.kind == (uint32_t)QWI_FRAME_PAGE && f.width == 6u && f.height == 4u);
        CHECK(f.display_width == 6u && f.display_height == 4u);
        CHECK_OK(qwi_source_frame_info(source, 1u, &f));
        CHECK(f.width == 3u && f.height == 5u && f.display_width == 3u && f.display_height == 5u);
        CHECK_OK(qwi_source_frame_info(source, 2u, &f));
        CHECK(f.width == 8u && f.height == 2u && f.display_width == 8u && f.display_height == 2u);
        qwi_source_release(source);
        free(bytes);
        qwi_context_release(context);
    }
}

/* ------------------------------------------------------------------------- */
/* Orientation                                                               */
/* ------------------------------------------------------------------------- */

static void expected_transpose(const uint8_t *src, uint32_t w, uint32_t h, uint32_t orientation,
                               uint8_t *dst)
{
    uint32_t dw = orientation >= 5u ? h : w;
    uint32_t dh = orientation >= 5u ? w : h;
    uint32_t x, y;
    for (y = 0u; y < dh; ++y) {
        for (x = 0u; x < dw; ++x) {
            uint32_t sx = 0u, sy = 0u;
            switch (orientation) {
            case 1u: sx = x; sy = y; break;
            case 2u: sx = w - 1u - x; sy = y; break;
            case 3u: sx = w - 1u - x; sy = h - 1u - y; break;
            case 4u: sx = x; sy = h - 1u - y; break;
            case 5u: sx = y; sy = x; break;
            case 6u: sx = y; sy = h - 1u - x; break;
            case 7u: sx = w - 1u - y; sy = h - 1u - x; break;
            case 8u: sx = w - 1u - y; sy = x; break;
            default: break;
            }
            memcpy(dst + ((size_t)y * dw + x) * 4u, src + ((size_t)sy * w + sx) * 4u, 4u);
        }
    }
}

static uint8_t *full_thumbnail(QwiSource *source, uint32_t frame, uint32_t orientation,
                               uint32_t *out_w, uint32_t *out_h, QwiThumbnailInfo *out_info)
{
    QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
    QwiThumbnailInfo info = thumbnail_info_init();
    QwiBuffer *buffer = NULL;
    uint8_t *copy;
    size_t size = 0u;
    QwiBufferInfo buffer_info;

    options.box_width = 4096u;
    options.box_height = 4096u;
    options.frame = frame;
    options.orientation = orientation;
    *out_w = 0u;
    *out_h = 0u;
    if (qwi_source_thumbnail(source, &options, &buffer, &info) != QWI_OK) {
        return NULL;
    }
    if (qwi_buffer_info(buffer, &buffer_info) != QWI_OK ||
        buffer_info.format != (uint32_t)QWI_BUFFER_RGBA8 || buffer_info.width == 0u ||
        buffer_info.height == 0u || buffer_info.size != (uint64_t)buffer_info.width * buffer_info.height * 4u) {
        qwi_buffer_release(buffer);
        return NULL;
    }
    copy = qwi_test_buffer_copy(buffer, &size);
    if (copy == NULL || size != buffer_info.size) {
        free(copy);
        qwi_buffer_release(buffer);
        return NULL;
    }
    *out_w = buffer_info.width;
    *out_h = buffer_info.height;
    if (out_info != NULL) {
        *out_info = info;
    }
    qwi_buffer_release(buffer);
    return copy;
}

static void test_orientation(void)
{
    QwiContext *context = new_context();
    uint32_t n;
    for (n = 1u; n <= 8u; ++n) {
        char path[64];
        size_t size = 0u;
        uint8_t *bytes;
        QwiSource *source = NULL;
        QwiSourceInfo info = source_info_init();
        uint32_t aw = 0u, ah = 0u, sw = 0u, sh = 0u;
        uint8_t *applied;
        uint8_t *stored;
        uint8_t *expected;
        QwiThumbnailInfo ti = thumbnail_info_init();

        (void)snprintf(path, sizeof(path), "jpg/orient%u-32x20.jpg", (unsigned)n);
        bytes = load_corpus(path, &size);
        CHECK(bytes != NULL);
        if (bytes == NULL) {
            continue;
        }
        CHECK_OK(qwi_probe_bytes(bytes, size, &info));
        CHECK(info.detect == (uint32_t)QWI_DETECT_SUPPORTED);
        CHECK(info.orientation == n);
        CHECK(info.stored_width == 32u && info.stored_height == 20u);
        if (n <= 4u) {
            CHECK(info.display_width == 32u && info.display_height == 20u);
        } else {
            CHECK(info.display_width == 20u && info.display_height == 32u);
        }
        if (n >= 2u) {
            CHECK((info.flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_WILL_APPLY) != 0u);
        }
        CHECK((info.flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_APPLIED) == 0u);
        if (n >= 2u) {
            CHECK((info.operations & (uint32_t)QWI_OP_ORIENTATION) != 0u);
        }

        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK(source != NULL);
        applied = full_thumbnail(source, 0u, (uint32_t)QWI_ORIENTATION_APPLY, &aw, &ah, &ti);
        stored = full_thumbnail(source, 0u, (uint32_t)QWI_ORIENTATION_STORED, &sw, &sh, NULL);
        CHECK(applied != NULL && stored != NULL);
        CHECK(sw == 32u && sh == 20u);
        CHECK(aw == info.display_width && ah == info.display_height);
        CHECK(ti.orientation_applied == 1u);
        CHECK(ti.source == (uint32_t)QWI_THUMB_FULL_DECODE_SAMPLED);
        CHECK(ti.interpolation == (uint32_t)QWI_THUMB_NEAREST);
        if (applied != NULL && stored != NULL) {
            expected = (uint8_t *)malloc((size_t)aw * ah * 4u);
            CHECK(expected != NULL);
            if (expected != NULL) {
                expected_transpose(stored, 32u, 20u, n, expected);
                CHECK(memcmp(applied, expected, (size_t)aw * ah * 4u) == 0);
                free(expected);
            }
        }
        free(applied);
        free(stored);

        /* Editing API keeps the stored orientation (regression). */
        {
            QwiProject *project = NULL;
            QwiSnapshot *snapshot = NULL;
            QwiBuffer *render = NULL;
            QwiBufferInfo bi;
            QwiSnapshotDiagnostics diag;
            if (qwi_open_bytes(context, bytes, size, &project) == QWI_OK &&
                qwi_snapshot(project, &snapshot) == QWI_OK &&
                qwi_render(snapshot, &render) == QWI_OK) {
                CHECK_OK(qwi_buffer_info(render, &bi));
                CHECK(bi.width == 32u && bi.height == 20u);
                qwi_buffer_release(render);
            } else {
                CHECK(0);
            }
            if (snapshot != NULL) {
                CHECK_OK(qwi_snapshot_diagnostics(snapshot, &diag));
                CHECK(diag.exif_orientation == n);
                qwi_snapshot_release(snapshot);
            }
            if (project != NULL) {
                qwi_project_release(project);
            }
        }

        qwi_source_release(source);
        free(bytes);
    }
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* Thumbnail geometry and mapping vs the SDK full decode                     */
/* ------------------------------------------------------------------------- */

static uint32_t nearest_index(uint32_t d, uint32_t src, uint32_t dst)
{
    uint64_t value = ((uint64_t)(2u * d + 1u) * src) / (2u * (uint64_t)dst);
    return value > src - 1u ? src - 1u : (uint32_t)value;
}

static void check_nearest(const uint8_t *full, uint32_t dw, uint32_t dh, const uint8_t *small,
                          uint32_t ow, uint32_t oh)
{
    uint32_t x, y;
    size_t mismatches = 0u;
    for (y = 0u; y < oh; ++y) {
        for (x = 0u; x < ow; ++x) {
            uint32_t sx = nearest_index(x, dw, ow);
            uint32_t sy = nearest_index(y, dh, oh);
            if (memcmp(full + ((size_t)sy * dw + sx) * 4u,
                       small + ((size_t)y * ow + x) * 4u, 4u) != 0) {
                ++mismatches;
            }
        }
    }
    CHECK(mismatches == 0u);
}

static uint8_t *thumb_expect(QwiSource *source, uint32_t frame, uint32_t box, uint32_t orientation,
                             uint32_t *out_w, uint32_t *out_h, QwiThumbnailInfo *out_info)
{
    QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
    QwiThumbnailInfo info = thumbnail_info_init();
    QwiBuffer *buffer = NULL;
    uint8_t *copy;
    size_t size = 0u;
    QwiBufferInfo bi;

    options.box_width = box;
    options.box_height = box;
    options.frame = frame;
    options.orientation = orientation;
    *out_w = 0u;
    *out_h = 0u;
    if (qwi_source_thumbnail(source, &options, &buffer, &info) != QWI_OK) {
        return NULL;
    }
    if (qwi_buffer_info(buffer, &bi) != QWI_OK) {
        qwi_buffer_release(buffer);
        return NULL;
    }
    copy = qwi_test_buffer_copy(buffer, &size);
    if (copy == NULL || size != bi.size) {
        free(copy);
        qwi_buffer_release(buffer);
        return NULL;
    }
    *out_w = bi.width;
    *out_h = bi.height;
    if (out_info != NULL) {
        *out_info = info;
    }
    qwi_buffer_release(buffer);
    return copy;
}

static void test_thumbnail_geometry(void)
{
    QwiContext *context = new_context();
    struct {
        const char *path;
        uint32_t box;
        uint32_t expect_w, expect_h;
        uint32_t orientation;
    } cases[] = {
        { "jpg/photo-513x257-q90-420.jpg", 256u, 256u, 128u, (uint32_t)QWI_ORIENTATION_APPLY },
        { "png/rgba-large-257x193.png", 256u, 256u, 192u, (uint32_t)QWI_ORIENTATION_APPLY },
        { "jpg/orient6-32x20.jpg", 256u, 20u, 32u, (uint32_t)QWI_ORIENTATION_APPLY },
        { "png/rgba-pattern-9x7.png", 8u, 8u, 6u, (uint32_t)QWI_ORIENTATION_APPLY },
    };
    size_t c;

    for (c = 0u; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        size_t size = 0u;
        uint8_t *bytes = load_corpus(cases[c].path, &size);
        QwiSource *source = NULL;
        QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
        QwiThumbnailInfo info = thumbnail_info_init();
        QwiBuffer *buffer = NULL;
        QwiBufferInfo bi;
        CHECK(bytes != NULL);
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        options.box_width = cases[c].box;
        options.box_height = cases[c].box;
        options.orientation = cases[c].orientation;
        CHECK_OK(qwi_source_thumbnail(source, &options, &buffer, &info));
        if (buffer != NULL) {
            CHECK_OK(qwi_buffer_info(buffer, &bi));
            CHECK(bi.format == (uint32_t)QWI_BUFFER_RGBA8);
            CHECK(bi.width == cases[c].expect_w && bi.height == cases[c].expect_h);
            CHECK(info.width == cases[c].expect_w && info.height == cases[c].expect_h);
            CHECK(info.output_bytes == (uint64_t)cases[c].expect_w * cases[c].expect_h * 4u);
            CHECK(info.source == (uint32_t)QWI_THUMB_FULL_DECODE_SAMPLED);
            qwi_buffer_release(buffer);
        }
        qwi_source_release(source);
        free(bytes);
    }

    /* Pixel mapping equals the frozen NEAREST formula on the SDK full decode. */
    {
        struct {
            const char *path;
            uint32_t frame;
            uint32_t box;
            uint32_t orientation;
        } map_cases[] = {
            { "png/rgba-large-257x193.png", 0u, 256u, (uint32_t)QWI_ORIENTATION_APPLY },
            { "jpg/photo-513x257-q90-420.jpg", 0u, 256u, (uint32_t)QWI_ORIENTATION_APPLY },
            { "jpg/orient6-32x20.jpg", 0u, 10u, (uint32_t)QWI_ORIENTATION_APPLY },
            { "png/rgba-pattern-9x7.png", 0u, 8u, (uint32_t)QWI_ORIENTATION_APPLY },
            { "apng/anim-blend-dispose-8x6.png", 2u, 256u, (uint32_t)QWI_ORIENTATION_APPLY },
        };
        size_t m;
        for (m = 0u; m < sizeof(map_cases) / sizeof(map_cases[0]); ++m) {
            size_t size = 0u;
            uint8_t *bytes = load_corpus(map_cases[m].path, &size);
            QwiSource *source = NULL;
            uint32_t dw = 0u, dh = 0u, ow = 0u, oh = 0u;
            uint8_t *full;
            uint8_t *small;
            CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
            full = full_thumbnail(source, map_cases[m].frame, map_cases[m].orientation, &dw, &dh, NULL);
            small = thumb_expect(source, map_cases[m].frame, map_cases[m].box,
                                 map_cases[m].orientation, &ow, &oh, NULL);
            CHECK(full != NULL && small != NULL);
            if (full != NULL && small != NULL) {
                CHECK(ow * 4u <= dw * 4u); /* never upscaled */
                check_nearest(full, dw, dh, small, ow, oh);
            }
            free(full);
            free(small);
            qwi_source_release(source);
            free(bytes);
        }
    }

    /* Thumbnail from a box with one zero side = square box; both zero is an error. */
    {
        size_t size = 0u;
        uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
        QwiSource *source = NULL;
        QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
        QwiThumbnailInfo info = thumbnail_info_init();
        QwiBuffer *buffer = NULL;
        QwiBufferInfo bi;
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        options.box_width = 0u;
        options.box_height = 8u;
        CHECK_OK(qwi_source_thumbnail(source, &options, &buffer, &info));
        CHECK_OK(qwi_buffer_info(buffer, &bi));
        CHECK(bi.width == 8u && bi.height == 6u && info.width == 8u && info.height == 6u);
        qwi_buffer_release(buffer);
        buffer = NULL;

        options = (QwiThumbnailOptions)QWI_THUMBNAIL_OPTIONS_INIT;
        options.box_width = 0u;
        options.box_height = 0u;
        info = thumbnail_info_init();
        CHECK_ERROR(qwi_source_thumbnail(source, &options, &buffer, &info), QWI_E_OUT_OF_RANGE,
                    QWI_ERROR_OUT_OF_RANGE, "thumbnail.box");
        CHECK(buffer == NULL);
        CHECK(info.struct_size == 0u);

        /* invalid enums */
        options = (QwiThumbnailOptions)QWI_THUMBNAIL_OPTIONS_INIT;
        options.box_width = 8u;
        options.box_height = 8u;
        options.interpolation = 2u;
        info = thumbnail_info_init();
        CHECK_ERROR(qwi_source_thumbnail(source, &options, &buffer, &info), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
        options = (QwiThumbnailOptions)QWI_THUMBNAIL_OPTIONS_INIT;
        options.box_width = 8u;
        options.box_height = 8u;
        options.colour_policy = 2u;
        info = thumbnail_info_init();
        CHECK_ERROR(qwi_source_thumbnail(source, &options, &buffer, &info), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
        options = (QwiThumbnailOptions)QWI_THUMBNAIL_OPTIONS_INIT;
        options.box_width = 8u;
        options.box_height = 8u;
        options.orientation = 7u;
        info = thumbnail_info_init();
        CHECK_ERROR(qwi_source_thumbnail(source, &options, &buffer, &info), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
        options = (QwiThumbnailOptions)QWI_THUMBNAIL_OPTIONS_INIT;
        options.box_width = 8u;
        options.box_height = 8u;
        options.frame = 1u;
        info = thumbnail_info_init();
        CHECK_ERROR(qwi_source_thumbnail(source, &options, &buffer, &info), QWI_E_OUT_OF_RANGE,
                    QWI_ERROR_OUT_OF_RANGE, "frame.index");
        options = (QwiThumbnailOptions)QWI_THUMBNAIL_OPTIONS_INIT;
        options.box_width = 8u;
        options.box_height = 8u;
        options.struct_size -= 4u;
        info = thumbnail_info_init();
        CHECK_ERROR(qwi_source_thumbnail(source, &options, &buffer, &info), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
        info = thumbnail_info_init();
        CHECK_ERROR(qwi_source_thumbnail(source, NULL, &buffer, &info), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        info = thumbnail_info_init();
        CHECK_ERROR(qwi_source_thumbnail(source, &options, NULL, &info), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");

        qwi_source_release(source);
        free(bytes);
    }

    qwi_context_release(context);
}

static void test_thumbnail_limitations(void)
{
    QwiContext *context = new_context();
    QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
    QwiThumbnailInfo info = thumbnail_info_init();
    QwiBuffer *buffer = NULL;

    /* m63 TIFF: ExtraSamples=2 RGBA32 straight alpha is preserved exactly (pages
     * 0/1 exact, page2 RGB24 exact after A=255).  No alpha limitation, and an
     * exact-alpha thumbnail request succeeds.  (ExtraSamples=1 associated
     * alpha is still flattened and flagged; not in the frozen corpus.) */
    {
        size_t size = 0u;
        uint8_t *bytes = load_corpus("tiff/pages-3.tif", &size);
        QwiSource *source = NULL;
        QwiSourceInfo s = source_info_init();
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK_OK(qwi_source_info(source, &s));
        CHECK(s.alpha == (uint32_t)QWI_ALPHA_STRAIGHT);
        CHECK((s.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
        options = (QwiThumbnailOptions)QWI_THUMBNAIL_OPTIONS_INIT;
        options.box_width = 16u;
        options.box_height = 16u;
        info = thumbnail_info_init();
        CHECK_OK(qwi_source_thumbnail(source, &options, &buffer, &info));
        CHECK((info.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
        qwi_buffer_release(buffer);
        buffer = NULL;
        options.flags = (uint32_t)QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT;
        info = thumbnail_info_init();
        CHECK_OK(qwi_source_thumbnail(source, &options, &buffer, &info));
        CHECK(buffer != NULL);
        qwi_buffer_release(buffer);
        buffer = NULL;
        qwi_source_release(source);
        free(bytes);
    }

    /* GIF transparency is preserved by the M6-1 GIF straight-alpha fix: the
     * info says STRAIGHT, no alpha limitation is set and an exact-alpha request
     * succeeds. */
    {
        size_t size = 0u;
        uint8_t *bytes = load_corpus("gif/anim-12x8-dispose2.gif", &size);
        QwiSource *source = NULL;
        QwiSourceInfo s = source_info_init();
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK_OK(qwi_source_info(source, &s));
        CHECK(s.alpha == (uint32_t)QWI_ALPHA_STRAIGHT);
        CHECK((s.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
        options = (QwiThumbnailOptions)QWI_THUMBNAIL_OPTIONS_INIT;
        options.box_width = 16u;
        options.box_height = 16u;
        options.flags = (uint32_t)QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT;
        info = thumbnail_info_init();
        CHECK_OK(qwi_source_thumbnail(source, &options, &buffer, &info));
        CHECK((info.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) == 0u);
        qwi_buffer_release(buffer);
        buffer = NULL;
        qwi_source_release(source);
        free(bytes);
    }

    /* APNG frame 2 (index 2) composed straight alpha spot check: reference
     * (20,220,90,128) at (4,3) from the frozen corpus note. */
    {
        size_t size = 0u;
        uint8_t *bytes = load_corpus("apng/anim-blend-dispose-8x6.png", &size);
        QwiSource *source = NULL;
        uint8_t *pixels;
        QwiThumbnailOptions o = QWI_THUMBNAIL_OPTIONS_INIT;
        QwiThumbnailInfo ti = thumbnail_info_init();
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        o.box_width = 8u;
        o.box_height = 8u;
        o.frame = 2u;
        CHECK_OK(qwi_source_thumbnail(source, &o, &buffer, &ti));
        CHECK(ti.width == 8u && ti.height == 6u);
        pixels = qwi_test_buffer_copy(buffer, &size);
        CHECK(pixels != NULL && size == 192u);
        if (pixels != NULL) {
            const uint8_t *p = pixels + ((size_t)3 * 8u + 4u) * 4u;
            CHECK(p[0] == 20u && p[1] == 220u && p[2] == 90u && p[3] == 128u);
            free(pixels);
        }
        qwi_buffer_release(buffer);
        buffer = NULL;
        qwi_source_release(source);
        free(bytes);
    }
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* Positional reader: bounds, short reads, counters                          */
/* ------------------------------------------------------------------------- */

typedef struct MemoryReader {
    const uint8_t *data;
    size_t size;
    uint64_t calls;
    uint64_t max_end;
    uint64_t violations;      /* requests at/after size */
    size_t short_after;       /* 0 = never; else return 0 for offsets >= short_after */
    size_t short_len;         /* bytes to deliver before shorting (0 = short_after) */
} MemoryReader;

static size_t memory_read_at(void *user, uint64_t offset, uint8_t *dst, size_t size)
{
    MemoryReader *reader = (MemoryReader *)user;
    size_t available;
    reader->calls++;
    if (offset > reader->size || size > reader->size - offset) {
        reader->violations++;
        return 0u;
    }
    if (offset + size > reader->max_end) {
        reader->max_end = offset + size;
    }
    available = reader->size - (size_t)offset;
    if (available > size) {
        available = size;
    }
    if (reader->short_after != 0u && offset + available > reader->short_after) {
        /* deliver only up to short_after, then stop */
        available = (size_t)offset < reader->short_after ? reader->short_after - (size_t)offset : 0u;
    }
    if (available > 0u) {
        memcpy(dst, reader->data + offset, available);
    }
    return available;
}

/* M7 §4 colour/precision limitation: 16-bit gray PNG is reported truthfully
 * with BIT_DEPTH_REDUCED when the browse path normalises it to RGBA8. */
static void test_bit_depth_reduced_limitation(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/gray16-9x5.png", &size);
    QwiSourceInfo info = source_info_init();
    QwiSource *source = NULL;

    CHECK(bytes != NULL && size != 0u);
    CHECK_OK(qwi_probe_bytes(bytes, size, &info));
    CHECK(info.detect == (uint32_t)QWI_DETECT_SUPPORTED);
    CHECK(strcmp(info.format, "png") == 0);
    CHECK(info.bit_depth == 16u);
    CHECK((info.limitations & (uint32_t)QWI_LIMIT_BIT_DEPTH_REDUCED) != 0u);
    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    if (source != NULL) {
        QwiSourceInfo again = source_info_init();
        CHECK_OK(qwi_source_info(source, &again));
        CHECK(again.bit_depth == 16u);
        CHECK((again.limitations & (uint32_t)QWI_LIMIT_BIT_DEPTH_REDUCED) != 0u);
        qwi_source_release(source);
    }
    free(bytes);
    qwi_context_release(context);
}

static void test_readat(void)
{
    QwiContext *context = new_context();
    QwiContext *other = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("jpg/photo-513x257-q90-420.jpg", &size);
    MemoryReader reader;
    QwiSource *source = NULL;
    QwiSourceInfo info = source_info_init();
    QwiSourceInfo probe = source_info_init();

    CHECK(bytes != NULL);
    CHECK_OK(qwi_probe_bytes(bytes, size, &probe));
    memset(&reader, 0, sizeof(reader));
    reader.data = bytes;
    reader.size = size;
    CHECK_OK(qwi_source_open_readat(context, (uint64_t)size, memory_read_at, &reader, NULL,
                                    &source));
    CHECK(source != NULL);
    CHECK(reader.violations == 0u);
    CHECK(reader.calls > 0u);
    CHECK(reader.max_end <= (uint64_t)size);
    CHECK_OK(qwi_source_info(source, &info));
    CHECK(info.detect == (uint32_t)QWI_DETECT_SUPPORTED);
    CHECK((info.flags & (uint32_t)QWI_SOURCE_FLAG_READER_BACKED) != 0u);
    CHECK((info.flags & (uint32_t)QWI_SOURCE_FLAG_CONTENT_TAG_KNOWN) == 0u);
    CHECK(info.content_tag == 0u);
    CHECK(info.total_bytes == (uint64_t)size);
    CHECK(info.requested_bytes > 0u);
    CHECK(info.read_bytes > 0u);
    CHECK(info.read_bytes <= info.requested_bytes);
    CHECK(info.requested_bytes <= (uint64_t)size);
    /* Image's info_from materialises the declared range: the honest counter
     * equals the whole input size (never more). */
    CHECK(info.requested_bytes == (uint64_t)size);
    CHECK(info.stored_width == 513u && info.stored_height == 257u);
    {
        QwiSourceInfo second = source_info_init();
        uint64_t before = reader.calls;
        CHECK_OK(qwi_source_info(source, &second));
        CHECK(second.requested_bytes == info.requested_bytes);
        CHECK(reader.calls == before); /* cached facts: no more reads */
    }
    CHECK_ERROR(qwi_source_share(source, other, &source), QWI_E_UNSUPPORTED,
                QWI_ERROR_UNSUPPORTED, "source.not_shareable");
    CHECK(source == NULL); /* out was set to NULL on failure by share */

    /* fresh reader for the remaining sub-tests */
    {
        MemoryReader r2;
        QwiSource *s2 = NULL;
        memset(&r2, 0, sizeof(r2));
        r2.data = bytes;
        r2.size = size;
        CHECK_OK(qwi_source_open_readat(context, (uint64_t)size, memory_read_at, &r2, NULL, &s2));
        /* thumbnail on a positional source materialises through the reader */
        {
            QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
            QwiThumbnailInfo ti = thumbnail_info_init();
            QwiBuffer *tb = NULL;
            options.box_width = 64u;
            options.box_height = 64u;
            CHECK_OK(qwi_source_thumbnail(s2, &options, &tb, &ti));
            CHECK(tb != NULL && ti.width == 64u && ti.height == 32u);
            qwi_buffer_release(tb);
        }
        {
            QwiSourceInfo after = source_info_init();
            CHECK_OK(qwi_source_info(s2, &after));
            CHECK(r2.violations == 0u);
            CHECK(after.read_bytes >= (uint64_t)size);
            CHECK(after.requested_bytes >= (uint64_t)size);
        }
        qwi_source_release(s2);
    }

    /* short read inside the declared range -> IO category, source.short_read */
    {
        MemoryReader r3;
        QwiSource *s3 = NULL;
        memset(&r3, 0, sizeof(r3));
        r3.data = bytes;
        r3.size = size;
        r3.short_after = 512u;
        CHECK_ERROR(qwi_source_open_readat(context, (uint64_t)size, memory_read_at, &r3, NULL, &s3),
                    QWI_E_CORRUPT, QWI_ERROR_IO, "source.short_read");
        CHECK(s3 == NULL);
        CHECK(r3.violations == 0u);
    }
    /* declared EOF reached: short at the declared end is truncation/corrupt */
    {
        MemoryReader r4;
        QwiSource *s4 = NULL;
        uint64_t truncated = (uint64_t)size - 100u;
        memset(&r4, 0, sizeof(r4));
        r4.data = bytes;
        r4.size = (size_t)truncated;
        CHECK_ERROR(qwi_source_open_readat(context, truncated, memory_read_at, &r4, NULL, &s4),
                    QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "probe.corrupt");
        CHECK(s4 == NULL);
        CHECK(r4.violations == 0u);
    }
    /* argument checks */
    {
        MemoryReader r5;
        QwiSource *s5 = NULL;
        QwiSourceOptions borrow = QWI_SOURCE_OPTIONS_INIT;
        memset(&r5, 0, sizeof(r5));
        r5.data = bytes;
        r5.size = size;
        CHECK_ERROR(qwi_source_open_readat(context, 0u, memory_read_at, &r5, NULL, &s5),
                    QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "input.empty");
        CHECK_ERROR(qwi_source_open_readat(context, (uint64_t)size, NULL, &r5, NULL, &s5),
                    QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        borrow.flags = (uint32_t)QWI_SOURCE_OPEN_BORROW;
        CHECK_ERROR(qwi_source_open_readat(context, (uint64_t)size, memory_read_at, &r5, &borrow,
                                           &s5),
                    QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
        CHECK(s5 == NULL);
    }
    free(bytes);
    qwi_context_release(other);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* Sharing, ownership, borrowing and context limits                          */
/* ------------------------------------------------------------------------- */

static void test_share_and_ownership(void)
{
    QwiContext *first = new_context();
    QwiContext *second = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    QwiSource *source = NULL;
    QwiSource *shared = NULL;
    QwiSourceInfo info = source_info_init();

    CHECK_OK(qwi_source_open_bytes(first, bytes, size, NULL, &source));
    CHECK_OK(qwi_source_share(source, second, &shared));
    CHECK(shared != NULL);
    CHECK_OK(qwi_source_info(shared, &info));
    CHECK(info.requested_bytes == 0u && info.read_bytes == 0u);
    CHECK(info.content_tag != 0u);
    CHECK((info.flags & (uint32_t)QWI_SOURCE_FLAG_CONTENT_TAG_KNOWN) != 0u);
    {
        QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
        QwiThumbnailInfo ti = thumbnail_info_init();
        QwiBuffer *tb = NULL;
        uint32_t w = 0u, h = 0u;
        uint8_t *pixels;
        size_t pixel_size = 0u;
        options.box_width = 9u;
        options.box_height = 7u;
        CHECK_OK(qwi_source_thumbnail(shared, &options, &tb, &ti));
        CHECK(ti.width == 9u && ti.height == 7u);
        pixels = qwi_test_buffer_copy(tb, &pixel_size);
        CHECK(pixels != NULL);
        CHECK(pixel_size == (size_t)9u * 7u * 4u);
        w = ti.width;
        h = ti.height;
        CHECK(w == 9u && h == 7u);
        free(pixels);
        qwi_buffer_release(tb);
    }
    qwi_source_release(source);
    qwi_source_release(source); /* idempotent */
    {
        QwiSourceInfo closed = source_info_init();
        CHECK_ERROR(qwi_source_info(source, &closed), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                    "closed.handle");
    }
    qwi_context_release(first);
    /* the shared handle survives the original context */
    {
        QwiSourceInfo still = source_info_init();
        CHECK_OK(qwi_source_info(shared, &still));
        CHECK(still.stored_width == 9u && still.requested_bytes == 0u);
    }
    qwi_source_release(shared);
    qwi_source_release(shared);
    qwi_context_release(second);

    /* borrowed bytes: no copy counted, flag set, not shareable */
    {
        QwiContext *c = new_context();
        QwiContext *d = new_context();
        uint8_t *data = (uint8_t *)malloc(size);
        QwiSource *borrowed = NULL;
        QwiSource *other = NULL;
        QwiSourceOptions options = QWI_SOURCE_OPTIONS_INIT;
        QwiSourceInfo bi = source_info_init();
        CHECK(data != NULL);
        memcpy(data, bytes, size);
        options.flags = (uint32_t)QWI_SOURCE_OPEN_BORROW;
        CHECK_OK(qwi_source_open_bytes(c, data, size, &options, &borrowed));
        CHECK_OK(qwi_source_info(borrowed, &bi));
        CHECK((bi.flags & (uint32_t)QWI_SOURCE_FLAG_BORROWED_BYTES) != 0u);
        CHECK(bi.requested_bytes == 0u && bi.read_bytes == 0u);
        CHECK(bi.stored_width == 9u && bi.stored_height == 7u);
        CHECK_ERROR(qwi_source_share(borrowed, d, &other), QWI_E_UNSUPPORTED,
                    QWI_ERROR_UNSUPPORTED, "source.not_shareable");
        qwi_source_release(borrowed);
        qwi_context_release(c);
        qwi_context_release(d);
        free(data);
    }
    free(bytes);

    /* options validation */
    {
        QwiContext *c = new_context();
        QwiSource *s = NULL;
        QwiSourceOptions options = QWI_SOURCE_OPTIONS_INIT;
        options.struct_size -= 4u;
        CHECK_ERROR(qwi_source_open_bytes(c, bytes, size, &options, &s), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
        options = (QwiSourceOptions)QWI_SOURCE_OPTIONS_INIT;
        options.version = 2u;
        CHECK_ERROR(qwi_source_open_bytes(c, bytes, size, &options, &s), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
        options = (QwiSourceOptions)QWI_SOURCE_OPTIONS_INIT;
        options.flags = 8u;
        CHECK_ERROR(qwi_source_open_bytes(c, bytes, size, &options, &s), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
        options = (QwiSourceOptions)QWI_SOURCE_OPTIONS_INIT;
        options.reserved[0] = 1u;
        CHECK_ERROR(qwi_source_open_bytes(c, bytes, size, &options, &s), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
        CHECK(s == NULL);
        qwi_context_release(c);
    }
}

static void test_limits_and_arguments(void)
{
    QwiContext *context = new_context();
    uint8_t bytes[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    QwiSourceInfo info = source_info_init();
    QwiSource *source = NULL;

    /* probe: NULL buffer with a non-zero size is an argument error; an empty
     * buffer classifies as corrupt. */
    CHECK_ERROR(qwi_probe_bytes(NULL, 5u, &info), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    info = source_info_init();
    CHECK_OK(qwi_probe_bytes(NULL, 0u, &info));
    CHECK(info.detect == (uint32_t)QWI_DETECT_CORRUPT);
    CHECK_ERROR(qwi_probe_bytes(bytes, sizeof(bytes), NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    info = source_info_init();
    info.struct_size = 4u;
    CHECK_ERROR(qwi_probe_bytes(bytes, sizeof(bytes), &info), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    CHECK(info.struct_size == 0u);
    info = source_info_init();
    info.version = 3u;
    CHECK_ERROR(qwi_probe_bytes(bytes, sizeof(bytes), &info), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
    info = source_info_init();
    info.reserved[1] = 1u;
    CHECK_ERROR(qwi_probe_bytes(bytes, sizeof(bytes), &info), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");

    CHECK_ERROR(qwi_source_open_bytes(NULL, bytes, sizeof(bytes), NULL, &source),
                QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_source_open_bytes(context, NULL, 5u, NULL, &source), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_source_open_bytes(context, bytes, 0u, NULL, &source), QWI_E_CORRUPT,
                QWI_ERROR_MALFORMED, "input.empty");
    CHECK(source == NULL);

    /* context limits are checked from the parsed header before any decode */
    {
        size_t size = 0u;
        uint8_t *pattern = load_corpus("png/rgba-pattern-9x7.png", &size);
        QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *small = NULL;
        QwiContext *smaller = NULL;
        options.max_dimension = 8u;
        CHECK_OK(qwi_context_create(&options, &small));
        CHECK_ERROR(qwi_source_open_bytes(small, pattern, size, NULL, &source), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "limit.dimension");
        CHECK(source == NULL);
        options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
        options.max_pixels = 10u;
        CHECK_OK(qwi_context_create(&options, &smaller));
        CHECK_ERROR(qwi_source_open_bytes(smaller, pattern, size, NULL, &source), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "limit.pixels");
        CHECK(source == NULL);
        qwi_context_release(small);
        qwi_context_release(smaller);
        free(pattern);
    }

    /* frame/thumbnail validation of the informational outputs */
    {
        size_t size = 0u;
        uint8_t *pattern = load_corpus("png/rgba-pattern-9x7.png", &size);
        QwiFrameInfo frame = frame_info_init();
        QwiThumbnailInfo ti = thumbnail_info_init();
        CHECK_OK(qwi_source_open_bytes(context, pattern, size, NULL, &source));
        frame.struct_size = 4u;
        CHECK_ERROR(qwi_source_frame_info(source, 0u, &frame), QWI_E_ABI,
                    QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
        CHECK(frame.struct_size == 0u);
        frame = frame_info_init();
        CHECK_ERROR(qwi_source_frame_info(NULL, 0u, &frame), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        frame = frame_info_init();
        CHECK_ERROR(qwi_source_frame_info(source, 0u, NULL), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
        ti.struct_size = 4u;
        CHECK_ERROR(qwi_source_thumbnail(source,
                                          NULL, NULL, &ti),
                    QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
        CHECK(ti.struct_size == 0u);
        qwi_source_release(source);
        source = NULL;
        free(pattern);
    }
    qwi_context_release(context);
}

int main(void)
{
    test_browse_abi_gate();
    test_format_capabilities();
    test_corpus_classification();
    test_frame_timing();
    test_orientation();
    test_thumbnail_geometry();
    test_thumbnail_limitations();
    test_bit_depth_reduced_limitation();
    test_readat();
    test_share_and_ownership();
    test_limits_and_arguments();
    TEST_MAIN_REPORT("qwi_browse_test");
}
