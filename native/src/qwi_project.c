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
                                       uint8_t *rgba_taken, QwiProject **out_project)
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
    return qwi__project_from_rgba_owned(context, width, height, copy, out_project);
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

/* Expand the Image decoder result into a tight straight RGBA8 buffer. */
static QwiStatus qwi_png_expand(const QwImagePixels *pixels, uint32_t width, uint32_t height,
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
                         "data is NULL; pass the encoded PNG bytes and their length");
    }
    if (size == 0u) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "input.empty",
                         "PNG input is empty");
    }
    if ((uint64_t)size > context->max_encoded_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "input.too_large",
                         "PNG input is %llu bytes, above the configured max_encoded_bytes "
                         "of %llu",
                         (unsigned long long)size,
                         (unsigned long long)context->max_encoded_bytes);
    }
    signature_bytes = size < 8u ? size : 8u;
    if (memcmp(data, qwi_png_signature, signature_bytes) != 0) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "png.signature",
                         "input is not a PNG (bad signature); qwi_open_bytes accepts static "
                         "PNG only — use qwi_open_ir for QWIR/QWB project bytes");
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
    status = qwi_png_expand(&pixels, width, height, &rgba);
    qwimage_pixels_release(&pixels);
    if (status != QWI_OK) {
        return status;
    }
    return qwi__project_from_rgba_owned(context, width, height, rgba, out_project);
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
