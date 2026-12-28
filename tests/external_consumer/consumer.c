/*
 * External C11 consumer of the installed Quirewise Image SDK.
 *
 * This file is deliberately outside the SDK build tree: it includes ONLY
 * <quirewise/image_sdk/qwi.h>, is compiled as plain C11, and links the
 * exported Quirewise::ImageSdk CMake target resolved by find_package().
 * It runs the same shared-image loop as the in-tree tests.
 */
#include <quirewise/image_sdk/qwi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "browse_checks.h"

static int failures = 0;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "external_c FAIL %s:%d: %s\n", __FILE__, __LINE__,  \
                    #condition);                                                \
            failures++;                                                         \
        }                                                                       \
    } while (0)

#define TRY(expression)                                                         \
    do {                                                                        \
        QwiStatus status_ = (expression);                                       \
        if (status_ != QWI_OK) {                                                \
            QwiErrorInfo error_;                                                \
            (void)qwi_error_get(&error_);                                       \
            fprintf(stderr, "external_c: %s failed: %s [%s] %s (%s): %s\n",     \
                    #expression, qwi_status_name(status_),                      \
                    qwi_error_category_name(error_.category), error_.operation, \
                    error_.detail, error_.message);                             \
            failures++;                                                         \
            return 1;                                                           \
        }                                                                       \
    } while (0)

static int expect_rgba(const QwiSnapshot *snapshot, const uint8_t *expected, size_t expected_size)
{
    QwiBuffer *buffer = NULL;
    QwiBufferInfo info;
    size_t size = 0u;
    const uint8_t *data;
    int result = 1;

    if (qwi_render(snapshot, &buffer) != QWI_OK) {
        return 0;
    }
    if (qwi_buffer_info(buffer, &info) != QWI_OK ||
        info.format != (uint32_t)QWI_BUFFER_RGBA8 || info.size != (uint64_t)expected_size) {
        result = 0;
    } else {
        data = qwi_buffer_data(buffer, &size);
        result = data != NULL && size == expected_size && memcmp(data, expected, expected_size) == 0;
    }
    qwi_buffer_release(buffer);
    return result;
}

int main(int argc, char **argv)
{
    QwiAbiCheck check = QWI_ABI_CHECK_INIT;
    QwiAbiInfo abi;
    QwiContext *context = NULL;
    QwiProject *project = NULL;
    QwiSnapshot *shared = NULL;
    QwiSnapshot *edited = NULL;
    QwiSnapshot *undone = NULL;
    QwiProject *reopened = NULL;
    QwiSnapshot *reopened_snapshot = NULL;
    QwiBuffer *buffer = NULL;
    QwiInstanceInfo instances[2];
    size_t count = 0u;
    uint8_t red[4] = { 255u, 0u, 0u, 255u };
    static const uint8_t original[8] = { 255, 0, 0, 255, 255, 0, 0, 255 };
    static const uint8_t grayscale[8] = { 77, 77, 77, 255, 255, 0, 0, 255 };

    TRY(qwi_abi_check(&check, &abi));
    CHECK(abi.abi_version == 1u);
    CHECK(strcmp(abi.library_id, "quirewise_image_sdk") == 0);
    CHECK(qwi_abi_version() == 1u);

    TRY(qwi_context_create(NULL, &context));
    TRY(qwi_from_rgba(context, 1u, 1u, red, sizeof(red), &project));
    TRY(qwi_duplicate(project, "first", 1, 0, NULL));
    TRY(qwi_snapshot(project, &shared));
    CHECK(expect_rgba(shared, original, sizeof(original)));
    TRY(qwi_list_instances(shared, instances, 2u, &count));
    CHECK(count == 2u);
    CHECK(strcmp(instances[0].id, "first") == 0);
    CHECK(strcmp(instances[1].id, "second") == 0);
    CHECK(strcmp(instances[0].resource, instances[1].resource) == 0);

    TRY(qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE));
    TRY(qwi_snapshot(project, &edited));
    CHECK(expect_rgba(edited, grayscale, sizeof(grayscale)));
    CHECK(expect_rgba(shared, original, sizeof(original)));
    TRY(qwi_list_instances(edited, instances, 2u, &count));
    CHECK(count == 2u && strcmp(instances[0].resource, instances[1].resource) != 0);
    CHECK(strcmp(instances[1].resource, "source") == 0);

    /* IR binary self-contained save -> reopen keeps distinct bindings. */
    TRY(qwi_save_ir(edited, QWI_IR_BINARY, &buffer));
    {
        size_t ir_size = 0u;
        const uint8_t *ir = qwi_buffer_data(buffer, &ir_size);
        CHECK(ir != NULL && ir_size > 0u);
        TRY(qwi_open_ir(context, ir, ir_size, QWI_IR_BINARY, &reopened));
        qwi_buffer_release(buffer);
        buffer = NULL;
    }
    TRY(qwi_snapshot(reopened, &reopened_snapshot));
    CHECK(expect_rgba(reopened_snapshot, grayscale, sizeof(grayscale)));
    TRY(qwi_list_instances(reopened_snapshot, instances, 2u, &count));
    CHECK(count == 2u && strcmp(instances[0].resource, instances[1].resource) != 0);
    CHECK(strcmp(instances[1].resource, "source") == 0);

    /* PNG encode -> openBytes flattens but preserves straight RGBA pixels. */
    TRY(qwi_encode(edited, QWI_OUTPUT_PNG, &buffer));
    {
        size_t png_size = 0u;
        const uint8_t *png = qwi_buffer_data(buffer, &png_size);
        QwiProject *flat = NULL;
        QwiSnapshot *flat_snapshot = NULL;
        CHECK(png != NULL && png_size > 33u);
        if (png != NULL && png_size > 33u) {
            TRY(qwi_open_bytes(context, png, png_size, &flat));
            TRY(qwi_snapshot(flat, &flat_snapshot));
            CHECK(expect_rgba(flat_snapshot, grayscale, sizeof(grayscale)));
            qwi_snapshot_release(flat_snapshot);
            qwi_project_release(flat);
        }
        qwi_buffer_release(buffer);
        buffer = NULL;
    }

    /* undo restores sharing; old snapshots stay readable. */
    TRY(qwi_undo(project));
    TRY(qwi_snapshot(project, &undone));
    CHECK(expect_rgba(undone, original, sizeof(original)));
    CHECK(expect_rgba(edited, grayscale, sizeof(grayscale)));

    /* M3: diagnostics, canvas transforms and explicit opaque-only JPEG export. */
    {
        QwiSnapshotDiagnostics info;
        QwiEncodeDiagnostics encode_info;
        QwiSnapshot *transformed = NULL;
        QwiSnapshot *jpeg_snapshot = NULL;
        QwiProject *jpeg_project = NULL;
        QwiBuffer *jpeg = NULL;
        size_t jpeg_size = 0u;
        const uint8_t *jpeg_bytes;

        CHECK(qwi_snapshot_diagnostics(shared, &info) == QWI_OK);
        CHECK(info.struct_size == (uint32_t)sizeof(info));
        CHECK(info.source_format == (uint32_t)QWI_SOURCE_RGBA8);
        CHECK(info.flags == QWI_SNAPSHOT_INFO_OPAQUE);
        CHECK(qwi_encode_diagnostics(QWI_OUTPUT_JPEG, &encode_info) == QWI_OK);
        CHECK(encode_info.format == (uint32_t)QWI_OUTPUT_JPEG);
        CHECK((encode_info.flags & QWI_ENCODE_INFO_LOSSY) != 0u);
        CHECK((encode_info.flags & QWI_ENCODE_INFO_REQUIRES_OPAQUE) != 0u);

        /* The undone project is 2x1 opaque red: rotate 90 CW -> 1x2, scale 2x -> 2x4. */
        TRY(qwi_rotate(project, 1u));
        TRY(qwi_scale(project, 2u, 1u));
        TRY(qwi_snapshot(project, &transformed));
        {
            static const uint8_t red_2x4[2 * 4 * 4] = {
                255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
                255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
            };
            CHECK(expect_rgba(transformed, red_2x4, sizeof(red_2x4)));
        }
        TRY(qwi_encode(transformed, QWI_OUTPUT_JPEG, &jpeg));
        jpeg_bytes = qwi_buffer_data(jpeg, &jpeg_size);
        CHECK(jpeg_bytes != NULL && jpeg_size > 100u);
        if (jpeg_bytes != NULL) {
            TRY(qwi_open_bytes(context, jpeg_bytes, jpeg_size, &jpeg_project));
            TRY(qwi_snapshot(jpeg_project, &jpeg_snapshot));
            CHECK(qwi_snapshot_diagnostics(jpeg_snapshot, &info) == QWI_OK);
            CHECK(info.source_format == (uint32_t)QWI_SOURCE_JPEG);
            CHECK((info.flags & QWI_SNAPSHOT_INFO_LOSSY_SOURCE) != 0u);
            CHECK((info.flags & QWI_SNAPSHOT_INFO_OPAQUE) != 0u);
            {
                QwiBuffer *rb = NULL;
                QwiBufferInfo ri;
                size_t rs = 0u;
                const uint8_t *rpix;
                size_t p;
                int ok = 1;
                TRY(qwi_render(jpeg_snapshot, &rb));
                rpix = qwi_buffer_data(rb, &rs);
                CHECK(qwi_buffer_info(rb, &ri) == QWI_OK);
                CHECK(ri.format == (uint32_t)QWI_BUFFER_RGBA8 && ri.width == 2u &&
                      ri.height == 4u);
                for (p = 0u; rpix != NULL && p < 8u; p++) {
                    if (rpix[p * 4u + 3u] != 255u || rpix[p * 4u] < 235u ||
                        rpix[p * 4u + 1u] > 15u || rpix[p * 4u + 2u] > 15u) {
                        ok = 0;
                    }
                }
                CHECK(ok);
                qwi_buffer_release(rb);
            }
            qwi_snapshot_release(jpeg_snapshot);
            qwi_project_release(jpeg_project);
        }
        qwi_buffer_release(jpeg);
        qwi_snapshot_release(transformed);
        TRY(qwi_undo(project)); /* scale */
        TRY(qwi_undo(project)); /* rotate */

        /* A non-opaque canvas must be refused for JPEG: fidelity error, no output. */
        {
            uint8_t clear[4] = { 255u, 0u, 0u, 0u };
            QwiProject *transparent = NULL;
            QwiSnapshot *ts = NULL;
            QwiBuffer *bad = (QwiBuffer *)(uintptr_t)1u;
            QwiErrorInfo error;
            TRY(qwi_from_rgba(context, 1u, 1u, clear, sizeof(clear), &transparent));
            TRY(qwi_snapshot(transparent, &ts));
            CHECK(qwi_encode(ts, QWI_OUTPUT_JPEG, &bad) == QWI_E_FIDELITY);
            CHECK(bad == NULL);
            CHECK(qwi_error_get(&error) == QWI_E_FIDELITY);
            CHECK(error.category == QWI_ERROR_FIDELITY_LOSS);
            CHECK(strcmp(error.detail, "encode.jpeg.alpha_not_opaque") == 0);
            qwi_snapshot_release(ts);
            qwi_project_release(transparent);
        }
    }
    qwi_snapshot_release(undone);
    qwi_snapshot_release(edited);
    qwi_snapshot_release(shared);
    qwi_snapshot_release(reopened_snapshot);
    qwi_project_release(reopened);
    qwi_project_release(project);
    qwi_context_release(context);

    if (argc > 1) {
        failures += qwi_consumer_browse_checks(argv[1]);
        failures += qwi_consumer_view_checks(argv[1]);
        failures += qwi_consumer_timeline_checks(argv[1]);
    } else {
        printf("external C consumer: browse corpus checks skipped (pass the corpus directory as argv[1])\n");
    }

    if (failures != 0) {
        fprintf(stderr, "external C consumer: %d failure(s)\n", failures);
        return 1;
    }
    printf("external C consumer: OK (ABI %u, identity %s, version %s)\n", abi.abi_version,
           abi.library_id, abi.version_string);
    return 0;
}
