/* M6-2 native tests (budget half): context budget validation, refusal
 * pre-flight, per-frame budget and context limits.  Split out of
 * qwi_view_test.c for the P01 source-size limit (M6-5); behavior unchanged. */
#include "qwi_view_test_support.h"

static void test_budget_validation(void)
{
    QwiContext *context = new_context();
    QwiBudget budget;
    const uint64_t mem_ceiling = UINT64_C(16777216) * 4u;
    const uint64_t source_ceiling = UINT64_C(134217728);

    budget = budget_init();
    CHECK_OK(qwi_context_set_budget(context, &budget)); /* all zero = defaults */
    CHECK_ERROR(qwi_context_set_budget(NULL, &budget), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK_ERROR(qwi_context_set_budget(context, NULL), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    budget = budget_init();
    budget.struct_size -= 4u;
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.struct_size");
    budget = budget_init();
    budget.version = 2u;
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_ABI,
                QWI_ERROR_INCOMPATIBLE_LIBRARY, "browse.version");
    budget = budget_init();
    budget.reserved[0] = 1u;
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_INVALID_ARGUMENT,
                QWI_ERROR_INVALID_ARGUMENT, "browse.reserved");

    budget = budget_init();
    budget.max_source_bytes = source_ceiling + 1u;
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "budget.source");
    budget = budget_init();
    budget.max_decoded_bytes = mem_ceiling + 1u;
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "budget.decoded");
    budget = budget_init();
    budget.max_working_bytes = mem_ceiling + 1u;
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "budget.working");
    budget = budget_init();
    budget.max_output_bytes = mem_ceiling + 1u;
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "budget.output");
    budget = budget_init();
    budget.max_cache_bytes = mem_ceiling + 1u;
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "budget.cache");
    budget = budget_init();
    budget.max_live_jobs = 4097u;
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "budget.live_jobs");

    /* ceilings themselves are accepted */
    budget = budget_init();
    budget.max_source_bytes = source_ceiling;
    budget.max_decoded_bytes = mem_ceiling;
    budget.max_working_bytes = mem_ceiling;
    budget.max_output_bytes = mem_ceiling;
    budget.max_cache_bytes = mem_ceiling;
    budget.max_live_jobs = 4096u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    budget = budget_init();
    CHECK_OK(qwi_context_set_budget(context, &budget)); /* restore defaults with zeros */
    qwi_context_release(context);
}

static void test_budget_refusals(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("jpg/photo-513x257-q90-420.jpg", &size);
    QwiSource *source = NULL;
    QwiSourceInfo si;
    QwiView *view = NULL;
    QwiViewRequest req = base_request(64u, 64u);
    QwiViewCost cost = view_cost_init();
    QwiBudget budget;
    QwiBuffer *buffer = NULL;
    QwiViewResult result = view_result_init();
    uint64_t source_size;

    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    memset(&si, 0, sizeof(si));
    si.struct_size = (uint32_t)sizeof(si);
    si.version = (uint32_t)QWI_BROWSE_API_VERSION;
    CHECK_OK(qwi_source_info(source, &si));
    source_size = si.total_bytes;
    CHECK(source_size == (uint64_t)size);
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    CHECK_OK(qwi_view_estimate(view, &req, &cost));
    CHECK(cost.decoded_bytes == 395523u && cost.working_bytes == 527364u &&
          cost.output_bytes == 16384u);

    /* decoded: one byte below the requirement refuses; exactly the requirement passes */
    budget = budget_init();
    budget.max_decoded_bytes = 395522u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &req, &cost), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "budget.decoded");
    CHECK(cost.struct_size == 0u && cost.decoded_bytes == 0u);
    buffer = (QwiBuffer *)(uintptr_t)1u;
    result = view_result_init();
    CHECK_ERROR(qwi_view_render(view, &req, &buffer, &result), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "budget.decoded");
    CHECK(buffer == NULL);
    CHECK(result.struct_size == 0u && result.decoded_bytes == 0u);
    budget = budget_init();
    budget.max_decoded_bytes = 395523u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &req, &cost));
    buffer = NULL;
    result = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &result));
    CHECK(buffer != NULL);
    if (buffer != NULL) {
        qwi_buffer_release(buffer);
        buffer = NULL;
    }

    /* working */
    budget = budget_init();
    budget.max_working_bytes = 527363u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &req, &cost), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "budget.working");
    budget = budget_init();
    budget.max_working_bytes = 527364u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &req, &cost));

    /* output (whole 64x64 request) */
    budget = budget_init();
    budget.max_output_bytes = 16383u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &req, &cost), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "budget.output");
    buffer = (QwiBuffer *)(uintptr_t)1u;
    CHECK_ERROR(qwi_view_render(view, &req, &buffer, NULL), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "budget.output");
    CHECK(buffer == NULL);

    /* same handle succeeds after a smaller request (15x15 = 900 output bytes) */
    {
        QwiViewRequest small = base_request(15u, 15u);
        QwiViewCost small_cost = view_cost_init();
        QwiViewResult small_result = view_result_init();
        QwiBuffer *small_buffer = NULL;
        CHECK_OK(qwi_view_estimate(view, &small, &small_cost));
        CHECK(small_cost.output_bytes == 900u);
        CHECK_OK(qwi_view_render(view, &small, &small_buffer, &small_result));
        CHECK(small_buffer != NULL);
        CHECK(small_result.width == 15u && small_result.height == 15u);
        if (small_buffer != NULL) {
            qwi_buffer_release(small_buffer);
        }
    }
    /* tighter still: 16x16 = 1024 also refuses */
    budget = budget_init();
    budget.max_output_bytes = 1000u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &req, &cost), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "budget.output");
    {
        QwiViewRequest small = base_request(15u, 15u);
        cost = view_cost_init();
        CHECK_OK(qwi_view_estimate(view, &small, &cost));
    }
    /* restore defaults with zeros: the bigger request works again */
    budget = budget_init();
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &req, &cost));

    /* source budget: one byte below the source size refuses */
    budget = budget_init();
    budget.max_source_bytes = source_size - 1u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &req, &cost), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "budget.source");
    budget = budget_init();
    budget.max_source_bytes = source_size;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &req, &cost));

    /* all-or-nothing: a later invalid field refuses the whole call; an earlier
     * valid field must not have been applied. */
    budget = budget_init();
    CHECK_OK(qwi_context_set_budget(context, &budget));
    budget = budget_init();
    budget.max_decoded_bytes = 100u;
    budget.max_live_jobs = 5000u; /* above ceiling -> rejected */
    CHECK_ERROR(qwi_context_set_budget(context, &budget), QWI_E_OUT_OF_RANGE,
                QWI_ERROR_OUT_OF_RANGE, "budget.live_jobs");
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &req, &cost)); /* decoded budget is still the default */
    CHECK(cost.decoded_bytes == 395523u);
    /* budget.cache and budget.live_jobs are accepted within the ceiling */
    budget = budget_init();
    budget.max_cache_bytes = 1024u;
    budget.max_live_jobs = 2u;
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &req, &cost));
    budget = budget_init();
    CHECK_OK(qwi_context_set_budget(context, &budget));

    /* generation: every render call bumps by 1, including refused ones and
     * requests that fail validation; estimate does not bump. */
    {
        QwiViewResult r = view_result_init();
        QwiBuffer *b = NULL;
        uint64_t before;
        CHECK_OK(qwi_view_render(view, &req, &b, &r));
        CHECK(b != NULL);
        before = r.generation;
        if (b != NULL) {
            qwi_buffer_release(b);
            b = NULL;
        }
        cost = view_cost_init();
        CHECK_OK(qwi_view_estimate(view, &req, &cost));
        r = view_result_init();
        CHECK_OK(qwi_view_render(view, &req, &b, &r));
        CHECK(r.generation == before + 1u);
        if (b != NULL) {
            qwi_buffer_release(b);
            b = NULL;
        }
        budget = budget_init();
        budget.max_output_bytes = 8u;
        CHECK_OK(qwi_context_set_budget(context, &budget));
        r = view_result_init();
        CHECK_ERROR(qwi_view_render(view, &req, &b, &r), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                    "budget.output");
        budget = budget_init();
        CHECK_OK(qwi_context_set_budget(context, &budget));
        r = view_result_init();
        CHECK_OK(qwi_view_render(view, &req, &b, &r));
        CHECK(r.generation == before + 3u);
        if (b != NULL) {
            qwi_buffer_release(b);
        }
    }

    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* TIFF page-specific budget: a smaller frame succeeds while a bigger one is
 * refused on the same view handle. */
static void test_budget_per_frame(void)
{
    QwiContext *context = new_context();
    size_t size = 0u;
    uint8_t *bytes = load_corpus("tiff/pages-3.tif", &size);
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiBudget budget;
    QwiViewRequest req = base_request(6u, 4u);
    QwiViewRequest page1 = base_request(3u, 5u);
    QwiViewCost cost = view_cost_init();
    QwiBuffer *buffer = NULL;
    QwiViewResult result = view_result_init();

    page1.frame = 1u;
    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    budget = budget_init();
    budget.max_decoded_bytes = 60u; /* m63: page0 needs 96, page1 needs 60 */
    CHECK_OK(qwi_context_set_budget(context, &budget));
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &req, &cost), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "budget.decoded");
    CHECK_ERROR(qwi_view_render(view, &req, &buffer, &result), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "budget.decoded");
    CHECK(buffer == NULL);
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &page1, &cost));
    CHECK(cost.decoded_bytes == 60u);
    result = view_result_init();
    CHECK_OK(qwi_view_render(view, &page1, &buffer, &result));
    CHECK(buffer != NULL && result.width == 3u && result.height == 5u);
    if (buffer != NULL) {
        qwi_buffer_release(buffer);
        buffer = NULL;
    }
    /* restore defaults; the bigger page works again */
    budget = budget_init();
    CHECK_OK(qwi_context_set_budget(context, &budget));
    result = view_result_init();
    CHECK_OK(qwi_view_render(view, &req, &buffer, &result));
    CHECK(buffer != NULL && result.width == 6u && result.height == 4u);
    if (buffer != NULL) {
        qwi_buffer_release(buffer);
    }
    qwi_view_release(view);
    qwi_source_release(source);
    free(bytes);
    qwi_context_release(context);
}

/* Context limits for the output tile (limit.dimension / limit.pixels). */
static void test_context_limits(void)
{
    QwiContextOptions options = QWI_CONTEXT_OPTIONS_INIT;
    QwiContext *context = NULL;
    size_t size = 0u;
    uint8_t *bytes = load_corpus("png/rgba-pattern-9x7.png", &size);
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiViewRequest req = base_request(20u, 10u);
    QwiViewCost cost = view_cost_init();

    options.max_dimension = 16u; /* source 9x7 opens; tile 20 wide does not */
    CHECK_OK(qwi_context_create(&options, &context));
    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    CHECK_ERROR(qwi_view_estimate(view, &req, &cost), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "limit.dimension");
    qwi_view_release(view);
    view = NULL;
    qwi_source_release(source);
    source = NULL;
    qwi_context_release(context);

    options = (QwiContextOptions)QWI_CONTEXT_OPTIONS_INIT;
    options.max_pixels = 63u; /* source is 9*7=63 pixels */
    CHECK_OK(qwi_context_create(&options, &context));
    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    req = base_request(8u, 8u); /* 64 pixels: one above max_pixels 63 */
    cost = view_cost_init();
    CHECK_ERROR(qwi_view_estimate(view, &req, &cost), QWI_E_LIMIT, QWI_ERROR_TOO_LARGE,
                "limit.pixels");
    req = base_request(7u, 9u); /* 63 pixels: at the limit */
    cost = view_cost_init();
    CHECK_OK(qwi_view_estimate(view, &req, &cost));
    qwi_view_release(view);
    qwi_source_release(source);
    qwi_context_release(context);
    free(bytes);
}

int main(void)
{
    test_budget_validation();
    test_budget_refusals();
    test_budget_per_frame();
    test_context_limits();
    TEST_MAIN_REPORT("qwi_view_budget_test");
}
