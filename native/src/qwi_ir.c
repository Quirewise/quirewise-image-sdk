/*
 * Quirewise Image SDK - QWIR/QWB project interchange (org.quirewise.image v1).
 *
 * Saving maps a snapshot onto the public Quirewise::ImageIr dialect and lets
 * Quirewise::Ir encode a self-contained QWIR text or QWB binary document:
 *   module "image":
 *     @<canvas_id>  : org.quirewise.image:Canvas@1     { width, height }
 *     @<resource_id>: org.quirewise.image:Rgba8Image@1 { width, height, rgba block }
 *     @<instance_id>: org.quirewise.image:Placement@1  { canvas, image, x, y, order }
 * One Rgba8Image object is emitted per distinct resource object, so several
 * Placements referencing it share one object and one payload block.
 *
 * Opening does the reverse through the public IR snapshot model and then
 * enforces the dialect's documented semantic rules (single Canvas, positive
 * integral dimensions, exact rgba length, in-bounds placements, unique order
 * and ids, configured limits).  No external file, path or native code is ever
 * read or resolved from a document.
 */
#include "qwi_internal.h"

#include "quirewise/image/image_ir.h"
#include "quirewise/ir/binary.h"
#include "quirewise/ir/text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QWI_IR_MODULE "image"
#define QWI_IR_NO_INDEX UINT32_MAX

/* IR-local resource/placement records used while parsing.  The built project
 * state itself is owned by Quirewise::Image (qwi_ir_resource_* only live in
 * this parser and are released before returning). */
typedef struct QwiIrResource {
    uint32_t refcount;
    char id[QWI_ID_MAX];
    uint32_t width;
    uint32_t height;
    size_t size;
    uint8_t *rgba;
} QwiIrResource;

typedef struct QwiIrPlacement {
    char id[QWI_ID_MAX];
    QwiIrResource *resource;
    int64_t x;
    int64_t y;
    int64_t order;
} QwiIrPlacement;

static QwiIrResource *qwi_ir_resource_new(const char *id, uint32_t width,
                                          uint32_t height, uint8_t *rgba_taken)
{
    QwiIrResource *resource = (QwiIrResource *)malloc(sizeof(*resource));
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

static void qwi_ir_resource_unref(QwiIrResource *resource)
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
/* IR status mapping                                                         */
/* ------------------------------------------------------------------------- */

static QwiStatus qwi_ir_save_error(QwirContext *irctx, QwirStatus status)
{
    const QwirDiagnostic *diagnostic = irctx != NULL ? qwir_context_diagnostic(irctx) : NULL;
    const char *message =
        (diagnostic != NULL && diagnostic->message != NULL) ? diagnostic->message : "";
    const char *name = qwir_status_name(status);

    switch (status) {
    case QWIR_E_NOMEM:
        return qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                         "Quirewise IR ran out of memory while saving the project (%s)", name);
    case QWIR_E_BUDGET:
    case QWIR_E_LIMIT:
    case QWIR_E_OVERFLOW:
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "ir.encode",
                         "Quirewise IR limit reached while saving the project: %s", name);
    default:
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "ir.encode",
                         "Quirewise IR failed to encode the project (%s): %s", name,
                         message);
    }
}

/* ------------------------------------------------------------------------- */
/* qwi_save_ir                                                               */
/* ------------------------------------------------------------------------- */

typedef struct QwiSavedResource {
    const uint8_t *pixels; /* resource identity token (borrowed raster pointer) */
    QwirObjectId object;
} QwiSavedResource;

static QwiStatus qwi_save_ir_impl(QwiContext *context,
                                  const QwImageEditSnapshot *snapshot,
                                  QwiIrEncoding encoding, QwiBuffer **out_buffer)
{
    QwirContext *irctx = NULL;
    QwirSnapshot *root = NULL;
    QwirSnapshot *irsnap = NULL;
    QwirTransaction *txn = NULL;
    QwirImageDialectIds ids = QWIR_IMAGE_DIALECT_IDS_INIT;
    QwirStatus ir_status;
    QwirObjectId canvas_object = QWIR_OBJECT_ID_NONE;
    QwiSavedResource *saved = NULL;
    size_t saved_count = 0u;
    QwImageEditCanvasInfo canvas;
    uint32_t placement_count = 0u;
    uint32_t index;
    uint8_t *encoded = NULL;
    size_t encoded_size = 0u;
    int release_encoded_with_ir_free = 0;
    QwiStatus status = QWI_OK;
    QwiBuffer *buffer;

    *out_buffer = NULL;
    if (qwimage_edit_snapshot_info(snapshot, &canvas) != QW_STATUS_OK ||
        qwimage_edit_snapshot_instance_count(snapshot, &placement_count) !=
            QW_STATUS_OK) {
        return qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                         "snapshot metadata is unavailable while saving IR");
    }
    ir_status = qwir_context_create(NULL, &irctx);
    if (ir_status != QWIR_OK) {
        return qwi_ir_save_error(NULL, ir_status);
    }
    ir_status = qwir_image_register_dialect(irctx, &ids);
    if (ir_status != QWIR_OK) {
        status = qwi_ir_save_error(irctx, ir_status);
        goto cleanup;
    }
    ir_status = qwir_snapshot_create(irctx, &root);
    if (ir_status != QWIR_OK) {
        status = qwi_ir_save_error(irctx, ir_status);
        goto cleanup;
    }
    ir_status = qwir_txn_begin(irctx, root, &txn);
    if (ir_status != QWIR_OK) {
        status = qwi_ir_save_error(irctx, ir_status);
        goto cleanup;
    }

    /* Canvas object. */
    ir_status = qwir_txn_add_object(txn, ids.canvas, QWI_IR_MODULE, canvas.canvas_id,
                                    &canvas_object);
    if (ir_status == QWIR_OK) {
        QwirValue value = qwir_value_pixels((double)canvas.width);
        ir_status = qwir_txn_set_property(txn, canvas_object, "width", &value);
    }
    if (ir_status == QWIR_OK) {
        QwirValue value = qwir_value_pixels((double)canvas.height);
        ir_status = qwir_txn_set_property(txn, canvas_object, "height", &value);
    }
    if (ir_status != QWIR_OK) {
        status = qwi_ir_save_error(irctx, ir_status);
        goto cleanup;
    }

    if (placement_count > 0u) {
        saved = (QwiSavedResource *)calloc((size_t)placement_count, sizeof(*saved));
        if (saved == NULL) {
            status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                               "out of memory recording resources for IR saving");
            goto cleanup;
        }
    }

    /* One Rgba8Image object (and one payload block) per distinct resource
     * object, in order of first use by a placement.  Identity is the borrowed
     * raster pointer, not the resource id string. */
    for (index = 0u; index < placement_count; index++) {
        QwImageEditInstanceInfo placement;
        QwImagePixels raster;
        size_t search;
        int known = 0;

        if (qwimage_edit_snapshot_instance(snapshot, index, &placement) != QW_STATUS_OK ||
            qwimage_edit_snapshot_instance_raster(snapshot, index, &raster) != QW_STATUS_OK) {
            status = qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                               "snapshot instance %u is unavailable while saving IR",
                               (unsigned)index);
            goto cleanup;
        }
        for (search = 0u; search < saved_count; search++) {
            if (saved[search].pixels == raster.pixels) {
                known = 1;
                break;
            }
        }
        if (known) {
            continue;
        }
        {
            QwirObjectId resource_object = QWIR_OBJECT_ID_NONE;
            QwirBlockId block = QWIR_BLOCK_ID_NONE;
            QwirValue value;

            ir_status = qwir_txn_add_object(txn, ids.image, QWI_IR_MODULE, placement.resource,
                                            &resource_object);
            if (ir_status == QWIR_OK) {
                value = qwir_value_pixels((double)raster.width);
                ir_status = qwir_txn_set_property(txn, resource_object, "width", &value);
            }
            if (ir_status == QWIR_OK) {
                value = qwir_value_pixels((double)raster.height);
                ir_status = qwir_txn_set_property(txn, resource_object, "height", &value);
            }
            if (ir_status == QWIR_OK) {
                ir_status = qwir_txn_block_create(txn, QWIR_TYPE_BYTES, &block);
            }
            if (ir_status == QWIR_OK) {
                ir_status = qwir_txn_block_append(txn, block, raster.pixels, raster.size);
            }
            if (ir_status == QWIR_OK) {
                value = qwir_value_block_ref(QWIR_TYPE_BYTES, block, 0, raster.size);
                ir_status = qwir_txn_set_property(txn, resource_object, "rgba", &value);
            }
            if (ir_status != QWIR_OK) {
                status = qwi_ir_save_error(irctx, ir_status);
                goto cleanup;
            }
            saved[saved_count].pixels = raster.pixels;
            saved[saved_count].object = resource_object;
            saved_count++;
        }
    }

    /* Placement objects in ascending order, each referencing its resource
     * object (so shared resources are shared references in the document). */
    for (index = 0u; index < placement_count; index++) {
        QwImageEditInstanceInfo placement;
        QwImagePixels raster;
        QwirObjectId placement_object = QWIR_OBJECT_ID_NONE;
        QwirObjectId resource_object = QWIR_OBJECT_ID_NONE;
        QwirValue value;
        size_t search;

        if (qwimage_edit_snapshot_instance(snapshot, index, &placement) != QW_STATUS_OK ||
            qwimage_edit_snapshot_instance_raster(snapshot, index, &raster) != QW_STATUS_OK) {
            status = qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                               "snapshot instance %u is unavailable while saving IR",
                               (unsigned)index);
            goto cleanup;
        }
        for (search = 0u; search < saved_count; search++) {
            if (saved[search].pixels == raster.pixels) {
                resource_object = saved[search].object;
                break;
            }
        }
        if (resource_object == QWIR_OBJECT_ID_NONE) {
            status = qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.invariant",
                               "resource for instance \"%.64s\" was not registered for saving",
                               placement.id);
            goto cleanup;
        }
        ir_status = qwir_txn_add_object(txn, ids.placement, QWI_IR_MODULE, placement.id,
                                        &placement_object);
        if (ir_status == QWIR_OK) {
            value = qwir_value_object_ref(ids.canvas, canvas_object);
            ir_status = qwir_txn_set_property(txn, placement_object, "canvas", &value);
        }
        if (ir_status == QWIR_OK) {
            value = qwir_value_object_ref(ids.image, resource_object);
            ir_status = qwir_txn_set_property(txn, placement_object, "image", &value);
        }
        if (ir_status == QWIR_OK) {
            value = qwir_value_pixels((double)placement.x);
            ir_status = qwir_txn_set_property(txn, placement_object, "x", &value);
        }
        if (ir_status == QWIR_OK) {
            value = qwir_value_pixels((double)placement.y);
            ir_status = qwir_txn_set_property(txn, placement_object, "y", &value);
        }
        if (ir_status == QWIR_OK) {
            value = qwir_value_int(placement.order);
            ir_status = qwir_txn_set_property(txn, placement_object, "order", &value);
        }
        if (ir_status != QWIR_OK) {
            status = qwi_ir_save_error(irctx, ir_status);
            goto cleanup;
        }
    }

    /* commit consumes txn on every path; clear the pointer first. */
    ir_status = qwir_txn_commit(txn, &irsnap);
    txn = NULL;
    if (ir_status != QWIR_OK) {
        status = qwi_ir_save_error(irctx, ir_status);
        goto cleanup;
    }
    ir_status = qwir_validate(irctx, irsnap);
    if (ir_status != QWIR_OK) {
        status = qwi_ir_save_error(irctx, ir_status);
        goto cleanup;
    }

    if (encoding == QWI_IR_TEXT) {
        char *text = NULL;
        size_t text_size = 0u;

        ir_status = qwir_text_encode(irctx, irsnap, &text, &text_size);
        if (ir_status != QWIR_OK) {
            status = qwi_ir_save_error(irctx, ir_status);
            goto cleanup;
        }
        if ((uint64_t)text_size > context->max_encoded_bytes) {
            qwir_text_free(irctx, text);
            status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.encoded_bytes",
                               "QWIR text encoding is %llu bytes, above the configured "
                               "max_encoded_bytes of %llu",
                               (unsigned long long)text_size,
                               (unsigned long long)context->max_encoded_bytes);
            goto cleanup;
        }
        encoded = (uint8_t *)malloc(text_size > 0u ? text_size : 1u);
        if (encoded == NULL) {
            qwir_text_free(irctx, text);
            status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                               "out of memory copying %llu QWIR text bytes",
                               (unsigned long long)text_size);
            goto cleanup;
        }
        memcpy(encoded, text, text_size);
        encoded_size = text_size;
        qwir_text_free(irctx, text);
    } else {
        uint8_t *binary = NULL;
        size_t binary_size = 0u;

        ir_status = qwir_binary_encode(irctx, irsnap, &binary, &binary_size);
        if (ir_status != QWIR_OK) {
            status = qwi_ir_save_error(irctx, ir_status);
            goto cleanup;
        }
        if ((uint64_t)binary_size > context->max_encoded_bytes) {
            qwir_binary_free(irctx, binary);
            status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.encoded_bytes",
                               "QWB binary encoding is %llu bytes, above the configured "
                               "max_encoded_bytes of %llu",
                               (unsigned long long)binary_size,
                               (unsigned long long)context->max_encoded_bytes);
            goto cleanup;
        }
        encoded = (uint8_t *)malloc(binary_size > 0u ? binary_size : 1u);
        if (encoded == NULL) {
            qwir_binary_free(irctx, binary);
            status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                               "out of memory copying %llu QWB bytes",
                               (unsigned long long)binary_size);
            goto cleanup;
        }
        memcpy(encoded, binary, binary_size);
        encoded_size = binary_size;
        qwir_binary_free(irctx, binary);
    }
    (void)release_encoded_with_ir_free;

    buffer = qwi__buffer_new(context, encoded, encoded_size,
                             encoding == QWI_IR_TEXT ? (uint32_t)QWI_BUFFER_IR_TEXT
                                                     : (uint32_t)QWI_BUFFER_IR_BINARY,
                             canvas.width, canvas.height, free, encoded);
    if (buffer == NULL) {
        /* qwi__buffer_new released `encoded`; do not free it here. */
        encoded = NULL;
        status = qwi__last_status();
        goto cleanup;
    }
    encoded = NULL;
    *out_buffer = buffer;
    status = QWI_OK;

cleanup:
    if (txn != NULL) {
        qwir_txn_release(txn);
    }
    if (irsnap != NULL) {
        qwir_snapshot_release(irsnap);
    }
    if (root != NULL) {
        qwir_snapshot_release(root);
    }
    if (irctx != NULL) {
        qwir_context_release(irctx);
    }
    if (saved != NULL) {
        free(saved);
    }
    if (encoded != NULL) {
        free(encoded);
    }
    return status;
}

QwiStatus qwi_save_ir(const QwiSnapshot *snapshot, QwiIrEncoding encoding,
                      QwiBuffer **out_buffer)
{
    QwiSnapshotObj *object;

    qwi__error_reset("qwi_save_ir");
    if (out_buffer == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_save_ir requires a non-NULL out_buffer");
    }
    *out_buffer = NULL;
    if (encoding != QWI_IR_TEXT && encoding != QWI_IR_BINARY) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown IR encoding value %d (supported: QWI_IR_TEXT, "
                         "QWI_IR_BINARY)",
                         (int)encoding);
    }
    object = (QwiSnapshotObj *)qwi__resolve_handle(snapshot, QWI_HANDLE_SNAPSHOT);
    if (object == NULL) {
        return qwi__last_status();
    }
    return qwi_save_ir_impl(object->context, object->snapshot, encoding, out_buffer);
}

/* ------------------------------------------------------------------------- */
/* qwi_open_ir: parsed intermediates                                         */
/* ------------------------------------------------------------------------- */

typedef struct QwiUsedIds {
    char (*items)[QWI_ID_MAX];
    size_t count;
    size_t capacity;
} QwiUsedIds;

typedef struct QwiParsedProject {
    char canvas_id[QWI_ID_MAX];
    uint32_t canvas_width;
    uint32_t canvas_height;
    uint32_t canvas_index;
    QwiIrResource **resources;
    uint32_t resource_count;
    uint32_t *object_resource; /* per object index: resource index or QWI_IR_NO_INDEX */
    QwiIrPlacement *placements;
    uint32_t placement_count;
} QwiParsedProject;

static int qwi_used_contains(const QwiUsedIds *used, const char *id)
{
    size_t index;

    for (index = 0u; index < used->count; index++) {
        if (strcmp(used->items[index], id) == 0) {
            return 1;
        }
    }
    return 0;
}

static int qwi_used_add(QwiUsedIds *used, const char *id)
{
    if (used->count >= used->capacity) {
        return 0;
    }
    qwi__copy_cstr(used->items[used->count], QWI_ID_MAX, id);
    used->count++;
    return 1;
}

/* Generate a unique id from `base` (base, base-2, base-3, ...), add it to the
 * set and copy it to out. */
static void qwi_used_generate(QwiUsedIds *used, const char *base, char *out)
{
    char candidate[QWI_ID_MAX];
    size_t base_length;
    unsigned int suffix = 2u;

    qwi__copy_cstr(candidate, sizeof(candidate), base);
    if (!qwi_used_contains(used, candidate)) {
        (void)qwi_used_add(used, candidate);
        qwi__copy_cstr(out, QWI_ID_MAX, candidate);
        return;
    }
    base_length = strlen(candidate);
    for (;;) {
        char suffix_text[24];
        size_t suffix_length;
        size_t keep;
        char numbered[QWI_ID_MAX];

        (void)snprintf(suffix_text, sizeof(suffix_text), "-%u", suffix);
        suffix_length = strlen(suffix_text);
        keep = base_length;
        if (keep + suffix_length > (size_t)(QWI_ID_MAX - 1)) {
            keep = (size_t)(QWI_ID_MAX - 1) - suffix_length;
        }
        memcpy(numbered, candidate, keep);
        memcpy(numbered + keep, suffix_text, suffix_length + 1u);
        if (!qwi_used_contains(used, numbered)) {
            (void)qwi_used_add(used, numbered);
            qwi__copy_cstr(out, QWI_ID_MAX, numbered);
            return;
        }
        suffix++;
    }
}

static uint32_t qwi_find_object_index(const QwirObjectInfo *objects, uint32_t count,
                                      QwirObjectId id)
{
    uint32_t index;

    for (index = 0u; index < count; index++) {
        if (objects[index].id == id) {
            return index;
        }
    }
    return QWI_IR_NO_INDEX;
}

static int qwi_placement_order_compare(const void *left, const void *right)
{
    const QwiIrPlacement *a = (const QwiIrPlacement *)left;
    const QwiIrPlacement *b = (const QwiIrPlacement *)right;

    if (a->order < b->order) {
        return -1;
    }
    if (a->order > b->order) {
        return 1;
    }
    return 0;
}

/* Parse a Pixels-typed value that must be an integral pixel count. */
static QwiStatus qwi_ir_pixels(const QwirValue *value, int allow_zero, const char *detail,
                               const char *what, uint32_t *out)
{
    double number;

    if (value->type != (QwirTypeId)QWIR_TYPE_PIXELS || value->kind != QWIR_VALUE_PIXELS) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, detail,
                         "%s must carry a Pixels value (got kind %u, type %u)", what,
                         (unsigned)value->kind, (unsigned)value->type);
    }
    number = value->as.number;
    if (!(number >= (allow_zero ? 0.0 : 1.0)) || number > 2147483647.0 ||
        number != (double)(int64_t)number) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, detail,
                         "%s must be a %s integer pixel count (got %.17g); fractional, "
                         "non-finite and out-of-domain values are rejected, never rounded",
                         what, allow_zero ? "non-negative" : "positive", number);
    }
    *out = (uint32_t)number;
    return QWI_OK;
}

static QwiStatus qwi_ir_get_property(const QwirSnapshot *snapshot, QwirObjectId object,
                                     const char *key, const char *detail, const char *what,
                                     QwirValue *out)
{
    QwirStatus status = qwir_snapshot_get_property(snapshot, object, key, out);

    if (status != QWIR_OK) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, detail,
                         "%s is missing required property '%s' (%s)", what, key,
                         qwir_status_name(status));
    }
    return QWI_OK;
}

/* Fetch the bytes of the `rgba` property, resolving inline bytes or a block
 * range.  Returns a borrowed pointer valid while the snapshot lives. */
static QwiStatus qwi_ir_rgba_bytes(const QwirSnapshot *snapshot, QwirObjectId object,
                                   const QwirValue *value, const uint8_t **out_data,
                                   size_t *out_size)
{
    uint64_t offset;
    uint64_t length;

    *out_data = NULL;
    *out_size = 0u;
    if (value->kind == QWIR_VALUE_BYTES) {
        if (value->as.bytes.size > 0u && value->as.bytes.data == NULL) {
            return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.resource.property",
                             "Rgba8Image object %llu has a NULL inline rgba payload",
                             (unsigned long long)object);
        }
        *out_data = value->as.bytes.data;
        *out_size = value->as.bytes.size;
        return QWI_OK;
    }
    if (value->kind == QWIR_VALUE_BLOCK_REF) {
        QwirBytes block_bytes;
        QwirStatus status;

        memset(&block_bytes, 0, sizeof(block_bytes));
        status = qwir_snapshot_block_data(snapshot, value->as.block.block, &block_bytes);
        if (status != QWIR_OK) {
            return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.resource.property",
                             "Rgba8Image object %llu references a block that cannot be read "
                             "(%s)",
                             (unsigned long long)object, qwir_status_name(status));
        }
        offset = value->as.block.offset;
        length = value->as.block.length;
        if (offset > (uint64_t)block_bytes.size ||
            length > (uint64_t)block_bytes.size - offset) {
            return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.resource.property",
                             "Rgba8Image object %llu references bytes [%llu, %llu) outside "
                             "its %llu-byte block",
                             (unsigned long long)object, (unsigned long long)offset,
                             (unsigned long long)(offset + length),
                             (unsigned long long)block_bytes.size);
        }
        if (length > (uint64_t)SIZE_MAX) {
            return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.rgba.length",
                             "Rgba8Image object %llu declares an rgba range too large for "
                             "this platform",
                             (unsigned long long)object);
        }
        *out_data = block_bytes.data + (size_t)offset;
        *out_size = (size_t)length;
        return QWI_OK;
    }
    return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.resource.property",
                     "Rgba8Image object %llu property 'rgba' must be Bytes or a block "
                     "reference (got kind %u)",
                     (unsigned long long)object, (unsigned)value->kind);
}

/* ------------------------------------------------------------------------- */
/* qwi_open_ir                                                               */
/* ------------------------------------------------------------------------- */

QwiStatus qwi_open_ir(QwiContext *context, const uint8_t *data, size_t size,
                      QwiIrEncoding encoding, QwiProject **out_project)
{
    QwiStatus status = QWI_OK;
    QwirContext *irctx = NULL;
    QwirSnapshot *irsnap = NULL;
    QwirImageDialectIds ids = QWIR_IMAGE_DIALECT_IDS_INIT;
    QwirStatus ir_status;
    QwirObjectInfo *objects = NULL;
    uint32_t object_count = 0u;
    uint32_t index;
    uint32_t canvas_count = 0u;
    uint32_t resource_count = 0u;
    uint32_t placement_count = 0u;
    QwiUsedIds used;
    QwiIrResource **resources = NULL;
    uint32_t *object_resource = NULL;
    QwiIrPlacement *placements = NULL;
    QwiProjectObj *project = NULL;
    QwiHandle *handle;
    char canvas_id[QWI_ID_MAX];
    uint32_t canvas_width = 0u;
    uint32_t canvas_height = 0u;
    char detail_message[QWI_ERROR_MESSAGE_MAX];
    const QwirDiagnostic *diagnostic;

    memset(&used, 0, sizeof(used));
    qwi__error_reset("qwi_open_ir");
    if (out_project == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "qwi_open_ir requires a non-NULL out_project");
    }
    *out_project = NULL;
    if (context == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "context is NULL");
    }
    if (data == NULL) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.null",
                         "data is NULL; pass the QWIR/QWB bytes and their length");
    }
    if (encoding != QWI_IR_TEXT && encoding != QWI_IR_BINARY) {
        return qwi__fail(QWI_E_INVALID_ARGUMENT, QWI_ERROR_INVALID_ARGUMENT, "argument.enum",
                         "unknown IR encoding value %d (supported: QWI_IR_TEXT, "
                         "QWI_IR_BINARY)",
                         (int)encoding);
    }
    if (size == 0u) {
        return qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "input.empty",
                         "QWIR/QWB input is empty");
    }
    if ((uint64_t)size > context->max_encoded_bytes) {
        return qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "input.too_large",
                         "QWIR/QWB input is %llu bytes, above the configured "
                         "max_encoded_bytes of %llu",
                         (unsigned long long)size,
                         (unsigned long long)context->max_encoded_bytes);
    }

    ir_status = qwir_context_create(NULL, &irctx);
    if (ir_status != QWIR_OK) {
        return qwi_ir_save_error(NULL, ir_status);
    }
    ir_status = qwir_image_register_dialect(irctx, &ids);
    if (ir_status != QWIR_OK) {
        status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                           "cannot register the image dialect on the IR context (%s)",
                           qwir_status_name(ir_status));
        goto cleanup;
    }
    if (encoding == QWI_IR_TEXT) {
        ir_status = qwir_text_decode(irctx, (const char *)data, size, &irsnap);
    } else {
        ir_status = qwir_binary_decode(irctx, data, size, &irsnap);
    }
    if (ir_status != QWIR_OK) {
        const char *ir_message = "";
        const char *ir_name = qwir_status_name(ir_status);
        int missing_dialect = 0;

        diagnostic = qwir_context_diagnostic(irctx);
        if (diagnostic != NULL && diagnostic->message != NULL) {
            ir_message = diagnostic->message;
        }
        if (ir_status == QWIR_E_TYPE_MISMATCH && strstr(ir_message, "not registered") != NULL) {
            missing_dialect = 1;
        }
        if (diagnostic != NULL && diagnostic->line > 0u) {
            (void)snprintf(detail_message, sizeof(detail_message),
                           "QWIR text decode failed at line %u column %u: %s (%s)",
                           (unsigned)diagnostic->line, (unsigned)diagnostic->column,
                           ir_message, ir_name);
        } else if (diagnostic != NULL && diagnostic->offset > 0u) {
            (void)snprintf(detail_message, sizeof(detail_message),
                           "QWB binary decode failed at byte %llu: %s (%s)",
                           (unsigned long long)diagnostic->offset, ir_message, ir_name);
        } else {
            (void)snprintf(detail_message, sizeof(detail_message),
                           "QWIR/QWB decode failed: %s (%s)", ir_message, ir_name);
        }
        if (missing_dialect) {
            status = qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_MISSING_DIALECT,
                               "ir.unknown_type", "%s", detail_message);
        } else if (ir_status == QWIR_E_NOMEM) {
            status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation", "%s",
                               detail_message);
        } else if (ir_status == QWIR_E_BUDGET || ir_status == QWIR_E_LIMIT) {
            status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "ir.limit", "%s",
                               detail_message);
        } else if (ir_status == QWIR_E_UNSUPPORTED || ir_status == QWIR_E_VERSION) {
            status = qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_UNSUPPORTED, "ir.version", "%s",
                               detail_message);
        } else {
            status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.corrupt", "%s",
                               detail_message);
        }
        goto cleanup;
    }
    if (irsnap == NULL) {
        status = qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                           "IR decoder reported success without publishing a snapshot");
        goto cleanup;
    }
    ir_status = qwir_validate(irctx, irsnap);
    if (ir_status != QWIR_OK) {
        diagnostic = qwir_context_diagnostic(irctx);
        (void)snprintf(detail_message, sizeof(detail_message),
                       "QWIR/QWB project failed IR validation: %s (%s)",
                       (diagnostic != NULL && diagnostic->message != NULL)
                           ? diagnostic->message
                           : "",
                       qwir_status_name(ir_status));
        status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.validate", "%s",
                           detail_message);
        goto cleanup;
    }

    object_count = qwir_snapshot_object_count(irsnap);
    if ((uint64_t)object_count > (uint64_t)context->max_instances * 2u + 16u) {
        status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.instance_count",
                           "project has %u objects, above the configured instance budget",
                           (unsigned)object_count);
        goto cleanup;
    }
    objects = (QwirObjectInfo *)calloc(object_count > 0u ? (size_t)object_count : 1u,
                                       sizeof(*objects));
    used.items = (char (*)[QWI_ID_MAX])calloc(
        (size_t)object_count + 8u, sizeof(*used.items));
    object_resource = (uint32_t *)malloc((object_count > 0u ? (size_t)object_count : 1u) *
                                         sizeof(*object_resource));
    if (objects == NULL || used.items == NULL || object_resource == NULL) {
        status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                           "out of memory inspecting the IR project graph");
        goto cleanup;
    }
    used.capacity = (size_t)object_count + 8u;
    used.count = 0u;
    for (index = 0u; index < object_count; index++) {
        object_resource[index] = QWI_IR_NO_INDEX;
        ir_status = qwir_snapshot_object_at(irsnap, index, &objects[index]);
        if (ir_status != QWIR_OK) {
            status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.corrupt",
                               "cannot read object %u from the IR snapshot (%s)",
                               (unsigned)index, qwir_status_name(ir_status));
            goto cleanup;
        }
    }

    /* Classify objects and pre-register every explicit symbol so generated
     * ids for anonymous objects can never collide with a real symbol. */
    for (index = 0u; index < object_count; index++) {
        const QwirObjectInfo *info = &objects[index];
        const char *symbol = info->symbol;

        if (info->type == ids.canvas) {
            canvas_count++;
            if (canvas_count > 1u) {
                break;
            }
        } else if (info->type == ids.image) {
            resource_count++;
        } else if (info->type == ids.placement) {
            placement_count++;
        } else {
            status = qwi__fail(QWI_E_UNSUPPORTED, QWI_ERROR_MISSING_DIALECT,
                               "ir.object.unknown",
                               "object %llu in module \"%.64s\" has type id %u, which is not "
                               "part of the org.quirewise.image dialect",
                               (unsigned long long)info->id,
                               info->module != NULL ? info->module : "",
                               (unsigned)info->type);
            goto cleanup;
        }
        if (symbol != NULL && symbol[0] != '\0') {
            size_t length = strlen(symbol);
            if (length >= (size_t)QWI_ID_MAX) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.symbol.too_long",
                                   "object symbol is %llu bytes; the SDK supports at most %u "
                                   "bytes",
                                   (unsigned long long)length,
                                   (unsigned)(QWI_ID_MAX - 1u));
                goto cleanup;
            }
            if (qwi_used_contains(&used, symbol)) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                                   "ir.symbol.duplicate",
                                   "object symbol \"%.96s\" is used more than once in the "
                                   "project",
                                   symbol);
                goto cleanup;
            }
            if (!qwi_used_add(&used, symbol)) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.corrupt",
                                   "too many object symbols in the project");
                goto cleanup;
            }
        }
    }
    if (canvas_count != 1u) {
        status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.canvas.count",
                           "an image project must contain exactly one Canvas object; found "
                           "%u",
                           (unsigned)canvas_count);
        goto cleanup;
    }
    if (resource_count > context->max_instances) {
        status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.instance_count",
                           "project contains %u Rgba8Image resource objects; max_instances "
                           "is %u",
                           (unsigned)resource_count,
                           (unsigned)context->max_instances);
        goto cleanup;
    }
    if (placement_count > context->max_instances) {
        status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.instance_count",
                           "project contains %u Placement objects; max_instances is %u",
                           (unsigned)placement_count,
                           (unsigned)context->max_instances);
        goto cleanup;
    }

    resources = (QwiIrResource **)calloc(resource_count > 0u ? (size_t)resource_count : 1u,
                                       sizeof(*resources));
    placements = (QwiIrPlacement *)calloc(placement_count > 0u ? (size_t)placement_count : 1u,
                                        sizeof(*placements));
    if (resources == NULL || placements == NULL) {
        status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                           "out of memory preparing the parsed IR project");
        goto cleanup;
    }

    /* ---- Canvas ---------------------------------------------------------- */
    for (index = 0u; index < object_count; index++) {
        if (objects[index].type == ids.canvas) {
            break;
        }
    }
    {
        const QwirObjectInfo *info = &objects[index];
        QwirValue value;

        if (info->symbol != NULL && info->symbol[0] != '\0') {
            qwi__copy_cstr(canvas_id, sizeof(canvas_id), info->symbol);
        } else {
            qwi_used_generate(&used, "canvas", canvas_id);
        }
        status = qwi_ir_get_property(irsnap, info->id, "width", "ir.canvas.property",
                                     "Canvas.width", &value);
        if (status != QWI_OK) {
            goto cleanup;
        }
        status = qwi_ir_pixels(&value, 0, "ir.canvas.property", "Canvas.width",
                               &canvas_width);
        if (status != QWI_OK) {
            goto cleanup;
        }
        status = qwi_ir_get_property(irsnap, info->id, "height", "ir.canvas.property",
                                     "Canvas.height", &value);
        if (status != QWI_OK) {
            goto cleanup;
        }
        status = qwi_ir_pixels(&value, 0, "ir.canvas.property", "Canvas.height",
                               &canvas_height);
        if (status != QWI_OK) {
            goto cleanup;
        }
        if (canvas_width > context->max_dimension || canvas_height > context->max_dimension) {
            status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                               "Canvas %ux%u exceeds the configured max_dimension of %u",
                               (unsigned)canvas_width, (unsigned)canvas_height,
                               (unsigned)context->max_dimension);
            goto cleanup;
        }
        if ((uint64_t)canvas_width * (uint64_t)canvas_height > context->max_pixels) {
            status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                               "Canvas %ux%u = %llu pixels exceeds the configured max_pixels "
                               "of %llu",
                               (unsigned)canvas_width, (unsigned)canvas_height,
                               (unsigned long long)((uint64_t)canvas_width *
                                                    (uint64_t)canvas_height),
                               (unsigned long long)context->max_pixels);
            goto cleanup;
        }
    }

    /* ---- Rgba8Image resources -------------------------------------------- */
    {
        uint32_t res_index = 0u;
        uint32_t placement_index = 0u;

        for (index = 0u; index < object_count; index++) {
            const QwirObjectInfo *info = &objects[index];
            QwirValue value;
            uint32_t width = 0u;
            uint32_t height = 0u;
            const uint8_t *payload = NULL;
            size_t payload_size = 0u;
            uint64_t expected;
            uint8_t *copy;
            QwiIrResource *resource;
            char id[QWI_ID_MAX];

            if (info->type != ids.image) {
                continue;
            }
            if (info->symbol != NULL && info->symbol[0] != '\0') {
                qwi__copy_cstr(id, sizeof(id), info->symbol);
            } else {
                char base[32];
                (void)snprintf(base, sizeof(base), "resource-%u", (unsigned)(res_index + 1u));
                qwi_used_generate(&used, base, id);
            }
            status = qwi_ir_get_property(irsnap, info->id, "width", "ir.resource.property",
                                         "Rgba8Image.width", &value);
            if (status != QWI_OK) {
                goto cleanup;
            }
            status = qwi_ir_pixels(&value, 0, "ir.resource.property", "Rgba8Image.width",
                                   &width);
            if (status != QWI_OK) {
                goto cleanup;
            }
            status = qwi_ir_get_property(irsnap, info->id, "height", "ir.resource.property",
                                         "Rgba8Image.height", &value);
            if (status != QWI_OK) {
                goto cleanup;
            }
            status = qwi_ir_pixels(&value, 0, "ir.resource.property", "Rgba8Image.height",
                                   &height);
            if (status != QWI_OK) {
                goto cleanup;
            }
            if (width > context->max_dimension || height > context->max_dimension) {
                status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                                   "Rgba8Image \"%.64s\" is %ux%u, above the configured "
                                   "max_dimension of %u",
                                   id, (unsigned)width, (unsigned)height,
                                   (unsigned)context->max_dimension);
                goto cleanup;
            }
            if ((uint64_t)width * (uint64_t)height > context->max_pixels) {
                status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.pixels",
                                   "Rgba8Image \"%.64s\" is %ux%u = %llu pixels, above the "
                                   "configured max_pixels of %llu",
                                   id, (unsigned)width, (unsigned)height,
                                   (unsigned long long)((uint64_t)width * (uint64_t)height),
                                   (unsigned long long)context->max_pixels);
                goto cleanup;
            }
            status = qwi_ir_get_property(irsnap, info->id, "rgba", "ir.resource.property",
                                         "Rgba8Image.rgba", &value);
            if (status != QWI_OK) {
                goto cleanup;
            }
            if (value.type != (QwirTypeId)QWIR_TYPE_BYTES) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                                   "ir.resource.property",
                                   "Rgba8Image \"%.64s\" property 'rgba' has type %u, "
                                   "expected Bytes",
                                   id, (unsigned)value.type);
                goto cleanup;
            }
            status = qwi_ir_rgba_bytes(irsnap, info->id, &value, &payload, &payload_size);
            if (status != QWI_OK) {
                goto cleanup;
            }
            expected = (uint64_t)width * (uint64_t)height * 4u;
            if ((uint64_t)payload_size != expected) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.rgba.length",
                                   "Rgba8Image \"%.64s\" has %llu rgba bytes but %ux%u "
                                   "tight RGBA8 requires exactly %llu (width*height*4)",
                                   id, (unsigned long long)payload_size, (unsigned)width,
                                   (unsigned)height, (unsigned long long)expected);
                goto cleanup;
            }
            copy = (uint8_t *)malloc(payload_size > 0u ? payload_size : 1u);
            if (copy == NULL) {
                status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                   "out of memory copying %llu rgba bytes for Rgba8Image "
                                   "\"%.64s\"",
                                   (unsigned long long)payload_size, id);
                goto cleanup;
            }
            memcpy(copy, payload, payload_size);
            resource = qwi_ir_resource_new(id, width, height, copy);
            if (resource == NULL) {
                free(copy);
                status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                   "out of memory allocating Rgba8Image \"%.64s\"", id);
                goto cleanup;
            }
            resources[res_index] = resource;
            object_resource[index] = res_index;
            res_index++;
        }
        if (res_index != resource_count) {
            status = qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                               "resource count changed while parsing the IR project");
            goto cleanup;
        }

        /* ---- Placement objects ------------------------------------------- */
        for (index = 0u; index < object_count; index++) {
            const QwirObjectInfo *info = &objects[index];
            QwirValue value;
            QwiIrPlacement *placement;
            char id[QWI_ID_MAX];
            uint32_t x = 0u;
            uint32_t y = 0u;
            QwirObjectId image_object;
            uint32_t image_index;
            uint32_t resource_index;

            if (info->type != ids.placement) {
                continue;
            }
            placement = &placements[placement_index];
            memset(placement, 0, sizeof(*placement));
            if (info->symbol != NULL && info->symbol[0] != '\0') {
                qwi__copy_cstr(id, sizeof(id), info->symbol);
            } else {
                char base[32];
                (void)snprintf(base, sizeof(base), "instance-%u",
                               (unsigned)(placement_index + 1u));
                qwi_used_generate(&used, base, id);
            }
            qwi__copy_cstr(placement->id, sizeof(placement->id), id);

            /* canvas: must reference this project's Canvas object. */
            status = qwi_ir_get_property(irsnap, info->id, "canvas", "ir.placement.property",
                                         "Placement.canvas", &value);
            if (status != QWI_OK) {
                goto cleanup;
            }
            if (value.kind != QWIR_VALUE_OBJECT_REF || value.type != ids.canvas) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                                   "ir.placement.reference",
                                   "Placement \"%.64s\" property 'canvas' must be an "
                                   "ObjectRef Canvas (got kind %u, type %u)",
                                   id, (unsigned)value.kind, (unsigned)value.type);
                goto cleanup;
            }
            {
                uint32_t canvas_object_index =
                    qwi_find_object_index(objects, object_count, value.as.object);
                if (canvas_object_index == QWI_IR_NO_INDEX ||
                    objects[canvas_object_index].type != ids.canvas) {
                    status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                                       "ir.placement.reference",
                                       "Placement \"%.64s\" canvas reference does not denote "
                                       "the project's Canvas object",
                                       id);
                    goto cleanup;
                }
            }

            /* image: must reference an Rgba8Image object in this project. */
            status = qwi_ir_get_property(irsnap, info->id, "image", "ir.placement.property",
                                         "Placement.image", &value);
            if (status != QWI_OK) {
                goto cleanup;
            }
            if (value.kind != QWIR_VALUE_OBJECT_REF || value.type != ids.image) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                                   "ir.placement.reference",
                                   "Placement \"%.64s\" property 'image' must be an "
                                   "ObjectRef Rgba8Image (got kind %u, type %u)",
                                   id, (unsigned)value.kind, (unsigned)value.type);
                goto cleanup;
            }
            image_object = value.as.object;
            image_index = qwi_find_object_index(objects, object_count, image_object);
            if (image_index == QWI_IR_NO_INDEX ||
                objects[image_index].type != ids.image ||
                object_resource[image_index] == QWI_IR_NO_INDEX) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                                   "ir.placement.reference",
                                   "Placement \"%.64s\" image reference does not denote an "
                                   "Rgba8Image object in this project", id);
                goto cleanup;
            }
            resource_index = object_resource[image_index];
            placement->resource = resources[resource_index];

            status = qwi_ir_get_property(irsnap, info->id, "x", "ir.placement.property",
                                         "Placement.x", &value);
            if (status != QWI_OK) {
                goto cleanup;
            }
            status = qwi_ir_pixels(&value, 1, "ir.placement.property", "Placement.x", &x);
            if (status != QWI_OK) {
                goto cleanup;
            }
            status = qwi_ir_get_property(irsnap, info->id, "y", "ir.placement.property",
                                         "Placement.y", &value);
            if (status != QWI_OK) {
                goto cleanup;
            }
            status = qwi_ir_pixels(&value, 1, "ir.placement.property", "Placement.y", &y);
            if (status != QWI_OK) {
                goto cleanup;
            }
            if ((uint64_t)x + (uint64_t)placement->resource->width > (uint64_t)canvas_width ||
                (uint64_t)y + (uint64_t)placement->resource->height >
                    (uint64_t)canvas_height) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                                   "ir.placement.out_of_bounds",
                                   "Placement \"%.64s\" at (%u, %u) with a %ux%u image "
                                   "extends outside the %ux%u Canvas; placements are never "
                                   "clipped or shifted",
                                   id, (unsigned)x, (unsigned)y,
                                   (unsigned)placement->resource->width,
                                   (unsigned)placement->resource->height,
                                   (unsigned)canvas_width, (unsigned)canvas_height);
                goto cleanup;
            }
            placement->x = (int64_t)x;
            placement->y = (int64_t)y;

            status = qwi_ir_get_property(irsnap, info->id, "order", "ir.placement.property",
                                         "Placement.order", &value);
            if (status != QWI_OK) {
                goto cleanup;
            }
            if (value.type != (QwirTypeId)QWIR_TYPE_INT || value.kind != QWIR_VALUE_INT) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                                   "ir.placement.property",
                                   "Placement \"%.64s\" property 'order' must be an Int (got "
                                   "kind %u, type %u)",
                                   id, (unsigned)value.kind, (unsigned)value.type);
                goto cleanup;
            }
            placement->order = value.as.integer;
            placement_index++;
        }
        if (placement_index != placement_count) {
            status = qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL, "internal.state",
                               "placement count changed while parsing the IR project");
            goto cleanup;
        }

        /* Sort by paint order, then reject duplicate order values. */
        qsort(placements, (size_t)placement_count, sizeof(*placements),
              qwi_placement_order_compare);
        for (index = 1u; index < placement_count; index++) {
            if (placements[index - 1u].order == placements[index].order) {
                status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED, "ir.order.duplicate",
                                   "two Placement objects share paint order %lld; order "
                                   "values must be unique",
                                   (long long)placements[index].order);
                goto cleanup;
            }
        }

        /* ---- Build the immutable project state through Image parts ---- */
        {
            QwImageEditOptions options;
            QwImageEditResourcePart *rparts = NULL;
            QwImageEditPlacementPart *pparts = NULL;
            QwImageEditParts parts;
            QwImageEdit *edit = NULL;
            QwStatus edit_status;
            uint32_t ri;

            memset(&parts, 0, sizeof(parts));
            if (resource_count > 0u) {
                rparts = (QwImageEditResourcePart *)calloc(
                    (size_t)resource_count, sizeof(*rparts));
                if (rparts == NULL) {
                    status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                       "out of memory preparing %u IR resources",
                                       (unsigned)resource_count);
                    goto cleanup;
                }
                for (ri = 0u; ri < resource_count; ri++) {
                    rparts[ri].id = resources[ri]->id;
                    rparts[ri].rgba = resources[ri]->rgba;
                    rparts[ri].width = resources[ri]->width;
                    rparts[ri].height = resources[ri]->height;
                }
            }
            if (placement_count > 0u) {
                pparts = (QwImageEditPlacementPart *)calloc(
                    (size_t)placement_count, sizeof(*pparts));
                if (pparts == NULL) {
                    free(rparts);
                    status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                       "out of memory preparing %u IR placements",
                                       (unsigned)placement_count);
                    goto cleanup;
                }
                for (ri = 0u; ri < placement_count; ri++) {
                    uint32_t resource_index = QWI_IR_NO_INDEX;
                    uint32_t k;
                    for (k = 0u; k < resource_count; k++) {
                        if (resources[k] == placements[ri].resource) {
                            resource_index = k;
                            break;
                        }
                    }
                    if (resource_index == QWI_IR_NO_INDEX) {
                        free(rparts);
                        free(pparts);
                        status = qwi__fail(QWI_E_INTERNAL, QWI_ERROR_INTERNAL,
                                           "internal.state",
                                           "placement resource is missing while building IR state");
                        goto cleanup;
                    }
                    pparts[ri].id = placements[ri].id;
                    pparts[ri].resource_index = resource_index;
                    pparts[ri].x = placements[ri].x;
                    pparts[ri].y = placements[ri].y;
                    pparts[ri].order = placements[ri].order;
                }
            }
            parts.canvas_id = canvas_id;
            parts.width = canvas_width;
            parts.height = canvas_height;
            parts.source_format = encoding == QWI_IR_TEXT ?
                                      (uint32_t)QWI_SOURCE_IR_TEXT :
                                      (uint32_t)QWI_SOURCE_IR_BINARY;
            parts.exif_orientation = 0u;
            parts.metadata_discarded = 0u;
            parts.resources = rparts;
            parts.resource_count = resource_count;
            parts.placements = pparts;
            parts.placement_count = placement_count;
            qwimage_edit_options_init(&options);
            options.max_dimension = context->max_dimension;
            options.max_instances = context->max_instances;
            options.max_pixels = context->max_pixels;
            options.max_undo_depth = context->max_undo_depth;
            edit_status = qwimage_edit_create_parts(&parts, &options, &edit);
            free(rparts);
            free(pparts);
            if (edit_status != QW_STATUS_OK) {
                if (edit_status == QW_STATUS_ERR_OUT_OF_MEMORY) {
                    status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                       "out of memory building the IR project state");
                } else if (edit_status == QW_STATUS_ERR_RESOURCE_LIMIT) {
                    status = qwi__fail(QWI_E_LIMIT, QWI_ERROR_TOO_LARGE, "limit.dimension",
                                       "IR project exceeds configured limits");
                } else {
                    status = qwi__fail(QWI_E_CORRUPT, QWI_ERROR_MALFORMED,
                                       "ir.project.invalid",
                                       "IR project violates placement/resource constraints "
                                       "(image edit status %d)", (int)edit_status);
                }
                goto cleanup;
            }
            project = (QwiProjectObj *)calloc(1u, sizeof(*project));
            if (project == NULL) {
                qwimage_edit_release(edit);
                status = qwi__fail(QWI_E_NOMEM, QWI_ERROR_MEMORY, "memory.allocation",
                                   "out of memory allocating the project record");
                goto cleanup;
            }
            project->context = context;
            project->edit = edit;
            handle = qwi__handle_new(context, QWI_HANDLE_PROJECT, project);
            if (handle == NULL) {
                qwi__project_payload_free(project);
                project = NULL;
                status = qwi__last_status();
                goto cleanup;
            }
            project = NULL;
            *out_project = (QwiProject *)handle;
            status = QWI_OK;
        }
    }

cleanup:
    if (resources != NULL) {
        uint32_t resource_index;
        for (resource_index = 0u; resource_index < resource_count; resource_index++) {
            qwi_ir_resource_unref(resources[resource_index]);
        }
        free(resources);
    }
    if (placements != NULL) {
        free(placements);
    }
    if (object_resource != NULL) {
        free(object_resource);
    }
    if (used.items != NULL) {
        free(used.items);
    }
    if (objects != NULL) {
        free(objects);
    }
    if (project != NULL) {
        qwi__project_payload_free(project);
    }
    if (irsnap != NULL) {
        qwir_snapshot_release(irsnap);
    }
    if (irctx != NULL) {
        qwir_context_release(irctx);
    }
    return status;
}
