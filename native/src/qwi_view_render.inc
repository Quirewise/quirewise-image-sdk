#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
/* M7 scaled-window cache for pan/zoom reuse.
 *
 * For a viewport-sized request on a reader-backed streaming view, the SDK
 * renders a bounded scaled window: the whole scaled image when it fits the
 * cache entry limit (e.g. the 1920x1080 fit of a 12000x9000 source is
 * 1440x1080 = 6.2 MiB), otherwise the clipped viewport rectangle plus a margin
 * of up to 512 scaled pixels.  The window is kept in the output cache under a
 * kind=3 key (same source identity/revision/frame/orientation/colour/scale +
 * window rectangle); any later viewport/tile at that scale whose clipped
 * rectangle is covered by the window is a pure crop with transparent pixels
 * outside the scaled image.  Entries are charged to CACHE and the total
 * budget, evicted by the normal LRU/pressure policy, and only written for the
 * current generation and never after a cancel.  Small tile requests
 * normally use the direct session index and exact-tile cache. Downscaled
 * JPEG scans can instead share one bounded horizontal band.
 *
 * Returns 1 when it handled the request (out_status set), 0 when the normal
 * direct path must run. */
static void qwi_window_crop(const uint8_t *src, int64_t win_x, int64_t win_y, uint32_t win_w,
                            uint32_t win_h, const QwiViewRequest *request,
                            const QwiViewPlan *plan, uint8_t *dst)
{
    int64_t x0 = qwi_floor_q32(request->origin_x_q32) + (int64_t)plan->tile_x;
    int64_t y0 = qwi_floor_q32(request->origin_y_q32) + (int64_t)plan->tile_y;
    int64_t sw = (int64_t)plan->sw;
    int64_t sh = (int64_t)plan->sh;
    uint32_t ox, oy;

    memset(dst, 0, (size_t)plan->tile_w * (size_t)plan->tile_h * 4u);
    for (oy = 0u; oy < plan->tile_h; ++oy) {
        int64_t sy = y0 + (int64_t)oy;
        uint8_t *dst_row = dst + (size_t)oy * (size_t)plan->tile_w * 4u;
        if (sy < 0 || sy >= sh || sy < win_y || sy >= win_y + (int64_t)win_h) {
            continue;
        }
        for (ox = 0u; ox < plan->tile_w; ++ox) {
            int64_t sx = x0 + (int64_t)ox;
            if (sx < 0 || sx >= sw || sx < win_x || sx >= win_x + (int64_t)win_w) {
                continue;
            }
            memcpy(dst_row + (size_t)ox * 4u,
                   src + ((size_t)(sy - win_y) * (size_t)win_w + (size_t)(sx - win_x)) * 4u, 4u);
        }
    }
}

static int qwi_window_select(const QwiViewRequest *request, const QwiViewPlan *plan,
                             uint32_t vw, uint32_t vh, uint64_t limit, int64_t *out_x,
                             int64_t *out_y, uint32_t *out_w, uint32_t *out_h)
{
    int64_t nx0 = qwi_floor_q32(request->origin_x_q32);
    int64_t ny0 = qwi_floor_q32(request->origin_y_q32);
    int64_t nx1 = nx0 + (int64_t)vw;
    int64_t ny1 = ny0 + (int64_t)vh;
    int64_t cx0 = nx0 < 0 ? 0 : nx0;
    int64_t cy0 = ny0 < 0 ? 0 : ny0;
    int64_t cx1 = nx1 > (int64_t)plan->sw ? (int64_t)plan->sw : nx1;
    int64_t cy1 = ny1 > (int64_t)plan->sh ? (int64_t)plan->sh : ny1;
    int64_t margin_x;
    int64_t margin_y;
    int attempt;

    if (limit == 0u || cx1 <= cx0 || cy1 <= cy0) {
        return 0;
    }
    /* Whole scaled image when it fits. */
    if (plan->sw <= UINT32_MAX && plan->sh <= UINT32_MAX &&
        plan->sw <= UINT64_MAX / plan->sh && plan->sw * plan->sh <= UINT64_MAX / 4u &&
        plan->sw * plan->sh * 4u <= limit) {
        *out_x = 0;
        *out_y = 0;
        *out_w = (uint32_t)plan->sw;
        *out_h = (uint32_t)plan->sh;
        return 1;
    }
    /* Pan margin: half the viewport on each axis (1920x1080 -> 960/540, so the
     * 3840x2160 window fits a 32 MiB cache cap and covers a 960px/540px pan
     * range before another window render is needed). */
    margin_x = (int64_t)(vw / 2u);
    margin_y = (int64_t)(vh / 2u);
    if (margin_x > 960) margin_x = 960;
    if (margin_y > 960) margin_y = 960;
    if (margin_x < 64) margin_x = 64;
    if (margin_y < 64) margin_y = 64;
    for (attempt = 0; attempt < 8; ++attempt) {
        int64_t wx0 = cx0 - margin_x;
        int64_t wy0 = cy0 - margin_y;
        int64_t wx1 = cx1 + margin_x;
        int64_t wy1 = cy1 + margin_y;
        uint64_t ww;
        uint64_t wh;

        if (wx0 < 0) wx0 = 0;
        if (wy0 < 0) wy0 = 0;
        if (wx1 > (int64_t)plan->sw) wx1 = (int64_t)plan->sw;
        if (wy1 > (int64_t)plan->sh) wy1 = (int64_t)plan->sh;
        ww = (uint64_t)(wx1 - wx0);
        wh = (uint64_t)(wy1 - wy0);
        if (ww != 0u && wh != 0u && ww <= UINT32_MAX && wh <= UINT32_MAX &&
            ww <= UINT64_MAX / wh && ww * wh <= UINT64_MAX / 4u && ww * wh * 4u <= limit) {
            *out_x = wx0;
            *out_y = wy0;
            *out_w = (uint32_t)ww;
            *out_h = (uint32_t)wh;
            return 1;
        }
        margin_x = margin_x * 3 / 4;
        margin_y = margin_y * 3 / 4;
        if (margin_x < 16 && margin_y < 16) {
            break;
        }
    }
    /* Last resort: the exact clipped viewport rectangle (no pan margin). */
    {
        uint64_t ww = (uint64_t)(cx1 - cx0);
        uint64_t wh = (uint64_t)(cy1 - cy0);
        if (ww != 0u && wh != 0u && ww <= UINT32_MAX && wh <= UINT32_MAX &&
            ww <= UINT64_MAX / wh && ww * wh <= UINT64_MAX / 4u && ww * wh * 4u <= limit) {
            *out_x = cx0;
            *out_y = cy0;
            *out_w = (uint32_t)ww;
            *out_h = (uint32_t)wh;
            return 1;
        }
    }
    return 0;
}

static int qwi_view_try_scaled_window(QwiViewObj *view, const QwiViewRequest *request,
                                      const QwiViewPlan *plan, uint64_t generation,
                                      QwImagePixelsCancelFn cancel, void *cancel_context,
                                      QwiCache *active_cache, const QwiCacheKey *exact_key,
                                      QwiBuffer **out_buffer, QwiViewResult *out_result,
                                      QwiStatus *out_status)
{
    QwiCacheKey state_key;
    QwiCacheKey window_key;
    uint64_t limit;
    int64_t win_x = 0, win_y = 0;
    uint32_t win_w = 0u, win_h = 0u;
    uint64_t win_bytes;
    int64_t cx0, cy0, cx1, cy1;
    uint8_t *cached = NULL;
    size_t cached_size = 0u;
    int64_t cached_x = 0, cached_y = 0;
    uint32_t cached_w = 0u, cached_h = 0u;
    QwiBuffer *buffer = NULL;
    QwImagePixels image;
    QwImagePixelsStreamInfo stream_info;
    QwImagePixelsStats stats;
    QwImagePixelsStreamRequest window_request;
    QwImagePixelsStreamPlan window_plan;
    QwStatus image_status;
    QwiViewLock *lock;
    uint8_t *tile_pixels;
    uint64_t cache_bytes = 0u;
    uint64_t working = 0u;
    uint64_t need;

    *out_status = QWI_OK;
    if (view->session == NULL || active_cache == NULL || exact_key == NULL ||
        plan->native_stream == 0) {
        return 0;
    }
    /* Only whole-viewport renders use the scaled window.  A 256px tile inside
     * a larger viewport (the 5x5 grid replay) keeps the direct tile path and
     * the exact-tile cache: rendering a full window for one small tile would
     * be much more expensive than the tile itself. */
    if (plan->tile_x != 0u || plan->tile_y != 0u ||
        plan->tile_w != request->viewport_width || plan->tile_h != request->viewport_height) {
        return 0;
    }
    /* Try a covering window before considering a fresh decode. */
    limit = qwi__cache_entry_limit(active_cache);
    if (limit == 0u) {
        return 0;
    }
    cx0 = qwi_floor_q32(request->origin_x_q32);
    cy0 = qwi_floor_q32(request->origin_y_q32);
    cx1 = cx0 + (int64_t)request->viewport_width;
    cy1 = cy0 + (int64_t)request->viewport_height;
    if (cx0 < 0) cx0 = 0;
    if (cy0 < 0) cy0 = 0;
    if (cx1 > (int64_t)plan->sw) cx1 = (int64_t)plan->sw;
    if (cy1 > (int64_t)plan->sh) cy1 = (int64_t)plan->sh;
    if (cx1 <= cx0 || cy1 <= cy0) {
        return 0;
    }
    state_key = *exact_key;
    state_key.kind = 3u;
    state_key.tile_x = 0u;
    state_key.tile_y = 0u;
    state_key.tile_w = 0u;
    state_key.tile_h = 0u;
    state_key.origin_x = 0;
    state_key.origin_y = 0;

    /* 1. Covering window hit. */
    if (qwi__cache_lookup_window(active_cache, &state_key, cx0, cy0, cx1, cy1, &cached,
                                 &cached_size, &cached_x, &cached_y, &cached_w, &cached_h) != 0) {
        if (cached == NULL || cached_w == 0u || cached_h == 0u ||
            cached_size != (size_t)cached_w * (size_t)cached_h * 4u) {
            if (cached != NULL) {
                qwi__memory_unreserve(view->context, (uint64_t)cached_size);
                free(cached);
            }
            return 0;
        }
        if (qwi__memory_admit_total(view->context, plan->output_bytes, 1) != QWI_OK) {
            qwi__memory_unreserve(view->context, (uint64_t)cached_size);
            free(cached);
            return 0;
        }
        tile_pixels = (uint8_t *)malloc(plan->output_bytes != 0u
                                            ? (size_t)plan->output_bytes
                                            : 1u);
        if (tile_pixels == NULL) {
            qwi__memory_unreserve(view->context, plan->output_bytes);
            qwi__memory_unreserve(view->context, (uint64_t)cached_size);
            free(cached);
            return 0;
        }
        qwi_window_crop(cached, cached_x, cached_y, cached_w, cached_h, request, plan,
                        tile_pixels);
        qwi__memory_unreserve(view->context, (uint64_t)cached_size);
        free(cached);
        if (cancel != NULL && cancel(cancel_context)) {
            free(tile_pixels);
            qwi__memory_unreserve(view->context, plan->output_bytes);
            *out_status = qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                                    "the view request was cancelled before publishing a cached "
                                    "scaled window crop");
            return 1;
        }
        buffer = qwi__buffer_new_reserved(view->context, tile_pixels, plan->output_bytes,
                                          (uint32_t)QWI_BUFFER_RGBA8, plan->tile_w,
                                          plan->tile_h, free, tile_pixels);
        if (buffer == NULL) {
            *out_status = qwi__last_status();
            return 1;
        }
        if (cancel != NULL && cancel(cancel_context)) {
            qwi_buffer_release(buffer);
            *out_status = qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                                    "the view request was cancelled before publishing a cached "
                                    "scaled window crop");
            return 1;
        }
        *out_buffer = buffer;
        if (out_result != NULL) {
            qwi_view_result_fill(out_result, generation, plan, request,
                                 plan->flags | (uint32_t)QWI_VIEW_FLAG_FROM_CACHE, 0u, 0u,
                                 plan->output_bytes);
        }
        return 1;
    }
    if (request->viewport_width < 1024u && request->viewport_height < 1024u) {
        /* A sequential JPEG pays the entropy cost across the entire MCU row.
         * Cache a scaled horizontal band when it fits in at most a quarter
         * of the default cache. This also lets horizontal pans reuse the scan.
         * Retain direct decoding for 1:1 detail, strict budgets and small files. */
        const uint64_t band_limit = 8u * 1024u * 1024u;
        if (strcmp(view->source->info.format, "jpg") != 0 ||
            view->source->total_size < 8u * 1024u * 1024u ||
            request->scale_num >= request->scale_den ||
            view->context->budget_working_explicit || view->context->budget_output_explicit ||
            view->context->budget_decoded_explicit ||
            plan->sw > band_limit / 4u / (uint64_t)(cy1 - cy0) ||
            plan->sw > limit / 4u / (uint64_t)(cy1 - cy0)) {
            return 0;
        }
        win_x = 0;
        win_y = cy0;
        win_w = (uint32_t)plan->sw;
        win_h = (uint32_t)(cy1 - cy0);
    } else if (qwi_window_select(request, plan, request->viewport_width, request->viewport_height,
                                 limit, &win_x, &win_y, &win_w, &win_h) == 0) {
        return 0;
    }
    win_bytes = (uint64_t)win_w * (uint64_t)win_h * 4u;
    window_key = state_key;
    window_key.kind = 3u;
    window_key.viewport_w = win_w;
    window_key.viewport_h = win_h;
    window_key.origin_x = win_x;
    window_key.origin_y = win_y;

    memset(&window_request, 0, sizeof(window_request));
    qwimage_pixels_stream_request_init(&window_request);
    window_request.frame_index = plan->image_frame_index;
    window_request.x = 0u;
    window_request.y = 0u;
    window_request.width = plan->dw;
    window_request.height = plan->dh;
    window_request.out_width = win_w;
    window_request.out_height = win_h;
    /* The requested viewport/scaled window is in display space when the view
     * applies orientation; Image maps it to stored stream tiles and returns
     * upright pixels.  A stored/RAW window request here would silently cache
     * an unoriented fit for orientations whose dims do not swap (2..4). */
    window_request.orientation = plan->apply_orientation
                                     ? (uint32_t)QWIMAGE_ORIENTATION_POLICY_AUTO
                                     : (uint32_t)QWIMAGE_ORIENTATION_POLICY_RAW;
    window_request.sampling = 2u;
    window_request.scale_num = request->scale_num;
    window_request.scale_den = request->scale_den;
    window_request.scale_origin_x = win_x;
    window_request.scale_origin_y = win_y;
    window_request.cancel = cancel;
    window_request.cancel_context = cancel_context;

    lock = (QwiViewLock *)view->session_lock;
    if (lock != NULL) {
        qwi_view_lock_acquire(lock);
    }
    memset(&window_plan, 0, sizeof(window_plan));
    window_plan.struct_size = sizeof(window_plan);
    if (qwi__stream_session_plan((QwiStreamSession *)view->session, &window_request,
                                 &window_plan) != QW_STATUS_OK ||
        window_plan.supported == 0u || window_plan.output_bytes != win_bytes) {
        if (lock != NULL) {
            qwi_view_lock_release(lock);
        }
        return 0;
    }
    working = window_plan.working_bytes;
    if (working > UINT64_MAX - win_bytes ||
        working + win_bytes > UINT64_MAX - plan->output_bytes) {
        if (lock != NULL) {
            qwi_view_lock_release(lock);
        }
        return 0;
    }
    need = working + win_bytes + plan->output_bytes;
    if (qwi__memory_admit_total(view->context, need, 1) != QWI_OK) {
        if (lock != NULL) {
            qwi_view_lock_release(lock);
        }
        return 0;
    }
    qwi__memory_commit(view->context, QWI_ACCT_WORKING, working);
    window_request.max_working_bytes = working;
    window_request.max_output_bytes = win_bytes;
    memset(&image, 0, sizeof(image));
    memset(&stream_info, 0, sizeof(stream_info));
    memset(&stats, 0, sizeof(stats));
    qwi__acct_counter(view->context, QWI_ACCT_CTR_DECODE, 1u);
    if (cancel != NULL && cancel(cancel_context)) {
        image_status = QW_STATUS_ERR_CANCELLED;
    } else {
#if !defined(_WIN32)
        /* POSIX: overlap sequential file I/O with decode; stopped+joined the
         * moment the decode returns (success, error or cancel). */
        int prefetch_started = qwi_view_prefetch_allowed(plan, view->source)
                                   ? qwi__source_prefetch_start(view->source)
                                   : 0;
#endif
        image_status = qwi__stream_session_decode((QwiStreamSession *)view->session,
                                                  &window_request, &image, &stream_info,
                                                  &stats);
#if !defined(_WIN32)
        if (prefetch_started != 0) {
            qwi__source_prefetch_stop(view->source);
        }
#endif
    }
    if (lock != NULL) {
        qwi_view_lock_release(lock);
    }
    if (image_status != QW_STATUS_OK || image.format != (int)QWIMAGE_PIXEL_RGBA32 ||
        image.pixels == NULL || image.width != win_w || image.height != win_h ||
        image.size != (size_t)win_bytes) {
        qwimage_pixels_release(&image);
        qwi__memory_free(view->context, QWI_ACCT_WORKING, working);
        qwi__memory_unreserve(view->context, win_bytes + plan->output_bytes);
        if (image_status == QW_STATUS_ERR_CANCELLED) {
            *out_status = qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                                    "the view request was cancelled while building a scaled "
                                    "window");
            return 1;
        }
        if (image_status != QW_STATUS_OK) {
            /* Surface the first decode failure with its real classification
             * instead of silently falling through to a second decode on the
             * same persistent session (which previously turned a transient IO
             * short read into a misleading malformed result, or masked it). */
            *out_status = qwi_image_failure(image_status,
                                            "decoding the streaming view");
            return 1;
        }
        return 0;
    }
    qwi__scratch_observe(view->context, stream_info.working_bytes, 1);
    qwi__memory_free(view->context, QWI_ACCT_WORKING, working);
    if (cancel != NULL && cancel(cancel_context)) {
        qwimage_pixels_release(&image);
        qwi__memory_unreserve(view->context, win_bytes + plan->output_bytes);
        *out_status = qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                                "the view request was cancelled before caching a scaled window");
        return 1;
    }
    if (generation == qwi__atomic_load64(&view->generation)) {
        cache_bytes = qwi__cache_store(active_cache, &window_key, image.pixels,
                                       (size_t)win_bytes);
    }
    tile_pixels = (uint8_t *)malloc(plan->output_bytes != 0u ? (size_t)plan->output_bytes : 1u);
    if (tile_pixels == NULL) {
        qwimage_pixels_release(&image);
        qwi__memory_unreserve(view->context, win_bytes + plan->output_bytes);
        *out_status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                "out of memory allocating the view tile (%llu bytes)",
                                (unsigned long long)plan->output_bytes);
        return 1;
    }
    qwi_window_crop(image.pixels, win_x, win_y, win_w, win_h, request, plan, tile_pixels);
    qwimage_pixels_release(&image);
    qwi__memory_unreserve(view->context, win_bytes);
    if (cancel != NULL && cancel(cancel_context)) {
        free(tile_pixels);
        qwi__memory_unreserve(view->context, plan->output_bytes);
        *out_status = qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                                "the view request was cancelled before publishing its result");
        return 1;
    }
    buffer = qwi__buffer_new_reserved(view->context, tile_pixels, plan->output_bytes,
                                      (uint32_t)QWI_BUFFER_RGBA8, plan->tile_w, plan->tile_h,
                                      free, tile_pixels);
    if (buffer == NULL) {
        *out_status = qwi__last_status();
        return 1;
    }
    if (cancel != NULL && cancel(cancel_context)) {
        qwi_buffer_release(buffer);
        *out_status = qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                                "the view request was cancelled before publishing its result");
        return 1;
    }
    *out_buffer = buffer;
    if (out_result != NULL) {
        qwi_view_result_fill(out_result, generation, plan, request, plan->flags, 0u, working,
                             cache_bytes);
    }
    return 1;
}
#endif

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
    QwiCache *active_cache;
    uint8_t *cached_pixels = NULL;
    size_t cached_size = 0u;
    uint64_t cache_bytes = 0u;
    QwImagePixels image;
    QwImagePixelsStats stats;
    QwImagePixelsStreamRequest stream_request;
    QwImagePixelsStreamInfo stream_info;
    uint8_t *pixels;
    size_t out_size;
    uint32_t ox, oy;
    int64_t origin_x, origin_y;
    QwiBuffer *buffer;

    if (out_result != NULL) {
        memset(out_result, 0, sizeof(*out_result));
    }
    if (cancel != NULL && cancel(cancel_context)) {
        return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                         "the view request was cancelled before any work");
    }
    /* M7 cache identity: byte sources use the content tag + total size (so
     * identical content opened twice shares entries); positional sources use
     * the unique identity of this open plus the caller revision (a reopened
     * file is a new identity, so a replaced path can never hit old pixels).
     * Every field that selects the output is part of the key. */
    active_cache = qwi_view_active_cache(view);
    if (active_cache != NULL &&
        ((view->source->info.flags & (uint32_t)QWI_SOURCE_FLAG_CONTENT_TAG_KNOWN) != 0u ||
         view->source->kind == QWI_SOURCE_KIND_READER)) {
        QwiHandle *cache_handle = (QwiHandle *)(uintptr_t)active_cache;
        if (cache_handle->kind == (uint32_t)QWI_HANDLE_CACHE && cache_handle->released == 0u &&
            cache_handle->payload != NULL) {
            memset(&key, 0, sizeof(key));
            key.content_tag = view->source->info.content_tag;
            key.total_size = view->source->info.total_bytes;
            key.source_id = view->source->kind == QWI_SOURCE_KIND_READER
                                ? view->source->source_id
                                : 0u;
            key.revision = view->revision;
            key.frame = request->frame;
            key.orientation = view->orientation;
            key.colour_policy = view->colour_policy;
            key.kind = 1u;
            {
                /* The cache key identifies the mapping, not the spelling of
                 * the ratio: 3/25 and 1080/9000 are the same scale. */
                uint32_t a = request->scale_num;
                uint32_t b = request->scale_den;
                while (b != 0u) {
                    uint32_t remainder = a % b;
                    a = b;
                    b = remainder;
                }
                key.scale_num = request->scale_num / a;
                key.scale_den = request->scale_den / a;
            }
            key.viewport_w = request->viewport_width;
            key.viewport_h = request->viewport_height;
            key.tile_x = plan->tile_x;
            key.tile_y = plan->tile_y;
            key.tile_w = plan->tile_w;
            key.tile_h = plan->tile_h;
            key.origin_x = request->origin_x_q32;
            key.origin_y = request->origin_y_q32;
            cacheable = 1;
            if (qwi__cache_lookup(active_cache, &key, &cached_pixels, &cached_size) != 0) {
                buffer = NULL;
                if (cached_pixels != NULL && cached_size == (size_t)plan->output_bytes) {
                    /* qwi__cache_lookup admitted cached_size output bytes. */
                    buffer = qwi__buffer_new_reserved(view->context, cached_pixels, cached_size,
                                                      (uint32_t)QWI_BUFFER_RGBA8, plan->tile_w,
                                                      plan->tile_h, free, cached_pixels);
                } else if (cached_pixels != NULL) {
                    qwi__memory_unreserve(view->context, (uint64_t)cached_size);
                    free(cached_pixels);
                }
                if (buffer == NULL) {
                    if (out_result != NULL) {
                        memset(out_result, 0, sizeof(*out_result));
                    }
                    return qwi__last_status();
                }
                qwi__acct_counter(view->context, QWI_ACCT_CTR_COPY, 1u);
                if (cancel != NULL && cancel(cancel_context)) {
                    qwi_buffer_release(buffer);
                    if (out_result != NULL) {
                        memset(out_result, 0, sizeof(*out_result));
                    }
                    return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                                     "the view request was cancelled before publishing a cached "
                                     "result");
                }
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

#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
    /* M7: pan/zoom reuse from a cached scaled overview (fit and zoomed-out
     * scales); at 1:1 or when it cannot be retained the direct path below
     * runs.  Never invoked for a request that was not cacheable. */
    if (cacheable) {
        QwiStatus overview_status = QWI_OK;
        if (qwi_view_try_scaled_window(view, request, plan, generation, cancel, cancel_context,
                                  active_cache, &key, out_buffer, out_result,
                                  &overview_status) != 0) {
            return overview_status;
        }
    }
#endif

    if (plan->native_stream) {
        QwStatus image_status;
        status = qwi__memory_admit(view->context, plan->decode_working_bytes,
                                   plan->output_bytes);
        if (status != QWI_OK) {
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return status;
        }
        memset(&image, 0, sizeof(image));
        memset(&stats, 0, sizeof(stats));
        memset(&stream_info, 0, sizeof(stream_info));
#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
        if (view->session != NULL) {
            qwi_view_stream_request(plan, request, cancel, cancel_context, &stream_request);
        } else
#endif
        {
        qwimage_pixels_stream_request_init(&stream_request);
        stream_request.frame_index = (uint32_t)QWIMAGE_PIXELS_DEFAULT_FRAME;
        stream_request.x = 0u;
        stream_request.y = 0u;
        stream_request.width = plan->dw;
        stream_request.height = plan->dh;
        stream_request.out_width = plan->tile_w;
        stream_request.out_height = plan->tile_h;
        stream_request.orientation = (uint32_t)QWIMAGE_ORIENTATION_POLICY_RAW;
        stream_request.sampling = 2u;
        stream_request.scale_num = request->scale_num;
        stream_request.scale_den = request->scale_den;
        stream_request.scale_origin_x = qwi_floor_q32(request->origin_x_q32) +
                                        (int64_t)plan->tile_x;
        stream_request.scale_origin_y = qwi_floor_q32(request->origin_y_q32) +
                                        (int64_t)plan->tile_y;
        stream_request.max_working_bytes = plan->decode_working_bytes;
        stream_request.max_output_bytes = plan->output_bytes;
        stream_request.cancel = cancel;
        stream_request.cancel_context = cancel_context;
        }
        qwi__acct_counter(view->context, QWI_ACCT_CTR_DECODE, 1u);
#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
        if (view->session != NULL) {
            QwiViewLock *session_lock = (QwiViewLock *)view->session_lock;
            if (session_lock != NULL) {
                qwi_view_lock_acquire(session_lock);
            }
            if (cancel != NULL && cancel(cancel_context)) {
                image_status = QW_STATUS_ERR_CANCELLED;
            } else {
#if !defined(_WIN32)
                int prefetch_started = qwi_view_prefetch_allowed(plan, view->source)
                                           ? qwi__source_prefetch_start(view->source)
                                           : 0;
#endif
                image_status = qwi__stream_session_decode(
                    (QwiStreamSession *)view->session, &stream_request, &image, &stream_info,
                    &stats);
#if !defined(_WIN32)
                if (prefetch_started != 0) {
                    qwi__source_prefetch_stop(view->source);
                }
#endif
            }
            if (session_lock != NULL) {
                qwi_view_lock_release(session_lock);
            }
        } else
#endif
        {
            image_status = qwi__source_stream_region(view->source, &stream_request, &image,
                                                     &stream_info, &stats);
        }
        if (image_status != QW_STATUS_OK) {
            qwi__memory_free(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);
            qwi__memory_release_reserved(view->context, plan->output_bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi_image_failure(image_status, "decoding the streaming view");
        }
        qwi__scratch_observe(view->context, stream_info.working_bytes, 1);
        if (image.format != (int)QWIMAGE_PIXEL_RGBA32 || image.pixels == NULL ||
            image.width != plan->tile_w || image.height != plan->tile_h ||
            image.size != plan->output_bytes) {
            qwimage_pixels_release(&image);
            qwi__memory_free(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);
            qwi__memory_release_reserved(view->context, plan->output_bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "the streaming decode returned inconsistent RGBA32 output");
        }
        if (cancel != NULL && cancel(cancel_context)) {
            qwimage_pixels_release(&image);
            qwi__memory_free(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);
            qwi__memory_release_reserved(view->context, plan->output_bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                             "the view request was cancelled after decoding and before cache "
                             "publication");
        }
        pixels = image.pixels;
        out_size = image.size;
        image.pixels = NULL;
        qwimage_pixels_release(&image);
        qwi__memory_free(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);
        if (cancel != NULL && cancel(cancel_context)) {
            free(pixels);
            qwi__memory_release_reserved(view->context, plan->output_bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                             "the view request was cancelled before publishing its result");
        }
        /* Generation final check before any cache write: a superseded request
         * still completes (the job state stays SUCCEEDED and qwi_job_result
         * reports QWI_E_STALE) but must not populate the cache. */
        if (generation != qwi__atomic_load64(&view->generation)) {
            cacheable = 0;
        }
        if (cacheable) {
            cache_bytes = qwi__cache_store(active_cache, &key, pixels, out_size);
        }
        /* Commits the reserved output bytes to OUTPUT (or frees the pixels and
         * releases the reservation on failure). */
        buffer = qwi__buffer_new_reserved(view->context, pixels, out_size,
                                          (uint32_t)QWI_BUFFER_RGBA8, plan->tile_w,
                                          plan->tile_h, free, pixels);
        if (buffer == NULL) {
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__last_status();
        }
        if (cancel != NULL && cancel(cancel_context)) {
            qwi_buffer_release(buffer);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                             "the view request was cancelled before publishing its result");
        }
        *out_buffer = buffer;
        if (out_result != NULL) {
            qwi_view_result_fill(out_result, generation, plan, request, plan->flags,
                                 0u, plan->decode_working_bytes, cache_bytes);
        }
        return QWI_OK;
    }

    /* Fallback: full-frame decode through A's buffer-based entry.  The whole
     * session cost (materialised reader bytes + decoded raster + working
     * raster + output) is admitted before any read or decode; nothing here
     * runs unaccounted. */
    {
        uint64_t total_need = plan->source_bytes + plan->decoded_bytes +
                              plan->decode_working_bytes + plan->output_bytes;
        int cancelled = 0;

        status = qwi__memory_admit_total(view->context, total_need, 1);
        if (status != QWI_OK) {
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return status;
        }
        qwi__memory_commit(view->context, QWI_ACCT_SOURCE, plan->source_bytes);
        qwi__memory_commit(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
        qwi__memory_commit(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);
        /* The output bytes stay reserved until the returned buffer takes them. */

        memset(&image, 0, sizeof(image));
        memset(&stats, 0, sizeof(stats));
        qwi__scratch_observe(view->context, 0u, 0);
        qwi__acct_counter(view->context, QWI_ACCT_CTR_DECODE, 1u);
        status = qwi__source_view_decode(view->source, plan->image_frame_index, plan->dw,
                                         plan->dh, plan->apply_orientation, cancel,
                                         cancel_context, &image, &stats);
        if (status != QWI_OK) {
            qwi__memory_free(view->context, QWI_ACCT_SOURCE, plan->source_bytes);
            qwi__memory_free(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
            qwi__memory_free(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);
            qwi__memory_release_reserved(view->context, plan->output_bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return status;
        }
        if (image.format != (int)QWIMAGE_PIXEL_RGBA32 || image.pixels == NULL ||
            image.width != plan->dw || image.height != plan->dh) {
            qwimage_pixels_release(&image);
            qwi__memory_free(view->context, QWI_ACCT_SOURCE, plan->source_bytes);
            qwi__memory_free(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
            qwi__memory_free(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);
            qwi__memory_release_reserved(view->context, plan->output_bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "the full-frame decode did not return the expected RGBA32 raster");
        }
        if (cancel != NULL && cancel(cancel_context)) {
            qwimage_pixels_release(&image);
            qwi__memory_free(view->context, QWI_ACCT_SOURCE, plan->source_bytes);
            qwi__memory_free(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
            qwi__memory_free(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);
            qwi__memory_release_reserved(view->context, plan->output_bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                             "the view request was cancelled after decoding and before scaling");
        }

        out_size = (size_t)plan->output_bytes;
        pixels = (uint8_t *)malloc(out_size != 0u ? out_size : 1u);
        if (pixels == NULL) {
            qwimage_pixels_release(&image);
            qwi__memory_free(view->context, QWI_ACCT_SOURCE, plan->source_bytes);
            qwi__memory_free(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
            qwi__memory_free(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);
            qwi__memory_release_reserved(view->context, plan->output_bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "out of memory allocating the view tile (%zu bytes)", out_size);
        }
        memset(pixels, 0, out_size);

        origin_x = qwi_floor_q32(request->origin_x_q32) + (int64_t)plan->tile_x;
        origin_y = qwi_floor_q32(request->origin_y_q32) + (int64_t)plan->tile_y;
        for (oy = 0u; oy < plan->tile_h && cancelled == 0; ++oy) {
            uint8_t *dst_row = pixels + (size_t)oy * (size_t)plan->tile_w * 4u;
            int64_t sy = origin_y + (int64_t)oy;
            uint32_t dy = 0u;
            int y_inside = sy >= 0 && (uint64_t)sy < plan->sh;
            if (cancel != NULL && cancel(cancel_context)) {
                cancelled = 1;
                break;
            }
            if (y_inside) {
                uint64_t a = (uint64_t)(2 * sy + 1);
                /* Canonical v2 mapping: the denominator is the rounded scaled
                 * dimension (sw/sh), not the requested rational. */
                dy = (uint32_t)qwi_muldiv_cap(a, (uint64_t)plan->dh,
                                              2u * plan->sh,
                                              (uint64_t)plan->dh - 1u);
            }
            for (ox = 0u; ox < plan->tile_w; ++ox) {
                int64_t sx = origin_x + (int64_t)ox;
                uint32_t dx;
                if (!y_inside || sx < 0 || (uint64_t)sx >= plan->sw) {
                    continue; /* stays transparent black (0,0,0,0) */
                }
                dx = (uint32_t)qwi_muldiv_cap((uint64_t)(2 * sx + 1),
                                              (uint64_t)plan->dw,
                                              2u * plan->sw,
                                              (uint64_t)plan->dw - 1u);
                memcpy(dst_row + (size_t)ox * 4u,
                       image.pixels + (size_t)dy * image.stride + (size_t)dx * 4u, 4u);
                qwi__acct_counter(view->context, QWI_ACCT_CTR_COPY, 1u);
            }
        }
        qwimage_pixels_release(&image);
        qwi__memory_free(view->context, QWI_ACCT_SOURCE, plan->source_bytes);
        qwi__memory_free(view->context, QWI_ACCT_DECODED, plan->decoded_bytes);
        qwi__memory_free(view->context, QWI_ACCT_WORKING, plan->decode_working_bytes);

        if (cancelled != 0 || (cancel != NULL && cancel(cancel_context))) {
            free(pixels);
            qwi__memory_release_reserved(view->context, plan->output_bytes);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                             "the view request was cancelled during scaling and nothing was "
                             "published");
        }
        if (generation != qwi__atomic_load64(&view->generation)) {
            cacheable = 0;
        }
        if (cacheable) {
            cache_bytes = qwi__cache_store(active_cache, &key, pixels, out_size);
        }
        buffer = qwi__buffer_new_reserved(view->context, pixels, out_size,
                                          (uint32_t)QWI_BUFFER_RGBA8, plan->tile_w,
                                          plan->tile_h, free, pixels);
        if (buffer == NULL) {
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__last_status();
        }
        if (cancel != NULL && cancel(cancel_context)) {
            qwi_buffer_release(buffer);
            if (out_result != NULL) {
                memset(out_result, 0, sizeof(*out_result));
            }
            return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "view.cancelled",
                             "the view request was cancelled before publishing its result");
        }
        *out_buffer = buffer;
        if (out_result != NULL) {
            qwi_view_result_fill(out_result, generation, plan, request, plan->flags,
                                 (uint64_t)stats.decoded_bytes, plan->decode_working_bytes,
                                 cache_bytes);
        }
        return QWI_OK;
    }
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
