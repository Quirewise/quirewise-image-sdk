/* ------------------------------------------------------------------------- */
/* 8. open/close loops and 100 interactions                                   */
/* ------------------------------------------------------------------------- */

static void test_open_close_loops(void)
{
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    int i;
    QwiContext *context;
    QwiViewRequest req = base_request(9u, 7u);

    if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
        fprintf(stderr, "open_close: before context\n");
        fflush(stderr);
    }
    context = new_context();
    if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
        fprintf(stderr, "open_close: context created\n");
        fflush(stderr);
    }

    /* 20 open/render/close cycles sharing one context: all accounting returns
     * to zero after every cycle and the cache/view ownership is released. */
    for (i = 0; i < 20; ++i) {
        QwiSource *source = NULL;
        QwiView *view = NULL;
        QwiBuffer *buffer;
        QwiViewResult res;
        QwiMemoryUsage u;
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
            fprintf(stderr, "open_close: cycle %d start path=%s\n", i, path);
            fflush(stderr);
        }
        CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
            fprintf(stderr, " cycle-a %d opened\n", i);
            fflush(stderr);
        }
        CHECK_OK(qwi_view_create(context, source, NULL, &view));
        buffer = render_ok(view, &req, &res);
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
            fprintf(stderr, " cycle-a %d rendered\n", i);
        }
        CHECK(buffer != NULL);
        qwi_buffer_release(buffer);
        qwi_view_release(view);
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
            fprintf(stderr, " cycle-a %d view released\n", i);
        }
        qwi_source_release(source);
        u = get_memory_usage(context);
        CHECK(u.total_live == 0u && u.reserved_live == 0u);
        CHECK(u.cache_live == 0u && u.source_live == 0u && u.output_live == 0u);
        CHECK(u.working_live == 0u && u.decoded_live == 0u && u.job_live == 0u);
    }

    /* 20 open/shutdown/context-close cycles with a fresh context */
    for (i = 0; i < 20; ++i) {
        QwiContext *c = new_context();
        QwiSource *source = NULL;
        QwiView *view = NULL;
        QwiBuffer *buffer;
        QwiViewResult res;
        CHECK_OK(qwi_source_open_path(c, path, NULL, &source));
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
            fprintf(stderr, " cycle-b %d opened\n", i);
        }
        CHECK_OK(qwi_view_create(c, source, NULL, &view));
        buffer = render_ok(view, &req, &res);
        CHECK(buffer != NULL);
        qwi_buffer_release(buffer);
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
            fprintf(stderr, " cycle-b %d rendered\n", i);
        }
        CHECK_OK(qwi_context_shutdown(c, 5000u));
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
            fprintf(stderr, " cycle-b %d shutdown\n", i);
        }
        qwi_context_release(c);
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
            fprintf(stderr, " cycle-b %d released\n", i);
        }
    }
    qwi_context_release(context);
}

static void test_hundred_interactions(void)
{
    QwiContext *context = new_context();
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    QwiSource *source = NULL;
    QwiView *view = NULL;
    int i;
    int ok = 0;
    QwiMemoryUsage peak;
    uint64_t generation = 0u;
    QwiViewResult res;
    QwiBuffer *buffer;

    CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    for (i = 0; i < 100; ++i) {
        QwiViewRequest req = base_request(9u, 7u);
        /* continuous pan and non-integral zoom around the small image */
        req.scale_num = (uint32_t)((i % 5) + 1);
        req.scale_den = 4u;
        req.origin_x_q32 = ((int64_t)(i % 7) - 2) * (INT64_C(1) << 32);
        req.origin_y_q32 = ((int64_t)(i % 3) - 1) * (INT64_C(1) << 32);
        req.tile_x = (uint32_t)(i % 3);
        req.tile_y = (uint32_t)(i % 2);
        req.tile_width = 3u;
        req.tile_height = 2u;
        buffer = render_ok(view, &req, &res);
        if (buffer != NULL) {
            ok++;
            CHECK(res.generation > generation);
            generation = res.generation;
            qwi_buffer_release(buffer);
            buffer = NULL;
        }
    }
    CHECK(ok == 100);
    /* repeated identical requests must hit the internal cache */
    {
        QwiViewRequest req = base_request(9u, 7u);
        req.scale_num = 1u;
        req.scale_den = 1u;
        buffer = render_ok(view, &req, &res);
        CHECK(buffer != NULL);
        qwi_buffer_release(buffer);
        buffer = render_ok(view, &req, &res);
        CHECK(buffer != NULL);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        CHECK(res.decoded_bytes == 0u);
        qwi_buffer_release(buffer);
    }
    peak = get_memory_usage(context);
    CHECK(peak.total_live <= peak.budget_bytes);
    CHECK(peak.total_peak <= peak.budget_bytes);
    qwi_view_release(view);
    qwi_source_release(source);
    {
        QwiMemoryUsage u = get_memory_usage(context);
        CHECK(u.total_live == 0u && u.reserved_live == 0u && u.cache_live == 0u);
    }
    qwi_context_release(context);
}

/* Old results/snapshots stay valid across new renders, revision changes and
 * cache eviction.  A buffer returned earlier is immutable and never reused. */
static void test_old_results_and_buffers(void)
{
    QwiContext *context = new_context();
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiViewRequest req = base_request(9u, 7u);
    QwiViewResult res;
    QwiBuffer *b1;
    QwiBuffer *b2;
    uint8_t *copy1;
    uint8_t *copy2;
    size_t size1 = 0u, size2 = 0u;
    QwiCacheOptions co = QWI_CACHE_OPTIONS_INIT;
    QwiCache *cache = NULL;
    QwiViewOptions vo = view_options_init();
    QwiView *v2 = NULL;

    CHECK_OK(qwi_source_open_path(context, path, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    b1 = render_ok(view, &req, &res);

    co.max_bytes = 512u;
    CHECK_OK(qwi_cache_create(context, &co, &cache));
    vo.cache = cache;
    vo.revision = 3u;
    CHECK_OK(qwi_view_create(context, source, &vo, &v2));
    b2 = render_ok(v2, &req, &res);
    CHECK(b1 != NULL && b2 != NULL);
    copy1 = copy_buffer(b1, &size1);
    copy2 = copy_buffer(b2, &size2);
    CHECK(size1 == size2 && copy1 != NULL && copy2 != NULL);
    CHECK(memcmp(copy1, copy2, size1) == 0);
    /* force cache eviction/changes and re-render v2; the old buffers stay */
    {
        QwiViewRequest other = base_request(9u, 7u);
        other.viewport_width = 8u;
        other.viewport_height = 6u;
        QwiBuffer *b3 = render_ok(v2, &other, &res);
        CHECK(b3 != NULL);
        qwi_buffer_release(b3);
    }
    {
        uint8_t *copy3 = copy_buffer(b1, &size2);
        CHECK(copy3 != NULL && size1 == size2);
        if (copy3 != NULL) {
            CHECK(memcmp(copy1, copy3, size1) == 0);
            free(copy3);
        }
    }
    {
        uint8_t *copyb = copy_buffer(b2, &size2);
        CHECK(copyb != NULL && size1 == size2 && memcmp(copy2, copyb, size1) == 0);
        free(copyb);
    }
    free(copy1);
    free(copy2);
    qwi_buffer_release(b1);
    qwi_buffer_release(b2);
    qwi_view_release(v2);
    qwi_cache_release(cache);
    qwi_view_release(view);
    qwi_source_release(source);
    {
        QwiMemoryUsage u = get_memory_usage(context);
        CHECK(u.total_live == 0u && u.reserved_live == 0u);
    }
    qwi_context_release(context);
}

/* Error attribution: a nested internal public call (internal default cache
 * creation, open_path -> open_readat) must never replace the outer operation
 * name or leave an ignored error behind. */
static void test_error_attribution(void)
{
    QwiContext *context = new_context();
    const char *path = fixture_path("m61/png/rgba-pattern-9x7.png");
    QwiErrorInfo err;
    QwiSource *source = (QwiSource *)(uintptr_t)1u;
    size_t size = 0u;
    uint8_t *bytes;
    char temp_path[1200];
    int wrote = 0;
    uint64_t base = 0u;

    /* missing file: outer operation is open_path */
    CHECK_ERROR(qwi_source_open_path(context, fixture_path("m61/does-not-exist.png"), NULL,
                                     &source),
                QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "input.open_file");
    memset(&err, 0, sizeof(err));
    (void)qwi_error_get(&err);
    CHECK(strcmp(err.operation, "qwi_source_open_path") == 0);
    CHECK(strcmp(err.detail, "input.open_file") == 0);

    /* empty file: the failure comes from the nested open_readat, but the
     * visible operation must still be qwi_source_open_path */
    CHECK_ERROR(qwi_source_open_path(context, fixture_path("m61/bad/empty.bin"), NULL, &source),
                QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "input.empty");
    memset(&err, 0, sizeof(err));
    (void)qwi_error_get(&err);
    CHECK(strcmp(err.operation, "qwi_source_open_path") == 0);
    CHECK(strcmp(err.detail, "input.empty") == 0);

    /* alias reports its own public name, with the same status/detail */
    CHECK_ERROR(qwi_source_open_file(context, fixture_path("m61/does-not-exist.png"), NULL,
                                     &source),
                QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "input.open_file");
    memset(&err, 0, sizeof(err));
    (void)qwi_error_get(&err);
    CHECK(strcmp(err.operation, "qwi_source_open_file") == 0);
    CHECK(strcmp(err.detail, "input.open_file") == 0);

    /* corrupt PNG data: open succeeds (header is valid), the default reader
     * view's first render fails inside the stream.  The visible operation must
     * be qwi_view_render, never the internal qwi_cache_create. */
    bytes = load_corpus("png/rgb-opaque-13x5.png", &size);
    CHECK(bytes != NULL && size > 60u);
    if (bytes != NULL && size > 60u) {
        size_t corrupt_at = size / 2u;
        bytes[corrupt_at] ^= 0x5Au;
        (void)snprintf(temp_path, sizeof(temp_path), "%s", "qwi_m7_corrupt_input.png");
        wrote = qwi_test_write_file(temp_path, bytes, size);
    }
    if (wrote) {
        QwiView *view = NULL;
        QwiBuffer *buffer = (QwiBuffer *)(uintptr_t)1u;
        QwiViewResult res = view_result_init();
        QwiViewRequest req = base_request(13u, 5u);
        QwiStatus open_status = qwi_source_open_path(context, temp_path, NULL, &source);
        CHECK(open_status == QWI_OK || open_status == QWI_E_CORRUPT);
        if (open_status == QWI_OK) {
            QwiStatus render_status;
            CHECK_OK(qwi_view_create(context, source, NULL, &view));
            base = get_memory_usage(context).total_live;
            render_status = qwi_view_render(view, &req, &buffer, &res);
            CHECK(render_status != QWI_OK);
            CHECK(buffer == NULL);
            memset(&err, 0, sizeof(err));
            (void)qwi_error_get(&err);
            CHECK(err.status == render_status);
            CHECK(strcmp(err.operation, "qwi_view_render") == 0);
            CHECK(strcmp(err.operation, "qwi_cache_create") != 0);
            /* a failed render leaves no cache entry and no kept output */
            {
                QwiMemoryUsage u = get_memory_usage(context);
                CHECK(u.total_live == base && u.reserved_live == 0u);
                CHECK(u.cache_live == 0u);
            }
            qwi_view_release(view);
            qwi_source_release(source);
        } else {
            memset(&err, 0, sizeof(err));
            (void)qwi_error_get(&err);
            CHECK(strcmp(err.operation, "qwi_source_open_path") == 0);
        }
        (void)remove(temp_path);
    }
    free(bytes);

    /* successful default-cache render leaves no error from the internal
     * qwi_cache_create behind */
    {
        QwiSource *s = NULL;
        QwiView *v = NULL;
        QwiBuffer *b = NULL;
        QwiViewResult r = view_result_init();
        QwiViewRequest req = base_request(9u, 7u);
        CHECK_OK(qwi_source_open_path(context, path, NULL, &s));
        CHECK_OK(qwi_view_create(context, s, NULL, &v));
        CHECK_OK(qwi_view_render(v, &req, &b, &r));
        CHECK(b != NULL);
        CHECK(strcmp(qwi_error_operation(), "") == 0);
        if (b != NULL) {
            qwi_buffer_release(b);
        }
        qwi_view_release(v);
        qwi_source_release(s);
    }
    qwi_context_release(context);
}

/* Scaled-window cache: whole-viewport renders (viewport >= 1024) reuse a
 * cached window (whole scaled image when it fits), serve pans as pure crops
 * with pixels identical to the reference render, and retain nothing when the
 * cache entry limit cannot hold the window. */
static void test_window_cache_semantics(void)
{
    QwiContext *context = new_context();
    const char *path = fixture_path("m61/png/rgba-large-257x193.png");
    size_t fsize = 0u;
    uint8_t *file_bytes = load_corpus("png/rgba-large-257x193.png", &fsize);
    QwiSource *reader_src = NULL;
    QwiSource *byte_src = NULL;
    QwiView *rview = NULL;
    QwiView *bview = NULL;
    QwiViewRequest req = base_request(1024u, 768u);
    QwiViewRequest pan = base_request(1024u, 768u);
    QwiBuffer *rb = NULL;
    QwiBuffer *bb = NULL;
    QwiViewResult rres;
    uint8_t *rcopy;
    uint8_t *bcopy;
    size_t rsize = 0u, bsize = 0u;
    QwiReaderStats before, after;

    CHECK(file_bytes != NULL && fsize > 0u);
    CHECK_OK(qwi_source_open_path(context, path, NULL, &reader_src));
    CHECK_OK(qwi_source_open_bytes(context, file_bytes, fsize, NULL, &byte_src));
    CHECK_OK(qwi_view_create(context, reader_src, NULL, &rview)); /* default cache */
    CHECK_OK(qwi_view_create(context, byte_src, NULL, &bview));   /* reference */

    /* first whole-viewport render builds a scaled window (257x193) and crops */
    rb = render_ok(rview, &req, &rres);
    CHECK(rb != NULL);
    CHECK((rres.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
    CHECK(rres.output_bytes == 1024u * 768u * 4u);
    CHECK(rres.cache_bytes == 257u * 193u * 4u);
    bcopy = render_whole(bview, req, &(QwiViewResult)QWI_VIEW_RESULT_INIT, &bsize);
    CHECK(bcopy != NULL && bsize == 1024u * 768u * 4u);
    rcopy = copy_buffer(rb, &rsize);
    CHECK(rcopy != NULL && rsize == bsize);
    if (rcopy != NULL && bcopy != NULL) {
        CHECK(memcmp(rcopy, bcopy, rsize) == 0);
    }
    free(rcopy);
    free(bcopy);
    qwi_buffer_release(rb);
    rb = NULL;

    /* repeat and pan (different origin, same scale): window hits, zero
     * decode, zero reader traffic, pixels equal the reference crop. */
    {
        QwiViewResult r2 = view_result_init();
        before = get_reader_stats(reader_src, 0);
        CHECK_OK(qwi_view_render(rview, &req, &rb, &r2));
        CHECK(rb != NULL);
        CHECK((r2.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        CHECK(r2.decoded_bytes == 0u && r2.working_bytes == 0u);
        qwi_buffer_release(rb);
        rb = NULL;
        rcopy = copy_buffer(rb, &rsize);
        (void)rcopy;
        after = get_reader_stats(reader_src, 0);
        CHECK(after.calls == before.calls && after.bytes_read == before.bytes_read);

        pan.origin_x_q32 = (int64_t)150 * (INT64_C(1) << 32);
        pan.origin_y_q32 = (int64_t)80 * (INT64_C(1) << 32);
        r2 = view_result_init();
        CHECK_OK(qwi_view_render(rview, &pan, &rb, &r2));
        CHECK(rb != NULL);
        CHECK((r2.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) != 0u);
        CHECK(r2.cache_bytes == 1024u * 768u * 4u);
        rcopy = copy_buffer(rb, &rsize);
        bcopy = render_whole(bview, pan, &(QwiViewResult)QWI_VIEW_RESULT_INIT, &bsize);
        CHECK(rcopy != NULL && bcopy != NULL && rsize == bsize);
        if (rcopy != NULL && bcopy != NULL) {
            CHECK(memcmp(rcopy, bcopy, rsize) == 0);
        }
        free(rcopy);
        free(bcopy);
        qwi_buffer_release(rb);
        rb = NULL;
        after = get_reader_stats(reader_src, 0);
        CHECK(after.calls == before.calls);
    }

    /* entry limit too small for the window: no window, and the 3 MiB output
     * does not fit either -> zero retention, both renders decode again. */
    {
        QwiCacheOptions co = QWI_CACHE_OPTIONS_INIT;
        QwiCache *small = NULL;
        QwiViewOptions vo = view_options_init();
        QwiView *sv = NULL;
        QwiCacheStats cs = QWI_CACHE_STATS_INIT;
        QwiViewResult r2 = view_result_init();
        co.max_bytes = 64u * 1024u;
        CHECK_OK(qwi_cache_create(context, &co, &small));
        vo.cache = small;
        CHECK_OK(qwi_view_create(context, reader_src, &vo, &sv));
        CHECK_OK(qwi_view_render(sv, &req, &rb, &r2));
        CHECK(rb != NULL);
        CHECK(r2.cache_bytes == 0u);
        qwi_buffer_release(rb);
        rb = NULL;
        r2 = view_result_init();
        CHECK_OK(qwi_view_render(sv, &req, &rb, &r2));
        CHECK(rb != NULL);
        CHECK((r2.flags & (uint32_t)QWI_VIEW_FLAG_FROM_CACHE) == 0u);
        CHECK(r2.cache_bytes == 0u);
        qwi_buffer_release(rb);
        rb = NULL;
        CHECK_OK(qwi_cache_stats(small, &cs));
        CHECK(cs.entries == 0u && cs.bytes == 0u);
        qwi_view_release(sv);
        qwi_cache_release(small);
    }

    qwi_view_release(rview);
    qwi_view_release(bview);
    qwi_source_release(reader_src);
    qwi_source_release(byte_src);
    free(file_bytes);
    {
        QwiMemoryUsage u = get_memory_usage(context);
        CHECK(u.total_live == 0u && u.reserved_live == 0u);
    }
    qwi_context_release(context);
}

/* Fallback full-frame scaling must use the canonical v2 (rounded scaled dst)
 * mapping: source = floor((2*scaled+1)*source_dim/(2*rounded_scaled_dim)),
 * clamped to source_dim-1, with transparent pixels outside [0,sw)x[0,sh).
 * This runs on a byte source (no positional reader -> full-frame fallback). */
static void test_fallback_canonical_mapping(void)
{
    QwiContext *context = new_context();
    size_t fsize = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &fsize);
    QwiSource *source = NULL;
    QwiView *view = NULL;
    uint32_t rw = 0u, rh = 0u;
    size_t rsize = 0u;
    uint8_t *raster;
    size_t index;

    CHECK(bytes != NULL && fsize > 0u);
    CHECK_OK(qwi_source_open_bytes(context, bytes, fsize, NULL, &source));
    raster = thumbnail_copy(source, 0u, 9u, 7u, (uint32_t)QWI_ORIENTATION_APPLY,
                            &rw, &rh, &rsize, NULL);
    CHECK(raster != NULL && rw == 9u && rh == 7u && rsize == 9u * 7u * 4u);
    CHECK_OK(qwi_view_create(context, source, NULL, &view));

    /* Non-integer rational 2/3 (sw=6, sh=5), negative Q32.32 origins that
     * floor to (-1,-1): vx=1..6, vy=1..5 map into the image; the border is
     * transparent black.  Old den/num rational maps these samples elsewhere. */
    {
        QwiViewRequest req = base_request(10u, 8u);
        QwiViewResult res;
        QwiBuffer *buffer;
        size_t out_size = 0u;
        uint8_t *out;
        uint8_t *expected = (uint8_t *)malloc(10u * 8u * 4u);
        req.scale_num = 2u;
        req.scale_den = 3u;
        req.origin_x_q32 = -(INT64_C(1) << 31); /* -0.5 px -> floor -1 */
        req.origin_y_q32 = -(INT64_C(1) << 32); /* -1.0 px -> floor -1 */
        CHECK(expected != NULL);
        ref_tile(raster, 9u, 7u, &req, 10u, 8u, expected);
        buffer = render_ok(view, &req, &res);
        CHECK(buffer != NULL);
        out = copy_buffer(buffer, &out_size);
        CHECK(out != NULL && out_size == 10u * 8u * 4u);
        CHECK(res.width == 10u && res.height == 8u);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) != 0u);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_NATIVE_REGION) == 0u);
        CHECK((res.flags & (uint32_t)QWI_VIEW_FLAG_SCALED) != 0u);
        CHECK(memcmp(out, expected, out_size) == 0);
        /* transparent border and an opaque inside sample */
        CHECK(out[(0u * 10u + 0u) * 4u + 3u] == 0u);
        CHECK(out[(0u * 10u + 1u) * 4u + 3u] == 0u);
        CHECK(out[(1u * 10u + 1u) * 4u + 3u] == 255u);
        CHECK(out[(5u * 10u + 6u) * 4u + 3u] == 255u);
        free(out);
        free(expected);
        qwi_buffer_release(buffer);
    }

    /* Non-integer rational 4/3 (sw=12, sh=9): a sub-tile render equals the
     * canonical mapping and the matching crop of the whole-viewport render. */
    {
        QwiViewRequest whole = base_request(12u, 10u);
        QwiViewRequest tile = base_request(12u, 10u);
        QwiViewResult whole_res, tile_res;
        QwiBuffer *whole_buf, *tile_buf;
        size_t whole_size = 0u, tile_size = 0u;
        uint8_t *whole_out, *tile_out;
        uint8_t *expected = (uint8_t *)malloc(6u * 5u * 4u);
        uint32_t oy, ox;
        whole.scale_num = 4u;
        whole.scale_den = 3u;
        tile.scale_num = 4u;
        tile.scale_den = 3u;
        tile.tile_x = 2u;
        tile.tile_y = 1u;
        tile.tile_width = 6u;
        tile.tile_height = 5u;
        CHECK(expected != NULL);
        ref_tile(raster, 9u, 7u, &tile, 6u, 5u, expected);
        whole_buf = render_ok(view, &whole, &whole_res);
        tile_buf = render_ok(view, &tile, &tile_res);
        CHECK(whole_buf != NULL && tile_buf != NULL);
        whole_out = copy_buffer(whole_buf, &whole_size);
        tile_out = copy_buffer(tile_buf, &tile_size);
        CHECK(whole_out != NULL && whole_size == 12u * 10u * 4u);
        CHECK(tile_out != NULL && tile_size == 6u * 5u * 4u);
        CHECK(tile_res.width == 6u && tile_res.height == 5u);
        CHECK((tile_res.flags & (uint32_t)QWI_VIEW_FLAG_POST_CROP) != 0u);
        CHECK((tile_res.flags & (uint32_t)QWI_VIEW_FLAG_SCALED) != 0u);
        CHECK(memcmp(tile_out, expected, tile_size) == 0);
        for (oy = 0u; oy < 5u; ++oy) {
            for (ox = 0u; ox < 6u; ++ox) {
                index = ((size_t)(1u + oy) * 12u + (size_t)(2u + ox)) * 4u;
                CHECK(memcmp(tile_out + ((size_t)oy * 6u + ox) * 4u,
                             whole_out + index, 4u) == 0);
            }
        }
        free(whole_out);
        free(tile_out);
        free(expected);
        qwi_buffer_release(whole_buf);
        qwi_buffer_release(tile_buf);
    }

    free(raster);
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    {
        QwiMemoryUsage u = get_memory_usage(context);
        CHECK(u.total_live == 0u && u.reserved_live == 0u);
    }
    qwi_context_release(context);
}

int main(void)
{
    setvbuf(stderr, NULL, _IONBF, 0);
    if (getenv("QWI_M7_TEST_ONLY") != NULL &&
        strcmp(getenv("QWI_M7_TEST_ONLY"), "open_close") == 0) {
        test_open_close_loops();
        TEST_MAIN_REPORT("qwi_m7_test");
    }
#define RUN(fn)                                                                        \
    do {                                                                               \
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {                                   \
            fprintf(stderr, "RUN %s\n", #fn);                                          \
            fflush(stderr);                                                            \
        }                                                                              \
        fn();                                                                          \
    } while (0)
    RUN(test_open_path_reader_stats);
    RUN(test_open_path_errors);
    RUN(test_source_caps);
    RUN(test_total_budget_boundaries);
    RUN(test_cache_identity_and_defaults);
    RUN(test_fallback_accounting);
    RUN(test_async_cancel_and_shutdown);
    RUN(test_layouts_and_legacy);
    RUN(test_open_close_loops);
    RUN(test_hundred_interactions);
    RUN(test_old_results_and_buffers);
    RUN(test_error_attribution);
    RUN(test_window_cache_semantics);
    RUN(test_fallback_canonical_mapping);
    {
        QwiContext *c = new_context();
        if (getenv("QWI_M7_TEST_VERBOSE") != NULL) {
            fprintf(stderr, "RUN test_multithread_file_reads\n");
        }
        test_multithread_file_reads(c);
        qwi_context_release(c);
    }
    TEST_MAIN_REPORT("qwi_m7_test");
}
