/* M8-A G3: Image SDK precision/metadata/APNG public C11 surface. */
#include "quirewise/image_sdk/qwi_precision.h"

#include "test_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *read_fixture(const char *name, size_t *out_size)
{
    const char *path = qwi_test_fixture_path(name);
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long size;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0) {
        fclose(f);
        return NULL;
    }
    buf = (uint8_t *)malloc((size_t)size);
    if (buf && fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *out_size = (size_t)size;
    return buf;
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Find a chunk by type in a PNG stream; returns payload offset or 0. */
static size_t find_chunk(const uint8_t *png, size_t size, const char *type)
{
    size_t p = 8u;
    while (p + 12u <= size) {
        uint32_t len = be32(png + p);
        if (p + 12u + len > size) return 0u;
        if (memcmp(png + p + 4u, type, 4u) == 0) return p + 8u;
        p += 12u + len;
    }
    return 0u;
}

static void fill16(QwiPixels16 *img, uint32_t w, uint32_t h, uint32_t format,
                   size_t channels)
{
    size_t i;
    memset(img, 0, sizeof(*img));
    img->width = w;
    img->height = h;
    img->format = format;
    img->stride = (size_t)w * channels;
    img->count = img->stride * (size_t)h;
    img->samples = (uint16_t *)malloc(img->count * sizeof(uint16_t));
    for (i = 0; i < img->count; ++i)
        img->samples[i] = (uint16_t)((i * 4099u + 17u) & 0xFFFFu);
}

int main(void)
{
    QwiContext *context = NULL;
    CHECK_OK(qwi_context_create(NULL, &context));

    /* ---- 16-bit encode/decode round trip -------------------------------- */
    {
        QwiPixels16 img;
        QwiBuffer *png = NULL;
        const uint8_t *bytes;
        size_t size = 0;
        QwiPixels16 back;
        fill16(&img, 5, 4, QWI_PIXELS16_RGB48, 3);
        CHECK_OK(qwi_pixels16_encode(context, &img, &png));
        bytes = qwi_buffer_data(png, &size);
        CHECK(bytes != NULL && size > 0);
        CHECK(qwi_pixels16_probe(bytes, size) == 1);
        memset(&back, 0, sizeof(back));
        CHECK_OK(qwi_pixels16_decode(context, bytes, size, &back));
        CHECK(back.width == 5 && back.height == 4 &&
              back.format == QWI_PIXELS16_RGB48 && back.count == img.count);
        CHECK(memcmp(back.samples, img.samples, img.count * sizeof(uint16_t)) == 0);

        /* 16-bit gray sRGB fixture: native decode keeps 16-bit samples. */
        {
            size_t fsize = 0;
            uint8_t *fixture = read_fixture("precision/valid-gray16-srgb.png", &fsize);
            QwiPixels16 g16;
            CHECK(fixture != NULL);
            if (fixture != NULL) {
                CHECK_OK(qwi_pixels16_decode(context, fixture, fsize, &g16));
                CHECK(g16.format == QWI_PIXELS16_GRAY16 && g16.width == 2 &&
                      g16.height == 1);
                qwi_pixels16_release(&g16);
                free(fixture);
            }
        }
        /* Legacy loss report for the 16-bit raster. */
        {
            QwiBuffer *rgba = NULL;
            QwiDecodeLoss loss;
            const uint8_t *d;
            size_t dsize = 0;
            CHECK_OK(qwi_decode_loss(context, bytes, size, &rgba, &loss));
            d = qwi_buffer_data(rgba, &dsize);
            CHECK(d != NULL && dsize == 5u * 4u * 4u);
            CHECK(loss.source_bit_depth == 16 && loss.downconverted_16_to_8 == 1 &&
                  loss.source_width == 5 && loss.source_height == 4 &&
                  loss.metadata_not_exposed == 0);
            qwi_buffer_release(rgba);
        }
        qwi_pixels16_release(&img);
        qwi_pixels16_release(&back);
        qwi_buffer_release(png);
    }

    /* ---- 8-bit PNG through the legacy path; 16-bit path rejects it ------- */
    {
        uint8_t rgba[4 * 4 * 4];
        QwiProject *project = NULL;
        QwiSnapshot *snap = NULL;
        QwiBuffer *png = NULL;
        const uint8_t *bytes;
        size_t size = 0;
        QwiPixels16 out;
        size_t i;
        for (i = 0; i < sizeof(rgba); ++i) rgba[i] = (uint8_t)(i * 5u + 1u);
        CHECK_OK(qwi_from_rgba(context, 4, 4, rgba, sizeof(rgba), &project));
        CHECK_OK(qwi_snapshot(project, &snap));
        CHECK_OK(qwi_encode(snap, QWI_OUTPUT_PNG, &png));
        bytes = qwi_buffer_data(png, &size);
        CHECK(bytes != NULL && size > 0);
        CHECK(qwi_pixels16_probe(bytes, size) == 0);
        CHECK_STATUS(qwi_pixels16_decode(context, bytes, size, &out),
                     QWI_E_UNSUPPORTED);
        CHECK(out.samples == NULL);
        {
            QwiBuffer *rgba8 = NULL;
            QwiDecodeLoss loss;
            CHECK_OK(qwi_decode_loss(context, bytes, size, &rgba8, &loss));
            CHECK(loss.source_bit_depth == 8 && loss.downconverted_16_to_8 == 0);
            qwi_buffer_release(rgba8);
        }
        qwi_buffer_release(png);
        qwi_snapshot_release(snap);
        qwi_project_release(project);
    }

    /* ---- 16-bit edit session -------------------------------------------- */
    {
        QwiPixels16 img;
        QwiBuffer *orig_png = NULL;
        const uint8_t *bytes;
        size_t size = 0;
        QwiPixels16Edit *edit = NULL;
        QwiPixels16EditInfo info;
        QwiBuffer *out = NULL;
        const uint8_t *out_data;
        size_t out_size = 0;
        QwiPixels16 reopened;
        fill16(&img, 6, 5, QWI_PIXELS16_RGBA64, 4);
        CHECK_OK(qwi_pixels16_encode(context, &img, &orig_png));
        bytes = qwi_buffer_data(orig_png, &size);
        CHECK_OK(qwi_pixels16_edit_create(context, bytes, size, &edit));
        CHECK_OK(qwi_pixels16_edit_info(edit, &info));
        CHECK(info.width == 6 && info.height == 5 && info.current_id == 1 &&
              info.snapshot_count == 1 && !info.can_undo && info.has_original);
        CHECK_ERROR(qwi_pixels16_edit_undo(edit), QWI_E_INVALID_ARGUMENT,
                    QWI_ERROR_INVALID_ARGUMENT, "argument.invalid");
        CHECK_OK(qwi_pixels16_edit_rotate(edit, 1));
        CHECK_OK(qwi_pixels16_edit_crop(edit, 1, 1, 3, 3));
        CHECK_OK(qwi_pixels16_edit_info(edit, &info));
        CHECK(info.width == 3 && info.height == 3 && info.snapshot_count == 3 &&
              info.current_id == 3 && info.can_undo);
        CHECK_OK(qwi_pixels16_edit_undo(edit));
        CHECK_OK(qwi_pixels16_edit_info(edit, &info));
        CHECK(info.width == 5 && info.height == 6 && info.snapshot_count == 2 &&
              info.current_id == 2);
        CHECK_OK(qwi_pixels16_edit_rotate(edit, 3));
        CHECK_OK(qwi_pixels16_edit_encode(edit, &out));
        out_data = qwi_buffer_data(out, &out_size);
        CHECK(out_data != NULL && out_size > 0);
        memset(&reopened, 0, sizeof(reopened));
        CHECK_OK(qwi_pixels16_decode(context, out_data, out_size, &reopened));
        CHECK(reopened.width == 6 && reopened.height == 5 &&
              reopened.format == QWI_PIXELS16_RGBA64);
        qwi_pixels16_release(&reopened);
        qwi_buffer_release(out);
        CHECK_OK(qwi_pixels16_edit_original_png(edit, &out));
        out_data = qwi_buffer_data(out, &out_size);
        CHECK(out_size == size && memcmp(out_data, bytes, size) == 0);
        qwi_buffer_release(out);
        qwi_pixels16_edit_release(edit);
        qwi_pixels16_release(&img);
        qwi_buffer_release(orig_png);
    }

    /* ---- metadata/colour ------------------------------------------------- */
    {
        size_t size = 0;
        uint8_t *fixture = read_fixture("precision/valid-rgb8-hdr.png", &size);
        QwiMetadata *meta = NULL;
        QwiMetadataInfo info;
        QwiBuffer *icc = NULL;
        QwiBuffer *embedded = NULL;
        uint32_t removed = 0;
        size_t i;
        CHECK(fixture != NULL);
        if (fixture == NULL) return 1;
        CHECK_OK(qwi_metadata_open(context, fixture, size, &meta));
        CHECK_OK(qwi_metadata_info(meta, &info));
        CHECK(info.width == 2 && info.height == 2 && info.bit_depth == 8 &&
              info.color_type == 2);
        CHECK(info.has_gama && info.gama == 45455u && info.has_iccp &&
              info.iccp_profile_size == 128u && info.has_mdcv && info.has_clli &&
              info.has_cicp);
        CHECK_OK(qwi_metadata_icc_profile(meta, &icc));
        {
            size_t icc_size = 0;
            const uint8_t *icc_data = qwi_buffer_data(icc, &icc_size);
            CHECK(icc_data != NULL && icc_size == 128u);
        }
        qwi_buffer_release(icc);
        /* Unauthorized removal is rejected and the handle is unchanged. */
        CHECK_STATUS(qwi_metadata_remove(meta, QWI_METADATA_BIT(QWI_METADATA_ICCP),
                                         0u, &removed),
                     QWI_E_INVALID_ARGUMENT);
        CHECK_OK(qwi_metadata_info(meta, &info));
        CHECK(info.has_iccp);
        CHECK_OK(qwi_metadata_remove(meta, QWI_METADATA_BIT(QWI_METADATA_ICCP),
                                     QWI_METADATA_BIT(QWI_METADATA_ICCP), &removed));
        CHECK(removed == QWI_METADATA_BIT(QWI_METADATA_ICCP));
        /* The RGB sBIT is incompatible with an RGBA target: remove it with
         * explicit authorization before embedding. */
        CHECK_OK(qwi_metadata_remove(meta, QWI_METADATA_BIT(QWI_METADATA_SBIT),
                                     QWI_METADATA_BIT(QWI_METADATA_SBIT), &removed));
        CHECK(removed == QWI_METADATA_BIT(QWI_METADATA_SBIT));
        CHECK_OK(qwi_metadata_info(meta, &info));
        CHECK(!info.has_iccp && !info.has_sbit && info.has_gama);
        /* Embed into a metadata-free 2x2 RGBA PNG produced by the SDK. */
        {
            uint8_t rgba[2 * 2 * 4];
            QwiProject *pj = NULL;
            QwiSnapshot *sn = NULL;
            QwiBuffer *plain = NULL;
            const uint8_t *pd = NULL;
            size_t psize = 0;
            QwiMetadata *meta2 = NULL;
            QwiMetadataInfo info2;
            for (i = 0; i < sizeof(rgba); ++i) rgba[i] = (uint8_t)(i * 11u + 5u);
            CHECK_OK(qwi_from_rgba(context, 2, 2, rgba, sizeof(rgba), &pj));
            CHECK_OK(qwi_snapshot(pj, &sn));
            CHECK_OK(qwi_encode(sn, QWI_OUTPUT_PNG, &plain));
            pd = qwi_buffer_data(plain, &psize);
            CHECK(pd != NULL && psize > 0);
            /* Embed without the explicit unsafe-copy flag is rejected. */
            CHECK_STATUS(qwi_metadata_embed(context, pd, psize, meta, 0u, &embedded),
                         QWI_E_INVALID_ARGUMENT);
            CHECK_OK(qwi_metadata_embed(context, pd, psize, meta,
                                        QWI_METADATA_EMBED_COPY_UNSAFE_CHUNKS,
                                        &embedded));
            {
                const uint8_t *d;
                size_t dsize = 0;
                d = qwi_buffer_data(embedded, &dsize);
                CHECK(d != NULL && dsize > psize);
                CHECK_OK(qwi_metadata_open(context, d, dsize, &meta2));
                CHECK_OK(qwi_metadata_info(meta2, &info2));
                CHECK(!info2.has_iccp && !info2.has_sbit && info2.has_gama &&
                      info2.has_mdcv);
                qwi_metadata_release(meta2);
            }
            qwi_buffer_release(embedded);
            embedded = NULL;
            qwi_buffer_release(plain);
            qwi_snapshot_release(sn);
            qwi_project_release(pj);
        }
        qwi_metadata_release(meta);
        free(fixture);
        {
            size_t csize = 0;
            uint8_t *bad = read_fixture("precision/corrupt-iccp-crc.png", &csize);
            QwiMetadata *bad_meta = NULL;
            CHECK(bad != NULL);
            if (bad != NULL) {
                CHECK_STATUS(qwi_metadata_open(context, bad, csize, &bad_meta),
                             QWI_E_CORRUPT);
                CHECK(bad_meta == NULL);
                free(bad);
            }
        }
    }

    /* ---- APNG write ------------------------------------------------------ */
    {
        uint8_t f0[2 * 2 * 4], f1[1 * 1 * 4];
        QwiApngFrame frames[2];
        QwiApngSpec spec;
        QwiBuffer *apng = NULL;
        const uint8_t *d = NULL;
        size_t dsize = 0;
        size_t i;
        size_t actl;
        for (i = 0; i < sizeof(f0); ++i) f0[i] = (uint8_t)(i * 9u + 2u);
        for (i = 0; i < sizeof(f1); ++i) f1[i] = (uint8_t)(190u - i * 7u);
        memset(&spec, 0, sizeof(spec));
        memset(frames, 0, sizeof(frames));
        frames[0].width = 2; frames[0].height = 2;
        frames[0].delay_num = 1; frames[0].delay_den = 10;
        frames[0].samples = f0; frames[0].samples_size = sizeof(f0);
        frames[1].width = 1; frames[1].height = 1;
        frames[1].x_offset = 1; frames[1].y_offset = 1;
        frames[1].delay_num = 2; frames[1].delay_den = 10;
        frames[1].dispose_op = 1;
        frames[1].samples = f1; frames[1].samples_size = sizeof(f1);
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.width = 2; spec.height = 2; spec.loop_count = 3;
        spec.color_type = 6; spec.bit_depth = 8;
        spec.default_image_in_animation = 1;
        spec.frames = frames; spec.frame_count = 2;
        CHECK_OK(qwi_apng_encode(context, &spec, &apng));
        d = qwi_buffer_data(apng, &dsize);
        CHECK(d != NULL && dsize > 8 && d[0] == 137 && d[1] == 80);
        actl = find_chunk(d, dsize, "acTL");
        CHECK(actl != 0 && be32(d + actl) == 2u && be32(d + actl + 4u) == 3u);
        CHECK(find_chunk(d, dsize, "fcTL") != 0);
        CHECK(find_chunk(d, dsize, "fdAT") != 0);
        qwi_buffer_release(apng);
        apng = NULL;

        /* 16-bit RGB APNG. */
        {
            uint16_t g0[2 * 2 * 3], g1[3] = {1000u, 2000u, 3000u};
            QwiApngFrame f16[2];
            memset(f16, 0, sizeof(f16));
            for (i = 0; i < 2 * 2 * 3; ++i) g0[i] = (uint16_t)(i * 500u + 1u);
            f16[0].width = 2; f16[0].height = 2; f16[0].delay_num = 1;
            f16[0].delay_den = 10; f16[0].samples = g0;
            f16[0].samples_size = sizeof(g0);
            f16[1].width = 1; f16[1].height = 1; f16[1].delay_num = 1;
            f16[1].delay_den = 10; f16[1].samples = g1;
            f16[1].samples_size = sizeof(g1);
            spec.color_type = 2; spec.bit_depth = 16;
            spec.frames = f16;
            CHECK_OK(qwi_apng_encode(context, &spec, &apng));
            d = qwi_buffer_data(apng, &dsize);
            CHECK(d != NULL && d[24] == 16 && find_chunk(d, dsize, "acTL") != 0 &&
                  find_chunk(d, dsize, "fdAT") != 0);
            qwi_buffer_release(apng);
        }
        /* Invalid bit depth is rejected. */
        spec.bit_depth = 4;
        spec.frames = frames;
        CHECK_STATUS(qwi_apng_encode(context, &spec, &apng),
                     QWI_E_INVALID_ARGUMENT);
        CHECK(apng == NULL);
    }

    qwi_context_release(context);
    TEST_MAIN_REPORT("qwi_precision_test");
}
