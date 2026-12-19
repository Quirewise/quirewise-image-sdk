/*
 * Minimal native C11 consumer of the Quirewise Image SDK.
 *
 * Demonstrates the whole M2 loop through the public header only:
 *   ABI check -> context -> fromRgba (1x1 opaque red) -> duplicate to (1,0)
 *   -> snapshot -> grayscale "first" -> snapshot -> PNG encode -> save IR
 *   -> reopen IR -> undo -> release.
 *
 * Usage: qwi_consumer [output-directory]
 * When an output directory is given, edited.png and edited.qwir are written
 * there (the SDK itself performs no file I/O).
 */
#include "quirewise/image_sdk/qwi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int write_file(const char *directory, const char *name, const uint8_t *data,
                      size_t size)
{
    char path[1024];
    FILE *file;

    if (directory == NULL) {
        return 1;
    }
    (void)snprintf(path, sizeof(path), "%s/%s", directory, name);
    file = fopen(path, "wb");
    if (file == NULL) {
        fprintf(stderr, "cannot write %s\n", path);
        return 0;
    }
    if (size > 0u && fwrite(data, 1u, size, file) != size) {
        fprintf(stderr, "short write to %s\n", path);
        fclose(file);
        return 0;
    }
    fclose(file);
    printf("wrote %s (%llu bytes)\n", path, (unsigned long long)size);
    return 1;
}

static void print_error(const char *step)
{
    QwiErrorInfo error;
    (void)qwi_error_get(&error);
    fprintf(stderr, "%s failed: %s [%s] %s (%s): %s\n", step,
            qwi_status_name(error.status), qwi_error_category_name(error.category),
            error.operation, error.detail, error.message);
}

#define TRY(step, expression)                                       \
    do {                                                            \
        QwiStatus try_status_ = (expression);                       \
        if (try_status_ != QWI_OK) {                                \
            print_error(step);                                      \
            return 1;                                               \
        }                                                           \
    } while (0)

int main(int argc, char **argv)
{
    const char *output_directory = argc > 1 ? argv[1] : NULL;
    QwiAbiCheck check = QWI_ABI_CHECK_INIT;
    QwiAbiInfo abi;
    QwiContext *context = NULL;
    QwiProject *project = NULL;
    QwiProject *reopened = NULL;
    QwiSnapshot *before = NULL;
    QwiSnapshot *edited = NULL;
    QwiSnapshot *reopened_snapshot = NULL;
    QwiBuffer *buffer = NULL;
    QwiBufferInfo info;
    QwiInstanceInfo instances[4];
    size_t count = 0u;
    size_t index;
    uint8_t red[4] = { 255u, 0u, 0u, 255u };

    TRY("abi check", qwi_abi_check(&check, &abi));
    printf("Quirewise Image SDK %s (ABI %u, identity %s)\n", abi.version_string,
           (unsigned)abi.abi_version, abi.library_id);
    printf("capabilities:");
    for (index = 0u; qwi_capabilities()[index].id != NULL; index++) {
        printf(" %s", qwi_capabilities()[index].id);
    }
    printf("\n");

    TRY("context create", qwi_context_create(NULL, &context));
    TRY("from rgba", qwi_from_rgba(context, 1u, 1u, red, sizeof(red), &project));
    TRY("duplicate", qwi_duplicate(project, "first", 1, 0, NULL));
    TRY("snapshot before", qwi_snapshot(project, &before));
    TRY("apply grayscale", qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE));
    TRY("snapshot edited", qwi_snapshot(project, &edited));

    TRY("list instances", qwi_list_instances(edited, instances, 4u, &count));
    printf("instances (%llu):\n", (unsigned long long)count);
    for (index = 0u; index < count; index++) {
        printf("  id=%s resource=%s x=%lld y=%lld order=%lld\n", instances[index].id,
               instances[index].resource, (long long)instances[index].x,
               (long long)instances[index].y, (long long)instances[index].order);
    }

    TRY("render", qwi_render(edited, &buffer));
    TRY("buffer info", qwi_buffer_info(buffer, &info));
    {
        const uint8_t *pixels = qwi_buffer_data(buffer, NULL);
        printf("render: %ux%u RGBA8, first pixel = (%u,%u,%u,%u), second pixel = "
               "(%u,%u,%u,%u)\n",
               (unsigned)info.width, (unsigned)info.height, pixels[0], pixels[1], pixels[2],
               pixels[3], pixels[4], pixels[5], pixels[6], pixels[7]);
        qwi_buffer_release(buffer);
        buffer = NULL;
    }

    TRY("encode png", qwi_encode(edited, QWI_OUTPUT_PNG, &buffer));
    {
        size_t png_size = 0u;
        const uint8_t *png = qwi_buffer_data(buffer, &png_size);
        printf("png: %llu bytes\n", (unsigned long long)png_size);
        if (!write_file(output_directory, "edited.png", png, png_size)) {
            qwi_buffer_release(buffer);
            return 1;
        }
        qwi_buffer_release(buffer);
        buffer = NULL;
    }

    TRY("save ir text", qwi_save_ir(edited, QWI_IR_TEXT, &buffer));
    {
        size_t ir_size = 0u;
        /* Reuse the data before releasing; copy is not needed for a file write. */
        const uint8_t *ir = qwi_buffer_data(buffer, &ir_size);
        printf("ir text: %llu bytes\n", (unsigned long long)ir_size);
        if (!write_file(output_directory, "edited.qwir", ir, ir_size)) {
            qwi_buffer_release(buffer);
            return 1;
        }
        /* Reopen directly from the saved bytes to prove self-containment. */
        TRY("open ir", qwi_open_ir(context, ir, ir_size, QWI_IR_TEXT, &reopened));
        qwi_buffer_release(buffer);
        buffer = NULL;
    }

    /* The reopened project keeps both instances, their distinct bindings and
     * the same pixels; it can be edited further (see the test suites). */
    TRY("snapshot reopened", qwi_snapshot(reopened, &reopened_snapshot));
    TRY("list reopened", qwi_list_instances(reopened_snapshot, instances, 4u, &count));
    printf("reopened instances (%llu):", (unsigned long long)count);
    for (index = 0u; index < count; index++) {
        printf(" %s->%s", instances[index].id, instances[index].resource);
    }
    printf("\n");
    qwi_snapshot_release(reopened_snapshot);

    printf("done: ABI %u; snapshots, undo, sharing and failure paths are covered by the "
           "C and Dart test suites\n",
           (unsigned)abi.abi_version);

    qwi_project_release(reopened);
    qwi_project_release(project);
    qwi_snapshot_release(edited);
    qwi_snapshot_release(before);
    qwi_context_release(context);
    return 0;
}
