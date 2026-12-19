/*
 * Quirewise Image SDK - context option validation, handle lifetimes, closed
 * handle diagnostics, output clearing, error records and a create/release
 * stress loop (run under ASan/LSan by the verification script).
 */
#include "test_util.h"

static void test_context_options(void)
{
    QwiContext *context = (QwiContext *)(uintptr_t)0x1;
    QwiContextOptions options;
    static const unsigned char *const null_out = NULL;

    (void)null_out;
    /* Defaults: NULL options is accepted. */
    CHECK_OK(qwi_context_create(NULL, &context));
    CHECK(context != NULL);
    qwi_context_release(context);
    qwi_context_release(NULL); /* releasing NULL is a no-op */

    /* A NULL output slot is rejected. */
    CHECK_ERROR(qwi_context_create(NULL, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");

    /* Output is cleared on failure (pre-filled sentinel becomes NULL). */
    context = (QwiContext *)(uintptr_t)0x1;
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.struct_size = (uint32_t)sizeof(QwiContextOptions) - 4u;
    CHECK_ERROR(qwi_context_create(&options, &context), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "options.struct_size");
    CHECK(context == NULL);

    context = (QwiContext *)(uintptr_t)0x1;
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.struct_size = (uint32_t)sizeof(QwiContextOptions) + 8u;
    CHECK_ERROR(qwi_context_create(&options, &context), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "options.struct_size");
    CHECK(context == NULL);

    context = (QwiContext *)(uintptr_t)0x1;
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.abi_version = (uint32_t)QWI_ABI_VERSION + 1u;
    CHECK_ERROR(qwi_context_create(&options, &context), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "options.abi_version");
    CHECK(context == NULL);

    context = (QwiContext *)(uintptr_t)0x1;
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.reserved = 1u;
    CHECK_ERROR(qwi_context_create(&options, &context), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "options.reserved");
    CHECK(context == NULL);

    /* Limits above the ABI 1 hard ceilings are rejected, naming the field. */
    context = (QwiContext *)(uintptr_t)0x1;
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.max_dimension = QWI_HARD_MAX_DIMENSION + 1u;
    CHECK_ERROR(qwi_context_create(&options, &context), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "options.max_dimension");
    CHECK(context == NULL);

    context = (QwiContext *)(uintptr_t)0x1;
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.max_instances = QWI_HARD_MAX_INSTANCES + 1u;
    CHECK_ERROR(qwi_context_create(&options, &context), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "options.max_instances");
    CHECK(context == NULL);

    context = (QwiContext *)(uintptr_t)0x1;
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.max_pixels = QWI_HARD_MAX_PIXELS + 1u;
    CHECK_ERROR(qwi_context_create(&options, &context), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "options.max_pixels");
    CHECK(context == NULL);

    context = (QwiContext *)(uintptr_t)0x1;
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.max_encoded_bytes = QWI_HARD_MAX_ENCODED_BYTES + 1u;
    CHECK_ERROR(qwi_context_create(&options, &context), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "options.max_encoded_bytes");
    CHECK(context == NULL);

    context = (QwiContext *)(uintptr_t)0x1;
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.max_undo_depth = QWI_HARD_MAX_UNDO_DEPTH + 1u;
    CHECK_ERROR(qwi_context_create(&options, &context), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "options.max_undo_depth");
    CHECK(context == NULL);

    /* Exactly the hard ceilings and all-zero (default) limits are accepted. */
    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.max_dimension = QWI_HARD_MAX_DIMENSION;
    options.max_instances = QWI_HARD_MAX_INSTANCES;
    options.max_pixels = QWI_HARD_MAX_PIXELS;
    options.max_encoded_bytes = QWI_HARD_MAX_ENCODED_BYTES;
    options.max_undo_depth = QWI_HARD_MAX_UNDO_DEPTH;
    CHECK_OK(qwi_context_create(&options, &context));
    CHECK(context != NULL);
    qwi_context_release(context);
}

static void test_from_rgba_validation(void)
{
    QwiContext *context = NULL;
    QwiProject *project = (QwiProject *)(uintptr_t)0x1;
    uint8_t pixel[4] = { 1u, 2u, 3u, 4u };
    QwiProject *valid = NULL;

    CHECK_OK(qwi_context_create(NULL, &context));

    CHECK_ERROR(qwi_from_rgba(NULL, 1u, 1u, pixel, 4u, &valid), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK(valid == NULL);
    CHECK_ERROR(qwi_from_rgba(context, 1u, 1u, pixel, 4u, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");

    project = (QwiProject *)(uintptr_t)0x1;
    CHECK_ERROR(qwi_from_rgba(context, 1u, 1u, NULL, 4u, &project), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK(project == NULL);

    project = (QwiProject *)(uintptr_t)0x1;
    CHECK_ERROR(qwi_from_rgba(context, 0u, 1u, pixel, 4u, &project), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "geometry.dimension");
    CHECK(project == NULL);
    project = (QwiProject *)(uintptr_t)0x1;
    CHECK_ERROR(qwi_from_rgba(context, 1u, 0u, pixel, 4u, &project), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "geometry.dimension");
    CHECK(project == NULL);

    /* Tight buffer: one extra or one missing byte is an error, never padded. */
    project = (QwiProject *)(uintptr_t)0x1;
    CHECK_ERROR(qwi_from_rgba(context, 1u, 1u, pixel, 5u, &project), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "argument.size");
    CHECK(project == NULL);
    project = (QwiProject *)(uintptr_t)0x1;
    CHECK_ERROR(qwi_from_rgba(context, 1u, 1u, pixel, 3u, &project), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "argument.size");
    CHECK(project == NULL);

    /* Configured dimension/pixel limits fail before any allocation; no size
     * validation is needed to observe them. */
    project = (QwiProject *)(uintptr_t)0x1;
    CHECK_ERROR(qwi_from_rgba(context, QWI_DEFAULT_MAX_DIMENSION + 1u, 1u, pixel, 4u, &project),
                QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension");
    CHECK(project == NULL);
    project = (QwiProject *)(uintptr_t)0x1;
    CHECK_ERROR(qwi_from_rgba(context, 8192u, 4096u, pixel, 4u, &project), QWI_E_LIMIT,
                QWI_ERROR_TOO_LARGE, "limit.pixels");
    CHECK(project == NULL);

    /* A valid 2x1 call succeeds and clears the previous error record. */
    {
        uint8_t two[8] = { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u };
        QwiErrorInfo error;
        CHECK_OK(qwi_from_rgba(context, 2u, 1u, two, sizeof(two), &valid));
        CHECK(valid != NULL);
        CHECK(qwi_error_get(&error) == QWI_OK);
        CHECK(error.category == QWI_ERROR_NONE);
        CHECK(error.operation != NULL && error.operation[0] == '\0');
    }

    qwi_project_release(valid);
    qwi_context_release(context);
}

static void test_closed_handles_and_snapshot_lifetime(void)
{
    QwiContext *context = NULL;
    QwiProject *project = NULL;
    QwiSnapshot *snapshot = NULL;
    QwiBuffer *rendered = NULL;
    uint8_t pixel[4] = { 255u, 240u, 230u, 220u };
    QwiSnapshot *other = NULL;
    QwiBuffer *other_buffer = NULL;
    QwiInstanceInfo *instances;
    size_t count = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    size_t size = 0u;
    uint8_t *copy;

    CHECK_OK(qwi_context_create(NULL, &context));
    CHECK_OK(qwi_from_rgba(context, 1u, 1u, pixel, 4u, &project));
    CHECK_OK(qwi_duplicate(project, "first", 1, 0, NULL));
    CHECK_OK(qwi_snapshot(project, &snapshot));
    CHECK_OK(qwi_render(snapshot, &rendered));
    CHECK(rendered != NULL);

    /* Releasing the project does not invalidate snapshots already taken. */
    qwi_project_release(project);
    qwi_project_release(project); /* double release: tolerated no-op */
    qwi_project_release(NULL);

    CHECK_ERROR(qwi_snapshot(project, &other), QWI_E_CLOSED, QWI_ERROR_CLOSED, "closed.handle");
    CHECK(other == NULL);
    CHECK_ERROR(qwi_duplicate(project, "first", 0, 0, NULL), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                "closed.handle");
    CHECK_ERROR(qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "closed.handle");
    CHECK_ERROR(qwi_undo(project), QWI_E_CLOSED, QWI_ERROR_CLOSED, "closed.handle");

    instances = qwi_test_instances(snapshot, &count);
    CHECK(instances != NULL && count == 2u);
    free(instances);
    copy = qwi_test_render_copy(snapshot, &width, &height, &size);
    CHECK(copy != NULL && width == 2u && height == 1u && size == 8u);
    free(copy);
    {
        QwiBuffer *png = NULL;
        QwiBufferInfo info;
        CHECK_OK(qwi_encode(snapshot, QWI_OUTPUT_PNG, &png));
        CHECK_OK(qwi_buffer_info(png, &info));
        CHECK(info.format == (uint32_t)QWI_BUFFER_PNG && info.width == 2u);
        qwi_buffer_release(png);
    }
    {
        QwiBuffer *ir = NULL;
        CHECK_OK(qwi_save_ir(snapshot, QWI_IR_TEXT, &ir));
        CHECK(ir != NULL);
        qwi_buffer_release(ir);
    }

    /* Release the snapshot twice: the second is a no-op; every operation on
     * the closed snapshot fails with QWI_E_CLOSED and clears its output. */
    qwi_snapshot_release(snapshot);
    qwi_snapshot_release(snapshot);
    qwi_snapshot_release(NULL);

    count = 77u;
    CHECK_ERROR(qwi_list_instances(snapshot, NULL, 0u, &count), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "closed.handle");
    CHECK(count == 0u);
    other_buffer = (QwiBuffer *)(uintptr_t)0x1;
    CHECK_ERROR(qwi_render(snapshot, &other_buffer), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                "closed.handle");
    CHECK(other_buffer == NULL);
    CHECK_ERROR(qwi_encode(snapshot, QWI_OUTPUT_PNG, &other_buffer), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "closed.handle");
    CHECK(other_buffer == NULL);
    other_buffer = (QwiBuffer *)(uintptr_t)0x1;
    CHECK_ERROR(qwi_save_ir(snapshot, QWI_IR_BINARY, &other_buffer), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "closed.handle");
    CHECK(other_buffer == NULL);

    /* Buffer after release: data is gone, info is zeroed, release is safe. */
    {
        QwiBufferInfo info;
        size_t data_size = 99u;
        qwi_buffer_release(rendered);
        qwi_buffer_release(rendered);
        qwi_buffer_release(NULL);
        CHECK(qwi_buffer_data(rendered, &data_size) == NULL);
        CHECK(data_size == 0u);
        CHECK_ERROR(qwi_buffer_info(rendered, &info), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                    "closed.handle");
        CHECK(info.struct_size == 0u && info.format == 0u && info.size == 0u);
    }

    /* NULL handles are invalid arguments, not closed handles. */
    CHECK_ERROR(qwi_snapshot(NULL, &other), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_duplicate(NULL, "first", 0, 0, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_apply(NULL, "first", QWI_OPERATION_GRAYSCALE), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_undo(NULL), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "argument.null");
    CHECK_ERROR(qwi_list_instances(NULL, NULL, 0u, &count), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_render(NULL, &other_buffer), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_encode(NULL, QWI_OUTPUT_PNG, &other_buffer), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_save_ir(NULL, QWI_IR_TEXT, &other_buffer), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK(qwi_buffer_data(NULL, NULL) == NULL);
    CHECK_ERROR(qwi_buffer_info(NULL, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_render(NULL, NULL), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "argument.null");

    qwi_context_release(context);
}

static void test_wrong_kind_and_release_order(void)
{
    QwiContext *context = NULL;
    QwiProject *project = NULL;
    QwiSnapshot *snapshot = NULL;
    QwiBuffer *buffer = NULL;
    uint8_t pixel[4] = { 9u, 8u, 7u, 6u };
    uint8_t *copy;
    uint32_t width = 0u;
    uint32_t height = 0u;
    size_t size = 0u;

    CHECK_OK(qwi_context_create(NULL, &context));
    CHECK_OK(qwi_from_rgba(context, 1u, 1u, pixel, 4u, &project));
    CHECK_OK(qwi_snapshot(project, &snapshot));
    CHECK_OK(qwi_render(snapshot, &buffer));

    /* A snapshot handle passed where a project is expected is refused as
     * closed/wrong-kind, not dereferenced as a project. */
    CHECK_ERROR(qwi_duplicate((QwiProject *)snapshot, "first", 0, 0, NULL), QWI_E_CLOSED,
                QWI_ERROR_CLOSED, "closed.handle");
    {
        QwiSnapshot *unused = NULL;
        CHECK_ERROR(qwi_list_instances((const QwiSnapshot *)project, NULL, 0u, &size),
                    QWI_E_CLOSED, QWI_ERROR_CLOSED, "closed.handle");
        CHECK_ERROR(qwi_render((const QwiSnapshot *)project, &unused), QWI_E_CLOSED,
                    QWI_ERROR_CLOSED, "closed.handle");
        CHECK(unused == NULL);
    }

    /* Calling the wrong release function is a no-op: the real owner still
     * has a live handle and normal release works afterwards. */
    qwi_project_release((QwiProject *)snapshot);
    qwi_snapshot_release((QwiSnapshot *)buffer);
    qwi_buffer_release((QwiBuffer *)project);

    copy = qwi_test_render_copy(snapshot, &width, &height, &size);
    CHECK(copy != NULL && width == 1u && height == 1u && size == 4u);
    free(copy);
    CHECK_OK(qwi_render(snapshot, &buffer)); /* still live; new buffer */
    qwi_buffer_release(buffer);
    qwi_snapshot_release(snapshot);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void test_context_release_frees_live_handles(void)
{
    QwiContext *context = NULL;
    QwiProject *project = NULL;
    QwiSnapshot *snapshot = NULL;
    QwiBuffer *buffer = NULL;
    uint8_t pixel[4] = { 1u, 1u, 1u, 255u };

    /* Deliberately release the context while all three handle kinds are live:
     * qwi_context_release must reclaim them (ASan/LSan verifies no leaks). */
    CHECK_OK(qwi_context_create(NULL, &context));
    CHECK_OK(qwi_from_rgba(context, 1u, 1u, pixel, 4u, &project));
    CHECK_OK(qwi_snapshot(project, &snapshot));
    CHECK_OK(qwi_render(snapshot, &buffer));
    CHECK(project != NULL && snapshot != NULL && buffer != NULL);
    qwi_context_release(context);
}

static void test_undo_depth_and_stress_loop(void)
{
    QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
    QwiContext *context = NULL;
    uint8_t pixel[4] = { 10u, 20u, 30u, 40u };
    int iteration;

    /* Undo history larger than max_undo_depth keeps only the newest states. */
    options.max_undo_depth = 3u;
    CHECK_OK(qwi_context_create(&options, &context));
    {
        QwiProject *project = NULL;
        int edits;
        CHECK_OK(qwi_from_rgba(context, 1u, 1u, pixel, 4u, &project));
        for (edits = 0; edits < 6; edits++) {
            CHECK_OK(qwi_duplicate(project, "first", edits + 1, 0, NULL));
        }
        /* 6 edits, depth 3: three undos succeed, the fourth reports empty. */
        for (edits = 0; edits < 3; edits++) {
            CHECK_OK(qwi_undo(project));
        }
        CHECK_ERROR(qwi_undo(project), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");
        {
            QwiSnapshot *snapshot = NULL;
            QwiInstanceInfo *instances;
            size_t count = 0u;
            CHECK_OK(qwi_snapshot(project, &snapshot));
            instances = qwi_test_instances(snapshot, &count);
            /* after 6 dups there are 7; three undos leave 4 instances */
            CHECK(instances != NULL && count == 4u);
            free(instances);
            qwi_snapshot_release(snapshot);
        }
        qwi_project_release(project);
    }
    qwi_context_release(context);

    /* Repeated full cycle to exercise allocation/failure cleanup paths. */
    CHECK_OK(qwi_context_create(NULL, &context));
    for (iteration = 0; iteration < 40; iteration++) {
        QwiProject *project = NULL;
        QwiProject *reopened = NULL;
        QwiSnapshot *snapshot = NULL;
        QwiBuffer *png = NULL;
        QwiBuffer *ir = NULL;
        QwiBufferInfo info;
        size_t png_size = 0u;
        size_t ir_size = 0u;
        uint8_t *png_bytes;
        uint8_t *ir_bytes;
        uint8_t *copy;
        uint32_t w = 0u;
        uint32_t h = 0u;
        size_t size = 0u;
        QwiIrEncoding encoding = (iteration % 2) == 0 ? QWI_IR_TEXT : QWI_IR_BINARY;

        CHECK_OK(qwi_from_rgba(context, 1u, 1u, pixel, 4u, &project));
        CHECK_OK(qwi_duplicate(project, "first", 1, 0, NULL));
        CHECK_OK(qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE));
        CHECK_OK(qwi_snapshot(project, &snapshot));
        CHECK_OK(qwi_render(snapshot, &png));
        copy = qwi_test_buffer_copy(png, &size);
        CHECK(copy != NULL && size == 8u);
        free(copy);
        qwi_buffer_release(png);
        CHECK_OK(qwi_encode(snapshot, QWI_OUTPUT_PNG, &png));
        CHECK_OK(qwi_buffer_info(png, &info));
        png_bytes = qwi_test_buffer_copy(png, &png_size);
        qwi_buffer_release(png);
        CHECK(png_bytes != NULL && png_size > 33u);
        free(png_bytes);

        CHECK_OK(qwi_save_ir(snapshot, encoding, &ir));
        CHECK_OK(qwi_buffer_info(ir, &info));
        ir_bytes = qwi_test_buffer_copy(ir, &ir_size);
        qwi_buffer_release(ir);
        CHECK(ir_bytes != NULL && ir_size > 0u);
        if (ir_bytes != NULL) {
            CHECK_OK(qwi_open_ir(context, ir_bytes, ir_size, encoding, &reopened));
            free(ir_bytes);
        }
        CHECK(reopened != NULL);
        if (reopened != NULL) {
            copy = qwi_test_render_copy(snapshot, &w, &h, &size);
            CHECK(copy != NULL && w == 2u && h == 1u && size == 8u);
            free(copy);
            CHECK_ERROR(qwi_undo(reopened), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");
            qwi_project_release(reopened);
        }
        CHECK_OK(qwi_undo(project));
        {
            QwiSnapshot *undone = NULL;
            CHECK_OK(qwi_snapshot(project, &undone));
            copy = qwi_test_render_copy(undone, &w, &h, &size);
            CHECK(copy != NULL && w == 2u && h == 1u && size == 8u);
            free(copy);
            qwi_snapshot_release(undone);
        }
        qwi_snapshot_release(snapshot);
        qwi_project_release(project);
    }
    qwi_context_release(context);
}

int main(void)
{
    test_context_options();
    test_from_rgba_validation();
    test_closed_handles_and_snapshot_lifetime();
    test_wrong_kind_and_release_order();
    test_context_release_frees_live_handles();
    test_undo_depth_and_stress_loop();
    TEST_MAIN_REPORT("qwi_lifecycle_test");
}
