/*
 * Quirewise Image SDK - projects, PNG input, snapshots and editing.
 *
 * Project/edit state is owned by Quirewise::Image (quirewise/image/edit.h):
 * immutable states, shared resources, placements, snapshots, undo and atomic
 * commit all live there.  This file keeps the SDK ABI, handle registry,
 * limits, diagnostics and decoded-input orchestration, and delegates every
 * edit to the Image edit API.  Snapshot handles hold an Image snapshot, so
 * older snapshots and undo states never alias mutable data.
 *
 * PNG handling goes through Quirewise::Image's public pixels API only
 * (quirewise/image/pixels.h).  This file never includes a private Image
 * header and never links any PDF code.
 */
#include "qwi_internal.h"

#include "quirewise/image/pixels.h"
#include "quirewise/image/transform.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static size_t qwi_png_be32(const uint8_t *bytes)
{
    return ((size_t)bytes[0] << 24) | ((size_t)bytes[1] << 16) | ((size_t)bytes[2] << 8) |
           (size_t)bytes[3];
}

/* ------------------------------------------------------------------------- */
/* Payload destructors, geometry and project construction                     */
/* ------------------------------------------------------------------------- */

void qwi__project_payload_free(QwiProjectObj *project)
{
    if (project == NULL) {
        return;
    }
    if (project->edit != NULL) {
        qwimage_edit_release(project->edit);
        project->edit = NULL;
    }
    free(project);
}

void qwi__snapshot_payload_free(QwiSnapshotObj *snapshot)
{
    if (snapshot == NULL) {
        return;
    }
    if (snapshot->snapshot != NULL) {
        qwimage_edit_snapshot_release(snapshot->snapshot);
        snapshot->snapshot = NULL;
    }
    free(snapshot);
}

QwiStatus qwi__check_geometry(QwiContext *context, uint32_t width, uint32_t height)
{
    if (width == 0u || height == 0u) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "geometry.dimension",
                         "width and height must be positive (got %ux%u)", (unsigned)width,
                         (unsigned)height);
    }
    if (width > context->max_dimension || height > context->max_dimension) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "%ux%u exceeds the configured max_dimension of %u", (unsigned)width,
                         (unsigned)height, (unsigned)context->max_dimension);
    }
    if ((uint64_t)width * (uint64_t)height > context->max_pixels) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                         "%u x %u = %llu pixels exceeds the configured max_pixels of %llu",
                         (unsigned)width, (unsigned)height,
                         (unsigned long long)((uint64_t)width * (uint64_t)height),
                         (unsigned long long)context->max_pixels);
    }
    return QWI_OK;
}

static void qwi__edit_options(const QwiContext *context, QwImageEditOptions *options)
{
    qwimage_edit_options_init(options);
    options->max_dimension = context->max_dimension;
    options->max_instances = context->max_instances;
    options->max_pixels = context->max_pixels;
    options->max_undo_depth = context->max_undo_depth;
}

static QwiStatus qwi__edit_failure(QwStatus status, const char *what)
{
    switch (status) {
    case QW_STATUS_ERR_OUT_OF_MEMORY:
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory %s", what);
    case QW_STATUS_ERR_RESOURCE_LIMIT:
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "configured limits were exceeded while %s", what);
    case QW_STATUS_ERR_UNSUPPORTED:
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "unsupported",
                         "operation is unsupported while %s", what);
    case QW_STATUS_ERR_CANCELLED:
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "unexpected cancellation while %s", what);
    case QW_STATUS_ERR_INVALID_ARGUMENT:
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.invalid", "invalid argument while %s", what);
    default:
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "unexpected image edit status %d while %s", (int)status, what);
    }
}

static QwiStatus qwi__project_from_pixels(QwiContext *context, const QwImagePixels *pixels,
                                          uint32_t source_format, uint32_t exif_orientation,
                                          uint32_t metadata_discarded, QwiProject **out_project)
{
    QwImageEditOptions options;
    QwImageEdit *edit = NULL;
    QwiProjectObj *project;
    QwiHandle *handle;
    QwStatus status;

    qwimage_edit_options_init(&options);
    qwi__edit_options(context, &options);
    status = qwimage_edit_create_rgba_source(pixels, &options, source_format,
                                             exif_orientation, metadata_discarded, &edit);
    if (status != QW_STATUS_OK) {
        return qwi__edit_failure(status, "creating the project state");
    }
    project = (QwiProjectObj *)calloc(1u, sizeof(*project));
    if (project == NULL) {
        qwimage_edit_release(edit);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the project record");
    }
    project->context = context;
    project->edit = edit;
    handle = qwi__handle_new(context, QWI_HANDLE_PROJECT, project);
    if (handle == NULL) {
        qwi__project_payload_free(project);
        return qwi__last_status();
    }
    *out_project = (QwiProject *)handle;
    return QWI_OK;
}

/* Takes ownership of rgba_taken on every path (frees it on failure). */
QwiStatus qwi__project_from_rgba_owned(QwiContext *context, uint32_t width, uint32_t height,
                                       uint8_t *rgba_taken, uint32_t source_format,
                                       uint32_t exif_orientation, uint32_t metadata_discarded,
                                       QwiProject **out_project)
{
    QwImagePixels pixels;
    QwiStatus status;

    if (out_project == NULL) {
        free(rgba_taken);
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "project construction requires a non-NULL out_project");
    }
    *out_project = NULL;
    if (rgba_taken == NULL || width == 0u || height == 0u) {
        free(rgba_taken);
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "project pixels and dimensions must be valid");
    }
    memset(&pixels, 0, sizeof(pixels));
    pixels.pixels = rgba_taken;
    pixels.size = (size_t)width * (size_t)height * 4u;
    pixels.stride = (size_t)width * 4u;
    pixels.width = width;
    pixels.height = height;
    pixels.format = QWIMAGE_PIXEL_RGBA32;
    status = qwi__project_from_pixels(context, &pixels, source_format, exif_orientation,
                                      metadata_discarded, out_project);
    free(rgba_taken);
    return status;
}

QwiStatus qwi_from_rgba(QwiContext *context, uint32_t width, uint32_t height,
                        const uint8_t *rgba, size_t size, QwiProject **out_project)
{
    QwImagePixels pixels;
    QwImageEditOptions options;
    QwImageEdit *edit = NULL;
    QwiProjectObj *project;
    QwiHandle *handle;
    QwStatus status;
    QwiStatus geometry;
    size_t required;

    qwi__error_reset("qwi_from_rgba");
    if (out_project == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_from_rgba requires a non-NULL out_project");
    }
    *out_project = NULL;
    if (context == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "context is NULL");
    }
    if (rgba == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "rgba is NULL; pixels are borrowed but must be provided");
    }
    geometry = qwi__check_geometry(context, width, height);
    if (geometry != QWI_OK) {
        return geometry;
    }
    required = (size_t)width * (size_t)height * 4u;
    if (size != required) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "argument.size",
                         "size is %llu bytes but a tight %ux%u RGBA8 raster needs exactly "
                         "%llu bytes (width*height*4, no row padding)",
                         (unsigned long long)size, (unsigned)width, (unsigned)height,
                         (unsigned long long)required);
    }
    memset(&pixels, 0, sizeof(pixels));
    pixels.pixels = (uint8_t *)rgba;
    pixels.size = required;
    pixels.stride = (size_t)width * 4u;
    pixels.width = width;
    pixels.height = height;
    pixels.format = QWIMAGE_PIXEL_RGBA32;
    qwimage_edit_options_init(&options);
    qwi__edit_options(context, &options);
    status = qwimage_edit_create_rgba_source(&pixels, &options,
                                             (uint32_t)QWI_SOURCE_RGBA8, 0u, 0u, &edit);
    if (status != QW_STATUS_OK) {
        return qwi__edit_failure(status, "creating the project state");
    }
    project = (QwiProjectObj *)calloc(1u, sizeof(*project));
    if (project == NULL) {
        qwimage_edit_release(edit);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the project record");
    }
    project->context = context;
    project->edit = edit;
    handle = qwi__handle_new(context, QWI_HANDLE_PROJECT, project);
    if (handle == NULL) {
        qwi__project_payload_free(project);
        return qwi__last_status();
    }
    *out_project = (QwiProject *)handle;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* PNG input (static 8-bit only), through Quirewise::Image pixels API       */
/* ------------------------------------------------------------------------- */

static const uint8_t qwi_png_signature[8] = { 0x89u, 0x50u, 0x4Eu, 0x47u,
                                              0x0Du, 0x0Au, 0x1Au, 0x0Au };

static QwiStatus qwi__fail_image_decode(QwStatus status, const char *stage)
{
    switch (status) {
    case QW_STATUS_ERR_OUT_OF_MEMORY:
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "image decoder ran out of memory while %s", stage);
    case QW_STATUS_ERR_RESOURCE_LIMIT:
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "png.limit",
                         "image decoder resource limit reached while %s", stage);
    case QW_STATUS_ERR_UNSUPPORTED:
    case QW_STATUS_ERR_EXTERNAL_DECODER_REQUIRED:
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.unsupported",
                         "image decoder does not support this input while %s", stage);
    case QW_STATUS_ERR_FORMAT:
    case QW_STATUS_ERR_DECODE:
    case QW_STATUS_ERR_EMPTY:
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.decode",
                         "PNG is malformed or truncated (%s)", stage);
    case QW_STATUS_ERR_SECURITY:
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.decode",
                         "PNG was rejected by the decoder's security policy while %s", stage);
    case QW_STATUS_ERR_IO:
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "unexpected I/O status from the in-memory PNG decoder while %s",
                         stage);
    case QW_STATUS_ERR_CANCELLED:
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.decode",
                         "unexpected cancellation status while %s", stage);
    case QW_STATUS_ERR_INVALID_ARGUMENT:
    default:
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "unexpected decoder status %d while %s", (int)status, stage);
    }
}

/*
 * Inspect the PNG chunk stream before decoding so that unsupported variants
 * Image can silently normalise (16-bit samples reduced to 8 bits, APNG taken
 * as a still) are rejected explicitly, and so declared dimensions can be
 * bounded before the decoder allocates.
 */
static QwiStatus qwi_png_inspect(QwiContext *context, const uint8_t *data, size_t size,
                                 uint32_t *out_width, uint32_t *out_height)
{
    size_t position;
    int saw_ihdr = 0;
    uint32_t width = 0u;
    uint32_t height = 0u;

    if (size < 8u) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.truncated",
                         "input is only %llu bytes; a PNG signature is 8 bytes",
                         (unsigned long long)size);
    }
    if (memcmp(data, qwi_png_signature, 8u) != 0) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.signature",
                         "input is not a PNG (bad 8-byte signature); qwi_open_bytes accepts "
                         "static PNG only and never guesses another format");
    }

    position = 8u;
    while (position + 8u <= size) {
        uint32_t length = (uint32_t)qwi_png_be32(data + position);
        const uint8_t *type = data + position + 4u;
        const uint8_t *body = data + position + 8u;
        int is_ihdr = memcmp(type, "IHDR", 4u) == 0;
        int is_actl = memcmp(type, "acTL", 4u) == 0;
        int is_iend = memcmp(type, "IEND", 4u) == 0;

        if ((uint64_t)length + 12u > (uint64_t)(size - position)) {
            return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.truncated",
                             "PNG chunk '%.4s' at byte %llu declares %u data bytes but only "
                             "%llu bytes remain",
                             (const char *)type, (unsigned long long)position,
                             (unsigned)length,
                             (unsigned long long)(size - position - 8u));
        }
        if (is_ihdr) {
            uint8_t bit_depth;
            uint8_t color_type;
            uint8_t compression_method;
            uint8_t filter_method;
            uint8_t interlace_method;

            if (saw_ihdr || position != 8u) {
                return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.header",
                                 "PNG has a misplaced or duplicate IHDR chunk");
            }
            if (length != 13u) {
                return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.header",
                                 "PNG IHDR length is %u, expected 13", (unsigned)length);
            }
            width = (uint32_t)qwi_png_be32(body + 0u);
            height = (uint32_t)qwi_png_be32(body + 4u);
            bit_depth = body[8];
            color_type = body[9];
            compression_method = body[10];
            filter_method = body[11];
            interlace_method = body[12];
            if (width == 0u || height == 0u) {
                return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.header",
                                 "PNG IHDR declares a zero dimension (%ux%u)",
                                 (unsigned)width, (unsigned)height);
            }
            if (compression_method != 0u || filter_method != 0u || interlace_method > 1u) {
                return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.header",
                                 "PNG IHDR has an invalid compression/filter/interlace method");
            }
            if (bit_depth != 8u) {
                return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.bit_depth",
                                 "PNG bit depth is %u; only 8-bit-per-channel PNG is supported "
                                 "(higher and lower depths are rejected, never resampled)",
                                 (unsigned)bit_depth);
            }
            switch (color_type) {
            case 0u: /* grey */
            case 2u: /* truecolour RGB */
            case 3u: /* indexed colour (8-bit palette entries) */
            case 4u: /* grey + alpha */
            case 6u: /* truecolour RGBA */
                break;
            default:
                return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.color_type",
                                 "PNG colour type %u is not supported (supported: 0, 2, 3, "
                                 "4, 6 at bit depth 8)",
                                 (unsigned)color_type);
            }
            saw_ihdr = 1;
        } else if (is_actl) {
            return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.animated",
                             "PNG contains an acTL animation-control chunk; APNG and "
                             "multi-frame PNG are not supported and are never treated as "
                             "their first frame");
        } else if (is_iend) {
            break;
        }
        position += 12u + (size_t)length;
    }
    if (!saw_ihdr) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.header",
                         "PNG is missing its IHDR chunk (truncated or malformed)");
    }

    if (width > context->max_dimension || height > context->max_dimension) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "PNG declares %ux%u pixels, above the configured max_dimension of %u",
                         (unsigned)width, (unsigned)height,
                         (unsigned)context->max_dimension);
    }
    if ((uint64_t)width * (uint64_t)height > context->max_pixels) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                         "PNG declares %llu pixels, above the configured max_pixels of %llu",
                         (unsigned long long)((uint64_t)width * (uint64_t)height),
                         (unsigned long long)context->max_pixels);
    }
    *out_width = width;
    *out_height = height;
    return QWI_OK;
}

/* Expand an Image decoder result (GRAY8, RGB24 or RGBA32) into a tight
 * straight RGBA8 buffer.  For RGB24/GRAY8 the missing alpha is 255; RGBA32 is
 * copied byte-for-byte (straight alpha, never premultiplied). */
static QwiStatus qwi_image_expand(const QwImagePixels *pixels, uint32_t width, uint32_t height,
                                  uint8_t **out_rgba)
{
    size_t row_bytes = (size_t)width * 4u;
    size_t total = row_bytes * (size_t)height;
    uint8_t *rgba;
    uint32_t y;
    size_t channels;

    *out_rgba = NULL;
    switch (pixels->format) {
    case QWIMAGE_PIXEL_GRAY8:
        channels = 1u;
        break;
    case QWIMAGE_PIXEL_RGB24:
        channels = 3u;
        break;
    case QWIMAGE_PIXEL_RGBA32:
        channels = 4u;
        break;
    default:
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.unsupported",
                         "image decoder returned an unsupported pixel format %d",
                         (int)pixels->format);
    }
    if (pixels->pixels == NULL || pixels->width != width || pixels->height != height ||
        pixels->stride < (size_t)width * channels ||
        pixels->size != pixels->stride * (size_t)height) {
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.invariant",
                         "image decoder returned inconsistent raster geometry");
    }
    rgba = (uint8_t *)malloc(total);
    if (rgba == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory expanding PNG to %llu RGBA8 bytes",
                         (unsigned long long)total);
    }
    for (y = 0u; y < height; y++) {
        const uint8_t *source_row = pixels->pixels + (size_t)y * pixels->stride;
        uint8_t *target_row = rgba + (size_t)y * row_bytes;
        uint32_t x;

        if (pixels->format == QWIMAGE_PIXEL_RGBA32) {
            /* Straight alpha is copied byte-for-byte: no premultiplication. */
            memcpy(target_row, source_row, row_bytes);
        } else if (pixels->format == QWIMAGE_PIXEL_RGB24) {
            for (x = 0u; x < width; x++) {
                target_row[x * 4u + 0u] = source_row[x * 3u + 0u];
                target_row[x * 4u + 1u] = source_row[x * 3u + 1u];
                target_row[x * 4u + 2u] = source_row[x * 3u + 2u];
                target_row[x * 4u + 3u] = 255u;
            }
        } else {
            for (x = 0u; x < width; x++) {
                uint8_t grey = source_row[x];
                target_row[x * 4u + 0u] = grey;
                target_row[x * 4u + 1u] = grey;
                target_row[x * 4u + 2u] = grey;
                target_row[x * 4u + 3u] = 255u;
            }
        }
    }
    *out_rgba = rgba;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* JPEG input (M3), through Quirewise::Image pixels API                      */
/* ------------------------------------------------------------------------- */

typedef struct QwiJpegInfo {
    uint32_t width;
    uint32_t height;
    uint32_t exif_orientation;   /* raw EXIF Orientation 0..8; 0 when absent */
    uint32_t metadata_discarded; /* nonzero when APP1..APP15 or COM was present */
} QwiJpegInfo;

static uint32_t qwi_le16(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8);
}

static uint32_t qwi_le32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) |
           ((uint32_t)bytes[3] << 24);
}

static uint32_t qwi_be16(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 8) | (uint32_t)bytes[1];
}

/*
 * Read EXIF Orientation (tag 0x0112) from an APP1 payload after the
 * "Exif\0\0" identifier.  Bounds-checked against the segment length only; a
 * malformed EXIF block is ignored (returns 0) and never fails the decode,
 * because metadata is not applied and is not needed to decode pixels.
 */
static uint32_t qwi_exif_orientation(const uint8_t *payload, size_t length)
{
    const uint8_t *tiff;
    size_t tlen;
    int little;
    uint32_t magic;
    uint32_t ifd_offset;
    uint32_t count;
    uint32_t index;
    size_t position;

    if (length < 14u || memcmp(payload, "Exif\0\0", 6u) != 0) {
        return 0u;
    }
    tiff = payload + 6u;
    tlen = length - 6u;
    if (tiff[0] == 'I' && tiff[1] == 'I') {
        little = 1;
    } else if (tiff[0] == 'M' && tiff[1] == 'M') {
        little = 0;
    } else {
        return 0u;
    }
    magic = little ? qwi_le16(tiff + 2u) : qwi_be16(tiff + 2u);
    if (magic != 42u) {
        return 0u;
    }
    ifd_offset = little ? qwi_le32(tiff + 4u) : (uint32_t)qwi_png_be32(tiff + 4u);
    if ((uint64_t)ifd_offset + 2u > (uint64_t)tlen) {
        return 0u;
    }
    count = little ? qwi_le16(tiff + ifd_offset) : qwi_be16(tiff + ifd_offset);
    position = (size_t)ifd_offset + 2u;
    if ((uint64_t)count * 12u + (uint64_t)position > (uint64_t)tlen) {
        return 0u;
    }
    for (index = 0u; index < count; index++) {
        const uint8_t *entry = tiff + position + (size_t)index * 12u;
        const uint32_t tag = little ? qwi_le16(entry) : qwi_be16(entry);

        if (tag == 0x0112u) {
            const uint32_t type = little ? qwi_le16(entry + 2u) : qwi_be16(entry + 2u);
            const uint32_t count_value =
                little ? qwi_le32(entry + 4u) : (uint32_t)qwi_png_be32(entry + 4u);
            uint32_t value;

            if (type != 3u || count_value < 1u) {
                return 0u;
            }
            value = little ? qwi_le16(entry + 8u) : qwi_be16(entry + 8u);
            return value >= 1u && value <= 8u ? value : 0u;
        }
    }
    return 0u;
}

/*
 * Walk the JPEG marker stream up to the first SOS.  Extracts the frame
 * dimensions, the raw EXIF orientation tag, whether metadata segments were
 * present, and rejects truncated/malformed headers and unsupported sample
 * precision before any decoder allocation.  Entropy-coded data is not
 * inspected here; Image's decoder validates and decodes it next.
 */
static QwiStatus qwi_jpeg_inspect(QwiContext *context, const uint8_t *data, size_t size,
                                  QwiJpegInfo *out_info)
{
    size_t position = 2u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t orientation = 0u;
    uint32_t metadata = 0u;
    int saw_sof = 0;
    int saw_sos = 0;

    memset(out_info, 0, sizeof(*out_info));
    while (position < size) {
        uint8_t marker;
        size_t segment_length;
        size_t payload_length;
        const uint8_t *payload;

        if (size - position < 2u) {
            break;
        }
        if (data[position] != 0xFFu) {
            return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "jpeg.header",
                             "JPEG marker stream is malformed at byte %llu (expected 0xFF)",
                             (unsigned long long)position);
        }
        while (position < size && data[position] == 0xFFu) {
            position++;
        }
        if (position >= size) {
            break;
        }
        marker = data[position++];
        if (marker == 0xD8u || marker == 0x01u || (marker >= 0xD0u && marker <= 0xD7u)) {
            continue; /* standalone markers carry no length */
        }
        if (marker == 0xD9u) {
            break; /* EOI before any SOS: truncated */
        }
        if (size - position < 2u) {
            break;
        }
        segment_length = qwi_be16(data + position);
        if (segment_length < 2u || segment_length > size - position) {
            return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "jpeg.header",
                             "JPEG segment 0xFF%02X at byte %llu declares length %llu but "
                             "only %llu bytes remain",
                             (unsigned)marker, (unsigned long long)(position - 2u),
                             (unsigned long long)segment_length,
                             (unsigned long long)(size - position));
        }
        payload = data + position + 2u;
        payload_length = segment_length - 2u;
        if (marker == 0xDAu) {
            saw_sos = 1;
            break;
        }
        if ((marker >= 0xC0u && marker <= 0xCFu) && marker != 0xC4u && marker != 0xC8u &&
            marker != 0xCCu) {
            /* SOF: length, precision, height, width, component count. */
            uint32_t precision;
            uint32_t frame_height;
            uint32_t frame_width;
            uint32_t components;

            if (payload_length < 6u) {
                return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "jpeg.header",
                                 "JPEG frame header (0xFF%02X) is too short (%llu payload "
                                 "bytes)",
                                 (unsigned)marker, (unsigned long long)payload_length);
            }
            precision = payload[0];
            frame_height = qwi_be16(payload + 1u);
            frame_width = qwi_be16(payload + 3u);
            components = payload[5];
            if (precision != 8u) {
                return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "jpeg.precision",
                                 "JPEG sample precision is %u bits; ABI 1 supports only "
                                 "8-bit JPEG precision",
                                 (unsigned)precision);
            }
            if (frame_width == 0u || frame_height == 0u || components == 0u) {
                return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "jpeg.header",
                                 "JPEG frame header declares invalid dimensions %ux%u or "
                                 "zero components",
                                 (unsigned)frame_width, (unsigned)frame_height);
            }
            if (!saw_sof) {
                width = frame_width;
                height = frame_height;
                saw_sof = 1;
            }
        } else if (marker == 0xE1u && payload_length >= 6u &&
                   memcmp(payload, "Exif\0\0", 6u) == 0) {
            metadata = 1u;
            if (orientation == 0u) {
                orientation = qwi_exif_orientation(payload, payload_length);
            }
        } else if ((marker >= 0xE1u && marker <= 0xEFu) || marker == 0xFEu) {
            metadata = 1u; /* APP1..APP15 or COM: ignored, never applied */
        }
        position += segment_length;
    }

    if (!saw_sof || !saw_sos) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "jpeg.header",
                         "JPEG is truncated or malformed: %s",
                         !saw_sof ? "no complete SOF frame header before the end of input"
                                  : "no SOS scan header before the end of input");
    }
    if (width > context->max_dimension || height > context->max_dimension) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "JPEG declares %ux%u pixels, above the configured max_dimension "
                         "of %u",
                         (unsigned)width, (unsigned)height,
                         (unsigned)context->max_dimension);
    }
    if ((uint64_t)width * (uint64_t)height > context->max_pixels) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                         "JPEG declares %u x %u = %llu pixels, above the configured "
                         "max_pixels of %llu",
                         (unsigned)width, (unsigned)height,
                         (unsigned long long)((uint64_t)width * (uint64_t)height),
                         (unsigned long long)context->max_pixels);
    }
    out_info->width = width;
    out_info->height = height;
    out_info->exif_orientation = orientation;
    out_info->metadata_discarded = metadata;
    return QWI_OK;
}

static QwiStatus qwi_open_jpeg(QwiContext *context, const uint8_t *data, size_t size,
                               QwiProject **out_project)
{
    QwiJpegInfo info;
    QwImagePixels pixels;
    QwImagePixelsDecodeOptions options;
    QwStatus image_status;
    uint8_t *rgba = NULL;
    QwiStatus status;

    status = qwi_jpeg_inspect(context, data, size, &info);
    if (status != QWI_OK) {
        return status;
    }

    qwimage_pixels_decode_options_init(&options);
    options.max_width = context->max_dimension;
    options.max_height = context->max_dimension;
    options.max_pixels = (size_t)context->max_pixels;
    options.max_decoded_bytes = (size_t)context->max_pixels * 4u;
    memset(&pixels, 0, sizeof(pixels));
    image_status = qwimage_pixels_decode_ex(data, size, &pixels, &options);
    if (image_status != QW_STATUS_OK) {
        qwimage_pixels_release(&pixels);
        switch (image_status) {
        case QW_STATUS_ERR_OUT_OF_MEMORY:
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "image decoder ran out of memory while decoding JPEG");
        case QW_STATUS_ERR_RESOURCE_LIMIT:
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "jpeg.limit",
                             "image decoder resource limit reached while decoding JPEG");
        case QW_STATUS_ERR_UNSUPPORTED:
        case QW_STATUS_ERR_EXTERNAL_DECODER_REQUIRED:
            return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "jpeg.unsupported",
                             "image decoder does not support this JPEG variant (status %d)",
                             (int)image_status);
        case QW_STATUS_ERR_CANCELLED:
        case QW_STATUS_ERR_IO:
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "unexpected decoder status %d while decoding JPEG",
                             (int)image_status);
        case QW_STATUS_ERR_FORMAT:
        case QW_STATUS_ERR_DECODE:
        case QW_STATUS_ERR_EMPTY:
        case QW_STATUS_ERR_SECURITY:
        case QW_STATUS_ERR_INVALID_ARGUMENT:
        default:
            return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "jpeg.decode",
                             "JPEG is malformed, truncated or corrupt (decoder status %d)",
                             (int)image_status);
        }
    }
    if ((pixels.format != QWIMAGE_PIXEL_RGB24 && pixels.format != QWIMAGE_PIXEL_GRAY8) ||
        pixels.width != info.width || pixels.height != info.height) {
        const uint32_t format = (uint32_t)pixels.format;
        const uint32_t got_width = pixels.width;
        const uint32_t got_height = pixels.height;
        qwimage_pixels_release(&pixels);
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.invariant",
                         "JPEG decoder returned format %u at %ux%u for a %ux%u frame; ABI 1 "
                         "expects opaque RGB24 or GRAY8 output",
                         (unsigned)format, (unsigned)got_width, (unsigned)got_height,
                         (unsigned)info.width, (unsigned)info.height);
    }
    status = qwi_image_expand(&pixels, info.width, info.height, &rgba);
    qwimage_pixels_release(&pixels);
    if (status != QWI_OK) {
        return status;
    }
    return qwi__project_from_rgba_owned(context, info.width, info.height, rgba,
                                        (uint32_t)QWI_SOURCE_JPEG, info.exif_orientation,
                                        info.metadata_discarded, out_project);
}

QwiStatus qwi_open_bytes(QwiContext *context, const uint8_t *data, size_t size,
                         QwiProject **out_project)
{
    QwiStatus status;
    uint32_t width = 0u;
    uint32_t height = 0u;
    size_t signature_bytes;
    size_t frames = 0u;
    QwImagePixels pixels;
    QwImagePixelsDecodeOptions options;
    QwStatus image_status;
    uint8_t *rgba = NULL;

    qwi__error_reset("qwi_open_bytes");
    if (out_project == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_open_bytes requires a non-NULL out_project");
    }
    *out_project = NULL;
    if (context == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "context is NULL");
    }
    if (data == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "data is NULL; pass the encoded PNG/JPEG bytes and their length");
    }
    if (size == 0u) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "input.empty",
                         "encoded input is empty (expected PNG or JPEG bytes)");
    }
    if ((uint64_t)size > context->max_encoded_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "input.too_large",
                         "encoded input is %llu bytes, above the configured max_encoded_bytes "
                         "of %llu",
                         (unsigned long long)size,
                         (unsigned long long)context->max_encoded_bytes);
    }
    /* JPEG: SOI (FF D8).  Content detection only; no filename/extension. */
    if (size >= 2u && data[0] == 0xFFu && data[1] == 0xD8u) {
        return qwi_open_jpeg(context, data, size, out_project);
    }
    signature_bytes = size < 8u ? size : 8u;
    if (memcmp(data, qwi_png_signature, signature_bytes) != 0) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.signature",
                         "input is neither PNG nor JPEG (bad signature); qwi_open_bytes "
                         "accepts static 8-bit PNG and JPEG only — use qwi_open_ir for "
                         "QWIR/QWB project bytes");
    }
    if (size < 8u) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "png.truncated",
                         "PNG input is truncated inside the 8-byte signature");
    }

    status = qwi_png_inspect(context, data, size, &width, &height);
    if (status != QWI_OK) {
        return status;
    }

    /* A static PNG exposes exactly one frame.  Anything else is refused
     * instead of decoding a first frame and calling it the whole image. */
    image_status = qwimage_pixels_frame_count(data, size, &frames);
    if (image_status != QW_STATUS_OK) {
        return qwi__fail_image_decode(image_status, "counting PNG frames");
    }
    if (frames != 1u) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.multi_frame",
                         "PNG exposes %llu frames; only a single static image is supported",
                         (unsigned long long)frames);
    }

    qwimage_pixels_decode_options_init(&options);
    options.max_width = context->max_dimension;
    options.max_height = context->max_dimension;
    options.max_pixels = (size_t)context->max_pixels;
    memset(&pixels, 0, sizeof(pixels));
    image_status = qwimage_pixels_decode_ex(data, size, &pixels, &options);
    if (image_status != QW_STATUS_OK) {
        qwimage_pixels_release(&pixels);
        return qwi__fail_image_decode(image_status, "decoding PNG pixels");
    }
    status = qwi_image_expand(&pixels, width, height, &rgba);
    qwimage_pixels_release(&pixels);
    if (status != QWI_OK) {
        return status;
    }
    return qwi__project_from_rgba_owned(context, width, height, rgba,
                                        (uint32_t)QWI_SOURCE_PNG, 0u, 0u, out_project);
}

/* ------------------------------------------------------------------------- */
/* Release and snapshot capture                                              */
/* ------------------------------------------------------------------------- */

void qwi_project_release(QwiProject *project)
{
    qwi__error_reset("qwi_project_release");
    qwi__release_handle(project, QWI_HANDLE_PROJECT);
}

void qwi_snapshot_release(QwiSnapshot *snapshot)
{
    qwi__error_reset("qwi_snapshot_release");
    qwi__release_handle(snapshot, QWI_HANDLE_SNAPSHOT);
}

QwiStatus qwi_snapshot(QwiProject *project, QwiSnapshot **out_snapshot)
{
    QwiProjectObj *object;
    QwiSnapshotObj *snapshot;
    QwImageEditSnapshot *image_snapshot = NULL;
    QwStatus image_status;
    QwiHandle *handle;

    qwi__error_reset("qwi_snapshot");
    if (out_snapshot == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_snapshot requires a non-NULL out_snapshot");
    }
    *out_snapshot = NULL;
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    image_status = qwimage_edit_snapshot(object->edit, &image_snapshot);
    if (image_status != QW_STATUS_OK) {
        return qwi__edit_failure(image_status, "capturing a snapshot");
    }
    snapshot = (QwiSnapshotObj *)calloc(1u, sizeof(*snapshot));
    if (snapshot == NULL) {
        qwimage_edit_snapshot_release(image_snapshot);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the snapshot record");
    }
    snapshot->context = object->context;
    snapshot->snapshot = image_snapshot;
    handle = qwi__handle_new(object->context, QWI_HANDLE_SNAPSHOT, snapshot);
    if (handle == NULL) {
        qwi__snapshot_payload_free(snapshot);
        return qwi__last_status();
    }
    *out_snapshot = (QwiSnapshot *)handle;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Instance listing                                                          */
/* ------------------------------------------------------------------------- */

static void qwi_fill_instance_info(QwiInstanceInfo *out, const QwImageEditInstanceInfo *image)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->reserved = 0u;
    qwi__copy_cstr(out->id, sizeof(out->id), image->id);
    qwi__copy_cstr(out->resource, sizeof(out->resource), image->resource);
    out->x = image->x;
    out->y = image->y;
    out->order = image->order;
}

QwiStatus qwi_list_instances(const QwiSnapshot *snapshot, QwiInstanceInfo *out_instances,
                             size_t capacity, size_t *out_count)
{
    QwiSnapshotObj *object;
    uint32_t count = 0u;
    uint32_t index;

    qwi__error_reset("qwi_list_instances");
    if (out_count == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_list_instances requires a non-NULL out_count");
    }
    *out_count = 0u;
    object = (QwiSnapshotObj *)qwi__resolve_handle(snapshot, QWI_HANDLE_SNAPSHOT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (qwimage_edit_snapshot_instance_count(object->snapshot, &count) != QW_STATUS_OK) {
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot instance count is unavailable");
    }
    if (out_instances == NULL) {
        if (capacity != 0u) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                             "argument.null",
                             "out_instances is NULL but capacity is %llu; pass capacity 0 to "
                             "query the count",
                             (unsigned long long)capacity);
        }
        *out_count = (size_t)count;
        return QWI_OK;
    }
    if (capacity < (size_t)count) {
        *out_count = (size_t)count;
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "argument.capacity",
                         "instance buffer capacity %llu is smaller than the %u instances in "
                         "this snapshot; raise capacity to at least %u",
                         (unsigned long long)capacity, (unsigned)count, (unsigned)count);
    }
    for (index = 0u; index < count; index++) {
        QwImageEditInstanceInfo image;
        if (qwimage_edit_snapshot_instance(object->snapshot, index, &image) != QW_STATUS_OK) {
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "snapshot instance %u is unavailable", (unsigned)index);
        }
        qwi_fill_instance_info(&out_instances[index], &image);
    }
    *out_count = (size_t)count;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Edit helpers                                                              */
/* ------------------------------------------------------------------------- */

static QwiStatus qwi__snapshot_take(const QwiProjectObj *object,
                                    QwImageEditSnapshot **out_snapshot)
{
    QwStatus status = qwimage_edit_snapshot(object->edit, out_snapshot);
    if (status != QW_STATUS_OK) {
        return qwi__edit_failure(status, "reading the current state");
    }
    return QWI_OK;
}

static QwiStatus qwi__find_instance(const QwImageEditSnapshot *snapshot,
                                    const char *instance_id,
                                    QwImageEditInstanceInfo *out_info)
{
    uint32_t count = 0u;
    uint32_t index;

    if (qwimage_edit_snapshot_instance_count(snapshot, &count) != QW_STATUS_OK) {
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot instance count is unavailable");
    }
    for (index = 0u; index < count; index++) {
        QwImageEditInstanceInfo info;
        if (qwimage_edit_snapshot_instance(snapshot, index, &info) != QW_STATUS_OK) {
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "snapshot instance %u is unavailable", (unsigned)index);
        }
        if (strcmp(info.id, instance_id) == 0) {
            if (out_info != NULL) {
                *out_info = info;
            }
            return QWI_OK;
        }
    }
    return QWI_E_NOT_FOUND;
}

/* ------------------------------------------------------------------------- */
/* Duplicate                                                                 */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_duplicate(QwiProject *project, const char *instance_id, int64_t x, int64_t y,
                        QwiInstanceInfo *out_instance)
{
    QwiProjectObj *object;
    QwImageEditSnapshot *snapshot = NULL;
    QwImageEditCanvasInfo canvas;
    QwImageEditInstanceInfo target_info;
    QwImageEditInstanceInfo last_info;
    QwImageEditInstanceInfo added;
    uint64_t right;
    uint64_t bottom;
    uint32_t new_width;
    uint32_t new_height;
    QwiStatus status;
    QwStatus image_status;

    qwi__error_reset("qwi_duplicate");
    if (out_instance != NULL) {
        memset(out_instance, 0, sizeof(*out_instance));
    }
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (instance_id == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "instance_id is NULL");
    }
    status = qwi__snapshot_take(object, &snapshot);
    if (status != QWI_OK) {
        return status;
    }
    if (qwimage_edit_snapshot_info(snapshot, &canvas) != QW_STATUS_OK) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot canvas info is unavailable");
    }
    status = qwi__find_instance(snapshot, instance_id, &target_info);
    if (status == QWI_E_NOT_FOUND) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "instance.not_found",
                         "no instance with id \"%.96s\" exists in the current state",
                         instance_id);
    }
    if (status != QWI_OK) {
        qwimage_edit_snapshot_release(snapshot);
        return status;
    }
    if (x < 0 || y < 0) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "geometry.negative",
                         "duplicate position must be non-negative (got x=%lld, y=%lld); "
                         "negative coordinates are never clamped",
                         (long long)x, (long long)y);
    }
    if (canvas.instance_count >= object->context->max_instances) {
        uint32_t count = canvas.instance_count;
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.instance_count",
                         "cannot add another instance: %u already exist and max_instances is %u",
                         (unsigned)count, (unsigned)object->context->max_instances);
    }
    if ((uint64_t)x > (uint64_t)INT64_MAX - (uint64_t)target_info.width ||
        (uint64_t)y > (uint64_t)INT64_MAX - (uint64_t)target_info.height) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "geometry.overflow",
                         "duplicate position (%lld, %lld) overflows the supported pixel "
                         "coordinate range",
                         (long long)x, (long long)y);
    }
    right = (uint64_t)x + (uint64_t)target_info.width;
    bottom = (uint64_t)y + (uint64_t)target_info.height;
    if (right > (uint64_t)object->context->max_dimension ||
        bottom > (uint64_t)object->context->max_dimension) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "duplicate at (%lld, %lld) would extend the canvas to %llux%llu, "
                         "above the configured max_dimension of %u",
                         (long long)x, (long long)y, (unsigned long long)right,
                         (unsigned long long)bottom,
                         (unsigned)object->context->max_dimension);
    }
    new_width = canvas.width > (uint32_t)right ? canvas.width : (uint32_t)right;
    new_height = canvas.height > (uint32_t)bottom ? canvas.height : (uint32_t)bottom;
    if ((uint64_t)new_width * (uint64_t)new_height > object->context->max_pixels) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                         "duplicate would grow the canvas to %ux%u = %llu pixels, above the "
                         "configured max_pixels of %llu",
                         (unsigned)new_width, (unsigned)new_height,
                         (unsigned long long)((uint64_t)new_width * (uint64_t)new_height),
                         (unsigned long long)object->context->max_pixels);
    }
    if (qwimage_edit_snapshot_instance(snapshot, canvas.instance_count - 1u,
                                       &last_info) != QW_STATUS_OK) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot last instance is unavailable");
    }
    if (last_info.order == INT64_MAX) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "geometry.overflow",
                         "the maximum paint order is already INT64_MAX; cannot append an "
                         "instance after it");
    }
    qwimage_edit_snapshot_release(snapshot);

    image_status = qwimage_edit_duplicate(object->edit, instance_id, x, y, &added);
    if (image_status == QW_STATUS_ERR_INVALID_ARGUMENT) {
        return qwi__fail(QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "instance.not_found",
                         "no instance with id \"%.96s\" exists in the current state",
                         instance_id);
    }
    if (image_status != QW_STATUS_OK) {
        return qwi__edit_failure(image_status, "duplicating an instance");
    }
    if (out_instance != NULL) {
        qwi_fill_instance_info(out_instance, &added);
    }
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Grayscale                                                                 */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_apply(QwiProject *project, const char *instance_id, QwiOperation operation)
{
    QwiProjectObj *object;
    QwImageEditSnapshot *snapshot = NULL;
    QwImageEditInstanceInfo info;
    QwiStatus status;
    QwStatus image_status;

    qwi__error_reset("qwi_apply");
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (instance_id == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "instance_id is NULL");
    }
    if (operation != QWI_OPERATION_GRAYSCALE) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown image operation value %d (supported: grayscale)",
                         (int)operation);
    }
    status = qwi__snapshot_take(object, &snapshot);
    if (status != QWI_OK) {
        return status;
    }
    status = qwi__find_instance(snapshot, instance_id, &info);
    qwimage_edit_snapshot_release(snapshot);
    if (status == QWI_E_NOT_FOUND) {
        return qwi__fail(QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "instance.not_found",
                         "no instance with id \"%.96s\" exists in the current state",
                         instance_id);
    }
    if (status != QWI_OK) {
        return status;
    }
    image_status = qwimage_edit_apply_grayscale(object->edit, instance_id);
    if (image_status == QW_STATUS_ERR_INVALID_ARGUMENT) {
        return qwi__fail(QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "instance.not_found",
                         "no instance with id \"%.96s\" exists in the current state",
                         instance_id);
    }
    if (image_status != QW_STATUS_OK) {
        return qwi__edit_failure(image_status, "applying grayscale");
    }
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Undo                                                                      */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_undo(QwiProject *project)
{
    QwiProjectObj *object;
    QwStatus status;

    qwi__error_reset("qwi_undo");
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    status = qwimage_edit_undo(object->edit);
    if (status == QW_STATUS_ERR_EMPTY) {
        return qwi__fail(QWI_E_STATE, QWI_ERROR_STATE, "undo.empty",
                         "undo history is empty; the project is at its initial state");
    }
    if (status != QW_STATUS_OK) {
        return qwi__edit_failure(status, "undoing the last edit");
    }
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Crop, quarter-turn rotate, rational scale                                 */
/* ------------------------------------------------------------------------- */

static uint64_t qwi_scale_dimension_sdk(uint64_t value, uint64_t numerator,
                                        uint64_t denominator)
{
    uint64_t scaled = (value * numerator + denominator / 2u) / denominator;

    return scaled == 0u ? 1u : scaled;
}

QwiStatus qwi_crop(QwiProject *project, int64_t x, int64_t y, uint32_t width, uint32_t height)
{
    QwiProjectObj *object;
    QwImageEditSnapshot *snapshot = NULL;
    QwImageEditCanvasInfo canvas;
    QwiStatus status;
    QwStatus image_status;

    qwi__error_reset("qwi_crop");
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (x < 0 || y < 0 || width == 0u || height == 0u) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "crop.region",
                         "crop rectangle origin (%lld, %lld) and size %ux%u must have a "
                         "non-negative origin and positive width and height",
                         (long long)x, (long long)y, (unsigned)width, (unsigned)height);
    }
    status = qwi__snapshot_take(object, &snapshot);
    if (status != QWI_OK) {
        return status;
    }
    if (qwimage_edit_snapshot_info(snapshot, &canvas) != QW_STATUS_OK) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot canvas info is unavailable");
    }
    if ((uint64_t)x + (uint64_t)width > (uint64_t)canvas.width ||
        (uint64_t)y + (uint64_t)height > (uint64_t)canvas.height) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds",
                         "crop rectangle origin (%lld, %lld) with size %ux%u extends outside "
                         "the %ux%u canvas; out-of-canvas crops are rejected, never clamped",
                         (long long)x, (long long)y, (unsigned)width, (unsigned)height,
                         (unsigned)canvas.width, (unsigned)canvas.height);
    }
    qwimage_edit_snapshot_release(snapshot);
    status = qwi__check_geometry(object->context, width, height);
    if (status != QWI_OK) {
        return status;
    }
    image_status = qwimage_edit_crop(object->edit, x, y, width, height);
    if (image_status == QW_STATUS_ERR_INVALID_ARGUMENT) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "crop.region",
                         "crop rectangle is invalid");
    }
    if (image_status != QW_STATUS_OK) {
        return qwi__edit_failure(image_status, "cropping the project");
    }
    return QWI_OK;
}

QwiStatus qwi_rotate(QwiProject *project, uint32_t quarter_turns)
{
    QwiProjectObj *object;
    QwImageEditSnapshot *snapshot = NULL;
    QwImageEditCanvasInfo canvas;
    uint32_t new_width;
    uint32_t new_height;
    QwiStatus status;
    QwStatus image_status;

    qwi__error_reset("qwi_rotate");
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (quarter_turns != 1u && quarter_turns != 2u && quarter_turns != 3u) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "rotate.quarters",
                         "quarter_turns must be 1 (90 CW), 2 (180) or 3 (270 CW); got %u "
                         "(0 and values above 3 are rejected)",
                         (unsigned)quarter_turns);
    }
    status = qwi__snapshot_take(object, &snapshot);
    if (status != QWI_OK) {
        return status;
    }
    if (qwimage_edit_snapshot_info(snapshot, &canvas) != QW_STATUS_OK) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot canvas info is unavailable");
    }
    if (quarter_turns == 2u) {
        new_width = canvas.width;
        new_height = canvas.height;
    } else {
        new_width = canvas.height;
        new_height = canvas.width;
    }
    qwimage_edit_snapshot_release(snapshot);
    status = qwi__check_geometry(object->context, new_width, new_height);
    if (status != QWI_OK) {
        return status;
    }
    image_status = qwimage_edit_rotate(object->edit, quarter_turns);
    if (image_status == QW_STATUS_ERR_INVALID_ARGUMENT) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "rotate.quarters",
                         "quarter_turns must be 1, 2 or 3");
    }
    if (image_status != QW_STATUS_OK) {
        return qwi__edit_failure(image_status, "rotating the project");
    }
    return QWI_OK;
}

void qwi_rotate_angle_params_init(QwiRotateAngleParams *params)
{
    if (params == NULL) {
        return;
    }
    memset(params, 0, sizeof(*params));
    params->struct_size = (uint32_t)sizeof(*params);
    params->sample_mode = (uint32_t)QWI_ROTATE_SAMPLE_BILINEAR;
    params->angle_degrees = 0.0;
}

QwiStatus qwi_rotate_angle(QwiProject *project,
                           const QwiRotateAngleParams *params)
{
    QwiProjectObj *object;
    QwImageEditRotateAngleOptions options;
    QwImageEditSnapshot *snapshot = NULL;
    QwImageEditCanvasInfo canvas;
    QwStatus image_status;
    QwiStatus status;
    double normalized;
    int64_t turns;

    qwi__error_reset("qwi_rotate_angle");
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (params == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "params is NULL");
    }
    if ((params->struct_size != 0u &&
         params->struct_size != sizeof(*params)) ||
        params->reserved[0] != 0u || params->reserved[1] != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.invalid",
                         "params struct_size/reserved fields are invalid");
    }
    if (params->sample_mode != 0u &&
        params->sample_mode != (uint32_t)QWI_ROTATE_SAMPLE_NEAREST &&
        params->sample_mode != (uint32_t)QWI_ROTATE_SAMPLE_BILINEAR &&
        params->sample_mode != (uint32_t)QWI_ROTATE_SAMPLE_AREA) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.enum",
                         "unknown rotate sample mode value %u (supported: NEAREST, "
                         "BILINEAR, AREA)",
                         (unsigned)params->sample_mode);
    }
    if (!isfinite(params->angle_degrees)) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                         "rotate.angle",
                         "angle_degrees must be finite (got non-finite value)");
    }
    normalized = fmod(params->angle_degrees, 360.0);
    if (normalized < 0.0) {
        normalized += 360.0;
    }
    turns = (int64_t)llround(normalized / 90.0);
    if (fabs(normalized - (double)turns * 90.0) <= 1e-9) {
        int quarter = (int)(turns % 4);
        if (quarter != 0) {
            uint32_t new_width;
            uint32_t new_height;

            status = qwi__snapshot_take(object, &snapshot);
            if (status != QWI_OK) {
                return status;
            }
            if (qwimage_edit_snapshot_info(snapshot, &canvas) != QW_STATUS_OK) {
                qwimage_edit_snapshot_release(snapshot);
                return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL,
                                 "internal.state",
                                 "snapshot canvas info is unavailable");
            }
            if (quarter == 2) {
                new_width = canvas.width;
                new_height = canvas.height;
            } else {
                new_width = canvas.height;
                new_height = canvas.width;
            }
            qwimage_edit_snapshot_release(snapshot);
            snapshot = NULL;
            status = qwi__check_geometry(object->context, new_width, new_height);
            if (status != QWI_OK) {
                return status;
            }
        }
    } else {
        double radians = normalized * (3.14159265358979323846 / 180.0);
        double cosine = fabs(cos(radians));
        double sine = fabs(sin(radians));
        double bounds_width;
        double bounds_height;
        uint64_t out_width;
        uint64_t out_height;

        status = qwi__snapshot_take(object, &snapshot);
        if (status != QWI_OK) {
            return status;
        }
        if (qwimage_edit_snapshot_info(snapshot, &canvas) != QW_STATUS_OK) {
            qwimage_edit_snapshot_release(snapshot);
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "snapshot canvas info is unavailable");
        }
        bounds_width = (double)canvas.width * cosine +
                       (double)canvas.height * sine;
        bounds_height = (double)canvas.width * sine +
                        (double)canvas.height * cosine;
        qwimage_edit_snapshot_release(snapshot);
        snapshot = NULL;
        out_width = (uint64_t)ceil(bounds_width);
        out_height = (uint64_t)ceil(bounds_height);
        if (out_width < (uint64_t)canvas.width) {
            out_width = (uint64_t)canvas.width;
        }
        if (out_height < (uint64_t)canvas.height) {
            out_height = (uint64_t)canvas.height;
        }
        if (out_width > (uint64_t)object->context->max_dimension ||
            out_height > (uint64_t)object->context->max_dimension) {
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                             "rotating the %ux%u canvas by %.17g degrees gives "
                             "%llux%llu, above the configured max_dimension of %u",
                             (unsigned)canvas.width, (unsigned)canvas.height,
                             normalized, (unsigned long long)out_width,
                             (unsigned long long)out_height,
                             (unsigned)object->context->max_dimension);
        }
        if (out_width * out_height > object->context->max_pixels) {
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                             "rotating the %ux%u canvas by %.17g degrees gives "
                             "%llux%llu = %llu pixels, above the configured "
                             "max_pixels of %llu",
                             (unsigned)canvas.width, (unsigned)canvas.height,
                             normalized, (unsigned long long)out_width,
                             (unsigned long long)out_height,
                             (unsigned long long)(out_width * out_height),
                             (unsigned long long)object->context->max_pixels);
        }
    }
    qwimage_edit_rotate_angle_options_init(&options);
    switch (params->sample_mode) {
    case (uint32_t)QWI_ROTATE_SAMPLE_NEAREST:
        options.sampling = QWIMAGE_EDIT_ROTATE_NEAREST;
        break;
    case (uint32_t)QWI_ROTATE_SAMPLE_AREA:
        options.sampling = QWIMAGE_EDIT_ROTATE_AREA;
        break;
    case 0u:
    case (uint32_t)QWI_ROTATE_SAMPLE_BILINEAR:
    default:
        options.sampling = QWIMAGE_EDIT_ROTATE_BILINEAR;
        break;
    }
    image_status =
        qwimage_edit_rotate_angle(object->edit, params->angle_degrees, &options);
    if (image_status == QW_STATUS_ERR_INVALID_ARGUMENT) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                         "rotate.angle",
                         "angle_degrees or rotate parameters were rejected");
    }
    if (image_status != QW_STATUS_OK) {
        return qwi__edit_failure(image_status, "rotating the project by angle");
    }
    return QWI_OK;
}

QwiStatus qwi_scale(QwiProject *project, uint32_t numerator, uint32_t denominator)
{
    QwiProjectObj *object;
    QwImageEditSnapshot *snapshot = NULL;
    QwImageEditCanvasInfo canvas;
    uint64_t new_width;
    uint64_t new_height;
    QwiStatus status;
    QwStatus image_status;

    qwi__error_reset("qwi_scale");
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (numerator == 0u || denominator == 0u) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "scale.ratio",
                         "scale numerator and denominator must both be positive (got "
                         "%u/%u); zero is rejected",
                         (unsigned)numerator, (unsigned)denominator);
    }
    status = qwi__snapshot_take(object, &snapshot);
    if (status != QWI_OK) {
        return status;
    }
    if (qwimage_edit_snapshot_info(snapshot, &canvas) != QW_STATUS_OK) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot canvas info is unavailable");
    }
    new_width = qwi_scale_dimension_sdk((uint64_t)canvas.width, numerator, denominator);
    new_height = qwi_scale_dimension_sdk((uint64_t)canvas.height, numerator, denominator);
    if (new_width > (uint64_t)object->context->max_dimension ||
        new_height > (uint64_t)object->context->max_dimension) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "scaling %ux%u by %u/%u gives %llux%llu, above the configured "
                         "max_dimension of %u",
                         (unsigned)canvas.width, (unsigned)canvas.height,
                         (unsigned)numerator, (unsigned)denominator,
                         (unsigned long long)new_width, (unsigned long long)new_height,
                         (unsigned)object->context->max_dimension);
    }
    if (new_width * new_height > object->context->max_pixels) {
        qwimage_edit_snapshot_release(snapshot);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                         "scaling %ux%u by %u/%u gives %llux%llu = %llu pixels, above the "
                         "configured max_pixels of %llu",
                         (unsigned)canvas.width, (unsigned)canvas.height,
                         (unsigned)numerator, (unsigned)denominator,
                         (unsigned long long)new_width, (unsigned long long)new_height,
                         (unsigned long long)(new_width * new_height),
                         (unsigned long long)object->context->max_pixels);
    }
    qwimage_edit_snapshot_release(snapshot);
    image_status = qwimage_edit_scale(object->edit, numerator, denominator);
    if (image_status == QW_STATUS_ERR_INVALID_ARGUMENT) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "scale.ratio",
                         "scale numerator and denominator must both be positive");
    }
    if (image_status != QW_STATUS_OK) {
        return qwi__edit_failure(image_status, "scaling the project");
    }
    return QWI_OK;
}
