/*
 * Quirewise Image SDK - public C11 API, ABI major version 1.
 *
 * Library:   quirewise_image_sdk (static or shared; libquirewise_image_sdk.so
 *            on Linux, quirewise_image_sdk.dll on Windows x64)
 * Symbols:   qwi_* only
 * ABI:       independent of the IR, Pixel, Image and PDF SDK ABIs.  Start
 *            every binding with qwi_abi_version(), qwi_abi_library_id() and
 *            qwi_abi_check() before resolving any other structure-taking
 *            entry point.  There is no fallback to another library or ABI.
 * Dependency boundary: this product links Image, Pixel and IR only.  PNG and
 *            JPEG coding is reached through Image's public pixels API (Image
 *            reaches the JPEG codec through its own dependencies); no PDF,
 *            PDF SDK or CLI code is linked or called.
 *
 * ---------------------------------------------------------------------------
 * Model (M2 core; M3 additions are summarised below and declared at the end)
 * ---------------------------------------------------------------------------
 *
 * A project is an immutable canvas plus a set of placement instances.  Every
 * instance references an immutable Rgba8Image resource at integer pixel
 * offset (x, y) with a paint order.  Two instances referencing the same
 * resource *object* share it (the "resource" string reported by
 * qwi_list_instances is the stable project-local identity of that object).
 *
 * Colors are RGBA8, row-major, top-down, tightly packed (no row padding),
 * channels R,G,B,A, straight (unassociated, non-premultiplied) alpha.
 * Coordinates are integer pixels with the origin at the top-left; x grows to
 * the right and y grows downward.  Rasterization copies pixels; it never
 * scales, filters, interpolates, blends, or premultiplies.  Instances are
 * painted in ascending `order`; a later instance replaces every pixel it
 * covers byte-for-byte.  Canvas pixels not covered by any instance are
 * transparent black (0, 0, 0, 0).
 *
 * Instances are valid only when they lie entirely inside the canvas
 * (x >= 0, y >= 0, x + image.width <= canvas.width, y + image.height <=
 * canvas.height) and their `order` values are unique.  Edits reject invalid
 * geometry; IR input is validated against the same rules and rejected when
 * malformed.
 *
 * Edit semantics:
 *   - qwi_from_rgba / qwi_open_bytes produce a one-instance project whose
 *     instance is "first" at (0, 0), order 0, bound to the single resource
 *     "source", on a canvas equal to the input image.  qwi_open_ir preserves
 *     the instance ids, resource ids, sharing and bindings of the document.
 *   - qwi_duplicate clones the selected instance bound to the SAME resource
 *     object (sharing), at (x, y), with order = (current maximum order + 1).
 *     The canvas grows to the right and/or down when needed; it never shrinks.
 *   - qwi_apply(grayscale) computes a new resource from the selected
 *     instance's current resource using the exact integer rule
 *         Y = (77*R + 150*G + 29*B + 128) >> 8
 *     with R = G = B = Y and A unchanged, then rebinds ONLY the selected
 *     instance to the new resource.  This is a sample-space calculation; no
 *     colour management (ICC) is performed or claimed.
 *   - Every edit is atomic.  On success it publishes a new immutable state
 *     and records the previous state in the undo history (bounded by
 *     max_undo_depth; the oldest entry is discarded when full).  On failure
 *     the project is unchanged.
 *   - qwi_undo restores the immediately previous state, including its
 *     resource bindings and sharing.  qwi_undo with an empty history returns
 *     QWI_E_STATE.  There is no redo in ABI 1.
 *   - Snapshots are deep, immutable views: qwi_snapshot() captures the current
 *     state, and later edits or undo never change an existing snapshot.  A
 *     snapshot stays valid after its project is released, until
 *     qwi_snapshot_release() or qwi_context_release().
 *   - A project has no redo stack: opening an IR document starts with an
 *     empty undo history.
 *
 * Topology of the QWIR image dialect (org.quirewise.image version 1, module
 * "image"): a Canvas object (width, height in Pixels), one Rgba8Image
 * RESOURCE object per distinct resource (width, height, rgba Bytes), and one
 * Placement object per instance (canvas ObjectRef, image ObjectRef, x, y in
 * Pixels, order Int).  qwi_save_ir emits a self-contained QWIR text or binary
 * document: payload bytes are embedded (in blocks), no external file, path,
 * code or include is referenced, and two instances sharing one resource are
 * written as two Placement objects referencing one Rgba8Image object whose
 * bytes appear once.  qwi_open_ir accepts QWIR text or QWB binary that uses
 * this dialect and rejects unknown dialects, unknown object types, malformed
 * documents and semantically invalid images with specific diagnostics.
 *
 * PNG support (M2): static 8-bit PNG only, decoded through Quirewise::Image's
 * pixels API.  Colour types 0 (grey), 2 (RGB), 3 (indexed colour), 4
 * (grey+alpha) and 6 (RGBA) at bit depth 8 are accepted and expanded to
 * straight RGBA8 (alpha preserved exactly; opaque channels get A=255).  Any
 * other bit depth (including 16-bit), any APNG/acTL or multi-frame PNG, and
 * any non-PNG/non-JPEG input is rejected with QWI_E_UNSUPPORTED and never
 * silently treated as its first frame or reduced to 8 bits.
 *
 * M3 additions (same ABI major 1; symbols/statuses appended, no existing
 * signature, layout or numeric value changes):
 *   - qwi_open_bytes also accepts JPEG images (opaque RGB8 or grey8 output of
 *     Image's decoder, expanded to straight RGBA8 with A = 255).  EXIF
 *     orientation is never applied (pixels are returned in the JPEG's stored
 *     top-down orientation) and EXIF/ICC/XMP/COM metadata is discarded; the
 *     snapshot diagnostics report lossy provenance, the raw orientation tag
 *     and metadata discard.  Malformed/truncated JPEGs fail with
 *     QWI_E_CORRUPT and publish no project.
 *   - qwi_encode(QWI_OUTPUT_JPEG) writes a lossy JPEG through Image's public
 *     pixels API (JPEG-capable Image build required; RGB24 input; Image's
 *     built-in JPEG quality and 4:2:0 subsampling, no quality control in this
 *     ABI).  JPEG has no alpha: the snapshot's rendered canvas must be fully
 *     opaque (every pixel A == 255).  If any alpha differs from 255 the call
 *     fails with QWI_E_FIDELITY (category QWI_ERROR_FIDELITY_LOSS, detail
 *     encode.jpeg.alpha_not_opaque) and writes nothing; alpha is never
 *     dropped, flattened onto a background or premultiplied.  The output
 *     carries no EXIF/ICC/XMP/COM metadata and no EXIF orientation; it is
 *     coded in the canvas's existing top-down orientation.
 *   - qwi_crop, qwi_rotate and qwi_scale are atomic canvas transforms over the
 *     whole project (all instances and resources), each publishing a new
 *     immutable state and an undo entry.  Their exact edge, sampling and
 *     overflow rules are documented at each prototype.
 *   - qwi_snapshot_diagnostics and qwi_encode_diagnostics expose source
 *     provenance/orientation/opacity and output lossy/opaque/metadata facts.
 * Animation editing, colour management, blending, interpolation filters, tone
 * mapping and progressive editing remain outside ABI 1.  Rendering stays
 * a byte copy; only qwi_scale resamples, with nearest-neighbour sampling.
 *
 * ---------------------------------------------------------------------------
 * Handles, ownership and lifetimes
 * ---------------------------------------------------------------------------
 *
 * QwiContext, QwiProject, QwiSnapshot, QwiPreview and QwiBuffer are opaque handles.  The
 * library allocates them; callers never allocate, inspect or free their
 * internals and never pass a handle to another library.
 *
 *   - Contexts: create once with qwi_context_create(), release with
 *     qwi_context_release().  A context is not internally synchronized: do
 *     not call entry points for the same context concurrently from several
 *     threads. qwi_preview_cancel may interrupt a read on another thread.
 *     The per-thread last-error record is separate from that rule.
 *     qwi_context_release() also frees every project, snapshot, preview and buffer
 *     still attached to the context; handles must never be used after their
 *     context is released (they are not valid in any context).  Releasing
 *     NULL is a no-op; releasing the same non-NULL context twice is not
 *     supported.
 *   - Project, snapshot and buffer handles are owned by their context and
 *     tolerate misuse: releasing NULL is a no-op, releasing a handle twice is
 *     a no-op, and passing an already released (or unknown) handle to an
 *     operation fails with QWI_E_CLOSED without touching freed memory.  The
 *     context keeps a small tombstone per handle until the context is
 *     released, so this detection is bounded by the number of handles a
 *     context has created, not by live data.
 *   - qwi_project_release() frees the project's current state and undo
 *     history.  Snapshots taken from it stay readable until released.
 *   - qwi_buffer_release() releases the bytes and metadata.  A buffer is
 *     released ONLY by the library that created it (qwi_buffer_release);
 *     never call free()/delete on qwi_buffer_data()'s pointer.  Do not use a
 *     buffer's data pointer after releasing the buffer.
 *   - Every entry point that returns a status and has output handles or
 *     output pointers clears them on failure: output handles become NULL,
 *     output counts become 0.  Callers may pass previously zeroed outputs
 *     without cleaning up first.  On QWI_OK, ownership of a returned handle
 *     passes to the caller (release it with the matching *_release).
 *   - Except for the positional source in qwi_preview_open_rows, inputs are
 *     borrowed for the duration of the call only. qwi_from_rgba,
 *     qwi_open_bytes and qwi_open_ir copy everything they retain, so the
 *     caller may overwrite or free input buffers as soon as the call returns.
 *
 * ---------------------------------------------------------------------------
 * Status codes, structured errors and thread-local last error
 * ---------------------------------------------------------------------------
 *
 * Every fallible entry point returns QWI_OK (0) on success and a positive
 * QwiStatus on failure.  Status values are frozen for ABI 1; new codes may
 * only be appended.
 *
 * Every status-returning entry point except the pure query/name getters
 * (qwi_abi_version, qwi_abi_library_id, qwi_version_string, qwi_capabilities,
 * qwi_status_name, qwi_error_category_name) and the qwi_error_* readers resets
 * the record at entry; the void *_release functions also clear it.  On a
 * successful call the record is cleared: status QWI_OK, category
 * QWI_ERROR_NONE, and operation/message/detail are empty strings.  The pure
 * query/name getters and qwi_error_* readers never modify the record.
 *
 * On failure the library records a structured error for the calling thread:
 * qwi_error_get() returns the QwiErrorInfo (stable status, coarse category,
 * operation name, human-readable message, stable machine `detail` token).
 * qwi_error_operation()/qwi_error_message()/qwi_error_category() read the
 * same record; qwi_error_get() is the structured entry point used by
 * bindings.  The strings are owned by the library, are valid until the next
 * operational qwi_* call on the same thread (or the next release), and must
 * not be freed.  The record is per thread, not per context, and is not a
 * substitute for checking the returned status.
 *
 * QwiErrorCategory is a small, stable classification.  Its first eleven
 * values mirror the Dart binding's ImageFailure names (the binding adds the
 * last four for C-only situations).  It is a coarse family; QwiStatus is the
 * precise code and `detail` is the precise machine token.
 *
 * ---------------------------------------------------------------------------
 * Limits and validation
 * ---------------------------------------------------------------------------
 *
 * Zero-valued limit fields in QwiContextOptions select the documented
 * defaults; nonzero values are upper bounds and may only make a limit
 * stricter, up to the hard ceilings listed in the header.  Values above a
 * hard ceiling are rejected by qwi_context_create() with QWI_E_OUT_OF_RANGE.
 * Limits apply to this SDK's own allocations and to accepted dimensions,
 * pixel counts, instance counts, undo depth and encoded input/output byte
 * lengths.  Width*height*4, stride products and all size arithmetic use
 * overflow-checked 64-bit arithmetic before any allocation.  Image's internal
 * codec buffers are bounded by Image's ceilings and are not separately
 * metered by this SDK.  Failure to allocate SDK memory returns QWI_E_NOMEM;
 * no partially built output is published.
 *
 * Detail tokens (stable; the human-readable message may add specifics):
 *   abi.version, abi.identity, abi.layout, abi.reserved,
 *   options.struct_size, options.abi_version, options.reserved,
 *   options.max_dimension, options.max_instances, options.max_pixels,
 *   options.max_encoded_bytes, options.max_undo_depth,
 *   argument.null, argument.enum, argument.size, argument.capacity,
 *   closed.handle,
 *   instance.not_found,
 *   geometry.negative, geometry.dimension, geometry.overflow,
 *   limit.dimension, limit.pixels, limit.instance_count, limit.encoded_bytes,
 *   undo.empty,
 *   input.empty, input.too_large,
 *   png.signature, png.truncated, png.header, png.bit_depth,
 *   png.color_type, png.animated, png.multi_frame, png.decode, png.limit,
 *   png.unsupported,
 *   ir.version, ir.unknown_type, ir.object.unknown, ir.corrupt, ir.validate,
 *   ir.limit, ir.canvas.count, ir.canvas.property, ir.resource.property,
 *   ir.rgba.length, ir.placement.property, ir.placement.reference,
 *   ir.placement.out_of_bounds, ir.order.duplicate, ir.symbol.duplicate,
 *   ir.symbol.too_long, ir.encode,
 *   crop.region, crop.out_of_bounds, rotate.quarters, scale.ratio,
 *   jpeg.header, jpeg.decode, jpeg.limit, jpeg.unsupported,
 *   encode.unsupported, encode.png, encode.jpeg.alpha_not_opaque,
 *   memory.allocation, internal.state, internal.invariant
 * (png.signature is kept from M2: it also names input that is neither PNG
 * nor JPEG.  encode.jpeg.unsupported is no longer produced in 0.2.0 because
 * JPEG encode is implemented with the opaque-only rule above.)
 * The list is documentation of current tokens; tests and bindings should
 * branch on QwiStatus / QwiErrorCategory and use `detail` for diagnostics.
 */

#ifndef QUIREWISE_IMAGE_SDK_QWI_H
#define QUIREWISE_IMAGE_SDK_QWI_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(QWI_SHARED)
#    if defined(QWI_EXPORTS)
#      define QWI_API __declspec(dllexport)
#    else
#      define QWI_API __declspec(dllimport)
#    endif
#  else
#    define QWI_API
#  endif
#elif defined(__GNUC__) && defined(QWI_SHARED)
#  define QWI_API __attribute__((visibility("default")))
#else
#  define QWI_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque handle types.  Never dereference, never allocate these yourself.
 * Forward declarations so every prototype below can name them. */
typedef struct QwiContext QwiContext;
typedef struct QwiProject QwiProject;
typedef struct QwiSnapshot QwiSnapshot;
typedef struct QwiBuffer QwiBuffer;

#if defined(__cplusplus)
#  define QWI_ALIGNOF(type) alignof(type)
#else
#  define QWI_ALIGNOF(type) _Alignof(type)
#endif

/* ------------------------------------------------------------------------- */
/* Version, identity, ABI and capabilities                                   */
/* ------------------------------------------------------------------------- */

#define QWI_ABI_VERSION 1u

#define QWI_VERSION_MAJOR 0
#define QWI_VERSION_MINOR 4
#define QWI_VERSION_PATCH 0
#define QWI_VERSION_STRING "0.5.0"

/* Stable identity of this native library (not a path, not a package name). */
#define QWI_LIBRARY_ID "quirewise_image_sdk"

/* Maximum length of an instance or resource id, excluding the NUL.  This
 * matches the QWIR identifier bound so symbols survive text round trips
 * unchanged. */
#define QWI_ID_MAX 256

/* Limit defaults (selected when the corresponding options field is 0) and
 * hard ceilings (the largest value qwi_context_create accepts). */
#define QWI_DEFAULT_MAX_DIMENSION 8192u
#define QWI_HARD_MAX_DIMENSION 32768u
#define QWI_DEFAULT_MAX_PIXELS UINT64_C(16777216) /* 4096 * 4096 */
#define QWI_HARD_MAX_PIXELS UINT64_C(20000000)    /* Image decode ceiling */
#define QWI_DEFAULT_MAX_INSTANCES 64u
#define QWI_HARD_MAX_INSTANCES 4096u
#define QWI_DEFAULT_MAX_ENCODED_BYTES UINT64_C(134217728) /* 128 MiB */
#define QWI_HARD_MAX_ENCODED_BYTES UINT64_C(536870912)    /* 512 MiB */
#define QWI_DEFAULT_MAX_UNDO_DEPTH 32u
#define QWI_HARD_MAX_UNDO_DEPTH 256u

/* Stable status codes.  Existing numeric values never move; new codes may be
 * appended in a later ABI revision.  QWI_OK is 0; all failures are positive. */
typedef enum QwiStatus {
    QWI_OK = 0,
    QWI_E_INVALID_ARGUMENT = 1, /* NULL/misused argument, bad enum, bad handle kind */
    QWI_E_LIBRARY = 2,          /* wrong library identity reported to qwi_abi_check */
    QWI_E_ABI = 3,              /* ABI/version/structure size or alignment mismatch */
    QWI_E_CORRUPT = 4,          /* malformed, truncated or semantically invalid input */
    QWI_E_UNSUPPORTED = 5,      /* valid but unsupported format/operation/dialect */
    QWI_E_LIMIT = 6,            /* configured dimension/pixel/length/count limit */
    QWI_E_NOMEM = 7,            /* allocation failure */
    QWI_E_CLOSED = 8,           /* handle already released (or wrong context) */
    QWI_E_INTERNAL = 9,         /* unexpected internal state / invariant failure */
    QWI_E_STATE = 10,           /* operation not valid in the current state (undo.empty) */
    QWI_E_NOT_FOUND = 11,       /* unknown instance id */
    QWI_E_OUT_OF_RANGE = 12,    /* numeric argument outside its valid domain */
    QWI_E_FIDELITY = 13,        /* a lossy/limiting target cannot preserve the data
                                 * (JPEG export of non-opaque pixels); nothing written */
    QWI_E_CANCELLED = 14,       /* a preview read was cancelled */
    QWI_E_STALE = 15,           /* a browse job result was superseded (M6-3) */
    QWI_E_TIMEOUT = 16          /* a browse wait/shutdown timed out (M6-3) */
} QwiStatus;

/* Coarse stable failure family.  Values 1..11 match the Dart binding's
 * ImageFailure names in order; 12..15 cover additional C situations. */
typedef enum QwiErrorCategory {
    QWI_ERROR_NONE = 0,
    QWI_ERROR_INCOMPATIBLE_LIBRARY = 1,
    QWI_ERROR_MALFORMED = 2,
    QWI_ERROR_UNSUPPORTED = 3,
    QWI_ERROR_OUT_OF_RANGE = 4,
    QWI_ERROR_TOO_LARGE = 5,
    QWI_ERROR_CANCELLED = 6,     /* preview operation cancelled */
    QWI_ERROR_CLOSED = 7,
    QWI_ERROR_MISSING_DIALECT = 8,
    QWI_ERROR_FIDELITY_LOSS = 9, /* opaque-only target refused a lossy rewrite:
                                  * JPEG export of non-opaque pixels (QWI_E_FIDELITY) */
    QWI_ERROR_IO = 10,           /* short positional read */
    QWI_ERROR_INTERNAL = 11,
    QWI_ERROR_INVALID_ARGUMENT = 12,
    QWI_ERROR_MEMORY = 13,
    QWI_ERROR_STATE = 14,
    QWI_ERROR_NOT_FOUND = 15
} QwiErrorCategory;

/* ABI major compiled into the linked library. */
QWI_API unsigned int qwi_abi_version(void);

/* Stable library identity compiled into the linked library: always
 * QWI_LIBRARY_ID.  A loaded file that cannot report this identity is not this
 * library.  Never NULL, never freed. */
QWI_API const char *qwi_abi_library_id(void);

/* Release version of the linked library ("0.5.0"), never NULL, never freed. */
QWI_API const char *qwi_version_string(void);

/* Size and alignment of every public value structure that crosses the ABI.
 * The caller computes these from its own headers and passes them in
 * QwiAbiCheck; qwi_abi_check compares them with the library's compiled
 * sizeof/_Alignof values. */
typedef struct QwiPublicLayout {
    uint32_t context_options_size;
    uint32_t context_options_align;
    uint32_t abi_info_size;
    uint32_t abi_info_align;
    uint32_t abi_check_size;
    uint32_t abi_check_align;
    uint32_t error_info_size;
    uint32_t error_info_align;
    uint32_t instance_info_size;
    uint32_t instance_info_align;
    uint32_t buffer_info_size;
    uint32_t buffer_info_align;
    uint32_t capability_size;
    uint32_t capability_align;
} QwiPublicLayout;

/* Filled by qwi_abi_check() on success.  The caller allocates it; the library
 * writes the whole structure.  Strings are static and never freed. */
typedef struct QwiAbiInfo {
    uint32_t struct_size;    /* set by the library to sizeof(QwiAbiInfo) */
    uint32_t abi_version;    /* ABI major reported by the library */
    uint32_t version_major;
    uint32_t version_minor;
    uint32_t version_patch;
    uint32_t reserved;       /* always 0 */
    const char *library_id;      /* QWI_LIBRARY_ID */
    const char *version_string;  /* QWI_VERSION_STRING */
} QwiAbiInfo;

/* Caller-filled gate passed to qwi_abi_check().  Use QWI_ABI_CHECK_INIT and
 * then optionally set version_major to require a release-major generation
 * (0 means "do not check the release major; ABI major is always checked").
 * library_id must be QWI_LIBRARY_ID.  reserved must be 0. */
typedef struct QwiAbiCheck {
    uint32_t struct_size;        /* sizeof(QwiAbiCheck) */
    uint32_t abi_version;        /* QWI_ABI_VERSION */
    const char *library_id;      /* QWI_LIBRARY_ID, NUL-terminated */
    uint32_t version_major;      /* 0 = any release major; else required major */
    uint32_t reserved;           /* 0 */
    QwiPublicLayout layout;      /* sizes/aligns computed by the caller */
} QwiAbiCheck;

#define QWI_ABI_CHECK_INIT                                                       \
    {                                                                            \
        (uint32_t)sizeof(QwiAbiCheck), (uint32_t)QWI_ABI_VERSION,                \
            QWI_LIBRARY_ID, (uint32_t)QWI_VERSION_MAJOR, 0u,                     \
            {                                                                    \
                (uint32_t)sizeof(QwiContextOptions),                             \
                    (uint32_t)QWI_ALIGNOF(QwiContextOptions),                    \
                    (uint32_t)sizeof(QwiAbiInfo), (uint32_t)QWI_ALIGNOF(QwiAbiInfo), \
                    (uint32_t)sizeof(QwiAbiCheck), (uint32_t)QWI_ALIGNOF(QwiAbiCheck), \
                    (uint32_t)sizeof(QwiErrorInfo), (uint32_t)QWI_ALIGNOF(QwiErrorInfo), \
                    (uint32_t)sizeof(QwiInstanceInfo),                           \
                    (uint32_t)QWI_ALIGNOF(QwiInstanceInfo),                      \
                    (uint32_t)sizeof(QwiBufferInfo), (uint32_t)QWI_ALIGNOF(QwiBufferInfo), \
                    (uint32_t)sizeof(QwiCapability), (uint32_t)QWI_ALIGNOF(QwiCapability) \
            }                                                                    \
    }

/*
 * Validate that the loaded library is this product, at this ABI major, with
 * identical public structure sizes and alignments.  Call it before any other
 * structure-taking entry point when loading dynamically.
 *
 *   - expected == NULL -> QWI_E_INVALID_ARGUMENT (argument.null).
 *   - expected->struct_size != sizeof(QwiAbiCheck) -> QWI_E_ABI (abi.layout);
 *     no fields beyond struct_size are trusted in that case.
 *   - expected->abi_version != QWI_ABI_VERSION -> QWI_E_ABI (abi.version).
 *   - expected->reserved != 0 -> QWI_E_INVALID_ARGUMENT (abi.reserved).
 *   - expected->library_id == NULL or not strcmp(QWI_LIBRARY_ID) ->
 *     QWI_E_LIBRARY (abi.identity), never a fallback.
 *   - expected->version_major != 0 and != QWI_VERSION_MAJOR -> QWI_E_ABI
 *     (abi.version).
 *   - any QwiPublicLayout field differs from the library's compiled size or
 *     alignment -> QWI_E_ABI (abi.layout).
 *
 * On success *out_info (if non-NULL) is filled and QWI_OK is returned.  On
 * failure *out_info (if non-NULL) is zeroed.  out_info is optional.
 */
QWI_API QwiStatus qwi_abi_check(const QwiAbiCheck *expected, QwiAbiInfo *out_info);

/* One static capability entry.  Strings are static and never freed. */
typedef struct QwiCapability {
    const char *id;      /* stable lower-case dotted identifier */
    const char *summary; /* short English description */
} QwiCapability;

/*
 * Static, NULL-terminated table (the final entry has id == NULL) of the
 * capabilities this build actually implements and its test suite exercises.
 * Do not free the returned pointer.  Only tested features are published;
 * absence from the table means "not supported in ABI 1", not "unknown".
 * ABI 1 publishes:
 *   open.rgba8            qwi_from_rgba of tight straight RGBA8
 *   open.png.static8      static 8-bit PNG (colour types 0/2/3/4/6)
 *   open.ir.text          QWIR text, org.quirewise.image v1
 *   open.ir.binary        QWB binary, org.quirewise.image v1
 *   snapshot.immutable    snapshots are immutable views that outlive edits
 *   edit.duplicate        duplicate an instance, extending the canvas
 *   edit.grayscale        exact integer luma, alpha preserved
 *   edit.undo             restore the previous state including sharing
 *   render.rgba8          tight top-down straight RGBA8 render
 *   encode.png            static 8-bit RGBA PNG, lossless
 *   save.ir.text          self-contained QWIR text project
 *   save.ir.binary        self-contained QWB binary project
 */
QWI_API const QwiCapability *qwi_capabilities(void);

/* Stable lower-case token for a status ("ok", "invalid_argument", "library",
 * "abi", "corrupt", "unsupported", "limit", "nomem", "closed", "internal",
 * "state", "not_found", "out_of_range"); "unknown" otherwise.  Static. */
QWI_API const char *qwi_status_name(QwiStatus status);

/* Stable lower-case token for a category ("none", "incompatible_library",
 * "malformed", "unsupported", "out_of_range", "too_large", "cancelled",
 * "closed", "missing_dialect", "fidelity_loss", "io", "internal",
 * "invalid_argument", "memory", "state", "not_found"); "unknown" otherwise. */
QWI_API const char *qwi_error_category_name(QwiErrorCategory category);

/* ------------------------------------------------------------------------- */
/* Structured error information (thread-local last error)                    */
/* ------------------------------------------------------------------------- */

/*
 * Filled by qwi_error_get().  The caller allocates it; the library writes the
 * whole structure.  operation/message/detail point to thread-local storage
 * owned by the library: valid until the next qwi_* call on the same thread,
 * never freed by the caller.  When no error has been recorded (or the last
 * call succeeded), status is QWI_OK, category is QWI_ERROR_NONE, and
 * operation/message/detail are empty strings (never NULL).
 */
typedef struct QwiErrorInfo {
    uint32_t struct_size;    /* set by the library to sizeof(QwiErrorInfo) */
    QwiStatus status;
    QwiErrorCategory category;
    uint32_t reserved;       /* always 0 */
    const char *operation;   /* entry point name, e.g. "qwi_open_bytes" */
    const char *message;     /* human-readable English message */
    const char *detail;      /* stable machine token, e.g. "png.bit_depth" */
} QwiErrorInfo;

/* Copy the calling thread's last-error record into *out_info (if non-NULL)
 * and return its status (QWI_OK when none).  If out_info is NULL this just
 * returns the status. */
QWI_API QwiStatus qwi_error_get(QwiErrorInfo *out_info);

/* Convenience getters for the calling thread's last error.  Each returns an
 * empty string (never NULL) when no error is recorded. */
QWI_API const char *qwi_error_operation(void);
QWI_API const char *qwi_error_message(void);
QWI_API QwiErrorCategory qwi_error_category(void);

/* ------------------------------------------------------------------------- */
/* Context                                                                   */
/* ------------------------------------------------------------------------- */

/*
 * Context limits.  Zero fields select the defaults listed with the *_DEFAULT
 * macros above.  Nonzero values must not exceed the *_HARD_* ceiling.
 * QWI_CONTEXT_OPTIONS_INIT (or zero-initialisation followed by
 * struct_size/abi_version) selects all defaults.  There is no caller-supplied
 * allocator in ABI 1: the SDK uses the C heap.
 */
typedef struct QwiContextOptions {
    uint32_t struct_size;       /* sizeof(QwiContextOptions) */
    uint32_t abi_version;       /* QWI_ABI_VERSION */
    uint32_t max_dimension;     /* per-axis pixel limit for canvas and resources */
    uint32_t max_instances;     /* placement limit; also resource-object limit */
    uint32_t reserved;          /* must be 0 */
    uint64_t max_pixels;        /* pixel-count limit per canvas/resource */
    uint64_t max_encoded_bytes; /* input and output PNG/QWIR/QWB byte limit */
    uint64_t max_undo_depth;    /* retained undo states */
} QwiContextOptions;

#define QWI_CONTEXT_OPTIONS_INIT                                                 \
    {                                                                            \
        (uint32_t)sizeof(QwiContextOptions), (uint32_t)QWI_ABI_VERSION, 0u, 0u,  \
            0u, UINT64_C(0), UINT64_C(0), UINT64_C(0)                           \
    }

/*
 * Create a context.  options may be NULL to select all defaults.  On failure
 * *out_context is NULL and the structured error describes the cause; a
 * non-NULL options block is version checked (struct_size/abi_version ->
 * QWI_E_ABI, reserved != 0 -> QWI_E_INVALID_ARGUMENT, an unsupported limit
 * value -> QWI_E_OUT_OF_RANGE with detail options.<field>).
 */
QWI_API QwiStatus qwi_context_create(const QwiContextOptions *options,
                                     QwiContext **out_context);

/*
 * Release a context and every project, snapshot and buffer still attached to
 * it.  NULL is a no-op.  Do not release the same non-NULL context twice and
 * never use any of its handles afterwards.
 */
QWI_API void qwi_context_release(QwiContext *context);

/* ------------------------------------------------------------------------- */
/* Content entry points                                                      */
/* ------------------------------------------------------------------------- */

/*
 * Create a project from tightly packed, top-down, straight RGBA8 pixels.
 *
 *   - width and height must be > 0 (else QWI_E_OUT_OF_RANGE);
 *   - they must fit the context's max_dimension and max_pixels limits (else
 *     QWI_E_LIMIT);
 *   - size must equal width * height * 4 exactly, with no row padding (else
 *     QWI_E_OUT_OF_RANGE); the product is checked for overflow;
 *   - rgba == NULL -> QWI_E_INVALID_ARGUMENT; rgba == NULL with size 0 is
 *     still invalid.
 *
 * On success the project contains one instance "first" at (0, 0), order 0,
 * bound to resource "source", on a canvas of width x height.  Input bytes are
 * copied.  *out_project is set to NULL on failure.
 */
QWI_API QwiStatus qwi_from_rgba(QwiContext *context, uint32_t width, uint32_t height,
                                const uint8_t *rgba, size_t size,
                                QwiProject **out_project);

/*
 * Create a project from one static 8-bit PNG.  See the header comment for the
 * accepted subset.  The input is copied; it need not stay alive.  The project
 * is the same one-instance shape as qwi_from_rgba, with the canvas equal to
 * the PNG's pixel dimensions.
 *
 * Failures: NULL data -> QWI_E_INVALID_ARGUMENT; empty or truncated/corrupt
 * PNG -> QWI_E_CORRUPT; non-PNG -> QWI_E_UNSUPPORTED (png.signature); 16-bit
 * or other bit depth, unsupported colour type, APNG/acTL or multi-frame ->
 * QWI_E_UNSUPPORTED (png.bit_depth / png.color_type / png.animated /
 * png.multi_frame); size above max_encoded_bytes, dimensions above
 * max_dimension or pixel count above max_pixels -> QWI_E_LIMIT before
 * decoding.  A multi-frame PNG is never accepted as its first frame.
 */
QWI_API QwiStatus qwi_open_bytes(QwiContext *context, const uint8_t *data, size_t size,
                                 QwiProject **out_project);

/* QWIR text or QWB binary project encoding.  Version 1 of both wire formats
 * as produced by Quirewise IR 0.1 is supported; see qwi_save_ir(). */
typedef enum QwiIrEncoding {
    QWI_IR_TEXT = 1,
    QWI_IR_BINARY = 2
} QwiIrEncoding;

/*
 * Open a project from QWIR text or QWB binary bytes that use the
 * org.quirewise.image v1 dialect.  The input is copied/self-contained; no
 * path, file, include, native code or external reference is resolved.
 *
 * The document must contain exactly one Canvas, one Rgba8Image per distinct
 * resource, and one Placement per instance.  Instance ids are the Placement
 * object symbols (generated deterministically when anonymous) and resource
 * ids are the Rgba8Image object symbols; both retain their project-local
 * meaning, sharing and bindings across repeated save/open cycles.  Opening an
 * IR document starts with an empty undo history.
 *
 * Failures: NULL data -> QWI_E_INVALID_ARGUMENT; invalid encoding enum ->
 * QWI_E_INVALID_ARGUMENT; empty input -> QWI_E_CORRUPT (input.empty); size
 * above max_encoded_bytes -> QWI_E_LIMIT (input.too_large); syntactically or
 * structurally invalid QWIR/QWB, missing required properties, wrong value
 * kinds, non-integer or non-positive pixel dimensions, rgba length not
 * width*height*4, out-of-bounds placement, duplicate order, duplicate or
 * over-long ids, or a document without exactly one Canvas -> QWI_E_CORRUPT;
 * unknown types, objects outside the image dialect or a foreign dialect ->
 * QWI_E_UNSUPPORTED with category QWI_ERROR_MISSING_DIALECT; exceeding
 * configured limits -> QWI_E_LIMIT.  *out_project is NULL on failure.
 */
QWI_API QwiStatus qwi_open_ir(QwiContext *context, const uint8_t *data, size_t size,
                              QwiIrEncoding encoding, QwiProject **out_project);

/* Release a project (NULL or already released is a no-op).  Snapshots taken
 * from it remain readable until released. */
QWI_API void qwi_project_release(QwiProject *project);

/* ------------------------------------------------------------------------- */
/* Snapshots and editing                                                     */
/* ------------------------------------------------------------------------- */

/*
 * Capture the project's current state as a new immutable snapshot.  The
 * snapshot is independent of the project for lifetime purposes: later edits,
 * undo, or releasing the project do not change or invalidate it, and it stays
 * readable until qwi_snapshot_release() or qwi_context_release().
 * *out_snapshot is NULL on failure (for example QWI_E_CLOSED for a released
 * project).
 */
QWI_API QwiStatus qwi_snapshot(QwiProject *project, QwiSnapshot **out_snapshot);

/* Release a snapshot (NULL or already released is a no-op). */
QWI_API void qwi_snapshot_release(QwiSnapshot *snapshot);

/* One instance as reported by qwi_list_instances() and qwi_duplicate().
 * `id` and `resource` are NUL-terminated project-local identities.  `order`
 * is the paint order (ascending).  All fields are filled by the library. */
typedef struct QwiInstanceInfo {
    uint32_t struct_size;       /* set to sizeof(QwiInstanceInfo) */
    uint32_t reserved;          /* 0 */
    char id[QWI_ID_MAX];        /* instance id, e.g. "first" */
    char resource[QWI_ID_MAX];  /* bound resource id, e.g. "source" */
    int64_t x;                  /* canvas pixel x of the image's top-left */
    int64_t y;                  /* canvas pixel y of the image's top-left */
    int64_t order;              /* paint order, ascending; unique per snapshot */
} QwiInstanceInfo;

/*
 * List the snapshot's instances in ascending paint order.
 *
 *   - snapshot == NULL -> QWI_E_INVALID_ARGUMENT; released snapshot ->
 *     QWI_E_CLOSED; out_count == NULL -> QWI_E_INVALID_ARGUMENT.
 *   - *out_count receives the total number of instances on success and on
 *     QWI_E_LIMIT (capacity too small); it is 0 on every other failure.
 *   - Call with out_instances == NULL and capacity 0 to query the count, or
 *     with an array and capacity >= count to fill the first `count` entries.
 *   - If capacity < count the call returns QWI_E_LIMIT, sets *out_count to
 *     the required count and writes nothing.
 *   - If count > 0 and capacity > 0 then out_instances must be non-NULL
 *     (else QWI_E_INVALID_ARGUMENT).  Extra capacity beyond count is left
 *     untouched.  Each filled entry has struct_size set by the library.
 */
QWI_API QwiStatus qwi_list_instances(const QwiSnapshot *snapshot,
                                     QwiInstanceInfo *out_instances, size_t capacity,
                                     size_t *out_count);

/*
 * Clone the instance `instance_id` of the project's current state at (x, y),
 * bound to the SAME resource object (sharing preserved).  The clone gets
 * order = current maximum order + 1 and a new unique instance id; the canvas
 * is extended to the right and/or down so the clone lies inside it (it never
 * shrinks).  `out_instance` is optional (may be NULL) and receives the new
 * instance on success.  *out_instance is zeroed on failure.
 *
 *   - negative x or y -> QWI_E_OUT_OF_RANGE (geometry.negative);
 *   - unknown instance id -> QWI_E_NOT_FOUND (instance.not_found);
 *   - new extent above max_dimension / max_pixels or instance count above
 *     max_instances -> QWI_E_LIMIT;
 *   - released project -> QWI_E_CLOSED.
 * On success a new immutable state is published and the previous state is
 * recorded for qwi_undo.  On failure the project and *out_instance are
 * unchanged/NULL.
 */
QWI_API QwiStatus qwi_duplicate(QwiProject *project, const char *instance_id, int64_t x,
                                int64_t y, QwiInstanceInfo *out_instance);

/* Edit operations accepted by qwi_apply(). */
typedef enum QwiOperation {
    QWI_OPERATION_GRAYSCALE = 1 /* exact integer luma, alpha preserved */
} QwiOperation;

/*
 * Apply `operation` to the instance `instance_id` of the project's current
 * state, rebinding ONLY that instance to a newly created resource.
 *
 *   QWI_OPERATION_GRAYSCALE: for every pixel of the instance's current
 *   resource compute Y = (77*R + 150*G + 29*B + 128) >> 8 and store
 *   R = G = B = Y with A unchanged.  The result resource has the same width
 *   and height, a new unique resource id, and is bound only to the selected
 *   instance; all other instances keep their previous bindings (so instances
 *   that shared the old resource remain on it and stay shared with each
 *   other).  No colour management is performed.
 *
 *   - unknown operation value -> QWI_E_INVALID_ARGUMENT (argument.enum);
 *   - unknown instance id -> QWI_E_NOT_FOUND (instance.not_found);
 *   - allocation failure -> QWI_E_NOMEM with the project unchanged;
 *   - released project -> QWI_E_CLOSED.
 * On success a new immutable state is published and the previous state is
 * recorded for qwi_undo.  Existing snapshots are never modified.
 */
QWI_API QwiStatus qwi_apply(QwiProject *project, const char *instance_id,
                            QwiOperation operation);

/*
 * Restore the project's immediately previous state (including its resource
 * bindings and sharing) and remove that entry from the undo history.  The
 * state being left is discarded (no redo in ABI 1).  Empty history ->
 * QWI_E_STATE (undo.empty), project unchanged.  Released project ->
 * QWI_E_CLOSED.  Existing snapshots are never modified.
 */
QWI_API QwiStatus qwi_undo(QwiProject *project);

/* ------------------------------------------------------------------------- */
/* Canvas transforms (M3; all-or-nothing, recorded for undo)                  */
/* ------------------------------------------------------------------------- */

/*
 * Crop the canvas to the rectangle [x, x+width) x [y, y+height) in current
 * canvas pixel coordinates (origin top-left, x right, y down).  The new
 * canvas has size width x height; its origin is the old (x, y).
 *
 * Every instance is clipped to the crop rectangle:
 *   - a placement wholly inside keeps its id, order, resource object (same
 *     binding) and moves to (px - x, py - y);
 *   - a placement wholly outside the rectangle is dropped (possibly leaving
 *     an empty transparent canvas with zero instances);
 *   - a placement that straddles a crop edge keeps its id and order, moves to
 *     (ix0 - x, iy0 - y), and is rebound to a NEW resource holding exactly the
 *     intersected sub-rectangle [ix0, ix1) x [iy0, iy1) of its old resource.
 *     Placements that shared one old resource and intersect the rectangle in
 *     the same sub-rectangle share ONE new resource object (same derived id);
 *     different sub-rectangles get separate new resources.  Derived resource
 *     ids are "<old-id>-crop-<left>-<top>-<width>-<height>" (truncated to fit
 *     255 bytes, then made unique against all ids of the new state).
 * Uncovered canvas pixels in the rectangle remain transparent black.
 *
 * Placement x/y are int64 and width/height are uint32; coordinates are pixel
 * indices (edges at integer boundaries, no anti-aliasing or filtering).
 *
 *   - x < 0, y < 0, width == 0 or height == 0 -> QWI_E_OUT_OF_RANGE
 *     (crop.region);
 *   - x + width > canvas.width or y + height > canvas.height (also any
 *     coordinate that cannot fit the canvas) -> QWI_E_OUT_OF_RANGE
 *     (crop.out_of_bounds); never clamped;
 *   - allocation failure -> QWI_E_NOMEM;
 *   - released project -> QWI_E_CLOSED.
 * On success a new immutable state is published and the previous state is
 * recorded for qwi_undo.  On failure the project, its undo history and every
 * existing snapshot are unchanged and nothing is published.
 */
QWI_API QwiStatus qwi_crop(QwiProject *project, int64_t x, int64_t y, uint32_t width,
                           uint32_t height);

/*
 * Rotate the whole canvas clockwise by quick_quarters * 90 degrees.
 *
 * quick_quarters must be 1 (90 CW), 2 (180) or 3 (270 CW); any other value
 * (including 0) -> QWI_E_OUT_OF_RANGE (rotate.quarters), project unchanged.
 *
 * Canvas: W' = H, H' = W for 1 and 3 quarter-turns; unchanged for 2.
 * Every distinct resource object is replaced, in the new state, by one new
 * resource with the same resource id holding its rotated pixels; placements
 * that shared a resource keep sharing the one rotated resource and distinct
 * resources stay distinct.  Instances keep id, order and binding; their new
 * origins for old resource size w x h and old origin (px, py) are:
 *   1 (90 CW):   (H - py - h, px)
 *   2 (180):     (W - px - w, H - py - h)
 *   3 (270 CW):  (py, W - px - w)
 * Pixel mapping for old local (lx, ly) in [0,w) x [0,h):
 *   1: new local (h - 1 - ly, lx)      new size h x w
 *   2: new local (w - 1 - lx, h - 1 - ly)  new size w x h
 *   3: new local (ly, w - 1 - lx)      new size h x w
 * (so 1 and 3 swap the dimensions).  All four corners and every pixel byte
 * (R,G,B,A) move exactly; no interpolation, no alpha change.  The invariant
 * that every placement lies inside the canvas is preserved; the rotated
 * canvas covers exactly the rotated old coverage (uncovered stays 0,0,0,0).
 *
 * Dimensions and pixel count do not increase, so context limits are checked
 * defensively and succeed.  Allocation failure -> QWI_E_NOMEM.  Released
 * project -> QWI_E_CLOSED.  On success the previous state is undoable; on
 * failure project, history and snapshots are unchanged.
 */
QWI_API QwiStatus qwi_rotate(QwiProject *project, uint32_t quarter_turns);

/* Sampling modes for qwi_rotate_angle.  The numeric values are stable. */
typedef enum QwiRotateSampleMode {
    QWI_ROTATE_SAMPLE_NEAREST = 1,
    QWI_ROTATE_SAMPLE_BILINEAR = 2,
    QWI_ROTATE_SAMPLE_AREA = 3
} QwiRotateSampleMode;

typedef struct QwiRotateAngleParams {
    uint32_t struct_size;    /* 0 or sizeof(QwiRotateAngleParams) */
    uint32_t sample_mode;    /* 0 = BILINEAR; else QwiRotateSampleMode */
    double angle_degrees;    /* finite; positive clockwise in stored top-down pixels */
    uint32_t reserved[2];    /* must be 0 */
} QwiRotateAngleParams;

/* Initializes params to BILINEAR, angle 0, reserved 0 and struct_size set. */
QWI_API void qwi_rotate_angle_params_init(QwiRotateAngleParams *params);

/*
 * Rotate the whole project clockwise by an arbitrary finite angle.  The old
 * qwi_rotate() contract (exactly 1/2/3 quarter turns) is unchanged; this entry
 * accepts any angle and normalizes it modulo 360 (negative values normalize
 * upward).  Exact multiples of 90 degrees (within 1e-9) route to the lossless
 * quarter-turn path: 90/180/270 are byte-exact with the same canvas/resource/
 * placement rules as qwi_rotate(1/2/3); 0, 360, -360, ... are a documented
 * no-op returning QWI_OK without adding an undo revision.
 *
 * Other angles resample through Image -> ImgProc (RGBA8 straight alpha,
 * transparent corners).  The canvas is expanded to the symmetric bounding box
 *   outW = max(W, ceil(W*|cos|+H*|sin|)),
 *   outH = max(H, ceil(H*|sin|+W*|cos|)),
 * every distinct resource is rotated once to its own symmetric bound and
 * placements sharing it stay shared with the same resource id.  Placement
 * centres rotate about the canvas centre, and the new top-left is
 * llround(new_centre - new_size/2).  sample_mode 0/2 = BILINEAR, 1 = NEAREST,
 * 3 = AREA (rotated-matrix coverage subsampling).  One undoable revision is
 * created on success.  For exact 90-degree/0 routes the sample_mode is
 * validated but not used for resampling (the quarter-turn path is lossless);
 * sample_mode applies only to non-multiple angles.
 *
 * Failures: null project/params or bad struct_size/reserved ->
 * QWI_E_INVALID_ARGUMENT (argument.null / argument.invalid); non-finite or
 * invalid angle -> QWI_E_OUT_OF_RANGE (rotate.angle); bad sample_mode ->
 * QWI_E_INVALID_ARGUMENT (argument.enum); resulting dimension/pixel limits ->
 * QWI_E_LIMIT (limit.dimension / limit.pixels); allocation -> QWI_E_NOMEM;
 * released project -> QWI_E_CLOSED.  Failure leaves the project, history and
 * snapshots unchanged.
 */
QWI_API QwiStatus qwi_rotate_angle(QwiProject *project,
                                   const QwiRotateAngleParams *params);

/*
 * Scale the whole canvas and every resource by the exact rational factor
 * numerator / denominator (positive 32-bit integers; the fraction need not
 * be reduced).  Nearest-neighbour sampling, deterministic integer arithmetic,
 * no gamma/colour handling and no alpha premultiplication.
 *
 * Dimension rule (round half up, at least 1):
 *     scaled(v) = max(1, (v * numerator + denominator / 2) / denominator)
 * with the division exact (integer truncation) on 64-bit intermediates.
 * New canvas is W' = scaled(W), H' = scaled(H).  A new resource has
 * w' = scaled(w), h' = scaled(h).  If W' or H' exceeds max_dimension ->
 * QWI_E_LIMIT (limit.dimension); if W' * H' exceeds max_pixels ->
 * QWI_E_LIMIT (limit.pixels); nothing is allocated or published on rejection.
 *
 * Pixel sampling rule: destination pixel d on an axis of length v' samples
 *     s(d) = min(v - 1, floor(((2*d + 1) * denominator) / (2 * numerator)))
 * i.e. the source pixel containing the destination pixel's centre.  This is
 * exact nearest-neighbour replication for integer upscales (2x -> each source
 * pixel becomes a 2x2 block), centre sampling for downscales (1/2 of 16 ->
 * source indices 2, 6, 10, 14; 1/4 -> 2, 6, 10, 14 on 16 -> 4 pixels;
 * 1/4 of 4 -> 2), and a deterministic rational mapping otherwise.
 *
 * Placement rule: for old origin (px, py) and scaled resource w' x h',
 *     nx = floor((px * numerator + denominator / 2) / denominator)
 *     ny = floor((py * numerator + denominator / 2) / denominator)
 * then clamp right/bottom only: if nx + w' > W' then nx = W' - w'; if
 * ny + h' > H' then ny = H' - h'.  w' <= W' and h' <= H' always hold, so the
 * result is in-bounds and non-negative.  Instances keep id, order and their
 * resource binding; resources sharing an old object share the one new scaled
 * object and keep their resource id; distinct resources stay distinct.
 *
 *   - numerator == 0 or denominator == 0 -> QWI_E_OUT_OF_RANGE (scale.ratio);
 *   - derived dimensions above a context limit -> QWI_E_LIMIT as above;
 *   - allocation failure -> QWI_E_NOMEM (project unchanged);
 *   - released project -> QWI_E_CLOSED.
 * On success the previous state is undoable; on failure project, history and
 * all snapshots are unchanged.  Scale factor is applied to the canvas as a
 * whole; crop and rotate compose with it in call order.
 */
QWI_API QwiStatus qwi_scale(QwiProject *project, uint32_t numerator, uint32_t denominator);

/* ------------------------------------------------------------------------- */
/* Outputs                                                                   */
/* ------------------------------------------------------------------------- */

/* Format of a QwiBuffer returned by qwi_render/qwi_encode/qwi_save_ir. */
typedef enum QwiBufferFormat {
    QWI_BUFFER_RGBA8 = 1,    /* qwi_render: top-down tight straight RGBA8 */
    QWI_BUFFER_PNG = 2,      /* qwi_encode: static 8-bit RGBA PNG */
    QWI_BUFFER_IR_TEXT = 3,  /* qwi_save_ir(QWI_IR_TEXT): UTF-8 QWIR text */
    QWI_BUFFER_IR_BINARY = 4, /* qwi_save_ir(QWI_IR_BINARY): QWB bytes */
    QWI_BUFFER_JPEG = 5,     /* qwi_encode(QWI_OUTPUT_JPEG): lossy JPEG bytes */
    QWI_BUFFER_ICC = 6       /* qwi_metadata_icc_profile: inflated ICC profile bytes */
} QwiBufferFormat;

/* Filled by qwi_buffer_info().  The caller allocates it; the library writes
 * the whole structure.  width/height are the canvas dimensions for RGBA8,
 * PNG and IR buffers. */
typedef struct QwiBufferInfo {
    uint32_t struct_size; /* set by the library to sizeof(QwiBufferInfo) */
    uint32_t format;      /* QwiBufferFormat */
    uint32_t width;       /* pixels */
    uint32_t height;      /* pixels */
    uint64_t size;        /* byte length of the buffer data */
} QwiBufferInfo;

/*
 * Render the snapshot's canvas: width*height*4 bytes, rows top-down tightly
 * packed with no padding, channels R,G,B,A, straight (non-premultiplied)
 * alpha.  Instances are copied in ascending order; later instances overwrite
 * earlier pixels byte-for-byte; uncovered pixels are (0,0,0,0).
 * *out_buffer is NULL on failure.  The snapshot is not modified.
 */
QWI_API QwiStatus qwi_render(const QwiSnapshot *snapshot, QwiBuffer **out_buffer);

/* Render only a nonempty rectangle inside the canvas. Optional copied_bytes
 * counts actual RGBA placement copies, including overdraw, excluding clearing. */
QWI_API QwiStatus qwi_render_region(const QwiSnapshot *snapshot, uint32_t x, uint32_t y,
                                    uint32_t width, uint32_t height, uint64_t *copied_bytes,
                                    QwiBuffer **out_buffer);

/* Read-only previews are context-owned like projects. Indexes follow Image:
 * GIF/APNG/animated WebP display frames, TIFF pages, PSD composite at zero
 * followed by layers. Encoded input is copied once. Opening counts entries,
 * decoding only on read. A miss decodes the selected image (including any
 * required animation dependencies); a hit copies just the requested region.
 * Zero cache bytes disables retention. Cache limits cover pixel payloads only.
 * A preview does not certify lossless editability or original precision.
 * Encoded previews use Image pixels. RGB and gray results are expanded
 * with A=255. RGBA bytes retain the codec's alpha convention. GIF screens
 * can be flattened against a background. */
typedef struct QwiPreview QwiPreview;
/* source_bytes is logical size. read_bytes counts the encoded copy at
 * open or actual positional input, never internal codec scans. decoded_bytes
 * counts returned native rasters, copied_bytes counts published RGBA output.
 * All counters are local to the handle. Up to 16 resident decoded images. */
typedef struct QwiPreviewStats {
    uint64_t source_bytes, read_bytes, decoded_bytes, copied_bytes;
    uint64_t decodes, hits, evictions, cache_bytes, peak_cache_bytes, entries;
} QwiPreviewStats;

QWI_API QwiStatus qwi_preview_open(QwiContext *context, const uint8_t *bytes, size_t size,
                                   uint64_t cache_bytes, QwiPreview **out_preview,
                                   size_t *out_count);
/* Fork an encoded preview into another context before dispatching work.
 * Input and currently resident frames are shared by immutable reference.
 * Each handle has its own LRU order, byte budget, counters and cancellation.
 * No simultaneous access to either context during the fork. Thereafter one
 * context per thread can read, evict and release independently. Borrowed row
 * sources cannot be shared. A new handle starts with the source budget. */
QWI_API QwiStatus qwi_preview_share(const QwiPreview *preview, QwiContext *target,
                                    QwiPreview **out_preview);
/* A random-access source of tightly packed top-down RGBA8 pixels. The caller
 * keeps the source stable and alive through release. Return the byte count
 * supplied. A short read fails the entire operation. No reentrant operations
 * except cancel. This source has one index, no decoder and no raster cache. */
typedef size_t (*QwiReadAt)(void *user, uint64_t offset, uint8_t *dst, size_t size);
QWI_API QwiStatus qwi_preview_open_rows(QwiContext *context, uint32_t width, uint32_t height,
                                        QwiReadAt read_at, void *user, QwiPreview **out_preview);
/* All-zero rectangle requests the complete selected image. Other rectangles
 * must be nonempty and in bounds. A returned buffer survives preview release. */
QWI_API QwiStatus qwi_preview_read(QwiPreview *preview, size_t index, uint32_t x, uint32_t y,
                                   uint32_t width, uint32_t height, QwiBuffer **out_buffer);
QWI_API QwiStatus qwi_preview_timing(const QwiPreview *preview, size_t index,
                                     uint32_t *delay_ms, uint32_t *loops, int *has_loop);
QWI_API QwiStatus qwi_preview_stats(const QwiPreview *preview, QwiPreviewStats *out_stats,
                                    size_t stats_size);
QWI_API QwiStatus qwi_preview_set_budget(QwiPreview *preview, uint64_t cache_bytes);
/* Only cancel may run concurrently with read. Keep the handle alive until
 * both return. Cancellation is sticky until reset on the owning thread. */
QWI_API void qwi_preview_cancel(QwiPreview *preview);
QWI_API void qwi_preview_reset_cancel(QwiPreview *preview);
QWI_API void qwi_preview_release(QwiPreview *preview);

/* Targets accepted by qwi_encode(). */
typedef enum QwiOutputFormat {
    QWI_OUTPUT_PNG = 1,  /* static 8-bit RGBA PNG, lossless, alpha preserved */
    QWI_OUTPUT_JPEG = 2  /* lossy JPEG, opaque canvases only (alpha == 255) */
} QwiOutputFormat;

/*
 * Encode the snapshot's rendered raster.
 *
 *   QWI_OUTPUT_PNG: a static, 8-bit-per-channel, colour-type-6 RGBA PNG
 *   (straight alpha, no animation, no ancillary metadata promises).  The
 *   encoded bytes are lossless for the rendered RGBA8 pixels: decoding the
 *   PNG yields the same width, height and rgba bytes.
 *
 *   QWI_OUTPUT_JPEG: lossy JPEG encoded through Image's pixels API from the
 *   rendered RGB bytes.  The rendered canvas must be fully opaque: every
 *   pixel alpha must be 255.  If any pixel has alpha != 255 the call returns
 *   QWI_E_FIDELITY with category QWI_ERROR_FIDELITY_LOSS and detail
 *   encode.jpeg.alpha_not_opaque, writes no output and never drops alpha,
 *   composites onto a background, premultiplies or substitutes PNG.  On
 *   success the buffer format is QWI_BUFFER_JPEG, width/height are the canvas
 *   size, and the bytes are a JPEG (SOI..EOI) at Image's built-in JPEG
 *   quality/subsampling (no quality control is exposed by the Image ABI).
 *   Decoding it back is lossy (for example a solid opaque-red 16x16 canvas
 *   round-trips within a few units per channel; saturated multi-colour
 *   content can differ substantially).  The JPEG carries no EXIF/ICC/XMP/COM
 *   metadata and no orientation; APP0 JFIF is the codec's own header.
 *
 * Unknown target -> QWI_E_INVALID_ARGUMENT.  Exceeding max_encoded_bytes or
 * the encoder's limits -> QWI_E_LIMIT.  Opaque JPEG input requires a
 * JPEG-capable Image build; if its encoder reports unsupported ->
 * QWI_E_UNSUPPORTED (encode.unsupported).  *out_buffer is NULL on failure.
 */
QWI_API QwiStatus qwi_encode(const QwiSnapshot *snapshot, QwiOutputFormat target,
                             QwiBuffer **out_buffer);

/* ------------------------------------------------------------------------- */
/* Diagnostics (M3): provenance, loss, metadata and orientation facts         */
/* ------------------------------------------------------------------------- */

/* Where a state's pixels came from (per open / creation; not serialised into
 * QWIR/QWB, so reopening a saved project starts with QWI_SOURCE_IR_*). */
typedef enum QwiSourceFormat {
    QWI_SOURCE_RGBA8 = 1,    /* qwi_from_rgba */
    QWI_SOURCE_PNG = 2,      /* qwi_open_bytes on PNG */
    QWI_SOURCE_JPEG = 3,     /* qwi_open_bytes on JPEG */
    QWI_SOURCE_IR_TEXT = 4,  /* qwi_open_ir(QWI_IR_TEXT) */
    QWI_SOURCE_IR_BINARY = 5 /* qwi_open_ir(QWI_IR_BINARY) */
} QwiSourceFormat;

/* QwiSnapshotDiagnostics.flags bits. */
#define QWI_SNAPSHOT_INFO_LOSSY_SOURCE (1u << 0) /* pixels came from a lossy decode (JPEG) */
#define QWI_SNAPSHOT_INFO_EXIF_ORIENTATION (1u << 1) /* EXIF orientation tag is present with a
                                                      * value in 2..8; it is NOT applied */
#define QWI_SNAPSHOT_INFO_METADATA_DISCARDED (1u << 2) /* input carried JPEG APP1..APP15 or
                                                        * COM metadata that is not represented
                                                        * by the project (EXIF, XMP, ICC, ...) */
#define QWI_SNAPSHOT_INFO_OPAQUE (1u << 3) /* every pixel of the current rendered canvas has
                                            * alpha == 255 (so JPEG export is allowed) */

/* Filled by qwi_snapshot_diagnostics().  All fields are set by the library;
 * struct_size is set to sizeof(QwiSnapshotDiagnostics).  exif_orientation is
 * the raw EXIF Orientation tag value 0..8 (0 when absent/unreadable); values
 * 2..8 set QWI_SNAPSHOT_INFO_EXIF_ORIENTATION and are never applied to the
 * pixels.  source_format is one of QwiSourceFormat; it describes how the
 * state was opened/created and is preserved across edits, undo, crop, rotate
 * and scale of that project (IR reopen has QWI_SOURCE_IR_*).  flags combine
 * QWI_SNAPSHOT_INFO_* and are computed for this snapshot state (OPAQUE
 * reflects the current canvas coverage and alpha, not the source). */
typedef struct QwiSnapshotDiagnostics {
    uint32_t struct_size;       /* set by the library to sizeof(QwiSnapshotDiagnostics) */
    uint32_t flags;             /* QWI_SNAPSHOT_INFO_* bitmask */
    uint32_t source_format;     /* QwiSourceFormat */
    uint32_t exif_orientation;  /* raw EXIF Orientation (0 absent, 1..8 tag value); never applied */
} QwiSnapshotDiagnostics;

/*
 * Report the snapshot's provenance, loss, metadata and orientation facts and
 * whether its current rendered canvas is fully opaque.  OPAQUE is false for
 * any canvas pixel with alpha != 255, including uncovered transparent canvas
 * pixels.  Snapshot state is immutable, so repeated calls return the same
 * values.  *out_info is zeroed on failure.  NULL snapshot or out_info ->
 * QWI_E_INVALID_ARGUMENT (argument.null); released snapshot -> QWI_E_CLOSED;
 * OOM while checking opacity -> QWI_E_NOMEM.  Never modifies the snapshot.
 */
QWI_API QwiStatus qwi_snapshot_diagnostics(const QwiSnapshot *snapshot,
                                            QwiSnapshotDiagnostics *out_info);

/* QwiEncodeDiagnostics.flags bits. */
#define QWI_ENCODE_INFO_LOSSY (1u << 0) /* target is lossy (JPEG); PNG is lossless */
#define QWI_ENCODE_INFO_REQUIRES_OPAQUE (1u << 1) /* every rendered alpha must be 255 or the
                                                    * encode fails with QWI_E_FIDELITY */
#define QWI_ENCODE_INFO_METADATA_FREE (1u << 2) /* output carries no EXIF/ICC/XMP/COM metadata;
                                                  * PNG: only IHDR/IDAT/IEND chunks; JPEG:
                                                  * codec's JFIF APP0 plus frame/coding segments */
#define QWI_ENCODE_INFO_ORIENTATION_IGNORED (1u << 3) /* EXIF orientation is neither applied to
                                                        * pixels nor written to the output */

/* Filled by qwi_encode_diagnostics().  Describes what qwi_encode(target) does
 * to the rendered canvas, independent of any snapshot: format echoes the
 * target, flags combine QWI_ENCODE_INFO_*.  For ABI 1:
 *   QWI_OUTPUT_PNG:  METADATA_FREE | ORIENTATION_IGNORED
 *   QWI_OUTPUT_JPEG: LOSSY | REQUIRES_OPAQUE | METADATA_FREE | ORIENTATION_IGNORED
 * Unknown target -> QWI_E_INVALID_ARGUMENT (argument.enum). */
typedef struct QwiEncodeDiagnostics {
    uint32_t struct_size; /* set by the library to sizeof(QwiEncodeDiagnostics) */
    uint32_t format;      /* QwiOutputFormat echoed */
    uint32_t flags;       /* QWI_ENCODE_INFO_* bitmask */
    uint32_t reserved;    /* 0 */
} QwiEncodeDiagnostics;

/*
 * Report target loss, opacity precondition, metadata and orientation policy
 * for qwi_encode().  Stateless (no context/snapshot needed).  *out_info must
 * be non-NULL (QWI_E_INVALID_ARGUMENT argument.null otherwise); it is zeroed
 * before validation and filled only on success.  Unknown target ->
 * QWI_E_INVALID_ARGUMENT (argument.enum).  Never modifies any handle.
 */
QWI_API QwiStatus qwi_encode_diagnostics(QwiOutputFormat target,
                                          QwiEncodeDiagnostics *out_info);

/*
 * Serialise the snapshot as a self-contained project document.
 *
 *   QWI_IR_TEXT:   UTF-8 QWIR text (not NUL-terminated; size is exact).
 *   QWI_IR_BINARY: QWB binary.
 *
 * The document uses the org.quirewise.image v1 dialect in module "image":
 * one Canvas, one Rgba8Image object per distinct resource (its bytes embedded
 * once, as a block), and one Placement per instance referencing the same
 * resource object it shared before saving.  Instance and resource ids, paint
 * orders, coordinates and pixel bytes are preserved, so reopening with
 * qwi_open_ir keeps sharing and distinct bindings and allows further edits
 * (duplicate, apply, undo) without any source file.  Re-saving a reopened
 * snapshot produces byte-identical output for both encodings.
 *
 * Output larger than max_encoded_bytes -> QWI_E_LIMIT; encoding failure ->
 * QWI_E_INTERNAL / QWI_E_CORRUPT with a specific detail.  *out_buffer is
 * NULL on failure.
 */
QWI_API QwiStatus qwi_save_ir(const QwiSnapshot *snapshot, QwiIrEncoding encoding,
                              QwiBuffer **out_buffer);

/*
 * Borrow the buffer's bytes.  Returns a pointer valid until the buffer is
 * released; *out_size (if non-NULL) receives the byte length.  Returns NULL
 * and records QWI_E_CLOSED for a released buffer or QWI_E_INVALID_ARGUMENT
 * for NULL.  The caller must not free or modify the returned pointer.
 */
QWI_API const uint8_t *qwi_buffer_data(const QwiBuffer *buffer, size_t *out_size);

/*
 * Fill *out_info with the buffer's format, canvas dimensions and byte size.
 * Returns QWI_OK, or QWI_E_INVALID_ARGUMENT for NULL arguments and
 * QWI_E_CLOSED for a released buffer (with *out_info zeroed when non-NULL).
 */
QWI_API QwiStatus qwi_buffer_info(const QwiBuffer *buffer, QwiBufferInfo *out_info);

/*
 * Release a buffer (NULL or already released is a no-op).  This is the only
 * supported way to release buffer bytes; the creating library frees them.
 */
QWI_API void qwi_buffer_release(QwiBuffer *buffer);

#ifdef __cplusplus
}
#endif

/* M6 read-only browse additions (ABI major 1, append-only): source/probe,
 * frame facts and thumbnails.  qwi_browse.h includes this header itself, so
 * including either header is enough. */
#include "quirewise/image_sdk/qwi_browse.h"

#endif /* QUIREWISE_IMAGE_SDK_QWI_H */
