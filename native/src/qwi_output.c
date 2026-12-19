/*
 * Quirewise Image SDK - rendering, PNG encoding and buffer ownership.
 *
 * qwi_render is a pure pixel copy over the immutable state: instances are
 * visited in ascending order and every covered pixel is replaced byte-for-byte
 * (R,G,B,A) with no blending, filtering, scaling or premultiplication.
 * qwi_encode sends the rendered RGBA8 raster through Quirewise::Image's
 * public pixels encode API to a static 8-bit RGBA PNG.
 */
#include "qwi_internal.h"

#include "quirewise/image/pixels.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Render a validated state into a newly allocated tight RGBA8 buffer. */
static QwiStatus qwi_state_render(const QwiState *state, uint8_t **out_rgba)
{
    size_t total = (size_t)state->width * (size_t)state->height * 4u;
    uint8_t *rgba;
    uint32_t index;

    *out_rgba = NULL;
    rgba = (uint8_t *)calloc(1u, total);
    if (rgba == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a %ux%u RGBA8 render target "
                         "(%llu bytes)",
                         (unsigned)state->width, (unsigned)state->height,
                         (unsigned long long)total);
    }
    for (index = 0u; index < state->placement_count; index++) {
        const QwiPlacement *placement = &state->placements[index];
        const QwiResource *resource = placement->resource;
        uint32_t row;

        /* Defensive invariant check: states are validated when built, but a
         * bug here must never write outside the canvas. */
        if (resource == NULL || placement->x < 0 || placement->y < 0 ||
            (uint64_t)placement->x + (uint64_t)resource->width > (uint64_t)state->width ||
            (uint64_t)placement->y + (uint64_t)resource->height > (uint64_t)state->height) {
            free(rgba);
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.invariant",
                             "instance \"%.64s\" lies outside the canvas while rendering",
                             placement->id);
        }
        for (row = 0u; row < resource->height; row++) {
            size_t target_offset =
                (((size_t)(placement->y + (int64_t)row) * (size_t)state->width) +
                 (size_t)placement->x) *
                4u;
            memcpy(rgba + target_offset,
                   resource->rgba + (size_t)row * (size_t)resource->width * 4u,
                   (size_t)resource->width * 4u);
        }
    }
    *out_rgba = rgba;
    return QWI_OK;
}

QwiStatus qwi_render(const QwiSnapshot *snapshot, QwiBuffer **out_buffer)
{
    QwiSnapshotObj *object;
    QwiState *state;
    uint8_t *rgba = NULL;
    QwiBuffer *buffer;
    QwiStatus status;

    qwi__error_reset("qwi_render");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_render requires a non-NULL out_buffer");
    }
    *out_buffer = NULL;
    object = (QwiSnapshotObj *)qwi__resolve_handle(snapshot, QWI_HANDLE_SNAPSHOT);
    if (object == NULL) {
        return qwi__last_status();
    }
    state = object->state;
    status = qwi_state_render(state, &rgba);
    if (status != QWI_OK) {
        return status;
    }
    buffer = qwi__buffer_new(object->context, rgba, (size_t)state->width * state->height * 4u,
                             (uint32_t)QWI_BUFFER_RGBA8, state->width, state->height, free,
                             rgba);
    if (buffer == NULL) {
        return qwi__last_status();
    }
    *out_buffer = buffer;
    return QWI_OK;
}

QwiStatus qwi_encode(const QwiSnapshot *snapshot, QwiOutputFormat target,
                     QwiBuffer **out_buffer)
{
    QwiSnapshotObj *object;
    QwiState *state;
    uint8_t *rgba = NULL;
    QwImagePixels pixels;
    QwImagePixelsEncodeOptions options;
    QwStatus image_status;
    uint8_t *png = NULL;
    size_t png_size = 0u;
    QwiBuffer *buffer;
    QwiStatus status;

    qwi__error_reset("qwi_encode");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_encode requires a non-NULL out_buffer");
    }
    *out_buffer = NULL;
    if (target != QWI_OUTPUT_PNG && target != QWI_OUTPUT_JPEG) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown encode target value %d (supported: PNG)",
                         (int)target);
    }
    if (target == QWI_OUTPUT_JPEG) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "encode.jpeg.unsupported",
                         "JPEG output is not implemented in ABI 1; the SDK never drops alpha "
                         "or silently substitutes another format — request PNG instead");
    }
    object = (QwiSnapshotObj *)qwi__resolve_handle(snapshot, QWI_HANDLE_SNAPSHOT);
    if (object == NULL) {
        return qwi__last_status();
    }
    state = object->state;
    status = qwi_state_render(state, &rgba);
    if (status != QWI_OK) {
        return status;
    }

    memset(&pixels, 0, sizeof(pixels));
    pixels.pixels = rgba;
    pixels.stride = (size_t)state->width * 4u;
    pixels.size = pixels.stride * (size_t)state->height;
    pixels.width = state->width;
    pixels.height = state->height;
    pixels.format = QWIMAGE_PIXEL_RGBA32;

    qwimage_pixels_encode_options_init(&options);
    options.max_pixels = (size_t)object->context->max_pixels;
    options.max_encoded_bytes = (size_t)object->context->max_encoded_bytes;
    image_status =
        qwimage_pixels_encode_ex(&pixels, QWIMAGE_ENCODE_PNG, &png, &png_size, &options);
    free(rgba);
    rgba = NULL;
    if (image_status != QW_STATUS_OK) {
        qwimage_pixels_buffer_release(png);
        switch (image_status) {
        case QW_STATUS_ERR_OUT_OF_MEMORY:
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "image encoder ran out of memory while encoding PNG");
        case QW_STATUS_ERR_RESOURCE_LIMIT:
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.encoded_bytes",
                             "PNG output exceeds the configured max_encoded_bytes or the "
                             "encoder's pixel limit");
        case QW_STATUS_ERR_UNSUPPORTED:
            return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "encode.unsupported",
                             "image encoder does not support this PNG request");
        case QW_STATUS_ERR_CANCELLED:
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "unexpected cancellation status from the PNG encoder");
        case QW_STATUS_ERR_INVALID_ARGUMENT:
        default:
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "unexpected PNG encoder status %d", (int)image_status);
        }
    }
    if ((uint64_t)png_size > object->context->max_encoded_bytes) {
        qwimage_pixels_buffer_release(png);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.encoded_bytes",
                         "encoded PNG is %llu bytes, above the configured max_encoded_bytes "
                         "of %llu",
                         (unsigned long long)png_size,
                         (unsigned long long)object->context->max_encoded_bytes);
    }
    buffer = qwi__buffer_new(object->context, png, png_size, (uint32_t)QWI_BUFFER_PNG,
                             state->width, state->height, qwimage_pixels_buffer_release, png);
    if (buffer == NULL) {
        return qwi__last_status();
    }
    *out_buffer = buffer;
    return QWI_OK;
}

/* ------------------------------------------------------------------------- */
/* Buffer access                                                             */
/* ------------------------------------------------------------------------- */

const uint8_t *qwi_buffer_data(const QwiBuffer *buffer, size_t *out_size)
{
    QwiBufferObj *object;

    qwi__error_reset("qwi_buffer_data");
    if (out_size != NULL) {
        *out_size = 0u;
    }
    object = (QwiBufferObj *)qwi__resolve_handle(buffer, QWI_HANDLE_BUFFER);
    if (object == NULL) {
        return NULL;
    }
    if (out_size != NULL) {
        *out_size = object->size;
    }
    return object->data;
}

QwiStatus qwi_buffer_info(const QwiBuffer *buffer, QwiBufferInfo *out_info)
{
    QwiBufferObj *object;

    qwi__error_reset("qwi_buffer_info");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_buffer_info requires a non-NULL out_info");
    }
    memset(out_info, 0, sizeof(*out_info));
    object = (QwiBufferObj *)qwi__resolve_handle(buffer, QWI_HANDLE_BUFFER);
    if (object == NULL) {
        return qwi__last_status();
    }
    out_info->struct_size = (uint32_t)sizeof(*out_info);
    out_info->format = object->format;
    out_info->width = object->width;
    out_info->height = object->height;
    out_info->size = (uint64_t)object->size;
    return QWI_OK;
}

void qwi_buffer_release(QwiBuffer *buffer)
{
    qwi__error_reset("qwi_buffer_release");
    qwi__release_handle(buffer, QWI_HANDLE_BUFFER);
}
