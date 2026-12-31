/* M6 browse ABI gate and per-format capability records.  M8-A2: a record is
 * only advertised when the loaded Image build actually compiles that format;
 * disabled formats return the same NOT_FOUND as an unknown format. */
#include "qwi_internal.h"

#include "quirewise/image/build.h"

#include <stdio.h>
#include <string.h>

/* Compare one public layout pair against the library's compiled values. */
static int qwi_browse_layout_mismatch(const char *field, uint32_t expected_size,
                                      uint32_t expected_align, uint32_t actual_size,
                                      uint32_t actual_align, char *message,
                                      size_t message_size)
{
    if (expected_size == actual_size && expected_align == actual_align) {
        return 0;
    }
    (void)snprintf(message, message_size,
                   "browse layout mismatch in %s: caller expects size %u align %u, "
                   "library reports size %u align %u",
                   field, (unsigned)expected_size, (unsigned)expected_align,
                   (unsigned)actual_size, (unsigned)actual_align);
    return 1;
}

#define QWI_BROWSE_CHECK_FIELD(layout, prefix, type)                                        \
    do {                                                                                    \
        if (qwi_browse_layout_mismatch(#type, (layout).prefix##_size,                       \
                                       (layout).prefix##_align, (uint32_t)sizeof(type),     \
                                       (uint32_t)QWI_ALIGNOF(type), message,                \
                                       sizeof(message))) {                                  \
            mismatch = 1;                                                                   \
        }                                                                                   \
    } while (0)

QwiStatus qwi_browse_abi_check(const QwiBrowseAbiCheck *expected)
{
    char message[QWI_ERROR_MESSAGE_MAX];
    int mismatch = 0;
    QwiBrowseLayout layout;

    qwi__error_reset("qwi_browse_abi_check");
    if (expected == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_browse_abi_check requires a non-NULL expected QwiBrowseAbiCheck");
    }
    /* Only struct_size is read before the caller's header layout is known. */
    if (expected->struct_size != (uint32_t)sizeof(QwiBrowseAbiCheck)) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "QwiBrowseAbiCheck struct_size is %u, library expects %u",
                         (unsigned)expected->struct_size,
                         (unsigned)sizeof(QwiBrowseAbiCheck));
    }
    if (expected->version != (uint32_t)QWI_BROWSE_API_VERSION) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "caller browse ABI version %u does not match library %u",
                         (unsigned)expected->version, (unsigned)QWI_BROWSE_API_VERSION);
    }
    if (expected->reserved != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                         "QwiBrowseAbiCheck.reserved must be 0");
    }
    if (expected->base_abi_version != (uint32_t)QWI_ABI_VERSION) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.base_abi",
                         "caller base ABI version %u does not match library ABI %u",
                         (unsigned)expected->base_abi_version, (unsigned)QWI_ABI_VERSION);
    }
    layout = expected->layout;
    QWI_BROWSE_CHECK_FIELD(layout, source_options, QwiSourceOptions);
    QWI_BROWSE_CHECK_FIELD(layout, source_info, QwiSourceInfo);
    QWI_BROWSE_CHECK_FIELD(layout, frame_info, QwiFrameInfo);
    QWI_BROWSE_CHECK_FIELD(layout, thumbnail_options, QwiThumbnailOptions);
    QWI_BROWSE_CHECK_FIELD(layout, thumbnail_info, QwiThumbnailInfo);
    QWI_BROWSE_CHECK_FIELD(layout, format_caps, QwiFormatCaps);
    QWI_BROWSE_CHECK_FIELD(layout, browse_abi_check, QwiBrowseAbiCheck);
    if (mismatch != 0) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.layout", "%s",
                         message);
    }
    return QWI_OK;
}

#undef QWI_BROWSE_CHECK_FIELD

/* Static per-format capability records.  Only formats this ABI revision has
 * verified browse paths for are listed; per-input facts always come from the
 * parsed QwiSourceInfo, never from this table.  The table is descriptive and
 * is not a promise beyond the frozen corpus of this revision. */
typedef struct QwiFormatRecord {
    const char *format;
    uint32_t flags;
    uint32_t operations;
    uint32_t limitations;
} QwiFormatRecord;

static const QwiFormatRecord qwi_browse_formats[] = {
    /* Values measured on the frozen M6-1 corpus: png (static), apng, jpg,
     * gif, webp, tiff.  Each record describes the family; per-input facts
     * (dimensions, sequence, alpha limitation, operations) are authoritative
     * in QwiSourceInfo.  psd and other registry formats are recognised by the
     * probe as QWI_DETECT_KNOWN_UNSUPPORTED and have no browse record here. */
    { "png", 0u, QWI_OP_DECODE_FULL | QWI_OP_THUMBNAIL, QWI_LIMIT_COLOUR_UNMANAGED },
    { "apng", QWI_SOURCE_FLAG_ANIMATED | QWI_SOURCE_FLAG_HAS_COVER,
      QWI_OP_DECODE_FULL | QWI_OP_DECODE_FRAME | QWI_OP_TIMING | QWI_OP_THUMBNAIL,
      QWI_LIMIT_COLOUR_UNMANAGED },
    { "jpg", QWI_SOURCE_FLAG_ORIENTATION_WILL_APPLY,
      QWI_OP_DECODE_FULL | QWI_OP_REDUCED_SCALE | QWI_OP_THUMBNAIL | QWI_OP_ORIENTATION,
      QWI_LIMIT_COLOUR_UNMANAGED },
    { "gif", QWI_SOURCE_FLAG_ANIMATED,
      QWI_OP_DECODE_FULL | QWI_OP_DECODE_FRAME | QWI_OP_TIMING | QWI_OP_THUMBNAIL,
      QWI_LIMIT_COLOUR_UNMANAGED },
    { "webp", QWI_SOURCE_FLAG_ANIMATED,
      QWI_OP_DECODE_FULL | QWI_OP_DECODE_FRAME | QWI_OP_TIMING | QWI_OP_THUMBNAIL,
      QWI_LIMIT_COLOUR_UNMANAGED },
    { "tiff", QWI_SOURCE_FLAG_MULTI_PAGE,
      QWI_OP_DECODE_FULL | QWI_OP_DECODE_FRAME | QWI_OP_THUMBNAIL,
      QWI_LIMIT_COLOUR_UNMANAGED | QWI_LIMIT_ALPHA_NOT_PRESERVED },
};

QwiStatus qwi_format_capabilities(const char *format, QwiFormatCaps *out_caps)
{
    const QwiFormatRecord *found = NULL;
    const char *wanted = format;
    size_t index;

    qwi__error_reset("qwi_format_capabilities");
    if (format == NULL || out_caps == NULL) {
        if (out_caps != NULL) {
            memset(out_caps, 0, sizeof(*out_caps));
        }
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_format_capabilities requires a format id and an output record");
    }
    /* The caller's header fields are inputs and are validated before the
     * output record is cleared. */
    if (out_caps->struct_size != (uint32_t)sizeof(QwiFormatCaps)) {
        uint32_t bad = out_caps->struct_size;
        memset(out_caps, 0, sizeof(*out_caps));
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "QwiFormatCaps struct_size is %u, library expects %u", (unsigned)bad,
                         (unsigned)sizeof(QwiFormatCaps));
    }
    if (out_caps->version != (uint32_t)QWI_BROWSE_API_VERSION) {
        uint32_t bad = out_caps->version;
        memset(out_caps, 0, sizeof(*out_caps));
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "QwiFormatCaps version is %u, library expects %u", (unsigned)bad,
                         (unsigned)QWI_BROWSE_API_VERSION);
    }
    if (out_caps->reserved[0] != 0u || out_caps->reserved[1] != 0u) {
        memset(out_caps, 0, sizeof(*out_caps));
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                         "QwiFormatCaps.reserved must be 0");
    }
    /* Accept the common long spellings of the canonical ids. */
    if (strcmp(wanted, "jpeg") == 0 || strcmp(wanted, "pjpg") == 0) {
        wanted = "jpg";
    } else if (strcmp(wanted, "tif") == 0) {
        wanted = "tiff";
    }
    for (index = 0u; index < sizeof(qwi_browse_formats) / sizeof(qwi_browse_formats[0]);
         ++index) {
        if (strcmp(qwi_browse_formats[index].format, wanted) == 0) {
            found = &qwi_browse_formats[index];
            break;
        }
    }
    if (found != NULL && !qwimage_build_format_enabled(found->format)) {
        found = NULL;
    }
    {
        uint32_t size = out_caps->struct_size;
        uint32_t version = out_caps->version;
        memset(out_caps, 0, sizeof(*out_caps));
        out_caps->struct_size = size;
        out_caps->version = version;
        if (found == NULL) {
            return qwi__fail(QWI_E_NOT_FOUND, QWI_ERROR_NOT_FOUND, "format.unknown",
                             "no capability record for format '%s' in browse API version %u",
                             format, (unsigned)QWI_BROWSE_API_VERSION);
        }
        out_caps->flags = found->flags;
        out_caps->operations = found->operations;
        out_caps->limitations = found->limitations;
        out_caps->colour_policy = (uint32_t)QWI_COLOUR_CODEC_RGBA8;
        qwi__copy_cstr(out_caps->format, sizeof(out_caps->format), found->format);
        return QWI_OK;
    }
}
