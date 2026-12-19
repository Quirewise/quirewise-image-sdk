/*
 * Quirewise Image SDK - M3 canvas transforms: qwi_crop, qwi_rotate,
 * qwi_scale.  Exact edge/sampling rules, sharing, immutability of older
 * snapshots, undo composition, limits, overflow-safe validation and
 * no-mutation-on-failure.
 */
#include "test_util.h"

#include <limits.h>

/* Deterministic patterned raster.  opaque != 0 -> all A = 255; otherwise
 * alpha varies in 90..255 so byte-exact movement of alpha is exercised. */
static uint8_t *make_raster(uint32_t width, uint32_t height, int opaque)
{
    uint8_t *rgba = (uint8_t *)malloc((size_t)width * (size_t)height * 4u);
    uint32_t x, y;

    if (rgba == NULL) {
        return NULL;
    }
    for (y = 0u; y < height; y++) {
        for (x = 0u; x < width; x++) {
            size_t i = ((size_t)y * (size_t)width + (size_t)x) * 4u;
            rgba[i + 0u] = (uint8_t)((x * 53u + y * 29u + 17u) & 255u);
            rgba[i + 1u] = (uint8_t)((x * 11u + y * 71u + 43u) & 255u);
            rgba[i + 2u] = (uint8_t)((x * 37u + y * 13u + 91u) & 255u);
            rgba[i + 3u] = opaque ? 255u : (uint8_t)(90u + ((x * 41u + y * 67u) % 166u));
        }
    }
    return rgba;
}

static void fill_solid(uint8_t *rgba, uint32_t width, uint32_t height, uint8_t r, uint8_t g,
                       uint8_t b, uint8_t a)
{
    size_t i, count = (size_t)width * (size_t)height;
    for (i = 0u; i < count; i++) {
        rgba[i * 4u + 0u] = r;
        rgba[i * 4u + 1u] = g;
        rgba[i * 4u + 2u] = b;
        rgba[i * 4u + 3u] = a;
    }
}

static QwiContext *create_context(const QwiContextOptions *options)
{
    QwiContext *context = NULL;
    CHECK_OK(qwi_context_create(options, &context));
    return context;
}

static QwiProject *project_from_rgba_taken(QwiContext *context, uint32_t width, uint32_t height,
                                           uint8_t *rgba)
{
    QwiProject *project = NULL;
    /* qwi_from_rgba copies its input; the caller keeps `rgba` (often used as
     * the expected pixel buffer) and frees it at the end of the test. */
    CHECK_OK(qwi_from_rgba(context, width, height, rgba, (size_t)width * height * 4u, &project));
    CHECK(project != NULL);
    return project;
}

static QwiSnapshot *take_snapshot(QwiProject *project)
{
    QwiSnapshot *snapshot = NULL;
    CHECK_OK(qwi_snapshot(project, &snapshot));
    CHECK(snapshot != NULL);
    return snapshot;
}

static uint8_t *render_checked(QwiSnapshot *snapshot, uint32_t expected_width,
                               uint32_t expected_height)
{
    uint32_t width = 0u, height = 0u;
    size_t size = 0u;
    uint8_t *rgba = qwi_test_render_copy(snapshot, &width, &height, &size);

    CHECK(rgba != NULL);
    CHECK(width == expected_width && height == expected_height);
    CHECK(size == (size_t)expected_width * (size_t)expected_height * 4u);
    return rgba;
}

static void expect_bytes(const uint8_t *actual, const uint8_t *expected, size_t size,
                         const char *label)
{
    int equal = actual != NULL && expected != NULL && memcmp(actual, expected, size) == 0;
    if (!equal && actual != NULL && expected != NULL) {
        size_t i;
        for (i = 0u; i < size; i++) {
            if (actual[i] != expected[i]) {
                fprintf(stderr, "  %s: first difference at byte %llu: got %u expected %u\n",
                        label, (unsigned long long)i, (unsigned)actual[i],
                        (unsigned)expected[i]);
                break;
            }
        }
    }
    CHECK(equal);
}

typedef struct ExpectedInstance {
    const char *id;
    const char *resource;
    int64_t x;
    int64_t y;
    int64_t order;
} ExpectedInstance;

static void expect_instances(QwiSnapshot *snapshot, const ExpectedInstance *expected,
                             size_t expected_count, const char *label)
{
    size_t count = 0u;
    QwiInstanceInfo *instances = qwi_test_instances(snapshot, &count);
    size_t i;

    CHECK(instances != NULL);
    CHECK(count == expected_count);
    if (instances == NULL || count != expected_count) {
        free(instances);
        return;
    }
    for (i = 0u; i < count; i++) {
        int ok = strcmp(instances[i].id, expected[i].id) == 0 &&
                 strcmp(instances[i].resource, expected[i].resource) == 0 &&
                 instances[i].x == expected[i].x && instances[i].y == expected[i].y &&
                 instances[i].order == expected[i].order;
        if (!ok) {
            fprintf(stderr,
                    "  %s: instance %llu is (%s -> %s at %lld,%lld order %lld); expected "
                    "(%s -> %s at %lld,%lld order %lld)\n",
                    label, (unsigned long long)i, instances[i].id, instances[i].resource,
                    (long long)instances[i].x, (long long)instances[i].y,
                    (long long)instances[i].order, expected[i].id, expected[i].resource,
                    (long long)expected[i].x, (long long)expected[i].y,
                    (long long)expected[i].order);
        }
        CHECK(ok);
    }
    free(instances);
}

static void paint_tile(uint8_t *canvas, uint32_t canvas_width, const uint8_t *tile,
                       uint32_t tile_width, uint32_t tile_height, uint32_t ox, uint32_t oy)
{
    uint32_t row;
    for (row = 0u; row < tile_height; row++) {
        memcpy(canvas + (((size_t)oy + row) * canvas_width + ox) * 4u,
               tile + (size_t)row * tile_width * 4u, (size_t)tile_width * 4u);
    }
}

static uint8_t *render_opaque_or_die(QwiSnapshot *snapshot, uint32_t width, uint32_t height)
{
    return render_checked(snapshot, width, height);
}

/* ------------------------------------------------------------------------- */
/* Crop                                                                      */
/* ------------------------------------------------------------------------- */

static void test_crop_clip_shared_and_kept(void)
{
    QwiContext *context = create_context(NULL);
    uint32_t pw = 4u, ph = 3u;
    uint8_t *p = make_raster(pw, ph, 1);
    QwiProject *project;
    QwiSnapshot *s0, *s1, *s2;
    uint8_t *r0, *r1, *r2, expected[8 * 3 * 4];

    if (context == NULL || p == NULL) {
        return;
    }
    project = project_from_rgba_taken(context, pw, ph, p);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    s0 = take_snapshot(project);
    r0 = render_opaque_or_die(s0, 4u, 3u);
    expect_bytes(r0, p, 48u, "initial render");

    CHECK_OK(qwi_duplicate(project, "first", 4, 0, NULL));
    s1 = take_snapshot(project);
    r1 = render_opaque_or_die(s1, 8u, 3u);
    paint_tile(expected, 8u, p, 4u, 3u, 0u, 0u);
    paint_tile(expected, 8u, p, 4u, 3u, 4u, 0u);
    expect_bytes(r1, expected, sizeof(expected), "shared two-tile render");

    /* Crop x=[2,6): both placements straddle an edge -> each is clipped to a
     * new resource holding a different 2x3 sub-rectangle of the shared
     * source (left [2..4) for "first", right [4..6) = old local [0..2) for
     * "second"); the two results are distinct new resources. */
    CHECK_OK(qwi_crop(project, 2, 0, 4, 3));
    s2 = take_snapshot(project);
    {
        ExpectedInstance expected_instances[2] = {
            { "first", "source-crop-2-0-2-3", 0, 0, 0 },
            { "second", "source-crop-0-0-2-3", 2, 0, 1 },
        };
        uint8_t crop_expected[4 * 3 * 4];
        uint32_t row, column;

        expect_instances(s2, expected_instances, 2u, "clipped crop");
        for (row = 0u; row < 3u; row++) {
            for (column = 0u; column < 4u; column++) {
                uint32_t old_x = column + 2u;
                memcpy(crop_expected + ((size_t)row * 4u + column) * 4u,
                       ((old_x < 4u) ? p : p + 0) + ((size_t)row * 4u + (old_x % 4u)) * 4u, 4u);
            }
        }
        /* The expression above maps old canvas x=2,3 -> p[2],p[3]; x=4,5 ->
         * second tile's local 0,1 which equals p[0],p[1]. */
        r2 = render_opaque_or_die(s2, 4u, 3u);
        expect_bytes(r2, crop_expected, sizeof(crop_expected), "clipped crop render");
        free(r2);
    }
    {
        QwiSnapshotDiagnostics d = { 0 };
        CHECK_OK(qwi_snapshot_diagnostics(s2, &d));
        CHECK(d.source_format == (uint32_t)QWI_SOURCE_RGBA8);
        CHECK(d.flags == QWI_SNAPSHOT_INFO_OPAQUE);
    }

    /* Older snapshots are untouched (old resources still intact). */
    {
        uint8_t *check0 = render_checked(s0, 4u, 3u);
        uint8_t *check1 = render_checked(s1, 8u, 3u);
        expect_bytes(check0, r0, 48u, "s0 after crop");
        expect_bytes(check1, r1, sizeof(expected), "s1 after crop");
        free(check0);
        free(check1);
    }

    /* Undo restores sharing and geometry of s1. */
    CHECK_OK(qwi_undo(project));
    {
        QwiSnapshot *undone = take_snapshot(project);
        ExpectedInstance expected_instances[2] = {
            { "first", "source", 0, 0, 0 },
            { "second", "source", 4, 0, 1 },
        };
        uint8_t *check = render_checked(undone, 8u, 3u);
        expect_instances(undone, expected_instances, 2u, "undo of crop");
        expect_bytes(check, expected, sizeof(expected), "undo of crop render");
        free(check);
        qwi_snapshot_release(undone);
    }
    CHECK_OK(qwi_crop(project, 0, 0, 4, 3));
    {
        QwiSnapshot *kept = take_snapshot(project);
        ExpectedInstance expected_instances[1] = { { "first", "source", 0, 0, 0 } };
        uint8_t *check = render_checked(kept, 4u, 3u);
        expect_instances(kept, expected_instances, 1u, "crop keeping first only");
        expect_bytes(check, p, 48u, "crop keeping first render");
        free(check);
        qwi_snapshot_release(kept);
    }
    CHECK_OK(qwi_undo(project));
    {
        QwiSnapshot *again = take_snapshot(project);
        uint8_t *check = render_opaque_or_die(again, 8u, 3u);
        expect_bytes(check, expected, sizeof(expected), "undo after partial crop");
        free(check);
        qwi_snapshot_release(again);
    }

    free(r0);
    free(r1);
    qwi_snapshot_release(s0);
    qwi_snapshot_release(s1);
    qwi_snapshot_release(s2);
    qwi_project_release(project);
    free(p);
    qwi_context_release(context);
}

static void test_crop_identical_clip_shares_and_empty_crop(void)
{
    QwiContext *context = create_context(NULL);
    uint8_t tile[2 * 2 * 4];
    QwiProject *project;
    QwiSnapshot *before;

    if (context == NULL) {
        return;
    }
    fill_solid(tile, 2u, 2u, 0u, 0u, 0u, 0u);
    memcpy(tile + 0u, (uint8_t[]){ 10, 20, 30, 255 }, 4u);
    memcpy(tile + 4u, (uint8_t[]){ 40, 50, 60, 255 }, 4u);
    memcpy(tile + 8u, (uint8_t[]){ 70, 80, 90, 255 }, 4u);
    memcpy(tile + 12u, (uint8_t[]){ 100, 110, 120, 255 }, 4u);

    {
        uint8_t *copy = (uint8_t *)malloc(16u);
        memcpy(copy, tile, 16u);
        CHECK_OK(qwi_from_rgba(context, 2u, 2u, copy, 16u, &project));
        free(copy);
    }
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_duplicate(project, "first", 0, 0, NULL)); /* overlapping clone, shares "source" */
    before = take_snapshot(project);
    CHECK_OK(qwi_crop(project, 0, 0, 1, 1));
    {
        QwiSnapshot *cropped = take_snapshot(project);
        ExpectedInstance expected_instances[2] = {
            { "first", "source-crop-0-0-1-1", 0, 0, 0 },
            { "second", "source-crop-0-0-1-1", 0, 0, 1 },
        };
        uint8_t *check = render_checked(cropped, 1u, 1u);
        expect_instances(cropped, expected_instances, 2u, "identical clip shares one resource");
        expect_bytes(check, tile, 4u, "identical clip render");
        free(check);
        qwi_snapshot_release(cropped);
    }
    /* Old overlapping snapshot still 2x2 with both shared on "source". */
    {
        uint8_t *check = render_checked(before, 2u, 2u);
        expect_bytes(check, tile, 16u, "overlapping snapshot after crop");
        free(check);
    }
    qwi_snapshot_release(before);
    qwi_project_release(project);

    /* Gap + empty crop: 2x1 opaque at (0,0) and (4,0) on a 6x1 canvas leaves
     * columns 2..3 uncovered.  Cropping the gap yields an empty transparent
     * project; it renders transparent, is not opaque, cannot be JPEG-encoded,
     * and still saves/reopens as IR with zero instances. */
    {
        uint8_t two[2 * 1 * 4] = { 11, 22, 33, 255, 44, 55, 66, 255 };
        uint8_t expected6[6 * 4];
        uint8_t zeros[1 * 2 * 4] = { 0 };
        project = NULL;
        CHECK_OK(qwi_from_rgba(context, 2u, 1u, two, sizeof(two), &project));
        if (project != NULL) {
            QwiSnapshot *s, *empty;
            QwiSnapshotDiagnostics d = { 0 };
            uint8_t *check;
            QwiBuffer *out;
            CHECK_OK(qwi_duplicate(project, "first", 4, 0, NULL));
            s = take_snapshot(project);
            memset(expected6, 0, sizeof(expected6));
            memcpy(expected6 + 0u, two, 8u);
            memcpy(expected6 + 16u, two, 8u);
            check = render_opaque_or_die(s, 6u, 1u);
            expect_bytes(check, expected6, sizeof(expected6), "gapped render");
            free(check);
            CHECK_OK(qwi_snapshot_diagnostics(s, &d));
            CHECK(d.flags == 0u); /* uncovered transparent pixels -> not opaque */

            CHECK_OK(qwi_crop(project, 2, 0, 2, 1));
            empty = take_snapshot(project);
            {
                size_t count = 1u;
                QwiInstanceInfo instances[2];
                CHECK_OK(qwi_list_instances(empty, instances, 2u, &count));
                CHECK(count == 0u);
            }
            check = render_checked(empty, 2u, 1u);
            expect_bytes(check, zeros, sizeof(zeros), "empty crop render");
            free(check);
            CHECK_OK(qwi_snapshot_diagnostics(empty, &d));
            CHECK(d.flags == 0u);
            CHECK(d.source_format == (uint32_t)QWI_SOURCE_RGBA8);

            out = (QwiBuffer *)(uintptr_t)1u;
            CHECK_ERROR(qwi_encode(empty, QWI_OUTPUT_JPEG, &out), QWI_E_FIDELITY,
                        QWI_ERROR_FIDELITY_LOSS, "encode.jpeg.alpha_not_opaque");
            CHECK(out == NULL);
            out = NULL;
            CHECK_OK(qwi_encode(empty, QWI_OUTPUT_PNG, &out));
            CHECK(out != NULL);
            if (out != NULL) {
                qwi_buffer_release(out);
            }

            /* Empty project still saves and reopens. */
            {
                const QwiIrEncoding encodings[2] = { QWI_IR_TEXT, QWI_IR_BINARY };
                int k;
                for (k = 0; k < 2; k++) {
                    QwiBuffer *ir = NULL;
                    size_t size = 0u;
                    uint8_t *bytes;
                    QwiProject *reopened = NULL;
                    CHECK_OK(qwi_save_ir(empty, encodings[k], &ir));
                    CHECK(ir != NULL);
                    if (ir == NULL) {
                        continue;
                    }
                    bytes = qwi_test_buffer_copy(ir, &size);
                    qwi_buffer_release(ir);
                    CHECK(bytes != NULL && size > 0u);
                    if (bytes != NULL) {
                        CHECK_OK(qwi_open_ir(context, bytes, size, encodings[k], &reopened));
                        free(bytes);
                    }
                    CHECK(reopened != NULL);
                    if (reopened != NULL) {
                        QwiSnapshot *rs = take_snapshot(reopened);
                        QwiSnapshotDiagnostics rd = { 0 };
                        uint8_t *rcheck = render_checked(rs, 2u, 1u);
                        expect_bytes(rcheck, zeros, sizeof(zeros), "reopened empty render");
                        free(rcheck);
                        CHECK_OK(qwi_snapshot_diagnostics(rs, &rd));
                        CHECK(rd.flags == 0u);
                        CHECK(rd.source_format == (uint32_t)QWI_SOURCE_IR_TEXT + (uint32_t)k);
                        qwi_snapshot_release(rs);
                        qwi_project_release(reopened);
                    }
                }
            }

            qwi_snapshot_release(empty);
            qwi_snapshot_release(s);
            CHECK_OK(qwi_undo(project));
            s = take_snapshot(project);
            {
                ExpectedInstance expected_instances[2] = {
                    { "first", "source", 0, 0, 0 },
                    { "second", "source", 4, 0, 1 },
                };
                expect_instances(s, expected_instances, 2u, "undo of empty crop");
                check = render_opaque_or_die(s, 6u, 1u);
                expect_bytes(check, expected6, sizeof(expected6), "undo of empty crop render");
                free(check);
            }
            qwi_snapshot_release(s);
            qwi_project_release(project);
        }
    }
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* Rotate                                                                    */
/* ------------------------------------------------------------------------- */

static void test_rotate_directions_exact(void)
{
    QwiContext *context = create_context(NULL);
    uint32_t w = 3u, h = 2u;
    uint8_t *p = make_raster(w, h, 0); /* varied alpha, byte-exact movement */
    QwiProject *project;
    QwiSnapshot *s0, *s1, *s2;
    uint32_t nx, ny;

    if (context == NULL || p == NULL) {
        return;
    }
    project = project_from_rgba_taken(context, w, h, p);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    s0 = take_snapshot(project);

    /* 90 CW: new(nx, ny) = old(x = ny, y = h - 1 - nx); canvas 2x3. */
    CHECK_OK(qwi_rotate(project, 1u));
    s1 = take_snapshot(project);
    {
        uint8_t expected[2 * 3 * 4];
        for (ny = 0u; ny < 3u; ny++) {
            for (nx = 0u; nx < 2u; nx++) {
                uint32_t ox = ny;
                uint32_t oy = h - 1u - nx;
                memcpy(expected + ((size_t)ny * 2u + nx) * 4u,
                       p + ((size_t)oy * w + ox) * 4u, 4u);
            }
        }
        uint8_t *check = render_opaque_or_die(s1, 2u, 3u);
        ExpectedInstance expected_instances[1] = { { "first", "source", 0, 0, 0 } };
        expect_instances(s1, expected_instances, 1u, "rotate 90 instance");
        expect_bytes(check, expected, sizeof(expected), "rotate 90 render");
        free(check);
    }

    /* Another 90 CW = 180: new(nx, ny) = old(w - 1 - nx, h - 1 - ny); 3x2. */
    CHECK_OK(qwi_rotate(project, 1u));
    s2 = take_snapshot(project);
    {
        uint8_t expected[3 * 2 * 4];
        for (ny = 0u; ny < 2u; ny++) {
            for (nx = 0u; nx < 3u; nx++) {
                uint32_t ox = w - 1u - nx;
                uint32_t oy = h - 1u - ny;
                memcpy(expected + ((size_t)ny * 3u + nx) * 4u,
                       p + ((size_t)oy * w + ox) * 4u, 4u);
            }
        }
        uint8_t *check = render_opaque_or_die(s2, 3u, 2u);
        ExpectedInstance expected_instances[1] = { { "first", "source", 0, 0, 0 } };
        expect_instances(s2, expected_instances, 1u, "rotate 180 instance");
        expect_bytes(check, expected, sizeof(expected), "rotate 180 render");
        free(check);
    }

    /* Older snapshots unchanged by both rotations. */
    {
        uint8_t *c0 = render_checked(s0, 3u, 2u);
        uint8_t *c1 = render_checked(s1, 2u, 3u);
        expect_bytes(c0, p, 24u, "s0 after two rotations");
        {
            uint8_t expected[2 * 3 * 4];
            for (ny = 0u; ny < 3u; ny++) {
                for (nx = 0u; nx < 2u; nx++) {
                    memcpy(expected + ((size_t)ny * 2u + nx) * 4u,
                           p + ((size_t)(h - 1u - nx) * w + ny) * 4u, 4u);
                }
            }
            expect_bytes(c1, expected, sizeof(expected), "s1 after second rotation");
        }
        free(c0);
        free(c1);
    }
    CHECK_OK(qwi_undo(project));
    CHECK_OK(qwi_undo(project));
    {
        QwiSnapshot *back = take_snapshot(project);
        uint8_t *check = render_opaque_or_die(back, 3u, 2u);
        expect_bytes(check, p, 24u, "undo both rotations");
        free(check);
        qwi_snapshot_release(back);
    }
    CHECK_ERROR(qwi_undo(project), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");

    qwi_snapshot_release(s0);
    qwi_snapshot_release(s1);
    qwi_snapshot_release(s2);
    qwi_project_release(project);
    free(p);

    /* 270 CW (3 quarter-turns): new(nx, ny) = old(x = w - 1 - ny, y = nx). */
    p = make_raster(w, h, 0);
    if (p != NULL) {
        project = project_from_rgba_taken(context, w, h, p);
        if (project != NULL) {
            CHECK_OK(qwi_rotate(project, 3u));
            {
                QwiSnapshot *s3 = take_snapshot(project);
                uint8_t expected[2 * 3 * 4];
                uint8_t *check;
                for (ny = 0u; ny < 3u; ny++) {
                    for (nx = 0u; nx < 2u; nx++) {
                        uint32_t ox = w - 1u - ny;
                        uint32_t oy = nx;
                        memcpy(expected + ((size_t)ny * 2u + nx) * 4u,
                               p + ((size_t)oy * w + ox) * 4u, 4u);
                    }
                }
                check = render_opaque_or_die(s3, 2u, 3u);
                expect_bytes(check, expected, sizeof(expected), "rotate 270 render");
                free(check);
                qwi_snapshot_release(s3);
            }
            qwi_project_release(project);
        }
    }
    free(p);
    qwi_context_release(context);
}

static void test_rotate_shared_placements(void)
{
    QwiContext *context = create_context(NULL);
    uint8_t *tile = make_raster(2u, 2u, 1);
    QwiProject *project;
    QwiSnapshot *before, *after;
    uint32_t nx, ny;

    if (context == NULL || tile == NULL) {
        return;
    }
    project = project_from_rgba_taken(context, 2u, 2u, tile);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_duplicate(project, "first", 2, 1, NULL)); /* canvas 4x3, shared "source" */
    before = take_snapshot(project);
    CHECK_OK(qwi_rotate(project, 1u));
    after = take_snapshot(project);
    {
        uint8_t expected[3 * 4 * 4];
        uint8_t rotated[2 * 2 * 4]; /* 2x2 tile rotated 90 CW stays 2x2 */
        ExpectedInstance expected_instances[2] = {
            { "first", "source", 1, 0, 0 },
            { "second", "source", 0, 2, 1 },
        };
        uint8_t *check;

        memset(expected, 0, sizeof(expected));
        for (ny = 0u; ny < 2u; ny++) {
            for (nx = 0u; nx < 2u; nx++) {
                memcpy(rotated + ((size_t)ny * 2u + nx) * 4u,
                       tile + ((size_t)(1u - nx) * 2u + ny) * 4u, 4u);
            }
        }
        expect_instances(after, expected_instances, 2u, "rotated shared placements");
        /* First -> 2x2 at (1,0); second -> 2x2 at (0,2); the remaining canvas
         * pixels stay transparent black. */
        paint_tile(expected, 3u, rotated, 2u, 2u, 1u, 0u);
        paint_tile(expected, 3u, rotated, 2u, 2u, 0u, 2u);
        check = render_opaque_or_die(after, 3u, 4u);
        expect_bytes(check, expected, sizeof(expected), "rotated shared render");
        free(check);
    }
    /* The pre-rotation snapshot keeps the original 4x3 two-tile layout. */
    {
        uint8_t expected_before[4 * 3 * 4];
        uint8_t *check;
        memset(expected_before, 0, sizeof(expected_before));
        paint_tile(expected_before, 4u, tile, 2u, 2u, 0u, 0u);
        paint_tile(expected_before, 4u, tile, 2u, 2u, 2u, 1u);
        check = render_opaque_or_die(before, 4u, 3u);
        expect_bytes(check, expected_before, sizeof(expected_before),
                     "pre-rotation shared snapshot");
        free(check);
    }
    qwi_snapshot_release(before);
    qwi_snapshot_release(after);
    qwi_project_release(project);
    free(tile);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* Scale                                                                     */
/* ------------------------------------------------------------------------- */

static void test_scale_integer_and_downscale_exact(void)
{
    QwiContext *context = create_context(NULL);
    uint32_t nx, ny;

    if (context == NULL) {
        return;
    }
    /* 2x upscale of 2x2: every source pixel becomes a 2x2 block. */
    {
        uint8_t *p = make_raster(2u, 2u, 0);
        QwiProject *project = project_from_rgba_taken(context, 2u, 2u, p);
        if (project != NULL) {
            QwiSnapshot *s0 = take_snapshot(project);
            CHECK_OK(qwi_scale(project, 2u, 1u));
            {
                QwiSnapshot *s1 = take_snapshot(project);
                uint8_t expected[4 * 4 * 4];
                uint8_t *check;
                ExpectedInstance expected_instances[1] = { { "first", "source", 0, 0, 0 } };
                for (ny = 0u; ny < 4u; ny++) {
                    for (nx = 0u; nx < 4u; nx++) {
                        memcpy(expected + ((size_t)ny * 4u + nx) * 4u,
                               p + ((size_t)(ny / 2u) * 2u + (nx / 2u)) * 4u, 4u);
                    }
                }
                expect_instances(s1, expected_instances, 1u, "scale 2x instance");
                check = render_opaque_or_die(s1, 4u, 4u);
                expect_bytes(check, expected, sizeof(expected), "scale 2x render");
                free(check);
                {
                    uint8_t *old = render_checked(s0, 2u, 2u);
                    expect_bytes(old, p, 16u, "pre-scale snapshot");
                    free(old);
                }
                qwi_snapshot_release(s1);
            }
            CHECK_OK(qwi_undo(project));
            {
                QwiSnapshot *back = take_snapshot(project);
                uint8_t *check = render_opaque_or_die(back, 2u, 2u);
                expect_bytes(check, p, 16u, "undo scale 2x");
                free(check);
                qwi_snapshot_release(back);
            }
            qwi_snapshot_release(s0);
            qwi_project_release(project);
            free(p);
        }
    }

    /* 1/2 downscale of 4x4: centre sampling picks source indices 1 and 3. */
    {
        uint8_t *p = make_raster(4u, 4u, 0);
        QwiProject *project = project_from_rgba_taken(context, 4u, 4u, p);
        if (project != NULL) {
            CHECK_OK(qwi_scale(project, 1u, 2u));
            {
                QwiSnapshot *s = take_snapshot(project);
                uint8_t expected[2 * 2 * 4];
                uint8_t *check;
                for (ny = 0u; ny < 2u; ny++) {
                    for (nx = 0u; nx < 2u; nx++) {
                        memcpy(expected + ((size_t)ny * 2u + nx) * 4u,
                               p + ((size_t)(2u * ny + 1u) * 4u + (2u * nx + 1u)) * 4u, 4u);
                    }
                }
                check = render_opaque_or_die(s, 2u, 2u);
                expect_bytes(check, expected, sizeof(expected), "scale 1/2 render");
                free(check);
                qwi_snapshot_release(s);
            }
            qwi_project_release(project);
            free(p);
        }
    }

    /* 1/4 of a 16x1 gradient: width 4, height max(1, round(0.25)) = 1;
     * destination pixels sample source 2, 6, 10, 14. */
    {
        uint8_t p[16 * 4];
        QwiProject *project = NULL;
        uint32_t i;
        for (i = 0u; i < 16u; i++) {
            p[i * 4u + 0u] = (uint8_t)(i * 16u);
            p[i * 4u + 1u] = (uint8_t)(255u - i * 16u);
            p[i * 4u + 2u] = (uint8_t)(i * 7u);
            p[i * 4u + 3u] = 255u;
        }
        CHECK_OK(qwi_from_rgba(context, 16u, 1u, p, sizeof(p), &project));
        if (project != NULL) {
            uint8_t expected[4 * 4];
            uint8_t *check;
            static const uint32_t samples[4] = { 2u, 6u, 10u, 14u };
            for (i = 0u; i < 4u; i++) {
                memcpy(expected + i * 4u, p + samples[i] * 4u, 4u);
            }
            CHECK_OK(qwi_scale(project, 1u, 4u));
            {
                QwiSnapshot *s = take_snapshot(project);
                check = render_opaque_or_die(s, 4u, 1u);
                expect_bytes(check, expected, sizeof(expected), "scale 1/4 gradient render");
                free(check);
                qwi_snapshot_release(s);
            }
            qwi_project_release(project);
        }
    }
    qwi_context_release(context);
}

static void test_scale_rational_and_clamp(void)
{
    QwiContext *context = create_context(NULL);
    uint8_t *p = make_raster(3u, 3u, 1);
    QwiProject *project;
    uint32_t nx, ny;
    static const uint32_t samples[5] = { 0u, 1u, 1u, 2u, 2u };

    if (context == NULL || p == NULL) {
        return;
    }
    project = project_from_rgba_taken(context, 3u, 3u, p);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_duplicate(project, "first", 3, 0, NULL)); /* canvas 6x3 */
    /* 6x3 * 3/2 -> 9x5; resources 3x3 -> 5x5.  "second" x=3 maps to
     * round(4.5)=5, then 5+5 > 9 clamps to 4. */
    CHECK_OK(qwi_scale(project, 3u, 2u));
    {
        QwiSnapshot *s = take_snapshot(project);
        uint8_t expected[9 * 5 * 4];
        uint8_t *check;
        uint8_t tile[5 * 5 * 4];
        ExpectedInstance expected_instances[2] = {
            { "first", "source", 0, 0, 0 },
            { "second", "source", 4, 0, 1 },
        };
        for (ny = 0u; ny < 5u; ny++) {
            for (nx = 0u; nx < 5u; nx++) {
                memcpy(tile + ((size_t)ny * 5u + nx) * 4u,
                       p + ((size_t)samples[ny] * 3u + samples[nx]) * 4u, 4u);
            }
        }
        memset(expected, 0, sizeof(expected));
        paint_tile(expected, 9u, tile, 5u, 5u, 0u, 0u);
        paint_tile(expected, 9u, tile, 5u, 5u, 4u, 0u);
        expect_instances(s, expected_instances, 2u, "scale 3/2 instances");
        check = render_opaque_or_die(s, 9u, 5u);
        expect_bytes(check, expected, sizeof(expected), "scale 3/2 render");
        free(check);
        qwi_snapshot_release(s);
    }
    qwi_project_release(project);
    free(p);

    /* Scale with selective grayscale after duplicate; sharing/distinct
     * bindings preserved; old snapshot untouched; undo restores. */
    {
        uint8_t tile2[2 * 2 * 4] = {
            200, 100, 50, 255, 20, 40, 60, 255,
            10, 200, 30, 255, 250, 250, 250, 255,
        };
        QwiProject *p2 = NULL;
        CHECK_OK(qwi_from_rgba(context, 2u, 2u, tile2, sizeof(tile2), &p2));
        if (p2 != NULL) {
            QwiSnapshot *before;
            uint8_t before_expected[4 * 2 * 4];
            uint8_t *check;
            CHECK_OK(qwi_duplicate(p2, "first", 2, 0, NULL)); /* 4x2 shared */
            CHECK_OK(qwi_apply(p2, "first", QWI_OPERATION_GRAYSCALE));
            before = take_snapshot(p2);
            paint_tile(before_expected, 4u, tile2, 2u, 2u, 2u, 0u);
            {
                uint8_t grey[2 * 2 * 4];
                uint32_t i;
                for (i = 0u; i < 4u; i++) {
                    unsigned r = tile2[i * 4u], g = tile2[i * 4u + 1u], b = tile2[i * 4u + 2u];
                    uint8_t y = (uint8_t)((77u * r + 150u * g + 29u * b + 128u) >> 8);
                    grey[i * 4u + 0u] = y;
                    grey[i * 4u + 1u] = y;
                    grey[i * 4u + 2u] = y;
                    grey[i * 4u + 3u] = 255u;
                }
                paint_tile(before_expected, 4u, grey, 2u, 2u, 0u, 0u);
                CHECK_OK(qwi_scale(p2, 2u, 1u)); /* 8x4; resources 4x4 */
                {
                    QwiSnapshot *after = take_snapshot(p2);
                    ExpectedInstance expected_instances[2] = {
                        { "first", "first-gray", 0, 0, 0 },
                        { "second", "source", 4, 0, 1 },
                    };
                    uint8_t expected[8 * 4 * 4];
                    memset(expected, 0, sizeof(expected));
                    for (ny = 0u; ny < 4u; ny++) {
                        for (nx = 0u; nx < 4u; nx++) {
                            uint32_t sx = nx / 2u, sy = ny / 2u;
                            uint32_t index = sy * 2u + sx;
                            uint8_t *dst = expected + ((size_t)ny * 8u + nx) * 4u;
                            unsigned r = tile2[index * 4u], g = tile2[index * 4u + 1u],
                                     b = tile2[index * 4u + 2u];
                            uint8_t y = (uint8_t)((77u * r + 150u * g + 29u * b + 128u) >> 8);
                            uint8_t *dst_right = expected + ((size_t)ny * 8u + (size_t)nx + 4u) * 4u;
                            dst[0] = y;
                            dst[1] = y;
                            dst[2] = y;
                            dst[3] = 255u;
                            /* second tile at x=4..7 is the colour upscale */
                            dst_right[0] = (uint8_t)r;
                            dst_right[1] = (uint8_t)g;
                            dst_right[2] = (uint8_t)b;
                            dst_right[3] = 255u;
                        }
                    }
                    expect_instances(after, expected_instances, 2u, "scale bindings");
                    check = render_opaque_or_die(after, 8u, 4u);
                    expect_bytes(check, expected, sizeof(expected), "scale bindings render");
                    free(check);
                    qwi_snapshot_release(after);
                }
                /* old snapshot still 4x2, 2 instances, distinct resources */
                check = render_opaque_or_die(before, 4u, 2u);
                expect_bytes(check, before_expected, sizeof(before_expected),
                             "before-scale snapshot");
                free(check);
                CHECK_OK(qwi_undo(p2)); /* undo scale -> 4x2 shared? no: distinct bindings */
                {
                    QwiSnapshot *undone = take_snapshot(p2);
                    ExpectedInstance expected_instances[2] = {
                        { "first", "first-gray", 0, 0, 0 },
                        { "second", "source", 2, 0, 1 },
                    };
                    expect_instances(undone, expected_instances, 2u, "undo scale bindings");
                    qwi_snapshot_release(undone);
                }
            }
            qwi_snapshot_release(before);
            qwi_project_release(p2);
        }
    }
    qwi_context_release(context);
}

static void test_scale_ratio_extremes_and_gap(void)
{
    QwiContext *context = create_context(NULL);
    uint8_t *p = make_raster(4u, 4u, 1);
    QwiProject *project;

    if (context == NULL || p == NULL) {
        return;
    }
    /* 1/UINT32_MAX collapses 4x4 to 1x1 sampling the clamped bottom-right. */
    {
        uint8_t *copy = (uint8_t *)malloc(64u);
        memcpy(copy, p, 64u);
        CHECK_OK(qwi_from_rgba(context, 4u, 4u, copy, 64u, &project));
        free(copy);
        if (project != NULL) {
            uint8_t expected[4];
            uint8_t *check;
            memcpy(expected, p + (3u * 4u + 3u) * 4u, 4u);
            CHECK_OK(qwi_scale(project, 1u, UINT32_MAX));
            {
                QwiSnapshot *s = take_snapshot(project);
                check = render_opaque_or_die(s, 1u, 1u);
                expect_bytes(check, expected, 4u, "scale 1/UINT32_MAX");
                free(check);
                qwi_snapshot_release(s);
            }
            qwi_project_release(project);
        }
    }
    /* UINT32_MAX / UINT32_MAX = identity factor (4x4 -> 4x4, same pixels). */
    {
        uint8_t *copy = (uint8_t *)malloc(64u);
        memcpy(copy, p, 64u);
        CHECK_OK(qwi_from_rgba(context, 4u, 4u, copy, 64u, &project));
        free(copy);
        if (project != NULL) {
            uint8_t *check;
            CHECK_OK(qwi_scale(project, UINT32_MAX, UINT32_MAX));
            {
                QwiSnapshot *s = take_snapshot(project);
                check = render_opaque_or_die(s, 4u, 4u);
                expect_bytes(check, p, 64u, "scale UINT32_MAX/UINT32_MAX identity");
                free(check);
                qwi_snapshot_release(s);
            }
            qwi_project_release(project);
        }
    }
    /* UINT32_MAX / 1 on 4x4 overflows the configured max_dimension (no
     * 64-bit overflow): derived 17179869180 x 17179869180 -> limit.dimension. */
    {
        uint8_t *copy = (uint8_t *)malloc(64u);
        QwiSnapshot *before;
        uint8_t *before_rgba;
        memcpy(copy, p, 64u);
        CHECK_OK(qwi_from_rgba(context, 4u, 4u, copy, 64u, &project));
        free(copy);
        if (project != NULL) {
            before = take_snapshot(project);
            before_rgba = render_opaque_or_die(before, 4u, 4u);
            CHECK_ERROR(qwi_scale(project, UINT32_MAX, 1u), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                        "limit.dimension");
            {
                QwiSnapshot *after = take_snapshot(project);
                uint8_t *check = render_opaque_or_die(after, 4u, 4u);
                expect_bytes(check, p, 64u, "after failed extreme scale");
                expect_bytes(check, before_rgba, 64u, "failed extreme scale snapshot");
                free(check);
                qwi_snapshot_release(after);
            }
            free(before_rgba);
            qwi_snapshot_release(before);
            CHECK_ERROR(qwi_undo(project), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");
            qwi_project_release(project);
        }
    }
    free(p);
    /* Gap + 1/2 scale: 2x1 at (0,0) and (4,0) on 6x1 -> 3x1; resources 1x1;
     * placements at 0 and 2; middle pixel uncovered/transparent. */
    {
        uint8_t two[2 * 1 * 4] = { 11, 22, 33, 255, 44, 55, 66, 255 };
        uint8_t expected[3 * 4] = { 0 };
        uint8_t *check;
        project = NULL;
        CHECK_OK(qwi_from_rgba(context, 2u, 1u, two, sizeof(two), &project));
        if (project != NULL) {
            CHECK_OK(qwi_duplicate(project, "first", 4, 0, NULL));
            CHECK_OK(qwi_scale(project, 1u, 2u));
            {
                QwiSnapshot *s = take_snapshot(project);
                ExpectedInstance expected_instances[2] = {
                    { "first", "source", 0, 0, 0 },
                    { "second", "source", 2, 0, 1 },
                };
                QwiSnapshotDiagnostics d = { 0 };
                /* sample(0) for 2 -> 1 at factor 1/2: ((1)*2)/(2*1) = 1 -> P[1] */
                memcpy(expected + 0u, two + 4u, 4u);
                memcpy(expected + 8u, two + 4u, 4u);
                expect_instances(s, expected_instances, 2u, "gap scale instances");
                check = render_checked(s, 3u, 1u);
                expect_bytes(check, expected, sizeof(expected), "gap scale render");
                free(check);
                CHECK_OK(qwi_snapshot_diagnostics(s, &d));
                CHECK(d.flags == 0u); /* exposed uncovered pixel -> not opaque */
                qwi_snapshot_release(s);
            }
            qwi_project_release(project);
        }
    }
    qwi_context_release(context);
}

static void test_scale_limits(void)
{
    /* max_dimension: 4x4 * 3/2 = 6x6 allowed; then 6x6 * 2 = 12x12 rejected. */
    {
        QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *context;
        uint8_t *p = make_raster(4u, 4u, 1);
        options.max_dimension = 6u;
        context = create_context(&options);
        if (context != NULL && p != NULL) {
            QwiProject *project = project_from_rgba_taken(context, 4u, 4u, p);
            if (project != NULL) {
                QwiSnapshot *before, *after;
                uint8_t *before_rgba;
                CHECK_OK(qwi_scale(project, 3u, 2u));
                before = take_snapshot(project);
                before_rgba = render_opaque_or_die(before, 6u, 6u);
                CHECK_ERROR(qwi_scale(project, 2u, 1u), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                            "limit.dimension");
                after = take_snapshot(project);
                {
                    uint8_t *check = render_opaque_or_die(after, 6u, 6u);
                    expect_bytes(check, before_rgba, 6u * 6u * 4u, "after dimension limit");
                    free(check);
                }
                free(before_rgba);
                qwi_snapshot_release(before);
                qwi_snapshot_release(after);
                /* Undo returns to the original 4x4: the failed scale pushed nothing. */
                CHECK_OK(qwi_undo(project));
                {
                    QwiSnapshot *undo = take_snapshot(project);
                    uint8_t *check = render_opaque_or_die(undo, 4u, 4u);
                    expect_bytes(check, p, 64u, "undo after dimension-limit failure");
                    free(check);
                    qwi_snapshot_release(undo);
                }
                qwi_project_release(project);
            }
            free(p);
        } else {
            free(p);
        }
        if (context != NULL) {
            qwi_context_release(context);
        }
    }
    /* max_pixels: 4x4 * 3/2 = 36 allowed with max_pixels=40; 2x -> 144 rejected. */
    {
        QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *context;
        uint8_t *p = make_raster(4u, 4u, 1);
        options.max_pixels = 40u;
        context = create_context(&options);
        if (context != NULL && p != NULL) {
            QwiProject *project = project_from_rgba_taken(context, 4u, 4u, p);
            if (project != NULL) {
                CHECK_OK(qwi_scale(project, 3u, 2u));
                CHECK_ERROR(qwi_scale(project, 2u, 1u), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                            "limit.pixels");
                {
                    QwiSnapshot *s = take_snapshot(project);
                    uint8_t *check = render_opaque_or_die(s, 6u, 6u);
                    free(check);
                    qwi_snapshot_release(s);
                }
                qwi_project_release(project);
            }
            free(p);
        } else {
            free(p);
        }
        if (context != NULL) {
            qwi_context_release(context);
        }
    }
    /* Default limits: 8x4 * 1000 = 8000x4000 (dims within 8192) = 32M pixels
     * exceeds default max_pixels (16,777,216) -> limit.pixels, nothing changed. */
    {
        QwiContext *context = create_context(NULL);
        if (context != NULL) {
            uint8_t *p = make_raster(4u, 4u, 1);
            QwiProject *project = project_from_rgba_taken(context, 4u, 4u, p);
            if (project != NULL) {
                QwiSnapshot *before;
                CHECK_OK(qwi_duplicate(project, "first", 4, 0, NULL)); /* 8x4 */
                before = take_snapshot(project);
                CHECK_ERROR(qwi_scale(project, 1000u, 1u), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                            "limit.pixels");
                {
                    QwiSnapshot *s = take_snapshot(project);
                    uint8_t *check = render_opaque_or_die(s, 8u, 4u);
                    free(check);
                    qwi_snapshot_release(s);
                }
                qwi_snapshot_release(before);
                qwi_project_release(project);
            }
            free(p);
            qwi_context_release(context);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Failure atomicity and validation                                          */
/* ------------------------------------------------------------------------- */

static void test_failures_are_atomic_and_leave_history_untouched(void)
{
    QwiContext *context = create_context(NULL);
    uint8_t *p = make_raster(4u, 4u, 1);
    QwiProject *project;
    QwiSnapshot *before;
    uint8_t *before_rgba;
    ExpectedInstance before_instances[2] = {
        { "first", "source", 0, 0, 0 },
        { "second", "source", 4, 0, 1 },
    };
    uint8_t expected_before[8 * 4 * 4];
    uint8_t *check;

    if (context == NULL || p == NULL) {
        return;
    }
    project = project_from_rgba_taken(context, 4u, 4u, p);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_duplicate(project, "first", 4, 0, NULL)); /* 8x4, one undo entry */
    before = take_snapshot(project);
    before_rgba = render_opaque_or_die(before, 8u, 4u);
    paint_tile(expected_before, 8u, p, 4u, 4u, 0u, 0u);
    paint_tile(expected_before, 8u, p, 4u, 4u, 4u, 0u);

#define EXPECT_UNCHANGED(label)                                                         \
    do {                                                                                \
        QwiSnapshot *snap_ = take_snapshot(project);                                    \
        uint8_t *pix_ = render_opaque_or_die(snap_, 8u, 4u);                            \
        expect_instances(snap_, before_instances, 2u, (label));                         \
        expect_bytes(pix_, expected_before, sizeof(expected_before), (label));          \
        free(pix_);                                                                     \
        qwi_snapshot_release(snap_);                                                    \
    } while (0)

    /* --- crop validation --- */
    CHECK_ERROR(qwi_crop(project, -1, 0, 1u, 1u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.region");
    EXPECT_UNCHANGED("after x=-1 crop");
    CHECK_ERROR(qwi_crop(project, 0, -1, 1u, 1u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.region");
    CHECK_ERROR(qwi_crop(project, 0, 0, 0u, 1u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.region");
    CHECK_ERROR(qwi_crop(project, 0, 0, 1u, 0u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.region");
    EXPECT_UNCHANGED("after zero-size crop");
    CHECK_ERROR(qwi_crop(project, 8, 0, 1u, 1u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds");
    CHECK_ERROR(qwi_crop(project, 0, 4, 1u, 1u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds");
    CHECK_ERROR(qwi_crop(project, 7, 0, 2u, 1u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds");
    CHECK_ERROR(qwi_crop(project, 0, 3, 8u, 2u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds");
    CHECK_ERROR(qwi_crop(project, 0, 0, 9u, 4u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds");
    CHECK_ERROR(qwi_crop(project, INT64_MAX, 0, 1u, 1u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds");
    CHECK_ERROR(qwi_crop(project, 0, INT64_MAX, 1u, 1u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds");
    CHECK_ERROR(qwi_crop(project, 0, 0, UINT32_MAX, 1u), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds");
    CHECK_ERROR(qwi_crop(project, 0, 0, 1u, UINT32_MAX), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds");
    EXPECT_UNCHANGED("after out-of-bounds crops");

    /* --- rotate validation --- */
    CHECK_ERROR(qwi_rotate(project, 0u), QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                "rotate.quarters");
    EXPECT_UNCHANGED("after rotate 0");
    CHECK_ERROR(qwi_rotate(project, 4u), QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                "rotate.quarters");
    CHECK_ERROR(qwi_rotate(project, 5u), QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                "rotate.quarters");
    CHECK_ERROR(qwi_rotate(project, 100u), QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                "rotate.quarters");
    CHECK_ERROR(qwi_rotate(project, UINT32_MAX), QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                "rotate.quarters");
    EXPECT_UNCHANGED("after invalid rotates");

    /* --- scale validation and limits --- */
    CHECK_ERROR(qwi_scale(project, 0u, 1u), QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                "scale.ratio");
    CHECK_ERROR(qwi_scale(project, 1u, 0u), QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                "scale.ratio");
    CHECK_ERROR(qwi_scale(project, 0u, 0u), QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                "scale.ratio");
    EXPECT_UNCHANGED("after zero-ratio scales");
    CHECK_ERROR(qwi_scale(project, 1000u, 1u), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "limit.pixels");
    EXPECT_UNCHANGED("after max_pixels scale rejection");
    CHECK_ERROR(qwi_scale(project, 100000u, 1u), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "limit.dimension");
    EXPECT_UNCHANGED("after max_dimension scale rejection");
    CHECK_ERROR(qwi_scale(project, UINT32_MAX, 1u), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "limit.dimension");
    EXPECT_UNCHANGED("after UINT32_MAX scale rejection");

    /* Snapshot taken before every failure is untouched. */
    check = render_checked(before, 8u, 4u);
    expect_bytes(check, before_rgba, sizeof(expected_before), "pre-failure snapshot");
    free(check);
    free(before_rgba);

    /* A failed transform never pushed an undo entry: the single undo restores
     * the initial 4x4 single-instance state, and the next undo is empty. */
    CHECK_OK(qwi_undo(project));
    {
        QwiSnapshot *initial = take_snapshot(project);
        ExpectedInstance initial_instance[1] = { { "first", "source", 0, 0, 0 } };
        uint8_t *rendered = render_opaque_or_die(initial, 4u, 4u);
        expect_instances(initial, initial_instance, 1u, "undo after failed transforms");
        expect_bytes(rendered, p, 64u, "undo after failed transforms render");
        free(rendered);
        qwi_snapshot_release(initial);
    }
    CHECK_ERROR(qwi_undo(project), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");

    /* NULL and released-handle errors. */
    CHECK_ERROR(qwi_crop(NULL, 0, 0, 1u, 1u), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_rotate(NULL, 1u), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "argument.null");
    CHECK_ERROR(qwi_scale(NULL, 1u, 1u), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "argument.null");
    qwi_project_release(project);
    CHECK_ERROR(qwi_crop(project, 0, 0, 1u, 1u), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                "closed.handle");
    CHECK_ERROR(qwi_rotate(project, 1u), QWI_E_CLOSED, QWI_ERROR_CLOSED, "closed.handle");
    CHECK_ERROR(qwi_scale(project, 1u, 1u), QWI_E_CLOSED, QWI_ERROR_CLOSED, "closed.handle");

#undef EXPECT_UNCHANGED
    qwi_snapshot_release(before);
    free(p);
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* Compose transforms + IR save/reopen                                       */
/* ------------------------------------------------------------------------- */

static void test_compose_rotate_scale_ir_roundtrip(void)
{
    QwiContext *context = create_context(NULL);
    uint8_t *p = make_raster(4u, 4u, 1);
    QwiProject *project;

    if (context == NULL || p == NULL) {
        return;
    }
    project = project_from_rgba_taken(context, 4u, 4u, p);
    if (project == NULL) {
        qwi_context_release(context);
        return;
    }
    CHECK_OK(qwi_duplicate(project, "first", 4, 0, NULL)); /* 8x4 shared source */
    CHECK_OK(qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE)); /* distinct bindings */
    CHECK_OK(qwi_rotate(project, 1u)); /* canvas 4x8; first (0,0), second (0,4) */
    CHECK_OK(qwi_scale(project, 2u, 1u)); /* canvas 8x16; res 8x8; first (0,0), second (0,8) */
    {
        QwiSnapshot *s = take_snapshot(project);
        ExpectedInstance expected_instances[2] = {
            { "first", "first-gray", 0, 0, 0 },
            { "second", "source", 0, 8, 1 },
        };
        uint8_t *rendered = render_opaque_or_die(s, 8u, 16u);
        const QwiIrEncoding encodings[2] = { QWI_IR_TEXT, QWI_IR_BINARY };
        int k;

        expect_instances(s, expected_instances, 2u, "composed transforms");
        /* Spot checks: top 8x8 is greyscale of rotated/upscaled tile; bottom
         * 8x8 is the colour rotated/upscaled tile.  Resource local (0,0) after
         * a 90 CW rotation is original (x=0, y=3). */
        {
            unsigned r = p[(3u * 4u + 0u) * 4u], g = p[(3u * 4u + 0u) * 4u + 1u],
                     b = p[(3u * 4u + 0u) * 4u + 2u];
            unsigned y = (77u * r + 150u * g + 29u * b + 128u) >> 8;
            CHECK(rendered[0] == y && rendered[1] == y && rendered[2] == y &&
                  rendered[3] == 255u);
            CHECK(rendered[8u * 8u * 4u + 0u] == r && rendered[8u * 8u * 4u + 1u] == g &&
                  rendered[8u * 8u * 4u + 2u] == b && rendered[8u * 8u * 4u + 3u] == 255u);
        }

        for (k = 0; k < 2; k++) {
            QwiBuffer *ir = NULL;
            size_t size = 0u;
            uint8_t *bytes;
            QwiProject *reopened = NULL;
            CHECK_OK(qwi_save_ir(s, encodings[k], &ir));
            CHECK(ir != NULL);
            if (ir == NULL) {
                continue;
            }
            bytes = qwi_test_buffer_copy(ir, &size);
            qwi_buffer_release(ir);
            CHECK(bytes != NULL && size > 0u);
            if (bytes == NULL) {
                continue;
            }
            CHECK_OK(qwi_open_ir(context, bytes, size, encodings[k], &reopened));
            free(bytes);
            CHECK(reopened != NULL);
            if (reopened != NULL) {
                QwiSnapshot *rs = take_snapshot(reopened);
                ExpectedInstance expected_instances[2] = {
                    { "first", "first-gray", 0, 0, 0 },
                    { "second", "source", 0, 8, 1 },
                };
                uint8_t *rcheck = render_opaque_or_die(rs, 8u, 16u);
                QwiBuffer *ir2 = NULL;
                uint8_t *bytes2 = NULL;
                size_t size2 = 0u;
                expect_instances(rs, expected_instances, 2u, "IR reopen of composed transforms");
                expect_bytes(rcheck, rendered, 8u * 16u * 4u, "IR reopen render");
                free(rcheck);
                CHECK_OK(qwi_save_ir(rs, encodings[k], &ir2));
                if (ir2 != NULL) {
                    bytes2 = qwi_test_buffer_copy(ir2, &size2);
                    qwi_buffer_release(ir2);
                }
                CHECK(bytes2 != NULL && size2 == size && size > 0u);
                qwi_snapshot_release(rs);
                qwi_project_release(reopened);
                free(bytes2);
            }
        }

        /* Undo unwinds all four edits in reverse order and restores sharing. */
        CHECK_OK(qwi_undo(project)); /* scale */
        CHECK_OK(qwi_undo(project)); /* rotate */
        CHECK_OK(qwi_undo(project)); /* grayscale */
        CHECK_OK(qwi_undo(project)); /* duplicate */
        {
            QwiSnapshot *back = take_snapshot(project);
            ExpectedInstance expected_instances[1] = { { "first", "source", 0, 0, 0 } };
            expect_instances(back, expected_instances, 1u, "undo all transforms");
            qwi_snapshot_release(back);
        }
        CHECK_ERROR(qwi_undo(project), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");
        free(rendered);
        qwi_snapshot_release(s);
    }
    qwi_project_release(project);
    free(p);
    qwi_context_release(context);
}

int main(void)
{
    test_crop_clip_shared_and_kept();
    test_crop_identical_clip_shares_and_empty_crop();
    test_rotate_directions_exact();
    test_rotate_shared_placements();
    test_scale_integer_and_downscale_exact();
    test_scale_rational_and_clamp();
    test_scale_ratio_extremes_and_gap();
    test_scale_limits();
    test_failures_are_atomic_and_leave_history_untouched();
    test_compose_rotate_scale_ir_roundtrip();
    TEST_MAIN_REPORT("qwi_transform_test");
}
