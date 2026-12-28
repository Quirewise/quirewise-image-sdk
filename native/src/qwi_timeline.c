/* M6-4: animation timeline (host-owned clock).
 *
 * A timeline is a read-only timing plan over an animated source.  The timing
 * facts come from the engine's parsed animation metadata (QwiFrameInfo
 * delay_ms / loops / has_loop); no pixels are decoded and no timer or thread
 * is created.  Frame indexes here are animation-frame indexes (0..n-1, a
 * separate cover is excluded); view_indices[i] is the addressable source /
 * view frame index for that animation frame. */
#include "qwi_internal.h"

#include <stdlib.h>
#include <string.h>

typedef struct QwiTimelineObj {
    QwiContext *context;
    QwiSource *source;
    uint32_t frame_count;
    uint32_t has_cover;
    uint32_t has_loop;
    uint32_t loops;
    uint64_t total_duration_ms;
    uint32_t *delays;       /* [frame_count] */
    uint64_t *starts;       /* [frame_count]: start offset within one iteration */
    uint32_t *view_indices; /* [frame_count]: QwiViewRequest.frame / frame_info index */
} QwiTimelineObj;

void qwi__timeline_payload_free(void *payload)
{
    QwiTimelineObj *timeline = (QwiTimelineObj *)payload;

    if (timeline == NULL) {
        return;
    }
    if (timeline->source != NULL) {
        qwi__source_unref(timeline->source);
        timeline->source = NULL;
    }
    free(timeline->delays);
    free(timeline->starts);
    free(timeline->view_indices);
    free(timeline);
}

/* Validate the caller-filled header of an output structure: on failure the
 * whole structure is zeroed (outputs are cleared on failure). */
static QwiStatus qwi_timeline_check_out(void *out, size_t size)
{
    uint32_t *fields = (uint32_t *)out;

    if (fields[0] != (uint32_t)size) {
        memset(out, 0, size);
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size",
                         "structure struct_size is %u, library expects %u", (unsigned)fields[0],
                         (unsigned)size);
    }
    if (fields[1] != (uint32_t)QWI_BROWSE_API_VERSION) {
        uint32_t got_version = fields[1];
        memset(out, 0, size);
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version",
                         "structure version is %u, library expects %u", (unsigned)got_version,
                         (unsigned)QWI_BROWSE_API_VERSION);
    }
    return QWI_OK;
}

static int qwi_timeline_words_zero(const uint32_t *words, size_t first_word, size_t count)
{
    size_t index;

    for (index = first_word; index < first_word + count; ++index) {
        if (words[index] != 0u) {
            return 0;
        }
    }
    return 1;
}

static QwiStatus qwi_timeline_reserved_fail(void *out, size_t size)
{
    memset(out, 0, size);
    return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "browse.reserved",
                     "QwiTimeline reserved fields must be 0");
}

QwiStatus qwi_timeline_create(QwiSource *source, QwiTimeline **out_timeline)
{
    QwiSource *resolved;
    QwiTimelineObj *timeline;
    QwiHandle *handle;
    QwiStatus status;
    uint32_t i;
    uint32_t count;
    uint64_t running = 0u;

    qwi__error_reset("qwi_timeline_create");
    if (out_timeline != NULL) {
        *out_timeline = NULL;
    }
    if (out_timeline == NULL || source == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_timeline_create requires a source and an out_timeline");
    }
    resolved = (QwiSource *)qwi__resolve_handle(source, QWI_HANDLE_SOURCE);
    if (resolved == NULL) {
        return qwi__last_status();
    }
    if (qwi__context_is_shutdown(resolved->context)) {
        return qwi__fail_context_closed();
    }
    count = resolved->info.animation_frame_count;
    if (resolved->info.sequence_kind != (uint32_t)QWI_SEQUENCE_ANIMATION || count == 0u) {
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "timeline.not_animated",
                         "the source is not an animation (sequence_kind=%u, animation frames=%u)",
                         (unsigned)resolved->info.sequence_kind, (unsigned)count);
    }

    timeline = (QwiTimelineObj *)calloc(1u, sizeof(*timeline));
    if (timeline == NULL) {
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating a timeline");
    }
    timeline->delays = (uint32_t *)calloc((size_t)count, sizeof(uint32_t));
    timeline->starts = (uint64_t *)calloc((size_t)count, sizeof(uint64_t));
    timeline->view_indices = (uint32_t *)calloc((size_t)count, sizeof(uint32_t));
    if (timeline->delays == NULL || timeline->starts == NULL || timeline->view_indices == NULL) {
        free(timeline->delays);
        free(timeline->starts);
        free(timeline->view_indices);
        free(timeline);
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "out of memory allocating the timeline frames");
    }

    for (i = 0u; i < count; ++i) {
        QwiFrameInfo frame;
        uint32_t source_index = resolved->info.has_cover != 0u ? i + 1u : i;

        memset(&frame, 0, sizeof(frame));
        frame.struct_size = (uint32_t)sizeof(frame);
        frame.version = (uint32_t)QWI_BROWSE_API_VERSION;
        status = qwi__source_frame_info_payload(resolved, source_index, &frame);
        if (status != QWI_OK) {
            free(timeline->delays);
            free(timeline->starts);
            free(timeline->view_indices);
            free(timeline);
            return status;
        }
        if (frame.kind != (uint32_t)QWI_FRAME_ANIMATION) {
            free(timeline->delays);
            free(timeline->starts);
            free(timeline->view_indices);
            free(timeline);
            return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                             "animation frame %u did not report kind ANIMATION (kind=%u)",
                             (unsigned)i, (unsigned)frame.kind);
        }
        if (i == 0u) {
            timeline->has_loop = frame.has_loop != 0u ? 1u : 0u;
            timeline->loops = frame.loops;
        }
        timeline->delays[i] = frame.delay_ms;
        timeline->starts[i] = running;
        timeline->view_indices[i] = source_index;
        if (running > UINT64_MAX - (uint64_t)frame.delay_ms) {
            free(timeline->delays);
            free(timeline->starts);
            free(timeline->view_indices);
            free(timeline);
            return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "timeline.duration",
                             "the animation duration overflows a 64-bit millisecond count");
        }
        running += (uint64_t)frame.delay_ms;
    }

    timeline->context = resolved->context;
    timeline->frame_count = count;
    timeline->has_cover = resolved->info.has_cover != 0u ? 1u : 0u;
    timeline->total_duration_ms = running;
    timeline->source = resolved;
    resolved->refs++; /* the timeline keeps the immutable source content alive */
    handle = qwi__handle_new(resolved->context, QWI_HANDLE_TIMELINE, timeline);
    if (handle == NULL) {
        status = qwi__last_status();
        qwi__source_unref(resolved);
        free(timeline->delays);
        free(timeline->starts);
        free(timeline->view_indices);
        free(timeline);
        return status;
    }
    *out_timeline = (QwiTimeline *)handle;
    return QWI_OK;
}

void qwi_timeline_release(QwiTimeline *timeline)
{
    qwi__error_reset("qwi_timeline_release");
    qwi__release_handle(timeline, QWI_HANDLE_TIMELINE);
}

QwiStatus qwi_timeline_info(const QwiTimeline *timeline, QwiTimelineInfo *out_info)
{
    QwiTimelineObj *resolved;
    QwiStatus status;

    qwi__error_reset("qwi_timeline_info");
    if (out_info == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_timeline_info requires a non-NULL QwiTimelineInfo");
    }
    status = qwi_timeline_check_out(out_info, sizeof(*out_info));
    if (status != QWI_OK) {
        return status;
    }
    if (!qwi_timeline_words_zero((const uint32_t *)out_info, 5u, 1u) ||
        !qwi_timeline_words_zero((const uint32_t *)out_info, 8u, 4u)) {
        return qwi_timeline_reserved_fail(out_info, sizeof(*out_info));
    }
    resolved = (QwiTimelineObj *)qwi__resolve_handle(timeline, QWI_HANDLE_TIMELINE);
    if (resolved == NULL) {
        memset(out_info, 0, sizeof(*out_info));
        return qwi__last_status();
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->struct_size = (uint32_t)sizeof(*out_info);
    out_info->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out_info->frame_count = resolved->frame_count;
    out_info->has_loop = resolved->has_loop;
    out_info->loops = resolved->loops;
    out_info->total_duration_ms = resolved->total_duration_ms;
    return QWI_OK;
}

QwiStatus qwi_timeline_frame(const QwiTimeline *timeline, uint32_t frame_index,
                             QwiTimelineFrame *out_frame)
{
    QwiTimelineObj *resolved;
    QwiStatus status;

    qwi__error_reset("qwi_timeline_frame");
    if (out_frame == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_timeline_frame requires a non-NULL QwiTimelineFrame");
    }
    status = qwi_timeline_check_out(out_frame, sizeof(*out_frame));
    if (status != QWI_OK) {
        return status;
    }
    if (!qwi_timeline_words_zero((const uint32_t *)out_frame, 5u, 1u) ||
        !qwi_timeline_words_zero((const uint32_t *)out_frame, 8u, 4u)) {
        return qwi_timeline_reserved_fail(out_frame, sizeof(*out_frame));
    }
    resolved = (QwiTimelineObj *)qwi__resolve_handle(timeline, QWI_HANDLE_TIMELINE);
    if (resolved == NULL) {
        memset(out_frame, 0, sizeof(*out_frame));
        return qwi__last_status();
    }
    if (frame_index >= resolved->frame_count) {
        memset(out_frame, 0, sizeof(*out_frame));
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "frame.index",
                         "animation frame index %u is outside 0..%u", (unsigned)frame_index,
                         (unsigned)(resolved->frame_count - 1u));
    }
    memset(out_frame, 0, sizeof(*out_frame));
    out_frame->struct_size = (uint32_t)sizeof(*out_frame);
    out_frame->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out_frame->frame_index = frame_index;
    out_frame->delay_ms = resolved->delays[frame_index];
    out_frame->view_frame_index = resolved->view_indices[frame_index];
    out_frame->start_ms = resolved->starts[frame_index];
    return QWI_OK;
}

static void qwi_timeline_fill_position(QwiTimelinePosition *out, const QwiTimelineObj *timeline,
                                       uint32_t frame_index, uint64_t iteration,
                                       uint64_t absolute_ms, uint64_t iteration_start_ms)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->version = (uint32_t)QWI_BROWSE_API_VERSION;
    out->frame_index = frame_index;
    out->frame_delay_ms = timeline->delays[frame_index];
    out->iteration = iteration;
    out->local_ms = absolute_ms - iteration_start_ms; /* iteration-local */
    out->frame_start_ms = timeline->starts[frame_index];
    out->iteration_start_ms = iteration_start_ms;
    out->frame_local_ms = out->local_ms - timeline->starts[frame_index];
}

QwiStatus qwi_timeline_at(const QwiTimeline *timeline, uint64_t time_ms,
                          QwiTimelinePosition *out_position)
{
    QwiTimelineObj *resolved;
    QwiStatus status;
    uint64_t total;
    uint64_t iteration_start;
    uint64_t remainder;
    uint64_t iteration;
    uint32_t i;

    qwi__error_reset("qwi_timeline_at");
    if (out_position == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_timeline_at requires a non-NULL QwiTimelinePosition");
    }
    status = qwi_timeline_check_out(out_position, sizeof(*out_position));
    if (status != QWI_OK) {
        return status;
    }
    if (!qwi_timeline_words_zero((const uint32_t *)out_position, 14u, 2u)) {
        return qwi_timeline_reserved_fail(out_position, sizeof(*out_position));
    }
    resolved = (QwiTimelineObj *)qwi__resolve_handle(timeline, QWI_HANDLE_TIMELINE);
    if (resolved == NULL) {
        memset(out_position, 0, sizeof(*out_position));
        return qwi__last_status();
    }
    total = resolved->total_duration_ms;
    if (total == 0u) {
        /* all delays are zero: only time 0 is a valid position */
        if (time_ms != 0u) {
            memset(out_position, 0, sizeof(*out_position));
            return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "timeline.time",
                             "time %llu is outside a zero-duration timeline",
                             (unsigned long long)time_ms);
        }
        qwi_timeline_fill_position(out_position, resolved, 0u, 0u, 0u, 0u);
        return QWI_OK;
    }
    if (!(resolved->has_loop == 1u && resolved->loops == 0u)) {
        /* finite: has_loop=0 -> one play; has_loop=1 -> loops plays (loops>=1) */
        uint64_t plays = resolved->has_loop != 0u ? (uint64_t)resolved->loops : 1u;
        uint64_t limit;
        if (plays == 0u) {
            plays = 1u; /* defensive: a zero play count is treated as one play */
        }
        if (plays <= UINT64_MAX / total) {
            limit = plays * total;
            if (time_ms >= limit) {
                memset(out_position, 0, sizeof(*out_position));
                return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "timeline.time",
                                 "time %llu is at or past the end of the timeline (%llu ms)",
                                 (unsigned long long)time_ms, (unsigned long long)limit);
            }
        }
        /* else: limit > UINT64_MAX, effectively unbounded for uint64 time */
    }
    iteration = time_ms / total;
    iteration_start = iteration * total;
    remainder = time_ms - iteration_start;
    for (i = 0u; i + 1u < resolved->frame_count; ++i) {
        uint64_t next_start = resolved->starts[i + 1u];
        if (remainder < next_start) {
            break;
        }
    }
    /* The loop leaves i at the last frame whose start is <= remainder (frames
     * with delay 0 have next_start == starts[i] and are skipped). */
    qwi_timeline_fill_position(out_position, resolved, i, iteration, time_ms, iteration_start);
    return QWI_OK;
}

QwiStatus qwi_timeline_seek_index(const QwiTimeline *timeline, uint32_t frame_index,
                                  QwiTimelinePosition *out_position)
{
    QwiTimelineObj *resolved;
    QwiStatus status;

    qwi__error_reset("qwi_timeline_seek_index");
    if (out_position == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_timeline_seek_index requires a non-NULL QwiTimelinePosition");
    }
    status = qwi_timeline_check_out(out_position, sizeof(*out_position));
    if (status != QWI_OK) {
        return status;
    }
    if (!qwi_timeline_words_zero((const uint32_t *)out_position, 14u, 2u)) {
        return qwi_timeline_reserved_fail(out_position, sizeof(*out_position));
    }
    resolved = (QwiTimelineObj *)qwi__resolve_handle(timeline, QWI_HANDLE_TIMELINE);
    if (resolved == NULL) {
        memset(out_position, 0, sizeof(*out_position));
        return qwi__last_status();
    }
    if (frame_index >= resolved->frame_count) {
        memset(out_position, 0, sizeof(*out_position));
        return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "frame.index",
                         "animation frame index %u is outside 0..%u", (unsigned)frame_index,
                         (unsigned)(resolved->frame_count - 1u));
    }
    qwi_timeline_fill_position(out_position, resolved, frame_index, 0u, resolved->starts[frame_index],
                               0u);
    return QWI_OK;
}
