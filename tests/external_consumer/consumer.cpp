// External C++17 consumer of the installed Quirewise Image SDK.
//
// Proves that <quirewise/image_sdk/qwi.h> is a clean C++ header (extern "C",
// alignof-based layout gate, no C-only constructs leaking), that the exported
// Quirewise::ImageSdk target links from C++, and that the core edit/save/open
// loop behaves through the same public ABI as the C consumer.
#include <quirewise/image_sdk/qwi.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "browse_checks.h"

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line)
{
    if (!condition) {
        std::fprintf(stderr, "external_cpp FAIL %s:%d: %s\n", __FILE__, line, expression);
        failures++;
    }
}

#define CHECK(expression) check((expression), #expression, __LINE__)

const std::vector<std::uint8_t> kOriginal = { 255, 0, 0, 255, 255, 0, 0, 255 };
const std::vector<std::uint8_t> kEdited = { 77, 77, 77, 255, 255, 0, 0, 255 };

bool render_equals(const QwiSnapshot* snapshot, const std::vector<std::uint8_t>& expected)
{
    QwiBuffer* buffer = nullptr;
    QwiBufferInfo info{};

    if (qwi_render(snapshot, &buffer) != QWI_OK) {
        return false;
    }
    bool ok = qwi_buffer_info(buffer, &info) == QWI_OK && info.format == QWI_BUFFER_RGBA8 &&
              info.size == expected.size();
    if (ok) {
        std::size_t size = 0u;
        const std::uint8_t* data = qwi_buffer_data(buffer, &size);
        ok = data != nullptr && size == expected.size() &&
             std::memcmp(data, expected.data(), expected.size()) == 0;
    }
    qwi_buffer_release(buffer);
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    QwiAbiCheck expected = QWI_ABI_CHECK_INIT;
    QwiAbiInfo abi{};
    CHECK(qwi_abi_check(&expected, &abi) == QWI_OK);
    CHECK(abi.abi_version == 1u);
    CHECK(std::strcmp(abi.library_id, "quirewise_image_sdk") == 0);

    QwiContext* context = nullptr;
    CHECK(qwi_context_create(nullptr, &context) == QWI_OK && context != nullptr);
    if (context == nullptr) {
        return 1;
    }

    const std::uint8_t red[4] = { 255u, 0u, 0u, 255u };
    QwiProject* project = nullptr;
    CHECK(qwi_from_rgba(context, 1u, 1u, red, sizeof(red), &project) == QWI_OK);
    CHECK(project != nullptr);
    if (project == nullptr) {
        qwi_context_release(context);
        return 1;
    }

    QwiSnapshot* shared = nullptr;
    QwiSnapshot* edited = nullptr;
    QwiSnapshot* undone = nullptr;
    QwiProject* reopened = nullptr;
    QwiSnapshot* reopened_snapshot = nullptr;
    QwiBuffer* ir = nullptr;

    CHECK(qwi_duplicate(project, "first", 1, 0, nullptr) == QWI_OK);
    CHECK(qwi_snapshot(project, &shared) == QWI_OK);
    CHECK(render_equals(shared, kOriginal));

    CHECK(qwi_apply(project, "first", QWI_OPERATION_GRAYSCALE) == QWI_OK);
    CHECK(qwi_snapshot(project, &edited) == QWI_OK);
    CHECK(render_equals(edited, kEdited));
    CHECK(render_equals(shared, kOriginal)); // old snapshot is immutable

    // Save as QWIR text, reopen from the returned bytes, check sharing and pixels.
    CHECK(qwi_save_ir(edited, QWI_IR_TEXT, &ir) == QWI_OK && ir != nullptr);
    {
        std::size_t ir_size = 0u;
        const std::uint8_t* bytes = qwi_buffer_data(ir, &ir_size);
        CHECK(bytes != nullptr && ir_size > 0u);
        CHECK(qwi_open_ir(context, bytes, ir_size, QWI_IR_TEXT, &reopened) == QWI_OK);
    }
    qwi_buffer_release(ir);
    CHECK(reopened != nullptr);
    if (reopened != nullptr) {
        QwiInstanceInfo instances[2];
        std::size_t count = 0u;

        CHECK(qwi_snapshot(reopened, &reopened_snapshot) == QWI_OK);
        CHECK(qwi_list_instances(reopened_snapshot, instances, 2u, &count) == QWI_OK);
        CHECK(count == 2u);
        CHECK(std::strcmp(instances[0].id, "first") == 0);
        CHECK(std::strcmp(instances[1].id, "second") == 0);
        CHECK(std::strcmp(instances[0].resource, instances[1].resource) != 0);
        CHECK(std::strcmp(instances[1].resource, "source") == 0);
        CHECK(instances[1].x == 1 && instances[1].y == 0 && instances[1].order == 1);
        CHECK(render_equals(reopened_snapshot, kEdited));
    }

    // PNG encode -> openBytes flattens the two placements but keeps the pixels.
    {
        QwiBuffer* png = nullptr;
        QwiProject* flat = nullptr;
        QwiSnapshot* flat_snapshot = nullptr;

        CHECK(qwi_encode(edited, QWI_OUTPUT_PNG, &png) == QWI_OK && png != nullptr);
        if (png != nullptr) {
            std::size_t png_size = 0u;
            const std::uint8_t* bytes = qwi_buffer_data(png, &png_size);
            CHECK(bytes != nullptr && png_size > 33u);
            CHECK(qwi_open_bytes(context, bytes, png_size, &flat) == QWI_OK);
            qwi_buffer_release(png);
        }
        CHECK(flat != nullptr);
        if (flat != nullptr) {
            CHECK(qwi_snapshot(flat, &flat_snapshot) == QWI_OK);
            CHECK(render_equals(flat_snapshot, kEdited));
            qwi_snapshot_release(flat_snapshot);
            qwi_project_release(flat);
        }
    }

    // Undo restores the shared resource binding; the edited snapshot is unchanged.
    CHECK(qwi_undo(project) == QWI_OK);
    CHECK(qwi_snapshot(project, &undone) == QWI_OK);
    CHECK(render_equals(undone, kOriginal));
    CHECK(render_equals(edited, kEdited));
    {
        QwiInstanceInfo instances[2];
        std::size_t count = 0u;
        CHECK(qwi_list_instances(undone, instances, 2u, &count) == QWI_OK);
        CHECK(count == 2u);
        CHECK(std::strcmp(instances[0].resource, instances[1].resource) == 0);
    }

    qwi_snapshot_release(reopened_snapshot);
    qwi_project_release(reopened);
    qwi_snapshot_release(undone);

    // M3: diagnostics, rotate/scale and opaque-only JPEG export round trip.
    {
        QwiSnapshotDiagnostics info{};
        QwiEncodeDiagnostics enc{};
        QwiSnapshot* transformed = nullptr;
        QwiBuffer* jpeg = nullptr;

        CHECK(qwi_snapshot_diagnostics(shared, &info) == QWI_OK);
        CHECK(info.source_format == static_cast<std::uint32_t>(QWI_SOURCE_RGBA8));
        CHECK((info.flags & QWI_SNAPSHOT_INFO_OPAQUE) != 0u);
        CHECK(qwi_encode_diagnostics(QWI_OUTPUT_JPEG, &enc) == QWI_OK);
        CHECK((enc.flags & QWI_ENCODE_INFO_LOSSY) != 0u);
        CHECK(qwi_rotate(project, 1u) == QWI_OK);
        CHECK(qwi_scale(project, 2u, 1u) == QWI_OK);
        CHECK(qwi_snapshot(project, &transformed) == QWI_OK && transformed != nullptr);
        CHECK(qwi_encode(transformed, QWI_OUTPUT_JPEG, &jpeg) == QWI_OK && jpeg != nullptr);
        if (jpeg != nullptr) {
            std::size_t jpeg_size = 0u;
            const std::uint8_t* bytes = qwi_buffer_data(jpeg, &jpeg_size);
            CHECK(bytes != nullptr && jpeg_size > 100u);
            QwiProject* jp = nullptr;
            CHECK(qwi_open_bytes(context, bytes, jpeg_size, &jp) == QWI_OK);
            if (jp != nullptr) {
                QwiSnapshot* js = nullptr;
                CHECK(qwi_snapshot(jp, &js) == QWI_OK);
                CHECK(qwi_snapshot_diagnostics(js, &info) == QWI_OK);
                CHECK(info.source_format == static_cast<std::uint32_t>(QWI_SOURCE_JPEG));
                CHECK((info.flags & QWI_SNAPSHOT_INFO_OPAQUE) != 0u);
                CHECK(qwi_snapshot_diagnostics(shared, &info) == QWI_OK);
                CHECK(info.source_format == static_cast<std::uint32_t>(QWI_SOURCE_RGBA8));
                qwi_snapshot_release(js);
                qwi_project_release(jp);
            }
            qwi_buffer_release(jpeg);
        }
        qwi_snapshot_release(transformed);
        CHECK(qwi_undo(project) == QWI_OK);
        CHECK(qwi_undo(project) == QWI_OK);
    }

    qwi_snapshot_release(edited);
    qwi_snapshot_release(shared);
    qwi_project_release(project);
    qwi_context_release(context);

    if (argc > 1) {
        failures += qwi_consumer_browse_checks(argv[1]);
        failures += qwi_consumer_view_checks(argv[1]);
        failures += qwi_consumer_timeline_checks(argv[1]);
    } else {
        std::printf("external C++ consumer: browse corpus checks skipped (pass the corpus directory as argv[1])\n");
    }

    if (failures != 0) {
        std::fprintf(stderr, "external C++ consumer: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("external C++ consumer: OK (ABI %u, identity %s, version %s)\n", abi.abi_version,
                abi.library_id, abi.version_string);
    return 0;
}
