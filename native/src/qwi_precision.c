/* Quirewise Image SDK: 16-bit native raster, lossless 16-bit edit session,
 * legacy down-conversion report, metadata/colour and APNG write.  Wraps the
 * additive Image headers (precision.h, metadata.h, apng_write.h); PNG format
 * rules and Image session semantics stay in those libraries. */
#include "qwi_internal.h"

#include "quirewise/image/apng_write.h"
#include "quirewise/image/metadata.h"
#include "quirewise/image/pixels.h"
#include "quirewise/image/precision.h"
#include "quirewise/image_sdk/qwi_precision.h"

#include <stdlib.h>
#include <string.h>

struct QwiPixels16Edit {
    QwImagePixels16Edit *impl;
    QwiContext *context;
};

struct QwiMetadata {
    QwImageMetadata *impl;
    QwiContext *context;
};

static QwiStatus qwi_precision_map(QwStatus status, const char *what)
{
    switch (status) {
    case QW_STATUS_OK:
        return QWI_OK;
    case QW_STATUS_ERR_INVALID_ARGUMENT:
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.invalid", "%s: invalid argument", what);
    case QW_STATUS_ERR_OUT_OF_MEMORY:
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "%s: out of memory", what);
    case QW_STATUS_ERR_RESOURCE_LIMIT:
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.resource",
                         "%s: resource limit exceeded", what);
    case QW_STATUS_ERR_UNSUPPORTED:
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED,
                         "format.unsupported", "%s: unsupported input or operation",
                         what);
    case QW_STATUS_ERR_FORMAT:
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "format.malformed",
                         "%s: malformed input", what);
    default:
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "%s: unexpected image status %d", what, (int)status);
    }
}

static QwiStatus qwi_precision_geometry(QwiContext *context, uint32_t width,
                                        uint32_t height)
{
    if (width == 0u || height == 0u) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE,
                         "geometry.dimension",
                         "width and height must be positive (got %ux%u)",
                         (unsigned)width, (unsigned)height);
    }
    if (width > context->max_dimension || height > context->max_dimension) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                         "%ux%u exceeds the configured max_dimension of %u",
                         (unsigned)width, (unsigned)height,
                         (unsigned)context->max_dimension);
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

static QwiStatus qwi_png_buffer_new(QwiContext *context, uint8_t *data,
                                    size_t size, uint32_t width, uint32_t height,
                                    QwiBuffer **out_buffer)
{
    QwiBuffer *buffer;
    if ((uint64_t)size > context->max_encoded_bytes) {
        qwimage_pixels_buffer_release(data);
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.encoded_bytes",
                         "encoded PNG is %llu bytes, above max_encoded_bytes %llu",
                         (unsigned long long)size,
                         (unsigned long long)context->max_encoded_bytes);
    }
    buffer = qwi__buffer_new(context, data, size, (uint32_t)QWI_BUFFER_PNG, width,
                             height, qwimage_pixels_buffer_release, data);
    if (buffer == NULL) return qwi__last_status();
    *out_buffer = buffer;
    return QWI_OK;
}

/* ---- 16-bit raster ------------------------------------------------------ */

void qwi_pixels16_release(QwiPixels16 *pixels)
{
    if (pixels == NULL) return;
    free(pixels->samples);
    memset(pixels, 0, sizeof(*pixels));
}

int qwi_pixels16_probe(const void *data, size_t size)
{
    return qwimage_pixels16_probe(data, size);
}

QwiStatus qwi_pixels16_decode(QwiContext *context, const void *data, size_t size,
                              QwiPixels16 *out_pixels)
{
    QwImagePixels16DecodeOptions options;
    QwImagePixels16 image;
    QwStatus status;
    QwiStatus limit;
    uint64_t max_samples;

    qwi__error_reset("qwi_pixels16_decode");
    if (out_pixels == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_pixels16_decode requires out_pixels");
    }
    memset(out_pixels, 0, sizeof(*out_pixels));
    if (context == NULL || data == NULL || size == 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "context, data and size are required");
    }
    memset(&image, 0, sizeof(image));
    qwimage_pixels16_decode_options_init(&options);
    options.max_width = context->max_dimension;
    options.max_height = context->max_dimension;
    max_samples = context->max_pixels * 4u;
    options.max_samples = max_samples > (uint64_t)SIZE_MAX ? SIZE_MAX : (size_t)max_samples;
    status = qwimage_pixels16_decode_ex(data, size, &options, &image);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "16-bit PNG decode");
    }
    limit = qwi_precision_geometry(context, image.width, image.height);
    if (limit != QWI_OK) {
        qwimage_pixels16_release(&image);
        return limit;
    }
    out_pixels->samples = image.samples;
    out_pixels->count = image.count;
    out_pixels->stride = image.stride;
    out_pixels->width = image.width;
    out_pixels->height = image.height;
    out_pixels->format = (uint32_t)image.format;
    return QWI_OK;
}

QwiStatus qwi_pixels16_encode(QwiContext *context, const QwiPixels16 *pixels,
                              QwiBuffer **out_buffer)
{
    QwImagePixels16 image;
    uint8_t *png = NULL;
    size_t png_size = 0u;
    QwStatus status;
    QwiStatus limit;

    qwi__error_reset("qwi_pixels16_encode");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_pixels16_encode requires out_buffer");
    }
    *out_buffer = NULL;
    if (context == NULL || pixels == NULL || pixels->samples == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "context and pixels are required");
    }
    limit = qwi_precision_geometry(context, pixels->width, pixels->height);
    if (limit != QWI_OK) return limit;
    memset(&image, 0, sizeof(image));
    image.samples = pixels->samples;
    image.count = pixels->count;
    image.stride = pixels->stride;
    image.width = pixels->width;
    image.height = pixels->height;
    image.format = (QwImagePixels16Format)pixels->format;
    status = qwimage_pixels16_encode(&image, "png", &png, &png_size);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "16-bit PNG encode");
    }
    return qwi_png_buffer_new(context, png, png_size, pixels->width, pixels->height,
                              out_buffer);
}

/* ---- lossless 16-bit edit session --------------------------------------- */

QwiStatus qwi_pixels16_edit_create(QwiContext *context, const void *png,
                                   size_t size, QwiPixels16Edit **out_edit)
{
    QwImagePixels16Edit *impl = NULL;
    QwImagePixels16EditInfo info;
    QwStatus status;
    QwiStatus limit;
    QwiPixels16Edit *edit;

    qwi__error_reset("qwi_pixels16_edit_create");
    if (out_edit == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_pixels16_edit_create requires out_edit");
    }
    *out_edit = NULL;
    if (context == NULL || png == NULL || size == 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "context, png and size are required");
    }
    if ((uint64_t)size > context->max_encoded_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.encoded_bytes",
                         "PNG input is %llu bytes, above max_encoded_bytes %llu",
                         (unsigned long long)size,
                         (unsigned long long)context->max_encoded_bytes);
    }
    status = qwimage_pixels16_edit_create_from_png(png, size, &impl);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "16-bit PNG edit session");
    }
    memset(&info, 0, sizeof(info));
    status = qwimage_pixels16_edit_info(impl, &info);
    if (status != QW_STATUS_OK) {
        qwimage_pixels16_edit_release(impl);
        return qwi_precision_map(status, "16-bit edit info");
    }
    limit = qwi_precision_geometry(context, info.width, info.height);
    if (limit != QWI_OK) {
        qwimage_pixels16_edit_release(impl);
        return limit;
    }
    edit = (QwiPixels16Edit *)calloc(1u, sizeof(*edit));
    if (edit == NULL) {
        qwimage_pixels16_edit_release(impl);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "edit handle allocation failed");
    }
    edit->impl = impl;
    edit->context = context;
    *out_edit = edit;
    return QWI_OK;
}

QwiStatus qwi_pixels16_edit_rotate(QwiPixels16Edit *edit, uint32_t quarter_turns)
{
    qwi__error_reset("qwi_pixels16_edit_rotate");
    if (edit == NULL || edit->impl == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "edit handle is NULL or released");
    }
    return qwi_precision_map(qwimage_pixels16_edit_rotate(edit->impl, quarter_turns),
                             "16-bit rotate");
}

QwiStatus qwi_pixels16_edit_crop(QwiPixels16Edit *edit, uint32_t x, uint32_t y,
                                 uint32_t width, uint32_t height)
{
    qwi__error_reset("qwi_pixels16_edit_crop");
    if (edit == NULL || edit->impl == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "edit handle is NULL or released");
    }
    return qwi_precision_map(
        qwimage_pixels16_edit_crop(edit->impl, x, y, width, height),
        "16-bit crop");
}

QwiStatus qwi_pixels16_edit_undo(QwiPixels16Edit *edit)
{
    qwi__error_reset("qwi_pixels16_edit_undo");
    if (edit == NULL || edit->impl == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "edit handle is NULL or released");
    }
    return qwi_precision_map(qwimage_pixels16_edit_undo(edit->impl), "16-bit undo");
}

QwiStatus qwi_pixels16_edit_info(const QwiPixels16Edit *edit,
                                 QwiPixels16EditInfo *out_info)
{
    QwImagePixels16EditInfo info;
    QwStatus status;
    qwi__error_reset("qwi_pixels16_edit_info");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_pixels16_edit_info requires out_info");
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->struct_size = sizeof(*out_info);
    if (edit == NULL || edit->impl == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "edit handle is NULL or released");
    }
    memset(&info, 0, sizeof(info));
    status = qwimage_pixels16_edit_info(edit->impl, &info);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "edit info");
    }
    out_info->width = info.width;
    out_info->height = info.height;
    out_info->format = (uint32_t)info.format;
    out_info->snapshot_count = info.snapshot_count;
    out_info->current_id = info.current_id;
    out_info->can_undo = info.can_undo;
    out_info->has_original = info.has_original;
    return QWI_OK;
}

QwiStatus qwi_pixels16_edit_original_png(QwiPixels16Edit *edit,
                                         QwiBuffer **out_buffer)
{
    void *data = NULL;
    size_t size = 0u;
    QwStatus status;
    qwi__error_reset("qwi_pixels16_edit_original_png");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null",
                         "qwi_pixels16_edit_original_png requires out_buffer");
    }
    *out_buffer = NULL;
    if (edit == NULL || edit->impl == NULL || edit->context == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "edit handle is NULL or released");
    }
    status = qwimage_pixels16_edit_original_png_copy(edit->impl, &data, &size);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "original PNG copy");
    }
    return qwi_png_buffer_new(edit->context, (uint8_t *)data, size, 0u, 0u,
                              out_buffer);
}

QwiStatus qwi_pixels16_edit_encode(QwiPixels16Edit *edit, QwiBuffer **out_buffer)
{
    uint8_t *png = NULL;
    size_t png_size = 0u;
    QwStatus status;
    QwImagePixels16EditInfo info;
    qwi__error_reset("qwi_pixels16_edit_encode");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_pixels16_edit_encode requires out_buffer");
    }
    *out_buffer = NULL;
    if (edit == NULL || edit->impl == NULL || edit->context == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "edit handle is NULL or released");
    }
    status = qwimage_pixels16_edit_encode_png(edit->impl, &png, &png_size);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "16-bit PNG encode");
    }
    memset(&info, 0, sizeof(info));
    status = qwimage_pixels16_edit_info(edit->impl, &info);
    if (status != QW_STATUS_OK) {
        qwimage_pixels_buffer_release(png);
        return qwi_precision_map(status, "edit info");
    }
    return qwi_png_buffer_new(edit->context, png, png_size, info.width, info.height,
                              out_buffer);
}

void qwi_pixels16_edit_release(QwiPixels16Edit *edit)
{
    if (edit == NULL) return;
    if (edit->impl != NULL) qwimage_pixels16_edit_release(edit->impl);
    free(edit);
}

/* ---- explicit down-conversion report for the legacy 8-bit decode ------- */

QwiStatus qwi_decode_loss(QwiContext *context, const void *data, size_t size,
                          QwiBuffer **out_rgba, QwiDecodeLoss *out_loss)
{
    QwImagePixels image;
    QwImagePixelsDecodeLoss loss;
    QwStatus status;
    QwiStatus limit;
    uint8_t *rgba = NULL;
    size_t pixels_count;
    size_t i;

    qwi__error_reset("qwi_decode_loss");
    if (out_rgba == NULL || out_loss == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_decode_loss requires out_rgba and out_loss");
    }
    *out_rgba = NULL;
    memset(out_loss, 0, sizeof(*out_loss));
    out_loss->struct_size = sizeof(*out_loss);
    if (context == NULL || data == NULL || size == 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "context, data and size are required");
    }
    memset(&image, 0, sizeof(image));
    memset(&loss, 0, sizeof(loss));
    status = qwimage_pixels_decode_loss(data, size, &image, &loss);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "legacy decode with loss report");
    }
    limit = qwi_precision_geometry(context, image.width, image.height);
    if (limit != QWI_OK) {
        qwimage_pixels_release(&image);
        return limit;
    }
    pixels_count = (size_t)image.width * (size_t)image.height;
    {
        uint32_t image_width = image.width;
        uint32_t image_height = image.height;
        rgba = (uint8_t *)malloc(pixels_count * 4u);
        if (rgba == NULL) {
            qwimage_pixels_release(&image);
            return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                             "RGBA8 expansion allocation failed");
        }
        for (i = 0; i < pixels_count; ++i) {
            if (image.format == QWIMAGE_PIXEL_GRAY8) {
                uint8_t v = image.pixels[i];
                rgba[i * 4u + 0u] = v;
                rgba[i * 4u + 1u] = v;
                rgba[i * 4u + 2u] = v;
                rgba[i * 4u + 3u] = 255u;
            } else if (image.format == QWIMAGE_PIXEL_RGB24) {
                rgba[i * 4u + 0u] = image.pixels[i * 3u + 0u];
                rgba[i * 4u + 1u] = image.pixels[i * 3u + 1u];
                rgba[i * 4u + 2u] = image.pixels[i * 3u + 2u];
                rgba[i * 4u + 3u] = 255u;
            } else {
                memcpy(rgba + i * 4u, image.pixels + i * 4u, 4u);
            }
        }
        qwimage_pixels_release(&image);
        out_loss->source_width = loss.source_width;
        out_loss->source_height = loss.source_height;
        out_loss->source_bit_depth = loss.source_bit_depth;
        out_loss->source_color_type = loss.source_color_type;
        out_loss->downconverted_16_to_8 = loss.downconverted_16_to_8;
        out_loss->metadata_not_exposed = loss.metadata_not_exposed;
        {
            QwiBuffer *buffer = qwi__buffer_new(
                context, rgba, pixels_count * 4u, (uint32_t)QWI_BUFFER_RGBA8,
                image_width, image_height, free, rgba);
            if (buffer == NULL) return qwi__last_status();
            *out_rgba = buffer;
        }
    }
    return QWI_OK;
}

/* ---- metadata and colour ------------------------------------------------ */

QwiStatus qwi_metadata_open(QwiContext *context, const void *data, size_t size,
                            QwiMetadata **out_metadata)
{
    QwImageMetadata *impl = NULL;
    QwStatus status;
    QwiMetadata *meta;

    qwi__error_reset("qwi_metadata_open");
    if (out_metadata == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_metadata_open requires out_metadata");
    }
    *out_metadata = NULL;
    if (context == NULL || data == NULL || size == 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "context, data and size are required");
    }
    status = qwimage_metadata_open(data, size, &impl);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "metadata open");
    }
    meta = (QwiMetadata *)calloc(1u, sizeof(*meta));
    if (meta == NULL) {
        qwimage_metadata_close(impl);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "metadata handle allocation failed");
    }
    meta->impl = impl;
    meta->context = context;
    *out_metadata = meta;
    return QWI_OK;
}

QwiStatus qwi_metadata_info(const QwiMetadata *metadata, QwiMetadataInfo *out_info)
{
    QwImageMetadataInfo info;
    QwStatus status;
    qwi__error_reset("qwi_metadata_info");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_metadata_info requires out_info");
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->struct_size = sizeof(*out_info);
    if (metadata == NULL || metadata->impl == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "metadata handle is NULL or released");
    }
    memset(&info, 0, sizeof(info));
    status = qwimage_metadata_info(metadata->impl, &info);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "metadata info");
    }
    out_info->width = info.width;
    out_info->height = info.height;
    out_info->present_mask = info.present_mask;
    out_info->bit_depth = info.bit_depth;
    out_info->color_type = info.color_type;
    out_info->has_gama = info.has_gama;
    out_info->has_chrm = info.has_chrm;
    out_info->has_srgb = info.has_srgb;
    out_info->has_cicp = info.has_cicp;
    out_info->has_sbit = info.has_sbit;
    out_info->has_iccp = info.has_iccp;
    out_info->has_mdcv = info.has_mdcv;
    out_info->has_clli = info.has_clli;
    out_info->gama = info.gama;
    out_info->iccp_profile_size = (uint32_t)info.iccp_profile_size;
    memcpy(out_info->iccp_name, info.iccp_name, sizeof(out_info->iccp_name));
    return QWI_OK;
}

QwiStatus qwi_metadata_icc_profile(const QwiMetadata *metadata,
                                   QwiBuffer **out_profile)
{
    const uint8_t *profile = NULL;
    size_t profile_size = 0u;
    QwStatus status;
    uint8_t *copy;
    QwiBuffer *buffer;
    qwi__error_reset("qwi_metadata_icc_profile");
    if (out_profile == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_metadata_icc_profile requires out_profile");
    }
    *out_profile = NULL;
    if (metadata == NULL || metadata->impl == NULL || metadata->context == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "metadata handle is NULL or released");
    }
    status = qwimage_metadata_icc_profile(metadata->impl, &profile, &profile_size);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "metadata ICC profile");
    }
    copy = (uint8_t *)malloc(profile_size ? profile_size : 1u);
    if (copy == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "ICC profile copy allocation failed");
    }
    if (profile_size != 0u) memcpy(copy, profile, profile_size);
    buffer = qwi__buffer_new(metadata->context, copy, profile_size,
                             (uint32_t)QWI_BUFFER_ICC, 0u, 0u, free, copy);
    if (buffer == NULL) return qwi__last_status();
    *out_profile = buffer;
    return QWI_OK;
}

QwiStatus qwi_metadata_remove(QwiMetadata *metadata, uint32_t remove_mask,
                              uint32_t allow_loss_mask, uint32_t *out_removed)
{
    QwStatus status;
    qwi__error_reset("qwi_metadata_remove");
    if (out_removed == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_metadata_remove requires out_removed");
    }
    *out_removed = 0u;
    if (metadata == NULL || metadata->impl == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "metadata handle is NULL or released");
    }
    status = qwimage_metadata_remove(metadata->impl, remove_mask, allow_loss_mask,
                                     out_removed);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "metadata remove (loss authorization)");
    }
    return QWI_OK;
}

QwiStatus qwi_metadata_embed(QwiContext *context, const void *png,
                             size_t png_size, const QwiMetadata *metadata,
                             uint32_t flags, QwiBuffer **out_buffer)
{
    size_t bound;
    uint8_t *out;
    size_t out_size = 0u;
    QwStatus status;
    qwi__error_reset("qwi_metadata_embed");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_metadata_embed requires out_buffer");
    }
    *out_buffer = NULL;
    if (context == NULL || png == NULL || png_size == 0u || metadata == NULL ||
        metadata->impl == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "context, png and metadata are required");
    }
    bound = qwimage_metadata_embed_bound(png_size, metadata->impl, flags);
    if (bound == 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "metadata.embed_bound",
                         "metadata chunks cannot be embedded (unsafe chunks without the "
                         "explicit flag, invalid metadata or size overflow)");
    }
    if ((uint64_t)bound > context->max_encoded_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.encoded_bytes",
                         "metadata-embedded PNG is %llu bytes, above max_encoded_bytes %llu",
                         (unsigned long long)bound,
                         (unsigned long long)context->max_encoded_bytes);
    }
    out = (uint8_t *)malloc(bound);
    if (out == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "metadata embed allocation failed");
    }
    status = qwimage_metadata_embed((const uint8_t *)png, png_size, metadata->impl,
                                    flags, out, bound, &out_size);
    if (status != QW_STATUS_OK) {
        free(out);
        return qwi_precision_map(status, "metadata embed");
    }
    return qwi_png_buffer_new(context, out, out_size, 0u, 0u, out_buffer);
}

void qwi_metadata_release(QwiMetadata *metadata)
{
    if (metadata == NULL) return;
    if (metadata->impl != NULL) qwimage_metadata_close(metadata->impl);
    free(metadata);
}

/* ---- APNG write --------------------------------------------------------- */

QwiStatus qwi_apng_encode(QwiContext *context, const QwiApngSpec *spec,
                          QwiBuffer **out_buffer)
{
    QwImageApngOptions options;
    QwImageApngFrame *frames = NULL;
    uint8_t *apng = NULL;
    size_t apng_size = 0u;
    size_t i;
    QwStatus status;
    QwiStatus limit;

    qwi__error_reset("qwi_apng_encode");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "qwi_apng_encode requires out_buffer");
    }
    *out_buffer = NULL;
    if (context == NULL || spec == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "context and spec are required");
    }
    if (spec->struct_size != 0u && spec->struct_size != sizeof(*spec)) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.struct_size", "spec struct_size mismatch");
    }
    if (spec->frames == NULL || spec->frame_count == 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                         "argument.null", "spec requires at least one frame");
    }
    if (spec->frame_count > (size_t)QWIMAGE_APNG_MAX_FRAMES) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.frames",
                         "frame_count exceeds the encoder ceiling");
    }
    limit = qwi_precision_geometry(context, spec->width, spec->height);
    if (limit != QWI_OK) return limit;
    frames = (QwImageApngFrame *)calloc(spec->frame_count, sizeof(*frames));
    if (frames == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "APNG frame table allocation failed");
    }
    for (i = 0; i < spec->frame_count; ++i) {
        frames[i].width = spec->frames[i].width;
        frames[i].height = spec->frames[i].height;
        frames[i].x_offset = spec->frames[i].x_offset;
        frames[i].y_offset = spec->frames[i].y_offset;
        frames[i].delay_num = (uint16_t)spec->frames[i].delay_num;
        frames[i].delay_den = (uint16_t)spec->frames[i].delay_den;
        frames[i].dispose_op = (uint8_t)spec->frames[i].dispose_op;
        frames[i].blend_op = (uint8_t)spec->frames[i].blend_op;
        frames[i].samples = spec->frames[i].samples;
        frames[i].samples_size = spec->frames[i].samples_size;
        if (spec->frames[i].samples == NULL || spec->frames[i].samples_size == 0u) {
            free(frames);
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                             "argument.null", "frame %u has no samples",
                             (unsigned)i);
        }
    }
    qwimage_apng_options_init(&options);
    options.width = spec->width;
    options.height = spec->height;
    options.loop_count = spec->loop_count;
    options.color_type = (uint8_t)spec->color_type;
    options.bit_depth = (uint8_t)spec->bit_depth;
    options.default_image_in_animation = (uint8_t)spec->default_image_in_animation;
    options.has_transparency = (uint8_t)spec->has_transparency;
    options.default_samples = spec->default_samples;
    options.default_samples_size = spec->default_samples_size;
    options.frames = frames;
    options.frame_count = spec->frame_count;
    options.max_fdat_payload = spec->max_fdat_payload;
    options.transparent_gray = (uint16_t)spec->transparent_gray;
    options.transparent_rgb[0] = (uint16_t)spec->transparent_rgb[0];
    options.transparent_rgb[1] = (uint16_t)spec->transparent_rgb[1];
    options.transparent_rgb[2] = (uint16_t)spec->transparent_rgb[2];
    status = qwimage_apng_encode_alloc(&options, &apng, &apng_size);
    free(frames);
    if (status != QW_STATUS_OK) {
        return qwi_precision_map(status, "APNG encode");
    }
    return qwi_png_buffer_new(context, apng, apng_size, spec->width, spec->height,
                              out_buffer);
}
