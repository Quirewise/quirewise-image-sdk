/* Shared helpers for the M6-2 view tests: qwi_view_test.c and
 * qwi_view_budget_test.c.  Test-only. */
#ifndef QWI_VIEW_TEST_SUPPORT_H
#define QWI_VIEW_TEST_SUPPORT_H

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

static QwiViewOptions view_options_init(void)
{
    QwiViewOptions options;
    memset(&options, 0, sizeof(options));
    options.struct_size = (uint32_t)sizeof(options);
    options.version = (uint32_t)QWI_BROWSE_API_VERSION;
    options.orientation = (uint32_t)QWI_ORIENTATION_APPLY;
    options.colour_policy = (uint32_t)QWI_COLOUR_CODEC_RGBA8;
    return options;
}

static QwiViewRequest base_request(uint32_t vw, uint32_t vh)
{
    QwiViewRequest req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.version = (uint32_t)QWI_BROWSE_API_VERSION;
    req.viewport_width = vw;
    req.viewport_height = vh;
    req.scale_num = 1u;
    req.scale_den = 1u;
    return req;
}

static QwiViewResult view_result_init(void)
{
    QwiViewResult result;
    memset(&result, 0, sizeof(result));
    result.struct_size = (uint32_t)sizeof(result);
    result.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return result;
}

static QwiViewCost view_cost_init(void)
{
    QwiViewCost cost;
    memset(&cost, 0, sizeof(cost));
    cost.struct_size = (uint32_t)sizeof(cost);
    cost.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return cost;
}

static QwiBudget budget_init(void)
{
    QwiBudget budget;
    memset(&budget, 0, sizeof(budget));
    budget.struct_size = (uint32_t)sizeof(budget);
    budget.version = (uint32_t)QWI_BROWSE_API_VERSION;
    return budget;
}

/* ------------------------------------------------------------------------- */
/* independent frozen-geometry reference                                     */
/* ------------------------------------------------------------------------- */

static int64_t ref_floor_q32(int64_t value)
{
    int64_t quotient = value / INT64_C(4294967296);
    if (value % INT64_C(4294967296) < 0) {
        quotient -= 1;
    }
    return quotient;
}

static uint64_t ref_scaled(uint32_t dim, uint32_t num, uint32_t den)
{
    uint64_t product = (uint64_t)dim * (uint64_t)num;
    uint64_t result = (product + (uint64_t)den / 2u) / (uint64_t)den;
    return result < 1u ? 1u : result;
}

/* Reference output for one view request using only 64-bit arithmetic (for
 * the non-extreme request values used with it). */
static void ref_tile(const uint8_t *raster, uint32_t dw, uint32_t dh,
                     const QwiViewRequest *req, uint32_t tile_w, uint32_t tile_h, uint8_t *out)
{
    uint64_t sw = ref_scaled(dw, req->scale_num, req->scale_den);
    uint64_t sh = ref_scaled(dh, req->scale_num, req->scale_den);
    int64_t x0 = ref_floor_q32(req->origin_x_q32) + (int64_t)req->tile_x;
    int64_t y0 = ref_floor_q32(req->origin_y_q32) + (int64_t)req->tile_y;
    uint32_t oy, ox;

    for (oy = 0u; oy < tile_h; ++oy) {
        int64_t sy = y0 + (int64_t)oy;
        for (ox = 0u; ox < tile_w; ++ox) {
            int64_t sx = x0 + (int64_t)ox;
            uint8_t *dst = out + ((size_t)oy * tile_w + ox) * 4u;
            if (sx >= 0 && (uint64_t)sx < sw && sy >= 0 && (uint64_t)sy < sh) {
                /* Canonical v2 mapping: the rounded scaled dims are the
                 * denominator (source = floor((2*scaled+1)*dim/(2*sw))). */
                uint64_t dx = ((uint64_t)(2 * sx + 1) * (uint64_t)dw) / (2u * sw);
                uint64_t dy = ((uint64_t)(2 * sy + 1) * (uint64_t)dh) / (2u * sh);
                if (dx > dw - 1u) {
                    dx = dw - 1u;
                }
                if (dy > dh - 1u) {
                    dy = dh - 1u;
                }
                memcpy(dst, raster + ((size_t)dy * dw + (size_t)dx) * 4u, 4u);
            } else {
                memset(dst, 0, 4u);
            }
        }
    }
}

static uint8_t *copy_buffer(QwiBuffer *buffer, size_t *out_size)
{
    const uint8_t *data = qwi_buffer_data(buffer, out_size);
    uint8_t *copy;
    if (data == NULL) {
        return NULL;
    }
    copy = (uint8_t *)malloc(*out_size > 0u ? *out_size : 1u);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, data, *out_size);
    return copy;
}

/* Render with a correctly initialised result; returns a malloc'ed copy. */
static uint8_t *render_whole(QwiView *view, QwiViewRequest request, QwiViewResult *result,
                             size_t *out_size)
{
    QwiBuffer *buffer = NULL;
    uint8_t *copy;
    memset(result, 0, sizeof(*result));
    result->struct_size = (uint32_t)sizeof(*result);
    result->version = (uint32_t)QWI_BROWSE_API_VERSION;
    *out_size = 0u;
    CHECK_OK(qwi_view_render(view, &request, &buffer, result));
    if (buffer == NULL) {
        return NULL;
    }
    copy = copy_buffer(buffer, out_size);
    qwi_buffer_release(buffer);
    return copy;
}

/* Thumbnail reference (M6-1 path, lead-verified) at an exact box. */
static uint8_t *thumbnail_copy(QwiSource *source, uint32_t frame, uint32_t box_w,
                               uint32_t box_h, uint32_t orientation, uint32_t *out_w,
                               uint32_t *out_h, size_t *out_size, uint64_t *out_decoded)
{
    QwiThumbnailOptions options = QWI_THUMBNAIL_OPTIONS_INIT;
    QwiThumbnailInfo info;
    QwiBuffer *buffer = NULL;
    uint8_t *copy = NULL;

    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    info.version = (uint32_t)QWI_BROWSE_API_VERSION;
    options.box_width = box_w;
    options.box_height = box_h;
    options.frame = frame;
    options.orientation = orientation;
    CHECK_OK(qwi_source_thumbnail(source, &options, &buffer, &info));
    if (buffer != NULL) {
        copy = copy_buffer(buffer, out_size);
        qwi_buffer_release(buffer);
    }
    *out_w = info.width;
    *out_h = info.height;
    if (out_decoded != NULL) {
        *out_decoded = info.decoded_bytes;
    }
    return copy;
}

/* Render the whole viewport once and each tile; every tile must equal the
 * matching crop of the whole-viewport render byte-for-byte. */
static void check_view_tiles(QwiView *view, QwiViewRequest whole, uint32_t step_x,
                             uint32_t step_y)
{
    QwiViewResult whole_result;
    size_t whole_size = 0u;
    uint8_t *whole_pixels;
    uint32_t ty, tx;
    uint32_t vw = whole.viewport_width;
    uint32_t vh = whole.viewport_height;

    whole_pixels = render_whole(view, whole, &whole_result, &whole_size);
    CHECK(whole_pixels != NULL);
    if (whole_pixels == NULL) {
        return;
    }
    CHECK(whole_result.width == vw && whole_result.height == vh);
    CHECK(whole_size == (size_t)vw * vh * 4u);

    for (ty = 0u; ty < vh; ty += step_y) {
        uint32_t th = (vh - ty < step_y) ? (vh - ty) : step_y;
        for (tx = 0u; tx < vw; tx += step_x) {
            uint32_t tw = (vw - tx < step_x) ? (vw - tx) : step_x;
            QwiViewRequest tile = whole;
            QwiViewResult tile_result = view_result_init();
            QwiBuffer *tile_buffer = NULL;
            size_t tile_size = 0u;
            const uint8_t *tile_pixels;
            uint32_t row;

            tile.tile_x = tx;
            tile.tile_y = ty;
            tile.tile_width = tw;
            tile.tile_height = th;
            CHECK_OK(qwi_view_render(view, &tile, &tile_buffer, &tile_result));
            CHECK(tile_buffer != NULL);
            if (tile_buffer == NULL) {
                continue;
            }
            CHECK(tile_result.width == tw && tile_result.height == th);
            tile_pixels = qwi_buffer_data(tile_buffer, &tile_size);
            CHECK(tile_size == (size_t)tw * th * 4u);
            if (tile_pixels != NULL && tile_size == (size_t)tw * th * 4u) {
                for (row = 0u; row < th; ++row) {
                    CHECK(memcmp(tile_pixels + (size_t)row * tw * 4u,
                                 whole_pixels + (size_t)(ty + row) * vw * 4u + (size_t)tx * 4u,
                                 (size_t)tw * 4u) == 0);
                }
            }
            qwi_buffer_release(tile_buffer);
        }
    }
    free(whole_pixels);
}

#endif /* QWI_VIEW_TEST_SUPPORT_H */
