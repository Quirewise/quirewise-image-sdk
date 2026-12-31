/*
 * Quirewise Image SDK - read-only browse API (M6, ABI major 1).
 *
 * This header is included at the end of <quirewise/image_sdk/qwi.h>; including
 * either header is enough.  Everything here is appended to ABI major 1:
 * existing symbols, status values, structures and semantics are unchanged.
 * New symbols are exported through quirewise_image_sdk.def / .map, advertised
 * by capability ids and gated by qwi_browse_abi_check().
 *
 * The browse API is read-only.  It never edits a project, never writes QWIR
 * and never certifies lossless editability.  Editing (qwi_open_bytes etc.)
 * keeps its own rules: static 8-bit PNG / JPEG only and EXIF orientation is
 * never applied there.  Browse decoding of an EXIF-oriented JPEG reports the
 * display dimensions after orientation and qwi_source_thumbnail() applies it
 * when QWI_ORIENTATION_APPLY is selected (the default).
 *
 * Content model
 *
 * QwiSource is an opaque, context-owned handle to immutable encoded input
 * (qwi_source_open_bytes copies the bytes unless QWI_SOURCE_OPEN_BORROW is
 * set) or to a host-locatable positional reader (qwi_source_open_readat).
 * It is the single input object for probe/info, frame information, sharing
 * and thumbnails.  Formats are recognised by content, never by file name.
 *
 * Pixels returned by the browse API are straight (non-premultiplied) RGBA8,
 * rows top-down, tightly packed, A = 255 where the source has no alpha.
 * Coordinates are integer pixels, origin top-left.  "Stored" coordinates are
 * the pre-orientation pixels; "display" coordinates are post-orientation.
 *
 * Colours are codec sample values (QWI_COLOUR_CODEC_RGBA8): no ICC profile or
 * other colour management is applied.  QwiSourceInfo.limitations reports
 * facts that limit exactness for the selected input, in particular
 * QWI_LIMIT_ALPHA_NOT_PRESERVED when the decoder flattens source alpha
 * (TIFF ExtraSamples=1 associated alpha is flattened; ExtraSamples=2 straight
 * alpha and GIF transparency are preserved since m63).  A thumbnail request that needs exact alpha
 * (QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT) fails with QWI_E_UNSUPPORTED and the
 * detail "alpha.unsupported" for such inputs instead of silently returning
 * flattened pixels.  Without that option the flattening is reported through
 * QwiThumbnailInfo.limitations; it is never hidden.
 *
 * Probe / classification
 *
 * qwi_probe_bytes() classifies content without decoding pixels and returns
 * QWI_OK for every classification (the result is QwiSourceInfo.detect):
 *   QWI_DETECT_UNKNOWN            not a recognised image container
 *   QWI_DETECT_SUPPORTED          recognised with a working browse path
 *   QWI_DETECT_KNOWN_UNSUPPORTED  recognised container, no browse path
 *   QWI_DETECT_CORRUPT            recognised header/container is invalid
 * Probe never allocates pixel rasters; it only parses headers/directories.
 *
 * qwi_source_open_bytes()/qwi_source_open_readat() accept only
 * QWI_DETECT_SUPPORTED input and report the classification in the error:
 *   QWI_E_UNSUPPORTED + detail "probe.unknown_format"
 *   QWI_E_UNSUPPORTED + detail "probe.known_unsupported"
 *   QWI_E_CORRUPT     + detail "probe.corrupt" (truncated, zero dimension, ...)
 *   QWI_E_CORRUPT     + detail "input.empty" for zero-length input
 *   QWI_E_LIMIT       + detail "limit.dimension" / "limit.pixels" when the
 *                     parsed header dimensions exceed the context limits.
 *                     This check happens before any pixel allocation.
 * Extension names are never consulted.
 *
 * A positional reader (qwi_source_open_readat) uses the existing QwiReadAt
 * callback shape: size_t (*)(void *user, uint64_t offset, uint8_t *dst,
 * size_t size) returns the number of bytes supplied.  The reader must:
 *   - never be asked for bytes at or beyond total_size by the library; the
 *     wrapper clamps requests to the logical size and rejects offset >
 *     total_size (and offset + size overflow) without calling the callback;
 *   - supply fewer than requested bytes only at end of input.  A short read
 *     that ends before total_size is reported as QWI_E_CORRUPT with category
 *     QWI_ERROR_IO and detail "source.short_read"; a short read that reaches
 *     exactly total_size is treated as end-of-file and normally ends as a
 *     classification error (QWI_DETECT_CORRUPT / probe.corrupt).
 * The callback is called synchronously from the calling thread.
 *
 * QwiSourceInfo.requested_bytes / read_bytes are handle-local counters of
 * what the source's reader was asked for and what it supplied.  For a copied
 * (open_bytes default) source the initial copy counts as total_bytes read; for
 * a borrowed or readat source only actual reader requests count.  After
 * qwi_source_share() the new handle has its own counters starting at zero and
 * the shared input (if it was already parsed) is not read again.
 *
 * Frames, pages, layers and covers
 *
 * Frame indexes are the SDK's addressable index space 0 .. frame_count-1.
 * QwiFrameInfo.kind says what an index is.  A default image that is a
 * separate cover outside an animation is index 0 with kind QWI_FRAME_COVER;
 * the animation frames follow at 1 .. animation_frame_count.  The cover is
 * never counted in animation_frame_count.  When the default image is itself
 * animation frame 0 (first APNG fcTL before IDAT), index 0 is
 * QWI_FRAME_ANIMATION and has_cover is false.  Other mappings:
 *   static image            index 0 DEFAULT
 *   GIF / animated WebP     indexes 0..n-1 ANIMATION
 *   multi-page TIFF         indexes 0..n-1 PAGE (independent page geometry)
 *   layered PSD/PSB         index 0 COMPOSITE, 1..n LAYER
 * A cover-only source (animation_frame_count == 0 but has_cover) does not
 * claim animation support.  qwi_source_frame_info() works from parsed
 * sequence metadata only and never decodes pixels.
 *
 * QwiFrameInfo.width/height are the natural raster size of that frame/page
 * (for an APNG frame this is its fcTL bounding rectangle, with x/y the offset
 * on the display canvas); display_width/display_height are the composed
 * canvas dimensions.  delay_ms/loops/has_loop are animation timing; loops == 0
 * with has_loop == 1 means an infinite loop, has_loop == 0 means no loop
 * metadata (a finite animation without a loop extension).  delay_ms and loop
 * fields are 0 when they do not apply.
 *
 * An index >= frame_count is rejected with QWI_E_OUT_OF_RANGE and detail
 * "frame.index".
 *
 * Thumbnails
 *
 * qwi_source_thumbnail() returns a new QwiBuffer (QWI_BUFFER_RGBA8, owned by
 * the context like every other buffer) and fills QwiThumbnailInfo.  The
 * buffer stays valid after the source is released, until
 * qwi_buffer_release() or qwi_context_release().
 *
 * Fit (display-oriented source dimensions dw x dh, box bw x bh): no upscale.
 *   if dw <= bw and dh <= bh: output = dw x dh
 *   else f = min(bw/dw, bh/dh); output = max(1, floor(dw*f + 0.5)) x
 *                                            max(1, floor(dh*f + 0.5))
 * NEAREST mapping for an output pixel dx: sx = min(dw - 1,
 * floor((2*dx+1)*dw / (2*out_w))) applied to the display-oriented pixels,
 * the same on y.  QWI_THUMB_NEAREST is the only interpolation implemented and
 * advertised in this ABI revision.  QwiThumbnailInfo.source says truthfully
 * which decoding path produced the pixels:
 *   QWI_THUMB_FULL_DECODE_SAMPLED  full frame decoded, then sampled
 *   QWI_THUMB_REDUCED_DECODE       codec reduced-scale decode + sampling
 *   QWI_THUMB_EMBEDDED             embedded thumbnail item decoded
 * QWI_THUMB_EMBEDDED / REDUCED_DECODE are only ever reported when that path
 * actually ran; the baseline implementation always uses
 * FULL_DECODE_SAMPLED.  orientation_applied reports whether the EXIF
 * orientation was applied for this output.
 *
 * A zero box side takes the other side's value (square box); both zero is
 * QWI_E_OUT_OF_RANGE ("thumbnail.box").  A frame index outside the source is
 * QWI_E_OUT_OF_RANGE ("frame.index").  Unsupported interpolation/colour
 * policy/orientation policy values are QWI_E_INVALID_ARGUMENT ("argument.enum").
 *
 * Ownership, lifetime and threads
 *
 * Like previews, QwiSource handles are context-owned: qwi_source_release()
 * is idempotent, NULL is a no-op, a released handle returns QWI_E_CLOSED
 * ("closed.handle") from operations, and qwi_context_release() frees any
 * source still attached to the context.  Output handles follow the common
 * rule: every fallible call clears its outputs on failure and publishes them
 * only on QWI_OK.  qwi_source_share() works for copied byte sources only: the
 * new handle belongs to the target context, shares the immutable content and
 * parsed facts, has its own counters, and keeps working after the original
 * context is released.  Borrowed-byte and positional-reader sources cannot be
 * shared (QWI_E_UNSUPPORTED, "source.not_shareable"); the caller must keep a
 * borrowed input or a positional reader alive and unchanged until the source
 * (or every handle derived from it) is released.
 *
 * A context is still not internally synchronized: do not call two entry
 * points for the same context concurrently.  QwiSource handles live in one
 * context (except shared copies in their own target context).
 *
 * Structures and ABI gate
 *
 * Every new structure starts with uint32_t struct_size; uint32_t version; and
 * reserved fields that must be zero.  Callers set struct_size to
 * sizeof(the structure) and version to QWI_BROWSE_API_VERSION (and use the
 * *_INIT macros where provided).  A mismatch is QWI_E_ABI with detail
 * "browse.struct_size", "browse.version" or "browse.reserved".  Output
 * structures are filled completely by the library on success.
 *
 * qwi_browse_abi_check() compares the caller's sizes/alignments for every new
 * public structure against the library's compiled values plus the base ABI
 * major (QWI_ABI_VERSION) and QWI_BROWSE_API_VERSION.  It is the browse
 * counterpart of qwi_abi_check() and does not replace it: bindings still call
 * qwi_abi_check() for the original structures first.  qwi_browse_abi_check()
 * never looks at the loaded file name.
 */

#ifndef QUIREWISE_IMAGE_SDK_QWI_BROWSE_H
#define QUIREWISE_IMAGE_SDK_QWI_BROWSE_H

#include <stddef.h>
#include <stdint.h>

#include "quirewise/image_sdk/qwi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Version of this browse surface.  Independent of QWI_ABI_VERSION (1) and of
 * product release numbers; appended fields/symbols keep version 1. */
#define QWI_BROWSE_API_VERSION 1u

/* Opaque, context-owned source handle.  Never allocate, dereference or free
 * it yourself; release with qwi_source_release(). */
typedef struct QwiSource QwiSource;

/* Result of content classification (QwiSourceInfo.detect). */
typedef enum QwiDetect {
    QWI_DETECT_UNKNOWN = 0,           /* not recognised as an image container */
    QWI_DETECT_SUPPORTED = 1,         /* recognised, browse path available */
    QWI_DETECT_KNOWN_UNSUPPORTED = 2, /* recognised container, no browse path */
    QWI_DETECT_CORRUPT = 3            /* recognised header/container is invalid */
} QwiDetect;

/* Broad container/sequence kind of a source. */
typedef enum QwiSequenceKind {
    QWI_SEQUENCE_SINGLE = 0,    /* one image */
    QWI_SEQUENCE_ANIMATION = 1, /* timed animation frames */
    QWI_SEQUENCE_PAGES = 2,     /* independent pages (e.g. multi-page TIFF) */
    QWI_SEQUENCE_LAYERS = 3     /* composite plus layers (PSD/PSB) */
} QwiSequenceKind;

/* What the default/primary image of the source is. */
typedef enum QwiDefaultRole {
    QWI_DEFAULT_ONLY = 0,                   /* the single image */
    QWI_DEFAULT_ANIMATION_FRAME0 = 1,       /* default image is animation frame 0 */
    QWI_DEFAULT_COVER_OUTSIDE_ANIMATION = 2,/* separate cover, not an animation frame */
    QWI_DEFAULT_COMPOSITE = 3,              /* PSD/PSB composite */
    QWI_DEFAULT_PAGE0 = 4,                  /* first page */
    QWI_DEFAULT_LAYER = 5                   /* a layer (no separate default) */
} QwiDefaultRole;

/* Kind of one addressable frame index (QwiFrameInfo.kind). */
typedef enum QwiFrameKind {
    QWI_FRAME_DEFAULT = 0,   /* the single still image */
    QWI_FRAME_COVER = 1,     /* default image outside an animation */
    QWI_FRAME_ANIMATION = 2, /* one displayed animation frame */
    QWI_FRAME_PAGE = 3,      /* one page of a multi-page container */
    QWI_FRAME_LAYER = 4,     /* one layer */
    QWI_FRAME_COMPOSITE = 5  /* flattened composite (index 0 of layered files) */
} QwiFrameKind;

/* Alpha semantics of the decoded RGBA8 pixels.  QWI_ALPHA_LOST means the
 * source carries transparency but the browse decoder flattens it (TIFF
 * ExtraSamples=1 associated alpha; ExtraSamples=2 straight alpha and GIF
 * transparency are preserved since m63): alpha is not preserved and
 * QWI_LIMIT_ALPHA_NOT_PRESERVED is set. */
typedef enum QwiAlphaKind {
    QWI_ALPHA_NONE = 0,       /* opaque: every output alpha is 255 */
    QWI_ALPHA_STRAIGHT = 1,   /* straight (non-premultiplied) alpha */
    QWI_ALPHA_ASSOCIATED = 2, /* codec returns associated alpha (documented, not converted) */
    QWI_ALPHA_UNKNOWN = 3,    /* not reported by the parser */
    QWI_ALPHA_LOST = 4        /* source alpha exists but is flattened by the decoder */
} QwiAlphaKind;

/* Orientation policy for browse (display-oriented) requests. */
typedef enum QwiOrientationPolicy {
    QWI_ORIENTATION_STORED = 0, /* stored pixels: never apply EXIF orientation */
    QWI_ORIENTATION_APPLY = 1   /* display pixels: apply orientation once unless the
                                 * decoder already returned upright pixels */
} QwiOrientationPolicy;

/* Colour policy.  Only codec sample values are supported in this ABI
 * revision: no ICC profile, gamma or other colour management is applied. */
typedef enum QwiColourPolicy {
    QWI_COLOUR_CODEC_RGBA8 = 1 /* decoded codec samples expanded to RGBA8 */
} QwiColourPolicy;

/* Thumbnail interpolation.  Only NEAREST is implemented and advertised. */
typedef enum QwiThumbnailInterpolation {
    QWI_THUMB_NEAREST = 1
} QwiThumbnailInterpolation;

/* Which path produced a thumbnail.  Only values that actually ran are
 * reported.  M6-1 always uses QWI_THUMB_FULL_DECODE_SAMPLED. */
typedef enum QwiThumbSource {
    QWI_THUMB_FULL_DECODE_SAMPLED = 1, /* full frame decoded, then sampled */
    QWI_THUMB_REDUCED_DECODE = 2,      /* codec reduced-scale decode + sampling */
    QWI_THUMB_EMBEDDED = 3             /* embedded thumbnail item decoded */
} QwiThumbSource;

/* QwiSourceInfo.operations bits: what this source/format can do. */
#define QWI_OP_DECODE_FULL (1u << 0)      /* whole still/default image decode */
#define QWI_OP_DECODE_FRAME (1u << 1)     /* frame/page/layer index decode */
#define QWI_OP_TIMING (1u << 2)           /* delay/loop information is available */
#define QWI_OP_THUMBNAIL (1u << 3)        /* qwi_source_thumbnail */
#define QWI_OP_ORIENTATION (1u << 4)      /* EXIF orientation transform is available */
#define QWI_OP_REDUCED_SCALE (1u << 5)    /* codec reduced-scale decode is available */
#define QWI_OP_EMBEDDED_THUMB (1u << 6)   /* an embedded thumbnail item exists */
#define QWI_OP_REGION_NATIVE (1u << 7)    /* M7: a codec-native region/stream path may exist;
                                           * per-request availability is reported by
                                           * qwi_view_path (path/fallback), never guessed */

/* QwiSourceInfo.flags: facts about this input. */
#define QWI_SOURCE_FLAG_ANIMATED (1u << 0)
#define QWI_SOURCE_FLAG_MULTI_PAGE (1u << 1)
#define QWI_SOURCE_FLAG_LAYERED (1u << 2)
#define QWI_SOURCE_FLAG_HAS_COVER (1u << 3)
#define QWI_SOURCE_FLAG_HAS_EMBEDDED_THUMBNAIL (1u << 4)
#define QWI_SOURCE_FLAG_ORIENTATION_APPLIED (1u << 5) /* decoded pixels are already upright */
#define QWI_SOURCE_FLAG_ORIENTATION_WILL_APPLY (1u << 6) /* browse applies the raw tag */
#define QWI_SOURCE_FLAG_CONTENT_TAG_KNOWN (1u << 7) /* content_tag is computed from all bytes */
#define QWI_SOURCE_FLAG_READER_BACKED (1u << 8)     /* opened with qwi_source_open_readat */
#define QWI_SOURCE_FLAG_BORROWED_BYTES (1u << 9)    /* QWI_SOURCE_OPEN_BORROW was used */

/* QwiSourceInfo.limitations / QwiThumbnailInfo.limitations / format table:
 * facts that limit exactness.  Never silently omitted. */
#define QWI_LIMIT_ALPHA_NOT_PRESERVED (1u << 0) /* decoder flattens source transparency */
#define QWI_LIMIT_COLOUR_UNMANAGED (1u << 1)    /* no ICC/gamma/colour management applied */
#define QWI_LIMIT_BIT_DEPTH_REDUCED (1u << 2)   /* source precision > 8 normalised to 8 */

/* QwiSourceInfo: parse-only facts about a source.  Fill struct_size/version
 * (QWI_SOURCE_INFO_INIT) before calling qwi_probe_bytes/qwi_source_info. */
typedef struct QwiSourceInfo {
    uint32_t struct_size;      /* sizeof(QwiSourceInfo), set by the caller */
    uint32_t version;          /* QWI_BROWSE_API_VERSION */
    uint32_t detect;           /* QwiDetect */
    uint32_t sequence_kind;    /* QwiSequenceKind */
    uint32_t default_role;     /* QwiDefaultRole */
    uint32_t alpha;            /* QwiAlphaKind */
    uint32_t colour_policy;    /* QwiColourPolicy */
    uint32_t stored_width;     /* pixels before orientation */
    uint32_t stored_height;
    uint32_t display_width;    /* pixels after orientation (display coordinates) */
    uint32_t display_height;
    uint32_t orientation;      /* raw EXIF/TIFF tag: 0 absent/unknown, 1..8 */
    uint32_t bit_depth;        /* source sample precision in bits; 0 unknown */
    uint32_t channels;         /* source channel count; 0 unknown */
    uint32_t frame_count;      /* addressable frame indexes 0 .. frame_count-1 */
    uint32_t animation_frame_count; /* real animation frames only (cover excluded) */
    uint32_t page_count;       /* independent pages */
    uint32_t layer_count;      /* layers (excluding the composite) */
    uint32_t has_cover;        /* 1: separate cover/default image outside the animation */
    uint32_t has_embedded_thumbnail; /* 1: the format carries an embedded thumbnail */
    uint32_t flags;            /* QWI_SOURCE_FLAG_* */
    uint32_t operations;       /* QWI_OP_* available for this source */
    uint32_t limitations;      /* QWI_LIMIT_* */
    uint32_t reserved[2];      /* must be 0 */
    uint64_t total_bytes;      /* logical encoded input size */
    uint64_t content_tag;      /* content tag of all input bytes; 0 unless CONTENT_TAG_KNOWN */
    uint64_t requested_bytes;  /* handle-local: bytes requested from the input */
    uint64_t read_bytes;       /* handle-local: bytes supplied by the input */
    char format[16];           /* canonical format id, NUL terminated ("png","jpg",...) */
} QwiSourceInfo;

/* QwiFrameInfo: per-index sequence facts, available without decoding pixels. */
typedef struct QwiFrameInfo {
    uint32_t struct_size;      /* sizeof(QwiFrameInfo), set by the caller */
    uint32_t version;          /* QWI_BROWSE_API_VERSION */
    uint32_t index;            /* echoed frame index */
    uint32_t kind;             /* QwiFrameKind */
    uint32_t x;                /* raster bounding rectangle on the logical canvas */
    uint32_t y;
    uint32_t width;            /* natural raster size of this frame/page/layer */
    uint32_t height;
    uint32_t display_width;    /* composed canvas dimensions */
    uint32_t display_height;
    uint32_t delay_ms;         /* animation delay in milliseconds, 0 otherwise */
    uint32_t loops;            /* loop count; 0 with has_loop=1 means infinite */
    uint32_t has_loop;         /* 0: no loop metadata / not animated; 1: loops valid */
    uint32_t reserved[2];      /* must be 0 */
} QwiFrameInfo;

/* Options for qwi_source_open_bytes()/qwi_source_open_readat().  NULL selects
 * all defaults (copy bytes). */
#define QWI_SOURCE_OPEN_BORROW (1u << 0) /* borrow the caller's bytes instead of copying;
                                          * must stay alive and unchanged until release */
typedef struct QwiSourceOptions {
    uint32_t struct_size; /* sizeof(QwiSourceOptions) */
    uint32_t version;     /* QWI_BROWSE_API_VERSION */
    uint32_t flags;       /* QWI_SOURCE_OPEN_BORROW (open_bytes only) */
    uint32_t reserved[3]; /* must be 0 */
} QwiSourceOptions;

#define QWI_SOURCE_OPTIONS_INIT                                                    \
    {                                                                              \
        (uint32_t)sizeof(QwiSourceOptions), (uint32_t)QWI_BROWSE_API_VERSION, 0u,  \
            {0u, 0u, 0u}                                                           \
    }

/* Options for qwi_source_thumbnail().  Zero box_width/box_height selects the
 * other side (square box); both zero is QWI_E_OUT_OF_RANGE ("thumbnail.box"). */
#define QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT (1u << 0) /* fail with QWI_E_UNSUPPORTED
                                                        * "alpha.unsupported" when the
                                                        * source alpha is not preserved */
typedef struct QwiThumbnailOptions {
    uint32_t struct_size;   /* sizeof(QwiThumbnailOptions) */
    uint32_t version;       /* QWI_BROWSE_API_VERSION */
    uint32_t box_width;     /* maximum box width in pixels (0 = use box_height) */
    uint32_t box_height;    /* maximum box height in pixels (0 = use box_width) */
    uint32_t frame;         /* frame index (default 0) */
    uint32_t orientation;   /* QwiOrientationPolicy (default QWI_ORIENTATION_APPLY) */
    uint32_t interpolation; /* QwiThumbnailInterpolation (QWI_THUMB_NEAREST) */
    uint32_t colour_policy; /* QwiColourPolicy (QWI_COLOUR_CODEC_RGBA8) */
    uint32_t flags;         /* QWI_THUMB_OPTION_REQUIRE_ALPHA_EXACT */
    uint32_t reserved[2];   /* must be 0 */
} QwiThumbnailOptions;

#define QWI_THUMBNAIL_OPTIONS_INIT                                                 \
    {                                                                              \
        (uint32_t)sizeof(QwiThumbnailOptions), (uint32_t)QWI_BROWSE_API_VERSION,   \
            0u, 0u, 0u, (uint32_t)QWI_ORIENTATION_APPLY,                           \
            (uint32_t)QWI_THUMB_NEAREST, (uint32_t)QWI_COLOUR_CODEC_RGBA8, 0u,     \
            {0u, 0u}                                                               \
    }

/* Result facts of qwi_source_thumbnail().  struct_size/version must be set by
 * the caller (QWI_THUMBNAIL_INFO_INIT). */
typedef struct QwiThumbnailInfo {
    uint32_t struct_size;       /* sizeof(QwiThumbnailInfo), set by the caller */
    uint32_t version;           /* QWI_BROWSE_API_VERSION */
    uint32_t width;             /* produced RGBA8 dimensions */
    uint32_t height;
    uint32_t frame;             /* frame index used */
    uint32_t source;            /* QwiThumbSource that actually ran */
    uint32_t orientation_applied; /* 1: the EXIF orientation was applied to the output */
    uint32_t interpolation;     /* QwiThumbnailInterpolation that was used */
    uint32_t colour_policy;     /* QwiColourPolicy that was used */
    uint32_t limitations;       /* QWI_LIMIT_* that apply to this output */
    uint32_t reserved[2];       /* must be 0 */
    uint64_t decoded_bytes;     /* codec raster bytes produced for this thumbnail */
    uint64_t output_bytes;      /* width * height * 4 */
} QwiThumbnailInfo;

/* Static per-format capability record (see qwi_format_capabilities). */
typedef struct QwiFormatCaps {
    uint32_t struct_size;    /* sizeof(QwiFormatCaps), set by the caller */
    uint32_t version;        /* QWI_BROWSE_API_VERSION */
    uint32_t flags;          /* QWI_SOURCE_FLAG_* that this format family may carry */
    uint32_t operations;     /* QWI_OP_* verified for this format in this build */
    uint32_t limitations;    /* QWI_LIMIT_* that may apply to inputs of this format */
    uint32_t colour_policy;  /* QwiColourPolicy */
    uint32_t reserved[2];    /* must be 0 */
    char format[16];         /* canonical format id, NUL terminated */
} QwiFormatCaps;

/* qwi_browse_abi_check(): caller-filled layout gate for the browse structures.
 * Use QWI_BROWSE_ABI_CHECK_INIT.  Returns QWI_OK, QWI_E_INVALID_ARGUMENT for
 * NULL/reserved misuse, or QWI_E_ABI when the base ABI major, the browse
 * version or any size/alignment differs. */
typedef struct QwiBrowseLayout {
    uint32_t source_options_size, source_options_align;
    uint32_t source_info_size, source_info_align;
    uint32_t frame_info_size, frame_info_align;
    uint32_t thumbnail_options_size, thumbnail_options_align;
    uint32_t thumbnail_info_size, thumbnail_info_align;
    uint32_t format_caps_size, format_caps_align;
    uint32_t browse_abi_check_size, browse_abi_check_align;
} QwiBrowseLayout;

typedef struct QwiBrowseAbiCheck {
    uint32_t struct_size;     /* sizeof(QwiBrowseAbiCheck) */
    uint32_t version;         /* QWI_BROWSE_API_VERSION */
    uint32_t base_abi_version;/* QWI_ABI_VERSION */
    uint32_t reserved;        /* must be 0 */
    QwiBrowseLayout layout;   /* sizes/aligns computed by the caller */
} QwiBrowseAbiCheck;

#define QWI_BROWSE_ABI_CHECK_INIT                                                   \
    {                                                                               \
        (uint32_t)sizeof(QwiBrowseAbiCheck), (uint32_t)QWI_BROWSE_API_VERSION,      \
            (uint32_t)QWI_ABI_VERSION, 0u, {                                        \
                (uint32_t)sizeof(QwiSourceOptions),                                 \
                    (uint32_t)QWI_ALIGNOF(QwiSourceOptions),                        \
                    (uint32_t)sizeof(QwiSourceInfo),                                \
                    (uint32_t)QWI_ALIGNOF(QwiSourceInfo),                           \
                    (uint32_t)sizeof(QwiFrameInfo),                                 \
                    (uint32_t)QWI_ALIGNOF(QwiFrameInfo),                            \
                    (uint32_t)sizeof(QwiThumbnailOptions),                          \
                    (uint32_t)QWI_ALIGNOF(QwiThumbnailOptions),                     \
                    (uint32_t)sizeof(QwiThumbnailInfo),                             \
                    (uint32_t)QWI_ALIGNOF(QwiThumbnailInfo),                        \
                    (uint32_t)sizeof(QwiFormatCaps),                                \
                    (uint32_t)QWI_ALIGNOF(QwiFormatCaps),                           \
                    (uint32_t)sizeof(QwiBrowseAbiCheck),                            \
                    (uint32_t)QWI_ALIGNOF(QwiBrowseAbiCheck)                        \
            }                                                                       \
    }

#define QWI_SOURCE_INFO_INIT                                                       \
    {                                                                              \
        (uint32_t)sizeof(QwiSourceInfo), (uint32_t)QWI_BROWSE_API_VERSION           \
    }
#define QWI_FRAME_INFO_INIT                                                        \
    {                                                                              \
        (uint32_t)sizeof(QwiFrameInfo), (uint32_t)QWI_BROWSE_API_VERSION            \
    }
#define QWI_THUMBNAIL_INFO_INIT                                                    \
    {                                                                              \
        (uint32_t)sizeof(QwiThumbnailInfo), (uint32_t)QWI_BROWSE_API_VERSION        \
    }
#define QWI_FORMAT_CAPS_INIT                                                       \
    {                                                                              \
        (uint32_t)sizeof(QwiFormatCaps), (uint32_t)QWI_BROWSE_API_VERSION           \
    }

/* ------------------------------------------------------------------------- */
/* Entry points (ABI 1, appended; capability-gated)                           */
/* ------------------------------------------------------------------------- */

/* Validate the browse layout gate.  See the structure comment above. */
QWI_API QwiStatus qwi_browse_abi_check(const QwiBrowseAbiCheck *expected);

/* Classify encoded bytes without decoding pixels and fill *out_info.
 * Always returns QWI_OK for a valid call (inspect out_info->detect), even
 * when the content is unknown/unsupported/corrupt.  *out_info is zeroed on
 * failure (NULL argument, bad struct_size/version/reserved).  The output is
 * context-free: limits are not applied here. */
QWI_API QwiStatus qwi_probe_bytes(const uint8_t *bytes, size_t size,
                                  QwiSourceInfo *out_info);

/* Open a source from encoded bytes.  Bytes are copied unless options->flags
 * has QWI_SOURCE_OPEN_BORROW.  Only QWI_DETECT_SUPPORTED content opens; see
 * the classification error details at the top of this header.  Geometry
 * limits of the context are checked from the parsed header before any pixel
 * decode (QWI_E_LIMIT, "limit.dimension"/"limit.pixels").  options may be
 * NULL (= copy).  *out_source is NULL on failure. */
QWI_API QwiStatus qwi_source_open_bytes(QwiContext *context, const uint8_t *bytes, size_t size,
                                        const QwiSourceOptions *options,
                                        QwiSource **out_source);

/* Open a source from a positional reader of total_size logical bytes.  The
 * callback is never called for bytes beyond total_size (see the reader rules
 * at the top of this header).  options may be NULL; only BORROW is rejected
 * for reader-backed sources (use the default).
 *
 * M7 limits: the file size is checked BEFORE any callback against the
 * effective browse source cap = min(explicit QwiContextOptions.
 * max_encoded_bytes, explicit QwiBudget.max_source_bytes,
 * QWI_BROWSE_DEFAULT_MAX_SOURCE_BYTES = 1 TiB); an unset default
 * max_encoded_bytes does NOT gate positional browsing.  Too large ->
 * QWI_E_LIMIT, category TOO_LARGE, detail "budget.source".  Source geometry
 * (width, height, pixel count) is NOT checked here: reader-backed streaming
 * browse is allowed for images far above the editing max_dimension/
 * max_pixels.  A reader holds no file bytes in the session; only metadata.
 * Every reader call is counted per handle (see qwi_source_reader_stats). */
QWI_API QwiStatus qwi_source_open_readat(QwiContext *context, uint64_t total_size,
                                         QwiReadAt read_at, void *user,
                                         const QwiSourceOptions *options,
                                         QwiSource **out_source);

/* M7: open a source directly from a UTF-8 file path.  The native library owns
 * the file handle and performs every positional read itself, on any thread:
 * Windows CreateFileW + ReadFile with an OVERLAPPED offset, Linux
 * open(O_CLOEXEC) + pread (EINTR retried).  No caller callback is invoked, so
 * an executor worker or a Dart worker isolate can drive reads safely.  The
 * source is reader-backed: it can be used by views/executors, is not
 * shareable, carries its own source identity and handle-local read counters,
 * and is closed when the source (and every view/job holding it) is released
 * or the context is released.  The file size is checked against the effective
 * browse source cap before any read; the file contents are NOT charged to the
 * session unless a fallback materialises them.  Errors:
 *   NULL arguments -> QWI_E_INVALID_ARGUMENT "argument.null"
 *   open/stat failure -> QWI_E_NOT_FOUND "input.open_file"
 *   empty file -> QWI_E_CORRUPT "input.empty"
 *   too large -> QWI_E_LIMIT "budget.source"
 * qwi_source_open_file() is an equivalent alias. */
QWI_API QwiStatus qwi_source_open_path(QwiContext *context, const char *utf8_path,
                                       const QwiSourceOptions *options,
                                       QwiSource **out_source);
QWI_API QwiStatus qwi_source_open_file(QwiContext *context, const char *utf8_path,
                                       const QwiSourceOptions *options,
                                       QwiSource **out_source);

/* M7 handle-local reader traffic facts.  calls counts reader callback
 * invocations (for open_readat: host callbacks; for open_path: the native
 * file reads; an owned/borrowed byte source has no reader traffic).
 * bytes_requested/bytes_read mirror QwiSourceInfo.requested_bytes/read_bytes.
 * max_request is the largest single request length, min_offset the smallest
 * requested offset (UINT64_MAX when calls == 0), max_end the largest
 * offset+length requested, short_reads the callbacks that supplied fewer
 * bytes than requested.  flags and reserved words are 0.  Every read the
 * source performs (including open-time header/directory parsing) is counted.
 * qwi_source_reader_stats(..., reset != 0) returns the snapshot first and
 * then resets all of these counters (and the info requested/read bytes). */
/* M7 POSIX read-ahead: while a sequential PNG stream decode runs on an
 * SDK-owned qwi_source_open_path/open_file source, the SDK may start a background
 * 8 MiB read-ahead ring (stop+joined before the decode returns).  During that
 * window the counters report REAL FILE I/O: each background chunk or
 * synchronous pread is one call with its requested/supplied bytes and range
 * (bytes_read == bytes_requested for successful reads); ring hits are not
 * additional I/O and are not counted again.  Because read-ahead may run up to
 * 8 MiB past the bytes the decoder consumed, bytes_read can exceed the
 * decoder's logical request total by at most that ring.  Outside the window
 * (open/probe/plan/fallback, custom qwi_source_open_readat readers, Windows)
 * the counters keep the callback-call meaning above.  Prefetch is skipped
 * (synchronous pread) when the 9 MiB ring reservation cannot be admitted
 * from the session total budget, so tight-budget paths are not refused or
 * made more expensive by it. */
typedef struct QwiReaderStats {
    uint32_t struct_size;
    uint32_t version;
    uint32_t flags;
    uint32_t reserved0;
    uint64_t calls;
    uint64_t bytes_requested;
    uint64_t bytes_read;
    uint64_t max_request;
    uint64_t min_offset;
    uint64_t max_end;
    uint64_t short_reads;
    uint64_t reserved[4];
} QwiReaderStats;

#define QWI_READER_STATS_INIT                                                              \
    {                                                                                      \
        (uint32_t)sizeof(QwiReaderStats), (uint32_t)QWI_BROWSE_API_VERSION, 0u, 0u,        \
            UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0),  \
            UINT64_C(0),                                                                   \
        {                                                                                  \
            UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0)                             \
        }                                                                                  \
    }

QWI_API QwiStatus qwi_source_reader_stats(const QwiSource *source, QwiReaderStats *out_stats,
                                          int reset);

/* Release a source (NULL/already released are no-ops).  Buffers already
 * returned remain valid until their own release or context release. */
QWI_API void qwi_source_release(QwiSource *source);

/* Fill *out_info with the source's parse-only facts (includes handle-local
 * requested_bytes/read_bytes counters). */
QWI_API QwiStatus qwi_source_info(const QwiSource *source, QwiSourceInfo *out_info);

/* Fill *out_info with per-index facts for index 0 .. frame_count-1 without
 * decoding pixels.  index >= frame_count -> QWI_E_OUT_OF_RANGE ("frame.index"). */
QWI_API QwiStatus qwi_source_frame_info(const QwiSource *source, uint32_t index,
                                        QwiFrameInfo *out_info);

/* Share a copied-byte source into target's context (independent handle and
 * counters; the shared content survives release of the original context).
 * Borrowed/readat sources -> QWI_E_UNSUPPORTED ("source.not_shareable"). */
QWI_API QwiStatus qwi_source_share(const QwiSource *source, QwiContext *target,
                                   QwiSource **out_source);

/* Produce a thumbnail QwiBuffer (QWI_BUFFER_RGBA8).  out_buffer is required;
 * out_info is optional.  On failure both are cleared.  See the fit, mapping
 * and limitation rules above. */
QWI_API QwiStatus qwi_source_thumbnail(const QwiSource *source,
                                       const QwiThumbnailOptions *options,
                                       QwiBuffer **out_buffer, QwiThumbnailInfo *out_info);

/* Static per-format capability record for a canonical format id (e.g. "png",
 * "jpg", "gif", "webp", "tiff").  The record describes what this build
 * supports for the format family; per-input facts (dimensions, sequence,
 * alpha limitation) are in QwiSourceInfo.  Unknown format ->
 * QWI_E_NOT_FOUND ("format.unknown").  out_caps->struct_size/version must be
 * initialised (QWI_FORMAT_CAPS_INIT). */
QWI_API QwiStatus qwi_format_capabilities(const char *format, QwiFormatCaps *out_caps);


/* ========================================================================= */
/* M6-2 view: read-only viewport / tile / rational-scale rendering           */
/* ========================================================================= */

/* QwiViewResult.flags and QwiViewCost.flags. */
#define QWI_VIEW_FLAG_NATIVE_REGION       (1u << 0)
#define QWI_VIEW_FLAG_POST_CROP           (1u << 1)  /* full decode, then crop/scale (fallback) */
#define QWI_VIEW_FLAG_FROM_CACHE          (1u << 2)
#define QWI_VIEW_FLAG_ORIENTATION_APPLIED (1u << 3)  /* an EXIF transform actually ran for this render */
#define QWI_VIEW_FLAG_SCALED              (1u << 4)  /* scaled dims differ from display dims */

/* Opaque context-owned view handle.  It keeps the source's immutable content
 * alive: releasing the source (or the context that created the source) does
 * not invalidate a view.  Releasing the view's own context releases the view. */
typedef struct QwiView QwiView;

/* M6-3: opaque context-owned output cache (qwi_cache_create below).  Only a
 * pointer is used here. */
typedef struct QwiCache QwiCache;

/* orientation: QWI_ORIENTATION_APPLY (1) maps display-orientation pixels
 * (dw,dh); QWI_ORIENTATION_STORED maps the stored raster without EXIF
 * rotation (for a JPEG whose EXIF would apply: stored_width/height).
 * colour_policy must be QWI_COLOUR_CODEC_RGBA8 (1).  flags may be 0 or
 * QWI_VIEW_OPTION_NO_DEFAULT_CACHE (M7); other bits are rejected and
 * reserved0 must be zero.  QWI_VIEW_FLAG_ORIENTATION_APPLIED is reported only when an
 * orientation transform actually ran: identity orientation, decoders that
 * already returned upright pixels and STORED never set it.
 *
 * M6-3 adds cache and revision by using the former reserved area (the M6-2
 * offsets 0..19 are unchanged; sizeof(QwiViewOptions) grows 36 -> 40):
 *   cache     optional output cache attached to this view; NULL = no cache.
 *   revision  caller revision/token included in the cache key; 0 default.
 * A caller that still passes struct_size == 36 (the M6-2 layout) is accepted
 * as legacy: its four reserved words must be zero and it means cache = NULL,
 * revision = 0.  Any other struct_size -> QWI_E_ABI "browse.struct_size". */
typedef struct QwiViewOptions {
    uint32_t struct_size;
    uint32_t version;
    uint32_t orientation;    /* QwiOrientationPolicy; default QWI_ORIENTATION_APPLY */
    uint32_t colour_policy;  /* QwiColourPolicy; only QWI_COLOUR_CODEC_RGBA8 */
    uint32_t flags;          /* must be 0 in this revision */
    uint32_t reserved0;      /* must be 0 */
    QwiCache *cache;         /* M6-3: optional cache; NULL = no cache */
    uint64_t revision;       /* M6-3: caller revision/token in the cache key */
} QwiViewOptions;

/* M7 QwiViewOptions.flags bit.  Reader-backed (positional) views created with
 * cache == NULL and this bit clear use an SDK-internal output cache bounded by
 * min(32 MiB, total budget / 4), accounted in QWI_ACCT_CACHE and the session
 * total.  Set this bit to disable that default and retain nothing (the
 * pre-M7 "cache NULL = no retention" behaviour).  Byte-source views never
 * create an internal cache. */
#define QWI_VIEW_OPTION_NO_DEFAULT_CACHE (1u << 0)

#define QWI_VIEW_OPTIONS_INIT { (uint32_t)sizeof(QwiViewOptions), (uint32_t)QWI_BROWSE_API_VERSION, \
    (uint32_t)QWI_ORIENTATION_APPLY, (uint32_t)QWI_COLOUR_CODEC_RGBA8, 0u, 0u, NULL, UINT64_C(0) }

/* One viewport/tile request (all unsigned fields are uint32_t except the two
 * signed Q32.32 origins):
 *   viewport_width/height    viewport size in output pixels; both must be > 0
 *                            (else QWI_E_OUT_OF_RANGE detail "view.viewport").
 *   tile_x/tile_y/tile_width/tile_height
 *                            sub-rectangle of the viewport.  All four zero
 *                            means "whole viewport".  Otherwise the tile must
 *                            be non-empty and inside the viewport
 *                            (tile_x+tile_width <= viewport_width,
 *                            tile_y+tile_height <= viewport_height), else
 *                            QWI_E_OUT_OF_RANGE detail "view.tile".
 *   scale_num/scale_den      positive rational scale; either zero ->
 *                            QWI_E_OUT_OF_RANGE detail "view.scale".
 *   origin_x_q32/origin_y_q32 signed Q32.32 origin in scaled-display pixels
 *                            (int64; division is arithmetic floor).
 *   frame                    index in the SDK frame space
 *                            (0..frame_count-1); out of range ->
 *                            QWI_E_OUT_OF_RANGE detail "frame.index".
 *   flags                    0 (current) or QWI_VIEW_REQUEST_PREFETCH (M6-3;
 *                            accepted only by qwi_executor_submit with prefetch on).
 *
 * Geometry (frozen): with display dims (dw,dh),
 *   sw = max(1, floor((dw*num + floor(den/2))/den)), likewise sh.
 * Output tile pixel (ox,oy) is viewport pixel (vx,vy)=(tile_x+ox,tile_y+oy):
 *   sx = floor(origin_x_q32 / 2^32) + vx, likewise sy;
 *   if 0<=sx<sw && 0<=sy<sh:
 *       dx = min(dw-1, floor((2*sx+1)*dw / (2*sw))),
 *       dy = min(dh-1, floor((2*sy+1)*dh / (2*sh)));
 *       pixel = display RGBA8 pixel (dx,dy)
 *   else pixel = transparent black (0,0,0,0).
 * The denominator is the rounded scaled dimension (sw/sh), not the requested
 * rational den/num; this is the canonical v2 mapping, identical to the
 * thumbnail rule and the codec sampling=2 (rational-scale) rule.  For exact
 * integer scaled dimensions it equals den/num; for non-integer ratios it
 * follows the rounded target size.  Fallback (full-frame decode then scale),
 * native stream and cached window paths all use this same mapping.
 * A tile result equals the matching crop of the whole-viewport render
 * byte-for-byte.  Output is tight top-down straight RGBA8 (QWI_BUFFER_RGBA8);
 * width/height are the resolved tile dims.  Checked 64-bit arithmetic. */
typedef struct QwiViewRequest {
    uint32_t struct_size;
    uint32_t version;
    uint32_t viewport_width;
    uint32_t viewport_height;
    uint32_t tile_x;
    uint32_t tile_y;
    uint32_t tile_width;
    uint32_t tile_height;
    uint32_t scale_num;
    uint32_t scale_den;
    int64_t origin_x_q32;
    int64_t origin_y_q32;
    uint32_t frame;
    uint32_t flags;
    uint32_t reserved[2];
} QwiViewRequest;

#define QWI_VIEW_REQUEST_INIT { (uint32_t)sizeof(QwiViewRequest), (uint32_t)QWI_BROWSE_API_VERSION, \
    0u, 0u, 0u, 0u, 0u, 0u, 1u, 1u, 0, 0, 0u, 0u, { 0u, 0u } }

/* Filled by qwi_view_render (out_result is optional; cleared on failure).
 * width/height are the resolved tile dims.  flags:
 *   QWI_VIEW_FLAG_NATIVE_REGION  a codec-native stream path produced the
 *                                pixels (path 2 random region or path 3
 *                                sequential scan); POST_CROP is clear;
 *   QWI_VIEW_FLAG_POST_CROP      a full-frame decode then crop/scale ran
 *                                (fallback, path 1);
 *   QWI_VIEW_FLAG_SCALED         sw/sh differ from dw/dh;
 *   QWI_VIEW_FLAG_ORIENTATION_APPLIED  an orientation transform actually ran;
 *   QWI_VIEW_FLAG_FROM_CACHE     the returned tile came from an output cache
 *                                entry (decoded_bytes = 0, working_bytes = 0).
 * generation is bumped by 1 on every current qwi_view_render/submit call.
 * decoded_bytes = full-frame codec raster bytes actually decoded (0 on a
 * native stream and on a cache hit); working_bytes = per-call working bytes
 * used by this render (0 on a cache hit; the session/index bytes that stay
 * resident between calls are visible in qwi_context_memory_usage.working_live
 * and in QwiViewPath/QwiViewCost.working_bytes); output_bytes =
 * tile_w*tile_h*4 returned; cache_bytes = bytes read from or stored into the
 * output cache by this call (0 when nothing was retained).  An M7 render may
 * also populate a larger cache window than the requested tile; that
 * opportunistic retention is charged to QWI_ACCT_CACHE and never changes the
 * returned output_bytes. */
typedef struct QwiViewResult {
    uint32_t struct_size;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t frame;
    uint32_t flags;
    uint32_t reserved[2];
    uint64_t generation;
    uint64_t decoded_bytes;
    uint64_t working_bytes;
    uint64_t output_bytes;
    uint64_t cache_bytes;
} QwiViewResult;

#define QWI_VIEW_RESULT_INIT { (uint32_t)sizeof(QwiViewResult), (uint32_t)QWI_BROWSE_API_VERSION, \
    0u, 0u, 0u, 0u, { 0u, 0u }, 0u, 0u, 0u, 0u, 0u }

/* Filled by qwi_view_estimate without allocating pixels or decoding.  It
 * reports the geometry and the required bytes a cold render needs.  For a
 * reader-backed source with a native stream this working_bytes includes the
 * persistent stream session/index reservation (session_bytes +
 * index_limit_bytes from qwi_view_path/plan) plus the per-call working set;
 * a render may opportunistically cache a larger window, which is charged to
 * the cache budget on top of the values here.  flags are the path/geometry
 * flags that render would report.  decoded_width/decoded_height are the
 * full-frame decode raster dims (stored dims); display_width/height are the
 * view display dims after the orientation policy; scaled_width/height are
 * sw,sh; output_width/height the tile. */
typedef struct QwiViewCost {
    uint32_t struct_size;
    uint32_t version;
    uint32_t frame;
    uint32_t flags;
    uint32_t decoded_width;
    uint32_t decoded_height;
    uint32_t display_width;
    uint32_t display_height;
    uint32_t scaled_width;
    uint32_t scaled_height;
    uint32_t output_width;
    uint32_t output_height;
    uint32_t reserved[2];
    uint64_t decoded_bytes;
    uint64_t working_bytes;
    uint64_t output_bytes;
    uint64_t cache_bytes;
} QwiViewCost;

#define QWI_VIEW_COST_INIT { (uint32_t)sizeof(QwiViewCost), (uint32_t)QWI_BROWSE_API_VERSION, \
    0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, { 0u, 0u }, 0u, 0u, 0u, 0u }

/* M7: describe the decode path a view request would use without allocating
 * pixels or reading the source.  path matches QwImagePixelsRegionPath
 * (1 full decode then crop, 2 random native region, 3 sequential scan
 * retaining only the target).  fallback is 0 when the path is available,
 * otherwise a QwImagePixelsStreamFallback reason code (1 format/layout not
 * natively streamable, 2 interlaced, 3 frame kind, 4 orientation, 5/6 budget,
 * 7 unsupported).  When fallback != 0 the query reports the bounded
 * full-decode cost that a render would attempt, and a render refuses before
 * any allocation/read if that fallback cannot fit the total session budget.
 * native_region is 1 only for path 2.  working_bytes is the total working
 * reservation (session/index + per-call) and output_bytes the returned tile;
 * scan_rows is the expected source-row scan (warm value when the stream index
 * is already populated).  No silent full-frame fallback is hidden: the query
 * and the render agree on path/fallback. */
typedef struct QwiViewPath {
    uint32_t struct_size;
    uint32_t version;
    uint32_t path;
    uint32_t fallback;
    uint32_t native_region;
    uint32_t reserved0;
    uint64_t working_bytes;
    uint64_t output_bytes;
    uint64_t scan_rows;
    uint64_t reserved64[4];
} QwiViewPath;

#define QWI_VIEW_PATH_INIT { (uint32_t)sizeof(QwiViewPath), \
    (uint32_t)QWI_BROWSE_API_VERSION, 0u, 0u, 0u, 0u, 0u, 0u, 0u, \
    { UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0) } }

QWI_API QwiStatus qwi_view_path(const QwiView *view,
                                const QwiViewRequest *request,
                                QwiViewPath *out_path);

/* Context budget caps (0 = restore the default/inherit value; a zero field is
 * NOT a "disabled" value here):
 *   max_source_bytes   default: context max_encoded_bytes; also tightens the
 *                      reader-backed browse source cap (open and view)
 *   max_decoded_bytes  default: context max_pixels * 4 for byte sources; for
 *                      reader-backed browse the default is the session total
 *                      budget (M7: browse limits are separate from editing)
 *   max_working_bytes  default: context max_pixels * 4 (byte); total budget
 *                      (reader)
 *   max_output_bytes   default: context max_pixels * 4 (byte); total budget
 *                      (reader)
 *   max_cache_bytes    default: 0 = inherit (no explicit cache cap; an
 *                      internal reader cache is bounded by min(32 MiB,
 *                      total/4)); hard ceiling max_pixels*4
 *   max_live_jobs      default: 0 = default scheduling (hard ceiling 4096)
 * A nonzero field above its hard ceiling -> QWI_E_OUT_OF_RANGE and nothing is
 * changed.  The call is atomic.  For reader-backed sources an explicit
 * nonzero category cap tightens the browse fallback/working/output limits;
 * leaving it zero uses the session total budget.  QwiMemoryBudget's
 * max_total_bytes==0 means "default 256 MiB" (see QwiMemoryBudget); that is
 * different from a cache's own max_bytes==0 or
 * QWI_VIEW_OPTION_NO_DEFAULT_CACHE, which mean "retain nothing".
 * qwi_context_set_budget: each field is validated against its hard ceiling -
 * a nonzero value above it -> QWI_E_OUT_OF_RANGE (detail "budget.<category>",
 * category source/decoded/working/output/cache/live_jobs) and nothing is
 * changed.  A zero field restores that category's default/inherit value; a
 * nonzero field sets the cap (<= hard ceiling).  The call is atomic.  View
 * operations then check the effective caps before any full-frame decode:
 * exceeding -> QWI_E_LIMIT with detail "budget.<category>", no buffer and no
 * pixels published; the handles stay usable for a smaller request (or after
 * a later set_budget call). */
typedef struct QwiBudget {
    uint32_t struct_size;
    uint32_t version;
    uint64_t max_source_bytes;
    uint64_t max_decoded_bytes;
    uint64_t max_working_bytes;
    uint64_t max_output_bytes;
    uint64_t max_cache_bytes;
    uint64_t max_live_jobs;
    uint32_t reserved[2];
} QwiBudget;

#define QWI_BUDGET_INIT { (uint32_t)sizeof(QwiBudget), (uint32_t)QWI_BROWSE_API_VERSION, \
    0u, 0u, 0u, 0u, 0u, 0u, { 0u, 0u } }

/* M7 total session budget.  The default is 256 MiB of simultaneously live
 * native bytes (accounted categories plus in-flight reservations); a caller
 * may tighten it (for example to 128 MiB for the 324 MB PNG replay).  Zero
 * selects the default.  The total budget covers every session-held byte:
 * encoded source copies, whole-file materialisation of positional sources
 * before a fallback decode, decoded rasters, working sets, cached outputs,
 * returned output buffers, job metadata and all in-flight / pending-release
 * reservations.  It is admitted before allocation; a request that cannot be
 * admitted is refused with QWI_E_LIMIT ("budget.total") and the context
 * reports need/budget/available in the error message. */
#define QWI_BROWSE_DEFAULT_TOTAL_BYTES (UINT64_C(256) * 1024u * 1024u)
#define QWI_BROWSE_HARD_MAX_TOTAL_BYTES (UINT64_C(1024) * 1024u * 1024u)
#define QWI_BROWSE_DEFAULT_MAX_SOURCE_BYTES (UINT64_C(1) << 40)

typedef struct QwiMemoryBudget {
    uint32_t struct_size;
    uint32_t version;
    uint64_t max_total_bytes; /* 0 = QWI_BROWSE_DEFAULT_TOTAL_BYTES */
    uint32_t reserved[2];
} QwiMemoryBudget;

#define QWI_MEMORY_BUDGET_INIT { (uint32_t)sizeof(QwiMemoryBudget), \
    (uint32_t)QWI_BROWSE_API_VERSION, UINT64_C(0), { 0u, 0u } }

QWI_API QwiStatus qwi_context_set_memory_budget(QwiContext *context,
                                                const QwiMemoryBudget *budget);

#define QWI_MEMORY_USAGE_FLAG_SCRATCH_UNKNOWN (1u << 0)

/* M7 memory usage snapshot.  total_live is the sum of the live per-category
 * bytes below plus reserved_live (admitted, not yet attached to an object, or
 * pending release); total_peak is the high-water mark of the same sum.  The
 * per-category live/peak values mirror qwi_context_accounting().  flags has
 * QWI_MEMORY_USAGE_FLAG_SCRATCH_UNKNOWN when at least one decode used a codec
 * path whose internal scratch was not observable (the full-frame fallback);
 * scratch_peak_bytes is then UINT64_MAX, otherwise the largest exact codec
 * working set reported by a streaming decode.  The first five fields are the
 * appended M7 layout; the original 72-byte struct (up to reserved64[2]) is
 * still accepted as a legacy input, in which case only that prefix is
 * written. */
typedef struct QwiMemoryUsage {
    uint32_t struct_size;
    uint32_t version;
    uint32_t flags;            /* QWI_MEMORY_USAGE_FLAG_* */
    uint32_t reserved0;
    uint64_t budget_bytes;
    uint64_t total_live;       /* accounted categories + reserved bytes */
    uint64_t total_peak;
    uint64_t reserved_live;    /* admitted but not yet in an accounted object */
    uint64_t reserved_peak;
    uint64_t reserved64[2];
    uint64_t source_live;
    uint64_t decoded_live;
    uint64_t working_live;
    uint64_t cache_live;
    uint64_t output_live;
    uint64_t job_live;
    uint64_t source_peak;
    uint64_t decoded_peak;
    uint64_t working_peak;
    uint64_t cache_peak;
    uint64_t output_peak;
    uint64_t job_peak;
    uint64_t scratch_peak_bytes;
    uint64_t reserved[2];
} QwiMemoryUsage;

#define QWI_MEMORY_USAGE_INIT { (uint32_t)sizeof(QwiMemoryUsage), \
    (uint32_t)QWI_BROWSE_API_VERSION, 0u, 0u, UINT64_C(0), UINT64_C(0), \
    UINT64_C(0), UINT64_C(0), UINT64_C(0), { UINT64_C(0), UINT64_C(0) }, \
    UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), \
    UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), \
    UINT64_C(0), { UINT64_C(0), UINT64_C(0) } }

QWI_API QwiStatus qwi_context_memory_usage(const QwiContext *context,
                                          QwiMemoryUsage *out_usage);

/* Set/tighten the context budget caps (see QwiBudget).  NULL/bad header ->
 * QWI_E_INVALID_ARGUMENT / QWI_E_ABI. */
QWI_API QwiStatus qwi_context_set_budget(QwiContext *context, const QwiBudget *budget);

/* Create a read-only view over source.  context owns the view (released by
 * qwi_view_release or context release); source may be released while the view
 * is alive (the view holds a reference to its immutable content).  options
 * may be NULL = QWI_VIEW_OPTIONS_INIT.  Invalid orientation/colour/flag enum
 * -> QWI_E_INVALID_ARGUMENT ("argument.enum"); NULL arguments ->
 * "argument.null".  *out_view is NULL on failure. */
QWI_API QwiStatus qwi_view_create(QwiContext *context, const QwiSource *source,
                                  const QwiViewOptions *options, QwiView **out_view);

/* Release a view (NULL/already released are no-ops). */
QWI_API void qwi_view_release(QwiView *view);

/* Render one viewport tile into a new QwiBuffer (QWI_BUFFER_RGBA8, tight
 * top-down straight RGBA8).  out_buffer is required and NULL on failure;
 * out_result is optional.  All request errors publish nothing:
 *   bad header/version/reserved/flags -> QWI_E_ABI / QWI_E_INVALID_ARGUMENT
 *   zero viewport, zero/invalid scale, bad tile  -> QWI_E_OUT_OF_RANGE
 *   frame >= frame_count                          -> QWI_E_OUT_OF_RANGE
 *   budget / context-limit refusal before decode  -> QWI_E_LIMIT
 *                                                   ("budget.<category>")
 * A render on a released view -> QWI_E_CLOSED.  The handle stays usable
 * after a refusal. */
QWI_API QwiStatus qwi_view_render(QwiView *view, const QwiViewRequest *request,
                                  QwiBuffer **out_buffer, QwiViewResult *out_result);

/* Report the required decoded/working/output/cache bytes and the path flags
 * for a request WITHOUT allocating pixels or decoding.  Same request
 * validation and same budget pre-check as qwi_view_render; a refused request
 * returns QWI_E_LIMIT ("budget.<category>") / QWI_E_OUT_OF_RANGE etc. and
 * leaves *out_cost cleared. */
QWI_API QwiStatus qwi_view_estimate(const QwiView *view, const QwiViewRequest *request,
                                    QwiViewCost *out_cost);



/* ========================================================================= */
/* M6-3: async jobs, prefetch, output cache, accounting, context shutdown   */
/* ========================================================================= */

/* QwiViewRequest.flags bit added in M6-3.  Zero means a CURRENT request.
 * QWI_VIEW_REQUEST_PREFETCH is only accepted by qwi_executor_submit and only
 * when the executor has prefetch enabled (else QWI_E_UNSUPPORTED detail
 * "view.prefetch_disabled").  qwi_view_render and qwi_view_estimate reject it
 * (QWI_E_INVALID_ARGUMENT "argument.enum").  Other flag bits stay invalid. */
#define QWI_VIEW_REQUEST_PREFETCH (1u << 0)

/* timeout_ms value meaning "wait without a deadline" (wait/drain/shutdown). */
#define QWI_WAIT_INFINITE ((uint32_t)0xffffffffu)

/* Async job state reported by qwi_job_poll / qwi_job_wait.  SUCCEEDED means
 * the worker finished without error; whether the pixels may still be
 * delivered is decided by qwi_job_result (generation check -> QWI_E_STALE). */
typedef enum QwiJobState {
    QWI_JOB_QUEUED = 0,
    QWI_JOB_RUNNING = 1,
    QWI_JOB_SUCCEEDED = 2,
    QWI_JOB_FAILED = 3,
    QWI_JOB_CANCELLED = 4
} QwiJobState;

typedef struct QwiExecutor QwiExecutor; /* opaque context-owned executor handle */
typedef struct QwiJob QwiJob;           /* opaque job handle (one submitted job) */

/* Executor configuration (32 bytes).  A worker pool runs jobs submitted to the
 * executor; the calling thread never blocks on decode.  QwiExecutorOptions:
 *   worker_count      0 = default 1; 1..64 worker threads.
 *   queue_depth       0 = default 32; 1..4096 waiting (not running) jobs.
 *   prefetch_enabled  0 default OFF, 1 ON; any other value -> argument.enum.
 *   max_live_jobs     0 = inherit: min(context budget max_live_jobs if nonzero,
 *                     worker_count + queue_depth).  A nonzero value 1..4096
 *                     caps queued+running jobs for this executor and also
 *                     cannot exceed the context budget max_live_jobs when set.
 *   reserved[2]       must be 0.
 * Exceeding the live-jobs cap or queue depth -> QWI_E_LIMIT
 * "budget.live_jobs".  worker_count/queue_depth above the ceilings ->
 * QWI_E_OUT_OF_RANGE "executor.options". */
typedef struct QwiExecutorOptions {
    uint32_t struct_size;
    uint32_t version;
    uint32_t worker_count;
    uint32_t queue_depth;
    uint32_t prefetch_enabled;
    uint32_t max_live_jobs;
    uint32_t reserved[2];
} QwiExecutorOptions;

#define QWI_EXECUTOR_OPTIONS_INIT { (uint32_t)sizeof(QwiExecutorOptions), \
    (uint32_t)QWI_BROWSE_API_VERSION, 0u, 0u, 0u, 0u, { 0u, 0u } }

/* ---- Output cache (M6-3) ------------------------------------------------ */

/* Bounded LRU cache of rendered view outputs.  An entry is the exact RGBA8
 * tile byte string a qwi_view_render would return for one request, together
 * with the key below.  A cache is context-owned (qwi_cache_release or context
 * release) and may be attached to any number of views of the same context
 * through QwiViewOptions.cache.  Cache hit: qwi_view_render AND qwi_job_result
 * return a new QwiBuffer with the cached bytes without decoding and set
 * QWI_VIEW_FLAG_FROM_CACHE plus cache_bytes = entry bytes, decoded_bytes = 0,
 * working_bytes = 0; generation still bumps like any render.  Cache miss:
 * normal decode, then the output is stored when it fits (cache_bytes = bytes
 * charged to the cache, FROM_CACHE not set).  No cache / entry does not fit /
 * budget 0: cache_bytes = 0.  A cache hit is only served for the identical
 * key; a changed source content digest never matches an old entry.
 *
 * Key: source identity + QwiViewOptions.revision + frame + orientation policy
 * + colour policy + output kind (view tile RGBA8) + scale_num/scale_den +
 * viewport_width/height + tile_x/tile_y/tile_width/tile_height +
 * origin_x_q32/origin_y_q32.  Byte sources use the content tag (all bytes)
 * plus total size, so identical content opened twice shares entries.
 * Positional (reader-backed) sources use the unique identity of this open
 * (a reopened path is a new identity, so a replaced file never hits old
 * pixels) plus total size and revision; see qwi_source_info().  Outputs are
 * immutable and copied on hit;
 * entries are never handed out by reference.  Async jobs (current AND
 * prefetch) use this same cache through the view; a prefetch job that finishes
 * populates it so a later current job or render hits.  A cached job result is
 * still subject to the job generation check (qwi_job_result -> QWI_E_STALE
 * when superseded).  M7: reader-backed views created with cache == NULL and
 * without QWI_VIEW_OPTION_NO_DEFAULT_CACHE get an SDK-internal cache bounded
 * by min(32 MiB, total/4), created lazily on first use, owned by the view and
 * released with it/its context; it is charged to QWI_ACCT_CACHE and the
 * session total like any explicit cache.  Byte-source views keep the M6
 * default (cache == NULL means no retention).  A cache whose max_bytes == 0
 * (or a view with QWI_VIEW_OPTION_NO_DEFAULT_CACHE and no explicit cache)
 * retains nothing.  Also, M7 may cache a larger scaled window than the
 * requested tile to serve later pan/zoom requests; entries are always
 * validated by the key fields above (same source identity/revision/frame/
 * orientation/colour/scale and covering window region). */
typedef struct QwiCacheOptions {
    uint32_t struct_size;
    uint32_t version;
    uint64_t max_bytes;       /* 0 = disabled (no retention); >0 = byte cap */
    uint32_t max_entries;     /* 0 = no count cap (bytes still bound) */
    uint32_t max_entry_bytes; /* 0 = no separate per-entry cap (max_bytes applies) */
    uint64_t reserved[2];     /* must be 0 */
} QwiCacheOptions;

#define QWI_CACHE_OPTIONS_INIT { (uint32_t)sizeof(QwiCacheOptions), \
    (uint32_t)QWI_BROWSE_API_VERSION, UINT64_C(0), 0u, 0u, { UINT64_C(0), UINT64_C(0) } }

/* qwi_cache_stats counters: hits/misses are lookup outcomes; entries, bytes
 * and peak_bytes describe the retained state now / the high-water mark;
 * stores = entries admitted, rejected_too_large = outputs not admitted because
 * of max_entry_bytes or max_bytes, invalidations = entries dropped by the two
 * invalidate calls or clear. */
typedef struct QwiCacheStats {
    uint32_t struct_size;
    uint32_t version;
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
    uint64_t entries;
    uint64_t bytes;
    uint64_t peak_bytes;
    uint64_t stores;
    uint64_t rejected_too_large;
    uint64_t invalidations;
    uint64_t max_bytes;
    uint64_t max_entries;
    uint64_t max_entry_bytes;
    uint64_t reserved[2];
} QwiCacheStats;

#define QWI_CACHE_STATS_INIT { (uint32_t)sizeof(QwiCacheStats), \
    (uint32_t)QWI_BROWSE_API_VERSION, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, { 0u, 0u } }

/* ---- Accounting (M6-3) -------------------------------------------------- */

#define QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN (1u << 0)

/* Per-context live/peak byte categories and counters.  All amounts are
 * bytes; live is the current amount, peak is the high-water mark since the
 * context was created.  Categories:
 *   source        immutable encoded source bytes held by open sources
 *   decoded       codec rasters produced by full-frame decodes (held only
 *                 while a render/job is running)
 *   working       per-call SDK staging raster (display RGBA8) during a view
 *                 render AND the per-view stream session/index bytes (M7,
 *                 persist while the view is alive; counted in working_live)
 *   cache         bytes retained by all cache objects of the context
 *   output        QwiBuffer bytes returned to the caller (live until released)
 *   job_metadata  QwiJob/executor bookkeeping bytes while a job handle exists
 * Counters: cache_hits/cache_misses/cache_evictions are context-wide over all
 * caches; decode_calls counts full-frame decodes (cache hits do not decode);
 * copy_calls counts pixel copies made by the SDK (cache hit copy, result
 * copy).
 * M7 scratch semantics: streaming decodes report their exact working/scratch
 * bytes, so the flag is CLEAR and scratch_peak_bytes is the largest exact
 * working set observed once only streaming paths ran.  The flag is SET (and
 * scratch_peak_bytes = UINT64_MAX) from context creation until the first
 * exact streaming decode, and permanently after any full-frame fallback
 * whose codec scratch is not observable.  No "fully bounded memory" claim is
 * made while the flag is set.  byte-source views and full-frame fallbacks set
 * it.  Dart copies are counted separately by the binding and never folded in
 * here.  Process RSS/OS cache are not claimed; mapped pages count toward the
 * process budget of the acceptance, separately from these native counters. */
typedef struct QwiAccounting {
    uint32_t struct_size;
    uint32_t version;
    uint32_t flags;            /* QWI_ACCOUNTING_FLAG_SCRATCH_UNKNOWN */
    uint32_t reserved0;
    uint64_t source_live;
    uint64_t source_peak;
    uint64_t decoded_live;
    uint64_t decoded_peak;
    uint64_t working_live;
    uint64_t working_peak;
    uint64_t cache_live;
    uint64_t cache_peak;
    uint64_t output_live;
    uint64_t output_peak;
    uint64_t job_metadata_live;
    uint64_t job_metadata_peak;
    uint64_t cache_hits;
    uint64_t cache_misses;
    uint64_t cache_evictions;
    uint64_t decode_calls;
    uint64_t copy_calls;
    uint64_t scratch_peak_bytes; /* UINT64_MAX when unknown */
    uint64_t reserved[4];        /* must be 0 */
} QwiAccounting;

#define QWI_ACCOUNTING_INIT { (uint32_t)sizeof(QwiAccounting), \
    (uint32_t)QWI_BROWSE_API_VERSION, 0u, 0u, \
    UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), \
    UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), \
    UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0), \
    { UINT64_C(0), UINT64_C(0), UINT64_C(0), UINT64_C(0) } }

/* ---- Executor / job entry points (M6-3) --------------------------------- */

/* Create an executor with a private worker pool.  options may be NULL =
 * QWI_EXECUTOR_OPTIONS_INIT.  *out_executor is NULL on failure. */
QWI_API QwiStatus qwi_executor_create(QwiContext *context, const QwiExecutorOptions *options,
                                      QwiExecutor **out_executor);

/* Release an executor: pending queued jobs become cancelled, running jobs are
 * cancelled and the call returns when the workers have stopped.  NULL / already
 * released is a no-op.  Job handles already handed out stay valid until
 * qwi_job_release. */
QWI_API void qwi_executor_release(QwiExecutor *executor);

/* Submit one view request asynchronously.  The request is validated exactly
 * like qwi_view_estimate (invalid requests return the same status/details and
 * create no job; budget pre-flight happens here, before enqueue).
 *   current request (flags from the request, PREFETCH clear): bumps
 *       view generation by 1, the job carries that generation, and all queued
 *       prefetch jobs of this view are cancelled eagerly.
 *   prefetch request (QWI_VIEW_REQUEST_PREFETCH, executor prefetch enabled):
 *       does NOT bump the view generation (never supersedes the current
 *       generation); carries the current generation value; lower priority
 *       than every current request; cancelled eagerly when a current request
 *       on the same view is submitted.
 * Ordering: current requests are served before queued prefetch work.
 * Both kinds use the cache attached to the view (see qwi_job_result): a hit
 * skips the decode and reports FROM_CACHE with decoded_bytes = 0; a miss
 * decodes and populates the cache when admitted.  A prefetch job that
 * finishes populates the cache so a later current job or qwi_view_render with
 * the same key hits.
 * Refusals: context shut down -> QWI_E_CLOSED "context.closed"; prefetch bit
 * without prefetch enabled -> QWI_E_UNSUPPORTED "view.prefetch_disabled";
 * live-jobs / queue cap -> QWI_E_LIMIT "budget.live_jobs".
 * *out_job is NULL on failure.  A job handle is released with
 * qwi_job_release (not by qwi_executor_release).
 */
QWI_API QwiStatus qwi_executor_submit(QwiExecutor *executor, QwiView *view,
                                     const QwiViewRequest *request, QwiJob **out_job);

/* Block until no job of this executor is queued or running, or timeout.
 * timeout_ms 0 = just test; QWI_WAIT_INFINITE = no deadline.  Returns QWI_OK
 * when drained, QWI_E_TIMEOUT when the deadline expired. */
QWI_API QwiStatus qwi_executor_drain(QwiExecutor *executor, uint32_t timeout_ms);

/* Enable/disable prefetch for future submissions (enabled != 0 = on).
 * Disabling also cancels all queued prefetch jobs immediately. */
QWI_API QwiStatus qwi_executor_set_prefetch(QwiExecutor *executor, int enabled);

/* Query the job state without blocking.  out_state may be NULL.
 * Valid after the job is released? No: a released job handle is closed
 * (QWI_E_CLOSED "closed.handle"). */
QWI_API QwiStatus qwi_job_poll(const QwiJob *job, QwiJobState *out_state);

/* Wait until the job is finished (SUCCEEDED / FAILED / CANCELLED) or the
 * timeout expires.  timeout_ms 0 = immediate; QWI_WAIT_INFINITE = no deadline.
 * Returns QWI_OK when the job is finished (inspect out_state, then call
 * qwi_job_result for the outcome), QWI_E_TIMEOUT when it is still queued or
 * running.  May be called from any thread while workers run. */
QWI_API QwiStatus qwi_job_wait(QwiJob *job, uint32_t timeout_ms, QwiJobState *out_state);

/* Fetch the result.  out_buffer is required and receives a NEW QwiBuffer
 * (caller releases) only when the job SUCCEEDED and its generation is still
 * the view's current generation.  out_result is optional.
 *   success + current generation -> QWI_OK, buffer with the tile, result
 *   success but superseded        -> QWI_E_STALE, *out_buffer = NULL
 *   job was cancelled             -> QWI_E_CANCELLED, *out_buffer = NULL
 *   job failed                    -> the failure status (e.g. QWI_E_LIMIT
 *                                    "budget.decoded"), *out_buffer = NULL
 *   still queued/running          -> QWI_E_STATE "job.not_ready"
 * Jobs use the cache attached to the view (QwiViewOptions.cache), exactly like
 * qwi_view_render: a cache hit delivers FROM_CACHE with decoded_bytes = 0,
 * working_bytes = 0, cache_bytes = entry bytes and skips the decode; a miss
 * decodes and (when admitted) populates the cache.  A prefetch job therefore
 * populates the cache for a later current job or synchronous render of the
 * same key.  The generation rule stands even for a cached result: a job whose
 * generation was superseded is QWI_E_STALE and its pixels are never delivered.
 * Every call returns a fresh copy of the pixels; the job keeps them until
 * qwi_job_release.  On any failure *out_buffer = NULL and out_result (if
 * given) is cleared. */
QWI_API QwiStatus qwi_job_result(QwiJob *job, QwiBuffer **out_buffer,
                                 QwiViewResult *out_result);

/* Cancel a job from any thread at any time (never queued; atomic flag).
 * Queued jobs become CANCELLED; a running job's cancel flag is set and the
 * worker aborts as soon as the decode/copy polls it.  A finished job is not
 * changed.  Returns QWI_OK (also when the job already finished or was already
 * cancelled); QWI_E_CLOSED for a released job handle. */
QWI_API QwiStatus qwi_job_cancel(QwiJob *job);

/* Release this job handle (NULL / already released are safe no-ops).  A
 * running job keeps an internal reference until the worker finishes; the
 * caller's handle is closed immediately. */
QWI_API void qwi_job_release(QwiJob *job);

/* Shut the context down: refuses ALL NEW WORK with QWI_E_CLOSED detail
 * "context.closed".  After shutdown starts, qwi_source_open_bytes,
 * qwi_source_open_readat, qwi_view_create, qwi_executor_create,
 * qwi_cache_create, qwi_executor_submit and qwi_view_render return QWI_E_CLOSED
 * "context.closed"; queries, statistics, wait/poll/result, cancel, release and
 * other non-work calls stay usable.  It cancels all queued and in-flight jobs
 * (same effect as qwi_job_cancel on each), and waits up to timeout_ms for the
 * workers to stop.  Returns QWI_OK when drained, QWI_E_TIMEOUT when the
 * deadline expired (repeatable; call again to keep waiting).  Repeatable and
 * idempotent.  Buffers already returned stay valid until released or context
 * release.  qwi_context_release frees everything. */
QWI_API QwiStatus qwi_context_shutdown(QwiContext *context, uint32_t timeout_ms);

/* Fill *out_accounting with the context's live/peak categories and counters
 * (see QwiAccounting).  Safe to call while workers run. */
QWI_API QwiStatus qwi_context_accounting(const QwiContext *context,
                                         QwiAccounting *out_accounting);

/* ---- Cache entry points (M6-3) ----------------------------------------- */

/* Create a context-owned LRU output cache.  options may be NULL = defaults
 * (which means max_bytes 0 = disabled/no retention).  *out_cache NULL on
 * failure. */
QWI_API QwiStatus qwi_cache_create(QwiContext *context, const QwiCacheOptions *options,
                                   QwiCache **out_cache);

/* Release a cache (NULL/already released no-ops).  Views still pointing at a
 * released cache treat it as detached (no cache, no FROM_CACHE). */
QWI_API void qwi_cache_release(QwiCache *cache);

/* Fill *out_stats (counters + current limits). */
QWI_API QwiStatus qwi_cache_stats(const QwiCache *cache, QwiCacheStats *out_stats);

/* Drop all entries now.  entries/bytes become 0; peak_bytes and cumulative
 * counters (hits/misses/evictions/stores/invalidations) are kept. */
QWI_API QwiStatus qwi_cache_clear(QwiCache *cache);

/* Change the byte cap (0 = disabled: all entries are evicted and nothing is
 * retained).  Evicts LRU entries until entries bytes <= max_bytes.  Returns
 * QWI_OK; an active context budget may still cap the effective value. */
QWI_API QwiStatus qwi_cache_set_budget(QwiCache *cache, uint64_t max_bytes);

/* Drop all entries whose key source content tag equals content_tag
 * (QwiSourceInfo.content_tag). */
QWI_API QwiStatus qwi_cache_invalidate_source(QwiCache *cache, uint64_t content_tag);

/* Drop all entries whose key caller revision/token equals generation
 * (QwiViewOptions.revision). */
QWI_API QwiStatus qwi_cache_invalidate_generation(QwiCache *cache, uint64_t generation);


/* ---------------------------------------------------------------------------
 * M6-4: animation timeline (host-owned clock)
 *
 * A QwiTimeline is a read-only timing plan over an animated source
 * (APNG, GIF, animated WebP).  The library never runs a clock: the host passes
 * the elapsed playback time to qwi_timeline_at().  Timeline animation frame
 * indexes count only real animation frames (0 .. frame_count-1; a separate
 * cover image is excluded).  To render a timeline frame through a QwiView use
 * QwiTimelineFrame.view_frame_index, i.e. view_frame_index = animation index +
 * (has_cover ? 1 : 0) when the source has a separate cover (APNG with a
 * default image), otherwise view_frame_index == animation index.  Multi-page
 * TIFF, static PNG/JPEG and any other non-animated source are rejected by
 * qwi_timeline_create with QWI_E_UNSUPPORTED and detail
 * "timeline.not_animated"; no handle is created.  A source with no animation
 * frames (including a cover-only APNG) is not animated.
 *
 * Timing comes from the engine's parsed animation facts (QwiFrameInfo
 * delay_ms / loops / has_loop).  One iteration is the sum of all animation
 * frame delays (total_duration_ms).  has_loop = 1 with loops = 0 means
 * infinite; has_loop = 1 with loops = N means N iterations (0 .. N-1);
 * has_loop = 0 means one play only.  qwi_timeline_at() wraps an infinite
 * timeline for any uint64 time_ms; a finite timeline rejects
 * time_ms >= iterations * total_duration_ms with QWI_E_OUT_OF_RANGE detail
 * "timeline.time" (the product is overflow-checked in 64-bit, and a finite
 * limit beyond UINT64_MAX is effectively unbounded for uint64 time).  Frame
 * and iteration boundaries belong to the next frame / next iteration.
 * A timeline whose delays are all zero has total_duration_ms = 0: only
 * time_ms = 0 is a valid position (frame 0, iteration 0); any time > 0 is
 * QWI_E_OUT_OF_RANGE "timeline.time".
 *
 * qwi_timeline_create() is new work: after qwi_context_shutdown() it returns
 * QWI_E_CLOSED "context.closed".  info/frame/at/seek_index are queries and
 * stay usable after shutdown.  Timelines are context-owned: release with
 * qwi_timeline_release() (NULL / already released is a no-op), or release the
 * context.  A timeline holds a reference to its source's immutable content
 * (like a view), so releasing the source does not invalidate it.
 *
 * All output structures start with struct_size/version (use the *_INIT
 * macros) and reserved words must be 0 (else QWI_E_INVALID_ARGUMENT
 * "browse.reserved").  Wrong size/version -> QWI_E_ABI (browse.struct_size /
 * browse.version).  NULL arguments -> QWI_E_INVALID_ARGUMENT "argument.null".
 * An out-of-range frame index -> QWI_E_OUT_OF_RANGE "frame.index".
 */

/* QwiTimelineInfo: timing plan facts of an animated source. */
typedef struct QwiTimelineInfo {
    uint32_t struct_size;        /* sizeof(QwiTimelineInfo), set by the caller */
    uint32_t version;            /* QWI_BROWSE_API_VERSION */
    uint32_t frame_count;        /* animation frames only (cover excluded); >= 1 */
    uint32_t has_loop;           /* 0: no loop metadata (one play); 1: loops valid */
    uint32_t loops;              /* loop count; has_loop=1 and loops=0 = infinite */
    uint32_t reserved0;          /* must be 0 */
    uint64_t total_duration_ms;  /* sum of frame delays = one iteration */
    uint64_t reserved[2];        /* must be 0 */
} QwiTimelineInfo;

/* QwiTimelineFrame: timing facts for one animation frame. */
typedef struct QwiTimelineFrame {
    uint32_t struct_size;        /* sizeof(QwiTimelineFrame), set by the caller */
    uint32_t version;            /* QWI_BROWSE_API_VERSION */
    uint32_t frame_index;        /* animation frame index 0 .. frame_count-1 */
    uint32_t delay_ms;           /* frame duration in milliseconds */
    uint32_t view_frame_index;   /* index for QwiViewRequest.frame / frame_info */
    uint32_t reserved0;          /* must be 0 */
    uint64_t start_ms;           /* frame start offset within one iteration */
    uint64_t reserved[2];        /* must be 0 */
} QwiTimelineFrame;

/* QwiTimelinePosition: where a playback time lands. */
typedef struct QwiTimelinePosition {
    uint32_t struct_size;        /* sizeof(QwiTimelinePosition), set by the caller */
    uint32_t version;            /* QWI_BROWSE_API_VERSION */
    uint32_t frame_index;        /* animation frame index 0 .. frame_count-1 */
    uint32_t frame_delay_ms;     /* duration of that frame */
    uint64_t iteration;          /* zero-based loop iteration */
    uint64_t local_ms;           /* time since the ITERATION's start (0 .. total-1);
                                  * e.g. APNG blend/dispose t=2249 -> frame 4, iter 2, local 749 */
    uint64_t frame_start_ms;     /* frame start offset within one iteration */
    uint64_t iteration_start_ms; /* absolute time_ms at the start of this iteration */
    uint64_t frame_local_ms;     /* time since the frame's start (local_ms - frame_start_ms,
                                  * 0 .. frame_delay_ms-1) */
    uint64_t reserved0;          /* must be 0 */
} QwiTimelinePosition;

#define QWI_TIMELINE_INFO_INIT { (uint32_t)sizeof(QwiTimelineInfo), \
    (uint32_t)QWI_BROWSE_API_VERSION, 0u, 0u, 0u, 0u, 0u, { 0u, 0u } }
#define QWI_TIMELINE_FRAME_INIT { (uint32_t)sizeof(QwiTimelineFrame), \
    (uint32_t)QWI_BROWSE_API_VERSION, 0u, 0u, 0u, 0u, 0u, { 0u, 0u } }
#define QWI_TIMELINE_POSITION_INIT { (uint32_t)sizeof(QwiTimelinePosition), \
    (uint32_t)QWI_BROWSE_API_VERSION, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u }

typedef struct QwiTimeline QwiTimeline; /* opaque */

/* Create a timeline for an animated source.  Static images, multi-page TIFF
 * and cover-only sources -> QWI_E_UNSUPPORTED "timeline.not_animated" (no
 * handle).  After context shutdown -> QWI_E_CLOSED "context.closed". */
QWI_API QwiStatus qwi_timeline_create(QwiSource *source, QwiTimeline **out_timeline);

/* Release a timeline (NULL / already released no-op). */
QWI_API void qwi_timeline_release(QwiTimeline *timeline);

/* Fill *out_info: animation frame count, loops/has_loop and total duration. */
QWI_API QwiStatus qwi_timeline_info(const QwiTimeline *timeline, QwiTimelineInfo *out_info);

/* Fill *out_frame with the delay/start of animation frame frame_index
 * (0 .. frame_count-1; else QWI_E_OUT_OF_RANGE "frame.index"). */
QWI_API QwiStatus qwi_timeline_frame(const QwiTimeline *timeline, uint32_t frame_index,
                                     QwiTimelineFrame *out_frame);

/* Map an absolute playback time (ms since playback start) to a
 * QwiTimelinePosition.  Infinite timelines wrap for any uint64 time; finite
 * timelines return QWI_E_OUT_OF_RANGE "timeline.time" when time_ms is at or
 * past the end of the last allowed iteration.  Boundaries start the next
 * frame / next iteration. */
QWI_API QwiStatus qwi_timeline_at(const QwiTimeline *timeline, uint64_t time_ms,
                                  QwiTimelinePosition *out_position);

/* Position at the start of animation frame frame_index in iteration 0
 * (frame index out of range -> QWI_E_OUT_OF_RANGE "frame.index"). */
QWI_API QwiStatus qwi_timeline_seek_index(const QwiTimeline *timeline, uint32_t frame_index,
                                          QwiTimelinePosition *out_position);


#ifdef __cplusplus
}
#endif

#include "qwi_owned.h"

#endif /* QUIREWISE_IMAGE_SDK_QWI_BROWSE_H */
