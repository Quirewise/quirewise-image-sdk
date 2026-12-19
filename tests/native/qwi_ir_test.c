/*
 * Quirewise Image SDK - QWIR/QWB save/open, sharing/binding preservation,
 * self-containment, determinism, further editing after reopen, I01 host text
 * fixture compatibility and malformed/unknown-dialect rejection tests.
 */
#include "test_util.h"

#define HOST_W 32u
#define HOST_H 16u
#define TILE 16u

static uint8_t *make_red_tile(size_t *out_size)
{
    uint8_t *rgba = (uint8_t *)malloc((size_t)TILE * TILE * 4u);
    size_t index;

    if (rgba == NULL) {
        return NULL;
    }
    for (index = 0u; index < (size_t)TILE * TILE; index++) {
        rgba[index * 4u + 0u] = 255u;
        rgba[index * 4u + 1u] = 0u;
        rgba[index * 4u + 2u] = 0u;
        rgba[index * 4u + 3u] = 255u;
    }
    *out_size = (size_t)TILE * TILE * 4u;
    return rgba;
}

static int is_color(const uint8_t *pixel, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return pixel[0] == r && pixel[1] == g && pixel[2] == b && pixel[3] == a;
}

/* Verify the 32x16 contract render: two opaque red 16x16 tiles. */
static void expect_host_red_32x16(const uint8_t *pixels, uint32_t width, uint32_t height,
                                  size_t size)
{
    uint32_t x;
    uint32_t y;
    int ok = 1;

    CHECK(width == HOST_W && height == HOST_H);
    CHECK(size == (size_t)HOST_W * HOST_H * 4u);
    if (width != HOST_W || height != HOST_H || pixels == NULL) {
        return;
    }
    for (y = 0u; y < HOST_H && ok; y++) {
        for (x = 0u; x < HOST_W; x++) {
            if (!is_color(pixels + ((size_t)y * HOST_W + x) * 4u, 255u, 0u, 0u, 255u)) {
                ok = 0;
                break;
            }
        }
    }
    CHECK(ok);
}

/* Verify left 16 columns grey 77 and right 16 columns opaque red. */
static void expect_left_gray_right_red(const uint8_t *pixels, uint32_t width, uint32_t height)
{
    uint32_t x;
    uint32_t y;
    int ok = 1;

    CHECK(width == HOST_W && height == HOST_H);
    if (pixels == NULL || width != HOST_W || height != HOST_H) {
        return;
    }
    for (y = 0u; y < HOST_H && ok; y++) {
        for (x = 0u; x < HOST_W; x++) {
            const uint8_t *pixel = pixels + ((size_t)y * HOST_W + x) * 4u;
            if (x < TILE) {
                if (!is_color(pixel, 77u, 77u, 77u, 255u)) {
                    ok = 0;
                    break;
                }
            } else if (!is_color(pixel, 255u, 0u, 0u, 255u)) {
                ok = 0;
                break;
            }
        }
    }
    CHECK(ok);
}

/* Shared assertions for the two-instance host-shaped snapshots. */
static void check_host_instances(const QwiSnapshot *snapshot, int shared,
                                 const char *what)
{
    QwiInstanceInfo *instances;
    size_t count = 0u;

    instances = qwi_test_instances(snapshot, &count);
    CHECK(instances != NULL && count == 2u);
    if (instances != NULL && count == 2u) {
        int ids_ok = strcmp(instances[0].id, "first") == 0 &&
                     strcmp(instances[1].id, "second") == 0;
        int geometry_ok = instances[0].x == 0 && instances[0].y == 0 &&
                          instances[0].order == 0 && instances[1].x == (int64_t)TILE &&
                          instances[1].y == 0 && instances[1].order == 1;
        int sharing_ok;
        if (shared) {
            sharing_ok = strcmp(instances[0].resource, "source") == 0 &&
                         strcmp(instances[1].resource, "source") == 0;
        } else {
            sharing_ok = strcmp(instances[0].resource, "first-gray") == 0 &&
                         strcmp(instances[1].resource, "source") == 0;
        }
        if (!ids_ok || !geometry_ok || !sharing_ok) {
            fprintf(stderr,
                    "FAIL %s: ids_ok=%d geometry_ok=%d sharing_ok=%d "
                    "instances=[%s/%s @(%lld,%lld) order %lld; %s/%s @(%lld,%lld) order %lld]\n",
                    what, ids_ok, geometry_ok, sharing_ok, instances[0].id,
                    instances[0].resource, (long long)instances[0].x,
                    (long long)instances[0].y, (long long)instances[0].order,
                    instances[1].id, instances[1].resource, (long long)instances[1].x,
                    (long long)instances[1].y, (long long)instances[1].order);
        }
        CHECK(ids_ok);
        CHECK(geometry_ok);
        CHECK(sharing_ok);
    }
    free(instances);
}

/* fromRgba(16x16 opaque red) + duplicate("first", x:16, y:0) reproduces the
 * CONTRACT.md host fixture: Canvas 32x16, one shared Rgba8Image, two red
 * 16x16 placements at (0,0,order 0) and (16,0,order 1). */
static QwiProject *create_sdk_host_fixture(QwiContext *context)
{
    QwiProject *project = NULL;
    size_t size = 0u;
    uint8_t *red;
    QwiStatus status;

    red = make_red_tile(&size);
    if (red == NULL) {
        return NULL;
    }
    status = qwi_from_rgba(context, TILE, TILE, red, size, &project);
    free(red);
    if (status != QWI_OK) {
        fprintf(stderr, "setup: from_rgba failed: %s\n", qwi_status_name(status));
        qwi_test_failures++;
        return NULL;
    }
    status = qwi_duplicate(project, "first", (int64_t)TILE, 0, NULL);
    if (status != QWI_OK) {
        fprintf(stderr, "setup: duplicate failed: %s\n", qwi_status_name(status));
        qwi_test_failures++;
        qwi_project_release(project);
        return NULL;
    }
    return project;
}

static void test_host_text_fixture_matches_sdk_creation(void)
{
    QwiContext *context = NULL;
    QwiProject *host_project = NULL;
    QwiProject *sdk_project = NULL;
    QwiSnapshot *host_snapshot = NULL;
    QwiSnapshot *sdk_snapshot = NULL;
    QwiInstanceInfo *host_instances = NULL;
    QwiInstanceInfo *sdk_instances = NULL;
    size_t host_count = 0u;
    size_t sdk_count = 0u;
    uint8_t *host_pixels = NULL;
    uint8_t *sdk_pixels = NULL;
    uint8_t *fixture = NULL;
    size_t fixture_size = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    size_t size = 0u;
    size_t index;

    CHECK_OK(qwi_context_create(NULL, &context));

    /* Open the committed hand-written QWIR text fixture from CONTRACT.md. */
    fixture = qwi_test_read_fixture("host-32x16.qwir", &fixture_size);
    CHECK(fixture != NULL);
    if (fixture != NULL) {
        CHECK_OK(qwi_open_ir(context, fixture, fixture_size, QWI_IR_TEXT, &host_project));
        free(fixture);
    }
    CHECK(host_project != NULL);

    sdk_project = create_sdk_host_fixture(context);
    CHECK(sdk_project != NULL);
    if (host_project == NULL || sdk_project == NULL) {
        qwi_project_release(host_project);
        qwi_project_release(sdk_project);
        qwi_context_release(context);
        return;
    }

    CHECK_OK(qwi_snapshot(host_project, &host_snapshot));
    CHECK_OK(qwi_snapshot(sdk_project, &sdk_snapshot));

    /* Both entries expose the same two instances with shared "source". */
    check_host_instances(host_snapshot, 1, "host QWIR text");
    check_host_instances(sdk_snapshot, 1, "SDK fromRgba + duplicate");

    host_instances = qwi_test_instances(host_snapshot, &host_count);
    sdk_instances = qwi_test_instances(sdk_snapshot, &sdk_count);
    CHECK(host_count == 2u && sdk_count == 2u);
    if (host_count == 2u && sdk_count == 2u && host_instances != NULL &&
        sdk_instances != NULL) {
        for (index = 0u; index < 2u; index++) {
            CHECK(strcmp(host_instances[index].id, sdk_instances[index].id) == 0);
            CHECK(strcmp(host_instances[index].resource, sdk_instances[index].resource) == 0);
            CHECK(host_instances[index].x == sdk_instances[index].x);
            CHECK(host_instances[index].y == sdk_instances[index].y);
            CHECK(host_instances[index].order == sdk_instances[index].order);
        }
    }
    free(host_instances);
    free(sdk_instances);

    host_pixels = qwi_test_render_copy(host_snapshot, &width, &height, &size);
    CHECK(host_pixels != NULL && width == HOST_W && height == HOST_H);
    expect_host_red_32x16(host_pixels, width, height, size);
    sdk_pixels = qwi_test_render_copy(sdk_snapshot, &width, &height, &size);
    CHECK(sdk_pixels != NULL && width == HOST_W && height == HOST_H);
    expect_host_red_32x16(sdk_pixels, width, height, size);
    if (host_pixels != NULL && sdk_pixels != NULL) {
        CHECK(memcmp(host_pixels, sdk_pixels, (size_t)HOST_W * HOST_H * 4u) == 0);
    }
    free(host_pixels);
    free(sdk_pixels);

    /* Saving the SDK-created fixture as QWIR text produces a document that is
     * semantically equivalent to the hand-written host fixture, and reopening
     * it yields exactly the same instances. */
    {
        QwiBuffer *saved = NULL;
        QwiBufferInfo info;
        uint8_t *saved_bytes;
        size_t saved_size = 0u;
        QwiProject *reopened = NULL;
        QwiSnapshot *reopened_snapshot = NULL;

        CHECK_OK(qwi_save_ir(sdk_snapshot, QWI_IR_TEXT, &saved));
        CHECK_OK(qwi_buffer_info(saved, &info));
        CHECK(info.format == (uint32_t)QWI_BUFFER_IR_TEXT);
        CHECK(info.width == HOST_W && info.height == HOST_H);
        saved_bytes = qwi_test_buffer_copy(saved, &saved_size);
        qwi_buffer_release(saved);
        CHECK(saved_bytes != NULL && saved_size > 0u);
        if (saved_bytes != NULL) {
            /* Buffer bytes are not NUL terminated (size is exact): make a
             * terminated copy before any string inspection. */
            char *text_copy = (char *)malloc(saved_size + 1u);
            CHECK(text_copy != NULL);
            if (text_copy != NULL) {
                memcpy(text_copy, saved_bytes, saved_size);
                text_copy[saved_size] = '\0';
                CHECK(strstr(text_copy, "org.quirewise.image:Canvas@1") != NULL);
                CHECK(strstr(text_copy, "org.quirewise.image:Rgba8Image@1") != NULL);
                CHECK(strstr(text_copy, "org.quirewise.image:Placement@1") != NULL);
                CHECK(strstr(text_copy, "module image") != NULL);
                CHECK(strstr(text_copy, "@canvas") != NULL);
                CHECK(strstr(text_copy, "@source") != NULL);
                CHECK(strstr(text_copy, "@first") != NULL);
                CHECK(strstr(text_copy, "@second") != NULL);
                /* One Rgba8Image payload block is emitted for the shared source. */
                {
                    const char *cursor = text_copy;
                    int blocks = 0;
                    while ((cursor = strstr(cursor, "block $b")) != NULL) {
                        blocks++;
                        cursor += 8;
                    }
                    CHECK(blocks == 1);
                }
                free(text_copy);
            }
            CHECK_OK(qwi_open_ir(context, saved_bytes, saved_size, QWI_IR_TEXT, &reopened));
            free(saved_bytes);
        }
        CHECK(reopened != NULL);
        if (reopened != NULL) {
            CHECK_OK(qwi_snapshot(reopened, &reopened_snapshot));
            check_host_instances(reopened_snapshot, 1, "reopened SDK text fixture");
            qwi_snapshot_release(reopened_snapshot);
            qwi_project_release(reopened);
        }
    }

    qwi_snapshot_release(host_snapshot);
    qwi_snapshot_release(sdk_snapshot);
    qwi_project_release(host_project);
    qwi_project_release(sdk_project);
    qwi_context_release(context);
}

static void test_save_reopen_preserves_sharing_then_further_edits(void)
{
    QwiContext *context = NULL;
    QwiProject *project;
    QwiSnapshot *shared_snapshot = NULL;
    QwiSnapshot *edited_snapshot = NULL;
    static const QwiIrEncoding encodings[2] = { QWI_IR_TEXT, QWI_IR_BINARY };
    size_t encoding_index;

    CHECK_OK(qwi_context_create(NULL, &context));
    project = create_sdk_host_fixture(context);
    CHECK(project != NULL);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_snapshot(project, &shared_snapshot));

    for (encoding_index = 0u; encoding_index < 2u; encoding_index++) {
        QwiIrEncoding encoding = encodings[encoding_index];
        QwiBuffer *saved_shared = NULL;
        QwiBuffer *saved_edited = NULL;
        QwiBuffer *saved_again = NULL;
        uint8_t *bytes = NULL;
        size_t size = 0u;
        QwiProject *reopened = NULL;
        QwiSnapshot *snapshot = NULL;
        QwiProject *reopened_edited = NULL;
        QwiSnapshot *snapshot_edited = NULL;
        uint8_t *pixels;
        uint32_t width = 0u;
        uint32_t height = 0u;
        size_t pixel_size = 0u;
        const char *label = encoding == QWI_IR_TEXT ? "text" : "binary";

        /* 1. Save the shared two-instance project and reopen it. */
        CHECK_OK(qwi_save_ir(shared_snapshot, encoding, &saved_shared));
        bytes = qwi_test_buffer_copy(saved_shared, &size);
        qwi_buffer_release(saved_shared);
        CHECK(bytes != NULL && size > 0u);
        if (bytes == NULL) {
            continue;
        }
        CHECK_OK(qwi_open_ir(context, bytes, size, encoding, &reopened));
        free(bytes);
        CHECK(reopened != NULL);
        if (reopened == NULL) {
            continue;
        }
        CHECK_OK(qwi_snapshot(reopened, &snapshot));
        check_host_instances(snapshot, 1, label);
        pixels = qwi_test_render_copy(snapshot, &width, &height, &pixel_size);
        expect_host_red_32x16(pixels, width, height, pixel_size);
        free(pixels);

        /* 2. Reopen must allow further editing: apply grayscale to "first",
         * keep "second" bound to the shared "source", and undo/redo the edit. */
        CHECK_OK(qwi_apply(reopened, "first", QWI_OPERATION_GRAYSCALE));
        {
            QwiSnapshot *after_apply = NULL;
            QwiSnapshot *after_undo = NULL;
            QwiInstanceInfo *instances;
            size_t count = 0u;

            CHECK_OK(qwi_snapshot(reopened, &after_apply));
            check_host_instances(after_apply, 0, "edited after reopen");
            pixels = qwi_test_render_copy(after_apply, &width, &height, &pixel_size);
            expect_left_gray_right_red(pixels, width, height);
            free(pixels);

            /* Old snapshot captured before the edit is unchanged. */
            pixels = qwi_test_render_copy(snapshot, &width, &height, &pixel_size);
            expect_host_red_32x16(pixels, width, height, pixel_size);
            free(pixels);

            /* Undo restores sharing and pixels; apply again edits once more. */
            CHECK_OK(qwi_undo(reopened));
            CHECK_OK(qwi_snapshot(reopened, &after_undo));
            instances = qwi_test_instances(after_undo, &count);
            CHECK(instances != NULL && count == 2u);
            if (instances != NULL && count == 2u) {
                CHECK(strcmp(instances[0].resource, "source") == 0);
                CHECK(strcmp(instances[1].resource, "source") == 0);
            }
            free(instances);
            pixels = qwi_test_render_copy(after_undo, &width, &height, &pixel_size);
            expect_host_red_32x16(pixels, width, height, pixel_size);
            free(pixels);

            CHECK_OK(qwi_apply(reopened, "first", QWI_OPERATION_GRAYSCALE));
            CHECK_OK(qwi_snapshot(reopened, &snapshot_edited));
            check_host_instances(snapshot_edited, 0, "re-applied after undo");
            pixels = qwi_test_render_copy(snapshot_edited, &width, &height, &pixel_size);
            expect_left_gray_right_red(pixels, width, height);
            free(pixels);
            qwi_snapshot_release(after_apply);
            qwi_snapshot_release(after_undo);
        }

        /* 3. Save/reopen the edited state: distinct bindings survive. */
        CHECK_OK(qwi_save_ir(snapshot_edited, encoding, &saved_edited));
        bytes = qwi_test_buffer_copy(saved_edited, &size);
        qwi_buffer_release(saved_edited);
        CHECK(bytes != NULL);
        if (bytes != NULL) {
            CHECK_OK(qwi_open_ir(context, bytes, size, encoding, &reopened_edited));
            free(bytes);
        }
        CHECK(reopened_edited != NULL);
        if (reopened_edited != NULL) {
            QwiSnapshot *again = NULL;
            QwiInstanceInfo *instances;
            size_t count = 0u;
            CHECK_OK(qwi_snapshot(reopened_edited, &again));
            check_host_instances(again, 0, "edited saved/reopened");
            instances = qwi_test_instances(again, &count);
            CHECK(instances != NULL && count == 2u);
            if (instances != NULL && count == 2u) {
                /* sharing of the untouched binding is preserved: "second" is
                 * still bound to "source"; "first" is bound to its own new
                 * resource and is not shared with anyone. */
                CHECK(strcmp(instances[0].resource, instances[1].resource) != 0);
                CHECK(strcmp(instances[1].resource, "source") == 0);
            }
            free(instances);
            pixels = qwi_test_render_copy(again, &width, &height, &pixel_size);
            expect_left_gray_right_red(pixels, width, height);
            free(pixels);

            /* 4. Continue editing after the second reopen: duplicate "second"
             * below (canvas grows to 32x32, new instance bound to the SAME
             * "source" resource) and apply grayscale to just that copy. */
            {
                QwiInstanceInfo created;
                QwiSnapshot *grown = NULL;
                QwiSnapshot *grown_gray = NULL;
                QwiInstanceInfo *list;
                size_t n = 0u;

                CHECK_OK(qwi_duplicate(reopened_edited, "second", 0, (int64_t)TILE,
                                       &created));
                CHECK(strcmp(created.id, "second-copy") == 0);
                CHECK(strcmp(created.resource, "source") == 0);
                CHECK(created.x == 0 && created.y == (int64_t)TILE && created.order == 2);
                CHECK_OK(qwi_snapshot(reopened_edited, &grown));
                pixels = qwi_test_render_copy(grown, &width, &height, &pixel_size);
                CHECK(pixels != NULL && width == HOST_W && height == 32u &&
                      pixel_size == (size_t)HOST_W * 32u * 4u);
                if (pixels != NULL && width == HOST_W && height == 32u) {
                    /* top-left grey, top-right red, both lower tiles red */
                    CHECK(is_color(pixels + 0u, 77u, 77u, 77u, 255u));
                    CHECK(is_color(pixels + (size_t)16 * 4u, 255u, 0u, 0u, 255u));
                    CHECK(is_color(pixels + ((size_t)16 * HOST_W) * 4u, 255u, 0u, 0u, 255u));
                    /* bottom-right quadrant is uncovered -> transparent black */
                    CHECK(is_color(pixels + ((size_t)16 * HOST_W + 31u) * 4u, 0u, 0u, 0u, 0u));
                    CHECK(is_color(pixels + ((size_t)31 * HOST_W + 31u) * 4u, 0u, 0u, 0u, 0u));
                }
                free(pixels);

                /* second-copy shares "source" with "second" before its edit. */
                list = qwi_test_instances(grown, &n);
                CHECK(list != NULL && n == 3u);
                if (list != NULL && n == 3u) {
                    CHECK(strcmp(list[1].resource, "source") == 0);
                    CHECK(strcmp(list[2].resource, "source") == 0);
                    CHECK(list[0].resource[0] != '\0');
                    CHECK(strcmp(list[0].resource, "source") != 0);
                }
                free(list);
                CHECK_OK(qwi_apply(reopened_edited, "second-copy",
                                    QWI_OPERATION_GRAYSCALE));
                CHECK_OK(qwi_snapshot(reopened_edited, &grown_gray));
                list = qwi_test_instances(grown_gray, &n);
                CHECK(list != NULL && n == 3u);
                if (list != NULL && n == 3u) {
                    CHECK(strcmp(list[1].resource, "source") == 0);
                    CHECK(strcmp(list[2].resource, "second-copy-gray") == 0);
                }
                free(list);
                pixels = qwi_test_render_copy(grown_gray, &width, &height, &pixel_size);
                if (pixels != NULL && width == HOST_W && height == 32u) {
                    /* lower-left tile is now grey 77, lower-right stays red */
                    CHECK(is_color(pixels + ((size_t)16 * HOST_W) * 4u, 77u, 77u, 77u, 255u));
                    CHECK(is_color(pixels + ((size_t)24 * HOST_W + 8u) * 4u, 77u, 77u, 77u,
                                   255u));
                    CHECK(is_color(pixels + ((size_t)16 * HOST_W + 31u) * 4u, 0u, 0u, 0u, 0u));
                }
                free(pixels);
                qwi_snapshot_release(grown);
                qwi_snapshot_release(grown_gray);
            }

            /* 5. Re-saving a reopened snapshot is byte-identical: ids, order,
             * blocks and resource binding are stable through save/open/save. */
            CHECK_OK(qwi_save_ir(again, encoding, &saved_again));
            {
                uint8_t *again_bytes;
                size_t again_size = 0u;
                QwiBuffer *edited_saved_again = NULL;
                uint8_t *first_bytes;
                size_t first_size = 0u;

                again_bytes = qwi_test_buffer_copy(saved_again, &again_size);
                qwi_buffer_release(saved_again);
                CHECK_OK(qwi_save_ir(snapshot_edited, encoding, &edited_saved_again));
                first_bytes = qwi_test_buffer_copy(edited_saved_again, &first_size);
                qwi_buffer_release(edited_saved_again);
                CHECK(again_bytes != NULL && first_bytes != NULL);
                CHECK(again_size == first_size);
                if (again_bytes != NULL && first_bytes != NULL && again_size == first_size) {
                    CHECK(memcmp(again_bytes, first_bytes, again_size) == 0);
                }
                free(again_bytes);
                free(first_bytes);
            }
            qwi_snapshot_release(again);
            qwi_snapshot_release(snapshot_edited);
            qwi_snapshot_release(snapshot);
            qwi_project_release(reopened_edited);
            qwi_project_release(reopened);
            snapshot_edited = NULL;
            snapshot = NULL;
        }
    }

    qwi_snapshot_release(shared_snapshot);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void test_self_contained_via_file_removal(void)
{
    QwiContext *context = NULL;
    QwiProject *project;
    QwiSnapshot *snapshot = NULL;
    QwiBuffer *saved = NULL;
    uint8_t *bytes = NULL;
    size_t size = 0u;
    const char *path = "qwi_self_contained_tmp.qwir";
    uint8_t *from_file = NULL;
    size_t from_file_size = 0u;
    QwiProject *reopened = NULL;
    QwiSnapshot *reopened_snapshot = NULL;
    uint8_t *fixture;
    size_t fixture_size = 0u;

    CHECK_OK(qwi_context_create(NULL, &context));
    fixture = qwi_test_read_fixture("host-32x16.qwir", &fixture_size);
    CHECK(fixture != NULL);
    if (fixture != NULL) {
        CHECK_OK(qwi_open_ir(context, fixture, fixture_size, QWI_IR_TEXT, &project));
        free(fixture);
    }
    CHECK(project != NULL);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_snapshot(project, &snapshot));
    CHECK_OK(qwi_save_ir(snapshot, QWI_IR_TEXT, &saved));
    bytes = qwi_test_buffer_copy(saved, &size);
    CHECK(bytes != NULL && size > 0u);
    qwi_buffer_release(saved);

    /* The QWIR text embeds its payload; it has no path/file/include/code
     * references.  Check that the full red payload is literally present. */
    if (bytes != NULL) {
        char *text = (char *)malloc(size + 1u);
        CHECK(text != NULL);
        if (text != NULL) {
            memcpy(text, bytes, size);
            text[size] = '\0';
            CHECK(strstr(text, "block $b") != NULL);
            CHECK(strstr(text, "bytes = hex \"") != NULL);
            CHECK(strstr(text, "ff0000ff") != NULL);
            CHECK(strstr(text, "file:") == NULL);
            CHECK(strstr(text, "http:") == NULL);
            CHECK(strstr(text, "include") == NULL);
            CHECK(strstr(text, ".png") == NULL);
            free(text);
        }
        /* Write the document to a temporary file, read it back, delete it,
         * then open the in-memory bytes: only the bytes are the project. */
        CHECK(qwi_test_write_file(path, bytes, size));
        free(bytes);
        bytes = NULL;
        {
            FILE *file = fopen(path, "rb");
            long length;
            CHECK(file != NULL);
            if (file != NULL) {
                CHECK(fseek(file, 0, SEEK_END) == 0);
                length = ftell(file);
                CHECK(length > 0);
                rewind(file);
                from_file = (uint8_t *)malloc((size_t)length);
                CHECK(from_file != NULL);
                if (from_file != NULL) {
                    CHECK(fread(from_file, 1u, (size_t)length, file) == (size_t)length);
                    from_file_size = (size_t)length;
                }
                fclose(file);
            }
        }
        CHECK(remove(path) == 0);
    }
    if (from_file != NULL) {
        CHECK_OK(qwi_open_ir(context, from_file, from_file_size, QWI_IR_TEXT, &reopened));
        free(from_file);
    }
    CHECK(reopened != NULL);
    if (reopened != NULL) {
        CHECK_OK(qwi_snapshot(reopened, &reopened_snapshot));
        check_host_instances(reopened_snapshot, 1, "opened after source file removal");
        qwi_snapshot_release(reopened_snapshot);
        qwi_project_release(reopened);
    }
    qwi_snapshot_release(snapshot);
    qwi_project_release(project);
    qwi_context_release(context);
}

static void expect_ir_failure(QwiContext *context, const void *data, size_t size,
                              QwiIrEncoding encoding, QwiStatus expected_status,
                              QwiErrorCategory expected_category, const char *expected_detail,
                              const char *what)
{
    QwiProject *project = (QwiProject *)(uintptr_t)0x1;
    QwiStatus status = qwi_open_ir(context, (const uint8_t *)data, size, encoding, &project);
    QwiErrorInfo error;
    QwiStatus last = qwi_error_get(&error);

    if (status != expected_status || project != NULL || last != status ||
        error.status != status || error.category != expected_category ||
        (expected_detail != NULL && strcmp(error.detail, expected_detail) != 0)) {
        fprintf(stderr,
                "FAIL %s: open_ir -> %s (%d), project=%p, last=%s, cat=%s, detail='%s', "
                "message='%s'; expected %s (%d) cat=%s detail='%s'\n",
                what, qwi_status_name(status), (int)status, (void *)project,
                qwi_status_name(last), qwi_error_category_name(error.category), error.detail,
                error.message, qwi_status_name(expected_status), (int)expected_status,
                qwi_error_category_name(expected_category),
                expected_detail != NULL ? expected_detail : "(any)");
        qwi_test_failures++;
    }
    qwi_test_checks++;
    CHECK(strcmp(error.operation, "qwi_open_ir") == 0);
    CHECK(error.message != NULL && error.message[0] != '\0');
}

static void test_ir_rejections(void)
{
    QwiContext *context = NULL;
    QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
    QwiContext *limited = NULL;
    uint8_t *fixture;
    size_t fixture_size = 0u;

    CHECK_OK(qwi_context_create(NULL, &context));

    /* Unknown dialect: a foreign custom type is not registered -> missing
     * dialect, never a best-effort partial import. */
    {
        static const char *const foreign =
            "qwir 0.1;\n"
            "module image {\n"
            "  export @canvas;\n"
            "  @canvas : org.quirewise.pdf:Page@1 { width = 32px; height = 16px; }\n"
            "}\n";
        expect_ir_failure(context, foreign, strlen(foreign), QWI_IR_TEXT, QWI_E_UNSUPPORTED,
                          QWI_ERROR_MISSING_DIALECT, "ir.unknown_type", "foreign PDF dialect");
    }
    /* Malformed text syntax. */
    {
        static const char *const broken = "qwir 0.1; module image { @canvas : ";
        expect_ir_failure(context, broken, strlen(broken), QWI_IR_TEXT, QWI_E_CORRUPT,
                          QWI_ERROR_MALFORMED, "ir.corrupt", "broken syntax");
    }
    /* Wrong QWIR header version. */
    {
        static const char *const wrong_version = "qwir 9.9;\nmodule image { }\n";
        expect_ir_failure(context, wrong_version, strlen(wrong_version), QWI_IR_TEXT,
                          QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "ir.version",
                          "wrong QWIR version");
    }
    /* Empty / NULL / unknown encoding / bad enum. */
    {
        uint8_t byte = 0u;
        expect_ir_failure(context, &byte, 0u, QWI_IR_TEXT, QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                          "input.empty", "empty text input");
        expect_ir_failure(context, NULL, 12u, QWI_IR_TEXT, QWI_E_INVALID_ARGUMENT,
                          QWI_ERROR_INVALID_ARGUMENT, "argument.null", "NULL input");
        expect_ir_failure(context, &byte, 1u, (QwiIrEncoding)99, QWI_E_INVALID_ARGUMENT,
                          QWI_ERROR_INVALID_ARGUMENT, "argument.enum", "bad encoding enum");
        CHECK_ERROR(qwi_open_ir(context, &byte, 1u, QWI_IR_TEXT, NULL), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    }
    /* Two Canvas objects. */
    {
        static const char *const two_canvases =
            "qwir 0.1;\n"
            "module image {\n"
            "  export @canvas, @canvas2;\n"
            "  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n"
            "  @canvas2 : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n"
            "}\n";
        expect_ir_failure(context, two_canvases, strlen(two_canvases), QWI_IR_TEXT,
                          QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.canvas.count",
                          "two canvases");
    }
    /* No Canvas object. */
    {
        static const char *const no_canvas =
            "qwir 0.1;\n"
            "module image {\n"
            "  export @source;\n"
            "  @source : org.quirewise.image:Rgba8Image@1 {\n"
            "    width = 1px; height = 1px; rgba = hex \"ff0000ff\";\n"
            "  }\n"
            "}\n";
        expect_ir_failure(context, no_canvas, strlen(no_canvas), QWI_IR_TEXT, QWI_E_CORRUPT,
                          QWI_ERROR_MALFORMED, "ir.canvas.count", "missing canvas");
    }
    /* rgba length is not width * height * 4. */
    {
        static const char *const short_rgba =
            "qwir 0.1;\n"
            "module image {\n"
            "  export @canvas, @source;\n"
            "  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n"
            "  @source : org.quirewise.image:Rgba8Image@1 {\n"
            "    width = 1px; height = 1px; rgba = hex \"010203\";\n"
            "  }\n"
            "}\n";
        expect_ir_failure(context, short_rgba, strlen(short_rgba), QWI_IR_TEXT, QWI_E_CORRUPT,
                          QWI_ERROR_MALFORMED, "ir.rgba.length", "short rgba");
    }
    /* Placement extending outside the Canvas. */
    {
        static const char *const outside =
            "qwir 0.1;\n"
            "module image {\n"
            "  export @canvas, @source, @first;\n"
            "  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n"
            "  @source : org.quirewise.image:Rgba8Image@1 {\n"
            "    width = 2px; height = 2px;\n"
            "    rgba = hex \"0102030405060708090a0b0c0d0e0f10\";\n"
            "  }\n"
            "  @first : org.quirewise.image:Placement@1 {\n"
            "    canvas = @canvas; image = @source; x = 1px; y = 0px; order = 0;\n"
            "  }\n"
            "}\n";
        expect_ir_failure(context, outside, strlen(outside), QWI_IR_TEXT, QWI_E_CORRUPT,
                          QWI_ERROR_MALFORMED, "ir.placement.out_of_bounds",
                          "placement out of bounds");
    }
    /* Fractional pixel coordinate: never rounded. */
    {
        static const char *const fractional =
            "qwir 0.1;\n"
            "module image {\n"
            "  export @canvas, @source, @first;\n"
            "  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n"
            "  @source : org.quirewise.image:Rgba8Image@1 {\n"
            "    width = 1px; height = 1px; rgba = hex \"ff0000ff\";\n"
            "  }\n"
            "  @first : org.quirewise.image:Placement@1 {\n"
            "    canvas = @canvas; image = @source; x = 0.5px; y = 0px; order = 0;\n"
            "  }\n"
            "}\n";
        expect_ir_failure(context, fractional, strlen(fractional), QWI_IR_TEXT, QWI_E_CORRUPT,
                          QWI_ERROR_MALFORMED, "ir.placement.property",
                          "fractional placement coordinate");
    }
    /* Duplicate paint order. */
    {
        static const char *const duplicate_order =
            "qwir 0.1;\n"
            "module image {\n"
            "  export @canvas, @source, @first, @second;\n"
            "  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n"
            "  @source : org.quirewise.image:Rgba8Image@1 {\n"
            "    width = 1px; height = 1px; rgba = hex \"ff0000ff\";\n"
            "  }\n"
            "  @first : org.quirewise.image:Placement@1 {\n"
            "    canvas = @canvas; image = @source; x = 0px; y = 0px; order = 0;\n"
            "  }\n"
            "  @second : org.quirewise.image:Placement@1 {\n"
            "    canvas = @canvas; image = @source; x = 1px; y = 0px; order = 0;\n"
            "  }\n"
            "}\n";
        expect_ir_failure(context, duplicate_order, strlen(duplicate_order), QWI_IR_TEXT,
                          QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.order.duplicate",
                          "duplicate order");
    }
    /* Duplicate symbol across modules. */
    {
        static const char *const duplicate_symbol =
            "qwir 0.1;\n"
            "module image {\n"
            "  export @canvas, @source, @first;\n"
            "  @canvas : org.quirewise.image:Canvas@1 { width = 2px; height = 2px; }\n"
            "  @source : org.quirewise.image:Rgba8Image@1 {\n"
            "    width = 1px; height = 1px; rgba = hex \"ff0000ff\";\n"
            "  }\n"
            "  @first : org.quirewise.image:Placement@1 {\n"
            "    canvas = @canvas; image = @source; x = 0px; y = 0px; order = 0;\n"
            "  }\n"
            "}\n"
            "module other {\n"
            "  import m = \"image\";\n"
            "  export @first;\n"
            "  @first : org.quirewise.image:Placement@1 {\n"
            "    canvas = m:@canvas; image = m:@source; x = 1px; y = 0px; order = 1;\n"
            "  }\n"
            "}\n";
        expect_ir_failure(context, duplicate_symbol, strlen(duplicate_symbol), QWI_IR_TEXT,
                          QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.symbol.duplicate",
                          "duplicate symbol across modules");
    }
    /* Wrong value type in a known property fails at IR decode: malformed. */
    {
        static const char *const wrong_kind =
            "qwir 0.1;\n"
            "module image {\n"
            "  export @canvas;\n"
            "  @canvas : org.quirewise.image:Canvas@1 { width = 32; height = 16px; }\n"
            "}\n";
        expect_ir_failure(context, wrong_kind, strlen(wrong_kind), QWI_IR_TEXT, QWI_E_CORRUPT,
                          QWI_ERROR_MALFORMED, "ir.corrupt", "int where Pixels required");
    }
    /* Garbage binary input and a truncated QWB document. */
    {
        static const uint8_t garbage[24] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
                                             0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b,
                                             0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11,
                                             0x12, 0x13, 0x14, 0x15, 0x16, 0x17 };
        expect_ir_failure(context, garbage, sizeof(garbage), QWI_IR_BINARY, QWI_E_CORRUPT,
                          QWI_ERROR_MALFORMED, NULL, "garbage binary");
    }
    /* Build a valid binary document, then truncate it and corrupt it. */
    {
        QwiProject *project = create_sdk_host_fixture(context);
        QwiSnapshot *snapshot = NULL;
        QwiBuffer *binary = NULL;
        uint8_t *bytes;
        size_t size = 251u;
        if (project != NULL) {
            CHECK_OK(qwi_snapshot(project, &snapshot));
            CHECK_OK(qwi_save_ir(snapshot, QWI_IR_BINARY, &binary));
            bytes = qwi_test_buffer_copy(binary, &size);
            qwi_buffer_release(binary);
            CHECK(bytes != NULL && size > 60u);
            if (bytes != NULL) {
                expect_ir_failure(context, bytes, size - 20u, QWI_IR_BINARY, QWI_E_CORRUPT,
                                  QWI_ERROR_MALFORMED, NULL, "truncated QWB");
                bytes[4] ^= 0xFFu; /* break the required capability/version field */
                expect_ir_failure(context, bytes, size, QWI_IR_BINARY, QWI_E_CORRUPT,
                                  QWI_ERROR_MALFORMED, NULL, "corrupted QWB header");
                free(bytes);
            }
            qwi_snapshot_release(snapshot);
            qwi_project_release(project);
        }
    }

    /* Configured limits on IR input: dimension and input length. */
    options.max_dimension = 8u;
    CHECK_OK(qwi_context_create(&options, &limited));
    fixture = qwi_test_read_fixture("host-32x16.qwir", &fixture_size);
    CHECK(fixture != NULL);
    if (fixture != NULL) {
        expect_ir_failure(limited, fixture, fixture_size, QWI_IR_TEXT, QWI_E_LIMIT,
                          QWI_ERROR_TOO_LARGE, "limit.dimension", "host text over max_dimension");
        free(fixture);
    }
    qwi_context_release(limited);

    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.max_encoded_bytes = 64u;
    CHECK_OK(qwi_context_create(&options, &limited));
    fixture = qwi_test_read_fixture("host-32x16.qwir", &fixture_size);
    if (fixture != NULL) {
        expect_ir_failure(limited, fixture, fixture_size, QWI_IR_TEXT, QWI_E_LIMIT,
                          QWI_ERROR_TOO_LARGE, "input.too_large", "host text over max bytes");
        free(fixture);
    }
    qwi_context_release(limited);

    /* Unknown output encoding enum and NULL out for save. */
    {
        QwiProject *project = create_sdk_host_fixture(context);
        QwiSnapshot *snapshot = NULL;
        QwiBuffer *out = (QwiBuffer *)(uintptr_t)0x1;

        if (project != NULL) {
            CHECK_OK(qwi_snapshot(project, &snapshot));
            CHECK_ERROR(qwi_save_ir(snapshot, (QwiIrEncoding)77, &out), QWI_E_INVALID_ARGUMENT,
                        QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
            CHECK(out == NULL);
            CHECK_ERROR(qwi_save_ir(snapshot, QWI_IR_TEXT, NULL), QWI_E_INVALID_ARGUMENT,
                        QWI_ERROR_INVALID_ARGUMENT, "argument.null");
            CHECK_ERROR(qwi_save_ir(NULL, QWI_IR_TEXT, &out), QWI_E_INVALID_ARGUMENT,
                        QWI_ERROR_INVALID_ARGUMENT, "argument.null");
            CHECK(out == NULL);
            qwi_snapshot_release(snapshot);
            qwi_project_release(project);
        }
    }
    qwi_context_release(context);
}

int main(void)
{
    test_host_text_fixture_matches_sdk_creation();
    test_save_reopen_preserves_sharing_then_further_edits();
    test_self_contained_via_file_removal();
    test_ir_rejections();
    TEST_MAIN_REPORT("qwi_ir_test");
}
