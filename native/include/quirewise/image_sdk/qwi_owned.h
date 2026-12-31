/* Quirewise Image SDK — owned raster delivery (additive ABI 1 symbols).
 *
 * Included at the end of qwi_browse.h; also usable on its own. */
#ifndef QUIREWISE_IMAGE_SDK_QWI_OWNED_H
#define QUIREWISE_IMAGE_SDK_QWI_OWNED_H

#include "qwi_browse.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Owned raster delivery (additive, ABI 1; optional symbols).  This is the
 * zero-copy alternative to qwi_job_result: on success the job's existing
 * result pixels are transferred to a caller-owned QwiOwnedRaster instead of
 * being copied into a new QwiBuffer.  Taking the owned raster marks the job
 * result as taken; a later qwi_job_result or qwi_job_result_owned on the same
 * job returns QWI_E_STATE detail "job.result_taken".  Conversely, a legacy
 * qwi_job_result that already succeeded on the job also makes this call
 * return QWI_E_STATE detail "job.result_taken"; qwi_job_result itself stays
 * repeatable and returns a fresh copy on every call.  Stale, cancelled,
 * failed, not-ready and argument errors match qwi_job_result: *out_raster is
 * NULL and out_result (if given) is cleared.  The returned raster is
 * independent of the context/session lifetime and may be released from any
 * thread after the context is closed; release exactly once with
 * qwi_raster_release (NULL is a no-op).  Releasing the same raster twice is a
 * caller error (undefined).  Ownership of the pixels moves out of the session
 * output accounting when the owned result is taken. */
typedef struct QwiOwnedRaster QwiOwnedRaster;

QWI_API QwiStatus qwi_job_result_owned(QwiJob *job, QwiOwnedRaster **out_raster,
                                       QwiViewResult *out_result);

/* Borrowed pointer to the owned raster pixels (size in bytes through
 * out_size, required).  The pointer is valid until qwi_raster_release. */
QWI_API const uint8_t *qwi_raster_data(const QwiOwnedRaster *raster, size_t *out_size);

/* Releases an owned raster exactly once (NULL is a no-op). */
QWI_API void qwi_raster_release(QwiOwnedRaster *raster);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_IMAGE_SDK_QWI_OWNED_H */
