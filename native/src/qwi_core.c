/*
 * Quirewise Image SDK - context, handle registry, immutable state model and
 * reference counting.
 *
 * Handles are never freed before their context is released, so a released
 * handle (a tombstone) can be recognised and reported as QWI_E_CLOSED without
 * reading freed memory.  Calling any entry point with a handle after its
 * context has been released is undefined and documented as unsupported.
 */
#include "qwi_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------- */
/* Context                                                                   */
/* ------------------------------------------------------------------------- */

static int qwi_limit_valid(uint64_t value, uint64_t hard_max, const char *detail,
                           const char **out_detail)
{
    if (value != 0u && value > hard_max) {
        *out_detail = detail;
        return 0;
    }
    return 1;
}

QwiStatus qwi_context_create(const QwiContextOptions *options, QwiContext **out_context)
{
    QwiContext *context;
    uint32_t max_dimension = 0u;
    uint32_t max_instances = 0u;
    uint64_t max_pixels = 0u;
    uint64_t max_encoded_bytes = 0u;
    uint64_t max_undo_depth = 0u;
    uint32_t max_encoded_explicit = 0u;
    uint32_t max_pixels_explicit = 0u;
    const char *bad_detail = NULL;

    qwi__error_reset("qwi_context_create");
    if (out_context == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_context_create requires a non-NULL out_context");
    }
    *out_context = NULL;

    if (options != NULL) {
        if (options->struct_size != (uint32_t)sizeof(QwiContextOptions)) {
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                             "options.struct_size",
                             "QwiContextOptions struct_size is %u, library expects %u",
                             (unsigned)options->struct_size,
                             (unsigned)sizeof(QwiContextOptions));
        }
        if (options->abi_version != (uint32_t)QWI_ABI_VERSION) {
            return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                             "options.abi_version",
                             "QwiContextOptions abi_version is %u, library implements ABI %u",
                             (unsigned)options->abi_version, (unsigned)QWI_ABI_VERSION);
        }
        if (options->reserved != 0u) {
            return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                             "options.reserved",
                             "QwiContextOptions.reserved must be 0 (got %u)",
                             (unsigned)options->reserved);
        }
        max_dimension = options->max_dimension;
        max_instances = options->max_instances;
        max_pixels = options->max_pixels;
        max_encoded_bytes = options->max_encoded_bytes;
        max_undo_depth = options->max_undo_depth;
        max_encoded_explicit = options->max_encoded_bytes != 0u ? 1u : 0u;
        max_pixels_explicit = options->max_pixels != 0u ? 1u : 0u;
    }

    if (!qwi_limit_valid(max_dimension, QWI_HARD_MAX_DIMENSION, "options.max_dimension",
                         &bad_detail) ||
        !qwi_limit_valid(max_instances, QWI_HARD_MAX_INSTANCES, "options.max_instances",
                         &bad_detail) ||
        !qwi_limit_valid(max_pixels, QWI_HARD_MAX_PIXELS, "options.max_pixels", &bad_detail) ||
        !qwi_limit_valid(max_encoded_bytes, QWI_HARD_MAX_ENCODED_BYTES,
                         "options.max_encoded_bytes", &bad_detail) ||
        !qwi_limit_valid(max_undo_depth, QWI_HARD_MAX_UNDO_DEPTH, "options.max_undo_depth",
                         &bad_detail)) {
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, bad_detail,
                         "context option %s exceeds the ABI 1 hard ceiling",
                         bad_detail != NULL ? bad_detail : "limit");
    }

    context = (QwiContext *)calloc(1, sizeof(*context));
    if (context == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating QwiContext");
    }
    context->magic = QWI_CONTEXT_MAGIC;
    context->max_dimension =
        max_dimension != 0u ? max_dimension : (uint32_t)QWI_DEFAULT_MAX_DIMENSION;
    context->max_instances =
        max_instances != 0u ? max_instances : (uint32_t)QWI_DEFAULT_MAX_INSTANCES;
    context->max_pixels = max_pixels != 0u ? max_pixels : QWI_DEFAULT_MAX_PIXELS;
    context->max_encoded_bytes =
        max_encoded_bytes != 0u ? max_encoded_bytes : QWI_DEFAULT_MAX_ENCODED_BYTES;
    context->max_undo_depth = max_undo_depth != 0u ? max_undo_depth : QWI_DEFAULT_MAX_UNDO_DEPTH;
    context->max_encoded_explicit = max_encoded_explicit;
    context->max_pixels_explicit = max_pixels_explicit;
    context->budget_source_explicit = 0u;
    /* M7 browse defaults: reader-backed browsing is governed by its own
     * total/session budget and by the browse source cap, not by the default
     * editing max_encoded_bytes.  A caller that explicitly sets
     * max_encoded_bytes or QwiBudget.max_source_bytes tightens reader-backed
     * browsing too (see qwi__browse_source_cap).  Byte sources keep using
     * max_encoded_bytes.  The legacy category caps for decoded/working/output
     * retain their historical defaults for byte-buffer compatibility. */
    context->budget_source_bytes = context->max_encoded_bytes;
    context->browse_source_cap = qwi__browse_source_cap(context);
    context->budget_decoded_bytes =
        context->max_pixels > UINT64_MAX / 4u ? UINT64_MAX : context->max_pixels * 4u;
    context->budget_working_bytes = context->budget_decoded_bytes;
    context->budget_output_bytes = context->budget_decoded_bytes;
    context->budget_cache_bytes = 0u;
    context->budget_live_jobs = 0u;
    context->budget_total_bytes = (uint64_t)QWI_BROWSE_DEFAULT_TOTAL_BYTES;
    /* M7: codec scratch is conservatively "unknown" until a decode reports an
     * exact working set; an unobservable full-frame fallback keeps it unknown
     * permanently for this session. */
    context->scratch_unknown = 1u;
    context->shutdown = 0u;
    context->handles = NULL;
    if (qwi__sync_init(context) != 0) {
        free(context);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory initialising the context lock");
    }
    *out_context = context;
    return QWI_OK;
}

/* M7 effective cap for positional (reader-backed) browse sources.  Opening such
 * a source reads only headers, so the default browse cap is 1 TiB regardless
 * of the default editing max_encoded_bytes.  An explicitly supplied
 * QwiContextOptions.max_encoded_bytes (old consumer tightening) or an explicit
 * QwiBudget.max_source_bytes still applies, whichever is smaller. */
uint64_t qwi__browse_source_cap(const QwiContext *context)
{
    uint64_t cap = (uint64_t)QWI_BROWSE_DEFAULT_MAX_SOURCE_BYTES;

    if (context == NULL) {
        return cap;
    }
    if (context->max_encoded_explicit != 0u &&
        context->max_encoded_bytes < cap) {
        cap = context->max_encoded_bytes;
    }
    if (context->budget_source_explicit != 0u &&
        context->budget_source_bytes < cap) {
        cap = context->budget_source_bytes;
    }
    return cap;
}

void qwi_context_release(QwiContext *context)
{
    QwiHandle *handle;

    if (context == NULL) {
        return;
    }
    qwi__error_reset("qwi_context_release");
    qwi__context_shutdown_sync(context);
    qwi__cache_drain_deferred(context);
    context->releasing = 1u;
    /* Pass 1: release payloads.  Handle records stay alive until every
     * payload is gone because a view releasing its SDK-internal cache needs to
     * see the (already released) cache handle as a valid tombstone.  Freeing
     * handles first would make that a use-after-free. */
    handle = context->handles;
    while (handle != NULL) {
        QwiHandle *next = handle->next;
        if (handle->released == 0u && handle->payload != NULL) {
            switch (handle->kind) {
            case (uint32_t)QWI_HANDLE_PREVIEW:
                qwi__preview_payload_free(handle->payload);
                break;
            case (uint32_t)QWI_HANDLE_SOURCE:
                qwi__source_payload_free(handle->payload);
                break;
            case (uint32_t)QWI_HANDLE_PROJECT:
                qwi__project_payload_free((QwiProjectObj *)handle->payload);
                break;
            case (uint32_t)QWI_HANDLE_SNAPSHOT:
                qwi__snapshot_payload_free((QwiSnapshotObj *)handle->payload);
                break;
            case (uint32_t)QWI_HANDLE_BUFFER:
                qwi__buffer_payload_free((QwiBufferObj *)handle->payload);
                break;
            case (uint32_t)QWI_HANDLE_VIEW:
                qwi__view_payload_free(handle->payload);
                break;
            case (uint32_t)QWI_HANDLE_EXECUTOR:
                qwi__executor_payload_free(handle->payload);
                break;
            case (uint32_t)QWI_HANDLE_JOB:
                qwi__job_payload_free(handle->payload);
                break;
            case (uint32_t)QWI_HANDLE_CACHE:
                qwi__cache_payload_free(handle->payload);
                break;
            case (uint32_t)QWI_HANDLE_TIMELINE:
                qwi__timeline_payload_free(handle->payload);
                break;
            default:
                break;
            }
            handle->payload = NULL;
        }
        handle = next;
    }
    /* Pass 2: free the handle records. */
    handle = context->handles;
    while (handle != NULL) {
        QwiHandle *next = handle->next;
        free(handle);
        handle = next;
    }
    context->handles = NULL;
    qwi__sync_free(context);
    context->magic = 0u;
    free(context);
}

/* ------------------------------------------------------------------------- */
/* Handles                                                                   */
/* ------------------------------------------------------------------------- */

QwiHandle *qwi__handle_new(QwiContext *context, QwiHandleKind kind, void *payload)
{
    QwiHandle *handle = (QwiHandle *)malloc(sizeof(*handle));

    if (handle == NULL) {
        (void)qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                        "out of memory allocating a %s handle",
                        kind == QWI_HANDLE_PREVIEW
                            ? "preview"
                            : (kind == QWI_HANDLE_SOURCE
                                   ? "source"
                                   : (kind == QWI_HANDLE_PROJECT
                                          ? "project"
                                          : (kind == QWI_HANDLE_SNAPSHOT ? "snapshot"
                                                                         : "buffer"))));
        return NULL;
    }
    handle->next = context->handles;
    handle->context = context;
    handle->kind = (uint32_t)kind;
    handle->released = 0u;
    handle->payload = payload;
    context->handles = handle;
    return handle;
}

void *qwi__resolve_handle(const void *handle, QwiHandleKind kind)
{
    QwiHandle *resolved;

    if (handle == NULL) {
        (void)qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                        "a NULL handle was passed where a live handle is required");
        return NULL;
    }
    resolved = (QwiHandle *)(uintptr_t)handle;
    if (resolved->released != 0u || resolved->payload == NULL) {
        (void)qwi__fail(QWI_E_CLOSED, QWI_ERROR_CLOSED, "closed.handle",
                        "handle has already been released; no operation was performed");
        return NULL;
    }
    if (resolved->kind != (uint32_t)kind) {
        (void)qwi__fail(QWI_E_CLOSED, QWI_ERROR_CLOSED, "closed.handle",
                        "handle kind does not match this operation (wrong handle type or "
                        "already released)");
        return NULL;
    }
    return resolved->payload;
}

void qwi__release_handle(void *handle, QwiHandleKind kind)
{
    QwiHandle *resolved;
    void *payload;

    if (handle == NULL) {
        return;
    }
    resolved = (QwiHandle *)(uintptr_t)handle;
    if (resolved->released != 0u || resolved->payload == NULL) {
        return; /* already released: tolerated no-op */
    }
    if (resolved->kind != (uint32_t)kind) {
        return; /* wrong release function: do not free a handle of another kind */
    }
    resolved->released = 1u;
    payload = resolved->payload;
    resolved->payload = NULL;
    switch (kind) {
    case QWI_HANDLE_PREVIEW:
        qwi__preview_payload_free(payload);
        break;
    case QWI_HANDLE_SOURCE:
        qwi__source_payload_free(payload);
        break;
    case QWI_HANDLE_PROJECT:
        qwi__project_payload_free((QwiProjectObj *)payload);
        break;
    case QWI_HANDLE_SNAPSHOT:
        qwi__snapshot_payload_free((QwiSnapshotObj *)payload);
        break;
    case QWI_HANDLE_BUFFER:
        qwi__buffer_payload_free((QwiBufferObj *)payload);
        break;
    case QWI_HANDLE_VIEW:
        qwi__view_payload_free(payload);
        break;
    case QWI_HANDLE_EXECUTOR:
        qwi__executor_payload_free(payload);
        break;
    case QWI_HANDLE_JOB:
        qwi__job_payload_free(payload);
        break;
    case QWI_HANDLE_CACHE:
        qwi__cache_payload_free(payload);
        break;
    case QWI_HANDLE_TIMELINE:
        qwi__timeline_payload_free(payload);
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* Resources                                                                 */
/* ------------------------------------------------------------------------- */

QwiResource *qwi__resource_new(const char *id, uint32_t width, uint32_t height,
                               uint8_t *rgba_taken)
{
    QwiResource *resource = (QwiResource *)malloc(sizeof(*resource));

    if (resource == NULL) {
        return NULL;
    }
    resource->refcount = 1u;
    qwi__copy_cstr(resource->id, sizeof(resource->id), id);
    resource->width = width;
    resource->height = height;
    resource->size = (size_t)width * (size_t)height * 4u;
    resource->rgba = rgba_taken;
    return resource;
}

void qwi__resource_ref(QwiResource *resource)
{
    if (resource != NULL) {
        resource->refcount++;
    }
}

void qwi__resource_unref(QwiResource *resource)
{
    if (resource == NULL) {
        return;
    }
    if (resource->refcount > 1u) {
        resource->refcount--;
        return;
    }
    free(resource->rgba);
    resource->rgba = NULL;
    free(resource);
}

/* ------------------------------------------------------------------------- */
/* States                                                                    */
/* ------------------------------------------------------------------------- */

QwiState *qwi__state_new(const char *canvas_id, uint32_t width, uint32_t height)
{
    QwiState *state = (QwiState *)calloc(1, sizeof(*state));

    if (state == NULL) {
        return NULL;
    }
    state->refcount = 1u;
    qwi__copy_cstr(state->canvas_id, sizeof(state->canvas_id), canvas_id);
    state->width = width;
    state->height = height;
    state->placement_count = 0u;
    state->placements = NULL;
    state->source.format = (uint32_t)QWI_SOURCE_RGBA8;
    state->source.exif_orientation = 0u;
    state->source.metadata_discarded = 0u;
    return state;
}

void qwi__state_set_source(QwiState *state, uint32_t format, uint32_t exif_orientation,
                           uint32_t metadata_discarded)
{
    if (state == NULL) {
        return;
    }
    state->source.format = format;
    state->source.exif_orientation = exif_orientation;
    state->source.metadata_discarded = metadata_discarded;
}

void qwi__state_ref(QwiState *state)
{
    if (state != NULL) {
        state->refcount++;
    }
}

void qwi__state_unref(QwiState *state)
{
    uint32_t index;

    if (state == NULL) {
        return;
    }
    if (state->refcount > 1u) {
        state->refcount--;
        return;
    }
    for (index = 0u; index < state->placement_count; index++) {
        qwi__resource_unref(state->placements[index].resource);
        state->placements[index].resource = NULL;
    }
    free(state->placements);
    state->placements = NULL;
    state->placement_count = 0u;
    free(state);
}

QwiState *qwi__state_clone(const QwiState *source)
{
    QwiState *copy;
    uint32_t index;

    copy = qwi__state_new(source->canvas_id, source->width, source->height);
    if (copy == NULL) {
        return NULL;
    }
    copy->source = source->source;
    if (source->placement_count == 0u) {
        return copy;
    }
    copy->placements =
        (QwiPlacement *)calloc((size_t)source->placement_count, sizeof(QwiPlacement));
    if (copy->placements == NULL) {
        qwi__state_unref(copy);
        return NULL;
    }
    copy->placement_count = source->placement_count;
    for (index = 0u; index < source->placement_count; index++) {
        copy->placements[index] = source->placements[index];
        qwi__resource_ref(copy->placements[index].resource);
    }
    return copy;
}

int qwi__state_id_used(const QwiState *state, const char *candidate)
{
    uint32_t index;

    if (state == NULL || candidate == NULL) {
        return 0;
    }
    if (strcmp(state->canvas_id, candidate) == 0) {
        return 1;
    }
    for (index = 0u; index < state->placement_count; index++) {
        if (state->placements[index].id[0] != '\0' &&
            strcmp(state->placements[index].id, candidate) == 0) {
            return 1;
        }
        if (state->placements[index].resource != NULL &&
            state->placements[index].resource->id[0] != '\0' &&
            strcmp(state->placements[index].resource->id, candidate) == 0) {
            return 1;
        }
    }
    return 0;
}

void qwi__state_unique_id(const QwiState *state, const char *base, char *out)
{
    char candidate[QWI_ID_MAX];
    size_t base_length;
    unsigned int suffix = 2u;

    if (out == NULL) {
        return;
    }
    qwi__copy_cstr(candidate, sizeof(candidate), base != NULL ? base : "id");
    if (candidate[0] == '\0') {
        qwi__copy_cstr(candidate, sizeof(candidate), "id");
    }
    if (!qwi__state_id_used(state, candidate)) {
        qwi__copy_cstr(out, QWI_ID_MAX, candidate);
        return;
    }
    base_length = strlen(candidate);
    for (;;) {
        char suffix_text[24];
        int suffix_length;
        size_t keep;
        char numbered[QWI_ID_MAX];

        (void)snprintf(suffix_text, sizeof(suffix_text), "-%u", suffix);
        suffix_length = (int)strlen(suffix_text);
        keep = base_length;
        if (keep + (size_t)suffix_length > (size_t)(QWI_ID_MAX - 1)) {
            keep = (size_t)(QWI_ID_MAX - 1) - (size_t)suffix_length;
        }
        memcpy(numbered, candidate, keep);
        memcpy(numbered + keep, suffix_text, (size_t)suffix_length + 1u);
        if (!qwi__state_id_used(state, numbered)) {
            qwi__copy_cstr(out, QWI_ID_MAX, numbered);
            return;
        }
        suffix++;
        if (suffix == 0u) {
            break; /* unreachable: bounded by the number of live ids */
        }
    }
    /* Extremely defensive fallback: a numeric-only id. */
    for (suffix = 1u;; suffix++) {
        (void)snprintf(candidate, sizeof(candidate), "id-%u", suffix);
        if (!qwi__state_id_used(state, candidate)) {
            qwi__copy_cstr(out, QWI_ID_MAX, candidate);
            return;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Buffers                                                                   */
/* ------------------------------------------------------------------------- */

static QwiBuffer *qwi_buffer_new_impl(QwiContext *context, uint8_t *data, size_t size,
                                      uint32_t format, uint32_t width, uint32_t height,
                                      void (*release_fn)(void *), void *release_arg,
                                      int reserved)
{
    QwiBufferObj *buffer;
    QwiHandle *handle;

    /* Output bytes are admitted before the buffer record is allocated.  When
     * the caller already holds a reservation (cache hit / view output) the
     * existing reservation is committed instead of admitting twice. */
    if (reserved == 0 && qwi__memory_admit_total(context, (uint64_t)size, 1) != QWI_OK) {
        if (release_fn != NULL) {
            release_fn(release_arg);
        }
        return NULL;
    }
    buffer = (QwiBufferObj *)malloc(sizeof(*buffer));
    if (buffer == NULL) {
        (void)qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                        "out of memory allocating a buffer record");
        qwi__memory_unreserve(context, (uint64_t)size);
        if (release_fn != NULL) {
            release_fn(release_arg);
        }
        return NULL;
    }
    buffer->context = context;
    buffer->data = data;
    buffer->size = size;
    buffer->format = format;
    buffer->width = width;
    buffer->height = height;
    buffer->release_fn = release_fn;
    buffer->release_arg = release_arg;
    handle = qwi__handle_new(context, QWI_HANDLE_BUFFER, buffer);
    if (handle == NULL) {
        free(buffer);
        qwi__memory_unreserve(context, (uint64_t)size);
        if (release_fn != NULL) {
            release_fn(release_arg);
        }
        return NULL;
    }
    qwi__memory_commit(context, QWI_ACCT_OUTPUT, (uint64_t)size);
    return (QwiBuffer *)handle;
}

QwiBuffer *qwi__buffer_new(QwiContext *context, uint8_t *data, size_t size, uint32_t format,
                           uint32_t width, uint32_t height, void (*release_fn)(void *),
                           void *release_arg)
{
    return qwi_buffer_new_impl(context, data, size, format, width, height, release_fn,
                               release_arg, 0);
}

QwiBuffer *qwi__buffer_new_reserved(QwiContext *context, uint8_t *data, size_t size,
                                    uint32_t format, uint32_t width, uint32_t height,
                                    void (*release_fn)(void *), void *release_arg)
{
    return qwi_buffer_new_impl(context, data, size, format, width, height, release_fn,
                               release_arg, 1);
}

void qwi__buffer_payload_free(QwiBufferObj *buffer)
{
    if (buffer == NULL) {
        return;
    }
    if (buffer->context != NULL && buffer->context->magic == QWI_CONTEXT_MAGIC) {
        qwi__memory_free(buffer->context, QWI_ACCT_OUTPUT, (uint64_t)buffer->size);
    }
    if (buffer->release_fn != NULL) {
        buffer->release_fn(buffer->release_arg);
    }
    buffer->data = NULL;
    buffer->size = 0u;
    free(buffer);
}
