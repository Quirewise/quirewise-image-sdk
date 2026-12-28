/*
 * Quirewise Image SDK - thread-local structured error record.
 *
 * The error strings live in thread-local storage owned by the library and are
 * valid until the next operational qwi_* call on the same thread.  They are
 * copied verbatim from the current operation, a stable machine detail token
 * and a printf-formatted English message.
 */
#include "qwi_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if defined(_MSC_VER)
#  define QWI_THREAD_LOCAL __declspec(thread)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#  define QWI_THREAD_LOCAL _Thread_local
#else
#  define QWI_THREAD_LOCAL
#endif

static QWI_THREAD_LOCAL QwiErrorState qwi_error_state = {
    QWI_OK, QWI_ERROR_NONE, "", "", ""
};
/* Name of the operation currently executing on this thread.  It becomes the
 * visible error.operation only if that operation fails; a successful call
 * leaves operation/message/detail empty. */
static QWI_THREAD_LOCAL char qwi_pending_operation[QWI_ERROR_OPERATION_MAX];

void qwi__copy_cstr(char *destination, size_t size, const char *source)
{
    size_t length;

    if (destination == NULL || size == 0u) {
        return;
    }
    if (source == NULL) {
        destination[0] = '\0';
        return;
    }
    length = strlen(source);
    if (length >= size) {
        length = size - 1u;
    }
    memcpy(destination, source, length);
    destination[length] = '\0';
}

void qwi__error_reset(const char *operation)
{
    qwi_error_state.status = QWI_OK;
    qwi_error_state.category = QWI_ERROR_NONE;
    qwi_error_state.operation[0] = '\0';
    qwi_error_state.message[0] = '\0';
    qwi_error_state.detail[0] = '\0';
    qwi__copy_cstr(qwi_pending_operation, sizeof(qwi_pending_operation),
                   operation != NULL ? operation : "");
}

void qwi__error_scope_save(QwiErrorScope *scope)
{
    if (scope == NULL) {
        return;
    }
    scope->state = qwi_error_state;
    qwi__copy_cstr(scope->pending, sizeof(scope->pending), qwi_pending_operation);
}

void qwi__error_scope_restore(QwiErrorScope *scope)
{
    if (scope == NULL) {
        return;
    }
    qwi_error_state = scope->state;
    qwi__copy_cstr(qwi_pending_operation, sizeof(qwi_pending_operation), scope->pending);
}

void qwi__error_scope_adopt(QwiErrorScope *scope, QwiStatus nested_status)
{
    if (scope == NULL) {
        return;
    }
    if (nested_status == QWI_OK) {
        qwi__error_scope_restore(scope);
        return;
    }
    /* Keep the inner failure's status/category/detail/message, but attribute
     * it to the outer public operation that the caller actually invoked. */
    qwi__copy_cstr(qwi_error_state.operation, sizeof(qwi_error_state.operation),
                   scope->pending);
    qwi__copy_cstr(qwi_pending_operation, sizeof(qwi_pending_operation), scope->pending);
}

QwiStatus qwi__last_status(void)
{
    return qwi_error_state.status;
}

QwiStatus qwi__fail(QwiStatus status, QwiErrorCategory category, const char *detail,
                    const char *format, ...)
{
    va_list arguments;

    qwi_error_state.status = status;
    qwi_error_state.category = category;
    qwi__copy_cstr(qwi_error_state.operation, sizeof(qwi_error_state.operation),
                   qwi_pending_operation);
    qwi__copy_cstr(qwi_error_state.detail, sizeof(qwi_error_state.detail),
                   detail != NULL ? detail : "");
    if (format != NULL) {
        va_start(arguments, format);
#ifdef _MSC_VER
        vsnprintf(qwi_error_state.message, sizeof(qwi_error_state.message), format, arguments);
#else
        (void)vsnprintf(qwi_error_state.message, sizeof(qwi_error_state.message), format,
                        arguments);
#endif
        va_end(arguments);
    } else {
        qwi_error_state.message[0] = '\0';
    }
    return status;
}

QwiStatus qwi_error_get(QwiErrorInfo *out_info)
{
    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->struct_size = (uint32_t)sizeof(QwiErrorInfo);
        out_info->status = qwi_error_state.status;
        out_info->category = qwi_error_state.category;
        out_info->reserved = 0u;
        out_info->operation = qwi_error_state.operation;
        out_info->message = qwi_error_state.message;
        out_info->detail = qwi_error_state.detail;
    }
    return qwi_error_state.status;
}

const char *qwi_error_operation(void)
{
    return qwi_error_state.operation;
}

const char *qwi_error_message(void)
{
    return qwi_error_state.message;
}

QwiErrorCategory qwi_error_category(void)
{
    return qwi_error_state.category;
}
