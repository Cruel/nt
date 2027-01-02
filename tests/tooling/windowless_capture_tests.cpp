#include "noveltea/engine.hpp"
#include "noveltea/engine_tooling.hpp"
#include "noveltea/platform.hpp"

#include <png.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace noveltea;

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

struct TemporaryDirectory {
    fs::path path;
    TemporaryDirectory()
    {
        std::error_code error;
        path = fs::temp_directory_path(error) /
               ("noveltea-windowless-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(!error, "Cannot resolve temporary directory");
        require(fs::create_directory(path, error) && !error, "Cannot create temporary directory");
    }
    ~TemporaryDirectory()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

std::vector<unsigned char> capture(Engine& engine, std::uint32_t width, std::uint32_t height)
{
    const auto request = EngineTooling::request_memory_capture(
        engine,
        {.sizing_mode = ToolingScreenshotSizingMode::Exact, .width = width, .height = height});
    require(request.has_value(), "Memory capture request rejected");
    require(!EngineTooling::request_memory_capture(engine), "Concurrent capture was accepted");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < deadline) {
        require(engine.tick(), "Engine tick failed");
        auto result = EngineTooling::poll_memory_capture(engine, *request);
        if (result.state == ToolingCaptureState::Pending) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        require(result.state == ToolingCaptureState::Completed, "Memory capture failed");
        require(result.width == width && result.height == height, "Capture dimensions mismatch");
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        require(png_image_begin_read_from_memory(&image, result.png_bytes.data(),
                                                 result.png_bytes.size()) != 0,
                "Invalid PNG");
        image.format = PNG_FORMAT_RGBA;
        std::vector<unsigned char> pixels(PNG_IMAGE_SIZE(image));
        const bool decoded = png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr);
        require(decoded && image.width == width && image.height == height, "PNG decode failed");
        png_image_free(&image);
        return pixels;
    }
    require(false, "Memory capture timed out");
    return {};
}
} // namespace

int main(int argc, char** argv)
{
    require(argc == 2, "Expected system asset root");
    require(!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY"),
            "Windowless witness must not have a display");
    TemporaryDirectory directory;
    const auto project = directory.path / "project";
    std::error_code error;
    require(fs::create_directory(project, error) && !error, "Cannot create project directory");
    std::ofstream(project / "witness.rml") << R"(<rml><head><style>
body { margin: 0; width: 100%; height: 100%; background-color: #2864b4; }
div { position: absolute; top: 0; left: 0; width: 50%; height: 50%; background-color: #e02040; }
</style></head><body><div></div></body></rml>)";
    Engine engine;
    require(EngineTooling::initialize(
                engine, {.width = 320, .height = 180, .vsync = false, .windowless = true},
                {.system_asset_root = argv[1],
                 .project_asset_root = project,
                 .cache_asset_root = directory.path / "cache",
                 .enable_audio = false},
                {.fixed_delta_seconds = 1.0 / 60.0, .runtime_ui_document = "project:/witness.rml"}),
            "Windowless Engine initialization failed");
    const auto identity = EngineTooling::renderer_identity(engine);
    std::cout << "Renderer: " << identity.backend << " / " << identity.device.vendor << " / "
              << identity.device.device << " / " << identity.device.acceleration << '\n';
    require(identity.backend == "opengl", "Expected OpenGL renderer");
    require(identity.device.acceleration == "software", "Expected software acceleration");
    const auto canceled = EngineTooling::request_memory_capture(engine);
    require(canceled.has_value(), "Cannot request cancellation witness");
    EngineTooling::cancel_memory_capture(engine, *canceled);
    require(EngineTooling::poll_memory_capture(engine, *canceled).state ==
                ToolingCaptureState::Canceled,
            "Cancellation was not terminal");
    const auto first = capture(engine, 320, 180);
    const auto pixel = [&](unsigned x, unsigned y, unsigned r, unsigned g, unsigned b) {
        const auto offset = (y * 320 + x) * 4;
        return first[offset] == r && first[offset + 1] == g && first[offset + 2] == b &&
               first[offset + 3] == 255;
    };
    require(pixel(40, 30, 224, 32, 64) && pixel(280, 150, 40, 100, 180),
            "Incorrect windowless RmlUi pixels or orientation");
    require(capture(engine, 320, 180) == first, "Repeated capture pixel drift");
    const auto small = capture(engine, 160, 90);
    require(small.size() == 160 * 90 * 4, "Resized capture mismatch");

    // Exercise multi-slot pipelined readback, fast Sub-filtered PNG encoding, and
    // readback pumping without submitting redundant 3D scene frames.
    std::vector<std::uint64_t> pipelined;
    for (int i = 0; i < 4; ++i) {
        std::optional<std::uint64_t> id;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (!id && std::chrono::steady_clock::now() < deadline) {
            id = EngineTooling::request_memory_capture(
                engine, {.sizing_mode = ToolingScreenshotSizingMode::Exact,
                         .width = 320,
                         .height = 180,
                         .png_compression_level = 1,
                         .png_filter = ToolingScreenshotPngFilter::Sub,
                         .allow_concurrent = true});
            if (!id) {
                require(EngineTooling::has_pending_capture_readback(engine),
                        "Pipelined capture rejected without pending readback");
                require(EngineTooling::pump_capture_readback(engine), "Readback pump failed");
            }
        }
        require(id.has_value(), "Pipelined capture request timed out");
        pipelined.push_back(*id);
        require(engine.tick(), "Pipelined capture tick failed");
    }
    const auto drain_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    for (const auto id : pipelined) {
        ToolingCaptureResult result;
        while (std::chrono::steady_clock::now() < drain_deadline) {
            result = EngineTooling::poll_memory_capture(engine, id);
            if (result.state != ToolingCaptureState::Pending)
                break;
            require(EngineTooling::pump_capture_readback(engine), "Drain readback pump failed");
            if (!EngineTooling::has_pending_capture_readback(engine))
                std::this_thread::sleep_for(std::chrono::microseconds(250));
        }
        require(result.state == ToolingCaptureState::Completed, "Pipelined capture did not finish");
        require(result.width == 320 && result.height == 180, "Pipelined dimensions mismatch");
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        require(png_image_begin_read_from_memory(&image, result.png_bytes.data(),
                                                 result.png_bytes.size()) != 0,
                "Invalid pipelined PNG");
        image.format = PNG_FORMAT_RGBA;
        std::vector<unsigned char> pixels(PNG_IMAGE_SIZE(image));
        const bool decoded = png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr);
        require(decoded && pixels == first, "Pipelined capture pixels drifted");
        png_image_free(&image);
    }

    // Exercise raw RGBA8 readback normalization (skipping PNG encoding).
    const auto raw_id = EngineTooling::request_memory_capture(
        engine, {.sizing_mode = ToolingScreenshotSizingMode::Exact,
                 .width = 320,
                 .height = 180,
                 .format = ToolingScreenshotFormat::RawRgba8,
                 .allow_concurrent = true});
    require(raw_id.has_value(), "Raw RGBA8 capture request rejected");
    require(engine.tick(), "Raw RGBA8 capture tick failed");
    const auto raw_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    ToolingCaptureResult raw_result;
    while (std::chrono::steady_clock::now() < raw_deadline) {
        raw_result = EngineTooling::poll_memory_capture(engine, *raw_id);
        if (raw_result.state != ToolingCaptureState::Pending)
            break;
        require(EngineTooling::pump_capture_readback(engine), "Raw RGBA8 readback pump failed");
    }
    require(raw_result.state == ToolingCaptureState::Completed, "Raw RGBA8 capture did not finish");
    require(raw_result.png_bytes.empty() && raw_result.raw_rgba_bytes == first,
            "Raw RGBA8 capture pixels drifted");

    engine.shutdown();
    std::cout << "Windowless capture certification passed.\n";
    return 0;
}
