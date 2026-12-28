/* M6-2 view: read-only viewport / tile / rational-scale rendering.
 *
 * The SDK owns the frozen geometry and the budget pre-flight.  The full-frame
 * decode is delegated to the Image browse API (M6-1 thumbnail entry at the
 * exact display/stored dims); every view path is decode-then-crop, reported
 * honestly as QWI_VIEW_FLAG_POST_CROP.  NATIVE_REGION is never set.
 */
#include "qwi_internal.h"

#include <stdlib.h>
#include <string.h>

void qwi__view_unref(QwiViewObj *view)
{
    uint32_t remaining;

    if (view == NULL) {
        return;
    }
    remaining = __atomic_sub_fetch(&view->refs, 1u, __ATOMIC_SEQ_CST);
    if (remaining != 0u) {
        return;
    }
    if (view->source != NULL) {
        qwi__source_unref(view->source);
        view->source = NULL;
    }
    free(view);
}

void qwi__view_payload_free(void *payload)
{
    qwi__view_unref((QwiViewObj *)payload);
}

/* ------------------------------------------------------------------------- */
/* 64-bit-safe arithmetic                                                    */
/* ------------------------------------------------------------------------- */

/* floor(value / 2^32) for a signed Q32.32 value (arithmetic floor, no
 * implementation-defined shift of negative values). */
static int64_t qwi_floor_q32(int64_t value)
{
    const int64_t unit = INT64_C(4294967296);
    int64_t quotient = value / unit;
    int64_t remainder = value % unit;

    if (remainder < 0) {
        quotient -= 1;
    }
    return quotient;
}

/* min(cap, floor(a * m / b)) without overflow; b must be > 0. */
static uint64_t qwi_muldiv_cap(uint64_t a, uint64_t m, uint64_t b, uint64_t cap)
{
#if defined(__SIZEOF_INT128__)
    __extension__ typedef unsigned __int128 qwi_u128;
    qwi_u128 value = (qwi_u128)a * (qwi_u128)m / (qwi_u128)b;
    if (value >= (qwi_u128)cap) {
        return cap;
    }
    return (uint64_t)value;
#else
    /* Portable fallback: split a*m/b into whole and fractional parts and use
     * a bit-serial division for the fractional part (exact, no overflow). */
    uint64_t q = a / b;
    uint64_t r = a % b;
    uint64_t high = 0u;
    uint64_t limit;
    uint64_t out = 0u;
    uint64_t rem = 0u;
    int i;

    if (m == 0u) {
        return 0u;
    }
    if (q != 0u) {
        if (q > UINT64_MAX / m) {
            return cap;
        }
        high = q * m;
        if (high >= cap) {
            return cap;
        }
    }
    limit = cap - high;
    for (i = 63; i >= 0; --i) {
        uint64_t add = ((m >> i) & 1u) != 0u ? r : 0u;
        uint64_t v = rem * 2u + add; /* < 3*b: b <= 2^33 in this use */
        uint64_t extra = v / b;
        rem = v % b;
        if (out > (limit - 1u) / 2u) {
            return cap;
        }
        out = out * 2u + extra;
        if (out >= limit) {
            return cap;
        }
    }
    return high + out;
#endif
}

/* sw = max(1, floor((dw*num + floor(den/2))/den)).  den > 0; dw*num always
 * fits in 64 bits because both factors are uint32_t. */
static uint64_t qwi_scaled_dim(uint32_t dim, uint32_t num, uint32_t den)
{
    uint64_t product = (uint64_t)dim * (uint64_t)num;
    uint64_t quotient = product / (uint64_t)den;
    uint64_t remainder = product % (uint64_t)den;
    uint64_t scaled = quotient + (remainder + (uint64_t)den / 2u) / (uint64_t)den;

    if (scaled < 1u) {
        scaled = 1u;
    }
    return scaled;
}

/* ------------------------------------------------------------------------- */
/* Structure header validation                                               */
/* ------------------------------------------------------------------------- */

static QwiStatus qwi_view_check_header(const void *structure, size_t size)
{
    const uint32_t *fields = (const uint32_t *)structure;

    if (fields[0] != (uint32_t)size) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "structure struct_size is %u, library expects %u", (unsigned)fields[0],
                         (unsigned)size);
    }
    if (fields[1] != (uint32_t)QWI_BROWSE_API_VERSION) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "structure version is %u, library expects %u", (unsigned)fields[1],
                         (unsigned)QWI_BROWSE_API_VERSION);
    }
    return QWI_OK;
}

/* Output structure header check: a mismatch clears the whole structure, like
 * the M6-1 output validators do. */
static QwiStatus qwi_view_out_header(void *out, size_t size)
{
    QwiStatus status = qwi_view_check_header(out, size);
    if (status != QWI_OK) {
        memset(out, 0, size);
    }
    return status;
}

/* ------------------------------------------------------------------------- */
/* Budgets                                                                   */
/* ------------------------------------------------------------------------- */

static uint64_t qwi_budget_mem_ceiling(const QwiContext *context)
{
    return context->max_pixels > UINT64_MAX / 4u ? UINT64_MAX : context->max_pixels * 4u;
}

QwiStatus qwi_context_set_budget(QwiContext *context, const QwiBudget *budget)
{
    uint64_t source_ceiling;
    uint64_t mem_ceiling;
    uint64_t live_ceiling = 4096u;
    uint64_t source, decoded, working, output, cache, jobs;
    QwiStatus status;

    qwi__error_reset("qwi_context_set_budget");
    if (context == NULL || budget == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_context_set_budget requires a context and a budget");
    }
    status = qwi_view_check_header(budget, sizeof(*budget));
    if (status != QWI_OK) {
        return status;
    }
    if (budget->reserved[0] != 0u || budget->reserved[1] != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                         "QwiBudget.reserved must be 0");
    }
    source_ceiling = context->max_encoded_bytes;
    mem_ceiling = qwi_budget_mem_ceiling(context);

    /* Validate every field first: the call is all-or-nothing.  A nonzero value
     * above its hard ceiling is rejected; zero restores the default/inherit
     * value of that category. */
    if (budget->max_source_bytes > source_ceiling) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "budget.source",
                         "max_source_bytes %llu is above the context ceiling %llu",
                         (unsigned long long)budget->max_source_bytes,
                         (unsigned long long)source_ceiling);
    }
    if (budget->max_decoded_bytes > mem_ceiling) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "budget.decoded",
                         "max_decoded_bytes %llu is above the context ceiling %llu",
                         (unsigned long long)budget->max_decoded_bytes,
                         (unsigned long long)mem_ceiling);
    }
    if (budget->max_working_bytes > mem_ceiling) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "budget.working",
                         "max_working_bytes %llu is above the context ceiling %llu",
                         (unsigned long long)budget->max_working_bytes,
                         (unsigned long long)mem_ceiling);
    }
    if (budget->max_output_bytes > mem_ceiling) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "budget.output",
                         "max_output_bytes %llu is above the context ceiling %llu",
                         (unsigned long long)budget->max_output_bytes,
                         (unsigned long long)mem_ceiling);
    }
    if (budget->max_cache_bytes > mem_ceiling) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "budget.cache",
                         "max_cache_bytes %llu is above the context ceiling %llu",
                         (unsigned long long)budget->max_cache_bytes,
                         (unsigned long long)mem_ceiling);
    }
    if (budget->max_live_jobs > live_ceiling) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "budget.live_jobs",
                         "max_live_jobs %llu is above the ceiling %llu",
                         (unsigned long long)budget->max_live_jobs,
                         (unsigned long long)live_ceiling);
    }

    source = budget->max_source_bytes != 0u ? budget->max_source_bytes : source_ceiling;
    decoded = budget->max_decoded_bytes != 0u ? budget->max_decoded_bytes : mem_ceiling;
    working = budget->max_working_bytes != 0u ? budget->max_working_bytes : mem_ceiling;
    output = budget->max_output_bytes != 0u ? budget->max_output_bytes : mem_ceiling;
    cache = budget->max_cache_bytes; /* 0 = default: no retention */
    jobs = budget->max_live_jobs;    /* 0 = default scheduling */

    context->budget_source_bytes = source;
    context->budget_decoded_bytes = decoded;
    context->budget_working_bytes = working;
    context->budget_output_bytes = output;
    context->budget_cache_bytes = cache;
    context->budget_live_jobs = jobs;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Planning: validate the request, compute geometry and required bytes      */
/* ------------------------------------------------------------------------- */

QwiStatus qwi__view_plan(QwiViewObj *view, const QwiViewRequest *request,
                          QwiViewPlan *plan)
{
    const QwiSourceInfo *info = &view->source->info;
    QwiFrameInfo frame;
    QwiStatus status;
    uint64_t product;
    uint64_t scaled_w, scaled_h;
    uint64_t decoded;
    uint64_t working;
    uint64_t output;
    uint32_t tile_x, tile_y, tile_w, tile_h;
    uint32_t fdw, fdh;
    int apply;

    memset(plan, 0, sizeof(*plan));
    if (request == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_view_render requires a QwiViewRequest");
    }
    status = qwi_view_check_header(request, sizeof(*request));
    if (status != QWI_OK) {
        return status;
    }
    if (request->reserved[0] != 0u || request->reserved[1] != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                         "QwiViewRequest.reserved must be 0");
    }
    if ((request->flags & ~(uint32_t)QWI_VIEW_REQUEST_PREFETCH) != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown QwiViewRequest flags %u", (unsigned)request->flags);
    }
    if (request->viewport_width == 0u || request->viewport_height == 0u) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "view.viewport",
                         "viewport_width and viewport_height must both be > 0");
    }
    if (request->scale_num == 0u || request->scale_den == 0u) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "view.scale",
                         "scale_num and scale_den must both be > 0");
    }

    /* Resolve the tile: all four zero means the whole viewport. */
    if (request->tile_x == 0u && request->tile_y == 0u && request->tile_width == 0u &&
        request->tile_height == 0u) {
        tile_x = 0u;
        tile_y = 0u;
        tile_w = request->viewport_width;
        tile_h = request->viewport_height;
    } else {
        if (request->tile_width == 0u || request->tile_height == 0u) {
            return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "view.tile",
                             "a non-zero tile must be non-empty (width and height > 0)");
        }
        if ((uint64_t)request->tile_x + (uint64_t)request->tile_width >
                (uint64_t)request->viewport_width ||
            (uint64_t)request->tile_y + (uint64_t)request->tile_height >
                (uint64_t)request->viewport_height) {
            return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "view.tile",
                             "tile rectangle lies outside the viewport");
        }
        tile_x = request->tile_x;
        tile_y = request->tile_y;
        tile_w = request->tile_width;
        tile_h = request->tile_height;
    }

    if (request->frame >= info->frame_count) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "frame.index",
                         "frame index %u is outside 0..%u", (unsigned)request->frame,
                         (unsigned)info->frame_count);
    }

    apply = view->orientation == (uint32_t)QWI_ORIENTATION_APPLY;
    if (info->frame_count == 1u && info->has_cover == 0u) {
        /* A single non-cover frame has the source display dims.  Taking them
         * from the parsed source facts keeps qwi_view_estimate free of any
         * reader access for single-frame positional sources. */
        fdw = info->display_width;
        fdh = info->display_height;
    } else {
        uint32_t fdw_local;
        uint32_t fdh_local;
        memset(&frame, 0, sizeof(frame));
        frame.struct_size = (uint32_t)sizeof(frame);
        frame.version = (uint32_t)QWI_BROWSE_API_VERSION;
        status = qwi__source_frame_info_payload(view->source, request->frame, &frame);
        if (status != QWI_OK) {
            return status;
        }
        fdw_local = frame.display_width;
        fdh_local = frame.display_height;
        fdw = fdw_local;
        fdh = fdh_local;
    }

    if ((info->flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_WILL_APPLY) != 0u) {
        /* A raw EXIF transform is pending: the stored decode raster has the
         * source stored dims (single-frame JPEG in the frozen corpus). */
        plan->dec_w = info->stored_width;
        plan->dec_h = info->stored_height;
    } else {
        /* Decoders that already return upright pixels decode each frame at
         * its display dims (TIFF pages differ per frame). */
        plan->dec_w = fdw;
        plan->dec_h = fdh;
    }
    if (apply) {
        plan->dw = fdw;
        plan->dh = fdh;
    } else {
        plan->dw = plan->dec_w;
        plan->dh = plan->dec_h;
    }
    if (plan->dw == 0u || plan->dh == 0u || plan->dec_w == 0u || plan->dec_h == 0u) {
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "the frame has no decodable pixels");
    }

    scaled_w = qwi_scaled_dim(plan->dw, request->scale_num, request->scale_den);
    scaled_h = qwi_scaled_dim(plan->dh, request->scale_num, request->scale_den);
    plan->sw = scaled_w;
    plan->sh = scaled_h;
    plan->tile_x = tile_x;
    plan->tile_y = tile_y;
    plan->tile_w = tile_w;
    plan->tile_h = tile_h;
    plan->apply_orientation = apply;
    plan->image_frame_index =
        info->has_cover != 0u
            ? (request->frame == 0u ? (uint32_t)QWIMAGE_PIXELS_DEFAULT_FRAME
                                    : (uint32_t)(request->frame - 1u))
            : request->frame;

    plan->flags = (uint32_t)QWI_VIEW_FLAG_POST_CROP;
    if (scaled_w != (uint64_t)plan->dw || scaled_h != (uint64_t)plan->dh) {
        plan->flags |= (uint32_t)QWI_VIEW_FLAG_SCALED;
    }
    if (apply && (info->flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_WILL_APPLY) != 0u) {
        plan->flags |= (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED;
    }
    plan->frame = frame;

    /* required bytes (the same numbers estimate reports and render uses) */
    product = (uint64_t)plan->dec_w * (uint64_t)plan->dec_h; /* two uint32: fits */
    if (view->source->decoded_bpp != 0u && product > UINT64_MAX / view->source->decoded_bpp) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.decoded",
                         "the required decoded raster size overflows 64 bits");
    }
    decoded = product * (uint64_t)view->source->decoded_bpp;
    product = (uint64_t)plan->dw * (uint64_t)plan->dh;
    if (product > UINT64_MAX / 4u) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.working",
                         "the required working raster size overflows 64 bits");
    }
    working = product * 4u;
    product = (uint64_t)tile_w * (uint64_t)tile_h;
    if (product > UINT64_MAX / 4u) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.output",
                         "the output tile size overflows 64 bits");
    }
    output = product * 4u;
    plan->decoded_bytes = decoded;
    plan->working_bytes = working;
    plan->output_bytes = output;

    /* Budget pre-flight, before any full-frame decode or allocation:
     * source -> decoded -> working -> output. */
    if (view->source->info.total_bytes > view->context->budget_source_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.source",
                         "source of %llu bytes exceeds the budget.max_source_bytes %llu",
                         (unsigned long long)view->source->info.total_bytes,
                         (unsigned long long)view->context->budget_source_bytes);
    }
    if (decoded > view->context->budget_decoded_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.decoded",
                         "required decoded bytes %llu exceed budget.max_decoded_bytes %llu",
                         (unsigned long long)decoded,
                         (unsigned long long)view->context->budget_decoded_bytes);
    }
    if (working > view->context->budget_working_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.working",
                         "required working bytes %llu exceed budget.max_working_bytes %llu",
                         (unsigned long long)working,
                         (unsigned long long)view->context->budget_working_bytes);
    }
    /* Output size against the context limits, then the output budget. */
    if (tile_w > view->context->max_dimension || tile_h > view->context->max_dimension) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "the output tile %ux%u exceeds max_dimension %u", (unsigned)tile_w,
                         (unsigned)tile_h, (unsigned)view->context->max_dimension);
    }
    if (product > view->context->max_pixels) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                         "the output tile has %llu pixels, above max_pixels %llu",
                         (unsigned long long)product,
                         (unsigned long long)view->context->max_pixels);
    }
    if (output > view->context->budget_output_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.output",
                         "required output bytes %llu exceed budget.max_output_bytes %llu",
                         (unsigned long long)output,
                         (unsigned long long)view->context->budget_output_bytes);
    }
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Public entries                                                            */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_view_create(QwiContext *context, const QwiSource *source,
                          const QwiViewOptions *options, QwiView **out_view)
{
    QwiViewOptions opts;
    QwiViewObj *view;
    QwiSource *resolved;
    QwiHandle *handle;
    QwiStatus status;

    qwi__error_reset("qwi_view_create");
    if (out_view != NULL) {
        *out_view = NULL;
    }
    if (context == NULL || source == NULL || out_view == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_view_create requires a context, a source and an output view");
    }
    if (qwi__context_is_shutdown(context)) {
        return qwi__fail_context_closed();
    }
    resolved = (QwiSource *)qwi__resolve_handle(source, QWI_HANDLE_SOURCE);
    if (resolved == NULL) {
        return qwi__last_status();
    }
    memset(&opts, 0, sizeof(opts));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.version = (uint32_t)QWI_BROWSE_API_VERSION;
    opts.orientation = (uint32_t)QWI_ORIENTATION_APPLY;
    opts.colour_policy = (uint32_t)QWI_COLOUR_CODEC_RGBA8;
    if (options != NULL) {
        uint32_t options_size = options->struct_size;
        const uint32_t *raw = (const uint32_t *)(const void *)options;
        if (options_size != (uint32_t)sizeof(*options) && options_size != 36u) {
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                             "QwiViewOptions struct_size is %u, library expects %u (or legacy 36)",
                             (unsigned)options_size, (unsigned)sizeof(*options));
        }
        if (options->version != (uint32_t)QWI_BROWSE_API_VERSION) {
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                             "QwiViewOptions version is %u, library expects %u",
                             (unsigned)options->version, (unsigned)QWI_BROWSE_API_VERSION);
        }
        if (options->flags != 0u) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                             "QwiViewOptions.flags must be 0 in this revision");
        }
        if (options_size == 36u) {
            /* M6-2 legacy layout: reserved[4] at offsets 20..35, cache=NULL, revision=0. */
            if (raw[5] != 0u || raw[6] != 0u || raw[7] != 0u || raw[8] != 0u) {
                return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                                 "browse.reserved", "QwiViewOptions.reserved must be 0");
            }
            opts.cache = NULL;
            opts.revision = 0u;
        } else {
            if (options->reserved0 != 0u) {
                return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                                 "browse.reserved", "QwiViewOptions.reserved0 must be 0");
            }
            if (options->cache != NULL) {
                QwiHandle *cache_handle = (QwiHandle *)(uintptr_t)options->cache;
                if ((QwiCache *)qwi__resolve_handle(options->cache, QWI_HANDLE_CACHE) == NULL) {
                    return qwi__last_status();
                }
                if (cache_handle->context != context) {
                    return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                                     "argument.context",
                                     "the cache belongs to a different context");
                }
            }
            opts.cache = options->cache;
            opts.revision = options->revision;
        }
        opts.orientation = options->orientation;
        opts.colour_policy = options->colour_policy;
        if (options->orientation != (uint32_t)QWI_ORIENTATION_APPLY &&
            options->orientation != (uint32_t)QWI_ORIENTATION_STORED) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                             "unknown view orientation policy %u", (unsigned)options->orientation);
        }
        if (options->colour_policy != (uint32_t)QWI_COLOUR_CODEC_RGBA8) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                             "only QWI_COLOUR_CODEC_RGBA8 is implemented");
        }
    }
    view = (QwiViewObj *)calloc(1u, sizeof(*view));
    if (view == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a view");
    }
    view->context = context;
    view->source = resolved;
    view->orientation = opts.orientation;
    view->colour_policy = opts.colour_policy;
    view->generation = 0u;
    view->refs = 1u;
    view->cache = opts.cache;
    view->revision = opts.revision;
    resolved->refs++; /* the view keeps the immutable content alive */
    handle = qwi__handle_new(context, QWI_HANDLE_VIEW, view);
    if (handle == NULL) {
        status = qwi__last_status();
        view->refs = 2u;
        qwi__view_unref(view); /* drops view's source ref and frees */
        return status;
    }
    *out_view = (QwiView *)handle;
    return QWI_OK;
}

void qwi_view_release(QwiView *view)
{
    qwi__error_reset("qwi_view_release");
    qwi__release_handle(view, QWI_HANDLE_VIEW);
}

QwiStatus qwi_view_estimate(const QwiView *view, const QwiViewRequest *request,
                            QwiViewCost *out_cost)
{
    QwiViewObj *resolved;
    QwiViewPlan plan;
    QwiStatus status;

    qwi__error_reset("qwi_view_estimate");
    if (out_cost == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_view_estimate requires a non-NULL QwiViewCost");
    }
    status = qwi_view_out_header(out_cost, sizeof(*out_cost));
    if (status != QWI_OK) {
        return status;
    }
    resolved = (QwiViewObj *)qwi__resolve_handle(view, QWI_HANDLE_VIEW);
    if (resolved == NULL) {
        memset(out_cost, 0, sizeof(*out_cost));
        return qwi__last_status();
    }
    status = qwi__view_plan(resolved, request, &plan);
    if (status != QWI_OK) {
        memset(out_cost, 0, sizeof(*out_cost));
        return status;
    }
    if ((request->flags & (uint32_t)QWI_VIEW_REQUEST_PREFETCH) != 0u) {
        memset(out_cost, 0, sizeof(*out_cost));
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "QWI_VIEW_REQUEST_PREFETCH is only valid for qwi_executor_submit");
    }
    memset(out_cost, 0, sizeof(*out_cost));
    out_cost->struct_size = (uint32_t)sizeof(*out_cost);
    out_cost->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out_cost->frame = request->frame;
    out_cost->flags = plan.flags;
    out_cost->decoded_width = plan.dec_w;
    out_cost->decoded_height = plan.dec_h;
    out_cost->display_width = plan.dw;
    out_cost->display_height = plan.dh;
    out_cost->scaled_width = plan.sw > UINT32_MAX ? UINT32_MAX : (uint32_t)plan.sw;
    out_cost->scaled_height = plan.sh > UINT32_MAX ? UINT32_MAX : (uint32_t)plan.sh;
    out_cost->output_width = plan.tile_w;
    out_cost->output_height = plan.tile_h;
    out_cost->decoded_bytes = plan.decoded_bytes;
    out_cost->working_bytes = plan.working_bytes;
    out_cost->output_bytes = plan.output_bytes;
    out_cost->cache_bytes = 0u;
    return QWI_OK;
}

static void qwi_view_result_fill(QwiViewResult *out_result, uint64_t generation,
                                 const QwiViewPlan *plan, const QwiViewRequest *request,
                                 uint32_t flags, uint64_t decoded_bytes,
                                 uint64_t working_bytes, uint64_t cache_bytes)
{
    memset(out_result, 0, sizeof(*out_result));
    out_result->struct_size = (uint32_t)sizeof(*out_result);
    out_result->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out_result->width = plan->tile_w;
    out_result->height = plan->tile_h;
    out_result->frame = request->frame;
    out_result->flags = flags;
    out_result->generation = generation;
    out_result->decoded_bytes = decoded_bytes;
    out_result->working_bytes = working_bytes;
    out_result->output_bytes = plan->output_bytes;
    out_result->cache_bytes = cache_bytes;
}

/* Execute an already-validated plan: cache lookup -> decode+map (or cache
 * store).  The caller has bumped the view generation (sync render) or the
 * submit did (job); generation is the value reported in the result. */
QwiStatus qwi__view_execute(QwiViewObj *view, const QwiViewRequest *request,
                            const QwiViewPlan *plan, uint64_t generation,
                            QwImagePixelsCancelFn cancel, void *cancel_context,
                            QwiBuffer **out_buffer, QwiViewResult *out_result)
{
    QwiStatus status;
    QwiCacheKey key;
    int cacheable = 0;
    uint8_t *cached_pixels = NULL;
    size_t cached_size = 0u;
    uint64_t cache_bytes = 0u;
    QwImagePixels image;
    QwImagePixelsStats stats;
    uint8_t *pixels;
    size_t out_size;
    uint32_t ox, oy;
    int64_t origin_x, origin_y;
    QwiBuffer *buffer;

    if (out_result != NULL) {
        memset(out_result, 0, sizeof(*out_result));
    }
    if (view->cache != NULL &&
        (view->source->info.flags & (uint32_t)QWI_SOURCE_FLAG_CONTENT_TAG_KNOWN) != 0u) {
        QwiHandle *cache_handle = (QwiHandle *)(uintptr_t)view->cache;
        if (cache_handle->kind == (uint32_t)QWI_HANDLE_CACHE && cache_handle->released == 0u &&
            cache_handle->payload != NULL) {
            memset(&key, 0, sizeof(key));
            key.content_tag = view->source->info.content_tag;
            key.total_size = view->source->info.total_bytes;
            key.revision = view->revision;
            key.frame = request->frame;
            key.orientation = view->orientation;
            key.colour_policy = view->colour_policy;
            key.kind = 1u;
            key.scale_num = request->scale_num;
            key.scale_den = request->scale_den;
            key.viewport_w = request->viewport_width;
            key.viewport_h = request->viewport_height;
            key.tile_x = plan->tile_x;
            key.tile_y = plan->tile_y;
            key.tile_w = plan->tile_w;
            key.tile_h = plan->tile_h;
            key.origin_x = request->origin_x_q32;
            key.origin_y = request->origin_y_q32;
            cacheable = 1;
            if (qwi__cache_lookup(view->cache, &key, &cached_pixels, &cached_size) != 0) {
                buffer = NULL;
                if (cached_pixels != NULL) {
                    buffer = qwi__buffer_new(view->context, cached_pixels, cached_size,
                                             (uint32_t)QWI_BUFFER_RGBA8, plan->tile_w,
                                             plan->tile_h, free, cached_pixels);
                }
                if (buffer == NULL) {
                    if (out_result != NULL) {
                        memset(out_result, 0, sizeof(*out_result));
                    }
                    return qwi__last_status();
                }
                qwi__acct_counter(view->context, QWI_ACCT_CTR_COPY, 1u);
                *out_buffer = buffer;
                if (out_result != NULL) {
                    qwi_view_result_fill(out_result, generation, plan, request,
                                         plan->flags | (uint32_t)QWI_VIEW_FLAG_FROM_CACHE, 0u, 0u,
                                         (uint64_t)cached_size);
                }
                return QWI_OK;
            }
        }
    }

    memset(&image, 0, sizeof(image));
    memset(&stats, 0, sizeof(stats));
    qwi__acct_add(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
    qwi__acct_add(view->context, QWI_ACCT_WORKING, plan->working_bytes);
    qwi__acct_counter(view->context, QWI_ACCT_CTR_DECODE, 1u);
    status = qwi__source_view_decode(view->source, plan->image_frame_index, plan->dw, plan->dh,
                                     plan->apply_orientation, cancel, cancel_context, &image,
                                     &stats);
    if (status != QWI_OK) {
        qwi__acct_sub(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
        qwi__acct_sub(view->context, QWI_ACCT_WORKING, plan->working_bytes);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return status;
    }
    if (image.format != (int)QWIMAGE_PIXEL_RGBA32 || image.pixels == NULL ||
        image.width != plan->dw || image.height != plan->dh) {
        qwimage_pixels_release(&image);
        qwi__acct_sub(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
        qwi__acct_sub(view->context, QWI_ACCT_WORKING, plan->working_bytes);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "the full-frame decode did not return the expected RGBA32 raster");
    }

    out_size = (size_t)plan->output_bytes;
    pixels = (uint8_t *)malloc(out_size != 0u ? out_size : 1u);
    if (pixels == NULL) {
        qwimage_pixels_release(&image);
        qwi__acct_sub(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
        qwi__acct_sub(view->context, QWI_ACCT_WORKING, plan->working_bytes);
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the view tile (%zu bytes)", out_size);
    }
    memset(pixels, 0, out_size);

    origin_x = qwi_floor_q32(request->origin_x_q32) + (int64_t)plan->tile_x;
    origin_y = qwi_floor_q32(request->origin_y_q32) + (int64_t)plan->tile_y;
    for (oy = 0u; oy < plan->tile_h; ++oy) {
        uint8_t *dst_row = pixels + (size_t)oy * (size_t)plan->tile_w * 4u;
        int64_t sy = origin_y + (int64_t)oy;
        uint32_t dy = 0u;
        int y_inside = sy >= 0 && (uint64_t)sy < plan->sh;
        if (y_inside) {
            uint64_t a = (uint64_t)(2 * sy + 1);
            dy = (uint32_t)qwi_muldiv_cap(a, (uint64_t)request->scale_den,
                                          2u * (uint64_t)request->scale_num,
                                          (uint64_t)plan->dh - 1u);
        }
        for (ox = 0u; ox < plan->tile_w; ++ox) {
            int64_t sx = origin_x + (int64_t)ox;
            uint32_t dx;
            if (!y_inside || sx < 0 || (uint64_t)sx >= plan->sw) {
                continue; /* stays transparent black (0,0,0,0) */
            }
            dx = (uint32_t)qwi_muldiv_cap((uint64_t)(2 * sx + 1), (uint64_t)request->scale_den,
                                          2u * (uint64_t)request->scale_num,
                                          (uint64_t)plan->dw - 1u);
            memcpy(dst_row + (size_t)ox * 4u,
                   image.pixels + (size_t)dy * image.stride + (size_t)dx * 4u, 4u);
            qwi__acct_counter(view->context, QWI_ACCT_CTR_COPY, 1u);
        }
    }
    qwimage_pixels_release(&image);
    qwi__acct_sub(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
    qwi__acct_sub(view->context, QWI_ACCT_WORKING, plan->working_bytes);

    if (cacheable) {
        cache_bytes = qwi__cache_store(view->cache, &key, pixels, out_size);
    }
    buffer = qwi__buffer_new(view->context, pixels, out_size, (uint32_t)QWI_BUFFER_RGBA8,
                             plan->tile_w, plan->tile_h, free, pixels);
    if (buffer == NULL) {
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__last_status(); /* qwi__buffer_new releases the bytes */
    }
    *out_buffer = buffer;
    if (out_result != NULL) {
        qwi_view_result_fill(out_result, generation, plan, request, plan->flags,
                             (uint64_t)stats.decoded_bytes, plan->working_bytes, cache_bytes);
    }
    return QWI_OK;
}

QwiStatus qwi_view_render(QwiView *view, const QwiViewRequest *request,
                          QwiBuffer **out_buffer, QwiViewResult *out_result)
{
    QwiViewObj *resolved;
    QwiViewPlan plan;
    QwiStatus status;
    uint64_t generation;

    qwi__error_reset("qwi_view_render");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_view_render requires a non-NULL out_buffer");
    }
    *out_buffer = NULL;
    if (out_result != NULL) {
        status = qwi_view_out_header(out_result, sizeof(*out_result));
        if (status != QWI_OK) {
            return status;
        }
    }
    resolved = (QwiViewObj *)qwi__resolve_handle(view, QWI_HANDLE_VIEW);
    if (resolved == NULL) {
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__last_status();
    }
    if (qwi__context_is_shutdown(resolved->context)) {
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail_context_closed();
    }
    generation = qwi__atomic_inc64(&resolved->generation);
    status = qwi__view_plan(resolved, request, &plan);
    if (status != QWI_OK) {
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return status;
    }
    if ((request->flags & (uint32_t)QWI_VIEW_REQUEST_PREFETCH) != 0u) {
        if (out_result != NULL) {
            memset(out_result, 0, sizeof(*out_result));
        }
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "QWI_VIEW_REQUEST_PREFETCH is only valid for qwi_executor_submit");
    }
    return qwi__view_execute(resolved, request, &plan, generation, NULL, NULL, out_buffer,
                             out_result);
}
