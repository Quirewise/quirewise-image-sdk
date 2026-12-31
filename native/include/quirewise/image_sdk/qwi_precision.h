#ifndef QUIREWISE_IMAGE_SDK_QWI_PRECISION_H
#define QUIREWISE_IMAGE_SDK_QWI_PRECISION_H

/*
 * Quirewise Image SDK precision, metadata and APNG write surface.
 *
 * Additive to qwi.h: 16-bit native raster (host-endian uint16_t samples
 * through the Image library, never rounded), a lossless 16-bit edit session
 * (quarter-turn rotate, crop, undo, retained original PNG), an explicit
 * down-conversion report for the legacy 8-bit decode, PNG metadata/colour
 * read/remove/embed, and APNG writing (8-bit and 16-bit) with Image
 * scheduling and PNG-owned format rules.
 *
 * Error reporting follows qwi.h: every fallible entry point resets the
 * calling thread's error record and returns QWI_OK or a positive QwiStatus
 * readable through qwi_error_get()/qwi_error_message()/qwi_error_detail().
 * Output handles and buffers are released only through the
 * qwi_pixels16_release / qwi_pixels16_edit_release / qwi_metadata_release /
 * qwi_buffer_release functions.
 */

#include "quirewise/image_sdk/qwi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 16-bit raster ------------------------------------------------------ */

typedef enum QwiPixels16Format {
    QWI_PIXELS16_GRAY16 = 1,
    QWI_PIXELS16_GRAY_ALPHA32 = 2,
    QWI_PIXELS16_RGB48 = 3,
    QWI_PIXELS16_RGBA64 = 4
} QwiPixels16Format;

typedef struct QwiPixels16 {
    uint16_t *samples; /* owned; release with qwi_pixels16_release */
    size_t count;      /* total uint16_t samples */
    size_t stride;     /* samples per row = width * channels */
    uint32_t width;
    uint32_t height;
    uint32_t format;   /* QwiPixels16Format */
} QwiPixels16;

QWI_API void qwi_pixels16_release(QwiPixels16 *pixels);
/* 1 when the buffer is a 16-bit PNG (signature + IHDR bit depth 16). */
QWI_API int qwi_pixels16_probe(const void *data, size_t size);
/* Decode a 16-bit PNG at native precision.  On failure *out_pixels is zeroed
 * and the status is QWI_E_UNSUPPORTED for a non-16-bit/non-PNG input or
 * QWI_E_CORRUPT for malformed data.  Context dimension/pixel limits apply. */
QWI_API QwiStatus qwi_pixels16_decode(QwiContext *context, const void *data,
                                      size_t size, QwiPixels16 *out_pixels);
/* Encode a 16-bit raster as PNG at native precision (QWI_BUFFER_PNG). */
QWI_API QwiStatus qwi_pixels16_encode(QwiContext *context,
                                      const QwiPixels16 *pixels,
                                      QwiBuffer **out_buffer);

/* ---- lossless 16-bit edit session --------------------------------------- */

typedef struct QwiPixels16Edit QwiPixels16Edit;

typedef struct QwiPixels16EditInfo {
    uint32_t struct_size; /* set by the library */
    uint32_t width;
    uint32_t height;
    uint32_t format;      /* QwiPixels16Format */
    uint32_t snapshot_count;
    uint32_t reserved;
    uint64_t current_id;
    int can_undo;
    int has_original;     /* original PNG bytes retained */
} QwiPixels16EditInfo;

QWI_API QwiStatus qwi_pixels16_edit_create(QwiContext *context, const void *png,
                                           size_t size,
                                           QwiPixels16Edit **out_edit);
QWI_API QwiStatus qwi_pixels16_edit_rotate(QwiPixels16Edit *edit,
                                           uint32_t quarter_turns);
QWI_API QwiStatus qwi_pixels16_edit_crop(QwiPixels16Edit *edit, uint32_t x,
                                         uint32_t y, uint32_t width,
                                         uint32_t height);
QWI_API QwiStatus qwi_pixels16_edit_undo(QwiPixels16Edit *edit);
QWI_API QwiStatus qwi_pixels16_edit_info(const QwiPixels16Edit *edit,
                                         QwiPixels16EditInfo *out_info);
/* Original pre-edit encoded PNG bytes (QWI_BUFFER_PNG). */
QWI_API QwiStatus qwi_pixels16_edit_original_png(QwiPixels16Edit *edit,
                                                 QwiBuffer **out_buffer);
/* Current state encoded as a 16-bit PNG (QWI_BUFFER_PNG). */
QWI_API QwiStatus qwi_pixels16_edit_encode(QwiPixels16Edit *edit,
                                           QwiBuffer **out_buffer);
QWI_API void qwi_pixels16_edit_release(QwiPixels16Edit *edit);

/* ---- explicit down-conversion report for the legacy 8-bit decode ------- */

typedef struct QwiDecodeLoss {
    uint32_t struct_size; /* set by the library */
    uint32_t source_width;
    uint32_t source_height;
    uint32_t source_bit_depth;
    uint32_t source_color_type;
    int downconverted_16_to_8;
    int metadata_not_exposed;
} QwiDecodeLoss;

/* Runs the legacy 8-bit decode and returns the RGBA8-equivalent raster as a
 * QWI_BUFFER_RGBA8 buffer; out_loss reports whether 16-bit samples were
 * rounded or ancillary metadata was not exposed. */
QWI_API QwiStatus qwi_decode_loss(QwiContext *context, const void *data,
                                  size_t size, QwiBuffer **out_rgba,
                                  QwiDecodeLoss *out_loss);

/* ---- metadata and colour ------------------------------------------------ */

typedef struct QwiMetadata QwiMetadata;

/* Metadata kind bits, identical to Image's QwImageMetadataKind.  Use
 * QWI_METADATA_BIT(kind) to build remove_mask / allow_loss_mask values. */
typedef enum QwiMetadataKind {
    QWI_METADATA_UNKNOWN = 0,
    QWI_METADATA_CHRM = 1,
    QWI_METADATA_GAMA = 2,
    QWI_METADATA_ICCP = 3,
    QWI_METADATA_SBIT = 4,
    QWI_METADATA_SRGB = 5,
    QWI_METADATA_CICP = 6,
    QWI_METADATA_MDCV = 7,
    QWI_METADATA_CLLI = 8,
    QWI_METADATA_BKGD = 9,
    QWI_METADATA_HIST = 10,
    QWI_METADATA_PHYS = 11,
    QWI_METADATA_SPLT = 12,
    QWI_METADATA_TEXT = 13,
    QWI_METADATA_ZTXT = 14,
    QWI_METADATA_ITXT = 15,
    QWI_METADATA_EXIF = 16,
    QWI_METADATA_TIME = 17
} QwiMetadataKind;

#define QWI_METADATA_BIT(kind) (1u << (unsigned)(kind))

typedef struct QwiMetadataInfo {
    uint32_t struct_size; /* set by the library */
    uint32_t width;
    uint32_t height;
    uint32_t present_mask;
    uint32_t bit_depth;
    uint32_t color_type;
    uint32_t has_gama;
    uint32_t has_chrm;
    uint32_t has_srgb;
    uint32_t has_cicp;
    uint32_t has_sbit;
    uint32_t has_iccp;
    uint32_t has_mdcv;
    uint32_t has_clli;
    uint32_t gama;
    uint32_t iccp_profile_size;
    char iccp_name[80];
} QwiMetadataInfo;

QWI_API QwiStatus qwi_metadata_open(QwiContext *context, const void *data,
                                    size_t size, QwiMetadata **out_metadata);
QWI_API QwiStatus qwi_metadata_info(const QwiMetadata *metadata,
                                    QwiMetadataInfo *out_info);
/* Inflated ICC profile bytes as a QWI_BUFFER_ICC buffer; QWI_E_UNSUPPORTED
 * when the input carries no iCCP chunk. */
QWI_API QwiStatus qwi_metadata_icc_profile(const QwiMetadata *metadata,
                                           QwiBuffer **out_profile);
/* Removing a chunk kind requires both remove_mask and allow_loss_mask bits;
 * otherwise QWI_E_INVALID_ARGUMENT is returned and the handle is unchanged. */
QWI_API QwiStatus qwi_metadata_remove(QwiMetadata *metadata,
                                      uint32_t remove_mask,
                                      uint32_t allow_loss_mask,
                                      uint32_t *out_removed);
/* Embed retained chunks into an already encoded PNG; pixel bytes are copied
 * unchanged.  Unsafe-to-copy chunks require the caller's explicit
 * QWI_METADATA_EMBED_COPY_UNSAFE_CHUNKS flag. */
QWI_API QwiStatus qwi_metadata_embed(QwiContext *context, const void *png,
                                     size_t png_size,
                                     const QwiMetadata *metadata,
                                     uint32_t flags,
                                     QwiBuffer **out_buffer);
QWI_API void qwi_metadata_release(QwiMetadata *metadata);

#define QWI_METADATA_EMBED_COPY_UNSAFE_CHUNKS 0x00000001u

/* ---- APNG write --------------------------------------------------------- */

typedef struct QwiApngFrame {
    uint32_t width;
    uint32_t height;
    uint32_t x_offset;
    uint32_t y_offset;
    uint32_t delay_num;
    uint32_t delay_den;
    uint32_t dispose_op;
    uint32_t blend_op;
    const void *samples; /* 8-bit bytes or host-endian uint16_t values */
    size_t samples_size; /* bytes */
} QwiApngFrame;

typedef struct QwiApngSpec {
    uint32_t struct_size; /* 0 or sizeof(QwiApngSpec) */
    uint32_t width;
    uint32_t height;
    uint32_t loop_count; /* 0 = infinite */
    uint32_t color_type; /* 0, 2, 4, 6 */
    uint32_t bit_depth;  /* 8 or 16 */
    uint32_t default_image_in_animation;
    uint32_t has_transparency; /* tRNS for colour type 0/2 only */
    const void *default_samples;
    size_t default_samples_size;
    const QwiApngFrame *frames;
    size_t frame_count;
    uint32_t max_fdat_payload;
    uint32_t transparent_gray;
    uint32_t transparent_rgb[3];
} QwiApngSpec;

/* Encode an APNG (QWI_BUFFER_PNG) using Image scheduling and PNG rules. */
QWI_API QwiStatus qwi_apng_encode(QwiContext *context, const QwiApngSpec *spec,
                                  QwiBuffer **out_buffer);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_IMAGE_SDK_QWI_PRECISION_H */
