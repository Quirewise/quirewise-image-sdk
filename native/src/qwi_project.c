/*
 * Quirewise Image SDK - projects, PNG input, snapshots and editing.
 *
 * Editing is expressed as whole immutable states: an edit builds a new
 * QwiState (cloning placements and taking references on shared resources),
 * then atomically publishes it and records the previous state in the undo
 * history.  Snapshots own a state reference, so older snapshots, undo states
 * and the current state never alias mutable data.
 *
 * PNG handling goes through Quirewise::Image's public pixels API only
 * (quirewise/image/pixels.h).  This file never includes a private Image
 * header and never links any PDF code.
 */
#include "qwi_internal.h"

#include "quirewise/image/pixels.h"

#include <limits.h>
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
/* Payload destructors                                                       */
/* ------------------------------------------------------------------------- */

void qwi__project_payload_free(QwiProjectObj *project)
{
    uint32_t index;

    if (project == NULL) {
        return;
    }
    if (project->current != NULL) {
        qwi__state_unref(project->current);
        project->current = NULL;
    }
    for (index = 0u; index < project->undo_count; index++) {
        qwi__state_unref(project->undo[index]);
        project->undo[index] = NULL;
    }
    free(project->undo);
    project->undo = NULL;
    project->undo_count = 0u;
    project->undo_capacity = 0u;
    free(project);
}

void qwi__snapshot_payload_free(QwiSnapshotObj *snapshot)
{
    if (snapshot == NULL) {
        return;
    }
    qwi__state_unref(snapshot->state);
    snapshot->state = NULL;
    free(snapshot);
}

void qwi__project_clear_undo(QwiProjectObj *project)
{
    uint32_t index;

    if (project == NULL) {
        return;
    }
    for (index = 0u; index < project->undo_count; index++) {
        qwi__state_unref(project->undo[index]);
        project->undo[index] = NULL;
    }
    free(project->undo);
    project->undo = NULL;
    project->undo_count = 0u;
    project->undo_capacity = 0u;
}

/* ------------------------------------------------------------------------- */
/* Geometry checks                                                           */
/* ------------------------------------------------------------------------- */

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

/* ------------------------------------------------------------------------- */
/* One-instance project construction                                         */
/* ------------------------------------------------------------------------- */

/* Takes ownership of rgba_taken on every path (frees it on failure). */
QwiStatus qwi__project_from_rgba_owned(QwiContext *context, uint32_t width, uint32_t height,
                                       uint8_t *rgba_taken, const QwiSourceInfo *source,
                                       QwiProject **out_project)
{
    QwiState *state = NULL;
    QwiResource *resource = NULL;
    QwiPlacement *placements = NULL;
    QwiProjectObj *project = NULL;
    QwiHandle *handle;

    *out_project = NULL;
    state = qwi__state_new("canvas", width, height);
    if (state == NULL) {
        free(rgba_taken);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the project state");
    }
    if (source != NULL) {
        state->source = *source;
    }
    resource = qwi__resource_new("source", width, height, rgba_taken);
    if (resource == NULL) {
        qwi__state_unref(state);
        free(rgba_taken);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the image resource");
    }
    placements = (QwiPlacement *)calloc(1u, sizeof(*placements));
    if (placements == NULL) {
        qwi__resource_unref(resource);
        qwi__state_unref(state);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the placement list");
    }
    qwi__copy_cstr(placements[0].id, sizeof(placements[0].id), "first");
    placements[0].resource = resource;
    placements[0].x = 0;
    placements[0].y = 0;
    placements[0].order = 0;
    state->placements = placements;
    state->placement_count = 1u;
    placements = NULL;
    resource = NULL; /* both owned by `state` from here on */

    project = (QwiProjectObj *)calloc(1u, sizeof(*project));
    if (project == NULL) {
        qwi__state_unref(state);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the project record");
    }
    project->context = context;
    project->current = state;
    state = NULL;
    project->undo = NULL;
    project->undo_count = 0u;
    project->undo_capacity = 0u;

    handle = qwi__handle_new(context, QWI_HANDLE_PROJECT, project);
    if (handle == NULL) {
        qwi__project_payload_free(project);
        return qwi__last_status();
    }
    *out_project = (QwiProject *)handle;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* qwi_from_rgba                                                             */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_from_rgba(QwiContext *context, uint32_t width, uint32_t height,
                        const uint8_t *rgba, size_t size, QwiProject **out_project)
{
    QwiStatus status;
    size_t required;
    uint8_t *copy;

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
    status = qwi__check_geometry(context, width, height);
    if (status != QWI_OK) {
        return status;
    }
    /* width and height are each <= max_dimension <= 32768 here, so the
     * product cannot overflow size_t even on a 32-bit host. */
    required = (size_t)width * (size_t)height * 4u;
    if (size != required) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "argument.size",
                         "size is %llu bytes but a tight %ux%u RGBA8 raster needs exactly "
                         "%llu bytes (width*height*4, no row padding)",
                         (unsigned long long)size, (unsigned)width, (unsigned)height,
                         (unsigned long long)required);
    }
    copy = (uint8_t *)malloc(required);
    if (copy == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory copying %llu input bytes",
                         (unsigned long long)required);
    }
    memcpy(copy, rgba, required);
    return qwi__project_from_rgba_owned(context, width, height, copy, NULL, out_project);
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
    QwiSourceInfo source;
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
    source.format = (uint32_t)QWI_SOURCE_JPEG;
    source.exif_orientation = info.exif_orientation;
    source.metadata_discarded = info.metadata_discarded;
    return qwi__project_from_rgba_owned(context, info.width, info.height, rgba, &source,
                                        out_project);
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
    QwiSourceInfo source;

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
    source.format = (uint32_t)QWI_SOURCE_PNG;
    source.exif_orientation = 0u;
    source.metadata_discarded = 0u;
    return qwi__project_from_rgba_owned(context, width, height, rgba, &source, out_project);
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
    snapshot = (QwiSnapshotObj *)calloc(1u, sizeof(*snapshot));
    if (snapshot == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the snapshot record");
    }
    snapshot->state = object->current;
    snapshot->context = object->context;
    qwi__state_ref(snapshot->state);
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

static void qwi_fill_instance_info(QwiInstanceInfo *out, const QwiPlacement *placement)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->reserved = 0u;
    qwi__copy_cstr(out->id, sizeof(out->id), placement->id);
    qwi__copy_cstr(out->resource, sizeof(out->resource),
                   placement->resource != NULL ? placement->resource->id : "");
    out->x = placement->x;
    out->y = placement->y;
    out->order = placement->order;
}

QwiStatus qwi_list_instances(const QwiSnapshot *snapshot, QwiInstanceInfo *out_instances,
                             size_t capacity, size_t *out_count)
{
    QwiSnapshotObj *object;
    uint32_t count;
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
    count = object->state->placement_count;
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
        qwi_fill_instance_info(&out_instances[index], &object->state->placements[index]);
    }
    *out_count = (size_t)count;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Undo history and atomic edit commit                                       */
/* ------------------------------------------------------------------------- */

/* Record `previous` for undo.  Takes ownership of the caller's reference only
 * on success.  When the history is full the oldest state is discarded. */
static QwiStatus qwi_undo_push(QwiProjectObj *project, QwiState *previous)
{
    uint32_t depth_limit = (uint32_t)project->context->max_undo_depth;

    if (project->undo_count == project->undo_capacity) {
        if (project->undo_count == depth_limit) {
            /* Discard the oldest entry (index 0); count and capacity stay. */
            qwi__state_unref(project->undo[0]);
            if (project->undo_count > 1u) {
                memmove(project->undo, project->undo + 1,
                        (size_t)(project->undo_count - 1u) * sizeof(QwiState *));
            }
            project->undo[project->undo_count - 1u] = previous;
            return QWI_OK;
        }
        {
            uint32_t new_capacity =
                project->undo_capacity == 0u ? 8u : project->undo_capacity * 2u;
            QwiState **grown;

            if (new_capacity > depth_limit) {
                new_capacity = depth_limit;
            }
            if (new_capacity > project->undo_capacity) {
                grown = (QwiState **)realloc(project->undo,
                                             (size_t)new_capacity * sizeof(QwiState *));
                if (grown == NULL) {
                    return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                     "out of memory growing the undo history to %u entries",
                                     (unsigned)new_capacity);
                }
                project->undo = grown;
                project->undo_capacity = new_capacity;
            }
        }
    }
    project->undo[project->undo_count++] = previous;
    return QWI_OK;
}

/* Atomically publish `next_state` (ownership transferred).  On failure
 * `next_state` is released and the project is unchanged. */
static QwiStatus qwi_commit_edit(QwiProjectObj *project, QwiState *next_state)
{
    QwiState *previous = project->current;
    QwiStatus status = qwi_undo_push(project, previous);

    if (status != QWI_OK) {
        qwi__state_unref(next_state);
        return status;
    }
    project->current = next_state;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Duplicate                                                                 */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_duplicate(QwiProject *project, const char *instance_id, int64_t x, int64_t y,
                        QwiInstanceInfo *out_instance)
{
    QwiProjectObj *object;
    QwiState *current;
    QwiState *next = NULL;
    QwiResource *resource;
    QwiPlacement *grown;
    QwiPlacement *added;
    uint32_t index;
    uint32_t target = UINT32_MAX;
    uint64_t right;
    uint64_t bottom;
    uint32_t new_width;
    uint32_t new_height;
    int64_t max_order;
    char base_id[QWI_ID_MAX];
    QwiStatus status;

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
    current = object->current;
    for (index = 0u; index < current->placement_count; index++) {
        if (strcmp(current->placements[index].id, instance_id) == 0) {
            target = index;
            break;
        }
    }
    if (target == UINT32_MAX) {
        return qwi__fail(QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "instance.not_found",
                         "no instance with id \"%.96s\" exists in the current state",
                         instance_id);
    }
    if (x < 0 || y < 0) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "geometry.negative",
                         "duplicate position must be non-negative (got x=%lld, y=%lld); "
                         "negative coordinates are never clamped",
                         (long long)x, (long long)y);
    }
    resource = current->placements[target].resource;
    if (current->placement_count >= object->context->max_instances) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.instance_count",
                         "cannot add another instance: %u already exist and max_instances is %u",
                         (unsigned)current->placement_count,
                         (unsigned)object->context->max_instances);
    }
    /* x and y are non-negative int64.  Reject any offset that cannot be
     * represented together with the resource extent as a uint64. */
    if ((uint64_t)x > (uint64_t)INT64_MAX - (uint64_t)resource->width ||
        (uint64_t)y > (uint64_t)INT64_MAX - (uint64_t)resource->height) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "geometry.overflow",
                         "duplicate position (%lld, %lld) overflows the supported pixel "
                         "coordinate range",
                         (long long)x, (long long)y);
    }
    right = (uint64_t)x + (uint64_t)resource->width;
    bottom = (uint64_t)y + (uint64_t)resource->height;
    if (right > (uint64_t)object->context->max_dimension ||
        bottom > (uint64_t)object->context->max_dimension) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "duplicate at (%lld, %lld) would extend the canvas to %llux%llu, "
                         "above the configured max_dimension of %u",
                         (long long)x, (long long)y, (unsigned long long)right,
                         (unsigned long long)bottom,
                         (unsigned)object->context->max_dimension);
    }
    new_width = current->width > (uint32_t)right ? current->width : (uint32_t)right;
    new_height = current->height > (uint32_t)bottom ? current->height : (uint32_t)bottom;
    if ((uint64_t)new_width * (uint64_t)new_height > object->context->max_pixels) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                         "duplicate would grow the canvas to %ux%u = %llu pixels, above the "
                         "configured max_pixels of %llu",
                         (unsigned)new_width, (unsigned)new_height,
                         (unsigned long long)((uint64_t)new_width * (uint64_t)new_height),
                         (unsigned long long)object->context->max_pixels);
    }
    max_order = current->placements[current->placement_count - 1u].order;
    if (max_order == INT64_MAX) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "geometry.overflow",
                         "the maximum paint order is already INT64_MAX; cannot append an "
                         "instance after it");
    }

    next = qwi__state_clone(current);
    if (next == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory cloning the project state for duplicate");
    }
    grown = (QwiPlacement *)realloc(
        next->placements, (size_t)(next->placement_count + 1u) * sizeof(QwiPlacement));
    if (grown == NULL) {
        qwi__state_unref(next);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory growing the placement array for duplicate");
    }
    next->placements = grown;
    next->width = new_width;
    next->height = new_height;
    added = &next->placements[next->placement_count];
    memset(added, 0, sizeof(*added));

    /* Contract-visible ids: duplicating "first" yields "second" when free;
     * other sources yield "<id>-copy".  The name is only a project-local
     * string; uniqueness is enforced against every existing id. */
    if (strcmp(instance_id, "first") == 0) {
        qwi__copy_cstr(base_id, sizeof(base_id), "second");
    } else {
        size_t keep = strlen(instance_id);
        if (keep > (size_t)(QWI_ID_MAX - 1) - 5u) {
            keep = (size_t)(QWI_ID_MAX - 1) - 5u;
        }
        memcpy(base_id, instance_id, keep);
        memcpy(base_id + keep, "-copy", 6u);
    }
    qwi__state_unique_id(next, base_id, added->id);
    added->resource = resource;
    qwi__resource_ref(resource);
    added->x = x;
    added->y = y;
    added->order = max_order + 1;
    next->placement_count++;

    status = qwi_commit_edit(object, next);
    if (status != QWI_OK) {
        return status;
    }
    /* `added` now belongs to the populated state; safe to read. */
    if (out_instance != NULL) {
        qwi_fill_instance_info(out_instance, added);
    }
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Grayscale                                                                 */
/* ------------------------------------------------------------------------- */

/*
 * Exact integer sample-space luma rule shared with Quirewise::Pixel's
 * documented GRAY8 conversion:
 *     Y = (77*R + 150*G + 29*B + 128) >> 8
 * R, G and B become Y; A is copied unchanged.  No premultiplication, no
 * colour management, no dithering.
 */
static void qwi_grayscale_rgba(const uint8_t *source, uint8_t *target, size_t pixel_count)
{
    size_t index;

    for (index = 0u; index < pixel_count; index++) {
        const uint8_t *s = source + index * 4u;
        uint8_t *t = target + index * 4u;
        unsigned int red = s[0];
        unsigned int green = s[1];
        unsigned int blue = s[2];
        unsigned int grey = (77u * red + 150u * green + 29u * blue + 128u) >> 8;

        t[0] = (uint8_t)grey;
        t[1] = (uint8_t)grey;
        t[2] = (uint8_t)grey;
        t[3] = s[3];
    }
}

QwiStatus qwi_apply(QwiProject *project, const char *instance_id, QwiOperation operation)
{
    QwiProjectObj *object;
    QwiState *current;
    QwiState *next = NULL;
    QwiResource *source_resource;
    QwiResource *grey_resource = NULL;
    uint8_t *grey_rgba;
    uint32_t index;
    uint32_t target = UINT32_MAX;
    char base_id[QWI_ID_MAX];
    char new_id[QWI_ID_MAX];
    QwiStatus status;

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
    current = object->current;
    for (index = 0u; index < current->placement_count; index++) {
        if (strcmp(current->placements[index].id, instance_id) == 0) {
            target = index;
            break;
        }
    }
    if (target == UINT32_MAX) {
        return qwi__fail(QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "instance.not_found",
                         "no instance with id \"%.96s\" exists in the current state",
                         instance_id);
    }
    source_resource = current->placements[target].resource;
    grey_rgba = (uint8_t *)malloc(source_resource->size);
    if (grey_rgba == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a grayscale resource of %llu bytes",
                         (unsigned long long)source_resource->size);
    }
    qwi_grayscale_rgba(source_resource->rgba, grey_rgba,
                       (size_t)source_resource->width * (size_t)source_resource->height);

    /* Derive a new unique resource id: "<instance>-gray", then -2, ... . */
    {
        static const char suffix[] = "-gray";
        size_t keep = strlen(instance_id);
        if (keep > (size_t)(QWI_ID_MAX - 1) - (sizeof(suffix) - 1u)) {
            keep = (size_t)(QWI_ID_MAX - 1) - (sizeof(suffix) - 1u);
        }
        memcpy(base_id, instance_id, keep);
        memcpy(base_id + keep, suffix, sizeof(suffix));
    }
    qwi__state_unique_id(current, base_id, new_id);
    grey_resource =
        qwi__resource_new(new_id, source_resource->width, source_resource->height, grey_rgba);
    if (grey_resource == NULL) {
        free(grey_rgba);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the grayscale resource record");
    }

    next = qwi__state_clone(current);
    if (next == NULL) {
        qwi__resource_unref(grey_resource);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory cloning the project state for grayscale");
    }
    /* Rebind ONLY the selected placement; every other placement keeps its
     * existing resource reference (and therefore its sharing). */
    qwi__resource_unref(next->placements[target].resource);
    next->placements[target].resource = grey_resource;

    status = qwi_commit_edit(object, next);
    if (status != QWI_OK) {
        return status;
    }
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Undo                                                                      */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_undo(QwiProject *project)
{
    QwiProjectObj *object;

    qwi__error_reset("qwi_undo");
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (object->undo_count == 0u) {
        return qwi__fail(QWI_E_STATE, QWI_ERROR_STATE, "undo.empty",
                         "undo history is empty; the project is at its initial state");
    }
    qwi__state_unref(object->current);
    object->undo_count--;
    object->current = object->undo[object->undo_count];
    object->undo[object->undo_count] = NULL;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* M3 canvas transforms: crop, clockwise right-angle rotate, rational scale  */
/* ------------------------------------------------------------------------- */

typedef struct QwiResourceMapEntry {
    const QwiResource *source;
    QwiResource *created; /* owned reference while the transform is being built */
} QwiResourceMapEntry;

static void qwi_map_cleanup(QwiState *next, QwiResourceMapEntry *map, uint32_t map_count)
{
    uint32_t index;

    if (next != NULL) {
        qwi__state_unref(next);
    }
    if (map != NULL) {
        for (index = 0u; index < map_count; index++) {
            qwi__resource_unref(map[index].created);
        }
        free(map);
    }
}

typedef struct QwiCropEntry {
    const QwiResource *source;
    uint32_t left;
    uint32_t top;
    uint32_t width;
    uint32_t height;
    QwiResource *created; /* owned reference while the transform is being built */
} QwiCropEntry;

static void qwi_crop_cleanup(QwiState *next, QwiCropEntry *entries, uint32_t entry_count)
{
    uint32_t index;

    if (next != NULL) {
        qwi__state_unref(next);
    }
    if (entries != NULL) {
        for (index = 0u; index < entry_count; index++) {
            qwi__resource_unref(entries[index].created);
        }
        free(entries);
    }
}

QwiStatus qwi_crop(QwiProject *project, int64_t x, int64_t y, uint32_t width, uint32_t height)
{
    QwiProjectObj *object;
    QwiState *current;
    QwiState *next = NULL;
    QwiCropEntry *entries = NULL;
    uint32_t entry_count = 0u;
    uint32_t index;
    QwiStatus status;

    qwi__error_reset("qwi_crop");
    object = (QwiProjectObj *)qwi__resolve_handle(project, QWI_HANDLE_PROJECT);
    if (object == NULL) {
        return qwi__last_status();
    }
    current = object->current;
    if (x < 0 || y < 0 || width == 0u || height == 0u) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "crop.region",
                         "crop rectangle origin (%lld, %lld) and size %ux%u must have a "
                         "non-negative origin and positive width and height",
                         (long long)x, (long long)y, (unsigned)width, (unsigned)height);
    }
    if ((uint64_t)x + (uint64_t)width > (uint64_t)current->width ||
        (uint64_t)y + (uint64_t)height > (uint64_t)current->height) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "crop.out_of_bounds",
                         "crop rectangle origin (%lld, %lld) with size %ux%u extends outside "
                         "the %ux%u canvas; out-of-canvas crops are rejected, never clamped",
                         (long long)x, (long long)y, (unsigned)width, (unsigned)height,
                         (unsigned)current->width, (unsigned)current->height);
    }
    status = qwi__check_geometry(object->context, width, height);
    if (status != QWI_OK) {
        return status;
    }

    next = qwi__state_new(current->canvas_id, width, height);
    if (next == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the cropped project state");
    }
    next->source = current->source;
    if (current->placement_count > 0u) {
        next->placements =
            (QwiPlacement *)calloc((size_t)current->placement_count, sizeof(QwiPlacement));
        entries = (QwiCropEntry *)calloc((size_t)current->placement_count, sizeof(QwiCropEntry));
        if (next->placements == NULL || entries == NULL) {
            qwi_crop_cleanup(next, entries, 0u);
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "out of memory allocating placement/clip records for crop");
        }
    }

    for (index = 0u; index < current->placement_count; index++) {
        const QwiPlacement *old = &current->placements[index];
        const QwiResource *resource = old->resource;
        const int64_t px = old->x;
        const int64_t py = old->y;
        const int64_t pw = (int64_t)resource->width;
        const int64_t ph = (int64_t)resource->height;
        int64_t ix0;
        int64_t iy0;
        int64_t ix1;
        int64_t iy1;
        int64_t nx;
        int64_t ny;
        int64_t nw;
        int64_t nh;
        QwiPlacement *placed;
        QwiResource *use = NULL;

        ix0 = px > x ? px : x;
        iy0 = py > y ? py : y;
        ix1 = px + pw < x + (int64_t)width ? px + pw : x + (int64_t)width;
        iy1 = py + ph < y + (int64_t)height ? py + ph : y + (int64_t)height;
        if (ix0 >= ix1 || iy0 >= iy1) {
            continue; /* wholly outside the crop rectangle: dropped */
        }
        nx = ix0 - x;
        ny = iy0 - y;
        nw = ix1 - ix0;
        nh = iy1 - iy0;

        /* Append the placement first so derived resource ids are also checked
         * against this placement's instance id.  It is sorted by order because
         * the old placements are sorted and orders are kept. */
        placed = &next->placements[next->placement_count++];
        memset(placed, 0, sizeof(*placed));
        qwi__copy_cstr(placed->id, sizeof(placed->id), old->id);
        placed->x = nx;
        placed->y = ny;
        placed->order = old->order;

        if (nw == pw && nh == ph) {
            /* Wholly inside: keep the exact same resource object (sharing). */
            qwi__resource_ref((QwiResource *)resource);
            placed->resource = (QwiResource *)resource;
            continue;
        }
        {
            const uint32_t left = (uint32_t)(ix0 - px);
            const uint32_t top = (uint32_t)(iy0 - py);
            const uint32_t w = (uint32_t)nw;
            const uint32_t h = (uint32_t)nh;
            uint32_t search;

            for (search = 0u; search < entry_count; search++) {
                if (entries[search].source == resource && entries[search].left == left &&
                    entries[search].top == top && entries[search].width == w &&
                    entries[search].height == h) {
                    use = entries[search].created;
                    break;
                }
            }
            if (use == NULL) {
                const size_t row_bytes = (size_t)w * 4u;
                const size_t total = row_bytes * (size_t)h;
                uint8_t *pixels = (uint8_t *)malloc(total);
                char suffix[64];
                char base_id[QWI_ID_MAX];
                char new_id[QWI_ID_MAX];
                int written;
                size_t suffix_length;
                size_t keep;
                size_t old_length;
                uint32_t row;

                if (pixels == NULL) {
                    qwi_crop_cleanup(next, entries, entry_count);
                    return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                     "out of memory allocating a %ux%u cropped resource "
                                     "(%llu bytes)",
                                     (unsigned)w, (unsigned)h, (unsigned long long)total);
                }
                for (row = 0u; row < h; row++) {
                    const size_t source_offset =
                        (((size_t)top + (size_t)row) * (size_t)resource->width + (size_t)left) *
                        4u;
                    memcpy(pixels + (size_t)row * row_bytes, resource->rgba + source_offset,
                           row_bytes);
                }
                written = snprintf(suffix, sizeof(suffix), "-crop-%u-%u-%u-%u", (unsigned)left,
                                   (unsigned)top, (unsigned)w, (unsigned)h);
                suffix_length = written > 0 ? (size_t)written : 0u;
                if (written < 0 || suffix_length >= (size_t)(QWI_ID_MAX - 1)) {
                    free(pixels);
                    qwi_crop_cleanup(next, entries, entry_count);
                    return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.invariant",
                                     "derived crop resource id suffix did not fit");
                }
                keep = (size_t)(QWI_ID_MAX - 1) - suffix_length;
                old_length = strlen(resource->id);
                if (old_length < keep) {
                    keep = old_length;
                }
                memcpy(base_id, resource->id, keep);
                memcpy(base_id + keep, suffix, suffix_length + 1u);
                qwi__state_unique_id(next, base_id, new_id);
                use = qwi__resource_new(new_id, w, h, pixels);
                if (use == NULL) {
                    free(pixels);
                    qwi_crop_cleanup(next, entries, entry_count);
                    return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                     "out of memory allocating the cropped resource record");
                }
                entries[entry_count].source = resource;
                entries[entry_count].left = left;
                entries[entry_count].top = top;
                entries[entry_count].width = w;
                entries[entry_count].height = h;
                entries[entry_count].created = use;
                entry_count++;
            }
            qwi__resource_ref(use);
            placed->resource = use;
        }
    }

    status = qwi_commit_edit(object, next);
    qwi_crop_cleanup(NULL, entries, entry_count);
    return status;
}

QwiStatus qwi_rotate(QwiProject *project, uint32_t quarter_turns)
{
    QwiProjectObj *object;
    QwiState *current;
    QwiState *next = NULL;
    QwiResourceMapEntry *map = NULL;
    uint32_t map_count = 0u;
    uint32_t new_width;
    uint32_t new_height;
    uint32_t index;
    QwiStatus status;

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
    current = object->current;
    if (quarter_turns == 2u) {
        new_width = current->width;
        new_height = current->height;
    } else {
        new_width = current->height;
        new_height = current->width;
    }
    status = qwi__check_geometry(object->context, new_width, new_height);
    if (status != QWI_OK) {
        return status;
    }

    next = qwi__state_new(current->canvas_id, new_width, new_height);
    if (next == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the rotated project state");
    }
    next->source = current->source;
    if (current->placement_count > 0u) {
        next->placements =
            (QwiPlacement *)calloc((size_t)current->placement_count, sizeof(QwiPlacement));
        map = (QwiResourceMapEntry *)calloc((size_t)current->placement_count,
                                            sizeof(QwiResourceMapEntry));
        if (next->placements == NULL || map == NULL) {
            qwi_map_cleanup(next, map, 0u);
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "out of memory allocating rotation records");
        }
    }

    for (index = 0u; index < current->placement_count; index++) {
        const QwiPlacement *old = &current->placements[index];
        const QwiResource *resource = old->resource;
        const uint32_t w = resource->width;
        const uint32_t h = resource->height;
        const uint32_t rw = quarter_turns == 2u ? w : h;
        const uint32_t rh = quarter_turns == 2u ? h : w;
        QwiResource *rotated = NULL;
        QwiPlacement *placed;
        uint32_t search;
        uint32_t ny;
        uint32_t nx;

        for (search = 0u; search < map_count; search++) {
            if (map[search].source == resource) {
                rotated = map[search].created;
                break;
            }
        }
        if (rotated == NULL) {
            uint8_t *pixels = (uint8_t *)malloc((size_t)rw * (size_t)rh * 4u);
            if (pixels == NULL) {
                qwi_map_cleanup(next, map, map_count);
                return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                 "out of memory allocating a %ux%u rotated resource",
                                 (unsigned)rw, (unsigned)rh);
            }
            for (ny = 0u; ny < rh; ny++) {
                for (nx = 0u; nx < rw; nx++) {
                    size_t old_index;
                    if (quarter_turns == 1u) {
                        old_index = (size_t)(h - 1u - nx) * (size_t)w + (size_t)ny;
                    } else if (quarter_turns == 2u) {
                        old_index = (size_t)(h - 1u - ny) * (size_t)w + (size_t)(w - 1u - nx);
                    } else {
                        old_index = (size_t)nx * (size_t)w + (size_t)(w - 1u - ny);
                    }
                    memcpy(pixels + ((size_t)ny * (size_t)rw + (size_t)nx) * 4u,
                           resource->rgba + old_index * 4u, 4u);
                }
            }
            rotated = qwi__resource_new(resource->id, rw, rh, pixels);
            if (rotated == NULL) {
                free(pixels);
                qwi_map_cleanup(next, map, map_count);
                return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                 "out of memory allocating the rotated resource record");
            }
            map[map_count].source = resource;
            map[map_count].created = rotated;
            map_count++;
        }
        qwi__resource_ref(rotated);
        placed = &next->placements[next->placement_count++];
        memset(placed, 0, sizeof(*placed));
        qwi__copy_cstr(placed->id, sizeof(placed->id), old->id);
        placed->order = old->order;
        placed->resource = rotated;
        if (quarter_turns == 1u) {
            placed->x = (int64_t)current->height - old->y - (int64_t)h;
            placed->y = old->x;
        } else if (quarter_turns == 2u) {
            placed->x = (int64_t)current->width - old->x - (int64_t)w;
            placed->y = (int64_t)current->height - old->y - (int64_t)h;
        } else {
            placed->x = old->y;
            placed->y = (int64_t)current->width - old->x - (int64_t)w;
        }
    }

    status = qwi_commit_edit(object, next);
    qwi_map_cleanup(NULL, map, map_count);
    return status;
}

static uint64_t qwi_scale_dimension(uint64_t value, uint64_t numerator, uint64_t denominator)
{
    uint64_t scaled = (value * numerator + denominator / 2u) / denominator;

    return scaled == 0u ? 1u : scaled;
}

static uint32_t qwi_scale_sample(uint32_t destination, uint64_t numerator,
                                 uint64_t denominator, uint32_t source_length)
{
    uint64_t source =
        ((uint64_t)(2u * destination + 1u) * denominator) / (UINT64_C(2) * numerator);

    if (source >= (uint64_t)source_length) {
        source = (uint64_t)source_length - 1u;
    }
    return (uint32_t)source;
}

QwiStatus qwi_scale(QwiProject *project, uint32_t numerator, uint32_t denominator)
{
    QwiProjectObj *object;
    QwiState *current;
    QwiState *next = NULL;
    QwiResourceMapEntry *map = NULL;
    uint32_t map_count = 0u;
    const uint64_t num = (uint64_t)numerator;
    const uint64_t den = (uint64_t)denominator;
    uint64_t new_width;
    uint64_t new_height;
    uint32_t index;
    QwiStatus status;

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
    current = object->current;
    new_width = qwi_scale_dimension((uint64_t)current->width, num, den);
    new_height = qwi_scale_dimension((uint64_t)current->height, num, den);
    if (new_width > (uint64_t)object->context->max_dimension ||
        new_height > (uint64_t)object->context->max_dimension) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "scaling %ux%u by %u/%u gives %llux%llu, above the configured "
                         "max_dimension of %u",
                         (unsigned)current->width, (unsigned)current->height,
                         (unsigned)numerator, (unsigned)denominator,
                         (unsigned long long)new_width, (unsigned long long)new_height,
                         (unsigned)object->context->max_dimension);
    }
    if (new_width * new_height > object->context->max_pixels) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                         "scaling %ux%u by %u/%u gives %llux%llu = %llu pixels, above the "
                         "configured max_pixels of %llu",
                         (unsigned)current->width, (unsigned)current->height,
                         (unsigned)numerator, (unsigned)denominator,
                         (unsigned long long)new_width, (unsigned long long)new_height,
                         (unsigned long long)(new_width * new_height),
                         (unsigned long long)object->context->max_pixels);
    }

    next = qwi__state_new(current->canvas_id, (uint32_t)new_width, (uint32_t)new_height);
    if (next == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the scaled project state");
    }
    next->source = current->source;
    if (current->placement_count > 0u) {
        next->placements =
            (QwiPlacement *)calloc((size_t)current->placement_count, sizeof(QwiPlacement));
        map = (QwiResourceMapEntry *)calloc((size_t)current->placement_count,
                                            sizeof(QwiResourceMapEntry));
        if (next->placements == NULL || map == NULL) {
            qwi_map_cleanup(next, map, 0u);
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "out of memory allocating scaling records");
        }
    }

    for (index = 0u; index < current->placement_count; index++) {
        const QwiPlacement *old = &current->placements[index];
        const QwiResource *resource = old->resource;
        QwiResource *scaled = NULL;
        QwiPlacement *placed;
        uint32_t search;
        uint32_t w2;
        uint32_t h2;
        uint64_t nx;
        uint64_t ny;

        for (search = 0u; search < map_count; search++) {
            if (map[search].source == resource) {
                scaled = map[search].created;
                break;
            }
        }
        if (scaled == NULL) {
            uint32_t *xs;
            uint32_t *ys;
            uint8_t *pixels;
            uint32_t dy;
            uint32_t dx;

            w2 = (uint32_t)qwi_scale_dimension((uint64_t)resource->width, num, den);
            h2 = (uint32_t)qwi_scale_dimension((uint64_t)resource->height, num, den);
            if (w2 == 0u || h2 == 0u || (uint64_t)w2 > new_width ||
                (uint64_t)h2 > new_height) {
                qwi_map_cleanup(next, map, map_count);
                return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.invariant",
                                 "scaled resource size %ux%u does not fit the scaled canvas",
                                 (unsigned)w2, (unsigned)h2);
            }
            xs = (uint32_t *)malloc((size_t)w2 * sizeof(uint32_t));
            ys = (uint32_t *)malloc((size_t)h2 * sizeof(uint32_t));
            pixels = (uint8_t *)malloc((size_t)w2 * (size_t)h2 * 4u);
            if (xs == NULL || ys == NULL || pixels == NULL) {
                free(xs);
                free(ys);
                free(pixels);
                qwi_map_cleanup(next, map, map_count);
                return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                 "out of memory allocating a %ux%u scaled resource",
                                 (unsigned)w2, (unsigned)h2);
            }
            for (dx = 0u; dx < w2; dx++) {
                xs[dx] = qwi_scale_sample(dx, num, den, resource->width);
            }
            for (dy = 0u; dy < h2; dy++) {
                ys[dy] = qwi_scale_sample(dy, num, den, resource->height);
            }
            for (dy = 0u; dy < h2; dy++) {
                for (dx = 0u; dx < w2; dx++) {
                    const size_t source_offset =
                        ((size_t)ys[dy] * (size_t)resource->width + (size_t)xs[dx]) * 4u;
                    memcpy(pixels + ((size_t)dy * (size_t)w2 + (size_t)dx) * 4u,
                           resource->rgba + source_offset, 4u);
                }
            }
            free(xs);
            free(ys);
            scaled = qwi__resource_new(resource->id, w2, h2, pixels);
            if (scaled == NULL) {
                free(pixels);
                qwi_map_cleanup(next, map, map_count);
                return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                 "out of memory allocating the scaled resource record");
            }
            map[map_count].source = resource;
            map[map_count].created = scaled;
            map_count++;
        }
        qwi__resource_ref(scaled);
        placed = &next->placements[next->placement_count++];
        memset(placed, 0, sizeof(*placed));
        qwi__copy_cstr(placed->id, sizeof(placed->id), old->id);
        placed->order = old->order;
        placed->resource = scaled;

        nx = ((uint64_t)old->x * num + den / 2u) / den;
        ny = ((uint64_t)old->y * num + den / 2u) / den;
        if (nx + (uint64_t)scaled->width > new_width) {
            nx = new_width - (uint64_t)scaled->width;
        }
        if (ny + (uint64_t)scaled->height > new_height) {
            ny = new_height - (uint64_t)scaled->height;
        }
        placed->x = (int64_t)nx;
        placed->y = (int64_t)ny;
    }

    status = qwi_commit_edit(object, next);
    qwi_map_cleanup(NULL, map, map_count);
    return status;
}
