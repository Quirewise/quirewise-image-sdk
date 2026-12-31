/* Additive owned-raster delivery (ABI 1): qwi_job_result_owned /
 * qwi_raster_data / qwi_raster_release.  Pixels match the legacy copy path
 * byte for byte; taking the owned raster makes the legacy result STATE
 * "job.result_taken"; the raster outlives the context; taking it moves the
 * pixels out of the session output accounting; a job discarded without
 * taking its result releases its buffer on qwi_job_release. */
#include "test_util.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OWNED_RESULT_INIT(r)                                                  \
    do {                                                                      \
        memset(&(r), 0, sizeof(r));                                           \
        (r).struct_size = (uint32_t)sizeof(r);                                \
        (r).version = (uint32_t)QWI_BROWSE_API_VERSION;                       \
    } while (0)

int main(void)
{
    QwiContext *context = NULL;
    QwiSource *source = NULL;
    QwiView *view = NULL;
    QwiExecutor *executor = NULL;
    QwiViewRequest req;
    QwiJobState state = (QwiJobState)99;
    QwiJob *legacy_job = NULL;
    QwiJob *legacy_first_job = NULL;
    QwiJob *stale_job = NULL;
    QwiJob *owned_job = NULL;
    QwiJob *discard_job = NULL;
    QwiBuffer *legacy_buffer = NULL;
    QwiBuffer *first_copy = NULL;
    QwiBuffer *second_copy = NULL;
    QwiViewResult legacy_result;
    QwiViewResult repeated_result;
    QwiViewResult owned_result;
    QwiViewResult stale_result;
    QwiOwnedRaster *raster = NULL;
    QwiOwnedRaster *owned_after_legacy = NULL;
    QwiOwnedRaster *again = NULL;
    QwiBuffer *after = NULL;
    QwiAccounting acct_before = QWI_ACCOUNTING_INIT;
    QwiAccounting acct_after = QWI_ACCOUNTING_INIT;
    QwiAccounting acct_discard = QWI_ACCOUNTING_INIT;
    uint8_t *bytes = NULL;
    uint8_t *expected = NULL;
    size_t size = 0u;
    size_t legacy_size = 0u;
    size_t owned_size = 0u;
    const uint8_t *legacy_data;
    const uint8_t *owned_data;
    uint64_t output_bytes;

    CHECK_OK(qwi_context_create(NULL, &context));
    bytes = qwi_test_read_fixture("m61/png/rgba-pattern-9x7.png", &size);
    CHECK(bytes != NULL);
    if (bytes == NULL) {
        qwi_context_release(context);
        TEST_MAIN_REPORT("qwi_owned_test");
    }
    CHECK_OK(qwi_source_open_bytes(context, bytes, size, NULL, &source));
    CHECK_OK(qwi_view_create(context, source, NULL, &view));
    CHECK_OK(qwi_executor_create(context, NULL, &executor));

    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.version = (uint32_t)QWI_BROWSE_API_VERSION;
    req.viewport_width = 9u;
    req.viewport_height = 7u;
    req.scale_num = 1u;
    req.scale_den = 1u;

    /* ---- legacy copy path: expected pixels and metadata ------------------ */
    OWNED_RESULT_INIT(legacy_result);
    CHECK_OK(qwi_executor_submit(executor, view, &req, &legacy_job));
    CHECK_OK(qwi_job_wait(legacy_job, 10000u, &state));
    CHECK(state == QWI_JOB_SUCCEEDED);
    CHECK_OK(qwi_job_result(legacy_job, &legacy_buffer, &legacy_result));
    legacy_data = qwi_buffer_data(legacy_buffer, &legacy_size);
    CHECK(legacy_data != NULL && legacy_size == 9u * 7u * 4u);
    output_bytes = (uint64_t)legacy_result.output_bytes;
    CHECK(output_bytes == (uint64_t)legacy_size);
    expected = (uint8_t *)malloc(legacy_size);
    CHECK(expected != NULL);
    if (expected != NULL && legacy_data != NULL) {
        memcpy(expected, legacy_data, legacy_size);
    }
    qwi_job_release(legacy_job);
    qwi_buffer_release(legacy_buffer);

    /* ---- legacy first: repeatable, but it closes the owned path ---------- */
    CHECK_OK(qwi_executor_submit(executor, view, &req, &legacy_first_job));
    CHECK_OK(qwi_job_wait(legacy_first_job, 10000u, &state));
    CHECK(state == QWI_JOB_SUCCEEDED);
    OWNED_RESULT_INIT(legacy_result);
    CHECK_OK(qwi_job_result(legacy_first_job, &first_copy, &legacy_result));
    CHECK(first_copy != NULL);
    OWNED_RESULT_INIT(repeated_result);
    CHECK_OK(qwi_job_result(legacy_first_job, &second_copy, &repeated_result));
    CHECK(second_copy != NULL);
    CHECK(repeated_result.output_bytes == legacy_result.output_bytes);
    OWNED_RESULT_INIT(owned_result);
    CHECK_ERROR(qwi_job_result_owned(legacy_first_job, &owned_after_legacy, &owned_result),
                QWI_E_STATE, QWI_ERROR_STATE, "job.result_taken");
    CHECK(owned_after_legacy == NULL);
    qwi_buffer_release(first_copy);
    qwi_buffer_release(second_copy);
    qwi_job_release(legacy_first_job);

    /* ---- stale owned job: rejected, result not consumed ------------------ */
    CHECK_OK(qwi_executor_submit(executor, view, &req, &stale_job));
    CHECK_OK(qwi_executor_submit(executor, view, &req, &owned_job));
    CHECK_OK(qwi_job_wait(stale_job, 10000u, &state));
    CHECK(state == QWI_JOB_SUCCEEDED);
    OWNED_RESULT_INIT(stale_result);
    CHECK_ERROR(qwi_job_result_owned(stale_job, &raster, &stale_result), QWI_E_STALE,
                QWI_ERROR_STATE, "job.stale");
    CHECK(raster == NULL);
    CHECK_ERROR(qwi_job_result(stale_job, &after, NULL), QWI_E_STALE, QWI_ERROR_STATE,
                "job.stale");
    CHECK(after == NULL);
    qwi_job_release(stale_job);

    /* ---- owned path on the newest job ------------------------------------ */
    CHECK_OK(qwi_job_wait(owned_job, 10000u, &state));
    CHECK(state == QWI_JOB_SUCCEEDED);
    OWNED_RESULT_INIT(owned_result);
    CHECK_ERROR(qwi_job_result_owned(NULL, &raster, &owned_result),
                QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    CHECK(raster == NULL);
    CHECK_ERROR(qwi_job_result_owned(owned_job, NULL, NULL),
                QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null");
    /* The library clears out_result on failure; re-initialize it. */
    OWNED_RESULT_INIT(owned_result);
    CHECK_OK(qwi_context_accounting(context, &acct_before));
    CHECK(acct_before.output_live >= output_bytes);
    CHECK_OK(qwi_job_result_owned(owned_job, &raster, &owned_result));
    CHECK_OK(qwi_context_accounting(context, &acct_after));
    /* Ownership of the pixels left the session output accounting. */
    CHECK(acct_before.output_live - acct_after.output_live == output_bytes);
    CHECK(acct_after.output_live < acct_before.output_live);
    CHECK(acct_after.output_peak >= acct_before.output_live);
    CHECK(raster != NULL);
    CHECK(owned_result.struct_size == (uint32_t)sizeof(owned_result));
    CHECK(owned_result.version == (uint32_t)QWI_BROWSE_API_VERSION);
    CHECK(owned_result.width == legacy_result.width);
    CHECK(owned_result.height == legacy_result.height);
    CHECK(owned_result.frame == legacy_result.frame);
    CHECK(owned_result.decoded_bytes == legacy_result.decoded_bytes);
    CHECK(owned_result.working_bytes == legacy_result.working_bytes);
    CHECK(owned_result.output_bytes == legacy_result.output_bytes);
    CHECK(owned_result.cache_bytes == legacy_result.cache_bytes);
    owned_data = qwi_raster_data(raster, &owned_size);
    CHECK(owned_data != NULL && owned_size == legacy_size);
    CHECK(expected != NULL && owned_data != NULL &&
          memcmp(owned_data, expected, legacy_size) == 0);
    CHECK(qwi_raster_data(NULL, &owned_size) == NULL);
    CHECK(qwi_raster_data(raster, NULL) == NULL);

    /* Taking the owned raster marks the job result as taken for both APIs. */
    CHECK_ERROR(qwi_job_result(owned_job, &after, NULL), QWI_E_STATE, QWI_ERROR_STATE,
                "job.result_taken");
    CHECK(after == NULL);
    CHECK_ERROR(qwi_job_result_owned(owned_job, &again, NULL), QWI_E_STATE,
                QWI_ERROR_STATE, "job.result_taken");
    CHECK(again == NULL);

    /* ---- discard path: job released without taking its result ------------ */
    CHECK_OK(qwi_executor_submit(executor, view, &req, &discard_job));
    CHECK_OK(qwi_job_wait(discard_job, 10000u, &state));
    CHECK(state == QWI_JOB_SUCCEEDED);
    CHECK_OK(qwi_context_accounting(context, &acct_before));
    CHECK(acct_before.output_live - acct_after.output_live >= output_bytes);
    qwi_job_release(discard_job);
    CHECK_OK(qwi_context_accounting(context, &acct_discard));
    CHECK(acct_discard.output_live <= acct_before.output_live - output_bytes);
    CHECK(acct_discard.output_live == acct_after.output_live);

    /* ---- the raster is independent of the context/session lifetime ------- */
    qwi_job_release(owned_job);
    qwi_context_release(context);
    free(bytes);
    owned_size = 0u;
    owned_data = qwi_raster_data(raster, &owned_size);
    CHECK(owned_data != NULL && owned_size == legacy_size);
    CHECK(owned_data != NULL && expected != NULL &&
          memcmp(owned_data, expected, legacy_size) == 0);
    free(expected);
    qwi_raster_release(raster);
    qwi_raster_release(NULL); /* NULL is a no-op */
    qwi_raster_release(NULL);

    TEST_MAIN_REPORT("qwi_owned_test");
}
