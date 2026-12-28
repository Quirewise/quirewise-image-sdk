QwiStatus qwi_source_open_path(QwiContext *context, const char *utf8_path,
                               const QwiSourceOptions *options, QwiSource **out_source)
{
    QwiSource *source = NULL;
    QwiSourceOptions opts;
    QwiFileReader *reader = NULL;
    QwiStatus status;
    QwiErrorScope error_scope;

    qwi__error_reset("qwi_source_open_path");
    if (out_source != NULL) {
        *out_source = NULL;
    }
    if (context == NULL || utf8_path == NULL || out_source == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_open_path requires a context, a UTF-8 path and an output");
    }
    if (qwi__context_is_shutdown(context)) {
        return qwi__fail_context_closed();
    }
    if (utf8_path[0] == '\0') {
        return qwi__fail(QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "input.open_file",
                         "the path is empty");
    }
    /* M7: BORROW is meaningless for positional sources; reject it with the
     * same diagnostic as qwi_source_open_readat before touching the file. */
    if (options != NULL) {
        opts = *options;
        if (opts.struct_size == (uint32_t)sizeof(opts) &&
            opts.version == (uint32_t)QWI_BROWSE_API_VERSION &&
            (opts.flags & (uint32_t)QWI_SOURCE_OPEN_BORROW) != 0u) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                             "QWI_SOURCE_OPEN_BORROW applies to byte sources only");
        }
    }
    if (!qwi_file_open_state(utf8_path, &reader)) {
        return qwi__fail(QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "input.open_file",
                         "cannot open the file at the supplied UTF-8 path");
    }
    qwi__error_scope_save(&error_scope);
    status = qwi_source_open_readat(context, reader->size, qwi_file_read_at, reader, options,
                                    &source);
    qwi__error_scope_adopt(&error_scope, status);
    if (status != QWI_OK) {
        qwi_file_reader_close(reader);
        return status;
    }
    /* The source now owns the file handle; it closes it when the payload is
     * released (last view/job dropped or context released). */
    ((QwiSource *)((QwiHandle *)(void *)source)->payload)->reader_user_free =
        qwi_file_reader_close;
#if !defined(_WIN32)
    reader->source = (QwiSource *)((QwiHandle *)(void *)source)->payload;
#endif
    *out_source = source;
    return QWI_OK;
}

QwiStatus qwi_source_open_file(QwiContext *context, const char *utf8_path,
                               const QwiSourceOptions *options, QwiSource **out_source)
{
    QwiErrorScope error_scope;
    QwiStatus status;

    qwi__error_reset("qwi_source_open_file");
    qwi__error_scope_save(&error_scope);
    status = qwi_source_open_path(context, utf8_path, options, out_source);
    qwi__error_scope_adopt(&error_scope, status);
    return status;
}

QwiStatus qwi_source_open_bytes(QwiContext *context, const uint8_t *bytes, size_t size,
                                const QwiSourceOptions *options, QwiSource **out_source)
{
    QwImagePixelsInfo image;
    QwStatus image_status;
    QwiStatus status;
    QwiSource *source;
    QwiHandle *handle;
    int borrow = 0;
    uint64_t tag;

    qwi__error_reset("qwi_source_open_bytes");
    if (out_source != NULL) {
        *out_source = NULL;
    }
    if (context == NULL || out_source == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_open_bytes requires a context and an output handle");
    }
    if (qwi__context_is_shutdown(context)) {
        return qwi__fail_context_closed();
    }
    if (bytes == NULL && size != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_open_bytes requires a byte buffer when size is not zero");
    }
    status = qwi_parse_source_options(options, 0, &borrow);
    if (status != QWI_OK) {
        return status;
    }
    if (size == 0u) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "input.empty",
                         "the input is empty (%zu bytes)", size);
    }
    if ((uint64_t)size > context->max_encoded_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "input.too_large",
                         "encoded input of %zu bytes exceeds max_encoded_bytes %llu", size,
                         (unsigned long long)context->max_encoded_bytes);
    }
    memset(&image, 0, sizeof(image));
    image.struct_size = sizeof(image);
    image_status = qwimage_pixels_info(bytes, size, &image);
    if (image_status != QW_STATUS_OK) {
        return qwi_image_failure(image_status, "probing the source");
    }
    if (image.detect != QWIMAGE_DETECT_SUPPORTED) {
        return qwi_reject_detect((uint32_t)image.detect);
    }
    status = qwi_check_context_limits(context, &image);
    if (status != QWI_OK) {
        return status;
    }

    source = (QwiSource *)calloc(1u, sizeof(*source));
    if (source == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a source");
    }
    source->context = context;
    source->refs = 1u;
    source->kind = borrow ? QWI_SOURCE_KIND_BORROWED : QWI_SOURCE_KIND_OWNED;
    source->reader_min_offset = UINT64_MAX;
    source->total_size = (uint64_t)size;
    tag = qwi_source_tag(bytes, size);
    if (borrow) {
        source->bytes = bytes;
    } else {
        QwiSourceContent *content;
        QwiStatus admit;

        /* The copied encoded bytes are session-held memory: admit them against
         * the total budget before the copy is allocated. */
        admit = qwi__memory_admit_total(context, (uint64_t)size, 1);
        if (admit != QWI_OK) {
            free(source);
            return admit;
        }
        content = (QwiSourceContent *)malloc(sizeof(*content) + size);
        if (content == NULL) {
            qwi__memory_unreserve(context, (uint64_t)size);
            free(source);
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "out of memory copying %zu encoded bytes", size);
        }
        content->refcount = 1u;
        content->tag = tag;
        content->size = size;
        memcpy(content->bytes, bytes, size);
        source->content = content;
        source->bytes = content->bytes;
        source->acct_source_counted = 1u;
        qwi__memory_commit(context, QWI_ACCT_SOURCE, (uint64_t)size);
        /* The initial copy is this handle's input read. */
        source->requested_bytes = (uint64_t)size;
        source->read_bytes = (uint64_t)size;
    }
    qwi_source_fill_public(&image, &source->info);
    qwi_source_detect_interlace(source);
    source->decoded_bpp = qwi_decoded_bpp(image.out_format);
    source->source_id = qwi__atomic_inc64(&qwi_source_id_counter);
    source->info.total_bytes = (uint64_t)size;
    source->info.content_tag = tag;
    source->info.flags |= QWI_SOURCE_FLAG_CONTENT_TAG_KNOWN;
    if (borrow) {
        source->info.flags |= QWI_SOURCE_FLAG_BORROWED_BYTES;
    }
    handle = qwi__handle_new(context, QWI_HANDLE_SOURCE, source);
    if (handle == NULL) {
        qwi__source_payload_free(source);
        return qwi__last_status();
    }
    *out_source = (QwiSource *)handle;
    return QWI_OK;
}

QwiStatus qwi_source_open_readat(QwiContext *context, uint64_t total_size, QwiReadAt read_at,
                                 void *user, const QwiSourceOptions *options,
                                 QwiSource **out_source)
{
    QwImagePixelsInfo image;
    QwImagePixelsReader reader;
    QwiSourceReadContext read_context;
    QwStatus image_status;
    QwiStatus status;
    QwiSource *source;
    QwiHandle *handle;
    int borrow = 0;

    qwi__error_reset("qwi_source_open_readat");
    if (out_source != NULL) {
        *out_source = NULL;
    }
    if (context == NULL || out_source == NULL || read_at == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_open_readat requires a context, a reader and an output");
    }
    if (qwi__context_is_shutdown(context)) {
        return qwi__fail_context_closed();
    }
    status = qwi_parse_source_options(options, 1, &borrow);
    if (status != QWI_OK) {
        return status;
    }
    (void)borrow;
    if (total_size == 0u) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "input.empty",
                         "the positional input has size 0");
    }
    if (total_size > qwi__browse_source_cap(context)) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "budget.source",
                         "positional input of %llu bytes exceeds the browse source limit %llu",
                         (unsigned long long)total_size,
                         (unsigned long long)qwi__browse_source_cap(context));
    }
    source = (QwiSource *)calloc(1u, sizeof(*source));
    if (source == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a source");
    }
    source->context = context;
    source->refs = 1u;
    source->kind = QWI_SOURCE_KIND_READER;
    source->reader_min_offset = UINT64_MAX;
    source->read_at = read_at;
    source->user = user;
    source->total_size = total_size;
    qwi__source_make_reader(source, &read_context, 1, &reader);
    memset(&image, 0, sizeof(image));
    image.struct_size = sizeof(image);
    image_status = qwimage_pixels_info_from(&reader, &image);
    if (image_status != QW_STATUS_OK) {
        status = qwi_image_failure(image_status, "probing the positional source");
        qwi__source_payload_free(source);
        return status;
    }
    if (image.detect != QWIMAGE_DETECT_SUPPORTED) {
        status = qwi_reject_detect((uint32_t)image.detect);
        qwi__source_payload_free(source);
        return status;
    }
    qwi_source_fill_public(&image, &source->info);
    qwi_source_detect_interlace(source);
    source->decoded_bpp = qwi_decoded_bpp(image.out_format);
    source->source_id = qwi__atomic_inc64(&qwi_source_id_counter);
    source->info.total_bytes = total_size;
    source->info.flags |= QWI_SOURCE_FLAG_READER_BACKED;
    handle = qwi__handle_new(context, QWI_HANDLE_SOURCE, source);
    if (handle == NULL) {
        qwi__source_payload_free(source);
        return qwi__last_status();
    }
    *out_source = (QwiSource *)handle;
    return QWI_OK;
}

void qwi_source_release(QwiSource *source)
{
    qwi__error_reset("qwi_source_release");
    qwi__release_handle(source, QWI_HANDLE_SOURCE);
}

/* ------------------------------------------------------------------------- */
/* info / frame_info / share                                                 */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_source_info(const QwiSource *source, QwiSourceInfo *out_info)
{
    QwiSource *resolved;
    QwiStatus status;

    qwi__error_reset("qwi_source_info");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_info requires a non-NULL QwiSourceInfo");
    }
    status = qwi_check_out_header(out_info, sizeof(*out_info), "source_info");
    if (status != QWI_OK) {
        return status;
    }
    if (!qwi_reserved_words_zero((const uint32_t *)out_info, 23u, 2u)) {
        memset(out_info, 0, sizeof(*out_info));
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                         "QwiSourceInfo.reserved must be 0");
    }
    resolved = (QwiSource *)qwi__resolve_handle(source, QWI_HANDLE_SOURCE);
    if (resolved == NULL) {
        memset(out_info, 0, sizeof(*out_info));
        return qwi__last_status();
    }
    *out_info = resolved->info;
    out_info->requested_bytes = resolved->requested_bytes;
    out_info->read_bytes = resolved->read_bytes;
    return QWI_OK;
}

QwiStatus qwi_source_reader_stats(const QwiSource *source, QwiReaderStats *out_stats,
                                  int reset)
{
    QwiSource *resolved;
#if !defined(_WIN32)
    QwiFileReader *file_reader = NULL;
#endif

    qwi__error_reset("qwi_source_reader_stats");
    if (out_stats == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_reader_stats requires a non-NULL QwiReaderStats");
    }
    if (out_stats->struct_size != (uint32_t)sizeof(*out_stats)) {
        memset(out_stats, 0, sizeof(*out_stats));
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "QwiReaderStats struct_size is %u, library expects %u",
                         (unsigned)out_stats->struct_size, (unsigned)sizeof(*out_stats));
    }
    if (out_stats->version != (uint32_t)QWI_BROWSE_API_VERSION) {
        memset(out_stats, 0, sizeof(*out_stats));
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "QwiReaderStats version is %u, library expects %u",
                         (unsigned)out_stats->version, (unsigned)QWI_BROWSE_API_VERSION);
    }
    resolved = (QwiSource *)qwi__resolve_handle(source, QWI_HANDLE_SOURCE);
    if (resolved == NULL) {
        memset(out_stats, 0, sizeof(*out_stats));
        return qwi__last_status();
    }
#if !defined(_WIN32)
    if (resolved->kind == QWI_SOURCE_KIND_READER && resolved->user != NULL &&
        resolved->reader_user_free == qwi_file_reader_close) {
        file_reader = (QwiFileReader *)resolved->user;
        if (file_reader->count_ready) {
            pthread_mutex_lock(&file_reader->count_lock);
        }
    }
#endif
    memset(out_stats, 0, sizeof(*out_stats));
    out_stats->struct_size = (uint32_t)sizeof(*out_stats);
    out_stats->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out_stats->calls = resolved->reader_calls;
    out_stats->bytes_requested = resolved->requested_bytes;
    out_stats->bytes_read = resolved->read_bytes;
    out_stats->max_request = resolved->reader_max_request;
    out_stats->min_offset = resolved->reader_calls != 0u ? resolved->reader_min_offset
                                                         : UINT64_MAX;
    out_stats->max_end = resolved->reader_max_end;
    out_stats->short_reads = resolved->reader_short_reads;
    if (reset != 0) {
        resolved->requested_bytes = 0u;
        resolved->read_bytes = 0u;
        resolved->reader_calls = 0u;
        resolved->reader_max_request = 0u;
        resolved->reader_min_offset = UINT64_MAX;
        resolved->reader_max_end = 0u;
        resolved->reader_short_reads = 0u;
    }
#if !defined(_WIN32)
    if (file_reader != NULL && file_reader->count_ready) {
        pthread_mutex_unlock(&file_reader->count_lock);
    }
#endif
    return QWI_OK;
}

QwiStatus qwi_source_frame_info(const QwiSource *source, uint32_t index,
                                QwiFrameInfo *out_info)
{
    QwiSource *resolved;

    qwi__error_reset("qwi_source_frame_info");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_frame_info requires a non-NULL QwiFrameInfo");
    }
    resolved = (QwiSource *)qwi__resolve_handle(source, QWI_HANDLE_SOURCE);
    if (resolved == NULL) {
        memset(out_info, 0, sizeof(*out_info));
        return qwi__last_status();
    }
    return qwi__source_frame_info_payload(resolved, index, out_info);
}

QwiStatus qwi__source_frame_info_payload(QwiSource *resolved, uint32_t index,
                                         QwiFrameInfo *out_info)
{
    QwImagePixelsFrameInfo image;
    QwImagePixelsReader reader;
    QwiSourceReadContext read_context;
    QwStatus image_status;
    QwiStatus status;
    size_t image_index;

    qwi__error_reset("qwi_source_frame_info");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_frame_info requires a non-NULL QwiFrameInfo");
    }
    status = qwi_check_out_header(out_info, sizeof(*out_info), "frame_info");
    if (status != QWI_OK) {
        return status;
    }
    if (!qwi_reserved_words_zero((const uint32_t *)out_info, 13u, 2u)) {
        memset(out_info, 0, sizeof(*out_info));
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                         "QwiFrameInfo.reserved must be 0");
    }
    /* The library writes the whole structure: clear the caller's previous
     * contents (keeping the validated header) so inapplicable fields such as
     * delay/loop facts never retain stale values. */
    {
        uint32_t keep_size = out_info->struct_size;
        uint32_t keep_version = out_info->version;
        memset(out_info, 0, sizeof(*out_info));
        out_info->struct_size = keep_size;
        out_info->version = keep_version;
    }
    if (index >= resolved->info.frame_count) {
        memset(out_info, 0, sizeof(*out_info));
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "frame.index",
                         "frame index %u is outside 0..%u", (unsigned)index,
                         (unsigned)resolved->info.frame_count);
    }
    if (resolved->info.has_cover != 0u) {
        image_index = index == 0u ? (size_t)QWIMAGE_PIXELS_DEFAULT_FRAME : (size_t)(index - 1u);
    } else {
        image_index = (size_t)index;
    }
    memset(&image, 0, sizeof(image));
    image.struct_size = sizeof(image);
    if (resolved->kind == QWI_SOURCE_KIND_READER) {
        qwi__source_make_reader(resolved, &read_context, 1, &reader);
        image_status = qwimage_pixels_frame_info_from(&reader, image_index, &image);
    } else {
        image_status = qwimage_pixels_frame_info(resolved->bytes,
                                                 (size_t)resolved->total_size, image_index,
                                                 &image);
    }
    if (image_status != QW_STATUS_OK) {
        memset(out_info, 0, sizeof(*out_info));
        return qwi_image_failure(image_status, "reading frame facts");
    }
    out_info->index = index;
    out_info->kind = qwi_map_frame_kind(image.kind);
    out_info->x = image.offset_x;
    out_info->y = image.offset_y;
    out_info->width = image.rect_width;
    out_info->height = image.rect_height;
    out_info->display_width = image.width;
    out_info->display_height = image.height;
    /* Timing only applies to real animation frames.  A cover/default/page/
     * layer index never carries delay or loop facts. */
    if (out_info->kind == (uint32_t)QWI_FRAME_ANIMATION) {
        out_info->delay_ms = image.has_delay != 0u ? image.delay_ms : 0u;
        out_info->loops = image.loop_count;
        out_info->has_loop = image.has_loop != 0u ? 1u : 0u;
    }
    return QWI_OK;
}

QwiStatus qwi_source_share(const QwiSource *source, QwiContext *target,
                           QwiSource **out_source)
{
    QwiSource *resolved;
    QwiSource *copy;
    QwiHandle *handle;
    QwiStatus status;

    qwi__error_reset("qwi_source_share");
    if (out_source != NULL) {
        *out_source = NULL;
    }
    if (target == NULL || out_source == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_share requires a target context and an output handle");
    }
    resolved = (QwiSource *)qwi__resolve_handle(source, QWI_HANDLE_SOURCE);
    if (resolved == NULL) {
        return qwi__last_status();
    }
    if (resolved->kind != QWI_SOURCE_KIND_OWNED || resolved->content == NULL) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "source.not_shareable",
                         "only copied byte sources can be shared; borrowed and positional "
                         "sources cannot");
    }
    if ((uint64_t)resolved->content->size > target->max_encoded_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "input.too_large",
                         "shared source of %zu bytes exceeds the target max_encoded_bytes",
                         resolved->content->size);
    }
    /* M7: the target session now keeps this content alive as well; admit its
     * bytes in the target before allocating the handle (conservative: the
     * shared buffer is charged to each holding session). */
    status = qwi__memory_admit_total(target, (uint64_t)resolved->content->size, 1);
    if (status != QWI_OK) {
        return status;
    }
    copy = (QwiSource *)calloc(1u, sizeof(*copy));
    if (copy == NULL) {
        qwi__memory_unreserve(target, (uint64_t)resolved->content->size);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a shared source");
    }
    copy->context = target;
    copy->refs = 1u;
    copy->kind = QWI_SOURCE_KIND_OWNED;
    copy->content = resolved->content;
    copy->content->refcount++;
    copy->bytes = copy->content->bytes;
    copy->source_id = qwi__atomic_inc64(&qwi_source_id_counter);
    copy->acct_source_counted = 1u;
    qwi__memory_commit(target, QWI_ACCT_SOURCE, (uint64_t)copy->content->size);
    copy->total_size = (uint64_t)copy->content->size;
    copy->decoded_bpp = resolved->decoded_bpp;
    copy->info = resolved->info;
    /* Own counters: nothing has been read through this handle yet.  The shared
     * payload is already parsed, so no bytes are read again. */
    copy->requested_bytes = 0u;
    copy->read_bytes = 0u;
    handle = qwi__handle_new(target, QWI_HANDLE_SOURCE, copy);
    if (handle == NULL) {
        status = qwi__last_status();
        qwi__source_payload_free(copy);
        return status;
    }
    *out_source = (QwiSource *)handle;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* thumbnail                                                                 */
/* ------------------------------------------------------------------------- */

static QwiStatus qwi_thumbnail_decode(QwiSource *source, const QwImagePixelsThumbnailOptions *options,
                                      QwImagePixels *out_image, QwImagePixelsThumbnailInfo *out_info,
                                      QwImagePixelsStats *out_stats)
{
    QwStatus image_status;

    if (source->kind == QWI_SOURCE_KIND_READER) {
        /* The Image thumbnail entry is buffer-based.  A positional source is
         * materialised through the SDK reader (counted, bounded) first. */
        QwImagePixelsReader reader;
        QwiSourceReadContext read_context;
        uint8_t *data = NULL;
        size_t size = 0u;
        QwiStatus admit;

        /* M7: the whole-file materialisation is session memory and must be
         * admitted before the read starts; the thumbnail scratch itself is
         * unobservable, so the session is flagged accordingly. */
        admit = qwi__memory_admit_total(source->context, source->total_size, 1);
        if (admit != QWI_OK) {
            return admit;
        }
        qwi__memory_commit(source->context, QWI_ACCT_SOURCE, source->total_size);
        qwi__scratch_observe(source->context, 0u, 0);
        qwi__source_make_reader(source, &read_context, 1, &reader);
        image_status = qwimage_pixels_reader_read_all(&reader, &data, &size);
        if (image_status != QW_STATUS_OK) {
            qwi__memory_free(source->context, QWI_ACCT_SOURCE, source->total_size);
            return qwi_image_failure(image_status, "reading the positional source");
        }
        image_status = qwimage_pixels_decode_thumbnail_stats(data, size, options, out_image,
                                                             out_info, out_stats);
        qwimage_pixels_buffer_release(data);
        qwi__memory_free(source->context, QWI_ACCT_SOURCE, source->total_size);
        if (image_status != QW_STATUS_OK) {
            return qwi_image_failure(image_status, "decoding a thumbnail");
        }
        return QWI_OK;
    }
    qwi__scratch_observe(source->context, 0u, 0);
    image_status = qwimage_pixels_decode_thumbnail_stats(source->bytes,
                                                          (size_t)source->total_size, options,
                                                          out_image, out_info, out_stats);
    if (image_status != QW_STATUS_OK) {
        return qwi_image_failure(image_status, "decoding a thumbnail");
    }
    return QWI_OK;
}

QwiStatus qwi_source_thumbnail(const QwiSource *source, const QwiThumbnailOptions *options,
                               QwiBuffer **out_buffer, QwiThumbnailInfo *out_info)
{
    QwiSource *resolved;
    QwiThumbnailOptions request;
    QwImagePixelsThumbnailOptions image_options;
    QwImagePixelsThumbnailInfo image_info;
    QwImagePixelsStats image_stats;
    QwImagePixels image;
    QwiStatus status;
    uint8_t *pixels;
    size_t pixel_bytes;
    size_t row;
    QwiBuffer *buffer;

    qwi__error_reset("qwi_source_thumbnail");
    if (out_buffer != NULL) {
        *out_buffer = NULL;
    }
    /* Validate the caller's output header before anything clears it. */
    if (out_info != NULL) {
        status = qwi_check_out_header(out_info, sizeof(*out_info), "thumbnail_info");
        if (status != QWI_OK) {
            return status;
        }
        if (!qwi_reserved_words_zero((const uint32_t *)out_info, 11u, 2u)) {
            memset(out_info, 0, sizeof(*out_info));
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                             "browse.reserved", "QwiThumbnailInfo.reserved must be 0");
        }
        memset(out_info, 0, sizeof(*out_info));
    }
    if (out_buffer == NULL || options == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_source_thumbnail requires options and an output buffer");
    }
    if (options->struct_size != (uint32_t)sizeof(QwiThumbnailOptions)) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "QwiThumbnailOptions struct_size is %u, library expects %u",
                         (unsigned)options->struct_size, (unsigned)sizeof(QwiThumbnailOptions));
    }
    if (options->version != (uint32_t)QWI_BROWSE_API_VERSION) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "QwiThumbnailOptions version is %u, library expects %u",
                         (unsigned)options->version, (unsigned)QWI_BROWSE_API_VERSION);
    }
    if (options->reserved[0] != 0u || options->reserved[1] != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                         "QwiThumbnailOptions.reserved must be 0");
    }
    if ((options->flags & ~(uint32_t)QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT) != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown QwiThumbnailOptions flags %u", (unsigned)options->flags);
    }
    resolved = (QwiSource *)qwi__resolve_handle(source, QWI_HANDLE_SOURCE);
    if (resolved == NULL) {
        return qwi__last_status();
    }
    request = *options;
    if (request.interpolation != (uint32_t)QWI_THUMB_NEAREST) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "only QWI_THUMB_NEAREST is implemented");
    }
    if (request.colour_policy != (uint32_t)QWI_COLOUR_CODEC_RGBA8) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "only QWI_COLOUR_CODEC_RGBA8 is implemented");
    }
    if (request.orientation != (uint32_t)QWI_ORIENTATION_APPLY &&
        request.orientation != (uint32_t)QWI_ORIENTATION_STORED) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown orientation policy %u", (unsigned)request.orientation);
    }
    if (request.box_width == 0u && request.box_height == 0u) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "thumbnail.box",
                         "thumbnail box_width and box_height are both zero");
    }
    if (request.box_width == 0u) {
        request.box_width = request.box_height;
    } else if (request.box_height == 0u) {
        request.box_height = request.box_width;
    }
    if (request.frame >= resolved->info.frame_count) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "frame.index",
                         "frame index %u is outside 0..%u", (unsigned)request.frame,
                         (unsigned)resolved->info.frame_count);
    }
    if ((request.flags & (uint32_t)QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT) != 0u &&
        (resolved->info.limitations & (uint32_t)QWI_LIMIT_ALPHA_NOT_PRESERVED) != 0u) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "alpha.unsupported",
                         "this source's transparency is flattened by the decoder; exact RGBA "
                         "was required");
    }
    memset(&image_options, 0, sizeof(image_options));
    image_options.struct_size = sizeof(image_options);
    image_options.box_width = request.box_width;
    image_options.box_height = request.box_height;
    if (resolved->info.has_cover != 0u) {
        image_options.frame_index =
            request.frame == 0u ? (uint32_t)QWIMAGE_PIXELS_DEFAULT_FRAME
                                : (uint32_t)(request.frame - 1u);
    } else {
        image_options.frame_index = request.frame;
    }
    image_options.orientation = request.orientation == (uint32_t)QWI_ORIENTATION_APPLY
                                    ? (uint32_t)QWIMAGE_THUMBNAIL_ORIENTATION_AUTO
                                    : (uint32_t)QWIMAGE_THUMBNAIL_ORIENTATION_RAW;
    image_options.sampling = (uint32_t)QWIMAGE_SAMPLE_NEAREST;
    image_options.max_pixels = (size_t)resolved->context->max_pixels;
    image_options.max_bytes = 0u;
    image_options.max_decoded_bytes = (size_t)(resolved->context->max_pixels * 4u);
    memset(&image, 0, sizeof(image));
    memset(&image_info, 0, sizeof(image_info));
    image_info.struct_size = sizeof(image_info);
    memset(&image_stats, 0, sizeof(image_stats));
    image_stats.struct_size = sizeof(image_stats);
    status = qwi_thumbnail_decode(resolved, &image_options, &image, &image_info, &image_stats);
    if (status != QWI_OK) {
        return status;
    }
    if (image.format != QWIMAGE_PIXEL_RGBA32 || image.pixels == NULL) {
        qwimage_pixels_release(&image);
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "the thumbnail decoder did not return RGBA32 pixels (format %d)",
                         (int)image.format);
    }
    pixel_bytes = (size_t)image.width * (size_t)image.height * 4u;
    if (image.width == 0u || image.height == 0u || image.size < pixel_bytes) {
        qwimage_pixels_release(&image);
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "the thumbnail decoder returned inconsistent dimensions");
    }
    pixels = (uint8_t *)malloc(pixel_bytes);
    if (pixels == NULL) {
        qwimage_pixels_release(&image);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory copying the thumbnail");
    }
    for (row = 0u; row < image.height; ++row) {
        memcpy(pixels + row * (size_t)image.width * 4u,
               image.pixels + row * image.stride, (size_t)image.width * 4u);
    }
    qwimage_pixels_release(&image);
    buffer = qwi__buffer_new(resolved->context, pixels, pixel_bytes, (uint32_t)QWI_BUFFER_RGBA8,
                             image_info.width, image_info.height, free, pixels);
    if (buffer == NULL) {
        return qwi__last_status();
    }
    *out_buffer = buffer;
    if (out_info != NULL) {
        out_info->struct_size = (uint32_t)sizeof(QwiThumbnailInfo);
        out_info->version = (uint32_t)QWI_BROWSE_API_VERSION;
        out_info->width = image_info.width;
        out_info->height = image_info.height;
        out_info->frame = request.frame;
        out_info->source = image_info.source;
        out_info->orientation_applied = image_info.orientation_applied != 0u ? 1u : 0u;
        out_info->interpolation = (uint32_t)QWI_THUMB_NEAREST;
        out_info->colour_policy = (uint32_t)QWI_COLOUR_CODEC_RGBA8;
        out_info->limitations = resolved->info.limitations;
        out_info->decoded_bytes = image_stats.decoded_bytes;
        out_info->output_bytes = (uint64_t)pixel_bytes;
    }
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* M6-2 view: full-frame decode through the A thumbnail entry at the exact   */
/* frame display/stored dims.  The SDK does the viewport mapping itself.     */
/* ------------------------------------------------------------------------- */

QwiStatus qwi__source_view_decode(QwiSource *source, uint32_t image_frame_index,
                                  uint32_t box_width, uint32_t box_height, int apply_orientation,
                                  QwImagePixelsCancelFn cancel, void *cancel_context,
                                  QwImagePixels *out_pixels, QwImagePixelsStats *out_stats)
{
    QwImagePixelsThumbnailOptions options;
    QwImagePixelsThumbnailInfo info;
    QwStatus image_status;

    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    options.box_width = box_width;
    options.box_height = box_height;
    options.frame_index = image_frame_index;
    options.orientation = apply_orientation ? (uint32_t)QWIMAGE_THUMBNAIL_ORIENTATION_AUTO
                                            : (uint32_t)QWIMAGE_THUMBNAIL_ORIENTATION_RAW;
    options.sampling = (uint32_t)QWIMAGE_SAMPLE_NEAREST;
    options.cancel = cancel;
    options.cancel_context = cancel_context;
    if (source->kind == QWI_SOURCE_KIND_READER) {
        /* M7: reader-backed browse fallback is bounded by the session total
         * budget (or an explicit QwiBudget decoded cap), not by the editing
         * max_pixels defaults: a 6000x4000 interlaced PNG (24M px, 96 MiB
         * RGBA) must decode under the default 256 MiB browse budget.  An
         * explicit QwiContextOptions.max_pixels still bounds the fallback. */
        uint64_t cap = source->context->budget_decoded_explicit != 0u
                           ? source->context->budget_decoded_bytes
                           : (source->context->budget_total_bytes != 0u
                                  ? source->context->budget_total_bytes
                                  : (uint64_t)QWI_BROWSE_DEFAULT_TOTAL_BYTES);
        uint64_t max_px = source->context->max_pixels_explicit != 0u
                              ? source->context->max_pixels
                              : cap / 4u;

        options.max_pixels = (size_t)(max_px > (uint64_t)SIZE_MAX ? SIZE_MAX : max_px);
        options.max_bytes = 0u;
        options.max_decoded_bytes = (size_t)(cap > (uint64_t)SIZE_MAX ? SIZE_MAX : cap);
    } else {
        options.max_pixels = (size_t)source->context->max_pixels;
        options.max_bytes = 0u;
        options.max_decoded_bytes = (size_t)(source->context->max_pixels * 4u);
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(out_pixels, 0, sizeof(*out_pixels));
    memset(out_stats, 0, sizeof(*out_stats));
    out_stats->struct_size = sizeof(*out_stats);

    if (source->kind == QWI_SOURCE_KIND_READER) {
        /* A's thumbnail entry is buffer based; a positional source is
         * materialised through the SDK reader (counted, bounded) first. */
        QwImagePixelsReader reader;
        QwImagePixelsThumbnailInfo unused;
        QwiSourceReadContext read_context;
        uint8_t *data = NULL;
        size_t size = 0u;

        memset(&unused, 0, sizeof(unused));
        unused.struct_size = sizeof(unused);
        qwi__source_make_reader(source, &read_context, 1, &reader);
        image_status = qwimage_pixels_reader_read_all(&reader, &data, &size);
        if (image_status != QW_STATUS_OK) {
            return qwi_image_failure(image_status, "reading the positional source for a view");
        }
        image_status = qwimage_pixels_decode_thumbnail_stats(
            data, size, &options, out_pixels, &unused, out_stats);
        if (image_status == QW_STATUS_ERR_RESOURCE_LIMIT &&
            options.max_decoded_bytes != 0u) {
            /* M7 large browse fallback: the thumbnail entry caps the full
             * decode at its M6 20 Mpx default unless max_decoded_bytes
             * expresses a larger pixel cap.  When the installed Image still
             * applies that default, perform the same bounded full decode and
             * nearest resample through the lower-level Image entries using
             * the session-budget pixel cap (total/4 or the explicit decoded
             * cap).  Same pixels as the thumbnail fit; still one counted
             * whole-file materialisation and one full decode. */
            QwImagePixelsDecodeOptions decopts;
            QwImagePixelsResampleOptions ropts;
            QwImagePixelsInfo frame_info;
            QwImagePixels image;
            QwImagePixels resampled;
            size_t cap = options.max_decoded_bytes;
            size_t pixel_cap = cap / 4u != 0u ? cap / 4u : 1u;

            memset(&image, 0, sizeof(image));
            memset(&resampled, 0, sizeof(resampled));
            memset(&frame_info, 0, sizeof(frame_info));
            frame_info.struct_size = sizeof(frame_info);
            image_status = qwimage_pixels_info(data, size, &frame_info);
            if (image_status == QW_STATUS_OK) {
                qwimage_pixels_decode_options_init(&decopts);
                decopts.max_pixels = pixel_cap;
                decopts.max_decoded_bytes = cap;
                decopts.cancel = cancel;
                decopts.cancel_context = cancel_context;
                if (options.frame_index == (uint32_t)QWIMAGE_PIXELS_DEFAULT_FRAME) {
                    image_status = qwimage_pixels_decode_ex(data, size, &image, &decopts);
                } else {
                    image_status = qwimage_pixels_decode_frame_ex(
                        data, size, (size_t)options.frame_index, &image, &decopts);
                }
            }
            if (image_status == QW_STATUS_OK && apply_orientation &&
                frame_info.orientation >= 2u && frame_info.orientation_applied == 0u) {
                image_status = qwimage_pixels_apply_orientation(&image,
                                                                frame_info.orientation);
            }
            if (image_status == QW_STATUS_OK) {
                qwimage_pixels_resample_options_init(&ropts);
                ropts.max_pixels = pixel_cap;
                ropts.max_bytes = cap;
                ropts.cancel = cancel;
                ropts.cancel_context = cancel_context;
                image_status = qwimage_pixels_resample(&image, box_width, box_height,
                                                       QWIMAGE_PIXEL_RGBA32, &ropts,
                                                       &resampled);
            }
            if (image_status == QW_STATUS_OK) {
                *out_pixels = resampled;
                memset(out_stats, 0, sizeof(*out_stats));
                out_stats->struct_size = sizeof(*out_stats);
                out_stats->output_pixels = (uint64_t)box_width * (uint64_t)box_height;
                out_stats->output_bytes = (uint64_t)box_width * (uint64_t)box_height * 4u;
                out_stats->decoded_pixels = (uint64_t)image.width * (uint64_t)image.height;
                out_stats->decoded_bytes = (uint64_t)image.size;
                out_stats->decode_calls = 1u;
                out_stats->flags = (uint32_t)(QWIMAGE_PIXELS_STATS_INPUT_EXACT |
                                              QWIMAGE_PIXELS_STATS_SCRATCH_UNKNOWN);
                out_stats->peak_scratch_bytes = UINT64_MAX;
                out_stats->input_bytes_total = (uint64_t)size;
                out_stats->input_bytes_requested = reader.bytes_requested;
                out_stats->input_bytes_read = reader.bytes_read;
            }
            qwimage_pixels_release(&image);
        }
        qwimage_pixels_buffer_release(data);
        if (image_status != QW_STATUS_OK) {
            return qwi_image_failure(image_status, "decoding the view frame");
        }
        return QWI_OK;
    }
    image_status = qwimage_pixels_decode_thumbnail_stats(
        source->bytes, (size_t)source->total_size, &options, out_pixels, &info, out_stats);
    if (image_status != QW_STATUS_OK) {
        return qwi_image_failure(image_status, "decoding the view frame");
    }
    return QWI_OK;
}

QwStatus qwi__source_stream_region(QwiSource *source,
                                   const QwImagePixelsStreamRequest *request,
                                   QwImagePixels *out_image,
                                   QwImagePixelsStreamInfo *out_info,
                                   QwImagePixelsStats *out_stats)
{
    QwiSourceReadContext read_context;
    QwImagePixelsReader reader;
    QwStatus status;

    if (source == NULL || request == NULL || out_image == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (source->kind != QWI_SOURCE_KIND_READER || source->read_at == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    memset(&read_context, 0, sizeof(read_context));
    memset(&reader, 0, sizeof(reader));
    qwi__source_make_reader(source, &read_context, 1, &reader);
    status = qwimage_pixels_decode_stream_from(&reader, request, out_image,
                                               out_info, out_stats);
    return status;
}

#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
/* M7 persistent stream session wrapper.  The reader adapter lives in the
 * wrapper so the Image session can keep using it (read_at/context/size) until
 * release; the source handle is kept alive by the view's source reference. */
QwiStatus qwi__stream_session_create(QwiSource *source, QwiStreamSession **out_session)
{
    QwiStreamSession *wrapper;
    QwStatus image_status;

    *out_session = NULL;
    if (source == NULL || source->kind != QWI_SOURCE_KIND_READER) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "source.not_streamable",
                         "only positional (reader-backed) sources have a stream session");
    }
    wrapper = (QwiStreamSession *)calloc(1u, sizeof(*wrapper));
    if (wrapper == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a stream session wrapper");
    }
    wrapper->source = source;
    qwi__source_make_reader(source, &wrapper->read_context, 1, &wrapper->reader);
    image_status = qwimage_pixels_stream_session_create(&wrapper->reader, &wrapper->session);
    if (image_status != QW_STATUS_OK || wrapper->session == NULL) {
        free(wrapper);
        return qwi_image_failure(image_status != QW_STATUS_OK ? image_status
                                                             : QW_STATUS_ERR_OUT_OF_MEMORY,
                                 "creating the stream session");
    }
    wrapper->session_bytes = qwimage_pixels_stream_session_bytes(wrapper->session);
    *out_session = wrapper;
    return QWI_OK;
}

void qwi__stream_session_release(QwiStreamSession *session)
{
    if (session == NULL) {
        return;
    }
    if (session->session != NULL) {
        qwimage_pixels_stream_session_release(session->session);
        session->session = NULL;
    }
    free(session);
}

QwStatus qwi__stream_session_plan(QwiStreamSession *session,
                                  const QwImagePixelsStreamRequest *request,
                                  QwImagePixelsStreamPlan *out_plan)
{
    if (session == NULL || session->session == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_plan, 0, sizeof(*out_plan));
    out_plan->struct_size = sizeof(*out_plan);
    return qwimage_pixels_stream_plan_from(&session->reader, session->session, request,
                                           out_plan);
}

QwStatus qwi__stream_session_decode(QwiStreamSession *session,
                                    const QwImagePixelsStreamRequest *request,
                                    QwImagePixels *out_image, QwImagePixelsStreamInfo *out_info,
                                    QwImagePixelsStats *out_stats)
{
    if (session == NULL || session->session == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return qwimage_pixels_stream_session_decode(session->session, request, out_image, out_info,
                                                out_stats);
}
#endif
