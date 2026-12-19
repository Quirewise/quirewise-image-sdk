/*
 * Quirewise Image SDK - shared C test helpers.  Private to the test suite.
 *
 * Tests drive the library exclusively through the public header and the
 * native shared/static library.  The fixture directory defaults to the
 * source-tree tests/fixtures path compiled in by CMake and may be overridden
 * with the QWI_TEST_FIXTURE_DIR environment variable.
 */
#ifndef QWI_TEST_UTIL_H
#define QWI_TEST_UTIL_H

#include "quirewise/image_sdk/qwi.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int qwi_test_failures = 0;
static int qwi_test_checks = 0;

#define CHECK(condition)                                                         \
    do {                                                                         \
        qwi_test_checks++;                                                        \
        if (!(condition)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            qwi_test_failures++;                                                 \
        }                                                                        \
    } while (0)

#define CHECK_STATUS(expression, expected)                                       \
    do {                                                                         \
        QwiStatus status_ = (expression);                                        \
        qwi_test_checks++;                                                       \
        if (status_ != (expected)) {                                             \
            fprintf(stderr, "FAIL %s:%d: %s -> %s (%d), expected %s (%d)\n",     \
                    __FILE__, __LINE__, #expression, qwi_status_name(status_),   \
                    (int)status_, qwi_status_name(expected), (int)(expected));   \
            qwi_test_failures++;                                                 \
        }                                                                        \
    } while (0)

#define CHECK_OK(expression) CHECK_STATUS((expression), QWI_OK)

/* Expect an exact status, category and stable detail token. */
#define CHECK_ERROR(expression, expected_status, expected_category, expected_detail)   \
    do {                                                                               \
        QwiStatus status_ = (expression);                                              \
        QwiErrorInfo info_;                                                            \
        QwiStatus last_ = qwi_error_get(&info_);                                       \
        qwi_test_checks++;                                                             \
        if (status_ != (expected_status) || info_.status != status_ ||                 \
            info_.category != (expected_category) ||                                   \
            strcmp(info_.detail, (expected_detail)) != 0 || last_ != status_) {        \
            fprintf(stderr,                                                            \
                    "FAIL %s:%d: %s -> %s (%d) cat=%s detail='%s' last=%s; "          \
                    "expected %s (%d) cat=%s detail='%s'\\n",                          \
                    __FILE__, __LINE__, #expression, qwi_status_name(status_),        \
                    (int)status_, qwi_error_category_name(info_.category),            \
                    info_.detail, qwi_status_name(last_), qwi_status_name(expected_status), \
                    (int)(expected_status), qwi_error_category_name(expected_category), \
                    (expected_detail));                                               \
            qwi_test_failures++;                                                       \
        }                                                                              \
    } while (0)

#define TEST_MAIN_REPORT(name)                                                    \
    do {                                                                          \
        if (qwi_test_failures != 0) {                                             \
            fprintf(stderr, "%s: %d of %d checks failed\n", (name),               \
                    qwi_test_failures, qwi_test_checks);                          \
            return 1;                                                             \
        }                                                                         \
        printf("%s: %d checks passed\n", (name), qwi_test_checks);                \
        return 0;                                                                 \
    } while (0)

static const char *qwi_test_fixture_path(const char *name)
{
    static char path[1200];
    const char *directory = getenv("QWI_TEST_FIXTURE_DIR");

    if (directory == NULL || directory[0] == '\0') {
        directory = QWI_TEST_FIXTURE_DIR;
    }
    (void)snprintf(path, sizeof(path), "%s/%s", directory, name);
    return path;
}

static uint8_t *qwi_test_read_fixture(const char *name, size_t *out_size)
{
    const char *path = qwi_test_fixture_path(name);
    FILE *file = fopen(path, "rb");
    long length;
    uint8_t *data;

    *out_size = 0u;
    if (file == NULL) {
        fprintf(stderr, "cannot open fixture: %s\n", path);
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length < 0) {
        fclose(file);
        return NULL;
    }
    rewind(file);
    data = (uint8_t *)malloc((size_t)length > 0u ? (size_t)length : 1u);
    if (data == NULL) {
        fclose(file);
        return NULL;
    }
    if (length > 0 && fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

/* Copy a buffer's bytes (including zero-length) into malloc'd memory. */
static uint8_t *qwi_test_buffer_copy(const QwiBuffer *buffer, size_t *out_size)
{
    size_t size = 0u;
    const uint8_t *data = qwi_buffer_data(buffer, &size);
    uint8_t *copy;

    *out_size = 0u;
    if (data == NULL) {
        return NULL;
    }
    copy = (uint8_t *)malloc(size > 0u ? size : 1u);
    if (copy == NULL) {
        return NULL;
    }
    if (size > 0u) {
        memcpy(copy, data, size);
    }
    *out_size = size;
    return copy;
}

/* Render a snapshot and copy its RGBA8 raster; caller frees the result. */
static uint8_t *qwi_test_render_copy(const QwiSnapshot *snapshot, uint32_t *out_width,
                                     uint32_t *out_height, size_t *out_size)
{
    QwiBuffer *buffer = NULL;
    QwiBufferInfo info;
    uint8_t *copy = NULL;
    size_t size = 0u;

    *out_width = 0u;
    *out_height = 0u;
    *out_size = 0u;
    if (qwi_render(snapshot, &buffer) != QWI_OK) {
        return NULL;
    }
    if (qwi_buffer_info(buffer, &info) != QWI_OK || info.format != (uint32_t)QWI_BUFFER_RGBA8) {
        qwi_buffer_release(buffer);
        return NULL;
    }
    copy = qwi_test_buffer_copy(buffer, &size);
    qwi_buffer_release(buffer);
    if (copy == NULL) {
        return NULL;
    }
    *out_width = info.width;
    *out_height = info.height;
    *out_size = size;
    return copy;
}

/* Read a snapshot's instance list into malloc'd memory. */
static QwiInstanceInfo *qwi_test_instances(const QwiSnapshot *snapshot, size_t *out_count)
{
    size_t count = 0u;
    QwiInstanceInfo *instances;

    *out_count = 0u;
    if (qwi_list_instances(snapshot, NULL, 0u, &count) != QWI_OK) {
        return NULL;
    }
    instances = (QwiInstanceInfo *)calloc(count > 0u ? count : 1u, sizeof(*instances));
    if (instances == NULL) {
        return NULL;
    }
    if (qwi_list_instances(snapshot, instances, count, &count) != QWI_OK) {
        free(instances);
        return NULL;
    }
    *out_count = count;
    return instances;
}

/* Write bytes to a file (used to prove self-contained round trips and for
 * optional artifact capture).  Returns nonzero on success. */
static int qwi_test_write_file(const char *path, const void *data, size_t size)
{
    FILE *file = fopen(path, "wb");

    if (file == NULL) {
        return 0;
    }
    if (size > 0u && fwrite(data, 1u, size, file) != size) {
        fclose(file);
        return 0;
    }
    fclose(file);
    return 1;
}

#endif /* QWI_TEST_UTIL_H */
