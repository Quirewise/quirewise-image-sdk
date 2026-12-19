/*
 * Quirewise Image SDK - M3 JPEG import/export, opaque-only rule, loss /
 * metadata / orientation diagnostics and failure isolation.
 *
 * Drives only the public header and the linked SDK library.  JPEG fixtures
 * are committed under tests/fixtures (generated at development time by
 * tests/tools/gen_jpeg_fixtures.py; Pillow is not a build or test dependency).
 */
#include "test_util.h"

static const uint8_t pattern[4 * 3 * 3] = {
    255, 0,   0,   0,   255, 0,   0,   0,   255, 255, 255, 0,
    0,   0,   0,   255, 255, 255, 128, 128, 128, 10,  20,  30,
    200, 100, 50,  50,  100, 200, 30,  200, 100, 240, 220, 200,
};

static int channel_near(uint8_t actual, int expected, int tolerance)
{
    int difference = (int)actual - expected;
    if (difference < 0) {
        difference = -difference;
    }
    return difference <= tolerance;
}

static QwiContext *create_context(const QwiContextOptions *options)
{
    QwiContext *context = NULL;
    CHECK_OK(qwi_context_create(options, &context));
    return context;
}

static uint8_t *read_fixture(const char *name, size_t *size)
{
    uint8_t *data = qwi_test_read_fixture(name, size);
    CHECK(data != NULL);
    return data;
}

static QwiSnapshot *take_snapshot(QwiProject *project)
{
    QwiSnapshot *snapshot = NULL;
    CHECK_OK(qwi_snapshot(project, &snapshot));
    CHECK(snapshot != NULL);
    return snapshot;
}

static uint8_t *render_snapshot(QwiSnapshot *snapshot, uint32_t *width, uint32_t *height,
                                size_t *size)
{
    uint8_t *pixels = qwi_test_render_copy(snapshot, width, height, size);
    CHECK(pixels != NULL);
    return pixels;
}

static QwiSnapshotDiagnostics diagnostics_of(QwiSnapshot *snapshot)
{
    QwiSnapshotDiagnostics result;
    memset(&result, 0xAA, sizeof(result));
    CHECK_OK(qwi_snapshot_diagnostics(snapshot, &result));
    CHECK(result.struct_size == (uint32_t)sizeof(result));
    return result;
}

static QwiProject *open_jpeg_fixture(QwiContext *context, const char *name)
{
    size_t size = 0u;
    uint8_t *data = read_fixture(name, &size);
    QwiProject *project = NULL;
    QwiStatus status = qwi_open_bytes(context, data, size, &project);
    if (status != QWI_OK) {
        QwiErrorInfo info;
        (void)qwi_error_get(&info);
        fprintf(stderr, "open %s failed: %s (%s): %s\n", name, qwi_status_name(status),
                info.detail, info.message);
    }
    CHECK(status == QWI_OK);
    CHECK(project != NULL);
    free(data);
    return project;
}

static void expect_open_error(QwiContext *context, const char *name, QwiStatus expected_status,
                              QwiErrorCategory expected_category, const char *expected_detail)
{
    size_t size = 0u;
    uint8_t *data = read_fixture(name, &size);
    QwiProject *project = (QwiProject *)(uintptr_t)1u;
    CHECK_ERROR(qwi_open_bytes(context, data, size, &project), expected_status,
                expected_category, expected_detail);
    CHECK(project == NULL);
    free(data);
}

/* Walk a JPEG produced by qwi_encode: check SOI/EOI and that no EXIF/ICC/XMP/
 * COM metadata segments were written.  Returns 1 when the structure is clean. */
static int jpeg_structure_is_metadata_free(const uint8_t *data, size_t size)
{
    size_t position = 2u;
    int saw_sof = 0;
    int saw_sos = 0;

    if (size < 4u || data[0] != 0xFFu || data[1] != 0xD8u || data[size - 2u] != 0xFFu ||
        data[size - 1u] != 0xD9u) {
        return 0;
    }
    while (position + 2u <= size) {
        uint8_t marker;
        size_t length;
        if (data[position] != 0xFFu) {
            return 0;
        }
        while (position < size && data[position] == 0xFFu) {
            position++;
        }
        if (position >= size) {
            return 0;
        }
        marker = data[position++];
        if (marker == 0xD9u) {
            return saw_sof && saw_sos;
        }
        if (marker == 0x01u || (marker >= 0xD0u && marker <= 0xD7u)) {
            continue;
        }
        if (position + 2u > size || marker == 0xD8u) {
            return 0;
        }
        length = ((size_t)data[position] << 8) | (size_t)data[position + 1u];
        if (length < 2u || length > size - position) {
            return 0;
        }
        /* APP1..APP15 and COM would be metadata; APP0 JFIF is the codec header. */
        if ((marker >= 0xE1u && marker <= 0xEFu) || marker == 0xFEu) {
            return 0;
        }
        if (marker == 0xDAu) {
            saw_sos = 1;
            break;
        }
        if ((marker >= 0xC0u && marker <= 0xCFu) && marker != 0xC4u && marker != 0xC8u &&
            marker != 0xCCu) {
            saw_sof = 1;
        }
        position += length;
    }
    return saw_sof && saw_sos;
}

static void test_open_jpeg_rgb(void)
{
    QwiContext *context = create_context(NULL);
    QwiProject *project = open_jpeg_fixture(context, "jpeg-rgb-4x3.jpg");
    QwiSnapshot *snapshot;
    QwiSnapshotDiagnostics diagnostics;
    size_t instance_count = 0u;
    QwiInstanceInfo *instances;
    uint32_t width = 0u, height = 0u, x, y;
    size_t size = 0u;
    uint8_t *rgba;

    if (context == NULL || project == NULL) {
        return;
    }
    snapshot = take_snapshot(project);
    instances = qwi_test_instances(snapshot, &instance_count);
    CHECK(instances != NULL && instance_count == 1u);
    if (instances != NULL && instance_count == 1u) {
        CHECK(strcmp(instances[0].id, "first") == 0);
        CHECK(strcmp(instances[0].resource, "source") == 0);
        CHECK(instances[0].x == 0 && instances[0].y == 0 && instances[0].order == 0);
    }
    free(instances);

    diagnostics = diagnostics_of(snapshot);
    CHECK(diagnostics.source_format == (uint32_t)QWI_SOURCE_JPEG);
    CHECK(diagnostics.flags == (QWI_SNAPSHOT_INFO_LOSSY_SOURCE | QWI_SNAPSHOT_INFO_OPAQUE));
    CHECK(diagnostics.exif_orientation == 0u);

    rgba = render_snapshot(snapshot, &width, &height, &size);
    CHECK(width == 4u && height == 3u && size == 48u);
    if (rgba != NULL && size == 48u) {
        for (y = 0u; y < 3u; y++) {
            for (x = 0u; x < 4u; x++) {
                const uint8_t *pixel = rgba + ((size_t)y * 4u + x) * 4u;
                const uint8_t *source = pattern + ((size_t)y * 4u + x) * 3u;
                CHECK(pixel[3] == 255u); /* JPEG pixels are opaque */
                CHECK(channel_near(pixel[0], source[0], 12));
                CHECK(channel_near(pixel[1], source[1], 12));
                CHECK(channel_near(pixel[2], source[2], 12));
            }
        }
    }
    free(rgba);

    qwi_snapshot_release(snapshot);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void test_open_jpeg_gray(void)
{
    QwiContext *context = create_context(NULL);
    QwiProject *project = open_jpeg_fixture(context, "jpeg-gray-2x2.jpg");
    QwiSnapshot *snapshot;
    QwiSnapshotDiagnostics diagnostics;
    uint32_t width = 0u, height = 0u;
    size_t size = 0u;
    uint8_t *rgba;
    const uint8_t expected[4] = { 0u, 80u, 160u, 255u };
    size_t i;

    if (context == NULL || project == NULL) {
        return;
    }
    snapshot = take_snapshot(project);
    diagnostics = diagnostics_of(snapshot);
    CHECK(diagnostics.source_format == (uint32_t)QWI_SOURCE_JPEG);
    CHECK(diagnostics.flags == (QWI_SNAPSHOT_INFO_LOSSY_SOURCE | QWI_SNAPSHOT_INFO_OPAQUE));
    CHECK(diagnostics.exif_orientation == 0u);
    rgba = render_snapshot(snapshot, &width, &height, &size);
    CHECK(width == 2u && height == 2u && size == 16u);
    if (rgba != NULL && size == 16u) {
        for (i = 0u; i < 4u; i++) {
            const uint8_t *pixel = rgba + i * 4u;
            CHECK(pixel[0] == pixel[1] && pixel[1] == pixel[2]); /* grey expanded to RGB */
            CHECK(pixel[3] == 255u);
            CHECK(channel_near(pixel[0], expected[i], 8));
        }
    }
    free(rgba);
    qwi_snapshot_release(snapshot);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void test_orientation_and_metadata_diagnostics(void)
{
    QwiContext *context = create_context(NULL);
    QwiProject *base_project = open_jpeg_fixture(context, "jpeg-rgb-4x3.jpg");
    QwiSnapshot *base_snapshot;
    uint32_t base_w = 0u, base_h = 0u;
    size_t base_size = 0u;
    uint8_t *base_rgba;

    if (context == NULL || base_project == NULL) {
        return;
    }
    base_snapshot = take_snapshot(base_project);
    base_rgba = render_snapshot(base_snapshot, &base_w, &base_h, &base_size);

    /* EXIF Orientation=6 must NOT be applied: dimensions stay 4x3 and every
     * pixel equals the same pattern JPEG without EXIF (metadata only differs). */
    {
        QwiProject *project = open_jpeg_fixture(context, "jpeg-exif-orient6-4x3.jpg");
        QwiSnapshot *snapshot;
        QwiSnapshotDiagnostics diagnostics;
        uint32_t width = 0u, height = 0u;
        size_t size = 0u;
        uint8_t *rgba;
        if (project != NULL) {
            snapshot = take_snapshot(project);
            diagnostics = diagnostics_of(snapshot);
            CHECK(diagnostics.source_format == (uint32_t)QWI_SOURCE_JPEG);
            CHECK(diagnostics.exif_orientation == 6u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_EXIF_ORIENTATION) != 0u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_METADATA_DISCARDED) != 0u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_LOSSY_SOURCE) != 0u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_OPAQUE) != 0u);
            rgba = render_snapshot(snapshot, &width, &height, &size);
            CHECK(width == 4u && height == 3u); /* stored orientation, not rotated */
            if (rgba != NULL && base_rgba != NULL) {
                CHECK(size == base_size && memcmp(rgba, base_rgba, base_size) == 0);
            }
            free(rgba);

            /* Provenance travels with the state through edits/transforms. */
            CHECK_OK(qwi_rotate(project, 1u));
            {
                QwiSnapshot *rotated = take_snapshot(project);
                QwiSnapshotDiagnostics rotated_diag = diagnostics_of(rotated);
                CHECK(rotated_diag.source_format == (uint32_t)QWI_SOURCE_JPEG);
                CHECK(rotated_diag.exif_orientation == 6u);
                CHECK(rotated_diag.flags == diagnostics.flags);
                qwi_snapshot_release(rotated);
            }
            qwi_snapshot_release(snapshot);
            qwi_project_release(project);
        }
    }

    /* EXIF Orientation=1: tag present (reported raw) but normal; no
     * orientation warning flag.  EXIF metadata is still flagged as discarded. */
    {
        QwiProject *project = open_jpeg_fixture(context, "jpeg-exif-orient1-4x3.jpg");
        if (project != NULL) {
            QwiSnapshot *snapshot = take_snapshot(project);
            QwiSnapshotDiagnostics diagnostics = diagnostics_of(snapshot);
            CHECK(diagnostics.source_format == (uint32_t)QWI_SOURCE_JPEG);
            CHECK(diagnostics.exif_orientation == 1u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_EXIF_ORIENTATION) == 0u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_METADATA_DISCARDED) != 0u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_OPAQUE) != 0u);
            qwi_snapshot_release(snapshot);
            qwi_project_release(project);
        }
    }

    /* XMP (APP1, non-EXIF): metadata discarded, no EXIF orientation. */
    {
        QwiProject *project = open_jpeg_fixture(context, "jpeg-xmp-4x3.jpg");
        if (project != NULL) {
            QwiSnapshot *snapshot = take_snapshot(project);
            QwiSnapshotDiagnostics diagnostics = diagnostics_of(snapshot);
            CHECK(diagnostics.source_format == (uint32_t)QWI_SOURCE_JPEG);
            CHECK(diagnostics.exif_orientation == 0u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_EXIF_ORIENTATION) == 0u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_METADATA_DISCARDED) != 0u);
            qwi_snapshot_release(snapshot);
            qwi_project_release(project);
        }
    }

    /* Progressive JPEG is accepted when Image's decoder supports it; the
     * fixture is a valid progressive encoding of the same pattern. */
    {
        QwiProject *project = open_jpeg_fixture(context, "jpeg-progressive-4x3.jpg");
        if (project != NULL) {
            QwiSnapshot *snapshot = take_snapshot(project);
            QwiSnapshotDiagnostics diagnostics = diagnostics_of(snapshot);
            uint32_t width = 0u, height = 0u;
            size_t size = 0u;
            uint8_t *rgba = render_snapshot(snapshot, &width, &height, &size);
            CHECK(width == 4u && height == 3u);
            CHECK(diagnostics.source_format == (uint32_t)QWI_SOURCE_JPEG);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_LOSSY_SOURCE) != 0u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_OPAQUE) != 0u);
            CHECK(diagnostics.exif_orientation == 0u);
            CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_METADATA_DISCARDED) == 0u);
            free(rgba);
            qwi_snapshot_release(snapshot);
            qwi_project_release(project);
        }
    }

    free(base_rgba);
    qwi_snapshot_release(base_snapshot);
    qwi_project_release(base_project);
    qwi_context_release(context);
}

static void test_malformed_and_unsupported_jpeg(void)
{
    QwiContext *context = create_context(NULL);
    QwiProject *project = open_jpeg_fixture(context, "jpeg-rgb-4x3.jpg");
    QwiSnapshot *before = NULL;
    uint32_t before_w = 0u, before_h = 0u;
    size_t before_size = 0u;
    uint8_t *before_rgba;

    if (context == NULL || project == NULL) {
        return;
    }
    before = take_snapshot(project);
    before_rgba = render_snapshot(before, &before_w, &before_h, &before_size);

    expect_open_error(context, "jpeg-truncated-scan.jpg", QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                      "jpeg.decode");
    expect_open_error(context, "jpeg-truncated-header.jpg", QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                      "jpeg.header");
    expect_open_error(context, "jpeg-soi-only.jpg", QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                      "jpeg.header");
    expect_open_error(context, "jpeg-zero-dims.jpg", QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                      "jpeg.header");
    expect_open_error(context, "jpeg-bad-precision.jpg", QWI_E_UNSUPPORTED,
                      QWI_ERROR_UNSUPPORTED, "jpeg.precision");
    expect_open_error(context, "jpeg-corrupt-scan.jpg", QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                      "jpeg.decode");
    /* Empty bytes and bytes that are neither PNG nor JPEG keep their M2 codes. */
    {
        QwiProject *failed = (QwiProject *)(uintptr_t)1u;
        uint8_t none[3] = { 0x00u, 0x11u, 0x22u };
        CHECK_ERROR(qwi_open_bytes(context, none, 0u, &failed), QWI_E_CORRUPT,
                    QWI_ERROR_MALFORMED, "input.empty");
        CHECK(failed == NULL);
        failed = (QwiProject *)(uintptr_t)1u;
        CHECK_ERROR(qwi_open_bytes(context, none, sizeof(none), &failed), QWI_E_UNSUPPORTED,
                    QWI_ERROR_UNSUPPORTED, "png.signature");
        CHECK(failed == NULL);
    }

    /* Failures never touch an existing project or snapshot. */
    {
        QwiSnapshot *after = take_snapshot(project);
        uint32_t w = 0u, h = 0u;
        size_t size = 0u;
        uint8_t *rgba = render_snapshot(after, &w, &h, &size);
        CHECK(w == before_w && h == before_h && size == before_size);
        if (rgba != NULL && before_rgba != NULL) {
            CHECK(memcmp(rgba, before_rgba, before_size) == 0);
        }
        free(rgba);
        qwi_snapshot_release(after);
    }

    free(before_rgba);
    qwi_snapshot_release(before);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void test_open_jpeg_limits(void)
{
    /* max_dimension boundary: 4x3 needs max_dimension >= 4. */
    {
        QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *context;
        options.max_dimension = 3u;
        context = create_context(&options);
        if (context != NULL) {
            expect_open_error(context, "jpeg-rgb-4x3.jpg", QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                              "limit.dimension");
            qwi_context_release(context);
        }
    }
    /* max_pixels boundary: 4x3 = 12 pixels. */
    {
        QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *context;
        options.max_pixels = 8u;
        context = create_context(&options);
        if (context != NULL) {
            expect_open_error(context, "jpeg-rgb-4x3.jpg", QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                              "limit.pixels");
            qwi_context_release(context);
        }
    }
    /* Exact boundary succeeds. */
    {
        QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *context;
        QwiProject *project;
        options.max_dimension = 4u;
        options.max_pixels = 12u;
        context = create_context(&options);
        if (context != NULL) {
            project = open_jpeg_fixture(context, "jpeg-rgb-4x3.jpg");
            if (project != NULL) {
                qwi_project_release(project);
            }
            qwi_context_release(context);
        }
    }
    /* Encoded input size limit. */
    {
        QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *context;
        options.max_encoded_bytes = 200u;
        context = create_context(&options);
        if (context != NULL) {
            expect_open_error(context, "jpeg-rgb-4x3.jpg", QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                              "input.too_large");
            qwi_context_release(context);
        }
    }
}

static void test_encode_jpeg_opaque_roundtrip(void)
{
    QwiContext *context = create_context(NULL);
    QwiProject *project = NULL;
    QwiSnapshot *snapshot;
    QwiSnapshotDiagnostics diagnostics;
    QwiBuffer *jpeg = NULL;
    QwiBuffer *jpeg_again = NULL;
    QwiBuffer *png = NULL;
    QwiBufferInfo info;
    uint8_t *jpeg_bytes = NULL;
    uint8_t *jpeg_bytes_again = NULL;
    size_t jpeg_size = 0u, again_size = 0u;
    uint8_t rgba[16 * 16 * 4];
    size_t i;

    if (context == NULL) {
        return;
    }
    for (i = 0u; i < 16u * 16u; i++) {
        rgba[i * 4u + 0u] = 255u;
        rgba[i * 4u + 1u] = 0u;
        rgba[i * 4u + 2u] = 0u;
        rgba[i * 4u + 3u] = 255u;
    }
    CHECK_OK(qwi_from_rgba(context, 16u, 16u, rgba, sizeof(rgba), &project));
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    snapshot = take_snapshot(project);
    diagnostics = diagnostics_of(snapshot);
    CHECK(diagnostics.source_format == (uint32_t)QWI_SOURCE_RGBA8);
    CHECK(diagnostics.flags == QWI_SNAPSHOT_INFO_OPAQUE);

    CHECK_OK(qwi_encode(snapshot, QWI_OUTPUT_JPEG, &jpeg));
    CHECK(jpeg != NULL);
    if (jpeg != NULL) {
        CHECK_OK(qwi_buffer_info(jpeg, &info));
        CHECK(info.struct_size == (uint32_t)sizeof(info));
        CHECK(info.format == (uint32_t)QWI_BUFFER_JPEG);
        CHECK(info.width == 16u && info.height == 16u);
        CHECK(info.size > 100u && info.size < 10000u);
        jpeg_bytes = qwi_test_buffer_copy(jpeg, &jpeg_size);
        CHECK(jpeg_bytes != NULL && jpeg_size == (size_t)info.size);
    }
    /* Deterministic: a second encode of the same snapshot gives identical bytes. */
    CHECK_OK(qwi_encode(snapshot, QWI_OUTPUT_JPEG, &jpeg_again));
    if (jpeg_again != NULL) {
        jpeg_bytes_again = qwi_test_buffer_copy(jpeg_again, &again_size);
    }
    if (jpeg_bytes != NULL && jpeg_bytes_again != NULL) {
        CHECK(again_size == jpeg_size && memcmp(jpeg_bytes, jpeg_bytes_again, jpeg_size) == 0);
        CHECK(jpeg_structure_is_metadata_free(jpeg_bytes, jpeg_size));
        CHECK(jpeg_bytes[0] == 0xFFu && jpeg_bytes[1] == 0xD8u);
        CHECK(jpeg_bytes[jpeg_size - 2u] == 0xFFu && jpeg_bytes[jpeg_size - 1u] == 0xD9u);
    }
    qwi_buffer_release(jpeg_again);
    qwi_buffer_release(jpeg);

    /* PNG still works on the same opaque snapshot and is lossless. */
    CHECK_OK(qwi_encode(snapshot, QWI_OUTPUT_PNG, &png));
    if (png != NULL) {
        QwiBufferInfo png_info;
        CHECK_OK(qwi_buffer_info(png, &png_info));
        CHECK(png_info.format == (uint32_t)QWI_BUFFER_PNG);
        qwi_buffer_release(png);
    }

    /* Decode the exported JPEG through qwi_open_bytes: same dimensions, fully
     * opaque, near-red within the codec's loss (measured max error 4). */
    if (jpeg_bytes != NULL) {
        QwiProject *reopened = NULL;
        QwiStatus status = qwi_open_bytes(context, jpeg_bytes, jpeg_size, &reopened);
        CHECK(status == QWI_OK);
        if (reopened != NULL) {
            QwiSnapshot *js = take_snapshot(reopened);
            QwiSnapshotDiagnostics jd = diagnostics_of(js);
            uint32_t w = 0u, h = 0u;
            size_t size = 0u;
            uint8_t *pixels = render_snapshot(js, &w, &h, &size);
            CHECK(w == 16u && h == 16u && size == 16u * 16u * 4u);
            CHECK(jd.source_format == (uint32_t)QWI_SOURCE_JPEG);
            CHECK(jd.flags == (QWI_SNAPSHOT_INFO_LOSSY_SOURCE | QWI_SNAPSHOT_INFO_OPAQUE));
            CHECK(jd.exif_orientation == 0u);
            if (pixels != NULL) {
                for (i = 0u; i < 16u * 16u; i++) {
                    const uint8_t *pixel = pixels + i * 4u;
                    CHECK(pixel[3] == 255u);
                    CHECK(pixel[0] >= 240u);
                    CHECK(pixel[1] <= 12u);
                    CHECK(pixel[2] <= 12u);
                }
            }
            free(pixels);
            qwi_snapshot_release(js);
            qwi_project_release(reopened);
        }
        free(jpeg_bytes);
    }
    free(jpeg_bytes_again);

    /* Opaque PNG input is eligible for JPEG export too. */
    {
        size_t size = 0u;
        uint8_t *data = read_fixture("rgb-2x1.png", &size);
        QwiProject *from_png = NULL;
        CHECK_OK(qwi_open_bytes(context, data, size, &from_png));
        free(data);
        if (from_png != NULL) {
            QwiSnapshot *ps = take_snapshot(from_png);
            QwiSnapshotDiagnostics pd = diagnostics_of(ps);
            QwiBuffer *pjpg = NULL;
            CHECK(pd.source_format == (uint32_t)QWI_SOURCE_PNG);
            CHECK((pd.flags & QWI_SNAPSHOT_INFO_OPAQUE) != 0u);
            CHECK_OK(qwi_encode(ps, QWI_OUTPUT_JPEG, &pjpg));
            CHECK(pjpg != NULL);
            if (pjpg != NULL) {
                QwiBufferInfo pi;
                CHECK_OK(qwi_buffer_info(pjpg, &pi));
                CHECK(pi.format == (uint32_t)QWI_BUFFER_JPEG && pi.width == 2u && pi.height == 1u);
                qwi_buffer_release(pjpg);
            }
            qwi_snapshot_release(ps);
            qwi_project_release(from_png);
        }
    }

    qwi_snapshot_release(snapshot);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void test_encode_jpeg_rejects_non_opaque(void)
{
    QwiContext *context = create_context(NULL);
    QwiProject *project = NULL;
    QwiSnapshot *snapshot;
    QwiSnapshotDiagnostics diagnostics;
    QwiBuffer *out = (QwiBuffer *)(uintptr_t)1u;
    uint32_t width = 0u, height = 0u;
    size_t size = 0u;
    uint8_t *before_rgba;
    uint8_t *after_rgba;

    if (context == NULL) {
        return;
    }
    /* Transparent PNG: alphas 0, 64, 128, 255. */
    {
        size_t png_size = 0u;
        uint8_t *data = read_fixture("transparent-2x2.png", &png_size);
        CHECK_OK(qwi_open_bytes(context, data, png_size, &project));
        free(data);
    }
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    snapshot = take_snapshot(project);
    diagnostics = diagnostics_of(snapshot);
    CHECK(diagnostics.source_format == (uint32_t)QWI_SOURCE_PNG);
    CHECK((diagnostics.flags & QWI_SNAPSHOT_INFO_OPAQUE) == 0u);
    before_rgba = render_snapshot(snapshot, &width, &height, &size);
    CHECK(width == 2u && height == 2u && size == 16u);

    out = (QwiBuffer *)(uintptr_t)1u;
    CHECK_ERROR(qwi_encode(snapshot, QWI_OUTPUT_JPEG, &out), QWI_E_FIDELITY,
                QWI_ERROR_FIDELITY_LOSS, "encode.jpeg.alpha_not_opaque");
    CHECK(out == NULL);
    {
        QwiErrorInfo info;
        CHECK(qwi_error_get(&info) == QWI_E_FIDELITY);
        CHECK(info.status == QWI_E_FIDELITY);
        CHECK(strstr(info.message, "alpha 0") != NULL);
        CHECK(strstr(info.message, "never dropped") != NULL);
    }

    /* The snapshot and its pixels are unchanged; PNG encode still works. */
    after_rgba = render_snapshot(snapshot, &width, &height, &size);
    CHECK(after_rgba != NULL && before_rgba != NULL);
    if (after_rgba != NULL && before_rgba != NULL) {
        CHECK(memcmp(before_rgba, after_rgba, size) == 0);
    }
    free(after_rgba);
    free(before_rgba);
    {
        QwiBuffer *png = NULL;
        CHECK_OK(qwi_encode(snapshot, QWI_OUTPUT_PNG, &png));
        CHECK(png != NULL);
        qwi_buffer_release(png);
    }
    qwi_snapshot_release(snapshot);
    qwi_project_release(project);

    /* A single alpha of 254 is enough to refuse JPEG (reported at its pixel). */
    {
        uint8_t pixel[2 * 2 * 4] = {
            255, 0, 0, 255, 0, 255, 0, 254,
            0, 0, 255, 255, 10, 20, 30, 255,
        };
        QwiProject *p2 = NULL;
        CHECK_OK(qwi_from_rgba(context, 2u, 2u, pixel, sizeof(pixel), &p2));
        if (p2 != NULL) {
            QwiSnapshot *s2 = take_snapshot(p2);
            QwiBuffer *jpg = (QwiBuffer *)(uintptr_t)1u;
            QwiErrorInfo info;
            QwiSnapshotDiagnostics d2 = diagnostics_of(s2);
            CHECK((d2.flags & QWI_SNAPSHOT_INFO_OPAQUE) == 0u);
            CHECK_ERROR(qwi_encode(s2, QWI_OUTPUT_JPEG, &jpg), QWI_E_FIDELITY,
                        QWI_ERROR_FIDELITY_LOSS, "encode.jpeg.alpha_not_opaque");
            CHECK(jpg == NULL);
            CHECK(qwi_error_get(&info) == QWI_E_FIDELITY);
            CHECK(strstr(info.message, "(1, 0)") != NULL);
            CHECK(strstr(info.message, "alpha 254") != NULL);
            qwi_snapshot_release(s2);
            qwi_project_release(p2);
        }
    }

    /* Fully transparent canvas (one pixel A=0) is also refused. */
    {
        uint8_t pixel[4] = { 255, 0, 0, 0 };
        QwiProject *p3 = NULL;
        CHECK_OK(qwi_from_rgba(context, 1u, 1u, pixel, sizeof(pixel), &p3));
        if (p3 != NULL) {
            QwiSnapshot *s3 = take_snapshot(p3);
            QwiBuffer *jpg = (QwiBuffer *)(uintptr_t)1u;
            CHECK_ERROR(qwi_encode(s3, QWI_OUTPUT_JPEG, &jpg), QWI_E_FIDELITY,
                        QWI_ERROR_FIDELITY_LOSS, "encode.jpeg.alpha_not_opaque");
            CHECK(jpg == NULL);
            qwi_snapshot_release(s3);
            qwi_project_release(p3);
        }
    }

    qwi_context_release(context);
}

static void test_encode_jpeg_limits(void)
{
    QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
    QwiContext *context;
    QwiProject *project = NULL;
    QwiSnapshot *snapshot;
    QwiBuffer *out = (QwiBuffer *)(uintptr_t)1u;
    uint8_t rgba[16 * 16 * 4];
    size_t i;

    options.max_encoded_bytes = 200u; /* solid-red 16x16 JPEG is ~620 bytes */
    context = create_context(&options);
    if (context == NULL) {
        return;
    }
    for (i = 0u; i < 16u * 16u; i++) {
        rgba[i * 4u + 0u] = 255u;
        rgba[i * 4u + 1u] = 0u;
        rgba[i * 4u + 2u] = 0u;
        rgba[i * 4u + 3u] = 255u;
    }
    CHECK_OK(qwi_from_rgba(context, 16u, 16u, rgba, sizeof(rgba), &project));
    if (project != NULL) {
        snapshot = take_snapshot(project);
        CHECK_ERROR(qwi_encode(snapshot, QWI_OUTPUT_JPEG, &out), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "limit.encoded_bytes");
        CHECK(out == NULL);
        qwi_snapshot_release(snapshot);
        qwi_project_release(project);
    }
    qwi_context_release(context);
}

static void test_encode_diagnostics(void)
{
    QwiEncodeDiagnostics info;
    const uint32_t both = QWI_ENCODE_INFO_METADATA_FREE | QWI_ENCODE_INFO_ORIENTATION_IGNORED;

    memset(&info, 0xAA, sizeof(info));
    CHECK_OK(qwi_encode_diagnostics(QWI_OUTPUT_PNG, &info));
    CHECK(info.struct_size == (uint32_t)sizeof(info));
    CHECK(info.format == (uint32_t)QWI_OUTPUT_PNG);
    CHECK(info.flags == both);
    CHECK(info.reserved == 0u);

    memset(&info, 0xAA, sizeof(info));
    CHECK_OK(qwi_encode_diagnostics(QWI_OUTPUT_JPEG, &info));
    CHECK(info.struct_size == (uint32_t)sizeof(info));
    CHECK(info.format == (uint32_t)QWI_OUTPUT_JPEG);
    CHECK(info.flags == (both | QWI_ENCODE_INFO_LOSSY | QWI_ENCODE_INFO_REQUIRES_OPAQUE));
    CHECK(info.reserved == 0u);

    memset(&info, 0xAA, sizeof(info));
    CHECK_ERROR(qwi_encode_diagnostics((QwiOutputFormat)0, &info), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    CHECK(info.struct_size == 0u && info.format == 0u && info.flags == 0u);
    memset(&info, 0xAA, sizeof(info));
    CHECK_ERROR(qwi_encode_diagnostics((QwiOutputFormat)3, &info), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    CHECK(info.flags == 0u);
    CHECK_ERROR(qwi_encode_diagnostics(QWI_OUTPUT_PNG, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
}

static void test_snapshot_diagnostics_variants(void)
{
    QwiContext *context = create_context(NULL);
    QwiSnapshotDiagnostics info;

    if (context == NULL) {
        return;
    }

    /* fromRgba: opaque vs transparent pixels. */
    {
        uint8_t opaque[4] = { 1, 2, 3, 255 };
        uint8_t clear[4] = { 1, 2, 3, 0 };
        QwiProject *p = NULL;
        CHECK_OK(qwi_from_rgba(context, 1u, 1u, opaque, sizeof(opaque), &p));
        if (p != NULL) {
            QwiSnapshot *s = take_snapshot(p);
            QwiSnapshotDiagnostics d = diagnostics_of(s);
            CHECK(d.source_format == (uint32_t)QWI_SOURCE_RGBA8);
            CHECK(d.flags == QWI_SNAPSHOT_INFO_OPAQUE);
            CHECK(d.exif_orientation == 0u);
            qwi_snapshot_release(s);
            qwi_project_release(p);
        }
        p = NULL;
        CHECK_OK(qwi_from_rgba(context, 1u, 1u, clear, sizeof(clear), &p));
        if (p != NULL) {
            QwiSnapshot *s = take_snapshot(p);
            QwiSnapshotDiagnostics d = diagnostics_of(s);
            CHECK(d.source_format == (uint32_t)QWI_SOURCE_RGBA8);
            CHECK(d.flags == 0u);
            qwi_snapshot_release(s);
            qwi_project_release(p);
        }
    }

    /* PNG opaque vs transparent. */
    {
        size_t size = 0u;
        uint8_t *data = read_fixture("rgb-2x1.png", &size);
        QwiProject *p = NULL;
        CHECK_OK(qwi_open_bytes(context, data, size, &p));
        free(data);
        if (p != NULL) {
            QwiSnapshot *s = take_snapshot(p);
            QwiSnapshotDiagnostics d = diagnostics_of(s);
            CHECK(d.source_format == (uint32_t)QWI_SOURCE_PNG);
            CHECK(d.flags == QWI_SNAPSHOT_INFO_OPAQUE);
            qwi_snapshot_release(s);
            qwi_project_release(p);
        }
        data = read_fixture("transparent-2x2.png", &size);
        p = NULL;
        CHECK_OK(qwi_open_bytes(context, data, size, &p));
        free(data);
        if (p != NULL) {
            QwiSnapshot *s = take_snapshot(p);
            QwiSnapshotDiagnostics d = diagnostics_of(s);
            CHECK(d.source_format == (uint32_t)QWI_SOURCE_PNG);
            CHECK((d.flags & QWI_SNAPSHOT_INFO_OPAQUE) == 0u);
            CHECK((d.flags & ~(uint32_t)QWI_SNAPSHOT_INFO_OPAQUE) == 0u);
            qwi_snapshot_release(s);
            qwi_project_release(p);
        }
    }

    /* IR text / binary provenance. */
    {
        const char *names[2] = { "host-32x16.qwir", "host-32x16.qwb" };
        const QwiIrEncoding encodings[2] = { QWI_IR_TEXT, QWI_IR_BINARY };
        const uint32_t sources[2] = { (uint32_t)QWI_SOURCE_IR_TEXT,
                                      (uint32_t)QWI_SOURCE_IR_BINARY };
        int k;
        for (k = 0; k < 2; k++) {
            size_t size = 0u;
            uint8_t *data = read_fixture(names[k], &size);
            QwiProject *p = NULL;
            CHECK_OK(qwi_open_ir(context, data, size, encodings[k], &p));
            free(data);
            if (p != NULL) {
                QwiSnapshot *s = take_snapshot(p);
                QwiSnapshotDiagnostics d = diagnostics_of(s);
                CHECK(d.source_format == sources[k]);
                CHECK(d.flags == QWI_SNAPSHOT_INFO_OPAQUE);
                CHECK(d.exif_orientation == 0u);
                qwi_snapshot_release(s);
                qwi_project_release(p);
            }
        }
    }

    /* Argument/handle rules. */
    memset(&info, 0xAA, sizeof(info));
    CHECK_ERROR(qwi_snapshot_diagnostics(NULL, &info), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK(info.flags == 0u && info.struct_size == 0u);
    {
        uint8_t opaque[4] = { 1, 2, 3, 255 };
        QwiProject *p = NULL;
        QwiSnapshot *s = NULL;
        CHECK_OK(qwi_from_rgba(context, 1u, 1u, opaque, sizeof(opaque), &p));
        if (p != NULL) {
            CHECK_OK(qwi_snapshot(p, &s));
            CHECK_ERROR(qwi_snapshot_diagnostics(s, NULL), QWI_E_INVALID_ARGUMENT,
                        QWI_ERROR_INVALID_ARGUMENT, "argument.null");
            qwi_snapshot_release(s);
            memset(&info, 0xAA, sizeof(info));
            CHECK_ERROR(qwi_snapshot_diagnostics(s, &info), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                        "closed.handle");
            CHECK(info.flags == 0u && info.struct_size == 0u);
            qwi_project_release(p);
        }
    }
    qwi_context_release(context);
}

int main(void)
{
    test_open_jpeg_rgb();
    test_open_jpeg_gray();
    test_orientation_and_metadata_diagnostics();
    test_malformed_and_unsupported_jpeg();
    test_open_jpeg_limits();
    test_encode_jpeg_opaque_roundtrip();
    test_encode_jpeg_rejects_non_opaque();
    test_encode_jpeg_limits();
    test_encode_diagnostics();
    test_snapshot_diagnostics_variants();
    TEST_MAIN_REPORT("qwi_jpeg_test");
}
