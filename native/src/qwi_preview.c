/* Read-only indexed previews. Cache entries own the codec's original pixels.
 * No process-global keys or raw pointers into a released input are retained. */
#include "qwi_internal.h"
#include "quirewise/image/pixels.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define CACHE_SLOTS 16u

typedef struct Encoded {
    atomic_size_t refs;
    uint8_t bytes[];
} Encoded;

typedef struct Frame {
    atomic_size_t refs;
    QwImagePixels image;
} Frame;

typedef struct PreviewEntry {
    size_t index;
    Frame *frame;
} PreviewEntry;

typedef struct Preview {
    QwiContext *context;
    Encoded *source;
    size_t size, count;
    uint32_t width, height;
    QwiReadAt read_at;
    void *user;
    atomic_bool cancelled;
    uint64_t budget;
    QwiPreviewStats stats;
    PreviewEntry cache[CACHE_SLOTS]; /* most recently used first */
} Preview;

static QwiStatus invalid(void)
{
    return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                     "preview.argument", "missing or invalid preview argument");
}

static QwiStatus range_error(void)
{
    return qwi__fail(QWI_E_OUT_OF_RANGE, QWI_ERROR_OUT_OF_RANGE, "preview.range",
                     "index or region outside the selected image");
}

static QwiStatus decode_error(QwStatus status)
{
    switch (status) {
    case QW_STATUS_ERR_RESOURCE_LIMIT:
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "preview.limit",
                         "preview exceeds the input or decode limit");
    case QW_STATUS_ERR_OUT_OF_MEMORY:
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "could not allocate preview storage");
    case QW_STATUS_ERR_UNSUPPORTED:
    case QW_STATUS_ERR_EXTERNAL_DECODER_REQUIRED:
        return qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "preview.unsupported",
                         "unsupported image or timing information");
    case QW_STATUS_ERR_CANCELLED:
        return qwi__fail(QWI_E_CANCELLED, QWI_ERROR_CANCELLED, "preview.cancelled",
                         "preview cancelled");
    default:
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "preview.decode",
                         "cannot decode preview (Image status %d)", (int)status);
    }
}

static void evict(Preview *p)
{
    PreviewEntry *entry = &p->cache[--p->stats.entries];
    Frame *frame = entry->frame;
    p->stats.cache_bytes -= frame->image.size;
    if (atomic_fetch_sub_explicit(&frame->refs, 1, memory_order_acq_rel) == 1) {
        qwimage_pixels_release(&frame->image);
        free(frame);
    }
    entry->frame = NULL;
    ++p->stats.evictions;
}

void qwi__preview_payload_free(void *payload)
{
    Preview *p = payload;
    while (p->stats.entries) evict(p);
    if (p->source &&
        atomic_fetch_sub_explicit(&p->source->refs, 1, memory_order_acq_rel) == 1)
        free(p->source);
    free(p);
}

static QwiStatus publish(QwiContext *context, Preview *p, QwiPreview **out)
{
    p->context = context;
    atomic_init(&p->cancelled, false);
    *out = (QwiPreview *)qwi__handle_new(context, QWI_HANDLE_PREVIEW, p);
    if (!*out) {
        qwi__preview_payload_free(p);
        return qwi__last_status();
    }
    return QWI_OK;
}

QwiStatus qwi_preview_open(QwiContext *context, const uint8_t *bytes, size_t size,
                           uint64_t budget, QwiPreview **out, size_t *count)
{
    size_t n = 0;
    qwi__error_reset("qwi_preview_open");
    if (out) *out = NULL;
    if (count) *count = 0;
    if (!context || !bytes || !size || !out || !count) return invalid();
    if (size > context->max_encoded_bytes) return decode_error(QW_STATUS_ERR_RESOURCE_LIMIT);
    if (!qwimage_pixels_probe(bytes, size)) return decode_error(QW_STATUS_ERR_UNSUPPORTED);
    QwStatus status = qwimage_pixels_frame_count(bytes, size, &n);
    if (status != QW_STATUS_OK || !n) return decode_error(status);
    Preview *p = calloc(1, sizeof(*p));
    if (!p) return decode_error(QW_STATUS_ERR_OUT_OF_MEMORY);
    p->source = malloc(sizeof(*p->source) + size);
    if (!p->source) {
        free(p);
        return decode_error(QW_STATUS_ERR_OUT_OF_MEMORY);
    }
    atomic_init(&p->source->refs, 1);
    memcpy(p->source->bytes, bytes, size);
    p->size = size;
    p->count = n;
    p->stats.source_bytes = p->stats.read_bytes = size;
    p->budget = budget;
    QwiStatus result = publish(context, p, out);
    if (result == QWI_OK) *count = n;
    return result;
}

QwiStatus qwi_preview_share(const QwiPreview *preview, QwiContext *target,
                            QwiPreview **out)
{
    qwi__error_reset("qwi_preview_share");
    if (out) *out = NULL;
    if (!target || !out) return invalid();
    const Preview *src = qwi__resolve_handle(preview, QWI_HANDLE_PREVIEW);
    if (!src) return qwi__last_status();
    if (!src->source) return decode_error(QW_STATUS_ERR_UNSUPPORTED);
    if (src->size > target->max_encoded_bytes)
        return decode_error(QW_STATUS_ERR_RESOURCE_LIMIT);
    Preview *p = calloc(1, sizeof(*p));
    if (!p) return decode_error(QW_STATUS_ERR_OUT_OF_MEMORY);
    p->source = src->source;
    atomic_fetch_add_explicit(&p->source->refs, 1, memory_order_relaxed);
    p->size = src->size;
    p->count = src->count;
    p->budget = src->budget;
    p->stats.source_bytes = src->size;
    for (size_t i = 0; i < src->stats.entries; ++i) {
        const PreviewEntry *entry = &src->cache[i];
        const QwImagePixels *image = &entry->frame->image;
        /* Never let a prewarmed frame bypass the receiving context's limits. */
        if (image->width > target->max_dimension || image->height > target->max_dimension ||
            (uint64_t)image->width * image->height > target->max_pixels) continue;
        atomic_fetch_add_explicit(&entry->frame->refs, 1, memory_order_relaxed);
        p->cache[p->stats.entries++] = *entry;
        p->stats.cache_bytes += image->size;
    }
    p->stats.peak_cache_bytes = p->stats.cache_bytes;
    return publish(target, p, out);
}

QwiStatus qwi_preview_open_rows(QwiContext *context, uint32_t width, uint32_t height,
                                QwiReadAt read_at, void *user, QwiPreview **out)
{
    qwi__error_reset("qwi_preview_open_rows");
    if (out) *out = NULL;
    if (!context || !read_at || !out) return invalid();
    QwiStatus status = qwi__check_geometry(context, width, height);
    if (status != QWI_OK) return status;
    Preview *p = calloc(1, sizeof(*p));
    if (!p) return decode_error(QW_STATUS_ERR_OUT_OF_MEMORY);
    p->width = width;
    p->height = height;
    p->read_at = read_at;
    p->user = user;
    p->count = 1;
    p->stats.source_bytes = (uint64_t)width * height * 4;
    return publish(context, p, out);
}

QwiStatus qwi_preview_timing(const QwiPreview *preview, size_t index, uint32_t *delay,
                             uint32_t *loops, int *has_loop)
{
    qwi__error_reset("qwi_preview_timing");
    if (delay) *delay = 0;
    if (loops) *loops = 0;
    if (has_loop) *has_loop = 0;
    if (!delay || !loops || !has_loop) return invalid();
    const Preview *p = qwi__resolve_handle(preview, QWI_HANDLE_PREVIEW);
    if (!p) return qwi__last_status();
    if (index >= p->count) return range_error();
    if (p->read_at) return decode_error(QW_STATUS_ERR_UNSUPPORTED);
    QwStatus status = qwimage_pixels_animation_timing(p->source->bytes, p->size, index,
                                                       delay, loops, has_loop);
    return status == QW_STATUS_OK ? QWI_OK : decode_error(status);
}

static int cancelled(void *user)
{
    return atomic_load_explicit(&((Preview *)user)->cancelled, memory_order_relaxed);
}

static void set_cancelled(QwiPreview *preview, bool value)
{
    /* Do not mutate the calling thread's error record from a read callback. */
    QwiHandle *h = (QwiHandle *)preview;
    if (h && h->kind == QWI_HANDLE_PREVIEW && !h->released) {
        Preview *p = h->payload;
        atomic_store_explicit(&p->cancelled, value, memory_order_relaxed);
    }
}

void qwi_preview_cancel(QwiPreview *preview) { set_cancelled(preview, true); }
void qwi_preview_reset_cancel(QwiPreview *preview) { set_cancelled(preview, false); }

void qwi_preview_release(QwiPreview *preview)
{
    qwi__error_reset("qwi_preview_release");
    qwi__release_handle(preview, QWI_HANDLE_PREVIEW);
}

QwiStatus qwi_preview_stats(const QwiPreview *preview, QwiPreviewStats *stats, size_t size)
{
    qwi__error_reset("qwi_preview_stats");
    if (!stats) return invalid();
    if (size != sizeof(*stats))
        return qwi__fail(QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                         "preview.stats_size", "incorrect preview stats size");
    memset(stats, 0, sizeof(*stats));
    const Preview *p = qwi__resolve_handle(preview, QWI_HANDLE_PREVIEW);
    if (!p) return qwi__last_status();
    *stats = p->stats;
    return QWI_OK;
}

QwiStatus qwi_preview_set_budget(QwiPreview *preview, uint64_t budget)
{
    qwi__error_reset("qwi_preview_set_budget");
    Preview *p = qwi__resolve_handle(preview, QWI_HANDLE_PREVIEW);
    if (!p) return qwi__last_status();
    p->budget = budget;
    while (p->stats.cache_bytes > budget) evict(p);
    return QWI_OK;
}

/* Commit recency and ownership only after a complete output is available. */
static void commit(Preview *p, size_t slot, size_t index, QwImagePixels *fresh)
{
    PreviewEntry entry;
    if (slot < p->stats.entries) {
        entry = p->cache[slot];
        ++p->stats.hits;
    } else {
        if (fresh->size > p->budget) return;
        entry.frame = malloc(sizeof(*entry.frame));
        if (!entry.frame) return; /* caching is optional */
        atomic_init(&entry.frame->refs, 1);
        while (p->stats.entries >= CACHE_SLOTS ||
               p->stats.cache_bytes > p->budget - fresh->size) evict(p);
        slot = (size_t)p->stats.entries++;
        p->stats.cache_bytes += fresh->size;
        if (p->stats.cache_bytes > p->stats.peak_cache_bytes)
            p->stats.peak_cache_bytes = p->stats.cache_bytes;
        entry.index = index;
        entry.frame->image = *fresh;
        memset(fresh, 0, sizeof(*fresh));
    }
    memmove(p->cache + 1, p->cache, slot * sizeof(entry));
    p->cache[0] = entry;
}

static void expand(uint8_t *dst, const QwImagePixels *image, uint32_t x, uint32_t y,
                   uint32_t width)
{
    const uint8_t *row = image->pixels + (size_t)y * image->stride;
    if (image->format == QWIMAGE_PIXEL_RGBA32) {
        memcpy(dst, row + x * 4u, width * 4u);
        return;
    }
    for (uint32_t i = x; i < x + width; ++i, dst += 4) {
        if (image->format == QWIMAGE_PIXEL_GRAY8)
            dst[0] = dst[1] = dst[2] = row[i];
        else
            memcpy(dst, row + i * 3u, 3);
        dst[3] = 255;
    }
}

QwiStatus qwi_preview_read(QwiPreview *preview, size_t index, uint32_t x, uint32_t y,
                           uint32_t width, uint32_t height, QwiBuffer **out)
{
    QwImagePixels fresh = {0};
    const QwImagePixels *image = NULL;
    QwiStatus result = QWI_OK;
    uint8_t *rgba = NULL;
    size_t slot = 0;
    qwi__error_reset("qwi_preview_read");
    if (!out) return invalid();
    *out = NULL;
    Preview *p = qwi__resolve_handle(preview, QWI_HANDLE_PREVIEW);
    if (!p) return qwi__last_status();
    if (index >= p->count) return range_error();
    if (cancelled(p)) return decode_error(QW_STATUS_ERR_CANCELLED);
    uint32_t w = p->width, h = p->height;
    if (!p->read_at) {
        while (slot < p->stats.entries && p->cache[slot].index != index) ++slot;
        if (slot < p->stats.entries) {
            image = &p->cache[slot].frame->image;
        } else {
            QwImagePixelsDecodeOptions options = {0};
            options.max_width = options.max_height = p->context->max_dimension;
            options.max_pixels = (size_t)p->context->max_pixels;
            options.cancel = cancelled;
            options.cancel_context = p;
            QwStatus status = qwimage_pixels_decode_frame_ex(p->source->bytes, p->size, index,
                                                             &fresh, &options);
            if (status != QW_STATUS_OK) return decode_error(status);
            ++p->stats.decodes;
            p->stats.decoded_bytes += fresh.size;
            image = &fresh;
        }
        w = image->width;
        h = image->height;
    }
    if (!(x | y | width | height)) {
        width = w;
        height = h;
    }
    if (!width || !height || width > w || height > h || x > w - width || y > h - height) {
        result = range_error();
        goto done;
    }
    size_t stride = (size_t)width * 4u;
    rgba = malloc(stride * height);
    if (!rgba) {
        result = decode_error(QW_STATUS_ERR_OUT_OF_MEMORY);
        goto done;
    }
    for (uint32_t row = 0; row < height; ++row) {
        uint8_t *dst = rgba + row * stride;
        if (cancelled(p)) goto cancel;
        if (p->read_at) {
            uint64_t offset = ((uint64_t)(y + row) * w + x) * 4u;
            size_t got = p->read_at(p->user, offset, dst, stride);
            if (got <= stride) p->stats.read_bytes += got;
            if (cancelled(p)) goto cancel;
            if (got != stride) {
                result = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_IO, "preview.short_read",
                                   "source did not supply the requested RGBA span");
                goto done;
            }
        } else {
            expand(dst, image, x, y + row, width);
        }
    }
    if (cancelled(p)) goto cancel;
    *out = qwi__buffer_new(p->context, rgba, stride * height, QWI_BUFFER_RGBA8,
                            width, height, free, rgba);
    rgba = NULL; /* buffer constructor consumes the allocation on every path */
    if (!*out) {
        result = qwi__last_status();
        goto done;
    }
    if (!p->read_at) commit(p, slot, index, &fresh);
    p->stats.copied_bytes += stride * height;
    goto done;
cancel:
    result = decode_error(QW_STATUS_ERR_CANCELLED);
done:
    free(rgba);
    qwimage_pixels_release(&fresh);
    return result;
}
