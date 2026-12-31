/* ALG3 Phase B B2: arbitrary-angle rotation through Image/ImgProc.
 * Lossless exact-quarter routing, arbitrary-angle bounds/placement mapping,
 * undo/history, sampling options, validation and failure atomicity. */
#include "test_util.h"

#include <math.h>

static uint8_t *make_raster(uint32_t width, uint32_t height)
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
            rgba[i + 3u] = (uint8_t)(90u + ((x * 41u + y * 67u) % 166u));
        }
    }
    return rgba;
}

static uint64_t fnv(const uint8_t *data, size_t size)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    size_t i;

    for (i = 0u; i < size; i++) {
        hash ^= data[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

typedef struct Rendered {
    uint8_t *data;
    size_t size;
    uint32_t width;
    uint32_t height;
} Rendered;

static void rendered_free(Rendered *rendered)
{
    free(rendered->data);
    memset(rendered, 0, sizeof(*rendered));
}

static Rendered render_project(QwiProject *project)
{
    Rendered rendered;
    QwiSnapshot *snapshot = NULL;
    QwiBuffer *buffer = NULL;
    QwiBufferInfo info;
    const uint8_t *data;
    size_t size = 0u;

    memset(&rendered, 0, sizeof(rendered));
    memset(&info, 0, sizeof(info));
    CHECK_OK(qwi_snapshot(project, &snapshot));
    CHECK_OK(qwi_render(snapshot, &buffer));
    data = qwi_buffer_data(buffer, &size);
    CHECK_OK(qwi_buffer_info(buffer, &info));
    CHECK(data != NULL && size == (size_t)info.width * info.height * 4u);
    rendered.data = (uint8_t *)malloc(size != 0u ? size : 1u);
    CHECK(rendered.data != NULL);
    if (rendered.data != NULL) {
        memcpy(rendered.data, data, size);
        rendered.size = size;
        rendered.width = info.width;
        rendered.height = info.height;
    }
    qwi_buffer_release(buffer);
    qwi_snapshot_release(snapshot);
    return rendered;
}

static uint64_t render_hash(QwiProject *project, uint32_t *out_w, uint32_t *out_h)
{
    Rendered r = render_project(project);
    uint64_t hash = r.data != NULL ? fnv(r.data, r.size) : 0u;

    if (out_w != NULL) {
        *out_w = r.width;
    }
    if (out_h != NULL) {
        *out_h = r.height;
    }
    rendered_free(&r);
    return hash;
}

static QwiProject *project_from_raster(QwiContext *ctx, const uint8_t *rgba,
                                       uint32_t width, uint32_t height)
{
    QwiProject *project = NULL;
    CHECK_OK(qwi_from_rgba(ctx, width, height, rgba,
                           (size_t)width * height * 4u, &project));
    CHECK(project != NULL);
    return project;
}

static void test_exact_quarter_routes(QwiContext *ctx)
{
    const uint32_t w = 5u, h = 3u;
    uint8_t *raster = make_raster(w, h);
    QwiProject *p = NULL;
    QwiProject *ref = NULL;
    uint64_t base;
    uint32_t rw = 0u, rh = 0u;

    CHECK(raster != NULL);
    base = fnv(raster, (size_t)w * h * 4u);
    p = project_from_raster(ctx, raster, w, h);
    ref = project_from_raster(ctx, raster, w, h);

    /* 0/360/-360 are no-ops without history. */
    {
        QwiRotateAngleParams params;
        qwi_rotate_angle_params_init(&params);
        CHECK(params.struct_size == sizeof(params));
        CHECK(params.sample_mode == (uint32_t)QWI_ROTATE_SAMPLE_BILINEAR);
        CHECK(params.reserved[0] == 0u && params.reserved[1] == 0u);
        CHECK_OK(qwi_rotate_angle(p, &params));
        CHECK(render_hash(p, &rw, &rh) == base && rw == w && rh == h);
        CHECK_ERROR(qwi_undo(p), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");
        params.angle_degrees = 360.0;
        CHECK_OK(qwi_rotate_angle(p, &params));
        CHECK(render_hash(p, &rw, &rh) == base && rw == w && rh == h);
        CHECK_ERROR(qwi_undo(p), QWI_E_STATE, QWI_ERROR_STATE, "undo.empty");
        params.angle_degrees = -720.0;
        CHECK_OK(qwi_rotate_angle(p, &params));
        CHECK(render_hash(p, &rw, &rh) == base && rw == w && rh == h);
    }

    /* 90/-90/180 exact routes equal old qwi_rotate byte-for-byte. */
    {
        QwiRotateAngleParams params;
        uint64_t ref_hash;
        uint32_t rr_w = 0u, rr_h = 0u;
        qwi_rotate_angle_params_init(&params);
        params.angle_degrees = 90.0;
        CHECK_OK(qwi_rotate_angle(p, &params));
        CHECK_OK(qwi_rotate(ref, 1u));
        ref_hash = render_hash(ref, &rr_w, &rr_h);
        CHECK(render_hash(p, &rw, &rh) == ref_hash && rw == rr_w && rh == rr_h);
        CHECK(rw == h && rh == w);
        CHECK_OK(qwi_undo(p));
        qwi_project_release(ref);
        ref = project_from_raster(ctx, raster, w, h);
        params.angle_degrees = 180.0;
        CHECK_OK(qwi_rotate_angle(p, &params));
        CHECK_OK(qwi_rotate(ref, 2u));
        ref_hash = render_hash(ref, &rr_w, &rr_h);
        CHECK(render_hash(p, &rw, &rh) == ref_hash && rw == w && rh == h);
        CHECK_OK(qwi_undo(p));
        qwi_project_release(ref);
        ref = project_from_raster(ctx, raster, w, h);
        params.angle_degrees = -90.0;
        CHECK_OK(qwi_rotate_angle(p, &params));
        CHECK_OK(qwi_rotate(ref, 3u));
        ref_hash = render_hash(ref, &rr_w, &rr_h);
        CHECK(render_hash(p, &rw, &rh) == ref_hash && rw == h && rh == w);
        CHECK_OK(qwi_undo(p));
        CHECK(render_hash(p, &rw, &rh) == base && rw == w && rh == h);
    }
    qwi_project_release(ref);
    qwi_project_release(p);
    free(raster);
}

static void test_angle_45_geometry(QwiContext *ctx)
{
    const uint32_t w = 5u, h = 3u;
    uint8_t *raster = make_raster(w, h);
    QwiProject *p = NULL;
    QwiRotateAngleParams params;
    QwiSnapshot *snapshot = NULL;
    QwiInstanceInfo instances[2];
    size_t count = 0u;
    uint64_t before_hash;
    Rendered rendered;

    CHECK(raster != NULL);
    p = project_from_raster(ctx, raster, w, h);
    CHECK_OK(qwi_duplicate(p, "first", 5, 0, NULL));
    before_hash = render_hash(p, NULL, NULL);
    qwi_rotate_angle_params_init(&params);
    params.angle_degrees = 45.0;
    CHECK_OK(qwi_rotate_angle(p, &params));
    CHECK_OK(qwi_snapshot(p, &snapshot));
    CHECK_OK(qwi_list_instances(snapshot, instances, 2u, &count));
    CHECK(count == 2u);
    CHECK(strcmp(instances[0].id, "first") == 0 && instances[0].x == 0 &&
          instances[0].y == 0);
    CHECK(strcmp(instances[1].id, "second") == 0 && instances[1].x == 4 &&
          instances[1].y == 4);
    qwi_snapshot_release(snapshot);
    rendered = render_project(p);
    CHECK(rendered.width == 10u && rendered.height == 10u);
    CHECK(rendered.data != NULL && rendered.data[3] == 0u);
    CHECK(rendered.data != NULL && fnv(rendered.data, rendered.size) != before_hash);
    rendered_free(&rendered);
    CHECK_OK(qwi_undo(p));
    CHECK(render_hash(p, NULL, NULL) == before_hash);
    qwi_project_release(p);
    free(raster);
}

static void test_sampling_and_errors(QwiContext *ctx)
{
    const uint32_t w = 5u, h = 3u;
    uint8_t *raster = make_raster(w, h);
    QwiProject *p = NULL;
    QwiRotateAngleParams params;
    uint64_t base;
    uint32_t rw = 0u, rh = 0u;

    CHECK(raster != NULL);
    p = project_from_raster(ctx, raster, w, h);
    base = render_hash(p, NULL, NULL);

    qwi_rotate_angle_params_init(&params);
    params.angle_degrees = 45.0;
    params.sample_mode = (uint32_t)QWI_ROTATE_SAMPLE_NEAREST;
    CHECK_OK(qwi_rotate_angle(p, &params));
    CHECK_OK(qwi_undo(p));
    params.sample_mode = (uint32_t)QWI_ROTATE_SAMPLE_AREA;
    CHECK_OK(qwi_rotate_angle(p, &params));
    CHECK_OK(qwi_undo(p));
    params.sample_mode = (uint32_t)QWI_ROTATE_SAMPLE_BILINEAR;
    CHECK_OK(qwi_rotate_angle(p, &params));
    CHECK_OK(qwi_undo(p));

    /* Failure cases leave state/history unchanged. */
    CHECK_ERROR(qwi_rotate_angle(p, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    qwi_rotate_angle_params_init(&params);
    params.angle_degrees = 45.0;
    params.struct_size = 1u;
    CHECK_ERROR(qwi_rotate_angle(p, &params), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.invalid");
    qwi_rotate_angle_params_init(&params);
    params.angle_degrees = 45.0;
    params.reserved[0] = 1u;
    CHECK_ERROR(qwi_rotate_angle(p, &params), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.invalid");
    qwi_rotate_angle_params_init(&params);
    params.angle_degrees = 45.0;
    params.sample_mode = 99u;
    CHECK_ERROR(qwi_rotate_angle(p, &params), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    qwi_rotate_angle_params_init(&params);
    params.angle_degrees = NAN;
    CHECK_ERROR(qwi_rotate_angle(p, &params), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "rotate.angle");
    params.angle_degrees = INFINITY;
    CHECK_ERROR(qwi_rotate_angle(p, &params), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "rotate.angle");
    CHECK(render_hash(p, &rw, &rh) == base && rw == w && rh == h);

    /* rotate_angle works on a released project -> closed.handle. */
    qwi_project_release(p);
    qwi_rotate_angle_params_init(&params);
    params.angle_degrees = 45.0;
    CHECK_STATUS(qwi_rotate_angle(p, &params), QWI_E_CLOSED);

    /* Result-bounds limits report the precise detail token. */
    {
        QwiContextOptions context_options = QWI_CONTEXT_OPTIONS_INIT;
        QwiContext *limit_ctx = NULL;
        QwiProject *limit_project = NULL;

        context_options.max_pixels = 30u;
        CHECK_OK(qwi_context_create(&context_options, &limit_ctx));
        limit_project = project_from_raster(limit_ctx, raster, w, h);
        qwi_rotate_angle_params_init(&params);
        params.angle_degrees = 45.0;
        CHECK_ERROR(qwi_rotate_angle(limit_project, &params), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "limit.pixels");
        qwi_project_release(limit_project);
        qwi_context_release(limit_ctx);

        context_options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
        context_options.max_dimension = 5u;
        limit_ctx = NULL;
        CHECK_OK(qwi_context_create(&context_options, &limit_ctx));
        limit_project = project_from_raster(limit_ctx, raster, w, h);
        qwi_rotate_angle_params_init(&params);
        params.angle_degrees = 45.0;
        CHECK_ERROR(qwi_rotate_angle(limit_project, &params), QWI_E_LIMIT,
                    QWI_ERROR_TOO_LARGE, "limit.dimension");
        qwi_project_release(limit_project);
        qwi_context_release(limit_ctx);
    }
    free(raster);
}

int main(void)
{
    QwiContext *ctx = NULL;

    CHECK_OK(qwi_context_create(NULL, &ctx));
    CHECK(ctx != NULL);
    test_exact_quarter_routes(ctx);
    test_angle_45_geometry(ctx);
    test_sampling_and_errors(ctx);
    qwi_context_release(ctx);
    TEST_MAIN_REPORT("qwi_rotate_angle_test");
}
