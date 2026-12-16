#include "tooling_native_c.h"

#include <noveltea/core/fingerprint.hpp>
#include <noveltea/core/input_region_mask.hpp>
#include <bimg/decode.h>
#include <bimg/encode.h>
#include <bx/allocator.h>
#include <bx/readerwriter.h>

#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;

std::string filesystem_path_to_utf8(const std::filesystem::path& path)
{
    const auto encoded = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size());
}

std::filesystem::path filesystem_path_from_utf8(std::string_view value)
{
#if defined(_WIN32)
    if (value.empty())
        return {};
    const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                             static_cast<int>(value.size()), nullptr, 0);
    if (required <= 0)
        return {};
    std::wstring wide(static_cast<std::size_t>(required), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                            static_cast<int>(value.size()), wide.data(), required);
    if (written != required)
        return {};
    return std::filesystem::path(std::move(wide));
#else
    return std::filesystem::path(value);
#endif
}

class VectorWriter final : public bx::WriterI {
public:
    int32_t write(const void* data, int32_t size, bx::Error*) override
    {
        if (size <= 0)
            return 0;
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        value.insert(value.end(), bytes, bytes + size);
        return size;
    }

    std::vector<std::uint8_t> value;
};

struct DecodedImage {
    bx::DefaultAllocator allocator;
    bimg::ImageContainer* container{nullptr};
    bimg::ImageMip mip{};

    ~DecodedImage()
    {
        if (container != nullptr)
            bimg::imageFree(container);
    }

    DecodedImage() = default;
    DecodedImage(const DecodedImage&) = delete;
    DecodedImage& operator=(const DecodedImage&) = delete;
};

std::optional<std::vector<std::uint8_t>> read_bytes(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input)
        return std::nullopt;
    const auto length = input.tellg();
    if (length <= 0 ||
        static_cast<std::uint64_t>(length) > std::numeric_limits<std::uint32_t>::max())
        return std::nullopt;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!input)
        return std::nullopt;
    return bytes;
}

bool decode_image_bytes(std::span<const std::uint8_t> bytes, std::string_view source,
                        DecodedImage& decoded, std::string& error,
                        std::string_view expected_revision, bool* revision_verified)
{
    if (bytes.empty() || bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
        error = "Cannot read image source '" + std::string(source) + "'.";
        return false;
    }
    if (!expected_revision.empty() &&
        noveltea::core::xxh3_128_revision(std::as_bytes(bytes)) != expected_revision) {
        error = "Image source changed after admission.";
        return false;
    }
    if (revision_verified)
        *revision_verified = !expected_revision.empty();
    decoded.container =
        bimg::imageParse(&decoded.allocator, bytes.data(), static_cast<std::uint32_t>(bytes.size()),
                         bimg::TextureFormat::RGBA8);
    if (decoded.container == nullptr || decoded.container->m_numLayers != 1 ||
        bimg::imageGetNumSlices(*decoded.container) != 1 || decoded.container->m_width == 0 ||
        decoded.container->m_height == 0 ||
        !bimg::imageGetRawData(*decoded.container, 0, 0, decoded.container->m_data,
                               decoded.container->m_size, decoded.mip) ||
        decoded.mip.m_format != bimg::TextureFormat::RGBA8) {
        error = "bimg cannot decode image source '" + std::string(source) + "' as RGBA8.";
        return false;
    }
    return true;
}

bool decode_image(const std::filesystem::path& path, DecodedImage& decoded, std::string& error,
                  std::string_view expected_revision = {}, bool* revision_verified = nullptr)
{
    const auto bytes = read_bytes(path);
    if (!bytes) {
        error = "Cannot read image source '" + filesystem_path_to_utf8(path) + "'.";
        return false;
    }
    return decode_image_bytes(*bytes, filesystem_path_to_utf8(path), decoded, error,
                              expected_revision, revision_verified);
}

std::uint8_t exif_orientation(bimg::Orientation::Enum orientation)
{
    switch (orientation) {
    case bimg::Orientation::R0:
        return 1;
    case bimg::Orientation::HFlip:
        return 2;
    case bimg::Orientation::R180:
        return 3;
    case bimg::Orientation::VFlip:
        return 4;
    case bimg::Orientation::HFlipR270:
        return 5;
    case bimg::Orientation::R90:
        return 6;
    case bimg::Orientation::HFlipR90:
        return 7;
    case bimg::Orientation::R270:
        return 8;
    }
    return 1;
}

Json inspect_image(const Json& request, const std::string_view* overlay = nullptr)
{
    const auto source = json_access::value_or(request, "sourcePath", std::string{});
    if (source.empty())
        return Json::object({{"ok", false}, {"error", "Image inspection requires sourcePath."}});
    DecodedImage decoded;
    std::string error;
    const auto expected_revision =
        json_access::value_or(request, "expectedSourceRevision", std::string{});
    const bool inspect_mask = json_access::value_or(request, "inspectDropMask", false);
    bool revision_verified = false;
    const bool decoded_ok =
        overlay
            ? decode_image_bytes(std::span(reinterpret_cast<const std::uint8_t*>(overlay->data()),
                                           overlay->size()),
                                 source, decoded, error, expected_revision, &revision_verified)
            : decode_image(filesystem_path_from_utf8(source), decoded, error, expected_revision,
                           &revision_verified);
    if (!decoded_ok) {
        Json failure = Json::object({{"ok", false}, {"error", std::move(error)}});
        if (inspect_mask && revision_verified)
            failure["deterministicFailure"] = true;
        return failure;
    }

    const auto width = static_cast<std::uint32_t>(decoded.mip.m_width);
    const auto height = static_cast<std::uint32_t>(decoded.mip.m_height);
    const auto* pixels = static_cast<const std::uint8_t*>(decoded.mip.m_data);
    std::uint32_t left = width;
    std::uint32_t top = height;
    std::uint32_t right = 0;
    std::uint32_t bottom = 0;
    bool visible = false;
    bool opaque = true, positive_alpha = false, positive_luminance = false;
    if (inspect_mask && (width > UINT16_MAX || height > UINT16_MAX ||
                         std::uint64_t{width} * height * 4 != decoded.mip.m_size))
        return Json::object({{"ok", false},
                             {"error", "Drop mask has unsupported dimensions or raster data."},
                             {"deterministicFailure", revision_verified}});
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto* rgba = pixels + (static_cast<std::size_t>(y) * width + x) * 4u;
            if (inspect_mask) {
                opaque = opaque && rgba[3] == 255;
                positive_alpha = positive_alpha || rgba[3] != 0;
                positive_luminance = positive_luminance ||
                                     noveltea::core::mask_luminance(rgba[0], rgba[1], rgba[2]) != 0;
            }
            if (rgba[3] <= 8u)
                continue;
            visible = true;
            left = std::min(left, x);
            top = std::min(top, y);
            right = std::max(right, x);
            bottom = std::max(bottom, y);
        }
    }
    Json response =
        Json::object({{"ok", true},
                      {"width", width},
                      {"height", height},
                      {"hasAlpha", decoded.container->m_hasAlpha},
                      {"orientation", exif_orientation(decoded.container->m_orientation)},
                      {"space", "srgb"}});
    if (visible)
        response["alphaBounds"] =
            Json::object({{"left", left}, {"top", top}, {"right", right}, {"bottom", bottom}});
    if (inspect_mask)
        response["hasRegionCoverage"] = opaque ? positive_luminance : positive_alpha;
    return response;
}

std::uint8_t sample(const std::uint8_t* pixels, std::uint32_t width, std::uint32_t height, float x,
                    float y, std::uint32_t channel)
{
    const float clamped_x = std::clamp(x, 0.0f, static_cast<float>(width - 1));
    const float clamped_y = std::clamp(y, 0.0f, static_cast<float>(height - 1));
    const auto x0 = static_cast<std::uint32_t>(std::floor(clamped_x));
    const auto y0 = static_cast<std::uint32_t>(std::floor(clamped_y));
    const auto x1 = std::min(x0 + 1, width - 1);
    const auto y1 = std::min(y0 + 1, height - 1);
    const float tx = clamped_x - static_cast<float>(x0);
    const float ty = clamped_y - static_cast<float>(y0);
    const auto at = [&](std::uint32_t px, std::uint32_t py) {
        return static_cast<float>(
            pixels[(static_cast<std::size_t>(py) * width + px) * 4u + channel]);
    };
    const float top_value = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * tx;
    const float bottom_value = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * tx;
    return static_cast<std::uint8_t>(
        std::clamp(std::lround(top_value + (bottom_value - top_value) * ty), 0l, 255l));
}

Json resize_image(const Json& request)
{
    const auto source = json_access::value_or(request, "sourcePath", std::string{});
    const auto output = json_access::value_or(request, "outputPath", std::string{});
    const auto size = json_access::value_or(request, "size", 0u);
    if (source.empty() || output.empty() || size == 0 || size > 4096)
        return Json::object(
            {{"ok", false},
             {"error", "Image resize requires sourcePath, outputPath, and a size up to 4096."}});
    DecodedImage decoded;
    std::string error;
    if (!decode_image(filesystem_path_from_utf8(source), decoded, error))
        return Json::object({{"ok", false}, {"error", std::move(error)}});

    const auto source_width = static_cast<std::uint32_t>(decoded.mip.m_width);
    const auto source_height = static_cast<std::uint32_t>(decoded.mip.m_height);
    const float scale = std::min(static_cast<float>(size) / static_cast<float>(source_width),
                                 static_cast<float>(size) / static_cast<float>(source_height));
    const auto width = std::max(1u, static_cast<std::uint32_t>(std::lround(source_width * scale)));
    const auto height =
        std::max(1u, static_cast<std::uint32_t>(std::lround(source_height * scale)));
    const auto offset_x = (size - width) / 2u;
    const auto offset_y = (size - height) / 2u;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * 4u, 0u);
    const auto* source_pixels = static_cast<const std::uint8_t*>(decoded.mip.m_data);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const float source_x = (static_cast<float>(x) + 0.5f) / scale - 0.5f;
            const float source_y = (static_cast<float>(y) + 0.5f) / scale - 0.5f;
            const auto destination =
                (static_cast<std::size_t>(y + offset_y) * size + x + offset_x) * 4u;
            for (std::uint32_t channel = 0; channel < 4; ++channel)
                pixels[destination + channel] =
                    sample(source_pixels, source_width, source_height, source_x, source_y, channel);
        }
    }

    const std::filesystem::path output_path = filesystem_path_from_utf8(output);
    std::error_code filesystem_error;
    if (output_path.has_parent_path())
        std::filesystem::create_directories(output_path.parent_path(), filesystem_error);
    if (filesystem_error)
        return Json::object(
            {{"ok", false},
             {"error", "Cannot create image output directory: " + filesystem_error.message()}});
    VectorWriter writer;
    bx::Error write_error;
    const auto written = bimg::imageWritePng(&writer, size, size, size * 4u, pixels.data(),
                                             bimg::TextureFormat::RGBA8, false, &write_error);
    if (!write_error.isOk() || written <= 0)
        return Json::object(
            {{"ok", false}, {"error", "bimg failed to encode PNG output '" + output + "'."}});
    std::ofstream output_file(output_path, std::ios::binary | std::ios::trunc);
    if (!output_file)
        return Json::object({{"ok", false}, {"error", "Cannot open PNG output '" + output + "'."}});
    output_file.write(reinterpret_cast<const char*>(writer.value.data()),
                      static_cast<std::streamsize>(writer.value.size()));
    if (!output_file)
        return Json::object(
            {{"ok", false}, {"error", "Cannot write PNG output '" + output + "'."}});
    return Json::object({{"ok", true}});
}

std::uint64_t invoke_image(std::string_view command, const std::uint8_t* request,
                           std::uint64_t request_size, std::uint8_t* response,
                           std::uint64_t response_capacity)
{
    const auto input = request == nullptr
                           ? std::string_view{}
                           : std::string_view(reinterpret_cast<const char*>(request),
                                              static_cast<std::size_t>(request_size));
    const auto parsed = json_access::parse(input);
    Json result;
    if (!parsed || !parsed->is_object())
        result = Json::object({{"ok", false}, {"error", "Malformed image request JSON."}});
    else if (command == "inspect")
        result = inspect_image(*parsed);
    else
        result = resize_image(*parsed);
    const auto text = json_access::dump(result);
    const auto required = static_cast<std::uint64_t>(text.size());
    if (response != nullptr && response_capacity >= required)
        std::memcpy(response, text.data(), static_cast<std::size_t>(required));
    return required;
}

} // namespace

namespace noveltea::tooling {
Json inspect_model_image(std::string_view source, std::string_view bytes)
{
    return inspect_image(Json::object({{"sourcePath", source}}), &bytes);
}

Json inspect_working_drop_mask(std::string_view source, std::string_view bytes,
                               std::string_view revision)
{
    return inspect_image(Json::object({{"sourcePath", source},
                                       {"inspectDropMask", true},
                                       {"expectedSourceRevision", revision}}),
                         &bytes);
}
} // namespace noveltea::tooling

extern "C" std::uint64_t noveltea_tooling_image_inspect_json(const std::uint8_t* request,
                                                             std::uint64_t request_size,
                                                             std::uint8_t* response,
                                                             std::uint64_t response_capacity)
{
    return invoke_image("inspect", request, request_size, response, response_capacity);
}

extern "C" std::uint64_t noveltea_tooling_image_resize_png_json(const std::uint8_t* request,
                                                                std::uint64_t request_size,
                                                                std::uint8_t* response,
                                                                std::uint64_t response_capacity)
{
    return invoke_image("resize", request, request_size, response, response_capacity);
}

extern "C" std::uint64_t noveltea_tooling_file_mode_json(const std::uint8_t* request,
                                                         std::uint64_t request_size,
                                                         std::uint8_t* response,
                                                         std::uint64_t response_capacity)
{
    const auto input = request == nullptr
                           ? std::string_view{}
                           : std::string_view(reinterpret_cast<const char*>(request),
                                              static_cast<std::size_t>(request_size));
    const auto parsed = json_access::parse(input);
    Json result;
    if (!parsed || !parsed->is_object() || !parsed->contains("path") ||
        !parsed->at("path").is_string()) {
        result = Json::object({{"ok", false}, {"error", "File mode request requires path."}});
    } else {
#if defined(_WIN32)
        if (!json_access::member_as<unsigned>(*parsed, "fallback") ||
            parsed->at("fallback").as<unsigned>() > 0777u)
            result = Json::object(
                {{"ok", false}, {"error", "Windows file mode request requires fallback."}});
        else
            // Windows filesystems do not preserve the POSIX mode declared by player templates.
            result = parsed->at("fallback").as<unsigned>();
#else
        std::error_code error;
        const auto permissions =
            std::filesystem::status(filesystem_path_from_utf8(parsed->at("path").as<std::string>()),
                                    error)
                .permissions();
        if (error)
            result = Json::object(
                {{"ok", false}, {"error", "Cannot inspect file mode: " + error.message()}});
        else
            result = static_cast<unsigned>(permissions) & 0777u;
#endif
    }
    const auto text = json_access::dump(result);
    const auto required = static_cast<std::uint64_t>(text.size());
    if (response != nullptr && response_capacity >= required)
        std::memcpy(response, text.data(), static_cast<std::size_t>(required));
    return required;
}

extern "C" std::uint64_t noveltea_tooling_disk_space_json(const std::uint8_t* request,
                                                          std::uint64_t request_size,
                                                          std::uint8_t* response,
                                                          std::uint64_t response_capacity)
{
    const auto input = request == nullptr
                           ? std::string_view{}
                           : std::string_view(reinterpret_cast<const char*>(request),
                                              static_cast<std::size_t>(request_size));
    const auto parsed = json_access::parse(input);
    Json result;
    if (!parsed || !parsed->is_object() || !parsed->contains("path") ||
        !parsed->at("path").is_string()) {
        result = Json::object({{"ok", false}, {"error", "Disk-space request requires path."}});
    } else {
        std::error_code error;
        const auto info = std::filesystem::space(
            filesystem_path_from_utf8(parsed->at("path").as<std::string>()), error);
        if (error)
            result = Json::object(
                {{"ok", false},
                 {"error", "Cannot inspect available disk space: " + error.message()}});
        else
            result = info.available;
    }
    const auto text = json_access::dump(result);
    const auto required = static_cast<std::uint64_t>(text.size());
    if (response != nullptr && response_capacity >= required)
        std::memcpy(response, text.data(), static_cast<std::size_t>(required));
    return required;
}
