/*
 * Quirewise Image SDK - snapshot, duplicate, grayscale, undo and sharing
 * tests.  The first test mirrors the public Dart contract's verifySharedImage flow using
 * only the native C API; the remaining tests cover canvas growth, the exact
 * integer luma rule with alpha preservation, undo depth and error behaviour.
 */
#include "test_util.h"

static const uint8_t RED[4] = { 255u, 0u, 0u, 255u };
static const uint8_t GRAY[4] = { 77u, 77u, 77u, 255u };
static const uint8_t ORIGINAL_2X1[8] = { 255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u };
static const uint8_t EDITED_2X1[8] = { 77u, 77u, 77u, 255u, 255u, 0u, 0u, 255u };

static void expect_rgba(const uint8_t *actual, const uint8_t *expected, size_t size,
                        const char *label)
{
    int equal = 1;
    size_t index;

    for (index = 0u; index < size; index++) {
        if (actual[index] != expected[index]) {
            equal = 0;
            break;
        }
    }
    if (!equal) {
        fprintf(stderr, "FAIL pixel comparison (%s): first difference at byte %zu\n", label,
                index);
        qwi_test_failures++;
    }
    qwi_test_checks++;
}

static QwiProject *make_rgba_project(QwiContext *context, uint32_t width, uint32_t height,
                                     const uint8_t *rgba, size_t size)
{
    QwiProject *project = NULL;
    QwiStatus status = qwi_from_rgba(context, width, height, rgba, size, &project);

    if (status != QWI_OK) {
        fprintf(stderr, "setup: qwi_from_rgba failed: %s (%s)\n", qwi_status_name(status),
                qwi_error_message());
        qwi_test_failures++;
        return NULL;
    }
    return project;
}

static void test_contract_shared_image_flow(void)
{
    QwiContext *context = NULL;
    QwiProject *project = NULL;
    QwiSnapshot *before = NULL;
    QwiSnapshot *old = NULL;
    QwiSnapshot *next = NULL;
    QwiSnapshot *undone = NULL;
    QwiSnapshot *restored = NULL;
    QwiInstanceInfo info;
    QwiInstanceInfo *instances = NULL;
    size_t count = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    size_t size = 0u;
    uint8_t *pixels = NULL;
    size_t index;

    CHECK_OK(qwi_context_create(NULL, &context));
    project = make_rgba_project(context, 1u, 1u, RED, 4u);
    CHECK(project != NULL);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }

    /* Initial snapshot: one instance "first" at (0,0), order 0, resource "source". */
    CHECK_OK(qwi_snapshot(project, &before));
    instances = qwi_test_instances(before, &count);
    CHECK(instances != NULL && count == 1u);
    CHECK(strcmp(instances[0].id, "first") == 0);
    CHECK(strcmp(instances[0].resource, "source") == 0);
    CHECK(instances[0].x == 0 && instances[0].y == 0 && instances[0].order == 0);
    CHECK(instances[0].struct_size == (uint32_t)sizeof(QwiInstanceInfo));
    free(instances);
    instances = NULL;

    /* duplicate("first", x: 1, y: 0) => "second", same resource. */
    memset(&info, 0xAA, sizeof(info));
    CHECK_OK(qwi_duplicate(project, "first", 1, 0, &info));
    CHECK(strcmp(info.id, "second") == 0);
    CHECK(strcmp(info.resource, "source") == 0);
    CHECK(info.x == 1 && info.y == 0 && info.order == 1);
    CHECK(info.struct_size == (uint32_t)sizeof(QwiInstanceInfo));
    CHECK(info.reserved == 0u);

    CHECK_OK(qwi_snapshot(project, &old));
    instances = qwi_test_instances(old, &count);
    CHECK(instances != NULL && count == 2u);
    if (instances != NULL && count == 2u) {
        CHECK(strcmp(instances[0].id, "first") == 0);
        CHECK(strcmp(instances[1].id, "second") == 0);
        CHECK(strcmp(instances[0].id, instances[1].id) != 0);
        CHECK(strcmp(instances[0].resource, instances[1].resource) == 0);
        CHECK(strcmp(instances[0].resource, "source") == 0);
        CHECK(instances[0].order == 0 && instances[1].order == 1);
        CHECK(instances[0].x == 0 && instances[1].x == 1);
        CHECK(instances[0].y == 0 && instances[1].y == 0);
    }
    free(instances);
    instances = NULL;

    pixels = qwi_test_render_copy(old, &width, &height, &size);
    CHECK(pixels != NULL && width == 2u && height == 1u && size == 8u);
    if (pixels != NULL && size == 8u) {
        expect_rgba(pixels, ORIGINAL_2X1, 8u, "old snapshot before edit");
    }
    free(pixels);

    /* Apply grayscale to "first" only. */
    CHECK_OK(qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE));
    CHECK_OK(qwi_snapshot(project, &next));
    instances = qwi_test_instances(next, &count);
    CHECK(instances != NULL && count == 2u);
    if (instances != NULL && count == 2u) {
        CHECK(strcmp(instances[0].id, "first") == 0);
        CHECK(strcmp(instances[1].id, "second") == 0);
        CHECK(strcmp(instances[0].resource, "first-gray") == 0);
        CHECK(strcmp(instances[1].resource, "source") == 0);
        /* Only the selected binding changed: second still points at source. */
        CHECK(strcmp(instances[0].resource, instances[1].resource) != 0);
    }
    free(instances);
    instances = NULL;

    /* The old snapshot is immutable and still shows two red pixels. */
    pixels = qwi_test_render_copy(old, &width, &height, &size);
    CHECK(pixels != NULL && width == 2u && height == 1u && size == 8u);
    if (pixels != NULL && size == 8u) {
        expect_rgba(pixels, ORIGINAL_2X1, 8u, "old snapshot after edit");
    }
    free(pixels);

    pixels = qwi_test_render_copy(next, &width, &height, &size);
    CHECK(pixels != NULL && width == 2u && height == 1u && size == 8u);
    if (pixels != NULL && size == 8u) {
        expect_rgba(pixels, EDITED_2X1, 8u, "edited snapshot");
    }
    free(pixels);

    /* Save the edited snapshot as IR (both encodings) and reopen: two
     * distinct bindings must survive, with the same pixels and ids. */
    {
        static const QwiIrEncoding encodings[2] = { QWI_IR_TEXT, QWI_IR_BINARY };
        for (index = 0u; index < 2u; index++) {
            QwiBuffer *saved = NULL;
            QwiBufferInfo buffer_info;
            size_t ir_size = 0u;
            const uint8_t *ir_data;
            QwiProject *reopened = NULL;
            QwiSnapshot *reopened_snapshot = NULL;

            CHECK_OK(qwi_save_ir(next, encodings[index], &saved));
            CHECK(saved != NULL);
            ir_data = qwi_buffer_data(saved, &ir_size);
            CHECK(ir_data != NULL && ir_size > 0u);
            CHECK_OK(qwi_buffer_info(saved, &buffer_info));
            CHECK(buffer_info.format ==
                  (uint32_t)(encodings[index] == QWI_IR_TEXT ? QWI_BUFFER_IR_TEXT
                                                             : QWI_BUFFER_IR_BINARY));
            CHECK(buffer_info.width == 2u && buffer_info.height == 1u);
            CHECK(buffer_info.size == (uint64_t)ir_size);
            /* Open from a private copy of the bytes: the saved buffer can be
             * released without affecting the reopened project. */
            {
                uint8_t *copy = (uint8_t *)malloc(ir_size);
                CHECK(copy != NULL);
                if (copy != NULL) {
                    memcpy(copy, ir_data, ir_size);
                    qwi_buffer_release(saved);
                    saved = NULL;
                    CHECK_OK(qwi_open_ir(context, copy, ir_size, encodings[index], &reopened));
                    free(copy);
                }
            }
            CHECK(reopened != NULL);
            if (reopened != NULL) {
                CHECK_OK(qwi_snapshot(reopened, &reopened_snapshot));
                instances = qwi_test_instances(reopened_snapshot, &count);
                CHECK(instances != NULL && count == 2u);
                if (instances != NULL && count == 2u) {
                    CHECK(strcmp(instances[0].id, "first") == 0);
                    CHECK(strcmp(instances[1].id, "second") == 0);
                    CHECK(strcmp(instances[0].resource, "first-gray") == 0);
                    CHECK(strcmp(instances[1].resource, "source") == 0);
                    CHECK(strcmp(instances[0].resource, instances[1].resource) != 0);
                }
                free(instances);
                instances = NULL;
                pixels = qwi_test_render_copy(reopened_snapshot, &width, &height, &size);
                CHECK(pixels != NULL && width == 2u && height == 1u && size == 8u);
                if (pixels != NULL && size == 8u) {
                    expect_rgba(pixels, EDITED_2X1, 8u,
                                encodings[index] == QWI_IR_TEXT ? "reopened IR text"
                                                                : "reopened IR binary");
                }
                free(pixels);
                qwi_snapshot_release(reopened_snapshot);
                reopened_snapshot = NULL;
                qwi_project_release(reopened);
                reopened = NULL;
            }
            if (saved != NULL) {
                qwi_buffer_release(saved);
            }
        }
    }

    /* PNG encode -> openBytes: flattened (one instance), same pixels. */
    {
        QwiBuffer *png = NULL;
        QwiBufferInfo png_info;
        uint8_t *png_copy;
        size_t png_size = 0u;
        QwiProject *flat = NULL;
        QwiSnapshot *flat_snapshot = NULL;

        CHECK_OK(qwi_encode(next, QWI_OUTPUT_PNG, &png));
        CHECK(png != NULL);
        CHECK_OK(qwi_buffer_info(png, &png_info));
        CHECK(png_info.format == (uint32_t)QWI_BUFFER_PNG);
        CHECK(png_info.width == 2u && png_info.height == 1u);
        png_copy = qwi_test_buffer_copy(png, &png_size);
        CHECK(png_copy != NULL && png_size >= 8u);
        qwi_buffer_release(png);
        if (png_copy != NULL) {
            CHECK_OK(qwi_open_bytes(context, png_copy, png_size, &flat));
            free(png_copy);
        }
        CHECK(flat != NULL);
        if (flat != NULL) {
            CHECK_OK(qwi_snapshot(flat, &flat_snapshot));
            instances = qwi_test_instances(flat_snapshot, &count);
            CHECK(instances != NULL && count == 1u);
            if (instances != NULL && count == 1u) {
                CHECK(strcmp(instances[0].id, "first") == 0);
                CHECK(strcmp(instances[0].resource, "source") == 0);
            }
            free(instances);
            instances = NULL;
            pixels = qwi_test_render_copy(flat_snapshot, &width, &height, &size);
            CHECK(pixels != NULL && width == 2u && height == 1u && size == 8u);
            if (pixels != NULL && size == 8u) {
                expect_rgba(pixels, EDITED_2X1, 8u, "PNG flatten round trip");
            }
            free(pixels);
            qwi_snapshot_release(flat_snapshot);
            qwi_project_release(flat);
        }
    }

    /* undo restores the shared resource; the edited snapshot is unchanged. */
    CHECK_OK(qwi_undo(project));
    CHECK_OK(qwi_snapshot(project, &undone));
    instances = qwi_test_instances(undone, &count);
    CHECK(instances != NULL && count == 2u);
    if (instances != NULL && count == 2u) {
        CHECK(strcmp(instances[0].id, "first") == 0);
        CHECK(strcmp(instances[1].id, "second") == 0);
        CHECK(strcmp(instances[0].resource, instances[1].resource) == 0);
        CHECK(strcmp(instances[0].resource, "source") == 0);
    }
    free(instances);
    instances = NULL;

    pixels = qwi_test_render_copy(undone, &width, &height, &size);
    CHECK(pixels != NULL && width == 2u && height == 1u && size == 8u);
    if (pixels != NULL && size == 8u) {
        expect_rgba(pixels, ORIGINAL_2X1, 8u, "undone snapshot");
    }
    free(pixels);

    /* `next` still shows the edited state after undo. */
    pixels = qwi_test_render_copy(next, &width, &height, &size);
    CHECK(pixels != NULL && size == 8u);
    if (pixels != NULL && size == 8u) {
        expect_rgba(pixels, EDITED_2X1, 8u, "edited snapshot after undo");
    }
    free(pixels);

    /* A second undo returns to the single-instance initial state; a third
     * fails with the stable empty-history diagnostic. */
    CHECK_OK(qwi_undo(project));
    CHECK_OK(qwi_snapshot(project, &restored));
    instances = qwi_test_instances(restored, &count);
    CHECK(instances != NULL && count == 1u);
    if (instances != NULL && count == 1u) {
        CHECK(strcmp(instances[0].id, "first") == 0);
        CHECK(strcmp(instances[0].resource, "source") == 0);
    }
    free(instances);
    instances = NULL;
    pixels = qwi_test_render_copy(restored, &width, &height, &size);
    CHECK(pixels != NULL && width == 1u && height == 1u && size == 4u);
    if (pixels != NULL && size == 4u) {
        expect_rgba(pixels, RED, 4u, "initial state restored by undo");
    }
    free(pixels);
    CHECK_ERROR(qwi_undo(project), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");

    qwi_snapshot_release(restored);
    qwi_snapshot_release(undone);
    qwi_snapshot_release(next);
    qwi_snapshot_release(old);
    qwi_snapshot_release(before);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void test_duplicate_extends_canvas_and_history(void)
{
    QwiContext *context = NULL;
    QwiProject *project;
    QwiSnapshot *snap = NULL;
    QwiInstanceInfo info;
    QwiInstanceInfo *instances = NULL;
    size_t count = 0u;
    uint8_t *pixels;
    uint32_t width = 0u;
    uint32_t height = 0u;
    size_t size = 0u;
    const uint8_t pixel[4] = { 1u, 2u, 3u, 4u };
    static const uint8_t expected_4x3[48] = {
        1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4,
    };

    CHECK_OK(qwi_context_create(NULL, &context));
    project = make_rgba_project(context, 1u, 1u, pixel, sizeof(pixel));
    CHECK(project != NULL);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }

    /* Single transparent-ish pixel duplicate far to the lower right extends
     * the canvas from 1x1 to 4x3; uncovered pixels are (0,0,0,0). */
    CHECK_OK(qwi_duplicate(project, "first", 3, 2, &info));
    CHECK(strcmp(info.id, "second") == 0);
    CHECK(info.x == 3 && info.y == 2 && info.order == 1);
    CHECK_OK(qwi_snapshot(project, &snap));
    pixels = qwi_test_render_copy(snap, &width, &height, &size);
    CHECK(pixels != NULL && width == 4u && height == 3u && size == 48u);
    if (pixels != NULL && size == 48u) {
        expect_rgba(pixels, expected_4x3, 48u, "duplicate extends canvas to 4x3");
    }
    free(pixels);
    qwi_snapshot_release(snap);
    snap = NULL;

    /* A second duplicate of "second" goes after it and keeps its own id. */
    CHECK_OK(qwi_duplicate(project, "second", 0, 0, &info));
    CHECK(strcmp(info.id, "second-copy") == 0);
    CHECK(strcmp(info.resource, "source") == 0);
    CHECK(info.order == 2 && info.x == 0 && info.y == 0);
    CHECK_OK(qwi_snapshot(project, &snap));
    instances = qwi_test_instances(snap, &count);
    CHECK(instances != NULL && count == 3u);
    if (instances != NULL && count == 3u) {
        CHECK(strcmp(instances[0].id, "first") == 0);
        CHECK(strcmp(instances[1].id, "second") == 0);
        CHECK(strcmp(instances[2].id, "second-copy") == 0);
        CHECK(instances[0].order == 0 && instances[1].order == 1 &&
              instances[2].order == 2);
        CHECK(strcmp(instances[0].resource, instances[1].resource) == 0);
        CHECK(strcmp(instances[1].resource, instances[2].resource) == 0);
    }
    free(instances);
    instances = NULL;

    /* Applying to "second" rebinds only that instance; siblings stay shared. */
    CHECK_OK(qwi_apply(project, "second", QWI_OPERATION_GRAYSCALE));
    instances = qwi_test_instances(snap, &count);
    CHECK(instances != NULL && count == 3u);
    free(instances);
    instances = NULL;
    {
        QwiSnapshot *after = NULL;
        QwiSnapshot *undone = NULL;
        QwiSnapshot *again = NULL;
        uint8_t *restored_pixels;

        CHECK_OK(qwi_snapshot(project, &after));
        instances = qwi_test_instances(after, &count);
        CHECK(instances != NULL && count == 3u);
        if (instances != NULL && count == 3u) {
            CHECK(strcmp(instances[0].resource, "source") == 0);
            CHECK(strcmp(instances[1].resource, "second-gray") == 0);
            CHECK(strcmp(instances[2].resource, "source") == 0);
            CHECK(strcmp(instances[0].resource, instances[2].resource) == 0);
        }
        free(instances);
        instances = NULL;

        CHECK_OK(qwi_undo(project));
        CHECK_OK(qwi_snapshot(project, &undone));
        instances = qwi_test_instances(undone, &count);
        CHECK(instances != NULL && count == 3u);
        if (instances != NULL && count == 3u) {
            CHECK(strcmp(instances[0].resource, "source") == 0);
            CHECK(strcmp(instances[0].resource, instances[1].resource) == 0);
            CHECK(strcmp(instances[1].resource, instances[2].resource) == 0);
        }
        free(instances);
        instances = NULL;

        /* The still-live 3-instance snapshot was never mutated by apply/undo. */
        instances = qwi_test_instances(snap, &count);
        CHECK(instances != NULL && count == 3u);
        if (instances != NULL && count == 3u) {
            CHECK(strcmp(instances[1].resource, "source") == 0);
        }
        free(instances);
        instances = NULL;

        /* Further undo: 3 instances -> 2 -> 1; old snapshots remain valid. */
        CHECK_OK(qwi_undo(project));
        CHECK_OK(qwi_snapshot(project, &again));
        instances = qwi_test_instances(again, &count);
        CHECK(instances != NULL && count == 2u);
        free(instances);
        instances = NULL;
        pixels = qwi_test_render_copy(again, &width, &height, &size);
        CHECK(pixels != NULL && width == 4u && height == 3u && size == 48u);
        if (pixels != NULL && size == 48u) {
            expect_rgba(pixels, expected_4x3, 48u, "undo back to two instances");
        }
        free(pixels);
        qwi_snapshot_release(again);

        CHECK_OK(qwi_undo(project));
        pixels = qwi_test_render_copy(snap, &width, &height, &size);
        CHECK(pixels != NULL && width == 4u && height == 3u && size == 48u);
        if (pixels != NULL && size == 48u) {
            expect_rgba(pixels, expected_4x3, 48u, "old snapshot still readable");
        }
        free(pixels);
        restored_pixels = qwi_test_render_copy(after, &width, &height, &size);
        CHECK(restored_pixels != NULL && width == 4u && height == 3u && size == 48u);
        free(restored_pixels);
        CHECK_ERROR(qwi_undo(project), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");

        qwi_snapshot_release(undone);
        qwi_snapshot_release(after);
    }

    qwi_snapshot_release(snap);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void test_grayscale_formula_and_alpha(void)
{
    QwiContext *context = NULL;
    QwiProject *project;
    QwiSnapshot *before = NULL;
    QwiSnapshot *after = NULL;
    QwiInstanceInfo *instances = NULL;
    size_t count = 0u;
    uint8_t *pixels;
    uint32_t width = 0u;
    uint32_t height = 0u;
    size_t size = 0u;
    /* red, green(alpha 128), blue(alpha 0), white, (10,20,30,alpha 77) */
    const uint8_t source[20] = {
        255, 0,   0,   255, 0,   255, 0,   128, 0,   0,
        255, 0,   255, 255, 255, 255, 10,  20,  30,  77,
    };
    uint8_t expected[40];
    size_t index;

    for (index = 0u; index < 5u; index++) {
        const uint8_t *s = source + index * 4u;
        unsigned int grey = (77u * s[0] + 150u * s[1] + 29u * s[2] + 128u) >> 8;
        uint8_t *e = expected + index * 4u;
        e[0] = (uint8_t)grey;
        e[1] = (uint8_t)grey;
        e[2] = (uint8_t)grey;
        e[3] = s[3];
    }
    /* Explicit reference vectors for the contract formula. */
    CHECK(expected[0] == 77u);
    CHECK(expected[4] == 149u);
    CHECK(expected[8] == 29u);
    CHECK(expected[12] == 255u);
    CHECK(expected[16] == 18u);
    CHECK(expected[3] == 255u && expected[7] == 128u && expected[11] == 0u &&
          expected[15] == 255u && expected[19] == 77u);

    CHECK_OK(qwi_context_create(NULL, &context));
    project = make_rgba_project(context, 5u, 1u, source, sizeof(source));
    CHECK(project != NULL);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_snapshot(project, &before));

    /* Duplicate to the right so we can check that only the selected instance
     * changes; then grayscale the first instance. */
    CHECK_OK(qwi_duplicate(project, "first", 5, 0, NULL));
    CHECK_OK(qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE));
    CHECK_OK(qwi_snapshot(project, &after));

    instances = qwi_test_instances(after, &count);
    CHECK(instances != NULL && count == 2u);
    if (instances != NULL && count == 2u) {
        CHECK(strcmp(instances[0].id, "first") == 0);
        CHECK(strcmp(instances[1].id, "second") == 0);
        CHECK(strcmp(instances[0].resource, "first-gray") == 0);
        CHECK(strcmp(instances[1].resource, "source") == 0);
    }
    free(instances);
    instances = NULL;

    pixels = qwi_test_render_copy(after, &width, &height, &size);
    CHECK(pixels != NULL && width == 10u && height == 1u && size == 40u);
    if (pixels != NULL && size == 40u) {
        /* Left half is grayscale (alpha preserved); right half is untouched
         * straight-alpha colour. */
        expect_rgba(pixels, expected, 20u, "grayscale left half");
        expect_rgba(pixels + 20, source, 20u, "unmodified right half");
    }
    free(pixels);

    /* The pre-edit snapshot keeps the original colour, including A=0 pixels. */
    pixels = qwi_test_render_copy(before, &width, &height, &size);
    CHECK(pixels != NULL && width == 5u && height == 1u && size == 20u);
    if (pixels != NULL && size == 20u) {
        expect_rgba(pixels, source, 20u, "pre-edit straight RGBA");
    }
    free(pixels);

    /* A second grayscale on the already-grey instance creates a distinct
     * resource object ("first-gray-2") and keeps alpha again. */
    CHECK_OK(qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE));
    instances = qwi_test_instances(after, &count);
    free(instances);
    instances = NULL;
    {
        QwiSnapshot *twice = NULL;
        QwiInstanceInfo *info;
        size_t n = 0u;
        CHECK_OK(qwi_snapshot(project, &twice));
        info = qwi_test_instances(twice, &n);
        if (info != NULL && n == 2u) {
            CHECK(strcmp(info[0].resource, "first-gray-2") == 0);
            CHECK(strcmp(info[1].resource, "source") == 0);
        }
        free(info);
        qwi_snapshot_release(twice);
    }

    qwi_snapshot_release(before);
    qwi_snapshot_release(after);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void test_edit_errors_and_limits(void)
{
    QwiContext *context = NULL;
    QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
    QwiProject *project = NULL;
    QwiSnapshot *snapshot = NULL;
    QwiInstanceInfo info;
    QwiInstanceInfo *instances = NULL;
    size_t count = 0u;
    uint8_t rgba[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    size_t index;

    /* max_instances=2, max_dimension=8, max_pixels=64, max_undo_depth=1. */
    options.max_instances = 2u;
    options.max_dimension = 8u;
    options.max_pixels = 64u;
    options.max_undo_depth = 1u;
    CHECK_OK(qwi_context_create(&options, &context));
    project = make_rgba_project(context, 2u, 2u, rgba, sizeof(rgba));
    CHECK(project != NULL);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_ERROR(qwi_undo(project), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");

    /* With one instance present, geometry checks run before the instance cap. */
    CHECK_ERROR(qwi_duplicate(project, "first", -1, 0, NULL), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "geometry.negative");
    CHECK_ERROR(qwi_duplicate(project, "first", 0, -5, NULL), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "geometry.negative");
    CHECK_ERROR(qwi_duplicate(project, "first", 7, 0, NULL), QWI_E_LIMIT,
                QWI_ERROR_TOO_LARGE, "limit.dimension");
    CHECK_ERROR(qwi_duplicate(project, "first", 0, 7, NULL), QWI_E_LIMIT,
                QWI_ERROR_TOO_LARGE, "limit.dimension");
    /* Now fill the two-instance budget; a third instance is refused. */
    CHECK_OK(qwi_duplicate(project, "first", 2, 0, NULL));
    CHECK_ERROR(qwi_duplicate(project, "first", 0, 2, NULL), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "limit.instance_count");
    CHECK_ERROR(qwi_duplicate(project, "no-such-instance", 0, 0, &info), QWI_E_NOT_FOUND,
                QWI_ERROR_NOT_FOUND, "instance.not_found");
    /* Output info is cleared on failure. */
    CHECK(info.struct_size == 0u && info.id[0] == '\0' && info.resource[0] == '\0');
    CHECK_ERROR(qwi_duplicate(project, NULL, 0, 0, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_apply(project, NULL, QWI_OPERATION_GRAYSCALE), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_apply(project, "first", (QwiOperation)42), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    CHECK_ERROR(qwi_apply(project, "missing", QWI_OPERATION_GRAYSCALE), QWI_E_NOT_FOUND,
                QWI_ERROR_NOT_FOUND, "instance.not_found");

    /* The failed edits above changed nothing: still two instances, 4x2 canvas. */
    CHECK_OK(qwi_snapshot(project, &snapshot));
    instances = qwi_test_instances(snapshot, &count);
    CHECK(instances != NULL && count == 2u);
    if (instances != NULL && count == 2u) {
        CHECK(instances[0].order == 0 && instances[1].order == 1);
        CHECK(instances[1].x == 2 && instances[1].y == 0);
        CHECK(strcmp(instances[0].resource, instances[1].resource) == 0);
    }
    free(instances);
    instances = NULL;
    qwi_snapshot_release(snapshot);
    snapshot = NULL;

    /* Undo depth 1: after two edits only the latest previous state is kept. */
    CHECK_OK(qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE));
    CHECK_OK(qwi_undo(project));
    CHECK_ERROR(qwi_undo(project), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");
    {
        QwiSnapshot *after_undo = NULL;
        QwiInstanceInfo *list;
        size_t n = 0u;
        CHECK_OK(qwi_snapshot(project, &after_undo));
        list = qwi_test_instances(after_undo, &n);
        CHECK(list != NULL && n == 2u);
        if (list != NULL && n == 2u) {
            /* undo depth 1 restored the state immediately before grayscale:
             * two instances still sharing "source". */
            CHECK(strcmp(list[0].resource, "source") == 0);
            CHECK(strcmp(list[1].resource, "source") == 0);
        }
        free(list);
        qwi_snapshot_release(after_undo);
    }

    qwi_project_release(project);
    qwi_context_release(context);

    /* max_pixels: a duplicate that would exceed the pixel budget fails. */
    {
        QwiContextOptions small = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *ctx2 = NULL;
        QwiProject *p2 = NULL;
        QwiSnapshot *s2 = NULL;
        size_t n = 0u;
        QwiInstanceInfo *list;

        small.max_pixels = 8u;
        small.max_dimension = 8u;
        CHECK_OK(qwi_context_create(&small, &ctx2));
        p2 = make_rgba_project(ctx2, 2u, 2u, rgba, 16u);
        CHECK(p2 != NULL);
        if (p2 != NULL) {
            CHECK_ERROR(qwi_duplicate(p2, "first", 2, 2, NULL), QWI_E_LIMIT,
                        QWI_ERROR_TOO_LARGE, "limit.pixels");
            CHECK_OK(qwi_duplicate(p2, "first", 0, 0, NULL));
            CHECK_OK(qwi_snapshot(p2, &s2));
            list = qwi_test_instances(s2, &n);
            CHECK(list != NULL && n == 2u);
            free(list);
            qwi_snapshot_release(s2);
            qwi_project_release(p2);
        }
        qwi_context_release(ctx2);
    }

    /* State unchanged after a rejected duplicate at the instance cap: still 2. */
    {
        QwiContextOptions cap = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *ctx3 = NULL;
        QwiProject *p3 = NULL;
        QwiSnapshot *s3 = NULL;

        cap.max_instances = 2u;
        CHECK_OK(qwi_context_create(&cap, &ctx3));
        p3 = make_rgba_project(ctx3, 1u, 1u, rgba, 4u);
        if (p3 != NULL) {
            CHECK_OK(qwi_duplicate(p3, "first", 1, 0, NULL));
            for (index = 0u; index < 3u; index++) {
                CHECK_ERROR(qwi_duplicate(p3, "first", 0, 0, NULL), QWI_E_LIMIT,
                            QWI_ERROR_TOO_LARGE, "limit.instance_count");
            }
            CHECK_OK(qwi_snapshot(p3, &s3));
            instances = qwi_test_instances(s3, &count);
            CHECK(instances != NULL && count == 2u);
            free(instances);
            qwi_snapshot_release(s3);
            qwi_project_release(p3);
        }
        qwi_context_release(ctx3);
    }
}

static void test_instance_list_capacity_semantics(void)
{
    QwiContext *context = NULL;
    QwiProject *project;
    QwiSnapshot *snapshot = NULL;
    QwiInstanceInfo buffer[2];
    size_t count = 123u;

    CHECK_OK(qwi_context_create(NULL, &context));
    project = make_rgba_project(context, 1u, 1u, RED, 4u);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_duplicate(project, "first", 1, 0, NULL));
    CHECK_OK(qwi_snapshot(project, &snapshot));

    /* Count query: NULL array, capacity 0. */
    CHECK_OK(qwi_list_instances(snapshot, NULL, 0u, &count));
    CHECK(count == 2u);

    /* Count output is required. */
    CHECK_ERROR(qwi_list_instances(snapshot, buffer, 2u, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");

    /* NULL array with nonzero capacity is rejected. */
    CHECK_ERROR(qwi_list_instances(snapshot, NULL, 2u, &count), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK(count == 0u);

    /* Undersized capacity: QWI_E_LIMIT, required count reported, nothing written. */
    memset(buffer, 0x5A, sizeof(buffer));
    CHECK_ERROR(qwi_list_instances(snapshot, buffer, 1u, &count), QWI_E_LIMIT,
                QWI_ERROR_TOO_LARGE, "argument.capacity");
    CHECK(count == 2u);
    CHECK(((const uint8_t *)buffer)[0] == 0x5Au);
    CHECK(((const uint8_t *)buffer)[sizeof(buffer) - 1u] == 0x5Au);

    /* Exact capacity fills both entries and sets struct_size/reserved. */
    CHECK_OK(qwi_list_instances(snapshot, buffer, 2u, &count));
    CHECK(count == 2u);
    CHECK(buffer[0].struct_size == (uint32_t)sizeof(QwiInstanceInfo));
    CHECK(buffer[1].struct_size == (uint32_t)sizeof(QwiInstanceInfo));
    CHECK(buffer[0].reserved == 0u && buffer[1].reserved == 0u);
    CHECK(strcmp(buffer[0].id, "first") == 0);
    CHECK(strcmp(buffer[1].id, "second") == 0);

    qwi_snapshot_release(snapshot);
    qwi_project_release(project);
    qwi_context_release(context);
}

int main(void)
{
    test_contract_shared_image_flow();
    test_duplicate_extends_canvas_and_history();
    test_grayscale_formula_and_alpha();
    test_edit_errors_and_limits();
    test_instance_list_capacity_semantics();
    TEST_MAIN_REPORT("qwi_edit_test");
}
