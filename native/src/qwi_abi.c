/*
 * Quirewise Image SDK - version, identity, ABI gate, capability table and
 * stable status/category names.
 *
 * Only plain C11 is used here; this file does not depend on IR, Image or
 * Pixel, so a binding can compile a minimal loader probe from it.
 */
#include "qwi_internal.h"

#include <stdio.h>
#include <string.h>

unsigned int qwi_abi_version(void)
{
    return (unsigned int)QWI_ABI_VERSION;
}

const char *qwi_abi_library_id(void)
{
    return QWI_LIBRARY_ID;
}

const char *qwi_version_string(void)
{
    return QWI_VERSION_STRING;
}

static const QwiCapability qwi_capability_table[] = {
    { "open.rgba8",
      "Create a project from tightly packed, top-down, straight RGBA8 pixels" },
    { "open.png.static8",
      "Decode one static 8-bit PNG (colour types 0, 2, 3, 4, 6) to straight RGBA8; "
      "multi-frame and other bit depths are rejected" },
    { "open.ir.text",
      "Open a self-contained QWIR text project using the org.quirewise.image v1 dialect" },
    { "open.ir.binary",
      "Open a self-contained QWB binary project using the org.quirewise.image v1 dialect" },
    { "snapshot.immutable",
      "Capture immutable snapshots that stay readable across edits, undo and project release" },
    { "edit.duplicate",
      "Duplicate a placement bound to the same resource object; the canvas grows when needed" },
    { "edit.grayscale",
      "Apply Y = (77R + 150G + 29B + 128) >> 8 to one placement, preserving alpha and "
      "all other bindings" },
    { "edit.undo",
      "Restore the previous state, including resource bindings and sharing" },
    { "render.rgba8",
      "Render tight, top-down, straight RGBA8 pixels with no row padding" },
    { "encode.png",
      "Encode the rendered canvas as a lossless static 8-bit RGBA PNG" },
    { "save.ir.text",
      "Save a self-contained QWIR text project preserving instances, sharing and pixels" },
    { "save.ir.binary",
      "Save a self-contained QWB binary project preserving instances, sharing and pixels" },
    { "open.jpeg",
      "Decode one JPEG (opaque RGB or grey output expanded to straight RGBA8, A=255); EXIF "
      "orientation is not applied and metadata is discarded" },
    { "encode.jpeg",
      "Encode a fully opaque rendered canvas as a lossy JPEG through Image's default JPEG "
      "encoder; any alpha != 255 is rejected with fidelity_loss (no alpha drop or flattening)" },
    { "edit.crop",
      "Crop the canvas to an integer pixel rectangle; placements are kept, clipped to a new "
      "sub-rectangle resource, or dropped; shared sub-rectangles stay shared" },
    { "edit.rotate",
      "Rotate canvas, resources and placement geometry clockwise by 90, 180 or 270 degrees" },
    { "edit.scale",
      "Scale canvas, resources and placement geometry by a positive rational factor with "
      "nearest-neighbour centre sampling and deterministic integer rounding" },
    { "diagnostics.source",
      "Report snapshot provenance: lossy JPEG source, raw EXIF orientation (never applied), "
      "metadata discarded, and whether the current canvas is fully opaque" },
    { "diagnostics.encode",
      "Report encode-target facts: lossy, requires opaque pixels, metadata-free output and "
      "EXIF orientation ignored" },
    { "render.region", "Render a bounded snapshot rectangle into straight RGBA8" },
    { "preview.indexed", "Read indexed display frames, pages and layers with a bounded cache" },
    { "preview.rows", "Read only intersecting RGBA8 row spans from a positional source" },
    { "probe.info",
      "Classify encoded bytes and report parse-only source and frame facts without decoding "
      "pixels" },
    { "probe.locatable",
      "Open a source from a positional QwiReadAt reader with bounded reads and requested/read "
      "counters" },
    { "probe.locatable.file",
      "M7: open a positional source directly from a UTF-8 file path (native handle, thread-safe "
      "positional reads; no host callback on worker threads) with handle-local read counters" },
    { "reader.stats",
      "M7: qwi_source_reader_stats: handle-local calls, requested/read bytes, max request, "
      "min offset, max end and short-read counts; optional reset" },
    { "thumbnail",
      "Produce a fit-down RGBA8 thumbnail (NEAREST, no upscale) with truthful source, "
      "orientation and limitation facts" },
    { "orientation.apply",
      "Browse display facts and thumbnails apply EXIF orientation once; the editing API keeps "
      "orientation unapplied" },
    { "format.capabilities",
      "Static per-format capability records for the formats verified by this build" },
    { "view",
      "Read-only viewport/tile rendering; M7 reader-backed sources stream natively "
      "(sequential scan or random region as the codec reports) and unsupported layouts use a "
      "budget-accounted full-decode fallback reported truthfully" },
    { "view.path",
      "M7: qwi_view_path reports the path a request would take (full decode / native region / "
      "sequential scan), fallback reason and planned bytes without allocating or decoding" },
    { "view.cache.default",
      "M7: reader-backed views created with cache == NULL use an SDK-internal output cache "
      "bounded by min(32 MiB, total/4), charged to the session total; disable with "
      "QWI_VIEW_OPTION_NO_DEFAULT_CACHE or an explicit cache with max_bytes 0" },
    { "view.scale",
      "Rational-scale view mapping with nearest-neighbour sampling" },
    { "view.estimate",
      "Allocation-free view cost estimate and budget pre-flight" },
    { "view.orientation",
      "View orientation policy: display-orientation apply or stored raster" },
    { "budget.set",
      "Context budget caps for source, decoded, working, output, cache and live jobs; M7 "
      "browse defaults are separate from editing limits for reader sources" },
    { "memory.budget",
      "M7: qwi_context_set_memory_budget/qwi_context_memory_usage: unified session total budget "
      "(default 256 MiB) reserved before every allocation, with live/peak per category and "
      "in-flight/pending-release reservations" },
    { "executor",
      "Worker-pool executor with asynchronous view jobs: submit, poll, wait, result, drain and release" },
    { "job.cancel",
      "Cancellation of a queued or running job from any thread (atomic flag; never queued)" },
    { "job.generation",
      "Per-view uint64 generation: a current submit/render bumps it; superseded job results are QWI_E_STALE" },
    { "prefetch",
      "Lowest-priority prefetch submits (QWI_VIEW_REQUEST_PREFETCH) and qwi_executor_set_prefetch; queued prefetch is cancelled eagerly by a current request" },
    { "cache",
      "Bounded LRU cache of rendered view outputs keyed by source identity (content tag for "
      "bytes, per-open identity for positional sources), revision, frame, orientation, colour, "
      "scale, viewport/tile and origins; FROM_CACHE is truthful; invalidation and stats" },
    { "accounting",
      "qwi_context_accounting: per-category live/peak bytes and decode/copy/cache counters; "
      "codec scratch is exact for streaming paths and flagged unknown once an unobservable "
      "full-frame fallback has run" },
    { "context.shutdown",
      "qwi_context_shutdown: refuses all new work (context.closed), cancels and drains jobs up to a timeout; repeatable" },
    { "timeline",
      "qwi_timeline_create/release/info/frame/at/seek_index: host-clocked animation timing plan for APNG/GIF/animated WebP (frame delays, loop wrap, finite boundary errors, cover-excluded animation indexes with view_frame_index mapping)" },
    { "png16.decode",
      "qwi_pixels16_decode/probe: native 16-bit PNG decode (GRAY16/GRAY_ALPHA32/RGB48/RGBA64, host-endian uint16 samples); never rounded; non-16-bit input is QWI_E_UNSUPPORTED" },
    { "png16.encode",
      "qwi_pixels16_encode: encode a native 16-bit raster as a 16-bit PNG with exact sample round-trip" },
    { "png16.edit",
      "qwi_pixels16_edit_*: lossless 16-bit rotate/crop edit session with undo, retained original PNG and 16-bit PNG re-encode (no resampling)" },
    { "loss.decode_report",
      "qwi_decode_loss: legacy 8-bit decode plus explicit report of 16-to-8 rounding and unexposed ancillary metadata" },
    { "metadata.read",
      "qwi_metadata_open/info/icc_profile: PNG metadata and colour chunk validation, summary and ICC profile bytes (no colour transform)" },
    { "metadata.edit",
      "qwi_metadata_remove/embed: removal requires explicit loss authorization; embed preserves chunk payload bytes and requires the unsafe-copy flag for unsafe chunks" },
    { "apng.write",
      "qwi_apng_encode: APNG write with Image scheduling and PNG-owned acTL/fcTL/fdAT rules for 8-bit and 16-bit colour types 0/2/4/6" },
    { NULL, NULL }
};

const QwiCapability *qwi_capabilities(void)
{
    return qwi_capability_table;
}

const char *qwi_status_name(QwiStatus status)
{
    switch (status) {
    case QWI_OK:
        return "ok";
    case QWI_E_INVALID_ARGUMENT:
        return "invalid_argument";
    case QWI_E_LIBRARY:
        return "library";
    case QWI_E_ABI:
        return "abi";
    case QWI_E_CORRUPT:
        return "corrupt";
    case QWI_E_UNSUPPORTED:
        return "unsupported";
    case QWI_E_LIMIT:
        return "limit";
    case QWI_E_NOMEM:
        return "nomem";
    case QWI_E_CLOSED:
        return "closed";
    case QWI_E_INTERNAL:
        return "internal";
    case QWI_E_STATE:
        return "state";
    case QWI_E_NOT_FOUND:
        return "not_found";
    case QWI_E_OUT_OF_RANGE:
        return "out_of_range";
    case QWI_E_CANCELLED:
        return "cancelled";
    case QWI_E_FIDELITY:
        return "fidelity";
    case QWI_E_STALE:
        return "stale";
    case QWI_E_TIMEOUT:
        return "timeout";
    default:
        return "unknown";
    }
}

const char *qwi_error_category_name(QwiErrorCategory category)
{
    switch (category) {
    case QWI_ERROR_NONE:
        return "none";
    case QWI_ERROR_INCOMPATIBLE_LIBRARY:
        return "incompatible_library";
    case QWI_ERROR_MALFORMED:
        return "malformed";
    case QWI_ERROR_UNSUPPORTED:
        return "unsupported";
    case QWI_ERROR_OUT_OF_RANGE:
        return "out_of_range";
    case QWI_ERROR_TOO_LARGE:
        return "too_large";
    case QWI_ERROR_CANCELLED:
        return "cancelled";
    case QWI_ERROR_CLOSED:
        return "closed";
    case QWI_ERROR_MISSING_DIALECT:
        return "missing_dialect";
    case QWI_ERROR_FIDELITY_LOSS:
        return "fidelity_loss";
    case QWI_ERROR_IO:
        return "io";
    case QWI_ERROR_INTERNAL:
        return "internal";
    case QWI_ERROR_INVALID_ARGUMENT:
        return "invalid_argument";
    case QWI_ERROR_MEMORY:
        return "memory";
    case QWI_ERROR_STATE:
        return "state";
    case QWI_ERROR_NOT_FOUND:
        return "not_found";
    default:
        return "unknown";
    }
}

/* Compare one public layout pair against the library's compiled values. */
static int qwi_layout_mismatch(const char *field, uint32_t expected_size,
                               uint32_t expected_align,
                               uint32_t actual_size, uint32_t actual_align,
                               char *message, size_t message_size)
{
    if (expected_size == actual_size && expected_align == actual_align) {
        return 0;
    }
    (void)snprintf(message, message_size,
                   "public layout mismatch in %s: caller expects size %u align %u, "
                   "library reports size %u align %u",
                   field, (unsigned)expected_size, (unsigned)expected_align,
                   (unsigned)actual_size, (unsigned)actual_align);
    return 1;
}

QwiStatus qwi_abi_check(const QwiAbiCheck *expected, QwiAbiInfo *out_info)
{
    char layout_message[QWI_ERROR_MESSAGE_MAX];
    int mismatch = 0;

    qwi__error_reset("qwi_abi_check");
    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
    }
    if (expected == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_abi_check requires a non-NULL expected QwiAbiCheck");
    }

    /* Only struct_size is read before the header layout is known to match. */
    if (expected->struct_size != (uint32_t)sizeof(QwiAbiCheck)) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "abi.layout",
                         "QwiAbiCheck struct_size is %u, library expects %u; "
                         "the caller and library structures do not match",
                         (unsigned)expected->struct_size, (unsigned)sizeof(QwiAbiCheck));
    }
    if (expected->abi_version != (uint32_t)QWI_ABI_VERSION) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "abi.version",
                         "caller expects ABI major %u, library implements ABI major %u; "
                         "no fallback to another ABI is attempted",
                         (unsigned)expected->abi_version, (unsigned)QWI_ABI_VERSION);
    }
    if (expected->reserved != 0u) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "abi.reserved",
                         "QwiAbiCheck.reserved must be 0 (got %u)",
                         (unsigned)expected->reserved);
    }
    if (expected->library_id == NULL) {
        return qwi__fail(QWI_E_LIBRARY, QWI_ERROR_INCOMPATIBLE_LIBRARY, "abi.identity",
                         "QwiAbiCheck.library_id is NULL; expected library identity \"%s\"",
                         QWI_LIBRARY_ID);
    }
    if (strcmp(expected->library_id, QWI_LIBRARY_ID) != 0) {
        return qwi__fail(QWI_E_LIBRARY, QWI_ERROR_INCOMPATIBLE_LIBRARY, "abi.identity",
                         "wrong library identity \"%.64s\" (expected \"%s\"); "
                         "this is not the Quirewise Image SDK",
                         expected->library_id, QWI_LIBRARY_ID);
    }
    if (expected->version_major != 0u &&
        expected->version_major != (uint32_t)QWI_VERSION_MAJOR) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "abi.version",
                         "caller requires release major %u, library is %s",
                         (unsigned)expected->version_major, QWI_VERSION_STRING);
    }

    layout_message[0] = '\0';
    mismatch |= qwi_layout_mismatch("context_options", expected->layout.context_options_size,
                                    expected->layout.context_options_align,
                                    (uint32_t)sizeof(QwiContextOptions),
                                    (uint32_t)QWI_ALIGNOF(QwiContextOptions), layout_message,
                                    sizeof(layout_message));
    mismatch |= qwi_layout_mismatch("abi_info", expected->layout.abi_info_size,
                                    expected->layout.abi_info_align,
                                    (uint32_t)sizeof(QwiAbiInfo),
                                    (uint32_t)QWI_ALIGNOF(QwiAbiInfo), layout_message,
                                    sizeof(layout_message));
    mismatch |= qwi_layout_mismatch("abi_check", expected->layout.abi_check_size,
                                    expected->layout.abi_check_align,
                                    (uint32_t)sizeof(QwiAbiCheck),
                                    (uint32_t)QWI_ALIGNOF(QwiAbiCheck), layout_message,
                                    sizeof(layout_message));
    mismatch |= qwi_layout_mismatch("error_info", expected->layout.error_info_size,
                                    expected->layout.error_info_align,
                                    (uint32_t)sizeof(QwiErrorInfo),
                                    (uint32_t)QWI_ALIGNOF(QwiErrorInfo), layout_message,
                                    sizeof(layout_message));
    mismatch |=
        qwi_layout_mismatch("instance_info", expected->layout.instance_info_size,
                            expected->layout.instance_info_align,
                            (uint32_t)sizeof(QwiInstanceInfo),
                            (uint32_t)QWI_ALIGNOF(QwiInstanceInfo), layout_message,
                            sizeof(layout_message));
    mismatch |= qwi_layout_mismatch("buffer_info", expected->layout.buffer_info_size,
                                    expected->layout.buffer_info_align,
                                    (uint32_t)sizeof(QwiBufferInfo),
                                    (uint32_t)QWI_ALIGNOF(QwiBufferInfo), layout_message,
                                    sizeof(layout_message));
    mismatch |= qwi_layout_mismatch("capability", expected->layout.capability_size,
                                    expected->layout.capability_align,
                                    (uint32_t)sizeof(QwiCapability),
                                    (uint32_t)QWI_ALIGNOF(QwiCapability), layout_message,
                                    sizeof(layout_message));
    if (mismatch != 0) {
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "abi.layout", "%s",
                         layout_message);
    }

    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->struct_size = (uint32_t)sizeof(QwiAbiInfo);
        out_info->abi_version = (uint32_t)QWI_ABI_VERSION;
        out_info->version_major = (uint32_t)QWI_VERSION_MAJOR;
        out_info->version_minor = (uint32_t)QWI_VERSION_MINOR;
        out_info->version_patch = (uint32_t)QWI_VERSION_PATCH;
        out_info->reserved = 0u;
        out_info->library_id = QWI_LIBRARY_ID;
        out_info->version_string = QWI_VERSION_STRING;
    }
    return QWI_OK;
}
