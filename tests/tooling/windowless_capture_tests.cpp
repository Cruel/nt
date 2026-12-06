#include "noveltea/engine.hpp"
#include "noveltea/engine_tooling.hpp"
#include "noveltea/platform.hpp"

#include <png.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace noveltea;

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

struct TemporaryDirectory {
    fs::path path = fs::temp_directory_path() /
                    ("noveltea-windowless-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TemporaryDirectory() { fs::create_directory(path); }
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
    throw std::runtime_error("Memory capture timed out");
}
} // namespace

int main(int argc, char** argv)
{
    try {
        require(argc == 2, "Expected system asset root");
        require(!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY"),
                "Windowless witness must not have a display");
        TemporaryDirectory directory;
        const auto project = directory.path / "project";
        fs::create_directory(project);
        std::ofstream(project / "witness.rml") << R"(<rml><head><style>
body { margin: 0; width: 100%; height: 100%; background-color: #2864b4; }
div { position: absolute; top: 0; left: 0; width: 50%; height: 50%; background-color: #e02040; }
</style></head><body><div></div></body></rml>)";
        Engine engine;
        require(
            EngineTooling::initialize(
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
        engine.shutdown();
        std::cout << "Windowless capture certification passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
