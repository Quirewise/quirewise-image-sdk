/* M6-2 native tests: QwiView viewport/tile/rational-scale/orientation mapping,
 * allocation-free cost estimate, context budget pre-flight and validation.
 * Uses only the public headers and the built library; the frozen geometry is
 * reimplemented independently in ref_tile below. */
#include "qwi_view_test_support.h"

/* ------------------------------------------------------------------------- */
/* argument / struct validation                                              */
/* ------------------------------------------------------------------------- */

static void test_view_argument_validation(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiViewOptions options;
    QwiViewRequest request;
    QwiViewResult result;
    QwiViewCost cost;
    QwiBuffer *buffer = (QwiBuffer *)(uintptr_t)1u;

    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));

    options = view_options_init();
    CHECK(options.orientation == 1u); /* QWI_ORIENTATION_APPLY */
    CHECK(options.colour_policy == 1u); /* QWI_COLOUR_CODEC_RGBA8 */
    {
        QwiViewOptions init = QWI_VIEW_OPTIONS_INIT;
        CHECK(init.orientation == (uint32_t)QWI_ORIENTATION_APPLY);
        CHECK(init.colour_policy == (uint32_t)QWI_COLOUR_CODEC_RGBA8);
        CHECK((uint32_t)QWI_ORIENTATION_STORED == 0u);
        CHECK((uint32_t)QWI_ORIENTATION_APPLY == 1u);
        CHECK((uint32_t)QWI_COLOUR_CODEC_RGBA8 == 1u);
        CHECK(sizeof(QwiViewOptions) == 40u);
        CHECK(sizeof(QwiViewRequest) == 72u);
        CHECK(sizeof(QwiViewResult) == 72u);
        CHECK(sizeof(QwiViewCost) == 88u);
        CHECK(sizeof(QwiBudget) == 64u);
    }

    options.struct_size = 32u;
    CHECK_ERROR(qwi_view_create(context, source, &options, &view), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    CHECK(view == NULL);
    {
        /* the M6-2 36-byte layout is accepted as legacy: cache NULL, revision 0 */
        QwiViewOptions valid = view_options_init();
        unsigned char legacy[36];
        QwiView *legacy_view = NULL;
        memset(legacy, 0, sizeof(legacy));
        memcpy(legacy, &valid, sizeof(legacy));
        ((uint32_t *)(void *)legacy)[0] = 36u;
        ((uint32_t *)(void *)legacy)[1] = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_view_create(context, source, (const QwiViewOptions *)(const void *)legacy,
                                 &legacy_view));
        CHECK(legacy_view != NULL);
        if (legacy_view != NULL) {
            QwiViewCost c = view_cost_init();
            QwiViewRequest r = base_request(9u, 7u);
            CHECK_OK(qwi_view_estimate(legacy_view, &r, &c));
            CHECK(c.decoded_bytes == 9u * 7u * 4u);
            qwi_view_release(legacy_view);
        }
        options = view_options_init();
    }
    options = view_options_init();
    options.version = 9u;
    CHECK_ERROR(qwi_view_create(context, source, &options, &view), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
    options = view_options_init();
    options.orientation = 7u;
    CHECK_ERROR(qwi_view_create(context, source, &options, &view), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    options = view_options_init();
    options.colour_policy = 0u;
    CHECK_ERROR(qwi_view_create(context, source, &options, &view), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    options = view_options_init();
    options.flags = 2u; /* 1u is QWI_VIEW_OPTION_NO_DEFAULT_CACHE since M7 */
    CHECK_ERROR(qwi_view_create(context, source, &options, &view), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    options = view_options_init();
    options.reserved0 = 1u;
    CHECK_ERROR(qwi_view_create(context, source, &options, &view), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
    CHECK_ERROR(qwi_view_create(NULL, source, NULL, &view), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_view_create(context, NULL, NULL, &view), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_view_create(context, source, NULL, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");

    /* NULL options = defaults (APPLY / CODEC_RGBA8) */
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    CHECK(view != NULL);

    request = base_request(9u, 7u);
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &request, &cost));
    CHECK(cost.output_width == 9u && cost.output_height == 7u);
    CHECK(cost.decoded_bytes == 9u * 7u * 4u);

    /* estimate: header / null / reserved / flags */
    cost = view_cost_init();
    cost.struct_size -= 4u;
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    CHECK(cost.struct_size == 0u);
    cost = view_cost_init();
    cost.version = 2u;
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
    CHECK(cost.struct_size == 0u);
    CHECK_ERROR(qwi_view_estimate(view, &request, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, NULL, &cost), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK(cost.struct_size == 0u);
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(NULL, &request, &cost), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");

    request = base_request(9u, 7u);
    request.struct_size -= 4u;
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    CHECK(cost.struct_size == 0u);
    request = base_request(9u, 7u);
    request.version = 5u;
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
    request = base_request(9u, 7u);
    request.reserved[0] = 3u;
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");
    request = base_request(9u, 7u);
    request.flags = 1u;
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");

    /* viewport / scale / tile / frame errors (details frozen) */
    request = base_request(0u, 7u);
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "view.viewport");
    CHECK(cost.struct_size == 0u);
    request = base_request(9u, 0u);
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "view.viewport");
    request = base_request(9u, 7u);
    request.scale_num = 0u;
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "view.scale");
    request = base_request(9u, 7u);
    request.scale_den = 0u;
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "view.scale");
    {
        static const uint32_t bad_tiles[][4] = {
            { 0u, 0u, 0u, 3u },   /* empty partial tile */
            { 0u, 0u, 3u, 0u },
            { 8u, 0u, 2u, 1u },   /* x+width beyond viewport */
            { 0u, 6u, 1u, 2u },   /* y+height beyond viewport */
            { 9u, 0u, 1u, 1u },   /* starts exactly at the right edge */
            { 0u, 7u, 1u, 1u },
            { 0u, 0u, 10u, 0u },
        };
        size_t index;
        for (index = 0u; index < sizeof(bad_tiles) / sizeof(bad_tiles[0]); ++index) {
            request = base_request(9u, 7u);
            request.tile_x = bad_tiles[index][0];
            request.tile_y = bad_tiles[index][1];
            request.tile_width = bad_tiles[index][2];
            request.tile_height = bad_tiles[index][3];
            cost = view_cost_init();
            CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_OUT_OF_RANGE,
                        QWI_ERROR_OUT_OF_RANGE, "view.tile");
        }
    }
    request = base_request(9u, 7u);
    request.frame = 1u; /* the PNG has one frame */
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "frame.index");
    CHECK(cost.struct_size == 0u);
    request = base_request(9u, 7u);
    request.frame = UINT32_MAX;
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "frame.index");

    /* valid tiles: explicit whole viewport, and a corner */
    request = base_request(9u, 7u);
    request.tile_x = 0u;
    request.tile_y = 0u;
    request.tile_width = 9u;
    request.tile_height = 7u;
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &request, &cost));
    request = base_request(9u, 7u);
    request.tile_x = 8u;
    request.tile_y = 6u;
    request.tile_width = 1u;
    request.tile_height = 1u;
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &request, &cost));
    CHECK(cost.output_width == 1u && cost.output_height == 1u);
    CHECK(cost.output_bytes == 4u);

    /* render argument validation: cleared result on every failure */
    request = base_request(9u, 7u);
    result = view_result_init();
    CHECK_ERROR(qwi_view_render(view, &request, NULL, &result), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    buffer = NULL;
    CHECK_OK(qwi_view_render(view, &request, &buffer, &result));
    CHECK(buffer != NULL);
    if (buffer != NULL) {
        qwi_buffer_release(buffer);
        buffer = NULL;
    }
    result = view_result_init();
    result.struct_size -= 4u;
    CHECK_ERROR(qwi_view_render(view, &request, &buffer, &result), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    CHECK(result.struct_size == 0u);
    CHECK(buffer == NULL);
    result = view_result_init();
    result.version = 3u;
    CHECK_ERROR(qwi_view_render(view, &request, &buffer, &result), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
    CHECK(buffer == NULL);
    result = view_result_init();
    request = base_request(9u, 7u);
    request.flags = 2u;
    CHECK_ERROR(qwi_view_render(view, &request, &buffer, &result), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.enum");
    CHECK(result.struct_size == 0u);
    CHECK(buffer == NULL);
    result = view_result_init();
    request = base_request(9u, 7u);
    request.frame = 1u;
    CHECK_ERROR(qwi_view_render(view, &request, &buffer, &result), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "frame.index");
    CHECK(result.struct_size == 0u);
    CHECK(buffer == NULL);
    /* out_result is optional */
    request = base_request(9u, 7u);
    buffer = NULL;
    CHECK_OK(qwi_view_render(view, &request, &buffer, NULL));
    CHECK(buffer != NULL);
    if (buffer != NULL) {
        QwiBufferInfo bi;
        memset(&bi, 0, sizeof(bi));
        CHECK_OK(qwi_buffer_info(buffer, &bi));
        CHECK(bi.format == (uint32_t)QWI_BUFFER_RGBA8);
        CHECK(bi.width == 9u && bi.height == 7u);
        qwi_buffer_release(buffer);
        buffer = NULL;
    }

    /* released view -> closed */
    qwi_view_release(view);
    qwi_view_release(view); /* double release tolerated */
    qwi_view_release(NULL);
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &request, &cost), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                "closed.handle");
    CHECK(cost.struct_size == 0u);
    result = view_result_init();
    CHECK_ERROR(qwi_view_render(view, &request, &buffer, &result), QWI_E_CLOSED, QWI_ERROR_CLOSED,
                "closed.handle");
    CHECK(buffer == NULL && result.struct_size == 0u);

    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}


/* ------------------------------------------------------------------------- */
/* orientation: whole vs tiled, APPLY vs STORED, M6-1 reference               */
/* ------------------------------------------------------------------------- */

static void ref_exif_orientation(const uint8_t *stored, uint32_t stored_w,
                                 uint32_t stored_h, uint32_t orientation,
                                 uint8_t *out, uint32_t *display_w,
                                 uint32_t *display_h)
{
    uint32_t dw = orientation >= 5u ? stored_h : stored_w;
    uint32_t dh = orientation >= 5u ? stored_w : stored_h;
    uint32_t xd;
    uint32_t yd;
    for (yd = 0u; yd < dh; ++yd) {
        for (xd = 0u; xd < dw; ++xd) {
            uint32_t xs = xd;
            uint32_t ys = yd;
            switch (orientation) {
            case 2u: xs = stored_w - 1u - xd; ys = yd; break;
            case 3u: xs = stored_w - 1u - xd; ys = stored_h - 1u - yd; break;
            case 4u: xs = xd; ys = stored_h - 1u - yd; break;
            case 5u: xs = yd; ys = xd; break;
            case 6u: xs = yd; ys = stored_h - 1u - xd; break;
            case 7u: xs = stored_w - 1u - yd; ys = stored_h - 1u - xd; break;
            case 8u: xs = stored_w - 1u - yd; ys = xd; break;
            default: break;
            }
            memcpy(out + ((size_t)yd * dw + xd) * 4u,
                   stored + ((size_t)ys * stored_w + xs) * 4u, 4u);
        }
    }
    *display_w = dw;
    *display_h = dh;
}

/* A1-COORD: compare APPLY against the independent EXIF orientation map
 * applied to the stored raster, including the TIFF orientation fixture. */
static void test_orientation_mapping_independent(void)
{
    static const struct {
        const char *name;
        uint32_t orientation;
    } cases[] = {
        {"jpg/orient1-32x20.jpg", 1u},
        {"jpg/orient2-32x20.jpg", 2u},
        {"jpg/orient3-32x20.jpg", 3u},
        {"jpg/orient4-32x20.jpg", 4u},
        {"jpg/orient5-32x20.jpg", 5u},
        {"jpg/orient6-32x20.jpg", 6u},
        {"jpg/orient7-32x20.jpg", 7u},
        {"jpg/orient8-32x20.jpg", 8u},
        {"tiff/orient6-24x16.tif", 6u}
    };
    QwiContext *context = new_context();
    size_t c;
    for (c = 0u; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        size_t size = 0u;
        uint8_t *bytes = load_corpus(cases[c].name, &size);
        QwiSource *source = NULL;
        QwiSourceInfo si;
        uint8_t *stored;
        uint8_t *applied;
        uint8_t *expected;
        uint32_t sw = 0u, sh = 0u, dw = 0u, dh = 0u;
        uint32_t eds = 0u, edh = 0u;
        size_t stored_size = 0u, applied_size = 0u;

        CHECK(bytes != NULL && size != 0u);
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        memset(&si, 0, sizeof(si));
        si.struct_size = (uint32_t)sizeof(si);
        si.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &si));
        CHECK(si.orientation == cases[c].orientation);
        stored = thumbnail_copy(source, 0u, 1024u, 1024u,
                                (uint32_t)QWI_ORIENTATION_STORED, &sw, &sh,
                                &stored_size, NULL);
        CHECK(stored != NULL);
        expected = (uint8_t *)malloc(stored_size);
        CHECK(expected != NULL);
        if ((si.flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_APPLIED) != 0u) {
            memcpy(expected, stored, stored_size);
            dw = sw;
            dh = sh;
        } else {
            ref_exif_orientation(stored, sw, sh, cases[c].orientation, expected,
                                 &dw, &dh);
        }
        applied = thumbnail_copy(source, 0u, dw, dh,
                                 (uint32_t)QWI_ORIENTATION_APPLY, &eds, &edh,
                                 &applied_size, NULL);
        CHECK(applied != NULL);
        CHECK(eds == dw && edh == dh);
        CHECK(applied_size == (size_t)dw * dh * 4u);
        CHECK(si.display_width == dw && si.display_height == dh);
        CHECK(applied != NULL && expected != NULL &&
              memcmp(applied, expected, applied_size) == 0);
        free(applied);
        free(expected);
        free(stored);
        qwi_source_release(source);
        free(bytes);
    }
    qwi_context_release(context);
}

static void test_orientation_views(void)
{
    QwiContext *context = new_context();
    unsigned n;

    for (n = 1; n <= 8u; ++n) {
        char rel[64];
        size_t size = 0u;
        uint8_t *bytes;
        QwiSource *source = NULL;
        QwiSourceInfo si;
        QwiView *view = NULL;
        QwiView *stored_view = NULL;
        QwiViewOptions stored_options;
        QwiViewRequest request;
        QwiViewResult result;
        size_t out_size = 0u;
        size_t ref_size = 0u;
        uint8_t *out;
        uint8_t *ref;
        uint32_t ref_w = 0u, ref_h = 0u;
        uint64_t ref_decoded = 0u;
        uint32_t dw = n <= 4u ? 32u : 20u;
        uint32_t dh = n <= 4u ? 20u : 32u;

        (void)snprintf(rel, sizeof(rel), "jpg/orient%u-32x20.jpg", n);
        bytes = load_corpus(rel, &size);
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        memset(&si, 0, sizeof(si));
        si.struct_size = (uint32_t)sizeof(si);
        si.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &si));
        CHECK(si.orientation == n);
        CHECK(si.stored_width == 32u && si.stored_height == 20u);
        CHECK(si.display_width == dw && si.display_height == dh);

        CHECK_OK(qwi_view_create(context, source, NULL, &view));
        request = base_request(dw, dh);
        out = render_whole(view, request, &result, &out_size);
        CHECK(out != NULL);
        CHECK(result.width == dw && result.height == dh);
        CHECK(result.frame == 0u);
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) != 0u);
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_SCALED) == 0u);
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_NATIVE_REGION) == 0u);
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        if (n >= 2u) {
            CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED) != 0u);
        } else {
            CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED) == 0u);
        }
        CHECK(result.decoded_bytes == (uint64_t)32u * 20u * 3u);
        CHECK(result.working_bytes == (uint64_t)dw * dh * 4u);
        CHECK(result.output_bytes == (uint64_t)dw * dh * 4u);
        CHECK(result.cache_bytes == 0u);

        ref = thumbnail_copy(source, 0u, dw, dh, (uint32_t)QWI_ORIENTATION_APPLY, &ref_w, &ref_h,
                             &ref_size, &ref_decoded);
        CHECK(ref_w == dw && ref_h == dh);
        CHECK(ref_size == out_size);
        CHECK(out != NULL && ref != NULL && memcmp(out, ref, out_size) == 0);
        CHECK(result.decoded_bytes == ref_decoded);
        free(ref);
        free(out);

        check_view_tiles(view, request, 5u, 7u);

        /* STORED policy: stored raster, no EXIF transform, no applied flag */
        stored_options = view_options_init();
        stored_options.orientation = (uint32_t)QWI_ORIENTATION_STORED;
        CHECK_OK(qwi_view_create(context, source, &stored_options, &stored_view));
        request = base_request(32u, 20u);
        out = render_whole(stored_view, request, &result, &out_size);
        CHECK(out != NULL);
        CHECK(result.width == 32u && result.height == 20u);
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED) == 0u);
        CHECK((result.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) != 0u);
        ref = thumbnail_copy(source, 0u, 32u, 20u, (uint32_t)QWI_ORIENTATION_STORED, &ref_w,
                             &ref_h, &ref_size, &ref_decoded);
        CHECK(ref_w == 32u && ref_h == 20u);
        CHECK(ref_size == out_size);
        CHECK(out != NULL && ref != NULL && memcmp(out, ref, out_size) == 0);
        CHECK(result.decoded_bytes == (uint64_t)32u * 20u * 3u);
        free(ref);
        free(out);
        check_view_tiles(stored_view, request, 7u, 5u);

        qwi_view_release(stored_view);
        qwi_view_release(view);
        qwi_source_release(source);
        free(bytes);
    }
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* scales and origins                                                        */
/* ------------------------------------------------------------------------- */

static void test_scales(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiSourceInfo si;
    uint32_t ref_w = 0u, ref_h = 0u;
    size_t ref_size = 0u;
    uint8_t *raster;
    static const uint32_t nums[4] = { 1u, 2u, 3u, 2u };
    static const uint32_t dens[4] = { 1u, 1u, 2u, 3u };
    size_t k;

    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    memset(&si, 0, sizeof(si));
    si.struct_size = (uint32_t)sizeof(si);
    si.version = (uint32_t)QWI_BROWSE_API_VERSION;
    CHECK_OK(qwi_source_info(source, &si));
    raster = thumbnail_copy(source, 0u, 9u, 7u, (uint32_t)QWI_ORIENTATION_APPLY, &ref_w, &ref_h,
                            &ref_size, NULL);
    CHECK(ref_w == 9u && ref_h == 7u && ref_size == 9u * 7u * 4u);
    CHECK_OK(qwi_view_create(context, source, NULL, &view));

    for (k = 0u; k < 4u; ++k) {
        uint32_t sw = (uint32_t)ref_scaled(9u, nums[k], dens[k]);
        uint32_t sh = (uint32_t)ref_scaled(7u, nums[k], dens[k]);
        QwiViewRequest req = base_request(sw, sh);
        QwiViewResult res;
        size_t out_size = 0u;
        uint8_t *out;
        uint8_t *expected = (uint8_t *)malloc((size_t)sw * sh * 4u);
        req.scale_num = nums[k];
        req.scale_den = dens[k];
        out = render_whole(view, req, &res, &out_size);
        CHECK(out != NULL);
        CHECK(res.width == sw && res.height == sh);
        CHECK(out_size == (size_t)sw * sh * 4u);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) != 0u);
        if (nums[k] != dens[k]) {
            CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_SCALED) != 0u);
        } else {
            CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_SCALED) == 0u);
        }
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED) == 0u);
        CHECK(res.decoded_bytes == 9u * 7u * 4u);
        CHECK(res.working_bytes == 9u * 7u * 4u);
        CHECK(res.output_bytes == (uint64_t)sw * sh * 4u);
        if (expected != NULL && out != NULL) {
            ref_tile(raster, 9u, 7u, &req, sw, sh, expected);
            CHECK(memcmp(expected, out, out_size) == 0);
        }
        free(expected);
        free(out);
        check_view_tiles(view, req, sw > 4u ? 4u : sw, sh > 3u ? 3u : sh);
    }
    free(raster);
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* M7 §3.4 regression: the full-frame fallback mapping for interlaced PNG and
 * oriented JPEG/TIFF must use the rounded scaled dimensions as denominators.
 * Fixtures are the small synthetic inputs from the locked Image test data. */
static void test_fallback_noninteger_scales(void)
{
    static const struct {
        const char *name;
        uint32_t display_w;
        uint32_t display_h;
        uint32_t orientation;
    } cases[] = {
        {"png/interlaced-24x16.png", 24u, 16u, 0u},
        {"jpg/orient6-32x20.jpg", 20u, 32u, 6u},
        {"tiff/orient6-24x16.tif", 16u, 24u, 6u}
    };
    static const struct {
        uint32_t num;
        uint32_t den;
    } scales[30] = {
        {1u, 2u}, {1u, 3u}, {1u, 4u}, {1u, 5u}, {1u, 6u}, {1u, 7u},
        {1u, 8u}, {2u, 3u}, {2u, 5u}, {2u, 7u}, {3u, 4u}, {3u, 5u},
        {3u, 7u}, {3u, 8u}, {4u, 5u}, {4u, 7u}, {4u, 9u}, {5u, 6u},
        {5u, 7u}, {5u, 8u}, {5u, 9u}, {6u, 7u}, {7u, 8u}, {7u, 9u},
        {8u, 9u}, {5u, 12u}, {7u, 10u}, {9u, 10u}, {11u, 13u}, {13u, 17u}
    };
    QwiContext *context = new_context();
    size_t c;
    size_t k;

    for (c = 0u; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        size_t size = 0u;
        uint8_t *bytes = load_corpus(cases[c].name, &size);
        QwiSource *source = NULL;
        QwiSourceInfo si;
        QwiView *view = NULL;
        uint32_t ref_w = 0u;
        uint32_t ref_h = 0u;
        size_t ref_size = 0u;
        uint8_t *raster;

        CHECK(bytes != NULL && size != 0u);
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        memset(&si, 0, sizeof(si));
        si.struct_size = (uint32_t)sizeof(si);
        si.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &si));
        CHECK(si.orientation == cases[c].orientation);
        CHECK(si.display_width == cases[c].display_w);
        CHECK(si.display_height == cases[c].display_h);
        CHECK_OK(qwi_view_create(context, source, NULL, &view));
        raster = thumbnail_copy(source, 0u, cases[c].display_w, cases[c].display_h,
                                (uint32_t)QWI_ORIENTATION_APPLY, &ref_w, &ref_h,
                                &ref_size, NULL);
        CHECK(raster != NULL);
        CHECK(ref_w == cases[c].display_w && ref_h == cases[c].display_h);
        CHECK(ref_size == (size_t)ref_w * ref_h * 4u);

        for (k = 0u; k < sizeof(scales) / sizeof(scales[0]); ++k) {
            uint32_t sw = (uint32_t)ref_scaled(cases[c].display_w, scales[k].num,
                                               scales[k].den);
            uint32_t sh = (uint32_t)ref_scaled(cases[c].display_h, scales[k].num,
                                               scales[k].den);
            QwiViewRequest req = base_request(sw, sh);
            QwiViewResult res;
            QwiViewPath path = QWI_VIEW_PATH_INIT;
            size_t out_size = 0u;
            uint8_t *out;
            uint8_t *expected = (uint8_t *)malloc((size_t)sw * sh * 4u);

            req.scale_num = scales[k].num;
            req.scale_den = scales[k].den;
            CHECK_OK(qwi_view_path(view, &req, &path));
            /* Byte sources keep the bounded full-frame fallback path.  Native
             * Adam7 streaming is reader-backed and is exercised by the A3
             * external Image/PNG probe, not by this byte-source test. */
            CHECK(path.fallback != 0u);
            out = render_whole(view, req, &res, &out_size);
            CHECK(out != NULL);
            CHECK(res.width == sw && res.height == sh);
            CHECK(out_size == (size_t)sw * sh * 4u);
            CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_SCALED) != 0u);
            CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) != 0u);
            if ((si.flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_WILL_APPLY) != 0u) {
                CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED) != 0u);
            }
            if (expected != NULL && out != NULL) {
                ref_tile(raster, ref_w, ref_h, &req, sw, sh, expected);
                CHECK(memcmp(expected, out, out_size) == 0);
            }
            free(expected);
            free(out);
            check_view_tiles(view, req, sw > 4u ? 4u : sw, sh > 3u ? 3u : sh);
        }
        free(raster);
        qwi_view_release(view);
        qwi_source_release(source);
        free(bytes);
    }
    qwi_context_release(context);
}

static void test_origins(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    QwiSource *source = NULL;
    QwiView *view = NULL;
    uint32_t ref_w = 0u, ref_h = 0u;
    size_t ref_size = 0u;
    uint8_t *raster;
    struct OriginCase {
        int64_t ox;
        int64_t oy;
        uint32_t vw;
        uint32_t vh;
    };
    static const struct OriginCase cases[] = {
        { 0, 0, 12u, 10u },                                   /* beyond right/bottom */
        { INT64_C(-1), INT64_C(-1), 9u, 7u },                  /* -epsilon -> floor -1 */
        { INT64_C(4294967296), INT64_C(4294967296), 9u, 7u },  /* +1.0 */
        { INT64_C(-4294967296), INT64_C(-4294967296), 12u, 10u },
        { INT64_C(0x80000000), INT64_C(0x80000000), 9u, 7u },  /* +0.5 -> floor 0 */
        { INT64_C(-0x80000000), INT64_C(-0x80000000), 10u, 8u }, /* -0.5 -> floor -1 */
        { INT64_C(8) * INT64_C(4294967296), INT64_C(6) * INT64_C(4294967296), 5u, 4u },
        { INT64_MIN, INT64_MIN, 4u, 3u },
        { INT64_MAX, INT64_MAX, 4u, 3u },
        { INT64_MIN, 0, 4u, 3u },
        { INT64_C(-4294967296) - INT64_C(0x40000000), INT64_C(0), 8u, 3u },
    };
    size_t index;

    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    raster = thumbnail_copy(source, 0u, 9u, 7u, (uint32_t)QWI_ORIENTATION_APPLY, &ref_w, &ref_h,
                            &ref_size, NULL);
    CHECK(ref_w == 9u && ref_h == 7u);
    CHECK_OK(qwi_view_create(context, source, NULL, &view));

    for (index = 0u; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        QwiViewRequest req = base_request(cases[index].vw, cases[index].vh);
        QwiViewResult res;
        size_t out_size = 0u;
        uint8_t *out;
        uint8_t *expected;
        req.origin_x_q32 = cases[index].ox;
        req.origin_y_q32 = cases[index].oy;
        out = render_whole(view, req, &res, &out_size);
        CHECK(out != NULL);
        CHECK(out_size == (size_t)cases[index].vw * cases[index].vh * 4u);
        expected = (uint8_t *)malloc(out_size);
        if (expected != NULL && out != NULL) {
            ref_tile(raster, 9u, 7u, &req, cases[index].vw, cases[index].vh, expected);
            CHECK(memcmp(expected, out, out_size) == 0);
        }
        free(expected);
        free(out);
        check_view_tiles(view, req, 3u, 2u);
    }

    /* an all-outside viewport is entirely transparent black */
    {
        QwiViewRequest req = base_request(4u, 3u);
        QwiViewResult res;
        size_t out_size = 0u;
        uint8_t *out;
        size_t i;
        int all_zero = 1;
        req.origin_x_q32 = INT64_C(100) * INT64_C(4294967296);
        out = render_whole(view, req, &res, &out_size);
        CHECK(out != NULL);
        if (out != NULL) {
            for (i = 0u; i < out_size; ++i) {
                if (out[i] != 0u) {
                    all_zero = 0;
                }
            }
            CHECK(all_zero);
            CHECK(out_size == 4u * 3u * 4u);
        }
        free(out);
    }

    /* fractional origin inside the image (2.25 px) keeps full-column sampling */
    {
        QwiViewRequest req = base_request(9u, 7u);
        QwiViewResult res;
        size_t out_size = 0u;
        uint8_t *out;
        req.origin_x_q32 = INT64_C(2) * INT64_C(4294967296) + INT64_C(0x40000000);
        out = render_whole(view, req, &res, &out_size);
        CHECK(out != NULL && raster != NULL);
        if (out != NULL && raster != NULL) {
            uint8_t *expected = (uint8_t *)malloc(out_size);
            if (expected != NULL) {
                ref_tile(raster, 9u, 7u, &req, 9u, 7u, expected);
                CHECK(memcmp(expected, out, out_size) == 0);
            }
            free(expected);
        }
        free(out);
    }

    free(raster);
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

static void test_extreme_scales(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    QwiSource *source = NULL;
    QwiView *view = NULL;
    uint32_t ref_w = 0u, ref_h = 0u;
    size_t ref_size = 0u;
    uint8_t *raster;
    QwiViewRequest req;
    QwiViewResult res;
    size_t out_size = 0u;
    uint8_t *out;
    uint32_t i;

    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    raster = thumbnail_copy(source, 0u, 9u, 7u, (uint32_t)QWI_ORIENTATION_APPLY, &ref_w, &ref_h,
                            &ref_size, NULL);
    CHECK(raster != NULL && ref_size == 9u * 7u * 4u);
    CHECK_OK(qwi_view_create(context, source, NULL, &view));

    /* huge equal rational: scaled dims equal display dims, no SCALED flag */
    req = base_request(9u, 7u);
    req.scale_num = UINT32_MAX;
    req.scale_den = UINT32_MAX;
    out = render_whole(view, req, &res, &out_size);
    CHECK(res.width == 9u && res.height == 7u);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_SCALED) == 0u);
    CHECK(out != NULL && out_size == 9u * 7u * 4u && memcmp(out, raster, out_size) == 0);
    free(out);

    /* huge numerator: sw ~ 3.9e10, viewport near the origin maps to (0,0) */
    req = base_request(4u, 2u);
    req.scale_num = UINT32_MAX;
    req.scale_den = 1u;
    out = render_whole(view, req, &res, &out_size);
    CHECK(res.width == 4u && res.height == 2u);
    CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_SCALED) != 0u);
    if (out != NULL) {
        for (i = 0u; i < 8u; ++i) {
            CHECK(memcmp(out + (size_t)i * 4u, raster, 4u) == 0);
        }
    }
    free(out);

    /* INT64_MAX origin with the huge numerator is still inside the scaled
     * image and must map with checked 64-bit arithmetic to pixel (0,0). */
    req = base_request(4u, 2u);
    req.scale_num = UINT32_MAX;
    req.scale_den = 1u;
    req.origin_x_q32 = INT64_MAX;
    req.origin_y_q32 = INT64_MAX;
    out = render_whole(view, req, &res, &out_size);
    CHECK(out != NULL);
    if (out != NULL) {
        for (i = 0u; i < 8u; ++i) {
            CHECK(memcmp(out + (size_t)i * 4u, raster, 4u) == 0);
        }
    }
    free(out);

    /* tiny rational: sw = sh = 1, the single scaled sample maps to the
     * rounded-scaled centre (4,3) under the canonical v2 mapping */
    req = base_request(4u, 3u);
    req.scale_num = 1u;
    req.scale_den = UINT32_MAX;
    out = render_whole(view, req, &res, &out_size);
    CHECK(res.width == 4u && res.height == 3u);
    if (out != NULL) {
        CHECK(memcmp(out, raster + (3u * 9u + 4u) * 4u, 4u) == 0);
        /* only sx = sy = 0 is inside sw = sh = 1 */
        for (i = 1u; i < 12u; ++i) {
            CHECK(out[(size_t)i * 4u + 0u] == 0u && out[(size_t)i * 4u + 1u] == 0u &&
                  out[(size_t)i * 4u + 2u] == 0u && out[(size_t)i * 4u + 3u] == 0u);
        }
    }
    free(out);

    /* INT64_MIN / INT64_MAX origins with identity scale: all transparent */
    req = base_request(3u, 2u);
    req.origin_x_q32 = INT64_MIN;
    req.origin_y_q32 = INT64_MIN;
    out = render_whole(view, req, &res, &out_size);
    CHECK(out != NULL);
    if (out != NULL) {
        int all_zero = 1;
        for (i = 0u; i < out_size; ++i) {
            if (out[i] != 0u) {
                all_zero = 0;
            }
        }
        CHECK(all_zero);
    }
    free(out);
    req = base_request(3u, 2u);
    req.origin_x_q32 = INT64_MAX;
    req.origin_y_q32 = INT64_MAX;
    out = render_whole(view, req, &res, &out_size);
    CHECK(out != NULL);
    if (out != NULL) {
        int all_zero = 1;
        for (i = 0u; i < out_size; ++i) {
            if (out[i] != 0u) {
                all_zero = 0;
            }
        }
        CHECK(all_zero);
    }
    free(out);

    free(raster);
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

static void test_alpha_png_tiles(void)
{
    QwiContext *context = new_context();
    static const char *const files[] = {
        "png/rgba-pattern-9x7.png", "png/gray-alpha-5x3.png",
        "png/indexed-trns-11x5.png", "png/rgba-1x1.png", "png/rgb-opaque-13x5.png",
    };
    size_t index;

    for (index = 0u; index < sizeof(files) / sizeof(files[0]); ++index) {
        size_t size = 0u;
        uint8_t *bytes = load_corpus(files[index], &size);
        QwiSource *source = NULL;
        QwiSourceInfo si;
        QwiView *view = NULL;
        uint32_t ref_w = 0u, ref_h = 0u;
        size_t ref_size = 0u;
        uint8_t *raster;
        QwiViewRequest req;
        QwiViewResult res;
        size_t out_size = 0u;
        uint8_t *out;
        uint8_t *expected;

        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        memset(&si, 0, sizeof(si));
        si.struct_size = (uint32_t)sizeof(si);
        si.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &si));
        raster = thumbnail_copy(source, 0u, si.display_width, si.display_height,
                                (uint32_t)QWI_ORIENTATION_APPLY, &ref_w, &ref_h, &ref_size, NULL);
        CHECK(ref_w == si.display_width && ref_h == si.display_height);

        CHECK_OK(qwi_view_create(context, source, NULL, &view));
        /* viewport extends past the image on all sides with a fractional
         * negative origin: outside pixels are transparent black. */
        req = base_request(si.display_width + 4u, si.display_height + 4u);
        req.origin_x_q32 = -INT64_C(4294967296) - INT64_C(0x20000000);
        req.origin_y_q32 = -INT64_C(4294967296);
        out = render_whole(view, req, &res, &out_size);
        CHECK(out != NULL);
        CHECK(out_size == (size_t)req.viewport_width * req.viewport_height * 4u);
        expected = (uint8_t *)malloc(out_size);
        if (expected != NULL && out != NULL) {
            ref_tile(raster, si.display_width, si.display_height, &req, req.viewport_width,
                     req.viewport_height, expected);
            CHECK(memcmp(expected, out, out_size) == 0);
        }
        free(expected);
        free(out);
        check_view_tiles(view, req, 3u, 2u);
        /* the far right/bottom columns are fully transparent */
        {
            QwiViewRequest edge = base_request(1u, 1u);
            QwiBuffer *b = NULL;
            QwiViewResult er = view_result_init();
            size_t en = 0u;
            const uint8_t *ed;
            edge.origin_x_q32 = (int64_t)si.display_width * INT64_C(4294967296);
            edge.origin_y_q32 = 0;
            CHECK_OK(qwi_view_render(view, &edge, &b, &er));
            if (b != NULL) {
                ed = qwi_buffer_data(b, &en);
                CHECK(ed != NULL && en == 4u && ed[0] == 0u && ed[1] == 0u && ed[2] == 0u &&
                      ed[3] == 0u);
                qwi_buffer_release(b);
            }
        }
        free(raster);
        qwi_view_release(view);
        qwi_source_release(source);
        free(bytes);
    }
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* frames: APNG (cover and animation), GIF, WebP, TIFF pages                 */
/* ------------------------------------------------------------------------- */

static void test_frames(void)
{
    QwiContext *context = new_context();
    struct FrameCase {
        const char *path;
        uint32_t frames;
    };
    static const struct FrameCase cases[] = {
        { "apng/anim-blend-dispose-8x6.png", 5u },
        { "apng/cover-plus-anim-8x6.png", 3u },
        { "gif/anim-12x8-dispose2.gif", 4u },
        { "gif/anim-12x8-optimized.gif", 4u },
        { "webp/anim-12x8-lossless.webp", 4u },
        { "tiff/pages-3.tif", 3u },
    };
    size_t ci;

    for (ci = 0u; ci < sizeof(cases) / sizeof(cases[0]); ++ci) {
        size_t size = 0u;
        uint8_t *bytes = load_corpus(cases[ci].path, &size);
        QwiSource *source = NULL;
        QwiSourceInfo si;
        QwiView *view = NULL;
        uint32_t k;

        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        memset(&si, 0, sizeof(si));
        si.struct_size = (uint32_t)sizeof(si);
        si.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &si));
        CHECK(si.frame_count == cases[ci].frames);
        CHECK_OK(qwi_view_create(context, source, NULL, &view));

        for (k = 0u; k < cases[ci].frames; ++k) {
            QwiFrameInfo fi;
            QwiViewRequest req;
            QwiViewResult res;
            QwiViewCost cost = view_cost_init();
            size_t out_size = 0u;
            size_t ref_size = 0u;
            uint8_t *out;
            uint8_t *ref;
            uint32_t ref_w = 0u, ref_h = 0u;
            uint64_t ref_decoded = 0u;
            uint32_t fw, fh;

            memset(&fi, 0, sizeof(fi));
            fi.struct_size = (uint32_t)sizeof(fi);
            fi.version = (uint32_t)QWI_BROWSE_API_VERSION;
            CHECK_OK(qwi_source_frame_info(source, k, &fi));
            fw = fi.display_width;
            fh = fi.display_height;
            if (strstr(cases[ci].path, "pages-3.tif") != NULL) {
                static const uint32_t tw[3] = { 6u, 3u, 8u };
                static const uint32_t th[3] = { 4u, 5u, 2u };
                CHECK(fw == tw[k] && fh == th[k]);
            }
            req = base_request(fw, fh);
            req.frame = k;
            out = render_whole(view, req, &res, &out_size);
            CHECK(out != NULL);
            CHECK(res.width == fw && res.height == fh);
            CHECK(res.frame == k);
            CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) != 0u);
            CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_SCALED) == 0u);
            CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED) == 0u);
            CHECK(out_size == (size_t)fw * fh * 4u);

            ref = thumbnail_copy(source, k, fw, fh, (uint32_t)QWI_ORIENTATION_APPLY, &ref_w, &ref_h,
                                 &ref_size, &ref_decoded);
            CHECK(ref_w == fw && ref_h == fh);
            CHECK(ref_size == out_size);
            CHECK(out != NULL && ref != NULL && memcmp(out, ref, out_size) == 0);
            CHECK(res.decoded_bytes == ref_decoded);
            CHECK(res.working_bytes == (uint64_t)fw * fh * 4u);
            free(ref);
            free(out);

            CHECK_OK(qwi_view_estimate(view, &req, &cost));
            CHECK(cost.frame == k);
            CHECK(cost.decoded_width == fw && cost.decoded_height == fh);
            CHECK(cost.display_width == fw && cost.display_height == fh);
            CHECK(cost.scaled_width == fw && cost.scaled_height == fh);
            CHECK(cost.output_width == fw && cost.output_height == fh);
            if (strstr(cases[ci].path, "tiff/pages-3.tif") != NULL && k == 2u) {
                /* m63 TIFF page2 is RGB24 (A=255) while the source out_format is
                 * RGBA32 from page0: conservative estimate 64, actual stat 48. */
                CHECK(res.decoded_bytes == 48u);
                CHECK(cost.decoded_bytes == 64u);
                CHECK(cost.decoded_bytes >= res.decoded_bytes);
            } else if (strstr(cases[ci].path, "gif/anim-12x8-optimized.gif") != NULL && k > 0u) {
                /* A's optimized GIF decoder emits RGB24 (288 bytes) for these
                 * opaque frames while the source out_format says RGBA32; the
                 * estimate is the conservative required bytes (384). */
                CHECK(res.decoded_bytes == 288u);
                CHECK(cost.decoded_bytes == 384u);
                CHECK(cost.decoded_bytes >= res.decoded_bytes);
            } else {
                CHECK(cost.decoded_bytes == res.decoded_bytes);
            }
            CHECK(cost.working_bytes == res.working_bytes);
            CHECK(cost.output_bytes == res.output_bytes);
            CHECK(cost.flags == res.flags);
        }
        qwi_view_release(view);
        qwi_source_release(source);
        free(bytes);
    }
    qwi_context_release(context);
}

/* file-local positional reader used by the readat estimate test */
typedef struct ViewReaderState {
    const uint8_t *data;
    size_t size;
    unsigned long calls;
    unsigned long violations;
} ViewReaderState;

size_t qwi_view_test_read_at(void *user, uint64_t offset, uint8_t *dst, size_t len)
{
    ViewReaderState *state = (ViewReaderState *)user;
    size_t available;
    state->calls++;
    if (offset > state->size || len > state->size - (size_t)offset) {
        state->violations++;
        return 0u;
    }
    available = state->size - (size_t)offset;
    if (available > len) {
        available = len;
    }
    memcpy(dst, state->data + (size_t)offset, available);
    return available;
}


/* ------------------------------------------------------------------------- */
/* estimate parity with render and allocation-free estimate                   */
/* ------------------------------------------------------------------------- */

static void check_estimate_render(QwiView *view, QwiViewRequest req)
{
    QwiViewCost cost = view_cost_init();
    QwiViewResult res = view_result_init();
    QwiBuffer *buffer = NULL;

    CHECK_OK(qwi_view_estimate(view, &req, &cost));
    CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
    CHECK(buffer != NULL);
    CHECK(cost.frame == res.frame);
    CHECK(cost.flags == res.flags);
    CHECK(cost.output_width == res.width && cost.output_height == res.height);
    CHECK(cost.decoded_bytes == res.decoded_bytes);
    CHECK(cost.working_bytes == res.working_bytes);
    CHECK(cost.output_bytes == res.output_bytes);
    CHECK(cost.cache_bytes == res.cache_bytes);
    CHECK(cost.cache_bytes == 0u);
    if (buffer != NULL) {
        qwi_buffer_release(buffer);
    }
}

static void test_estimate_parity(void)
{
    QwiContext *context = new_context();
    struct ParityCase {
        const char *path;
        uint32_t frame;
        uint32_t vw;
        uint32_t vh;
        uint32_t num;
        uint32_t den;
        uint32_t exp_dec_w;
        uint32_t exp_dec_h;
        uint32_t exp_disp_w;
        uint32_t exp_disp_h;
        uint32_t exp_sw;
        uint32_t exp_sh;
        uint64_t exp_decoded;
        uint64_t exp_working;
        uint32_t exp_flags;
    };
    static const struct ParityCase cases[] = {
        { "jpg/photo-513x257-q90-420.jpg", 0u, 64u, 64u, 1u, 1u, 513u, 257u, 513u, 257u, 513u, 257u,
          395523u, 527364u, QWI_VIEW_FLAG_POST_CROP },
        { "png/rgba-large-257x193.png", 0u, 64u, 48u, 1u, 1u, 257u, 193u, 257u, 193u, 257u, 193u,
          198404u, 198404u, QWI_VIEW_FLAG_POST_CROP },
        { "jpg/orient6-32x20.jpg", 0u, 20u, 32u, 1u, 1u, 32u, 20u, 20u, 32u, 20u, 32u, 1920u,
          2560u, QWI_VIEW_FLAG_POST_CROP | QWI_VIEW_FLAG_ORIENTATION_APPLIED },
        { "jpg/orient1-32x20.jpg", 0u, 32u, 20u, 1u, 1u, 32u, 20u, 32u, 20u, 32u, 20u, 1920u,
          2560u, QWI_VIEW_FLAG_POST_CROP },
        { "gif/anim-12x8-dispose2.gif", 0u, 12u, 8u, 1u, 1u, 12u, 8u, 12u, 8u, 12u, 8u, 384u, 384u,
          QWI_VIEW_FLAG_POST_CROP },
        { "tiff/pages-3.tif", 1u, 3u, 5u, 1u, 1u, 3u, 5u, 3u, 5u, 3u, 5u, 60u, 60u,
          QWI_VIEW_FLAG_POST_CROP },
        { "tiff/pages-3.tif", 0u, 6u, 4u, 1u, 1u, 6u, 4u, 6u, 4u, 6u, 4u, 96u, 96u,
          QWI_VIEW_FLAG_POST_CROP },
        { "png/rgba-pattern-9x7.png", 0u, 14u, 11u, 3u, 2u, 9u, 7u, 9u, 7u, 14u, 11u, 252u, 252u,
          QWI_VIEW_FLAG_POST_CROP | QWI_VIEW_FLAG_SCALED },
        { "jpg/photo-513x257-q90-420.jpg", 0u, 32u, 32u, 3u, 2u, 513u, 257u, 513u, 257u, 770u, 386u,
          395523u, 527364u, QWI_VIEW_FLAG_POST_CROP | QWI_VIEW_FLAG_SCALED },
        { "jpg/photo-513x257-q90-420.jpg", 0u, 342u, 171u, 2u, 3u, 513u, 257u, 513u, 257u, 342u,
          171u, 395523u, 527364u, QWI_VIEW_FLAG_POST_CROP | QWI_VIEW_FLAG_SCALED },
    };
    size_t index;

    for (index = 0u; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        size_t size = 0u;
        uint8_t *bytes = load_corpus(cases[index].path, &size);
        QwiSource *source = NULL;
        QwiView *view = NULL;
        QwiViewRequest req;
        QwiViewCost cost = view_cost_init();
        QwiViewResult res = view_result_init();
        QwiBuffer *buffer = NULL;

        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK_OK(qwi_view_create(context, source, NULL, &view));
        req = base_request(cases[index].vw, cases[index].vh);
        req.frame = cases[index].frame;
        req.scale_num = cases[index].num;
        req.scale_den = cases[index].den;

        CHECK_OK(qwi_view_estimate(view, &req, &cost));
        CHECK(cost.frame == cases[index].frame);
        CHECK(cost.flags == cases[index].exp_flags);
        CHECK(cost.decoded_width == cases[index].exp_dec_w);
        CHECK(cost.decoded_height == cases[index].exp_dec_h);
        CHECK(cost.display_width == cases[index].exp_disp_w);
        CHECK(cost.display_height == cases[index].exp_disp_h);
        CHECK(cost.scaled_width == cases[index].exp_sw);
        CHECK(cost.scaled_height == cases[index].exp_sh);
        CHECK(cost.output_width == cases[index].vw);
        CHECK(cost.output_height == cases[index].vh);
        CHECK(cost.decoded_bytes == cases[index].exp_decoded);
        CHECK(cost.working_bytes == cases[index].exp_working);
        CHECK(cost.output_bytes == (uint64_t)cases[index].vw * cases[index].vh * 4u);
        CHECK(cost.cache_bytes == 0u);

        CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
        CHECK(buffer != NULL);
        CHECK(res.width == cases[index].vw && res.height == cases[index].vh);
        CHECK(res.flags == cases[index].exp_flags);
        CHECK(res.decoded_bytes == cost.decoded_bytes);
        CHECK(res.working_bytes == cost.working_bytes);
        CHECK(res.output_bytes == cost.output_bytes);
        CHECK(res.cache_bytes == 0u);
        if (buffer != NULL) {
            qwi_buffer_release(buffer);
        }
        /* Check the smallest legal tile at the far viewport edge as well. */
        req.tile_x = req.viewport_width - 1u;
        req.tile_y = req.viewport_height - 1u;
        req.tile_width = 1u;
        req.tile_height = 1u;
        check_estimate_render(view, req);
        qwi_view_release(view);
        qwi_source_release(source);
        free(bytes);
    }

    /* STORED view of orient6: stored dims, no applied flag, same decoded bytes */
    {
        size_t size = 0u;
        uint8_t *bytes = load_corpus("jpg/orient6-32x20.jpg", &size);
        QwiSource *source = NULL;
        QwiView *view = NULL;
        QwiViewOptions options = view_options_init();
        QwiViewRequest req = base_request(32u, 20u);
        QwiViewCost cost = view_cost_init();
        QwiViewResult res = view_result_init();
        QwiBuffer *buffer = NULL;
        options.orientation = (uint32_t)QWI_ORIENTATION_STORED;
        CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
        CHECK_OK(qwi_view_create(context, source, &options, &view));
        CHECK_OK(qwi_view_estimate(view, &req, &cost));
        CHECK(cost.flags == (uint32_t)QWI_VIEW_FLAG_POST_CROP);
        CHECK(cost.decoded_width == 32u && cost.decoded_height == 20u);
        CHECK(cost.display_width == 32u && cost.display_height == 20u);
        CHECK(cost.decoded_bytes == 1920u && cost.working_bytes == 2560u);
        CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
        CHECK(buffer != NULL);
        CHECK(res.width == 32u && res.height == 20u);
        CHECK(res.flags == (uint32_t)QWI_VIEW_FLAG_POST_CROP);
        CHECK(res.decoded_bytes == 1920u);
        if (buffer != NULL) {
            qwi_buffer_release(buffer);
        }
        qwi_view_release(view);
        qwi_source_release(source);
        free(bytes);
    }

    /* readat: estimate must not touch the reader; render does (counted) */
    {
        size_t size = 0u;
        uint8_t *bytes = load_corpus("jpg/photo-513x257-q90-420.jpg", &size);
        ViewReaderState state;
        QwiSource *source = NULL;
        QwiView *view = NULL;
        QwiSourceInfo before;
        QwiSourceInfo after_estimate;
        QwiSourceInfo after_render;
        QwiViewRequest req = base_request(64u, 64u);
        QwiViewCost cost = view_cost_init();
        QwiViewResult res = view_result_init();
        QwiBuffer *buffer = NULL;
        unsigned long calls_after_open;

        memset(&state, 0, sizeof(state));
        state.data = bytes;
        state.size = size;
        CHECK_OK(qwi_source_open_readat(context, (uint64_t)size, qwi_view_test_read_at, &state,
                                        NULL, &source));
        CHECK_OK(qwi_view_create(context, source, NULL, &view));
        memset(&before, 0, sizeof(before));
        before.struct_size = (uint32_t)sizeof(before);
        before.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &before));
        calls_after_open = state.calls;
        CHECK(state.calls > 0u);
        CHECK_OK(qwi_view_estimate(view, &req, &cost));
        CHECK(state.calls == calls_after_open); /* estimate did not read */
        memset(&after_estimate, 0, sizeof(after_estimate));
        after_estimate.struct_size = (uint32_t)sizeof(after_estimate);
        after_estimate.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &after_estimate));
        CHECK(after_estimate.requested_bytes == before.requested_bytes);
        CHECK(after_estimate.read_bytes == before.read_bytes);

        CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
        CHECK(buffer != NULL);
        CHECK(state.calls > calls_after_open);
        memset(&after_render, 0, sizeof(after_render));
        after_render.struct_size = (uint32_t)sizeof(after_render);
        after_render.version = (uint32_t)QWI_BROWSE_API_VERSION;
        CHECK_OK(qwi_source_info(source, &after_render));
        CHECK(after_render.requested_bytes > after_estimate.requested_bytes);
        CHECK(after_render.read_bytes == after_render.requested_bytes);
        CHECK(state.violations == 0u);
        CHECK(res.decoded_bytes == cost.decoded_bytes);
        if (buffer != NULL) {
            qwi_buffer_release(buffer);
        }
        qwi_view_release(view);
        qwi_source_release(source);
        free(bytes);
    }
    qwi_context_release(context);
}

/* ------------------------------------------------------------------------- */
/* budget refusals: pre-flight, nothing published, handle reusable            */
/* ------------------------------------------------------------------------- */


/* ------------------------------------------------------------------------- */
/* lifetime: view owns a source reference; context-release cleanup           */
/* ------------------------------------------------------------------------- */

static void test_view_lifetime(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    QwiSource *source = NULL;
    QwiSource *shared = NULL;
    QwiContext *target = NULL;
    QwiView *view = NULL;
    QwiViewRequest req = base_request(9u, 7u);
    QwiViewCost cost = view_cost_init();
    QwiViewResult res = view_result_init();
    QwiBuffer *buffer = NULL;

    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    qwi_source_release(source); /* the view keeps the content alive */
    source = NULL;
    CHECK_OK(qwi_view_estimate(view, &req, &cost));
    CHECK_OK(qwi_view_render(view, &req, &buffer, &res));
    CHECK(buffer != NULL && res.width == 9u && res.height == 7u);
    if (buffer != NULL) {
        qwi_buffer_release(buffer);
        buffer = NULL;
    }

    /* a view may also be created on a shared source in another context */
    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    CHECK_OK(qwi_context_create(NULL, &target));
    CHECK_OK(qwi_source_share(source, target, &shared));
    {
        QwiView *shared_view = NULL;
        CHECK_OK(qwi_view_create(target, shared, NULL, &shared_view));
        qwi_source_release(shared);
        shared = NULL;
        CHECK_OK(qwi_view_render(shared_view, &req, &buffer, &res));
        CHECK(buffer != NULL);
        if (buffer != NULL) {
            qwi_buffer_release(buffer);
            buffer = NULL;
        }
        qwi_view_release(shared_view);
    }
    qwi_view_release(view);
    view = NULL;
    qwi_context_release(target);
    qwi_context_release(context);

    /* context release with a live view (do not release it) must clean up */
    {
        QwiContext *ctx = new_context();
        QwiSource *s = NULL;
        QwiView *v = NULL;
        CHECK_OK(qwi_source_open_bytes(ctx, bytes, size, NULL, &s));
        CHECK_OK(qwi_view_create(ctx, s, NULL, &v));
        CHECK(v != NULL);
        qwi_context_release(ctx);
    }
    free(bytes);
}

int main(void)
{
    test_view_argument_validation();
    test_orientation_views();
    test_orientation_mapping_independent();
    test_scales();
    test_fallback_noninteger_scales();
    test_origins();
    test_extreme_scales();
    test_alpha_png_tiles();
    test_frames();
    test_estimate_parity();
    test_view_lifetime();
    TEST_MAIN_REPORT("qwi_view_test");
}
