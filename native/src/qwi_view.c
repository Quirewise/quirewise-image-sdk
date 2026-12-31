/* Read-only viewport / tile / rational-scale rendering.
 *
 * The SDK owns the frozen geometry, the budget pre-flight and the output
 * cache.  M7: reader-backed (positional) sources stream through a persistent
 * per-view Image stream session (plan decides native vs fallback; the session
 * owns the bounded checkpoint index and is serialised per view).  When the
 * installed Image headers have no plan/session surface, the earlier stateless
 * PNG-only streaming path is used.  Unsupported layouts fall back to a
 * budget-accounted full-frame decode reported truthfully as POST_CROP; no
 * silent native claim is made.
 */
#include "qwi_internal.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef CRITICAL_SECTION QwiViewLock;
static void qwi_view_lock_init(QwiViewLock *lock)
{
    InitializeCriticalSection(lock);
}
static void qwi_view_lock_destroy(QwiViewLock *lock)
{
    DeleteCriticalSection(lock);
}
static void qwi_view_lock_acquire(QwiViewLock *lock)
{
    EnterCriticalSection(lock);
}
static void qwi_view_lock_release(QwiViewLock *lock)
{
    LeaveCriticalSection(lock);
}
#else
#include <pthread.h>
typedef pthread_mutex_t QwiViewLock;
static void qwi_view_lock_init(QwiViewLock *lock)
{
    (void)pthread_mutex_init(lock, NULL);
}
static void qwi_view_lock_destroy(QwiViewLock *lock)
{
    (void)pthread_mutex_destroy(lock);
}
static void qwi_view_lock_acquire(QwiViewLock *lock)
{
    (void)pthread_mutex_lock(lock);
}
static void qwi_view_lock_release(QwiViewLock *lock)
{
    (void)pthread_mutex_unlock(lock);
}
#endif

#if !defined(_WIN32)
/* Only path-owned sequential PNG and large JPEG streams use buffering.
 * JPEG uses a small synchronous window. Random-access formats stay direct. */
static int qwi_view_prefetch_allowed(const QwiViewPlan *plan, const QwiSource *source)
{
    return plan->native_stream != 0 && source != NULL &&
           ((plan->stream_path == 3u && strcmp(source->info.format, "png") == 0) ||
            (source->total_size >= 8u * 1024u * 1024u && strcmp(source->info.format, "jpg") == 0));
}
#endif

/* M7: drop one payload reference.  The last holder releases the view; an
 * SDK-internal default cache owned by the view is then released with it.
 * When the drop happens while the context lock is held (job worker) the cache
 * release is deferred to qwi__cache_drain_deferred() at the next safe point;
 * during qwi_context_release (no lock held, context tearing down) it is
 * released immediately. */
static void qwi_view_destroy(QwiViewObj *view, int locked)
{
    QwiContext *context = view->context;
    QwiCache *owned_cache = view->owned_cache;
    QwiSource *source = view->source;

    /* M7: the stream session keeps using the source reader; release it and
     * its session/index working reservation before dropping the source. */
    if (view->session != NULL) {
#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
        qwi__stream_session_release((QwiStreamSession *)view->session);
#endif
        view->session = NULL;
    }
    if (view->session_lock != NULL) {
        QwiViewLock *lock = (QwiViewLock *)view->session_lock;
        qwi_view_lock_destroy(lock);
        free(lock);
        view->session_lock = NULL;
    }
    if (view->session_reserved != 0u && context != NULL) {
        qwi__memory_free(context, QWI_ACCT_WORKING, view->session_reserved);
        view->session_reserved = 0u;
    }
    view->source = NULL;
    view->cache = NULL;
    view->owned_cache = NULL;
    free(view);
    if (source != NULL) {
        qwi__source_unref(source);
    }
    if (owned_cache == NULL || context == NULL) {
        return;
    }
    if (context->releasing != 0u) {
        qwi_cache_release(owned_cache);
    } else if (locked != 0) {
        qwi__cache_defer_release_locked(context, owned_cache);
    } else {
        qwi__cache_defer_release(context, owned_cache);
    }
}

void qwi__view_unref(QwiViewObj *view)
{
    if (view == NULL) {
        return;
    }
    if (__atomic_sub_fetch(&view->refs, 1u, __ATOMIC_SEQ_CST) != 0u) {
        return;
    }
    qwi_view_destroy(view, 0);
}

void qwi__view_unref_locked(QwiViewObj *view)
{
    if (view == NULL) {
        return;
    }
    if (__atomic_sub_fetch(&view->refs, 1u, __ATOMIC_SEQ_CST) != 0u) {
        return;
    }
    qwi_view_destroy(view, 1);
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

#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
/* Build the Image stream request for a planned view request.  At 1:1 with the
 * tile fully inside the image a source window is requested (random-access
 * codecs such as BMP/TIFF do not scan the whole image); otherwise a
 * rational-scale request with a signed scaled origin is used (pixels outside
 * the scaled image are transparent). */
static void qwi_view_stream_request(const QwiViewPlan *plan, const QwiViewRequest *request,
                                    QwImagePixelsCancelFn cancel, void *cancel_context,
                                    QwImagePixelsStreamRequest *out)
{
    int64_t origin_x = qwi_floor_q32(request->origin_x_q32);
    int64_t origin_y = qwi_floor_q32(request->origin_y_q32);
    int64_t sx0 = origin_x + (int64_t)plan->tile_x;
    int64_t sy0 = origin_y + (int64_t)plan->tile_y;
    int window_mode = request->scale_num == request->scale_den && sx0 >= 0 && sy0 >= 0 &&
                      (uint64_t)sx0 + (uint64_t)plan->tile_w <= (uint64_t)plan->dw &&
                      (uint64_t)sy0 + (uint64_t)plan->tile_h <= (uint64_t)plan->dh;

    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->frame_index = plan->image_frame_index;
    /* Request display-oriented pixels when the view applies orientation; Image
     * maps display windows/scaled origins to stored stream tiles and returns
     * upright RGBA (R1 oriented >300 MiB JPEG/TIFF).  Explicit RAW/stored views
     * keep the historical stored-coordinate request. */
    out->orientation = plan->apply_orientation
                           ? (uint32_t)QWIMAGE_ORIENTATION_POLICY_AUTO
                           : (uint32_t)QWIMAGE_ORIENTATION_POLICY_RAW;
    out->out_width = plan->tile_w;
    out->out_height = plan->tile_h;
    out->cancel = cancel;
    out->cancel_context = cancel_context;
    if (window_mode) {
        out->x = (uint32_t)sx0;
        out->y = (uint32_t)sy0;
        out->width = plan->tile_w;
        out->height = plan->tile_h;
        out->sampling = (uint32_t)QWIMAGE_SAMPLE_NEAREST;
    } else {
        out->x = 0u;
        out->y = 0u;
        out->width = plan->dw;
        out->height = plan->dh;
        out->sampling = 2u;
        out->scale_num = request->scale_num;
        out->scale_den = request->scale_den;
        out->scale_origin_x = origin_x + (int64_t)plan->tile_x;
        out->scale_origin_y = origin_y + (int64_t)plan->tile_y;
    }
}
#endif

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

static int qwi_view_native_png_source(const QwiSource *source)
{
    return source != NULL && source->kind == QWI_SOURCE_KIND_READER &&
           strcmp(source->info.format, "png") == 0 &&
           source->png_interlaced == 0u &&
           source->info.sequence_kind == (uint32_t)QWI_SEQUENCE_SINGLE &&
           source->info.frame_count == 1u && source->info.has_cover == 0u &&
           source->info.orientation == 0u &&
           (source->info.flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_APPLIED) == 0u &&
           source->info.channels != 0u && source->info.bit_depth != 0u;
}

/* M7 default output cache for reader-backed views.  Created lazily on the
 * first cacheable render (when the caller passed cache == NULL and did not set
 * QWI_VIEW_OPTION_NO_DEFAULT_CACHE); bounded by min(32 MiB, total/4) and always
 * subject to the session total budget and QwiBudget.max_cache_bytes.  Views
 * never get an implicit cache for byte sources, and an explicit cache always
 * wins.  Ownership: view->owned_cache is released with the view/context. */
static QwiCache *qwi_view_active_cache(QwiViewObj *view)
{
    QwiContext *context;
    QwiCache *cache;

    if (view->cache != NULL) {
        return view->cache;
    }
    if (view->source == NULL || view->source->kind != QWI_SOURCE_KIND_READER ||
        (view->flags & (uint32_t)QWI_VIEW_OPTION_NO_DEFAULT_CACHE) != 0u) {
        return NULL;
    }
    context = view->context;
    qwi__sync_lock(context);
    if (view->cache == NULL && view->owned_cache == NULL) {
        uint64_t total = context->budget_total_bytes != 0u
                             ? context->budget_total_bytes
                             : (uint64_t)QWI_BROWSE_DEFAULT_TOTAL_BYTES;
        uint64_t cap = total / 4u;
        QwiCacheOptions cache_options = QWI_CACHE_OPTIONS_INIT;
        QwiErrorScope error_scope;
        QwiCache *created = NULL;

        if (cap > UINT64_C(32) * 1024u * 1024u) {
            cap = UINT64_C(32) * 1024u * 1024u;
        }
        cache_options.max_bytes = cap;
        /* The internal cache is an implementation detail of this render: its
         * creation must not replace the caller-visible error operation or
         * leave an ignored OOM recorded against a successful render. */
        qwi__error_scope_save(&error_scope);
        if (cap != 0u && qwi_cache_create(context, &cache_options, &created) == QWI_OK) {
            view->owned_cache = created;
            view->cache = created;
        }
        qwi__error_scope_restore(&error_scope);
    }
    cache = view->cache;
    qwi__sync_unlock(context);
    return cache;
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
    context->budget_source_explicit = budget->max_source_bytes != 0u ? 1u : 0u;
    context->browse_source_cap = qwi__browse_source_cap(context);
    context->budget_decoded_bytes = decoded;
    context->budget_decoded_explicit = budget->max_decoded_bytes != 0u ? 1u : 0u;
    context->budget_working_bytes = working;
    context->budget_working_explicit = budget->max_working_bytes != 0u ? 1u : 0u;
    context->budget_output_bytes = output;
    context->budget_output_explicit = budget->max_output_bytes != 0u ? 1u : 0u;
    context->budget_cache_bytes = cache;
    context->budget_live_jobs = jobs;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Planning: validate the request, compute geometry and required bytes      */
/* ------------------------------------------------------------------------- */

/* M7: frame/page facts cache.  For multi-page TIFF (and other multi-frame
 * sources) qwi_view_plan needs per-frame display dims; asking Image for them
 * on every qwi_view_path/render/submit re-reads the container.  Cache up to 8
 * frames per view (slot = index & 7) under the per-view lock; one read per
 * distinct frame, then zero reader traffic. */
static QwiStatus qwi_view_frame_info(QwiViewObj *view, uint32_t index, QwiFrameInfo *out)
{
    QwiViewLock *lock = (QwiViewLock *)view->session_lock;
    uint32_t slot = index & 7u;
    int locked = 0;

    if (lock != NULL) {
        qwi_view_lock_acquire(lock);
        locked = 1;
    }
    if ((view->frame_cache_mask & (1u << slot)) != 0u &&
        view->frame_cache[slot].index == index) {
        *out = view->frame_cache[slot];
        if (locked) {
            qwi_view_lock_release(lock);
        }
        return QWI_OK;
    }
    {
        QwiFrameInfo frame;
        QwiStatus status;

        memset(&frame, 0, sizeof(frame));
        frame.struct_size = (uint32_t)sizeof(frame);
        frame.version = (uint32_t)QWI_BROWSE_API_VERSION;
        status = qwi__source_frame_info_payload(view->source, index, &frame);
        if (status == QWI_OK) {
            view->frame_cache[slot] = frame;
            view->frame_cache_mask |= 1u << slot;
            *out = frame;
        }
        if (locked) {
            qwi_view_lock_release(lock);
        }
        return status;
    }
}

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
    int native_stream;
    uint64_t row_bits, row_bytes;
    uint64_t source_bytes = 0u;
    uint64_t required_total;
    uint64_t source_cap;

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
        status = qwi_view_frame_info(view, request->frame, &frame);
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

    {
        uint64_t base_working = 0u;
        uint64_t decode_working = 0u;

#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
        if (view->session != NULL) {
            QwImagePixelsStreamRequest stream_request;
            QwImagePixelsStreamPlan stream_plan;
            QwStatus plan_status;

            qwi_view_stream_request(plan, request, NULL, NULL, &stream_request);
            memset(&stream_plan, 0, sizeof(stream_plan));
            stream_plan.struct_size = sizeof(stream_plan);
            plan_status = qwi__stream_session_plan((QwiStreamSession *)view->session,
                                                   &stream_request, &stream_plan);
            base_working = view->session_reserved;
            if (plan_status == QW_STATUS_OK) {
                /* The plan is authoritative for this request: native stream
                 * (random region or sequential scan) or an explicit fallback
                 * reason.  It never silently chooses a full decode. */
                native_stream = stream_plan.supported != 0u ? 1 : 0;
                plan->stream_path = stream_plan.path;
                plan->stream_fallback = stream_plan.fallback;
                plan->stream_random = (native_stream && stream_plan.path == 2u) ? 1 : 0;
                plan->stream_rows = stream_plan.index_bytes != 0u
                                        ? stream_plan.warm_rows_scanned
                                        : stream_plan.cold_rows_scanned;
                if (stream_plan.session_bytes + stream_plan.index_limit_bytes > base_working) {
                    base_working = stream_plan.session_bytes + stream_plan.index_limit_bytes;
                }
                decode_working = native_stream ? stream_plan.working_bytes : 0u;
                if (native_stream == 0 && plan->stream_fallback == 0u) {
                    plan->stream_fallback = 1u;
                }
                if (native_stream != 0 && plan->stream_path == 0u) {
                    plan->stream_path = 3u;
                }
            } else {
                native_stream = 0;
                plan->stream_path = 1u;
                plan->stream_fallback = 1u;
            }
        } else
#endif
        {
            /* No session surface (older Image install): the earlier stateless
             * PNG-only stream path; other layouts are a display-reported
             * fallback. */
            native_stream = qwi_view_native_png_source(view->source) &&
                            request->frame == 0u &&
                            plan->image_frame_index == 0u &&
                            info->stored_width == plan->dw &&
                            info->stored_height == plan->dh;
            plan->stream_path = native_stream ? 3u : 1u;
            plan->stream_fallback =
                native_stream
                    ? 0u
                    : ((view->source->kind == QWI_SOURCE_KIND_READER &&
                        view->source->png_interlaced != 0u)
                           ? 2u
                           : 1u);
            plan->stream_rows = native_stream ? (uint64_t)plan->dh : 0u;
        }
        plan->native_stream = native_stream;
        if (plan->stream_path == 0u) {
            plan->stream_path = native_stream ? 3u : 1u;
        }
        plan->base_working_bytes = base_working;
        plan->decode_working_bytes = decode_working;
    }
    plan->flags = native_stream ? (uint32_t)QWI_VIEW_FLAG_NATIVE_REGION
                                : (uint32_t)QWI_VIEW_FLAG_POST_CROP;
    if (scaled_w != (uint64_t)plan->dw || scaled_h != (uint64_t)plan->dh) {
        plan->flags |= (uint32_t)QWI_VIEW_FLAG_SCALED;
    }
    if (!native_stream && apply &&
        (info->flags & (uint32_t)QWI_SOURCE_FLAG_ORIENTATION_WILL_APPLY) != 0u) {
        plan->flags |= (uint32_t)QWI_VIEW_FLAG_ORIENTATION_APPLIED;
    }
    plan->frame = frame;

    /* required bytes (the same numbers estimate reports and render uses) */
    source_cap = view->source->kind == QWI_SOURCE_KIND_READER
                     ? qwi__browse_source_cap(view->context)
                     : view->context->budget_source_bytes;
    if (native_stream) {
        decoded = 0u;
        if (plan->decode_working_bytes == 0u) {
            row_bits = (uint64_t)info->stored_width * (uint64_t)info->channels *
                       (uint64_t)info->bit_depth;
            if (row_bits == 0u || row_bits > (uint64_t)SIZE_MAX - 8u) {
                return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.working",
                                 "the streaming row size overflows");
            }
            row_bytes = (row_bits + 7u) / 8u;
            if (row_bytes > (uint64_t)SIZE_MAX / 3u) {
                return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.working",
                                 "the streaming working estimate overflows");
            }
            plan->decode_working_bytes = 65536u + row_bytes + 1u + row_bytes * 2u;
        }
        working = plan->base_working_bytes + plan->decode_working_bytes;
    } else {
        product = (uint64_t)plan->dec_w * (uint64_t)plan->dec_h; /* two uint32: fits */
        if (view->source->decoded_bpp != 0u &&
            product > UINT64_MAX / view->source->decoded_bpp) {
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.decoded",
                             "the required decoded raster size overflows 64 bits");
        }
        decoded = product * (uint64_t)view->source->decoded_bpp;
        product = (uint64_t)plan->dw * (uint64_t)plan->dh;
        if (product > UINT64_MAX / 4u) {
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.working",
                             "the required working raster size overflows 64 bits");
        }
        if (plan->decode_working_bytes == 0u) {
            plan->decode_working_bytes = product * 4u;
        }
        working = plan->base_working_bytes + plan->decode_working_bytes;
    }
    /* A reader-backed source without a native stream path is materialised in
     * full before the buffer-based fallback decode.  That whole-file copy is
     * session memory: reserve it (SOURCE) before any reader call and refuse
     * when it cannot fit the session. */
    if (!native_stream && view->source->kind == QWI_SOURCE_KIND_READER) {
        source_bytes = view->source->total_size;
    }
    product = (uint64_t)tile_w * (uint64_t)tile_h;
    if (product > UINT64_MAX / 4u) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.output",
                         "the output tile size overflows 64 bits");
    }
    output = product * 4u;
    plan->decoded_bytes = decoded;
    plan->working_bytes = working;
    plan->output_bytes = output;
    plan->source_bytes = source_bytes;
    if (source_bytes > UINT64_MAX - decoded ||
        source_bytes + decoded > UINT64_MAX - working ||
        source_bytes + decoded + working > UINT64_MAX - output) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.total",
                         "the required session memory overflows 64 bits");
    }
    required_total = source_bytes + decoded + working + output;

    /* Budget pre-flight, before any full-frame decode or allocation:
     * source -> decoded -> working -> output -> session total.  For positional
     * (reader-backed) sources the source cap is the effective browse cap:
     * min(explicit max_encoded_bytes, explicit budget.max_source_bytes,
     * QWI_BROWSE_DEFAULT_MAX_SOURCE_BYTES).  The source geometry (width,
     * height, pixel count) is never checked here: streaming browse is allowed
     * for images far above the editing max_pixels/max_dimension limits. */
    if (view->source->info.total_bytes > source_cap) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.source",
                         "source of %llu bytes exceeds the browse source cap %llu",
                         (unsigned long long)view->source->info.total_bytes,
                         (unsigned long long)source_cap);
    }
    /* M7: browse limits are separate from the editing limits.  For a reader
     * (positional) source the default per-category caps are the session total
     * budget, so a bounded full-frame fallback (e.g. a 6000x4000 interlaced
     * PNG needing 96 MiB decoded + 96 MiB working) is admitted when the total
     * fits.  An explicit QwiBudget category cap still applies unchanged.  Byte
     * sources keep the M6 default caps derived from max_pixels. */
    {
        int reader_source = view->source->kind == QWI_SOURCE_KIND_READER;
        uint64_t total_cap = view->context->budget_total_bytes != 0u
                                 ? view->context->budget_total_bytes
                                 : UINT64_MAX;
        uint64_t decoded_cap = reader_source && view->context->budget_decoded_explicit == 0u
                                   ? total_cap
                                   : view->context->budget_decoded_bytes;
        uint64_t working_cap = reader_source && view->context->budget_working_explicit == 0u
                                   ? total_cap
                                   : view->context->budget_working_bytes;

        if (decoded > decoded_cap) {
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.decoded",
                             "required decoded bytes %llu exceed budget.max_decoded_bytes %llu",
                             (unsigned long long)decoded, (unsigned long long)decoded_cap);
        }
        if (working > working_cap) {
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.working",
                             "required working bytes %llu exceed budget.max_working_bytes %llu",
                             (unsigned long long)working, (unsigned long long)working_cap);
        }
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
    {
        int reader_source = view->source->kind == QWI_SOURCE_KIND_READER;
        uint64_t total_cap = view->context->budget_total_bytes != 0u
                                 ? view->context->budget_total_bytes
                                 : UINT64_MAX;
        uint64_t output_cap = reader_source && view->context->budget_output_explicit == 0u
                                  ? total_cap
                                  : view->context->budget_output_bytes;
        if (output > output_cap) {
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.output",
                             "required output bytes %llu exceed budget.max_output_bytes %llu",
                             (unsigned long long)output, (unsigned long long)output_cap);
        }
    }
    if (view->context->budget_total_bytes != 0u &&
        required_total > view->context->budget_total_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.total",
                         "request needs %llu session bytes (source %llu, decoded %llu, working "
                         "%llu, output %llu), above the total budget %llu%s",
                         (unsigned long long)required_total,
                         (unsigned long long)source_bytes, (unsigned long long)decoded,
                         (unsigned long long)working, (unsigned long long)output,
                         (unsigned long long)view->context->budget_total_bytes,
                         native_stream ? ""
                                       : "; no streaming path for this source/layout, so the "
                                         "full-frame fallback is required and was refused "
                                         "before any allocation");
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
        if ((options->flags & ~(uint32_t)QWI_VIEW_OPTION_NO_DEFAULT_CACHE) != 0u) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                             "unknown QwiViewOptions flags %u", (unsigned)options->flags);
        }
        if (options_size == 36u) {
            /* M6-2 legacy layout: reserved[4] at offsets 20..35, cache=NULL, revision=0. */
            if (raw[5] != 0u || raw[6] != 0u || raw[7] != 0u || raw[8] != 0u) {
                return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                                 "browse.reserved", "QwiViewOptions.reserved must be 0");
            }
            opts.cache = NULL;
            opts.revision = 0u;
            opts.flags = 0u;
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
            opts.flags = options->flags;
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
    view->flags = opts.flags;
    view->revision = opts.revision;
    resolved->refs++; /* the view keeps the immutable content alive */
#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
    /* M7: a reader-backed view owns one persistent stream session (bounded
     * checkpoint index, reader adapter) reused by every request on this view.
     * Its fixed session + index-limit bytes are reserved before the session is
     * created and committed to QWI_ACCT_WORKING for the lifetime of the view.
     * One view = one session: jobs on the same view are serialised by
     * view->session_lock; different views use independent sessions. */
    if (resolved->kind == QWI_SOURCE_KIND_READER) {
        static const uint64_t fallback_guess = UINT64_C(512) * 1024u;
        QwiViewLock *lock = (QwiViewLock *)calloc(1u, sizeof(*lock));
        QwiStreamSession *session = NULL;
        QwImagePixelsStreamRequest probe;
        QwImagePixelsStreamPlan probe_plan;
        QwiSourceReadContext pre_context;
        QwImagePixelsReader pre_reader;
        uint32_t dw = resolved->info.display_width != 0u ? resolved->info.display_width
                                                         : resolved->info.stored_width;
        uint32_t dh = resolved->info.display_height != 0u ? resolved->info.display_height
                                                          : resolved->info.stored_height;
        uint64_t reserved = 0u;
        uint64_t base = 0u;
        int pre_planned = 0;

        if (lock == NULL) {
            status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                               "out of memory allocating the view session lock");
            qwi__view_unref(view);
            return status;
        }
        qwi_view_lock_init(lock);

        /* Tiny probe request (1x1 window at 0,0) used only for the fixed
         * session/index cost; it never decodes. */
        memset(&probe, 0, sizeof(probe));
        qwimage_pixels_stream_request_init(&probe);
        probe.frame_index = (uint32_t)QWIMAGE_PIXELS_DEFAULT_FRAME;
        probe.width = 1u;
        probe.height = 1u;
        probe.out_width = 1u;
        probe.out_height = 1u;
        probe.orientation = (uint32_t)QWIMAGE_ORIENTATION_POLICY_RAW;
        probe.sampling = (uint32_t)QWIMAGE_SAMPLE_NEAREST;

        /* PNG and BMP can be planned without a session (allocation-free, no
         * source reads), so the exact session+index reservation is admitted
         * BEFORE the session is created.  Other formats need the session to
         * report their cost; a bounded 512 KiB guess covers their create-time
         * allocation, then the exact cost is admitted before any decode. */
        memset(&probe_plan, 0, sizeof(probe_plan));
        probe_plan.struct_size = sizeof(probe_plan);
        qwi__source_make_reader(resolved, &pre_context, 1, &pre_reader);
        if (dw != 0u && dh != 0u &&
            qwimage_pixels_stream_plan_from(&pre_reader, NULL, &probe, &probe_plan) ==
                QW_STATUS_OK) {
            base = probe_plan.session_bytes + probe_plan.index_limit_bytes;
            pre_planned = 1;
        } else {
            base = fallback_guess;
        }
        if (base != 0u && qwi__memory_admit_total(context, base, 1) != QWI_OK) {
            status = qwi__last_status();
            qwi_view_lock_destroy(lock);
            free(lock);
            qwi__view_unref(view);
            return status;
        }
        reserved = base;
        status = qwi__stream_session_create(resolved, &session);
        if (status != QWI_OK) {
            if (reserved != 0u) {
                qwi__memory_unreserve(context, reserved);
            }
            qwi_view_lock_destroy(lock);
            free(lock);
            qwi__view_unref(view);
            return status;
        }
        if (pre_planned == 0) {
            memset(&probe_plan, 0, sizeof(probe_plan));
            probe_plan.struct_size = sizeof(probe_plan);
            if (dw != 0u && dh != 0u &&
                qwi__stream_session_plan(session, &probe, &probe_plan) == QW_STATUS_OK) {
                base = probe_plan.session_bytes + probe_plan.index_limit_bytes;
            } else {
                base = 0u;
            }
        }
        /* A layout/format with no native stream at all (format not native,
         * interlaced, or a frame kind that cannot stream) never uses the
         * session: release it so a bounded full-decode fallback does not pay
         * for an unused index.  Orientation fallbacks keep the session (the
         * format streams, only this request needs rotation). */
        if (probe_plan.supported == 0u &&
            !(probe_plan.fallback == 4u && resolved->info.orientation >= 2u)) {
            qwi__stream_session_release(session);
            session = NULL;
            if (reserved != 0u) {
                qwi__memory_unreserve(context, reserved);
                reserved = 0u;
            }
            base = 0u;
            /* Keep the per-view lock: it also protects the frame-info cache
             * used by multi-frame/multi-page fallback sources. */
            view->session_lock = lock;
        }
        if (session != NULL) {
            if (base < session->session_bytes) {
                base = session->session_bytes;
            }
            if (base > reserved) {
                uint64_t extra = base - reserved;
                if (qwi__memory_admit_total(context, extra, 1) != QWI_OK) {
                    status = qwi__last_status();
                    qwi__stream_session_release(session);
                    qwi__memory_unreserve(context, reserved);
                    qwi_view_lock_destroy(lock);
                    free(lock);
                    qwi__view_unref(view);
                    return status;
                }
                reserved += extra;
            } else if (reserved > base) {
                qwi__memory_unreserve(context, reserved - base);
                reserved = base;
            }
            if (base != 0u) {
                qwi__memory_commit(context, QWI_ACCT_WORKING, base);
            }
            view->session = session;
            view->session_lock = lock;
            view->session_reserved = base;
        }
    }
#endif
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
    QwiContext *context = NULL;

    qwi__error_reset("qwi_view_release");
    if (view != NULL) {
        context = ((QwiHandle *)(uintptr_t)view)->context;
    }
    qwi__release_handle(view, QWI_HANDLE_VIEW);
    if (context != NULL) {
        qwi__cache_drain_deferred(context);
    }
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

QwiStatus qwi_view_path(const QwiView *view, const QwiViewRequest *request,
                        QwiViewPath *out_path)
{
    QwiViewObj *resolved;
    QwiViewPlan plan;
    QwiStatus status;

    qwi__error_reset("qwi_view_path");
    if (out_path == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null",
                         "qwi_view_path requires a non-NULL QwiViewPath");
    }
    status = qwi_view_out_header(out_path, sizeof(*out_path));
    if (status != QWI_OK) {
        return status;
    }
    resolved = (QwiViewObj *)qwi__resolve_handle(view, QWI_HANDLE_VIEW);
    if (resolved == NULL) {
        memset(out_path, 0, sizeof(*out_path));
        return qwi__last_status();
    }
    status = qwi__view_plan(resolved, request, &plan);
    if (status != QWI_OK) {
        memset(out_path, 0, sizeof(*out_path));
        return status;
    }
    memset(out_path, 0, sizeof(*out_path));
    out_path->struct_size = (uint32_t)sizeof(*out_path);
    out_path->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out_path->working_bytes = plan.working_bytes;
    out_path->output_bytes = plan.output_bytes;
    out_path->scan_rows = plan.native_stream ? plan.stream_rows : 0u;
    if (plan.native_stream) {
        out_path->path = plan.stream_path != 0u ? plan.stream_path : 3u;
        out_path->fallback = 0u;
        out_path->native_region = out_path->path == 2u ? 1u : 0u;
    } else {
        out_path->path = 1u; /* full decode then crop/scale */
        /* QwImagePixelsStreamFallback reason reported by the stream plan:
         * 1 format/layout not natively streamable, 2 interlaced, 3 frame kind,
         * 4 orientation, 5/6 budget, 7 unsupported.  Older Image installs
         * report 2 for interlaced PNG detected from the IHDR, else 1. */
        out_path->fallback = plan.stream_fallback != 0u ? plan.stream_fallback : 1u;
        out_path->native_region = 0u;
    }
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

#include "qwi_view_render.inc"
