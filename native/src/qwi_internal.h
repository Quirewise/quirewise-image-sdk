/*
 * Quirewise Image SDK - private implementation header.  Never installed.
 */
#ifndef QWI_INTERNAL_H
#define QWI_INTERNAL_H

#include "quirewise/image_sdk/qwi.h"
#include "quirewise/image/pixels.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QWI_CONTEXT_MAGIC 0x51574943u /* "QWIC" */
#define QWI_ERROR_MESSAGE_MAX 320
#define QWI_ERROR_DETAIL_MAX 64
#define QWI_ERROR_OPERATION_MAX 48

/* ------------------------------------------------------------------------- */
/* Thread-local structured error                                             */
/* ------------------------------------------------------------------------- */

typedef struct QwiErrorState {
    QwiStatus status;
    QwiErrorCategory category;
    char operation[QWI_ERROR_OPERATION_MAX];
    char message[QWI_ERROR_MESSAGE_MAX];
    char detail[QWI_ERROR_DETAIL_MAX];
} QwiErrorState;

/* Copy a C string safely; always NUL terminates when size > 0. */
void qwi__copy_cstr(char *destination, size_t size, const char *source);

/* Reset the calling thread's error record and set the current operation name.
 * Called at entry of every operational entry point.  Pure query/name getters
 * and the qwi_error_* family do not call it. */
void qwi__error_reset(const char *operation);

/* Record a failure for the current operation and return `status`.  `format`
 * may be NULL; `detail` may be NULL (stored as ""). */
QwiStatus qwi__fail(QwiStatus status, QwiErrorCategory category, const char *detail,
                    const char *format, ...);
/* Status most recently recorded on this thread (QWI_OK when none). */
QwiStatus qwi__last_status(void);
/* M7: nested internal use of a public entry (e.g. open_path -> open_readat,
 * view render -> internal cache creation) must not leak the inner operation
 * name or its ignored error into the outer call's visible error record.  Save
 * the thread-local record + pending operation, then either restore it
 * completely (ignored nested call) or adopt the inner failure while keeping
 * the outer operation name. */
typedef struct QwiErrorScope {
    QwiErrorState state;
    char pending[QWI_ERROR_OPERATION_MAX];
} QwiErrorScope;
void qwi__error_scope_save(QwiErrorScope *scope);
void qwi__error_scope_restore(QwiErrorScope *scope);
void qwi__error_scope_adopt(QwiErrorScope *scope, QwiStatus nested_status);
#if defined(__GNUC__) || defined(__clang__)
#define QWI_PRINTF_LIKE(a, b) __attribute__((format(printf, a, b)))
#else
#define QWI_PRINTF_LIKE(a, b)
#endif

/* ------------------------------------------------------------------------- */
/* Handles and context                                                       */
/* ------------------------------------------------------------------------- */

typedef enum QwiHandleKind {
    QWI_HANDLE_PROJECT = 1,
    QWI_HANDLE_SNAPSHOT = 2,
    QWI_HANDLE_BUFFER = 3,
    QWI_HANDLE_PREVIEW = 4,
    QWI_HANDLE_SOURCE = 5, /* M6-1 browse source (qwi_browse.h) */
    QWI_HANDLE_VIEW = 6,   /* M6-2 view (qwi_browse.h) */
    QWI_HANDLE_EXECUTOR = 7, /* M6-3 async executor */
    QWI_HANDLE_JOB = 8,      /* M6-3 job */
    QWI_HANDLE_CACHE = 9,    /* M6-3 output cache */
    QWI_HANDLE_TIMELINE = 10 /* M6-4 animation timeline */
} QwiHandleKind;

/*
 * Public handles (QwiContext, QwiProject, QwiSnapshot, QwiBuffer) are opaque
 * pointers to the following structures.  They live in a per-context linked
 * list and are never freed or reused before qwi_context_release(), so a
 * released handle can still be recognised as closed without touching freed
 * memory.  The payload is freed when the handle is released.
 */
typedef struct QwiHandle {
    struct QwiHandle *next;
    struct QwiHandle *deferred_next; /* M7: internal-cache deferred release list */
    struct QwiContext *context;
    uint32_t kind; /* QwiHandleKind */
    uint32_t released;
    void *payload;
} QwiHandle;

struct QwiContext {
    uint32_t magic;
    uint32_t max_dimension;
    uint32_t max_instances;
    uint64_t max_pixels;
    uint64_t max_encoded_bytes;
    uint64_t max_undo_depth;
    uint32_t max_encoded_explicit;   /* M7: caller supplied max_encoded_bytes */
    uint32_t max_pixels_explicit;    /* M7: caller supplied max_pixels */
    uint32_t budget_source_explicit; /* M7: caller supplied budget.max_source_bytes */
    uint32_t budget_decoded_explicit;
    uint32_t budget_working_explicit;
    uint32_t budget_output_explicit;
    uint64_t browse_source_cap;      /* M7: effective reader-backed browse cap */
    QwiHandle *handles;
    /* M6-2 effective budget caps (qwi_view.c); initialised from the limits above. */
    uint64_t budget_source_bytes;
    uint64_t budget_decoded_bytes;
    uint64_t budget_working_bytes;
    uint64_t budget_output_bytes;
    uint64_t budget_cache_bytes;
    uint64_t budget_live_jobs;
    /* M7: total native session budget and in-flight admission.  The sum of
     * accounted live categories plus reserved_bytes may not exceed
     * budget_total_bytes. */
    uint64_t budget_total_bytes;
    uint64_t reserved_bytes;
    uint64_t reserved_peak_bytes;
    uint64_t total_peak_bytes;
    /* M7: true when at least one decode used a codec path whose internal
     * scratch was not observable (full-frame fallback); stream paths report
     * exact working bytes. */
    uint32_t scratch_unknown;
    uint32_t scratch_unknown_observed; /* an unobservable-scratch decode really ran */
    uint32_t reserved_flags;
    uint64_t scratch_peak_bytes;
    void *deferred_caches; /* M7: QwiHandle list of internal caches to release */
    uint32_t releasing;    /* 1 while qwi_context_release tears down */
    /* M6-3 */
    void *sync;               /* QwiSync* (qwi_async.c): lock + cond for async/accounting */
    uint32_t shutdown;        /* 1 after qwi_context_shutdown started */
    uint64_t acct_live[6];    /* accounting categories (see qwi__acct_*) */
    uint64_t acct_peak[6];
    uint64_t acct_cache_hits;
    uint64_t acct_cache_misses;
    uint64_t acct_cache_evictions;
    uint64_t acct_decode_calls;
    uint64_t acct_copy_calls;
};

/* M6-3 accounting categories */
enum {
    QWI_ACCT_SOURCE = 0,
    QWI_ACCT_DECODED = 1,
    QWI_ACCT_WORKING = 2,
    QWI_ACCT_CACHE = 3,
    QWI_ACCT_OUTPUT = 4,
    QWI_ACCT_JOB = 5,
    QWI_ACCT_CATEGORIES = 6
};
/* M6-3 accounting counters */
enum {
    QWI_ACCT_CTR_HIT = 0,
    QWI_ACCT_CTR_MISS = 1,
    QWI_ACCT_CTR_EVICT = 2,
    QWI_ACCT_CTR_DECODE = 3,
    QWI_ACCT_CTR_COPY = 4
};

/* ------------------------------------------------------------------------- */
/* Immutable resources, placements and states                                */
/* ------------------------------------------------------------------------- */

typedef struct QwiResource {
    uint32_t refcount;
    char id[QWI_ID_MAX];
    uint32_t width;
    uint32_t height;
    size_t size; /* width * height * 4 */
    uint8_t *rgba;
} QwiResource;

typedef struct QwiPlacement {
    char id[QWI_ID_MAX];
    QwiResource *resource;
    int64_t x;
    int64_t y;
    int64_t order;
} QwiPlacement;

/* Provenance recorded when a state is opened/created (M3).  It travels with
 * the state through edits/undo/transforms and is never serialised into IR. */
typedef struct QwiProvenance {
    uint32_t format;           /* QwiSourceFormat */
    uint32_t exif_orientation; /* raw EXIF Orientation tag 0..8 (0 = absent) */
    uint32_t metadata_discarded; /* nonzero when JPEG APP1..APP15/COM metadata was dropped */
} QwiProvenance;

/* A state is immutable once published.  Placements are stored in ascending
 * `order`, which is also the guaranteed unique paint order. */
typedef struct QwiState {
    uint32_t refcount;
    char canvas_id[QWI_ID_MAX];
    uint32_t width;
    uint32_t height;
    uint32_t placement_count;
    QwiPlacement *placements;
    QwiProvenance source;
} QwiState;

typedef struct QwiProjectObj {
    struct QwiContext *context;
    QwiState *current; /* owned reference */
    QwiState **undo;   /* owned references; undo[undo_count - 1] is most recent */
    uint32_t undo_count;
    uint32_t undo_capacity;
} QwiProjectObj;

typedef struct QwiSnapshotObj {
    QwiState *state; /* owned reference; independent of the project's lifetime */
    struct QwiContext *context; /* context that owns the snapshot handle */
} QwiSnapshotObj;

typedef struct QwiBufferObj {
    struct QwiContext *context; /* M6-3: for output byte accounting */
    uint8_t *data;
    size_t size;
    uint32_t format; /* QwiBufferFormat */
    uint32_t width;
    uint32_t height;
    void (*release_fn)(void *);
    void *release_arg;
} QwiBufferObj;

/* ------------------------------------------------------------------------- */
/* Core helpers (qwi_core.c)                                                 */
/* ------------------------------------------------------------------------- */

QwiResource *qwi__resource_new(const char *id, uint32_t width, uint32_t height,
                               uint8_t *rgba_taken);
void qwi__resource_ref(QwiResource *resource);
void qwi__resource_unref(QwiResource *resource);

QwiState *qwi__state_new(const char *canvas_id, uint32_t width, uint32_t height);
void qwi__state_ref(QwiState *state);
void qwi__state_unref(QwiState *state);
/* Deep-copies placements (each resource gains a reference) and canvas id. */
QwiState *qwi__state_clone(const QwiState *source);
/* Returns 1 when `candidate` is already used by the canvas id, an instance id
 * or a resource id of `state` (or by canvas_id if not covered). */
int qwi__state_id_used(const QwiState *state, const char *candidate);
/* Writes a unique id to out (size QWI_ID_MAX): `base`, or `base-2`, `base-3`,
 * ... truncated as needed to fit. */
void qwi__state_unique_id(const QwiState *state, const char *base, char *out);

QwiHandle *qwi__handle_new(QwiContext *context, QwiHandleKind kind, void *payload);
/* Resolve a handle for an operation.  Returns the payload, or NULL after
 * recording QWI_E_CLOSED (closed.handle). */
void *qwi__resolve_handle(const void *handle, QwiHandleKind kind);
/* Release helper for the public *_release() functions: NULL, already released,
 * unknown-kind and double releases are tolerated no-ops. */
void qwi__release_handle(void *handle, QwiHandleKind kind);

/* Payload destructors, called by qwi__release_handle / context release. */
void qwi__preview_payload_free(void *payload);
void qwi__source_payload_free(void *payload);
/* M6-2 view: source payload type (moved here so qwi_view.c can plan costs). */
#define QWI_SOURCE_KIND_OWNED 1u
#define QWI_SOURCE_KIND_BORROWED 2u
#define QWI_SOURCE_KIND_READER 3u

typedef struct QwiSourceContent {
    uint32_t refcount;
    uint64_t tag;
    size_t size;
    uint8_t bytes[];
} QwiSourceContent;

typedef struct QwiSource {
    struct QwiContext *context;
    uint32_t kind;
    uint32_t refs;             /* payload reference count (handles + views) */
    uint64_t source_id;        /* M7: unique immutable identity of this open handle */
    QwiSourceContent *content; /* owned copy (kind == OWNED), shared by qwi_source_share */
    const uint8_t *bytes;      /* contiguous view (content->bytes or the borrowed pointer) */
    QwiReadAt read_at;         /* positional reader (kind == READER) */
    void *user;
    uint64_t total_size;
    uint64_t requested_bytes;
    uint64_t read_bytes;
    /* M7: handle-local reader traffic facts for qwi_source_reader_stats(). */
    uint64_t reader_calls;
    uint64_t reader_max_request;
    uint64_t reader_min_offset;
    uint64_t reader_max_end;
    uint64_t reader_short_reads;
    void (*reader_user_free)(void *); /* closes an SDK-owned file handle */
    uint32_t decoded_bpp;      /* bytes per pixel of A's default full decode (out_format) */
    uint32_t png_interlaced;   /* M7: PNG/APNG Adam7 scan detected from the IHDR */
    uint32_t reader_io_self_counted; /* POSIX prefetch owns I/O counters during a decode */
    uint32_t acct_source_counted; /* M6-3: this source added its bytes to context source accounting */
    QwiSourceInfo info;        /* facts; requested/read counters are refreshed from above */
} QwiSource;

void qwi__source_unref(QwiSource *source);
QwiStatus qwi_image_failure(QwStatus status, const char *what);
/* M7: reader adapter shared with the stream session (defined in qwi_source.c). */
typedef struct QwiSourceReadContext {
    QwiSource *source;
    int count; /* accumulate into the handle counters */
} QwiSourceReadContext;
void qwi__source_make_reader(QwiSource *source, QwiSourceReadContext *context, int count,
                             QwImagePixelsReader *reader);
/* POSIX only: background read-ahead ring for SDK-owned file sources
 * (qwi_source_open_path).  Start just before a stream decode and stop (join)
 * immediately after it returns; returns 1 only when a prefetch thread was
 * actually started by this call (so the caller stops only its own). */
int qwi__source_prefetch_start(QwiSource *source);
void qwi__source_prefetch_stop(QwiSource *source);
#if defined(QWI_HAVE_IMAGE_STREAM_PLAN)
/* Persistent per-view streaming session: owns the reader adapter (the source
 * itself stays owned by the view's source reference) and the Image session
 * with its bounded checkpoint index.  Not thread-safe; the view serialises
 * plan/decode through its session lock. */
typedef struct QwiStreamSession {
    QwiSource *source;
    QwiSourceReadContext read_context;
    QwImagePixelsReader reader;
    QwImagePixelsStreamSession *session;
    uint64_t session_bytes; /* fixed session bytes reported by Image */
} QwiStreamSession;
QwiStatus qwi__stream_session_create(QwiSource *source, QwiStreamSession **out_session);
void qwi__stream_session_release(QwiStreamSession *session);
QwStatus qwi__stream_session_plan(QwiStreamSession *session,
                                  const QwImagePixelsStreamRequest *request,
                                  QwImagePixelsStreamPlan *out_plan);
QwStatus qwi__stream_session_decode(QwiStreamSession *session,
                                    const QwImagePixelsStreamRequest *request,
                                    QwImagePixels *out_image, QwImagePixelsStreamInfo *out_info,
                                    QwImagePixelsStats *out_stats);
#endif
/* Internal frame facts for a resolved source payload (no handle resolution). */
QwiStatus qwi__source_frame_info_payload(QwiSource *resolved, uint32_t index,
                                         QwiFrameInfo *out_info);
uint64_t qwi__browse_source_cap(const QwiContext *context);
/* Full-frame decode for a view: A thumbnail stats at exact box dims, orientation
 * APPLY (AUTO) or STORED (RAW).  Returns RGBA32 tight pixels in *out_pixels. */
QwiStatus qwi__source_view_decode(QwiSource *source, uint32_t image_frame_index,
                                  uint32_t box_width, uint32_t box_height, int apply_orientation,
                                  QwImagePixelsCancelFn cancel, void *cancel_context,
                                  QwImagePixels *out_pixels, QwImagePixelsStats *out_stats);
QwStatus qwi__source_stream_region(QwiSource *source,
                                   const QwImagePixelsStreamRequest *request,
                                   QwImagePixels *out_image,
                                   QwImagePixelsStreamInfo *out_info,
                                   QwImagePixelsStats *out_stats);
void qwi__view_payload_free(void *payload);
void qwi__project_payload_free(QwiProjectObj *project);
void qwi__snapshot_payload_free(QwiSnapshotObj *snapshot);
void qwi__buffer_payload_free(QwiBufferObj *buffer);

/* Create a buffer handle from owned bytes.  `release_fn(release_arg)` is
 * called exactly once to free the bytes (release_arg is usually data).  On
 * failure the bytes are released here and NULL is returned with QWI_E_NOMEM
 * recorded. */
QwiBuffer *qwi__buffer_new(QwiContext *context, uint8_t *data, size_t size, uint32_t format,
                           uint32_t width, uint32_t height, void (*release_fn)(void *),
                           void *release_arg);
/* M7: create a buffer whose output bytes were already admitted/reserved by
 * qwi__memory_admit_total().  The reservation is committed to QWI_ACCT_OUTPUT
 * (or released on failure). */
QwiBuffer *qwi__buffer_new_reserved(QwiContext *context, uint8_t *data, size_t size,
                                    uint32_t format, uint32_t width, uint32_t height,
                                    void (*release_fn)(void *), void *release_arg);

/* ------------------------------------------------------------------------- */
/* Project / editing / PNG / IR / output entry internals                     */
/* ------------------------------------------------------------------------- */

/* Create the standard one-instance state ("canvas" / "first" / "source", at
 * 0,0 order 0) taking ownership of the RGBA bytes.  Used by from_rgba and
 * open_bytes.  `source` records provenance; NULL means QWI_SOURCE_RGBA8 with
 * no orientation/metadata. */
QwiStatus qwi__project_from_rgba_owned(QwiContext *context, uint32_t width, uint32_t height,
                                       uint8_t *rgba_taken, const QwiProvenance *source,
                                       QwiProject **out_project);

/* Record provenance on a fresh state (used by qwi_open_ir). */
void qwi__state_set_source(QwiState *state, uint32_t format, uint32_t exif_orientation,
                           uint32_t metadata_discarded);

/* Reset `project`'s undo history (used by open_ir). */
void qwi__project_clear_undo(QwiProjectObj *project);

/* Pixel helpers shared by qwi_ir.c and project.c. */
QwiStatus qwi__check_geometry(QwiContext *context, uint32_t width, uint32_t height);


/* ------------------------------------------------------------------------- */
/* M6-2/M6-3 view internals (shared by qwi_view.c and qwi_async.c)           */
/* ------------------------------------------------------------------------- */

typedef struct QwiViewObj {
    QwiContext *context;   /* context owning the handle (buffer allocation) */
    QwiSource *source;     /* holds one payload reference (source->refs) */
    uint32_t orientation;  /* QWI_ORIENTATION_APPLY / STORED */
    uint32_t colour_policy;
    uint32_t refs;         /* payload refs: handle + jobs + views */
    uint64_t generation;   /* bumped by 1 on every current submit/render call */
    QwiCache *cache;       /* M6-3 optional attached cache handle (may be NULL) */
    QwiCache *owned_cache; /* M7: SDK-internal default cache handle (may be NULL) */
    uint32_t flags;        /* M7: QwiViewOptions.flags */
    void *session;         /* M7: QwiStreamSession* for reader-backed streaming */
    void *session_lock;    /* M7: per-view serialisation mutex for the session */
    uint64_t session_reserved; /* M7: session+index bytes committed to WORKING */
    /* M7: per-view frame/page facts cache (multi-page TIFF frame_info must not
     * re-read the file on every plan/path/render).  Protected by session_lock. */
    QwiFrameInfo frame_cache[8];
    uint32_t frame_cache_mask;
    uint64_t revision;     /* M6-3 caller revision/token in the cache key */
} QwiViewObj;

typedef struct QwiViewPlan {
    QwiFrameInfo frame;
    uint32_t dec_w;        /* stored decode raster dims */
    uint32_t dec_h;
    uint32_t dw;           /* view display dims after orientation policy */
    uint32_t dh;
    uint64_t sw;           /* scaled dims */
    uint64_t sh;
    uint32_t tile_x;
    uint32_t tile_y;
    uint32_t tile_w;
    uint32_t tile_h;
    uint32_t flags;
    uint32_t image_frame_index;
    int apply_orientation;
    uint64_t decoded_bytes;
    uint64_t working_bytes;
    uint64_t output_bytes;
    uint64_t source_bytes;  /* M7: bytes materialised before a fallback decode (reader) */
    int native_stream;      /* M7 reader-backed native streaming path */
    int stream_random;      /* A reports a random-access (native region) stream path */
    uint32_t stream_path;      /* QwImagePixelsRegionPath reported by the plan */
    uint32_t stream_fallback;  /* QwImagePixelsStreamFallback when not supported */
    uint64_t base_working_bytes;   /* session + index reservation (already live) */
    uint64_t decode_working_bytes; /* per-call working set admitted per render */
    uint64_t stream_rows;          /* expected source rows scanned */
} QwiViewPlan;

/* Cache key (all fields that select the output). */
typedef struct QwiCacheKey {
    uint64_t content_tag;
    uint64_t total_size;
    uint64_t source_id;       /* M7: per-open identity for positional sources */
    uint64_t revision;
    uint32_t frame;
    uint32_t orientation;
    uint32_t colour_policy;
    uint32_t kind;             /* 1 = view tile RGBA8 */
    uint32_t scale_num;
    uint32_t scale_den;
    uint32_t viewport_w;
    uint32_t viewport_h;
    uint32_t tile_x;
    uint32_t tile_y;
    uint32_t tile_w;
    uint32_t tile_h;
    int64_t origin_x;
    int64_t origin_y;
} QwiCacheKey;

void qwi__view_payload_free(void *payload);
void qwi__view_unref(QwiViewObj *view); /* payload ref drop (frees at 0) */
void qwi__view_unref_locked(QwiViewObj *view); /* ref drop while context lock held (defers cache) */
QwiStatus qwi__view_plan(QwiViewObj *view, const QwiViewRequest *request, QwiViewPlan *plan);
QwiStatus qwi__view_execute(QwiViewObj *view, const QwiViewRequest *request,
                            const QwiViewPlan *plan, uint64_t generation,
                            QwImagePixelsCancelFn cancel, void *cancel_context,
                            QwiBuffer **out_buffer, QwiViewResult *out_result);

/* Implemented in qwi_async.c: context sync + accounting helpers. */
int qwi__sync_init(QwiContext *context);
void qwi__sync_free(QwiContext *context);
void qwi__sync_lock(QwiContext *context);
void qwi__sync_unlock(QwiContext *context);
int qwi__sync_wait_ms(QwiContext *context, uint32_t timeout_ms); /* caller holds lock */
void qwi__sync_broadcast(QwiContext *context);
void qwi__context_shutdown_sync(QwiContext *context); /* used by qwi_context_release */
void qwi__acct_add(QwiContext *context, uint32_t category, uint64_t bytes);
void qwi__acct_sub(QwiContext *context, uint32_t category, uint64_t bytes);
void qwi__acct_counter(QwiContext *context, uint32_t counter, uint64_t delta);
/* M7 unified session budget primitives.  Every byte a session keeps alive
 * (source copy, materialised reader bytes, decoded raster, working set,
 * cached output, returned output, job metadata and in-flight/pending-release
 * reservations) is first admitted by qwi__memory_admit_total(); categories
 * are credited by qwi__memory_commit() and debited by qwi__memory_free().
 * Admission is atomic, checks the total budget plus the per-category caps and,
 * under pressure, first cancels queued prefetch/stale work and evicts
 * invisible cache entries before refusing with QWI_E_LIMIT "budget.total". */
QwiStatus qwi__memory_admit_total(QwiContext *context, uint64_t bytes, int reclaim);
void qwi__memory_unreserve(QwiContext *context, uint64_t bytes);
void qwi__memory_commit(QwiContext *context, uint32_t category, uint64_t bytes);
void qwi__memory_free(QwiContext *context, uint32_t category, uint64_t bytes);
uint64_t qwi__memory_live(const QwiContext *context);
/* Record codec scratch observed for one decode: known != 0 records an exact
 * peak; known == 0 marks the session as having used unobservable scratch. */
void qwi__scratch_observe(QwiContext *context, uint64_t bytes, int known);
/* Admit a streaming render: working bytes are committed to QWI_ACCT_WORKING
 * and output bytes stay reserved until the output buffer takes ownership. */
QwiStatus qwi__memory_admit(QwiContext *context, uint64_t work_bytes,
                            uint64_t output_bytes);
void qwi__memory_release_reserved(QwiContext *context, uint64_t bytes);
/* qwi__memory_admit is implemented in terms of these helpers:
 *   admit_total(work+output, 1); commit(WORKING, work); output stays reserved. */
uint64_t qwi__atomic_inc64(uint64_t *value);
uint64_t qwi__atomic_load64(const uint64_t *value);

/* qwi_async.c payload destructors / handle hooks */
void qwi__executor_payload_free(void *payload);
void qwi__job_payload_free(void *payload);
void qwi__cache_payload_free(void *payload);
void qwi__timeline_payload_free(void *payload);

/* qwi_async.c cache helpers used by qwi_view.c */
int qwi__cache_lookup(QwiCache *cache_handle, const QwiCacheKey *key, uint8_t **out_pixels,
                      size_t *out_bytes);
/* M7: find a cached scaled window (kind == 3) of the same source identity /
 * revision / frame / orientation / colour / scale that covers the requested
 * clipped rectangle in scaled coordinates.  Returns a private copy (with its
 * bytes admitted) plus the covering window rectangle. */
int qwi__cache_lookup_window(QwiCache *cache_handle, const QwiCacheKey *state_key,
                             int64_t need_x0, int64_t need_y0, int64_t need_x1, int64_t need_y1,
                             uint8_t **out_pixels, size_t *out_bytes, int64_t *out_window_x,
                             int64_t *out_window_y, uint32_t *out_window_w,
                             uint32_t *out_window_h);
uint64_t qwi__cache_store(QwiCache *cache_handle, const QwiCacheKey *key, const uint8_t *pixels,
                          size_t bytes);
/* Evict one LRU entry for session pressure; returns the freed byte count.
 * Lock is acquired inside and never held by the caller. */
uint64_t qwi__cache_evict_one_pressure(QwiCache *cache_handle);
/* M7: effective per-entry byte cap of a cache (min of its max_bytes, the
 * context's explicit cache budget and max_entry_bytes); used to decide whether
 * a full scaled overview can be retained. */
uint64_t qwi__cache_entry_limit(QwiCache *cache_handle);
/* M7 internal-cache lifetime: a view whose last reference drops may be inside
 * the context lock (job worker).  The owned cache handle is then queued and
 * drained at the next safe point outside the lock. */
void qwi__cache_defer_release_locked(QwiContext *context, QwiCache *cache_handle);
void qwi__cache_defer_release(QwiContext *context, QwiCache *cache_handle);
void qwi__cache_drain_deferred(QwiContext *context);

/* qwi_view.c helper for shutdown checks */
int qwi__context_is_shutdown(const QwiContext *context);
QwiStatus qwi__fail_context_closed(void);

#endif /* QWI_INTERNAL_H */
