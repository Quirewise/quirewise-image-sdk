/*
 * Reproducible fixture helper: convert the hand-written QWIR text host fixture
 * (tests/fixtures/host-32x16.qwir, see CONTRACT.md section 2) into the
 * equivalent QWB binary fixture (tests/fixtures/host-32x16.qwb) using the
 * public Quirewise::ImageIr dialect and the public IR text/binary codecs.
 *
 * Usage: qwi_make_host_qwb <in.qwir> <out.qwb>
 * The conversion does not use the SDK and does not alter the graph.
 */
#include "quirewise/image/image_ir.h"

#include "quirewise/ir/binary.h"
#include "quirewise/ir/text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *read_file(const char *path, size_t *out_size)
{
    FILE *file = fopen(path, "rb");
    long length;
    uint8_t *data;

    *out_size = 0u;
    if (file == NULL) {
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

int main(int argc, char **argv)
{
    QwirContext *context = NULL;
    QwirSnapshot *snapshot = NULL;
    QwirImageDialectIds ids = QWIR_IMAGE_DIALECT_IDS_INIT;
    QwirStatus status;
    uint8_t *text = NULL;
    size_t text_size = 0u;
    uint8_t *binary = NULL;
    size_t binary_size = 0u;
    FILE *out;
    int result = 1;

    if (argc != 3) {
        fprintf(stderr, "usage: %s <in.qwir> <out.qwb>\n", argv[0]);
        return 2;
    }
    text = read_file(argv[1], &text_size);
    if (text == NULL || text_size == 0u) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        goto done;
    }
    status = qwir_context_create(NULL, &context);
    if (status != QWIR_OK) {
        fprintf(stderr, "context create failed: %s\n", qwir_status_name(status));
        goto done;
    }
    status = qwir_image_register_dialect(context, &ids);
    if (status != QWIR_OK) {
        fprintf(stderr, "dialect registration failed: %s\n", qwir_status_name(status));
        goto done;
    }
    status = qwir_text_decode(context, (const char *)text, text_size, &snapshot);
    if (status != QWIR_OK) {
        const QwirDiagnostic *diagnostic = qwir_context_diagnostic(context);
        fprintf(stderr, "text decode failed: %s (%s)\n", qwir_status_name(status),
                diagnostic != NULL && diagnostic->message != NULL ? diagnostic->message : "");
        goto done;
    }
    status = qwir_validate(context, snapshot);
    if (status != QWIR_OK) {
        fprintf(stderr, "IR validation failed: %s\n", qwir_status_name(status));
        goto done;
    }
    status = qwir_binary_encode(context, snapshot, &binary, &binary_size);
    if (status != QWIR_OK) {
        fprintf(stderr, "binary encode failed: %s\n", qwir_status_name(status));
        goto done;
    }
    out = fopen(argv[2], "wb");
    if (out == NULL) {
        fprintf(stderr, "cannot write %s\n", argv[2]);
        goto done;
    }
    if (binary_size > 0u && fwrite(binary, 1u, binary_size, out) != binary_size) {
        fprintf(stderr, "short write to %s\n", argv[2]);
        fclose(out);
        goto done;
    }
    fclose(out);
    printf("wrote %s: %llu bytes\n", argv[2], (unsigned long long)binary_size);
    result = 0;

done:
    if (binary != NULL) {
        qwir_binary_free(context, binary);
    }
    if (snapshot != NULL) {
        qwir_snapshot_release(snapshot);
    }
    if (context != NULL) {
        qwir_context_release(context);
    }
    free(text);
    return result;
}
