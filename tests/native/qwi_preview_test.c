/* Exercise preview ownership, timing, recency, cancellation and bounded reads
 * using only the installed C interface. */
#include "test_util.h"

static const uint8_t animation[] = {
    'G','I','F','8','9','a',1,0,1,0,0x80,0,0, 255,0,0, 0,255,0,
    0x21,0xf9,4,0,5,0,0,0, 0x2c,0,0,0,0,1,0,1,0,0,2,2,0x44,1,0,
    0x21,0xf9,4,0,7,0,0,0, 0x2c,0,0,0,0,1,0,1,0,0,2,2,0x4c,1,0,
    0x21,0xf9,4,0,9,0,0,0, 0x2c,0,0,0,0,1,0,1,0,0,2,2,0x44,1,0,0x3b
};

static void check_pixel(QwiPreview *p, size_t index, uint8_t red)
{
    QwiBuffer *b = NULL;
    size_t n = 0;
    CHECK_OK(qwi_preview_read(p, index, 0, 0, 0, 0, &b));
    const uint8_t *data = qwi_buffer_data(b, &n);
    CHECK(data && n == 4 && data[0] == red && data[1] == 255 - red &&
          data[2] == 0 && data[3] == 255);
    qwi_buffer_release(b);
}

static void indexed(QwiContext *c)
{
    QwiPreview *p = NULL, *other = NULL;
    QwiPreviewStats stats = {0};
    QwiBuffer *b = NULL;
    size_t count = 0;
    uint8_t copy[sizeof(animation)];
    memcpy(copy, animation, sizeof(copy));
    CHECK_OK(qwi_preview_open(c, copy, sizeof(copy), 64, &p, &count));
    CHECK(count == 3);
    memset(copy, 0, sizeof(copy));
    uint32_t delay = 0, loops = 0;
    int has_loop = 0;
    CHECK_OK(qwi_preview_timing(p, 1, &delay, &loops, &has_loop));
    CHECK(delay == 70 && !has_loop);
    CHECK_OK(qwi_preview_stats(p, &stats, sizeof(stats)));
    CHECK(!stats.decodes && !stats.entries && stats.read_bytes == sizeof(copy));
    CHECK_STATUS(qwi_preview_stats(p, &stats, sizeof(stats) - 1), QWI_E_ABI);
    CHECK_STATUS(qwi_preview_read(p, count, 0, 0, 0, 0, &b), QWI_E_OUT_OF_RANGE);
    CHECK(!b);
    check_pixel(p, 0, 255);
    CHECK_OK(qwi_preview_stats(p, &stats, sizeof(stats)));
    CHECK(stats.decodes == 1 && stats.entries == 1 && stats.cache_bytes > 0);
    uint64_t one = stats.cache_bytes;
    CHECK_OK(qwi_preview_set_budget(p, one * 2));
    check_pixel(p, 1, 0);
    check_pixel(p, 0, 255);
    check_pixel(p, 2, 255);
    check_pixel(p, 0, 255);
    CHECK_OK(qwi_preview_stats(p, &stats, sizeof(stats)));
    CHECK(stats.hits == 2 && stats.decodes == 3 && stats.evictions == 1 &&
          stats.peak_cache_bytes == 2 * one && stats.copied_bytes == 20);
    check_pixel(p, 1, 0);
    CHECK_OK(qwi_preview_stats(p, &stats, sizeof(stats)));
    CHECK(stats.decodes == 4 && stats.evictions == 2);
    CHECK_OK(qwi_preview_set_budget(p, one - 1));
    check_pixel(p, 1, 0);
    CHECK_OK(qwi_preview_stats(p, &stats, sizeof(stats)));
    CHECK(!stats.entries && !stats.cache_bytes && stats.decodes == 5 && stats.evictions == 4);
    CHECK_OK(qwi_preview_open(c, animation, sizeof(animation), 32, &other, &count));
    check_pixel(other, 1, 0);
    qwi_preview_cancel(other);
    CHECK_STATUS(qwi_preview_read(other, 1, 0, 0, 0, 0, &b), QWI_E_CANCELLED);
    CHECK(!b);
    CHECK_STATUS(qwi_preview_read(other, 2, 0, 0, 0, 0, &b), QWI_E_CANCELLED);
    CHECK(!b);
    qwi_preview_reset_cancel(other);
    check_pixel(other, 1, 0);
    CHECK_OK(qwi_preview_stats(other, &stats, sizeof(stats)));
    CHECK(stats.decodes == 1 && stats.hits == 1 && stats.entries == 1);
    CHECK_OK(qwi_preview_read(other, 1, 0, 0, 0, 0, &b));
    QwiContext *worker = NULL;
    QwiPreview *shared = NULL;
    CHECK_OK(qwi_context_create(NULL, &worker));
    CHECK_OK(qwi_preview_share(other, worker, &shared));
    CHECK_OK(qwi_preview_set_budget(other, 0));
    qwi_preview_cancel(other);
    qwi_preview_release(other);
    qwi_preview_release(other);
    check_pixel(shared, 1, 0);
    CHECK_OK(qwi_preview_stats(shared, &stats, sizeof(stats)));
    CHECK(stats.hits == 1 && !stats.decodes && !stats.read_bytes && stats.entries == 1);
    check_pixel(shared, 0, 255);
    qwi_context_release(worker);
    CHECK_STATUS(qwi_preview_stats(other, &stats, sizeof(stats)), QWI_E_CLOSED);
    CHECK(!stats.entries && !stats.cache_bytes);
    size_t n = 0;
    const uint8_t *data = qwi_buffer_data(b, &n);
    CHECK(n == 4 && data && data[1] == 255);
    qwi_buffer_release(b);
    CHECK_OK(qwi_preview_set_budget(p, 64));
    check_pixel(p, 0, 255); /* context teardown owns the remaining live cache */
}

typedef struct Source {
    QwiPreview *preview;
    int calls, mode;
    uint8_t bytes[80];
} Source;

static size_t read_span(void *user, uint64_t offset, uint8_t *dst, size_t n)
{
    Source *s = user;
    CHECK(offset == 28u + 20u * s->calls && n == 8);
    ++s->calls;
    if (s->mode == 1) qwi_preview_cancel(s->preview);
    if (s->mode == 2 || n != 8 || offset > 72) return 0;
    memcpy(dst, s->bytes + offset, n);
    return n;
}

static void regions(QwiContext *c)
{
    Source s = {0};
    QwiBuffer *b = NULL, *full = NULL;
    QwiPreviewStats stats;
    QwiProject *project = NULL;
    QwiSnapshot *snapshot = NULL;
    size_t n = 0, total = 0;
    uint64_t copied = 0;
    for (size_t i = 0; i < sizeof(s.bytes); ++i) s.bytes[i] = (uint8_t)i;
    CHECK_OK(qwi_preview_open_rows(c, 5, 4, read_span, &s, &s.preview));
    CHECK_STATUS(qwi_preview_read(s.preview, 0, UINT32_MAX, 0, 1, 1, &b), QWI_E_OUT_OF_RANGE);
    CHECK(!s.calls && !b);
    QwiPreview *shared = NULL;
    CHECK_STATUS(qwi_preview_share(s.preview, c, &shared), QWI_E_UNSUPPORTED);
    CHECK(!shared);
    s.mode = 1;
    CHECK_STATUS(qwi_preview_read(s.preview, 0, 2, 1, 2, 2, &b), QWI_E_CANCELLED);
    CHECK(!b && s.calls == 1);
    qwi_preview_reset_cancel(s.preview);
    s.mode = 2;
    s.calls = 0;
    CHECK_STATUS(qwi_preview_read(s.preview, 0, 2, 1, 2, 2, &b), QWI_E_CORRUPT);
    CHECK(!b && s.calls == 1);
    s.mode = s.calls = 0;
    CHECK_OK(qwi_preview_read(s.preview, 0, 2, 1, 2, 2, &b));
    const uint8_t *data = qwi_buffer_data(b, &n);
    CHECK(s.calls == 2 && data && n == 16 && !memcmp(data, s.bytes + 28, 8) &&
          !memcmp(data + 8, s.bytes + 48, 8));
    CHECK_OK(qwi_preview_stats(s.preview, &stats, sizeof(stats)));
    CHECK(stats.read_bytes == 24 && stats.source_bytes == 80 && !stats.decodes &&
          stats.copied_bytes == 16);
    qwi_buffer_release(b);
    qwi_preview_release(s.preview);
    CHECK_OK(qwi_from_rgba(c, 5, 4, s.bytes, sizeof(s.bytes), &project));
    CHECK_OK(qwi_duplicate(project, "first", 3, 2, NULL));
    CHECK_OK(qwi_snapshot(project, &snapshot));
    qwi_project_release(project);
    CHECK_OK(qwi_render(snapshot, &full));
    QwiBuffer *png = NULL;
    size_t count = 0, encoded_size = 0;
    CHECK_OK(qwi_encode(snapshot, QWI_OUTPUT_PNG, &png));
    const uint8_t *encoded = qwi_buffer_data(png, &encoded_size);
    QwiPreview *source = NULL;
    CHECK_OK(qwi_preview_open(c, encoded, encoded_size, 256, &source, &count));
    CHECK_OK(qwi_preview_read(source, 0, 0, 0, 0, 0, &b));
    qwi_buffer_release(b);
    QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
    options.max_pixels = 8;
    QwiContext *small = NULL;
    CHECK_OK(qwi_context_create(&options, &small));
    CHECK_OK(qwi_preview_share(source, small, &shared));
    CHECK_OK(qwi_preview_stats(shared, &stats, sizeof(stats)));
    CHECK(!stats.entries && !stats.cache_bytes);
    CHECK_STATUS(qwi_preview_read(shared, 0, 0, 0, 1, 1, &b), QWI_E_LIMIT);
    CHECK(!b);
    qwi_context_release(small);
    qwi_preview_release(source);
    qwi_buffer_release(png);
    const uint8_t *canvas = qwi_buffer_data(full, &total);
    CHECK_OK(qwi_render_region(snapshot, 2, 1, 5, 4, &copied, &b));
    data = qwi_buffer_data(b, &n);
    CHECK(copied == (3 * 3 + 4 * 3) * 4 && n == 80 && total == 192);
    for (size_t y = 0; y < 4; ++y)
        CHECK(data && canvas && !memcmp(data + y * 20, canvas + (y + 1) * 32 + 8, 20));
    qwi_buffer_release(b);
    CHECK_STATUS(qwi_render_region(snapshot, 2, UINT32_MAX, 5, 4, &copied, &b),
                 QWI_E_OUT_OF_RANGE);
    CHECK(!b && !copied);
    qwi_buffer_release(full);
    qwi_snapshot_release(snapshot);
}

int main(void)
{
    QwiContext *context = NULL;
    CHECK_OK(qwi_context_create(NULL, &context));
    indexed(context);
    regions(context);
    qwi_context_release(context);
    TEST_MAIN_REPORT("qwi_preview_test");
}
