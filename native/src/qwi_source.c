/* M6-1 read-only browse source: probe, source handles, frame facts and
 * thumbnails.  All format knowledge comes from the Image M6 browse API
 * (quirewise/image/pixels.h: qwimage_pixels_info[_from], frame_info[_from],
 * decode_thumbnail[_stats]); this file owns handles, lifetimes, counters,
 * classification mapping and the public qwi_* contract. */
#include "qwi_internal.h"

#include "quirewise/image/pixels.h"

#include <stdlib.h>
#include <string.h>


void qwi__source_unref(QwiSource *source)
{
    if (source == NULL) {
        return;
    }
    if (source->refs > 1u) {
        source->refs--;
        return;
    }
    if (source->acct_source_counted != 0u && source->context != NULL &&
        source->context->magic == QWI_CONTEXT_MAGIC) {
        qwi__acct_sub(source->context, QWI_ACCT_SOURCE, source->total_size);
        source->acct_source_counted = 0u;
    }
    if (source->content != NULL) {
        if (--source->content->refcount == 0u) {
            free(source->content);
        }
        source->content = NULL;
    }
    free(source);
}

void qwi__source_payload_free(void *payload)
{
    qwi__source_unref((QwiSource *)payload);
}

static uint32_t qwi_decoded_bpp(uint32_t out_format)
{
    switch (out_format) {
    case (uint32_t)QWIMAGE_PIXEL_GRAY8:
        return 1u;
    case (uint32_t)QWIMAGE_PIXEL_RGB24:
        return 3u;
    case (uint32_t)QWIMAGE_PIXEL_RGBA32:
        return 4u;
    default:
        return 4u; /* unknown default decode: assume RGBA32 */
    }
}

/* FNV-1a 64: a cheap, non-cryptographic content tag.  Equal bytes give equal
 * tags; it is an identity/cache aid, never a security digest. */
static uint64_t qwi_source_tag(const uint8_t *bytes, size_t size)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    size_t index;

    for (index = 0u; index < size; ++index) {
        hash ^= (uint64_t)bytes[index];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

/* ------------------------------------------------------------------------- */
/* Small field mapping helpers                                               */
/* ------------------------------------------------------------------------- */

static uint32_t qwi_clamp_u32(uint64_t value)
{
    return value > UINT32_MAX ? UINT32_MAX : (uint32_t)value;
}

static uint32_t qwi_map_default_role(uint32_t role)
{
    switch (role) {
    case QWIMAGE_DEFAULT_ONLY:
        return (uint32_t)QWI_DEFAULT_ONLY;
    case QWIMAGE_DEFAULT_ANIMATION_FRAME:
        return (uint32_t)QWI_DEFAULT_ANIMATION_FRAME0;
    case QWIMAGE_DEFAULT_COVER:
        return (uint32_t)QWI_DEFAULT_COVER_OUTSIDE_ANIMATION;
    case QWIMAGE_DEFAULT_COMPOSITE:
        return (uint32_t)QWI_DEFAULT_COMPOSITE;
    case QWIMAGE_DEFAULT_PAGE:
        return (uint32_t)QWI_DEFAULT_PAGE0;
    case QWIMAGE_DEFAULT_LAYER:
        return (uint32_t)QWI_DEFAULT_LAYER;
    default:
        return (uint32_t)QWI_DEFAULT_ONLY;
    }
}

static uint32_t qwi_map_frame_kind(uint32_t kind)
{
    switch (kind) {
    case QWIMAGE_FRAME_DEFAULT:
        return (uint32_t)QWI_FRAME_DEFAULT;
    case QWIMAGE_FRAME_COVER:
        return (uint32_t)QWI_FRAME_COVER;
    case QWIMAGE_FRAME_ANIMATION:
        return (uint32_t)QWI_FRAME_ANIMATION;
    case QWIMAGE_FRAME_PAGE:
        return (uint32_t)QWI_FRAME_PAGE;
    case QWIMAGE_FRAME_LAYER:
        return (uint32_t)QWI_FRAME_LAYER;
    case QWIMAGE_FRAME_COMPOSITE:
        return (uint32_t)QWI_FRAME_COMPOSITE;
    default:
        return (uint32_t)QWI_FRAME_DEFAULT;
    }
}

static QwiStatus qwi_image_failure(QwStatus status, const char *what)
{
    switch (status) {
    case QW_STATUS_ERR_OUT_OF_MEMORY:
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory while %s", what);
    case QW_STATUS_ERR_IO:
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_IO, "source.short_read",
                         "the input reader stopped before the declared size while %s", what);
    case QW_STATUS_ERR_RESOURCE_LIMIT:
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "the image decoder reported a resource limit while %s", what);
    case QW_STATUS_ERR_UNSUPPORTED:
    case QW_STATUS_ERR_EXTERNAL_DECODER_REQUIRED:
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "probe.known_unsupported",
                         "the image decoder does not support this input while %s", what);
    case QW_STATUS_ERR_FORMAT:
    case QW_STATUS_ERR_DECODE:
    case QW_STATUS_ERR_EMPTY:
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "probe.corrupt",
                         "the image data is malformed while %s", what);
    case QW_STATUS_ERR_CANCELLED:
        return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "job.cancelled",
                         "the decode was cancelled while %s", what);
    default:
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "unexpected Image status %d while %s", (int)status, what);
    }
}

static QwiStatus qwi_reject_detect(uint32_t detect)
{
    switch (detect) {
    case (uint32_t)QWI_DETECT_UNKNOWN:
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "probe.unknown_format",
                         "the input is not a recognised image format");
    case (uint32_t)QWI_DETECT_KNOWN_UNSUPPORTED:
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "probe.known_unsupported",
                         "the format is recognised but has no browse path in this build");
    case (uint32_t)QWI_DETECT_CORRUPT:
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "probe.corrupt",
                         "the recognised image header or container is invalid or truncated");
    default:
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "unexpected content classification %u", (unsigned)detect);
    }
}

/* Map parsed Image facts to the public QwiSourceInfo.  `public_info` must be
 * zeroed; struct_size/version are set here.  Never sets pixel pointers. */
static void qwi_source_fill_public(const QwImagePixelsInfo *image, QwiSourceInfo *public_info)
{
    uint32_t operations = 0u;
    uint32_t flags = 0u;
    uint32_t limitations = 0u;
    uint32_t detect = (uint32_t)image->detect;
    int supported = image->detect == QWIMAGE_DETECT_SUPPORTED;

    memset(public_info, 0, sizeof(*public_info));
    public_info->struct_size = (uint32_t)sizeof(QwiSourceInfo);
    public_info->version = (uint32_t)QWI_BROWSE_API_VERSION;
    public_info->detect = detect;
    public_info->colour_policy = (uint32_t)QWI_COLOUR_CODEC_RGBA8;

    if (!supported) {
        qwi__copy_cstr(public_info->format, sizeof(public_info->format), image->format);
        return;
    }

    qwi__copy_cstr(public_info->format, sizeof(public_info->format), image->format);
    public_info->sequence_kind = (uint32_t)image->sequence_kind;
    public_info->default_role = qwi_map_default_role((uint32_t)image->default_role);
    public_info->stored_width = image->width;
    public_info->stored_height = image->height;
    public_info->display_width = image->display_width;
    public_info->display_height = image->display_height;
    public_info->orientation = image->orientation;
    public_info->bit_depth = image->bit_depth;
    public_info->channels = image->channels;
    public_info->has_cover = image->has_cover != 0 ? 1u : 0u;
    public_info->has_embedded_thumbnail =
        (image->operations & QWIMAGE_PIXELS_OP_EMBEDDED_THUMB) != 0u ? 1u : 0u;

    /* The SDK addressable space adds the separate cover (if any) in front of
     * the Image frame indexes; animation_frame_count never includes it. */
    public_info->frame_count = qwi_clamp_u32(image->frame_count + (image->has_cover ? 1u : 0u));
    public_info->animation_frame_count = qwi_clamp_u32(image->animation_frame_count);
    public_info->page_count = qwi_clamp_u32(image->page_count);
    public_info->layer_count = qwi_clamp_u32(image->layer_count);

    if (image->alpha_preserved != 0u) {
        switch (image->alpha) {
        case QWIMAGE_ALPHA_NONE:
            public_info->alpha = (uint32_t)QWI_ALPHA_NONE;
            break;
        case QWIMAGE_ALPHA_STRAIGHT:
            public_info->alpha = (uint32_t)QWI_ALPHA_STRAIGHT;
            break;
        case QWIMAGE_ALPHA_ASSOCIATED:
            public_info->alpha = (uint32_t)QWI_ALPHA_ASSOCIATED;
            break;
        default:
            public_info->alpha = (uint32_t)QWI_ALPHA_UNKNOWN;
            break;
        }
    } else {
        public_info->alpha = (uint32_t)QWI_ALPHA_LOST;
    }

    if (image->sequence_kind == QWIMAGE_SEQUENCE_ANIMATION || image->animation_frame_count > 0u) {
        flags |= QWI_SOURCE_FLAG_ANIMATED;
    }
    if (image->page_count > 0u) {
        flags |= QWI_SOURCE_FLAG_MULTI_PAGE;
    }
    if (image->layer_count > 0u) {
        flags |= QWI_SOURCE_FLAG_LAYERED;
    }
    if (image->has_cover != 0u) {
        flags |= QWI_SOURCE_FLAG_HAS_COVER;
    }
    if ((image->operations & QWIMAGE_PIXELS_OP_EMBEDDED_THUMB) != 0u) {
        flags |= QWI_SOURCE_FLAG_HAS_EMBEDDED_THUMBNAIL;
    }
    if (image->orientation_applied != 0u) {
        flags |= QWI_SOURCE_FLAG_ORIENTATION_APPLIED;
    } else if (image->orientation >= 2u && image->orientation <= 8u) {
        flags |= QWI_SOURCE_FLAG_ORIENTATION_WILL_APPLY;
    }

    if ((image->operations & QWIMAGE_PIXELS_OP_DECODE) != 0u) {
        operations |= QWI_OP_DECODE_FULL;
    }
    if ((image->operations & QWIMAGE_PIXELS_OP_FRAME) != 0u) {
        operations |= QWI_OP_DECODE_FRAME;
    }
    if ((image->operations & QWIMAGE_PIXELS_OP_TIMING) != 0u) {
        operations |= QWI_OP_TIMING;
    }
    if ((image->operations & QWIMAGE_PIXELS_OP_REDUCED_SCALE) != 0u) {
        operations |= QWI_OP_REDUCED_SCALE;
    }
    if ((image->operations & QWIMAGE_PIXELS_OP_EMBEDDED_THUMB) != 0u) {
        operations |= QWI_OP_EMBEDDED_THUMB;
    }
    if ((image->operations & QWIMAGE_PIXELS_OP_ORIENTATION) != 0u) {
        operations |= QWI_OP_ORIENTATION;
    }
    /* QWI_OP_REGION_NATIVE is deliberately never set: no format has a native
     * region decoder in this ABI revision (Image's REGION_NATIVE bit too). */
    operations |= QWI_OP_THUMBNAIL; /* full decode + NEAREST is always available */

    limitations |= QWI_LIMIT_COLOUR_UNMANAGED;
    if (image->alpha_preserved == 0u) {
        limitations |= QWI_LIMIT_ALPHA_NOT_PRESERVED;
    }
    if (image->bit_depth > 8u && image->out_format != 0u) {
        limitations |= QWI_LIMIT_BIT_DEPTH_REDUCED;
    }

    public_info->flags = flags;
    public_info->operations = operations;
    public_info->limitations = limitations;
}

/* Validate the caller-filled header of an output structure.  On failure the
 * whole structure is zeroed (outputs are cleared on failure). */
static QwiStatus qwi_check_out_header(void *out, size_t size, const char *detail_name)
{
    uint32_t *fields = (uint32_t *)out;
    uint32_t got_size;

    (void)detail_name;
    got_size = fields[0];
    if (got_size != (uint32_t)size) {
        memset(out, 0, size);
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "structure struct_size is %u, library expects %u", (unsigned)got_size,
                         (unsigned)size);
    }
    if (fields[1] != (uint32_t)QWI_BROWSE_API_VERSION) {
        uint32_t got_version = fields[1];
        memset(out, 0, size);
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "structure version is %u, library expects %u", (unsigned)got_version,
                         (unsigned)QWI_BROWSE_API_VERSION);
    }
    return QWI_OK;
}

/* Check a run of reserved 32-bit words (word index and count from the
 * structure description in the header). */
static int qwi_reserved_words_zero(const uint32_t *words, size_t first_word, size_t count)
{
    size_t index;
    for (index = first_word; index < first_word + count; ++index) {
        if (words[index] != 0u) {
            return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Reader adapter                                                            */
/* ------------------------------------------------------------------------- */

typedef struct QwiSourceReadContext {
    QwiSource *source;
    int count; /* accumulate into the handle counters */
} QwiSourceReadContext;

static QwStatus qwi_source_read_cb(void *context, uint64_t offset, uint8_t *dst, size_t len,
                                   size_t *got)
{
    QwiSourceReadContext *reader = (QwiSourceReadContext *)context;
    QwiSource *source = reader->source;
    size_t supplied = 0u;

    *got = 0u;
    if (offset > source->total_size || (uint64_t)len > source->total_size - offset) {
        return QW_STATUS_ERR_INVALID_ARGUMENT; /* never read past the declared size */
    }
    if (len == 0u) {
        return QW_STATUS_OK;
    }
    if (source->kind == QWI_SOURCE_KIND_READER) {
        supplied = source->read_at(source->user, offset, dst, len);
    } else {
        memcpy(dst, source->bytes + (size_t)offset, len);
        supplied = len;
    }
    if (supplied > len) {
        supplied = len; /* defensive: a reader can never supply more than asked */
    }
    if (reader->count) {
        source->requested_bytes += (uint64_t)len;
        source->read_bytes += (uint64_t)supplied;
    }
    *got = supplied;
    if (supplied < len) {
        if (offset + (uint64_t)supplied == source->total_size) {
            return QW_STATUS_OK; /* short at the declared EOF: the parser sees truncation */
        }
        return QW_STATUS_ERR_IO; /* short before the declared end: I/O failure */
    }
    return QW_STATUS_OK;
}

static void qwi_source_make_reader(QwiSource *source, QwiSourceReadContext *context, int count,
                                   QwImagePixelsReader *reader)
{
    context->source = source;
    context->count = count;
    memset(reader, 0, sizeof(*reader));
    reader->struct_size = sizeof(*reader);
    reader->context = context;
    reader->size = source->total_size;
    reader->read_at = qwi_source_read_cb;
}

/* ------------------------------------------------------------------------- */
/* probe_bytes                                                               */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_probe_bytes(const uint8_t *bytes, size_t size, QwiSourceInfo *out_info)
{
    QwImagePixelsInfo image;
    QwStatus image_status;
    QwiStatus status;

    qwi__error_reset("qwi_probe_bytes");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_probe_bytes requires a non-NULL QwiSourceInfo");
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
    if (bytes == NULL && size != 0u) {
        memset(out_info, 0, sizeof(*out_info));
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_probe_bytes requires a byte buffer when size is not zero");
    }
    memset(&image, 0, sizeof(image));
    image.struct_size = sizeof(image);
    image_status = qwimage_pixels_info(bytes, size, &image);
    if (image_status != QW_STATUS_OK) {
        memset(out_info, 0, sizeof(*out_info));
        return qwi_image_failure(image_status, "probing the source");
    }
    qwi_source_fill_public(&image, out_info);
    out_info->total_bytes = (uint64_t)size;
    if (bytes != NULL || size == 0u) {
        out_info->content_tag = qwi_source_tag(bytes, size);
        out_info->flags |= QWI_SOURCE_FLAG_CONTENT_TAG_KNOWN;
    }
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Limits and options                                                        */
/* ------------------------------------------------------------------------- */

static QwiStatus qwi_check_context_limits(const QwiContext *context,
                                          const QwImagePixelsInfo *image)
{
    uint64_t pixels;

    if (image->width > context->max_dimension || image->height > context->max_dimension) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "source dimensions %ux%u exceed the context max_dimension %u",
                         (unsigned)image->width, (unsigned)image->height,
                         (unsigned)context->max_dimension);
    }
    pixels = (uint64_t)image->width * (uint64_t)image->height;
    if (pixels > context->max_pixels) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                         "source pixel count %llu exceeds the context max_pixels %llu",
                         (unsigned long long)pixels,
                         (unsigned long long)context->max_pixels);
    }
    return QWI_OK;
}

static QwiStatus qwi_parse_source_options(const QwiSourceOptions *options, int reader_backed,
                                          int *borrow)
{
    *borrow = 0;
    if (options == NULL) {
        return QWI_OK;
    }
    if (options->struct_size != (uint32_t)sizeof(QwiSourceOptions)) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "QwiSourceOptions struct_size is %u, library expects %u",
                         (unsigned)options->struct_size, (unsigned)sizeof(QwiSourceOptions));
    }
    if (options->version != (uint32_t)QWI_BROWSE_API_VERSION) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "QwiSourceOptions version is %u, library expects %u",
                         (unsigned)options->version, (unsigned)QWI_BROWSE_API_VERSION);
    }
    if (options->reserved[0] != 0u || options->reserved[1] != 0u || options->reserved[2] != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                         "QwiSourceOptions.reserved must be 0");
    }
    if ((options->flags & ~(uint32_t)QWI_SOURCE_OPEN_BORROW) != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown QwiSourceOptions flags %u", (unsigned)options->flags);
    }
    if (reader_backed && (options->flags & QWI_SOURCE_OPEN_BORROW) != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "QWI_SOURCE_OPEN_BORROW applies to byte sources only");
    }
    *borrow = (options->flags & QWI_SOURCE_OPEN_BORROW) != 0u;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* open_bytes / open_readat                                                  */
/* ------------------------------------------------------------------------- */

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
    source->total_size = (uint64_t)size;
    tag = qwi_source_tag(bytes, size);
    if (borrow) {
        source->bytes = bytes;
    } else {
        QwiSourceContent *content =
            (QwiSourceContent *)malloc(sizeof(*content) + size);
        if (content == NULL) {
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
        qwi__acct_add(context, QWI_ACCT_SOURCE, (uint64_t)size);
        /* The initial copy is this handle's input read. */
        source->requested_bytes = (uint64_t)size;
        source->read_bytes = (uint64_t)size;
    }
    qwi_source_fill_public(&image, &source->info);
    source->decoded_bpp = qwi_decoded_bpp(image.out_format);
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
    if (total_size > context->max_encoded_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "input.too_large",
                         "positional input of %llu bytes exceeds max_encoded_bytes %llu",
                         (unsigned long long)total_size,
                         (unsigned long long)context->max_encoded_bytes);
    }
    source = (QwiSource *)calloc(1u, sizeof(*source));
    if (source == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a source");
    }
    source->context = context;
    source->refs = 1u;
    source->kind = QWI_SOURCE_KIND_READER;
    source->read_at = read_at;
    source->user = user;
    source->total_size = total_size;
    qwi_source_make_reader(source, &read_context, 1, &reader);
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
    status = qwi_check_context_limits(context, &image);
    if (status != QWI_OK) {
        qwi__source_payload_free(source);
        return status;
    }
    qwi_source_fill_public(&image, &source->info);
    source->decoded_bpp = qwi_decoded_bpp(image.out_format);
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
        qwi_source_make_reader(resolved, &read_context, 1, &reader);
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
    copy = (QwiSource *)calloc(1u, sizeof(*copy));
    if (copy == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a shared source");
    }
    copy->context = target;
    copy->refs = 1u;
    copy->kind = QWI_SOURCE_KIND_OWNED;
    copy->content = resolved->content;
    copy->content->refcount++;
    copy->bytes = copy->content->bytes;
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

        qwi_source_make_reader(source, &read_context, 1, &reader);
        image_status = qwimage_pixels_reader_read_all(&reader, &data, &size);
        if (image_status != QW_STATUS_OK) {
            return qwi_image_failure(image_status, "reading the positional source");
        }
        image_status = qwimage_pixels_decode_thumbnail_stats(data, size, options, out_image,
                                                             out_info, out_stats);
        qwimage_pixels_buffer_release(data);
        if (image_status != QW_STATUS_OK) {
            return qwi_image_failure(image_status, "decoding a thumbnail");
        }
        return QWI_OK;
    }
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
    options.max_pixels = (size_t)source->context->max_pixels;
    options.max_bytes = 0u;
    options.max_decoded_bytes = (size_t)(source->context->max_pixels * 4u);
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
        qwi_source_make_reader(source, &read_context, 1, &reader);
        image_status = qwimage_pixels_reader_read_all(&reader, &data, &size);
        if (image_status != QW_STATUS_OK) {
            return qwi_image_failure(image_status, "reading the positional source for a view");
        }
        image_status = qwimage_pixels_decode_thumbnail_stats(
            data, size, &options, out_pixels, &unused, out_stats);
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
