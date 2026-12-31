/*
 * Quirewise Image SDK - ABI identity, layout gate, capability table and
 * stable status/category name tests.
 */
#include "test_util.h"

static void expect_zero_info(const QwiAbiInfo *info)
{
    CHECK(info->struct_size == 0u);
    CHECK(info->abi_version == 0u);
    CHECK(info->version_major == 0u);
    CHECK(info->version_minor == 0u);
    CHECK(info->version_patch == 0u);
    CHECK(info->reserved == 0u);
    CHECK(info->library_id == NULL);
    CHECK(info->version_string == NULL);
}

static void test_version_and_identity(void)
{
    CHECK(qwi_abi_version() == (unsigned int)QWI_ABI_VERSION);
    CHECK(qwi_abi_version() == 1u);
    CHECK(QWI_ABI_VERSION == 1u);
    CHECK(qwi_abi_library_id() != NULL);
    CHECK(strcmp(qwi_abi_library_id(), QWI_LIBRARY_ID) == 0);
    CHECK(strcmp(qwi_abi_library_id(), "quirewise_image_sdk") == 0);
    CHECK(qwi_version_string() != NULL);
    CHECK(strcmp(qwi_version_string(), QWI_VERSION_STRING) == 0);
    CHECK(strcmp(qwi_version_string(), "0.5.0") == 0);
    CHECK(QWI_VERSION_MAJOR == 0 && QWI_VERSION_MINOR == 4 && QWI_VERSION_PATCH == 0);
}

static void test_abi_check_accepts_header_layout(void)
{
    QwiAbiCheck check = QWI_ABI_CHECK_INIT;
    QwiAbiInfo info;
    QwiErrorInfo error;

    memset(&info, 0xAA, sizeof(info));
    CHECK_OK(qwi_abi_check(&check, &info));
    CHECK(info.struct_size == (uint32_t)sizeof(QwiAbiInfo));
    CHECK(info.abi_version == (uint32_t)QWI_ABI_VERSION);
    CHECK(info.version_major == (uint32_t)QWI_VERSION_MAJOR);
    CHECK(info.version_minor == (uint32_t)QWI_VERSION_MINOR);
    CHECK(info.version_patch == (uint32_t)QWI_VERSION_PATCH);
    CHECK(info.reserved == 0u);
    CHECK(info.library_id != NULL && strcmp(info.library_id, QWI_LIBRARY_ID) == 0);
    CHECK(info.version_string != NULL && strcmp(info.version_string, "0.5.0") == 0);

    /* A successful operational call clears the thread-local error record. */
    CHECK(qwi_error_get(&error) == QWI_OK);
    CHECK(error.status == QWI_OK);
    CHECK(error.category == QWI_ERROR_NONE);
    CHECK(error.struct_size == (uint32_t)sizeof(QwiErrorInfo));
    CHECK(error.operation != NULL && error.operation[0] == '\0');
    CHECK(error.message != NULL && error.message[0] == '\0');
    CHECK(error.detail != NULL && error.detail[0] == '\0');
    CHECK(qwi_error_operation() != NULL && qwi_error_operation()[0] == '\0');
    CHECK(qwi_error_message() != NULL && qwi_error_message()[0] == '\0');
    CHECK(qwi_error_category() == QWI_ERROR_NONE);

    /* out_info is optional and version_major 0 means "any release major". */
    check.version_major = 0u;
    CHECK_OK(qwi_abi_check(&check, NULL));
    check.version_major = (uint32_t)QWI_VERSION_MAJOR;
    CHECK_OK(qwi_abi_check(&check, NULL));
}

static void test_abi_check_rejects_wrong_abi(void)
{
    QwiAbiCheck check;
    QwiAbiInfo info;

    memset(&info, 0xAA, sizeof(info));
    CHECK_ERROR(qwi_abi_check(NULL, &info), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "argument.null");
    expect_zero_info(&info);

    /* Wrong ABI major: explicit QWI_E_ABI, no fallback. */
    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.abi_version = 2u;
    memset(&info, 0xAA, sizeof(info));
    CHECK_ERROR(qwi_abi_check(&check, &info), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.version");
    expect_zero_info(&info);

    /* Future caller struct size: refused before any other field is trusted. */
    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.struct_size = (uint32_t)sizeof(QwiAbiCheck) + 8u;
    memset(&info, 0xAA, sizeof(info));
    CHECK_ERROR(qwi_abi_check(&check, &info), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");
    expect_zero_info(&info);

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.struct_size = (uint32_t)sizeof(QwiAbiCheck) - 4u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");

    /* Reserved bits must be zero. */
    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.reserved = 1u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT,
                "abi.reserved");

    /* Wrong release-major generation when one is required. */
    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.version_major = (uint32_t)QWI_VERSION_MAJOR + 1u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.version");
}

static void test_abi_check_rejects_wrong_identity(void)
{
    QwiAbiCheck check;
    QwiAbiInfo info;

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.library_id = NULL;
    memset(&info, 0xAA, sizeof(info));
    CHECK_ERROR(qwi_abi_check(&check, &info), QWI_E_LIBRARY, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.identity");
    expect_zero_info(&info);

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.library_id = "quirewise_pdf_sdk";
    memset(&info, 0xAA, sizeof(info));
    CHECK_ERROR(qwi_abi_check(&check, &info), QWI_E_LIBRARY, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.identity");
    expect_zero_info(&info);

    /* Check message names the wrong and expected identities for diagnostics. */
    {
        QwiErrorInfo error;
        CHECK(qwi_error_get(&error) == QWI_E_LIBRARY);
        CHECK(error.operation != NULL && strcmp(error.operation, "qwi_abi_check") == 0);
        CHECK(error.message != NULL && strstr(error.message, "quirewise_pdf_sdk") != NULL);
        CHECK(error.message != NULL && strstr(error.message, "quirewise_image_sdk") != NULL);
    }
}

static void test_abi_check_rejects_layout_mismatch(void)
{
    QwiAbiCheck check;
    QwiAbiInfo info;

    /* Every public size/alignment pair is part of the gate. */
    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.layout.context_options_size += 1u;
    memset(&info, 0xAA, sizeof(info));
    CHECK_ERROR(qwi_abi_check(&check, &info), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");
    expect_zero_info(&info);

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.layout.context_options_align = 1u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.layout.instance_info_size -= 8u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.layout.instance_info_align = 4u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.layout.error_info_size = 0u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.layout.buffer_info_align = 0u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.layout.capability_size += 4u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");

    check = (QwiAbiCheck)QWI_ABI_CHECK_INIT;
    check.layout.abi_info_align = 4u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.layout");

    /* The mismatch message points at the failing field. */
    {
        QwiErrorInfo error;
        CHECK(qwi_error_get(&error) == QWI_E_ABI);
        CHECK(error.message != NULL && strstr(error.message, "abi_info") != NULL);
    }
}

static void test_capability_table(void)
{
    static const char *const expected_ids[] = {
        "open.rgba8",    "open.png.static8", "open.ir.text",   "open.ir.binary",
        "snapshot.immutable", "edit.duplicate", "edit.grayscale", "edit.undo",
        "render.rgba8",  "encode.png",       "save.ir.text",   "save.ir.binary",
        "open.jpeg",     "encode.jpeg",      "edit.crop",      "edit.rotate",
        "edit.scale",    "diagnostics.source", "diagnostics.encode",
        "render.region", "preview.indexed", "preview.rows",
        "probe.info", "probe.locatable", "probe.locatable.file", "reader.stats",
        "thumbnail", "orientation.apply",
        "format.capabilities",
        "view", "view.path", "view.cache.default", "view.scale", "view.estimate",
        "view.orientation", "budget.set", "memory.budget",
        "executor", "job.cancel", "job.generation", "prefetch", "cache", "accounting",
        "context.shutdown", "timeline",
        "png16.decode", "png16.encode", "png16.edit", "loss.decode_report",
        "metadata.read", "metadata.edit", "apng.write",
    };
    const QwiCapability *capabilities = qwi_capabilities();
    size_t count = 0u;
    size_t index;

    CHECK(capabilities != NULL);
    if (capabilities == NULL) {
        return;
    }
    while (capabilities[count].id != NULL) {
        CHECK(capabilities[count].summary != NULL);
        CHECK(capabilities[count].summary[0] != '\0');
        if (count >= sizeof(expected_ids) / sizeof(expected_ids[0])) {
            fprintf(stderr, "FAIL: capability table has more entries than expected\n");
            qwi_test_failures++;
            break;
        }
        CHECK(strcmp(capabilities[count].id, expected_ids[count]) == 0);
        count++;
    }
    CHECK(count == sizeof(expected_ids) / sizeof(expected_ids[0]));
    /* The table is static: two calls return the same pointer. */
    CHECK(qwi_capabilities() == capabilities);

    /* Features outside ABI 1 are never published as capabilities. */
    for (index = 0u; index < count; index++) {
        CHECK(strstr(capabilities[index].id, "animate") == NULL);
        CHECK(strstr(capabilities[index].id, "resize") == NULL);
        CHECK(strstr(capabilities[index].id, "blend") == NULL);
        CHECK(strstr(capabilities[index].id, "jpeg2000") == NULL);
    }
    /* M3 additions are published under their exact ids. */
    CHECK(strcmp(capabilities[12].id, "open.jpeg") == 0);
    CHECK(strcmp(capabilities[13].id, "encode.jpeg") == 0);
    CHECK(strcmp(capabilities[14].id, "edit.crop") == 0);
    CHECK(strcmp(capabilities[15].id, "edit.rotate") == 0);
    CHECK(strcmp(capabilities[16].id, "edit.scale") == 0);
    CHECK(strcmp(capabilities[17].id, "diagnostics.source") == 0);
    CHECK(strcmp(capabilities[18].id, "diagnostics.encode") == 0);
}

static void test_stable_names(void)
{
    static const struct {
        QwiStatus status;
        const char *name;
    } statuses[] = {
        { QWI_OK, "ok" },
        { QWI_E_INVALID_ARGUMENT, "invalid_argument" },
        { QWI_E_LIBRARY, "library" },
        { QWI_E_ABI, "abi" },
        { QWI_E_CORRUPT, "corrupt" },
        { QWI_E_UNSUPPORTED, "unsupported" },
        { QWI_E_LIMIT, "limit" },
        { QWI_E_NOMEM, "nomem" },
        { QWI_E_CLOSED, "closed" },
        { QWI_E_INTERNAL, "internal" },
        { QWI_E_STATE, "state" },
        { QWI_E_NOT_FOUND, "not_found" },
        { QWI_E_OUT_OF_RANGE, "out_of_range" },
        { QWI_E_FIDELITY, "fidelity" },
        { QWI_E_CANCELLED, "cancelled" },
        { QWI_E_STALE, "stale" },
        { QWI_E_TIMEOUT, "timeout" },
    };
    static const struct {
        QwiErrorCategory category;
        const char *name;
    } categories[] = {
        { QWI_ERROR_NONE, "none" },
        { QWI_ERROR_INCOMPATIBLE_LIBRARY, "incompatible_library" },
        { QWI_ERROR_MALFORMED, "malformed" },
        { QWI_ERROR_UNSUPPORTED, "unsupported" },
        { QWI_ERROR_OUT_OF_RANGE, "out_of_range" },
        { QWI_ERROR_TOO_LARGE, "too_large" },
        { QWI_ERROR_CANCELLED, "cancelled" },
        { QWI_ERROR_CLOSED, "closed" },
        { QWI_ERROR_MISSING_DIALECT, "missing_dialect" },
        { QWI_ERROR_FIDELITY_LOSS, "fidelity_loss" },
        { QWI_ERROR_IO, "io" },
        { QWI_ERROR_INTERNAL, "internal" },
        { QWI_ERROR_INVALID_ARGUMENT, "invalid_argument" },
        { QWI_ERROR_MEMORY, "memory" },
        { QWI_ERROR_STATE, "state" },
        { QWI_ERROR_NOT_FOUND, "not_found" },
    };
    size_t index;

    for (index = 0u; index < sizeof(statuses) / sizeof(statuses[0]); index++) {
        CHECK(strcmp(qwi_status_name(statuses[index].status), statuses[index].name) == 0);
    }
    for (index = 0u; index < sizeof(categories) / sizeof(categories[0]); index++) {
        CHECK(strcmp(qwi_error_category_name(categories[index].category),
                     categories[index].name) == 0);
    }
    CHECK(strcmp(qwi_status_name((QwiStatus)999), "unknown") == 0);
    CHECK(strcmp(qwi_error_category_name((QwiErrorCategory)999), "unknown") == 0);

    /* Numeric values are frozen for ABI 1. */
    CHECK((int)QWI_OK == 0);
    CHECK((int)QWI_E_INVALID_ARGUMENT == 1);
    CHECK((int)QWI_E_LIBRARY == 2);
    CHECK((int)QWI_E_ABI == 3);
    CHECK((int)QWI_E_CORRUPT == 4);
    CHECK((int)QWI_E_UNSUPPORTED == 5);
    CHECK((int)QWI_E_LIMIT == 6);
    CHECK((int)QWI_E_NOMEM == 7);
    CHECK((int)QWI_E_CLOSED == 8);
    CHECK((int)QWI_E_INTERNAL == 9);
    CHECK((int)QWI_E_STATE == 10);
    CHECK((int)QWI_E_NOT_FOUND == 11);
    CHECK((int)QWI_E_OUT_OF_RANGE == 12);
    CHECK((int)QWI_E_FIDELITY == 13);
    CHECK((int)QWI_E_CANCELLED == 14);
    CHECK((int)QWI_E_STALE == 15);
    CHECK((int)QWI_E_TIMEOUT == 16);
    CHECK((int)QWI_ERROR_NONE == 0);
    CHECK((int)QWI_ERROR_INCOMPATIBLE_LIBRARY == 1);
    CHECK((int)QWI_ERROR_INTERNAL == 11);
}

static void test_query_functions_do_not_clear_error(void)
{
    QwiAbiCheck check = QWI_ABI_CHECK_INIT;
    QwiErrorInfo error;

    check.abi_version = 99u;
    CHECK_ERROR(qwi_abi_check(&check, NULL), QWI_E_ABI, QWI_ERROR_INCOMPATIBLE_LIBRARY,
                "abi.version");
    /* Pure queries and error getters must not wipe the failure record. */
    (void)qwi_abi_version();
    (void)qwi_abi_library_id();
    (void)qwi_version_string();
    (void)qwi_capabilities();
    (void)qwi_status_name(QWI_E_ABI);
    (void)qwi_error_category_name(QWI_ERROR_INCOMPATIBLE_LIBRARY);
    CHECK(qwi_error_get(&error) == QWI_E_ABI);
    CHECK(strcmp(error.detail, "abi.version") == 0);
    CHECK(strcmp(error.operation, "qwi_abi_check") == 0);
    CHECK(error.message != NULL && error.message[0] != '\0');
    CHECK(qwi_error_category() == QWI_ERROR_INCOMPATIBLE_LIBRARY);
    CHECK(strcmp(qwi_error_operation(), "qwi_abi_check") == 0);
    CHECK(strcmp(qwi_error_message(), error.message) == 0);
}

int main(void)
{
    test_version_and_identity();
    test_abi_check_accepts_header_layout();
    test_abi_check_rejects_wrong_abi();
    test_abi_check_rejects_wrong_identity();
    test_abi_check_rejects_layout_mismatch();
    test_capability_table();
    test_stable_names();
    test_query_functions_do_not_clear_error();
    TEST_MAIN_REPORT("qwi_abi_test");
}
