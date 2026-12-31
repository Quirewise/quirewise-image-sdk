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

/* Render a validated Image-owned snapshot into a newly allocated tight RGBA8
 * buffer, visiting placements in ascending paint order. */
static QwiStatus qwi_state_render(const QwImageEditSnapshot *snapshot,
                                  uint32_t x, uint32_t y,
                                  uint32_t width, uint32_t height, uint64_t *copied,
                                  uint8_t **out_rgba)
{
    size_t total = (size_t)width * height * 4u;
    uint64_t bytes = 0;
    QwImageEditCanvasInfo info;
    uint8_t *rgba;
    uint32_t index;
    uint32_t count = 0u;

    *out_rgba = NULL;
    if (qwimage_edit_snapshot_info(snapshot, &info) != QW_STATUS_OK ||
        qwimage_edit_snapshot_instance_count(snapshot, &count) !=
            QW_STATUS_OK) {
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot metadata is unavailable while rendering");
    }
    rgba = (uint8_t *)calloc(1u, total);
    if (rgba == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a %ux%u RGBA8 render target "
                         "(%llu bytes)",
                         (unsigned)width, (unsigned)height,
                         (unsigned long long)total);
    }
    for (index = 0u; index < count; index++) {
        QwImageEditInstanceInfo placement;
        QwImagePixels resource;
        uint32_t row;

        if (qwimage_edit_snapshot_instance(snapshot, index, &placement) !=
                QW_STATUS_OK ||
            qwimage_edit_snapshot_instance_raster(snapshot, index,
                                                  &resource) !=
                QW_STATUS_OK ||
            resource.pixels == NULL) {
            free(rgba);
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "snapshot instance data is unavailable while rendering");
        }
        /* Defensive invariant check: states are validated when built, but a
         * bug here must never write outside the canvas. */
        if (placement.x < 0 || placement.y < 0 ||
            (uint64_t)placement.x + (uint64_t)resource.width > (uint64_t)info.width ||
            (uint64_t)placement.y + (uint64_t)resource.height > (uint64_t)info.height) {
            free(rgba);
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.invariant",
                             "instance \"%.64s\" lies outside the canvas while rendering",
                             placement.id);
        }
        uint32_t px = (uint32_t)placement.x, py = (uint32_t)placement.y;
        uint32_t left = px > x ? px : x, top = py > y ? py : y;
        uint32_t right = px + resource.width, bottom = py + resource.height;
        if (right > x + width) right = x + width;
        if (bottom > y + height) bottom = y + height;
        if (right <= left || bottom <= top) continue;
        size_t span = (size_t)(right - left) * 4u;
        for (row = top; row < bottom; row++) {
            memcpy(rgba + ((size_t)(row - y) * width + (left - x)) * 4u,
                   resource.pixels +
                       ((size_t)(row - py) * resource.width + (left - px)) * 4u,
                   span);
        }
        bytes += (uint64_t)span * (bottom - top);
    }
    if (copied) *copied = bytes;
    *out_rgba = rgba;
    return QWI_OK;
}

static QwiStatus render_rect(const QwiSnapshot *snapshot, uint32_t x, uint32_t y,
                             uint32_t width, uint32_t height, uint64_t *copied,
                             QwiBuffer **out_buffer, int full)
{
    uint64_t bytes = 0;
    if (copied) *copied = 0;
    QwiSnapshotObj *object;
    QwImageEditCanvasInfo info;
    uint8_t *rgba = NULL;
    QwiBuffer *buffer;
    QwiStatus status;

    qwi__error_reset(full ? "qwi_render" : "qwi_render_region");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_render requires a non-NULL out_buffer");
    }
    *out_buffer = NULL;
    object = (QwiSnapshotObj *)qwi__resolve_handle(snapshot, QWI_HANDLE_SNAPSHOT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (qwimage_edit_snapshot_info(object->snapshot, &info) !=
        QW_STATUS_OK) {
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot metadata is unavailable while rendering");
    }
    if (full) {
        width = info.width;
        height = info.height;
    }
    if (!width || !height || width > info.width || height > info.height ||
        x > info.width - width || y > info.height - height)
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "render.region",
                         "rectangle outside snapshot");
    status = qwi_state_render(object->snapshot, x, y, width, height, &bytes, &rgba);
    if (status != QWI_OK) {
        return status;
    }
    buffer = qwi__buffer_new(object->context, rgba, (size_t)width * height * 4u,
                             (uint32_t)QWI_BUFFER_RGBA8, width, height, free,
                             rgba);
    if (buffer == NULL) {
        return qwi__last_status();
    }
    *out_buffer = buffer;
    if (copied) *copied = bytes;
    return QWI_OK;
}

QwiStatus qwi_render(const QwiSnapshot *snapshot, QwiBuffer **out_buffer)
{
    return render_rect(snapshot, 0, 0, 0, 0, NULL, out_buffer, 1);
}

QwiStatus qwi_render_region(const QwiSnapshot *snapshot, uint32_t x, uint32_t y,
                            uint32_t width, uint32_t height, uint64_t *copied,
                            QwiBuffer **out_buffer)
{
    return render_rect(snapshot, x, y, width, height, copied, out_buffer, 0);
}

static int qwi_rgba_all_opaque(const uint8_t *rgba, size_t pixel_count, size_t *out_bad_index)
{
    size_t index;

    for (index = 0u; index < pixel_count; index++) {
        if (rgba[index * 4u + 3u] != 255u) {
            if (out_bad_index != NULL) {
                *out_bad_index = index;
            }
            return 0;
        }
    }
    return 1;
}

/*
 * JPEG export: opaque rendered canvases only.  Any alpha != 255 is a
 * fidelity error and nothing is encoded (no drop, flatten or premultiply).
 * RGB24 goes to Image's public pixels encoder; the result is lossy at the
 * codec's built-in quality and carries no EXIF/ICC/XMP/COM metadata.
 */
static QwiStatus qwi_encode_jpeg(QwiSnapshotObj *object, uint32_t width,
                                 uint32_t height, uint8_t *rgba,
                                 QwiBuffer **out_buffer)
{
    const size_t pixel_count = (size_t)width * (size_t)height;
    size_t bad_index = 0u;
    size_t rgb_size;
    uint8_t *rgb;
    size_t index;
    QwImagePixels pixels;
    QwImagePixelsEncodeOptions options;
    QwStatus image_status;
    uint8_t *jpeg = NULL;
    size_t jpeg_size = 0u;
    QwiBuffer *buffer;

    if (!qwi_rgba_all_opaque(rgba, pixel_count, &bad_index)) {
        const uint32_t bad_x = (uint32_t)(bad_index % (size_t)width);
        const uint32_t bad_y = (uint32_t)(bad_index / (size_t)width);
        const uint8_t bad_alpha = rgba[bad_index * 4u + 3u];

        free(rgba);
        return qwi__fail(QWI_E_FIDELITY, QWI_ERROR_FIDELITY_LOSS,
                         "encode.jpeg.alpha_not_opaque",
                         "JPEG export requires every rendered pixel to be opaque (alpha == "
                         "255); pixel (%u, %u) has alpha %u.  Alpha is never dropped, "
                         "flattened onto a background or premultiplied; nothing was encoded",
                         (unsigned)bad_x, (unsigned)bad_y, (unsigned)bad_alpha);
    }
    rgb_size = pixel_count * 3u;
    rgb = (uint8_t *)malloc(rgb_size);
    if (rgb == NULL) {
        free(rgba);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory building %llu RGB24 bytes for JPEG encoding",
                         (unsigned long long)rgb_size);
    }
    for (index = 0u; index < pixel_count; index++) {
        rgb[index * 3u + 0u] = rgba[index * 4u + 0u];
        rgb[index * 3u + 1u] = rgba[index * 4u + 1u];
        rgb[index * 3u + 2u] = rgba[index * 4u + 2u];
    }
    free(rgba);

    memset(&pixels, 0, sizeof(pixels));
    pixels.pixels = rgb;
    pixels.stride = (size_t)width * 3u;
    pixels.size = pixels.stride * (size_t)height;
    pixels.width = width;
    pixels.height = height;
    pixels.format = QWIMAGE_PIXEL_RGB24;

    qwimage_pixels_encode_options_init(&options);
    options.max_pixels = (size_t)object->context->max_pixels;
    options.max_encoded_bytes = (size_t)object->context->max_encoded_bytes;
    image_status =
        qwimage_pixels_encode_ex(&pixels, QWIMAGE_ENCODE_JPEG, &jpeg, &jpeg_size, &options);
    free(rgb);
    if (image_status != QW_STATUS_OK) {
        qwimage_pixels_buffer_release(jpeg);
        switch (image_status) {
        case QW_STATUS_ERR_OUT_OF_MEMORY:
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "image encoder ran out of memory while encoding JPEG");
        case QW_STATUS_ERR_RESOURCE_LIMIT:
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.encoded_bytes",
                             "JPEG output exceeds the configured max_encoded_bytes or the "
                             "encoder's pixel limit");
        case QW_STATUS_ERR_UNSUPPORTED:
            return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "encode.unsupported",
                             "the linked image encoder does not support JPEG output for this "
                             "request (JPEG-capable Image build required)");
        case QW_STATUS_ERR_CANCELLED:
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "unexpected cancellation status from the JPEG encoder");
        case QW_STATUS_ERR_INVALID_ARGUMENT:
        default:
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "unexpected JPEG encoder status %d", (int)image_status);
        }
    }
    if ((uint64_t)jpeg_size > object->context->max_encoded_bytes) {
        qwimage_pixels_buffer_release(jpeg);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.encoded_bytes",
                         "encoded JPEG is %llu bytes, above the configured max_encoded_bytes "
                         "of %llu",
                         (unsigned long long)jpeg_size,
                         (unsigned long long)object->context->max_encoded_bytes);
    }
    buffer = qwi__buffer_new(object->context, jpeg, jpeg_size, (uint32_t)QWI_BUFFER_JPEG,
                             width, height, qwimage_pixels_buffer_release,
                             jpeg);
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
    QwImageEditCanvasInfo info;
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
                         "unknown encode target value %d (supported: PNG, JPEG)",
                         (int)target);
    }
    object = (QwiSnapshotObj *)qwi__resolve_handle(snapshot, QWI_HANDLE_SNAPSHOT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (qwimage_edit_snapshot_info(object->snapshot, &info) !=
        QW_STATUS_OK) {
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot metadata is unavailable while encoding");
    }
    status = qwi_state_render(object->snapshot, 0, 0, info.width, info.height, NULL, &rgba);
    if (status != QWI_OK) {
        return status;
    }
    if (target == QWI_OUTPUT_JPEG) {
        return qwi_encode_jpeg(object, info.width, info.height, rgba, out_buffer);
    }

    memset(&pixels, 0, sizeof(pixels));
    pixels.pixels = rgba;
    pixels.stride = (size_t)info.width * 4u;
    pixels.size = pixels.stride * (size_t)info.height;
    pixels.width = info.width;
    pixels.height = info.height;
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
                             info.width, info.height, qwimage_pixels_buffer_release, png);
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

/* ------------------------------------------------------------------------- */
/* Diagnostics (M3)                                                          */
/* ------------------------------------------------------------------------- */

/* Check whether every pixel of the canvas ends with alpha 255.  Uses a
 * one-byte-per-pixel alpha coverage buffer: uncovered pixels stay 0 and are
 * therefore not opaque.  Returns 0 only when the temporary buffer cannot be
 * allocated. */
static int qwi_state_all_opaque(const QwImageEditSnapshot *snapshot,
                                int *out_opaque)
{
    QwImageEditCanvasInfo info;
    uint32_t count = 0u;
    uint8_t *alpha = NULL;
    uint32_t index;
    size_t position;

    *out_opaque = 0;
    if (qwimage_edit_snapshot_info(snapshot, &info) != QW_STATUS_OK ||
        qwimage_edit_snapshot_instance_count(snapshot, &count) !=
            QW_STATUS_OK) {
        return 0;
    }
    {
        const size_t pixel_count =
            (size_t)info.width * (size_t)info.height;
        alpha = (uint8_t *)calloc(1u, pixel_count);
    }
    if (alpha == NULL) {
        return 0;
    }
    for (index = 0u; index < count; index++) {
        QwImageEditInstanceInfo placement;
        QwImagePixels resource;
        uint32_t row;
        uint32_t column;

        if (qwimage_edit_snapshot_instance(snapshot, index, &placement) !=
                QW_STATUS_OK ||
            qwimage_edit_snapshot_instance_raster(snapshot, index,
                                                  &resource) !=
                QW_STATUS_OK) {
            free(alpha);
            return 0;
        }
        if (resource.pixels == NULL || placement.x < 0 || placement.y < 0 ||
            (uint64_t)placement.x + (uint64_t)resource.width > (uint64_t)info.width ||
            (uint64_t)placement.y + (uint64_t)resource.height > (uint64_t)info.height) {
            continue; /* defensive: validated states never reach this */
        }
        for (row = 0u; row < resource.height; row++) {
            const uint8_t *source =
                resource.pixels + (size_t)row * (size_t)resource.width * 4u + 3u;
            uint8_t *target =
                alpha + (size_t)(placement.y + (int64_t)row) * (size_t)info.width +
                (size_t)placement.x;
            for (column = 0u; column < resource.width; column++) {
                target[column] = source[(size_t)column * 4u];
            }
        }
    }
    *out_opaque = 1;
    {
        const size_t pixel_count =
            (size_t)info.width * (size_t)info.height;
    for (position = 0u; position < pixel_count; position++) {
        if (alpha[position] != 255u) {
            *out_opaque = 0;
            break;
        }
    }
    }
    free(alpha);
    return 1;
}

QwiStatus qwi_snapshot_diagnostics(const QwiSnapshot *snapshot,
                                   QwiSnapshotDiagnostics *out_info)
{
    QwiSnapshotObj *object;
    QwImageEditCanvasInfo info;
    int opaque = 0;
    uint32_t flags = 0u;

    qwi__error_reset("qwi_snapshot_diagnostics");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_snapshot_diagnostics requires a non-NULL out_info");
    }
    memset(out_info, 0, sizeof(*out_info));
    object = (QwiSnapshotObj *)qwi__resolve_handle(snapshot, QWI_HANDLE_SNAPSHOT);
    if (object == NULL) {
        return qwi__last_status();
    }
    if (qwimage_edit_snapshot_info(object->snapshot, &info) !=
        QW_STATUS_OK) {
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot metadata is unavailable for diagnostics");
    }
    if (!qwi_state_all_opaque(object->snapshot, &opaque)) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the opacity check buffer for %ux%u "
                         "diagnostics",
                         (unsigned)info.width, (unsigned)info.height);
    }
    if (info.source_format == (uint32_t)QWI_SOURCE_JPEG) {
        flags |= QWI_SNAPSHOT_INFO_LOSSY_SOURCE;
    }
    if (info.exif_orientation >= 2u && info.exif_orientation <= 8u) {
        flags |= QWI_SNAPSHOT_INFO_EXIF_ORIENTATION;
    }
    if (info.metadata_discarded != 0u) {
        flags |= QWI_SNAPSHOT_INFO_METADATA_DISCARDED;
    }
    if (opaque) {
        flags |= QWI_SNAPSHOT_INFO_OPAQUE;
    }
    out_info->struct_size = (uint32_t)sizeof(*out_info);
    out_info->flags = flags;
    out_info->source_format = info.source_format;
    out_info->exif_orientation = info.exif_orientation;
    return QWI_OK;
}

QwiStatus qwi_encode_diagnostics(QwiOutputFormat target, QwiEncodeDiagnostics *out_info)
{
    qwi__error_reset("qwi_encode_diagnostics");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_encode_diagnostics requires a non-NULL out_info");
    }
    memset(out_info, 0, sizeof(*out_info));
    switch (target) {
    case QWI_OUTPUT_PNG:
        out_info->format = (uint32_t)QWI_OUTPUT_PNG;
        out_info->flags = QWI_ENCODE_INFO_METADATA_FREE | QWI_ENCODE_INFO_ORIENTATION_IGNORED;
        break;
    case QWI_OUTPUT_JPEG:
        out_info->format = (uint32_t)QWI_OUTPUT_JPEG;
        out_info->flags = QWI_ENCODE_INFO_LOSSY | QWI_ENCODE_INFO_REQUIRES_OPAQUE |
                          QWI_ENCODE_INFO_METADATA_FREE | QWI_ENCODE_INFO_ORIENTATION_IGNORED;
        break;
    default:
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown encode target value %d (supported: PNG, JPEG)",
                         (int)target);
    }
    out_info->struct_size = (uint32_t)sizeof(*out_info);
    out_info->reserved = 0u;
    return QWI_OK;
}
