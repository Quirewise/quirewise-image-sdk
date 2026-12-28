/* M6-1 read-only browse source: probe, source handles, frame facts and
 * thumbnails.  All format knowledge comes from the Image M6 browse API
 * (quirewise/image/pixels.h: qwimage_pixels_info[_from], frame_info[_from],
 * decode_thumbnail[_stats]); this file owns handles, lifetimes, counters,
 * classification mapping and the public qwi_* contract. */
#if !defined(_WIN32)
/* M7: pread/pwrite-style positional file reads with 64-bit offsets. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif
#include "qwi_internal.h"

#include "quirewise/image/pixels.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

/* M7: monotonic per-process identity for opened sources.  For positional
 * (reader-backed) sources this is the stable source identity in cache keys:
 * reopening the same path yields a new identity, so a replaced file can never
 * be served pixels from an older open. */
static uint64_t qwi_source_id_counter = 0u;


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
        qwi__memory_free(source->context, QWI_ACCT_SOURCE, source->total_size);
        source->acct_source_counted = 0u;
    }
    if (source->content != NULL) {
        if (--source->content->refcount == 0u) {
            free(source->content);
        }
        source->content = NULL;
    }
    if (source->reader_user_free != NULL) {
        source->reader_user_free(source->user);
        source->reader_user_free = NULL;
        source->user = NULL;
        source->read_at = NULL;
        source->kind = QWI_SOURCE_KIND_OWNED;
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

QwiStatus qwi_image_failure(QwStatus status, const char *what)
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
    /* POSIX prefetch: the file layer counts real preads while the prefetch
     * thread is active (see qwi_file_count_io); ring hits are not extra I/O.
     * On Windows reader_io_self_counted is always 0. */
    if (reader->count && source->reader_io_self_counted == 0u) {
        source->requested_bytes += (uint64_t)len;
        source->read_bytes += (uint64_t)supplied;
        source->reader_calls += 1u;
        if ((uint64_t)len > source->reader_max_request) {
            source->reader_max_request = (uint64_t)len;
        }
        if (offset < source->reader_min_offset) {
            source->reader_min_offset = offset;
        }
        if (offset + (uint64_t)len > source->reader_max_end) {
            source->reader_max_end = offset + (uint64_t)len;
        }
        if (supplied < len) {
            source->reader_short_reads += 1u;
        }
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

void qwi__source_make_reader(QwiSource *source, QwiSourceReadContext *context, int count,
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

/* M7: PNG Adam7 interlace flag from the IHDR (byte 28).  The streaming PNG
 * path is sequential non-interlaced only; an interlaced source must be
 * reported as a fallback (path 1, fallback 2) instead of claiming a native
 * stream that would then fail.  The probe is a counted positional read. */
static int qwi_png_header_interlaced(const uint8_t *hdr, size_t len)
{
    static const uint8_t signature[8] = {0x89u, 0x50u, 0x4eu, 0x47u, 0x0du, 0x0au, 0x1au, 0x0au};

    if (len < 29u || memcmp(hdr, signature, 8u) != 0 || memcmp(hdr + 12u, "IHDR", 4u) != 0) {
        return 0;
    }
    return hdr[28] != 0u ? 1 : 0;
}

static void qwi_source_detect_interlace(QwiSource *source)
{
    uint8_t header[29];

    if (strcmp(source->info.format, "png") != 0 && strcmp(source->info.format, "apng") != 0) {
        return;
    }
    if (source->total_size < (uint64_t)sizeof(header)) {
        return;
    }
    if (source->kind == QWI_SOURCE_KIND_READER && source->read_at != NULL) {
        QwiSourceReadContext read_context;
        QwImagePixelsReader reader;
        size_t got = 0u;

        qwi__source_make_reader(source, &read_context, 1, &reader);
        if (qwi_source_read_cb(&read_context, 0u, header, sizeof(header), &got) == QW_STATUS_OK &&
            got == sizeof(header)) {
            source->png_interlaced = (uint32_t)qwi_png_header_interlaced(header, got);
        }
    } else if (source->bytes != NULL) {
        source->png_interlaced = (uint32_t)qwi_png_header_interlaced(source->bytes,
                                                                     (size_t)source->total_size);
    }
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

#if defined(_WIN32)
typedef struct QwiFileReader {
    HANDLE handle;
    uint64_t size;
} QwiFileReader;

static void qwi_file_reader_close(void *user)
{
    QwiFileReader *reader = (QwiFileReader *)user;
    if (reader == NULL) {
        return;
    }
    if (reader->handle != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(reader->handle);
    }
    free(reader);
}

/* Thread-safe positional read using an explicit OVERLAPPED offset; no shared
 * file pointer is touched, so concurrent executor workers may read at once. */
static size_t qwi_file_read_at(void *user, uint64_t offset, uint8_t *dst, size_t len)
{
    QwiFileReader *reader = (QwiFileReader *)user;
    size_t total = 0u;

    if (reader == NULL || offset > reader->size || (uint64_t)len > reader->size - offset) {
        return 0u;
    }
    while (total < len) {
        OVERLAPPED overlapped;
        DWORD chunk;
        DWORD got = 0u;
        uint64_t at = offset + (uint64_t)total;

        chunk = (len - total) > 0x40000000u ? 0x40000000u : (DWORD)(len - total);
        memset(&overlapped, 0, sizeof(overlapped));
        overlapped.Offset = (DWORD)(at & 0xffffffffu);
        overlapped.OffsetHigh = (DWORD)(at >> 32);
        if (!ReadFile(reader->handle, dst + total, chunk, &got, &overlapped) || got == 0u) {
            break;
        }
        total += (size_t)got;
        if (got < chunk) {
            break;
        }
    }
    return total;
}

static int qwi_file_open_state(const char *utf8_path, QwiFileReader **out_reader)
{
    QwiFileReader *reader;
    wchar_t *wide = NULL;
    int wide_chars;
    LARGE_INTEGER file_size;

    *out_reader = NULL;
    wide_chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_path, -1, NULL, 0);
    if (wide_chars <= 0) {
        return 0;
    }
    wide = (wchar_t *)malloc((size_t)wide_chars * sizeof(wchar_t));
    if (wide == NULL) {
        return 0;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_path, -1, wide, wide_chars) <= 0) {
        free(wide);
        return 0;
    }
    reader = (QwiFileReader *)calloc(1u, sizeof(*reader));
    if (reader == NULL) {
        free(wide);
        return 0;
    }
    reader->handle = CreateFileW(wide, GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wide);
    if (reader->handle == INVALID_HANDLE_VALUE) {
        free(reader);
        return 0;
    }
    if (!GetFileSizeEx(reader->handle, &file_size) || file_size.QuadPart < 0) {
        (void)CloseHandle(reader->handle);
        free(reader);
        return 0;
    }
    reader->size = (uint64_t)file_size.QuadPart;
    *out_reader = reader;
    return 1;
}
#else
/* M7 Linux/POSIX positional file reader.
 *
 * qwi_source_open_path owns the fd and is called from executor worker threads
 * while an Image stream decode runs.  On slow shared filesystems (such as 9p)
 * a single pread stream is latency-bound, so while a stream decode is running
 * a background thread prefetches sequentially into a fixed ring; the read
 * callback serves ring hits with memcpy and only misses (a jump outside the
 * current window, the first read, or the tail at EOF) fall back to a
 * synchronous pread, which resets the prefetch window after the request.
 * The ring is 8 MiB with 1 MiB producer chunks; it exists only between
 * qwi__source_prefetch_start() and qwi__source_prefetch_stop() (called around
 * the two stream decode call sites in qwi_view.c), so no background read is
 * alive when a render returns, a cache hit happens, or a cancel is confirmed.
 * Caller-supplied qwi_source_open_readat readers and Windows are unchanged.
 *
 * Reader accounting while the prefetch thread is active: the counters report
 * real file I/O (each background or synchronous pread is one call with the
 * requested/supplied bytes, range and short-read counts); ring hits are not
 * additional I/O and are not counted again, so bytes_read == bytes_requested
 * for successful reads.  Outside the prefetch window (open/probe/plan/fallback
 * or host readers) the counters keep their callback-call meaning. */
#define QWI_JPEG_WINDOW (128u * 1024u)
#define QWI_FILE_PREFETCH_CAP (8u * 1024u * 1024u)
#define QWI_FILE_PREFETCH_CHUNK (1u * 1024u * 1024u)
#define QWI_FILE_PREFETCH_TOTAL (QWI_FILE_PREFETCH_CAP + QWI_FILE_PREFETCH_CHUNK)

typedef struct QwiFileReader {
    int fd;
    uint64_t size;
    QwiSource *source; /* set by qwi_source_open_path; NULL for a bare reader */
    pthread_mutex_t control;
    pthread_mutex_t data_lock;
    pthread_mutex_t count_lock;
    pthread_cond_t data_cond;
    int control_ready;
    int data_ready;
    int count_ready;
    int prefetch_active;
    int thread_started;
    pthread_t thread;
    uint8_t *ring;
    uint8_t *chunk;
    size_t cap;
    uint64_t ring_start;  /* logical file offset of the first ring byte */
    size_t ring_head;     /* index of the first valid byte in ring */
    size_t ring_len;      /* valid bytes in ring */
    uint64_t prefetch_next;
    uint64_t gen;         /* bumped when the window is reset */
    int primed;
    int eof;
    int stop;
} QwiFileReader;

static void qwi_file_count_io(QwiFileReader *reader, uint64_t offset, size_t len,
                              size_t got)
{
    QwiSource *source = reader != NULL ? reader->source : NULL;
    if (source == NULL || !reader->count_ready) {
        return;
    }
    /* The producer thread and synchronous pread fallbacks on the decode
     * thread may count concurrently; all reader_stat fields stay consistent. */
    pthread_mutex_lock(&reader->count_lock);
    source->requested_bytes += (uint64_t)len;
    source->read_bytes += (uint64_t)got;
    source->reader_calls += 1u;
    if ((uint64_t)len > source->reader_max_request) {
        source->reader_max_request = (uint64_t)len;
    }
    if (offset < source->reader_min_offset) {
        source->reader_min_offset = offset;
    }
    if (offset + (uint64_t)len > source->reader_max_end) {
        source->reader_max_end = offset + (uint64_t)len;
    }
    if (got < len) {
        source->reader_short_reads += 1u;
    }
    pthread_mutex_unlock(&reader->count_lock);
}

static size_t qwi_file_pread_raw(QwiFileReader *reader, uint64_t offset, uint8_t *dst,
                                 size_t len)
{
    size_t total = 0u;
    while (total < len) {
        size_t chunk = len - total;
        ssize_t got;
        if (chunk > 0x40000000u) {
            chunk = 0x40000000u;
        }
        got = pread(reader->fd, dst + total, chunk, (off_t)(offset + (uint64_t)total));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (got == 0) {
            break;
        }
        total += (size_t)got;
        if ((size_t)got < chunk) {
            break;
        }
    }
    return total;
}

static size_t qwi_file_pread_sync(QwiFileReader *reader, uint64_t offset, uint8_t *dst,
                                  size_t len, int count)
{
    size_t total = qwi_file_pread_raw(reader, offset, dst, len);
    if (count != 0) {
        qwi_file_count_io(reader, offset, len, total);
    }
    return total;
}

/* True while the prefetch layer owns the reader counters for this source. */
static int qwi_file_self_counted(const QwiFileReader *reader)
{
    return reader != NULL && reader->source != NULL &&
           reader->source->reader_io_self_counted != 0u;
}

static void qwi_file_reader_close(void *user)
{
    QwiFileReader *reader = (QwiFileReader *)user;
    if (reader == NULL) {
        return;
    }
    if (reader->prefetch_active && reader->source != NULL) {
        qwi__source_prefetch_stop(reader->source);
    }
    if (reader->control_ready) {
        pthread_mutex_destroy(&reader->control);
    }
    if (reader->data_ready) {
        pthread_cond_destroy(&reader->data_cond);
        pthread_mutex_destroy(&reader->data_lock);
    }
    if (reader->count_ready) {
        pthread_mutex_destroy(&reader->count_lock);
    }
    if (reader->fd >= 0) {
        (void)close(reader->fd);
    }
    free(reader);
}

static void *qwi_file_prefetch_thread(void *argument)
{
    QwiFileReader *reader = (QwiFileReader *)argument;
    uint8_t *chunk = reader->chunk;

    for (;;) {
        uint64_t next;
        uint64_t gen;
        size_t want;
        size_t got;

        pthread_mutex_lock(&reader->data_lock);
        for (;;) {
            if (reader->stop) {
                pthread_mutex_unlock(&reader->data_lock);
                return NULL;
            }
            if (!reader->primed || reader->eof ||
                reader->ring_len >= reader->cap) {
                pthread_cond_wait(&reader->data_cond, &reader->data_lock);
                continue;
            }
            break;
        }
        next = reader->prefetch_next;
        gen = reader->gen;
        want = reader->cap - reader->ring_len;
        if (want > QWI_FILE_PREFETCH_CHUNK) {
            want = QWI_FILE_PREFETCH_CHUNK;
        }
        if (next >= reader->size) {
            reader->eof = 1;
            pthread_cond_broadcast(&reader->data_cond);
            pthread_mutex_unlock(&reader->data_lock);
            continue;
        }
        if ((uint64_t)want > reader->size - next) {
            want = (size_t)(reader->size - next);
        }
        pthread_mutex_unlock(&reader->data_lock);

        got = qwi_file_pread_raw(reader, next, chunk, want);
        qwi_file_count_io(reader, next, want, got);

        pthread_mutex_lock(&reader->data_lock);
        if (reader->stop) {
            pthread_mutex_unlock(&reader->data_lock);
            return NULL;
        }
        if (gen != reader->gen || next != reader->prefetch_next) {
            /* The consumer jumped; this chunk is stale. */
            pthread_mutex_unlock(&reader->data_lock);
            continue;
        }
        {
            size_t idx = (reader->ring_head + reader->ring_len) % reader->cap;
            size_t first = reader->cap - idx;
            if (first > got) {
                first = got;
            }
            memcpy(reader->ring + idx, chunk, first);
            if (first < got) {
                memcpy(reader->ring, chunk + first, got - first);
            }
            reader->ring_len += got;
            reader->prefetch_next += (uint64_t)got;
            if (got < want) {
                reader->eof = 1;
            }
        }
        pthread_cond_broadcast(&reader->data_cond);
        pthread_mutex_unlock(&reader->data_lock);
    }
}

/* Thread-safe positional read (pread); the file offset of the descriptor is
 * never used.  While the prefetch thread is active this serves the ring,
 * waits for the producer, or does a synchronous pread and resets the window. */
static size_t qwi_file_read_at(void *user, uint64_t offset, uint8_t *dst, size_t len)
{
    QwiFileReader *reader = (QwiFileReader *)user;

    if (reader == NULL || offset > reader->size || (uint64_t)len > reader->size - offset) {
        return 0u;
    }
    /* Coalesce small positional JPEG reads only during a native decode.
     * The lock protects the entire fill/copy against another view or close. */
    if (reader->source != NULL && strcmp(reader->source->info.format, "jpg") == 0) {
        size_t copied = 0u;
        pthread_mutex_lock(&reader->data_lock);
        if (reader->prefetch_active && reader->cap == QWI_JPEG_WINDOW) {
            while (copied < len) {
                uint64_t pos = offset + copied;
                size_t skip, take;
                if (pos < reader->ring_start || pos - reader->ring_start >= reader->ring_len) {
                    uint64_t remaining = reader->size - pos;
                    size_t want = remaining < reader->cap ? (size_t)remaining : reader->cap;
                    reader->ring_start = pos;
                    reader->ring_len = qwi_file_pread_sync(reader, pos, reader->ring, want, 1);
                    if (reader->ring_len == 0u) break;
                }
                skip = (size_t)(pos - reader->ring_start);
                take = reader->ring_len - skip;
                if (take > len - copied) take = len - copied;
                memcpy(dst + copied, reader->ring + skip, take);
                copied += take;
            }
            pthread_mutex_unlock(&reader->data_lock);
            return copied;
        }
        pthread_mutex_unlock(&reader->data_lock);
    }
    if (!reader->prefetch_active) {
        /* Outside a decode the normal read callback counts the request. */
        return qwi_file_pread_sync(reader, offset, dst, len, 0);
    }
    for (;;) {
        uint64_t ring_start;
        uint64_t ring_end;

        pthread_mutex_lock(&reader->data_lock);
        if (reader->stop || !reader->prefetch_active) {
            pthread_mutex_unlock(&reader->data_lock);
            return qwi_file_pread_sync(reader, offset, dst, len,
                                       qwi_file_self_counted(reader) ? 1 : 0);
        }
        if (!reader->primed) {
            /* First read: prime the window right after this request. */
            reader->primed = 1;
            reader->ring_start = offset + len;
            reader->ring_head = 0u;
            reader->ring_len = 0u;
            reader->prefetch_next = offset + len;
            reader->eof = (offset + len >= reader->size) ? 1 : 0;
            reader->gen++;
            pthread_cond_broadcast(&reader->data_cond);
            pthread_mutex_unlock(&reader->data_lock);
            return qwi_file_pread_sync(reader, offset, dst, len,
                                       qwi_file_self_counted(reader) ? 1 : 0);
        }
        ring_start = reader->ring_start;
        ring_end = ring_start + (uint64_t)reader->ring_len;
        if (offset < ring_start || offset > ring_end) {
            /* Jump outside the ring: serve synchronously and restart the
             * prefetch window after this request. */
            reader->ring_start = offset + len;
            reader->ring_head = 0u;
            reader->ring_len = 0u;
            reader->prefetch_next = offset + len;
            reader->eof = (offset + len >= reader->size) ? 1 : 0;
            reader->gen++;
            pthread_cond_broadcast(&reader->data_cond);
            pthread_mutex_unlock(&reader->data_lock);
            return qwi_file_pread_sync(reader, offset, dst, len,
                                       qwi_file_self_counted(reader) ? 1 : 0);
        }
        if (offset + len <= ring_end) {
            size_t off_in_ring = (size_t)(offset - ring_start);
            size_t idx = (reader->ring_head + off_in_ring) % reader->cap;
            size_t first = reader->cap - idx;
            size_t drop = (size_t)(offset + len - ring_start);

            if (first > len) {
                first = len;
            }
            memcpy(dst, reader->ring + idx, first);
            if (first < len) {
                memcpy(dst + first, reader->ring, len - first);
            }
            reader->ring_head = (reader->ring_head + drop) % reader->cap;
            reader->ring_len -= drop;
            reader->ring_start = offset + len;
            pthread_cond_broadcast(&reader->data_cond);
            pthread_mutex_unlock(&reader->data_lock);
            return len;
        }
        if (reader->eof) {
            /* Producer reached EOF (or a short read): serve the remainder
             * synchronously instead of waiting forever for bytes that will
             * never arrive. */
            pthread_mutex_unlock(&reader->data_lock);
            return qwi_file_pread_sync(reader, offset, dst, len,
                                       qwi_file_self_counted(reader) ? 1 : 0);
        }
        /* Data not produced yet: wait for the producer. */
        pthread_cond_wait(&reader->data_cond, &reader->data_lock);
        pthread_mutex_unlock(&reader->data_lock);
    }
}

static int qwi_file_open_state(const char *utf8_path, QwiFileReader **out_reader)
{
    QwiFileReader *reader;
    struct stat st;
    int flags = O_RDONLY;

#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    *out_reader = NULL;
    reader = (QwiFileReader *)calloc(1u, sizeof(*reader));
    if (reader == NULL) {
        return 0;
    }
    if (pthread_mutex_init(&reader->control, NULL) != 0) {
        free(reader);
        return 0;
    }
    reader->control_ready = 1;
    if (pthread_mutex_init(&reader->data_lock, NULL) != 0) {
        pthread_mutex_destroy(&reader->control);
        free(reader);
        return 0;
    }
    if (pthread_cond_init(&reader->data_cond, NULL) != 0) {
        pthread_mutex_destroy(&reader->data_lock);
        pthread_mutex_destroy(&reader->control);
        free(reader);
        return 0;
    }
    reader->data_ready = 1;
    if (pthread_mutex_init(&reader->count_lock, NULL) != 0) {
        pthread_cond_destroy(&reader->data_cond);
        pthread_mutex_destroy(&reader->data_lock);
        pthread_mutex_destroy(&reader->control);
        free(reader);
        return 0;
    }
    reader->count_ready = 1;
    reader->fd = open(utf8_path, flags);
    if (reader->fd < 0) {
        qwi_file_reader_close(reader);
        return 0;
    }
    if (fstat(reader->fd, &st) != 0 || st.st_size < 0) {
        qwi_file_reader_close(reader);
        return 0;
    }
    reader->size = (uint64_t)st.st_size;
    *out_reader = reader;
    return 1;
}

/* Start the background prefetch thread for an SDK-owned file source.  Called
 * only around a stream decode; returns 1 when this call actually started the
 * thread (the caller must then call qwi__source_prefetch_stop).  Any failure
 * (not an open_path source, already active, budget for the 9 MiB ring not
 * available, allocation/thread failure) simply leaves synchronous pread in
 * place: the decode still works, only without read-ahead. */
int qwi__source_prefetch_start(QwiSource *source)
{
    QwiFileReader *reader;
    uint8_t *ring;
    uint8_t *chunk;

    if (source == NULL || source->kind != QWI_SOURCE_KIND_READER ||
        source->user == NULL || source->reader_user_free != qwi_file_reader_close) {
        return 0;
    }
    reader = (QwiFileReader *)source->user;
    if (reader->source != source || !reader->control_ready || !reader->data_ready) {
        return 0;
    }
    pthread_mutex_lock(&reader->control);
    if (reader->prefetch_active) {
        pthread_mutex_unlock(&reader->control);
        return 0;
    }
    if (strcmp(source->info.format, "jpg") == 0) {
        if (qwi__memory_admit_total(source->context, QWI_JPEG_WINDOW, 1) != QWI_OK) {
            pthread_mutex_unlock(&reader->control);
            return 0;
        }
        ring = (uint8_t *)malloc(QWI_JPEG_WINDOW);
        if (ring == NULL) {
            qwi__memory_unreserve(source->context, QWI_JPEG_WINDOW);
            pthread_mutex_unlock(&reader->control);
            return 0;
        }
        pthread_mutex_lock(&reader->data_lock);
        reader->ring = ring;
        reader->ring_len = 0u;
        reader->cap = QWI_JPEG_WINDOW;
        reader->prefetch_active = 1;
        source->reader_io_self_counted = 1u;
        pthread_mutex_unlock(&reader->data_lock);
        qwi__memory_commit(source->context, QWI_ACCT_WORKING, QWI_JPEG_WINDOW);
        pthread_mutex_unlock(&reader->control);
        return 1;
    }
    if (qwi__memory_admit_total(source->context, QWI_FILE_PREFETCH_TOTAL, 1) != QWI_OK) {
        pthread_mutex_unlock(&reader->control);
        return 0;
    }
    ring = (uint8_t *)malloc(QWI_FILE_PREFETCH_CAP);
    chunk = (uint8_t *)malloc(QWI_FILE_PREFETCH_CHUNK);
    if (ring == NULL || chunk == NULL) {
        free(ring);
        free(chunk);
        qwi__memory_unreserve(source->context, QWI_FILE_PREFETCH_TOTAL);
        pthread_mutex_unlock(&reader->control);
        return 0;
    }
    pthread_mutex_lock(&reader->data_lock);
    reader->ring = ring;
    reader->chunk = chunk;
    reader->cap = QWI_FILE_PREFETCH_CAP;
    reader->ring_start = 0u;
    reader->ring_head = 0u;
    reader->ring_len = 0u;
    reader->prefetch_next = 0u;
    reader->gen = 1u;
    reader->primed = 0;
    reader->eof = 0;
    reader->stop = 0;
    reader->prefetch_active = 1;
    pthread_mutex_unlock(&reader->data_lock);
    source->reader_io_self_counted = 1u;
    qwi__memory_commit(source->context, QWI_ACCT_WORKING, QWI_FILE_PREFETCH_TOTAL);
    if (pthread_create(&reader->thread, NULL, qwi_file_prefetch_thread, reader) != 0) {
        pthread_mutex_lock(&reader->data_lock);
        reader->prefetch_active = 0;
        reader->stop = 1;
        reader->ring = NULL;
        reader->chunk = NULL;
        pthread_mutex_unlock(&reader->data_lock);
        source->reader_io_self_counted = 0u;
        qwi__memory_free(source->context, QWI_ACCT_WORKING, QWI_FILE_PREFETCH_TOTAL);
        free(ring);
        free(chunk);
        pthread_mutex_unlock(&reader->control);
        return 0;
    }
    reader->thread_started = 1;
    pthread_mutex_unlock(&reader->control);
    return 1;
}

void qwi__source_prefetch_stop(QwiSource *source)
{
    QwiFileReader *reader;
    uint8_t *ring;
    uint8_t *chunk;

    if (source == NULL || source->kind != QWI_SOURCE_KIND_READER ||
        source->user == NULL || source->reader_user_free != qwi_file_reader_close) {
        return;
    }
    reader = (QwiFileReader *)source->user;
    if (!reader->control_ready || !reader->data_ready) {
        return;
    }
    pthread_mutex_lock(&reader->control);
    if (!reader->prefetch_active) {
        pthread_mutex_unlock(&reader->control);
        return;
    }
    pthread_mutex_lock(&reader->data_lock);
    reader->stop = 1;
    pthread_cond_broadcast(&reader->data_cond);
    pthread_mutex_unlock(&reader->data_lock);
    if (reader->thread_started) {
        (void)pthread_join(reader->thread, NULL);
        reader->thread_started = 0;
    }
    ring = reader->ring;
    chunk = reader->chunk;
    pthread_mutex_lock(&reader->data_lock);
    reader->prefetch_active = 0;
    reader->ring = NULL;
    reader->chunk = NULL;
    reader->ring_len = 0u;
    pthread_mutex_unlock(&reader->data_lock);
    source->reader_io_self_counted = 0u;
    qwi__memory_free(source->context, QWI_ACCT_WORKING,
                     reader->cap == QWI_JPEG_WINDOW ? QWI_JPEG_WINDOW : QWI_FILE_PREFETCH_TOTAL);
    free(ring);
    free(chunk);
    pthread_mutex_unlock(&reader->control);
}
#endif

#include "qwi_source_api.inc"
