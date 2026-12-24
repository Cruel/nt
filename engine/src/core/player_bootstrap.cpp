#include <noveltea/core/player_bootstrap.hpp>
#include "noveltea/core/path_utf8.hpp"
#include <noveltea/core/compiled_project.hpp>
#include <noveltea/core/json_access.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <chrono>
#include <cmath>
#include <set>

#include <jsoncons/json.hpp>

#define MINIZ_NO_ZLIB_APIS
#if __has_include(<miniz/miniz.h>)
#include <miniz/miniz.h>
#else
#include <miniz.h>
#endif

namespace noveltea::core {
namespace {

using json = jsoncons::json;
constexpr std::string_view runtime_package_format = "noveltea.runtime-package";
constexpr std::array<std::string_view, 10> known_capabilities = {
    "network.client", "external-url", "clipboard.read", "clipboard.write",   "gamepad",
    "vibration",      "microphone",   "notifications",  "custom-url-scheme", "billing"};

void fail(PlayerBootstrapResult& result, PlayerBootstrapError category, std::string path,
          std::string message)
{
    result.diagnostics.push_back({category, std::move(path), std::move(message)});
}

bool exact_keys(const json& value, std::initializer_list<std::string_view> required,
                std::initializer_list<std::string_view> optional, PlayerBootstrapResult& result,
                std::string_view path)
{
    if (!value.is_object()) {
        fail(result, PlayerBootstrapError::ConfigParse, std::string(path), "expected object");
        return false;
    }
    std::set<std::string> allowed;
    for (auto key : required)
        allowed.emplace(key);
    for (auto key : optional)
        allowed.emplace(key);
    bool ok = true;
    for (auto key : required) {
        if (!value.contains(key)) {
            fail(result, PlayerBootstrapError::ConfigParse,
                 std::string(path) + "/" + std::string(key), "missing required field");
            ok = false;
        }
    }
    for (const auto& entry : value.object_range()) {
        if (!allowed.contains(std::string(entry.key()))) {
            fail(result, PlayerBootstrapError::ConfigParse,
                 std::string(path) + "/" + std::string(entry.key()), "unknown field");
            ok = false;
        }
    }
    return ok;
}

std::vector<std::byte> read_file(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    std::vector<std::byte> result;
    for (char value; file.get(value);)
        result.push_back(static_cast<std::byte>(static_cast<unsigned char>(value)));
    return result;
}

constexpr std::array<std::uint32_t, 64> sha_k = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
std::uint32_t rotr(std::uint32_t v, unsigned n) { return (v >> n) | (v << (32 - n)); }

bool verify_manifest(std::span<const std::byte> bytes, PlayerBootstrapResult& result,
                     std::span<const std::string> compiled_features)
{
    mz_zip_archive archive{};
    if (!mz_zip_reader_init_mem(&archive, bytes.data(), bytes.size(), 0)) {
        fail(result, PlayerBootstrapError::PackageContent, "/package",
             "package is not a valid ZIP archive");
        return false;
    }
    const int index = mz_zip_reader_locate_file(&archive, "manifest.json", nullptr, 0);
    if (index < 0) {
        mz_zip_reader_end(&archive);
        fail(result, PlayerBootstrapError::PackageContent, "/package/manifest.json",
             "package manifest is missing");
        return false;
    }
    size_t size = 0;
    void* data = mz_zip_reader_extract_to_heap(&archive, static_cast<mz_uint>(index), &size, 0);
    mz_zip_reader_end(&archive);
    if (!data) {
        fail(result, PlayerBootstrapError::PackageContent, "/package/manifest.json",
             "package manifest cannot be read");
        return false;
    }
    const auto parsed_manifest =
        json_access::parse(std::string_view(static_cast<const char*>(data), size));
    mz_free(data);
    const json manifest = parsed_manifest ? *parsed_manifest : json::null();
    if (!manifest.is_object() ||
        json_access::value_or(manifest, "format", std::string()) != runtime_package_format ||
        json_access::value_or(manifest, "runtime_api_version", 0) != player_runtime_api_version) {
        fail(result, PlayerBootstrapError::PackageContent, "/package/manifest.json",
             "unsupported runtime package manifest");
        return false;
    }
    if (const auto* features = json_access::member(manifest, "required_features")) {
        std::set<std::string> seen;
        if (!features->is_array() || features->empty()) {
            fail(result, PlayerBootstrapError::PackageContent, "/package/required_features",
                 "package compiled features must be a nonempty array");
            return false;
        }
        for (const auto& entry : features->array_range()) {
            const auto feature = json_access::get_or<std::string>(entry, {});
            if (feature.empty() || !seen.insert(feature).second) {
                fail(result, PlayerBootstrapError::PackageContent, "/package/required_features",
                     "package compiled features must be unique nonempty strings");
                return false;
            }
            if (std::find(compiled_features.begin(), compiled_features.end(), feature) ==
                compiled_features.end()) {
                fail(result, PlayerBootstrapError::PackageContent, "/package/required_features",
                     "player template does not support compiled feature: " + feature);
                return false;
            }
        }
    }
    return true;
}

} // namespace

std::span<const std::string> player_compiled_features() noexcept
{
    static const std::string features[] = {
        "spatial-3d",
#if NOVELTEA_ENABLE_MODEL_3D
        "model-3d",
#endif
#if NOVELTEA_ENABLE_OZZ_ANIMATION
        "model-3d-ozz",
#endif
#if NOVELTEA_ENABLE_MODEL_VRM
        "model-3d-vrm",
#endif
    };
    return features;
}

bool is_safe_player_relative_path(std::string_view path)
{
    if (path.empty() || path.front() == '/' || path.find('\\') != path.npos ||
        path.find(':') != path.npos)
        return false;
    std::size_t begin = 0;
    while (begin <= path.size()) {
        const auto end = path.find('/', begin);
        const auto part = path.substr(begin, end == path.npos ? path.size() - begin : end - begin);
        if (part.empty() || part == "." || part == "..")
            return false;
        if (end == path.npos)
            break;
        begin = end + 1;
    }
    return true;
}

std::string sha256_hex(std::span<const std::byte> input)
{
    std::vector<std::uint8_t> data;
    data.reserve(input.size() + 72);
    for (auto byte : input)
        data.push_back(std::to_integer<std::uint8_t>(byte));
    const std::uint64_t bit_size = static_cast<std::uint64_t>(data.size()) * 8;
    data.push_back(0x80);
    while (data.size() % 64 != 56)
        data.push_back(0);
    for (int shift = 56; shift >= 0; shift -= 8)
        data.push_back(static_cast<std::uint8_t>(bit_size >> shift));
    std::array<std::uint32_t, 8> h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    for (std::size_t offset = 0; offset < data.size(); offset += 64) {
        std::array<std::uint32_t, 64> w{};
        for (int i = 0; i < 16; ++i) {
            const auto p = offset + static_cast<std::size_t>(i) * 4;
            w[i] = (std::uint32_t(data[p]) << 24) | (std::uint32_t(data[p + 1]) << 16) |
                   (std::uint32_t(data[p + 2]) << 8) | data[p + 3];
        }
        for (int i = 16; i < 64; ++i) {
            const auto s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const auto s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        auto [a, b, c, d, e, f, g, hh] = h;
        for (int i = 0; i < 64; ++i) {
            const auto s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const auto ch = (e & f) ^ (~e & g);
            const auto t1 = hh + s1 + ch + sha_k[i] + w[i];
            const auto s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const auto maj = (a & b) ^ (a & c) ^ (b & c);
            const auto t2 = s0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (auto word : h)
        for (int shift = 28; shift >= 0; shift -= 4)
            out.push_back(hex[(word >> shift) & 15]);
    return out;
}

PlayerBootstrapResult parse_player_config(std::string_view text)
{
    PlayerBootstrapResult result;
    const auto parsed_root = json_access::parse(text);
    const json root = parsed_root ? *parsed_root : json::null();
    if (!exact_keys(root,
                    {"format", "formatVersion", "displayName", "applicationId", "saveNamespace",
                     "versionName", "package", "capabilities", "display", "accessibility"},
                    {"defaultLocale", "assetMemory"}, result, ""))
        return result;
    const auto format = json_access::member_as<std::string>(root, "format");
    const auto format_version = json_access::member_as<std::int64_t>(root, "formatVersion");
    const auto display_name = json_access::member_as<std::string>(root, "displayName");
    const auto application_id = json_access::member_as<std::string>(root, "applicationId");
    const auto save_namespace = json_access::member_as<std::string>(root, "saveNamespace");
    const auto version_name = json_access::member_as<std::string>(root, "versionName");
    const auto* package_it = json_access::member(root, "package");
    const auto* display_it = json_access::member(root, "display");
    const auto* accessibility_it = json_access::member(root, "accessibility");
    const auto* capabilities = json_access::member(root, "capabilities");
    if (!format || !format_version || !display_name || !application_id || !save_namespace ||
        !version_name || !package_it || !package_it->is_object() || !display_it ||
        !display_it->is_object() || !accessibility_it || !accessibility_it->is_object() ||
        !capabilities || !capabilities->is_array()) {
        fail(result, PlayerBootstrapError::ConfigParse, "",
             "player config fields have invalid types");
        return result;
    }
    if (*format != "noveltea.player-config" || *format_version != player_runtime_api_version) {
        fail(result, PlayerBootstrapError::ConfigParse, "/formatVersion",
             "unsupported player config format");
        return result;
    }
    auto& config = result.config;
    config.display_name = *display_name;
    config.application_id = *application_id;
    config.save_namespace = *save_namespace;
    config.version_name = *version_name;
    if (const auto* locale = json_access::member(root, "defaultLocale")) {
        auto parsed_locale = json_access::get<std::string>(*locale);
        if (!parsed_locale) {
            fail(result, PlayerBootstrapError::ConfigParse, "/defaultLocale", "expected string");
            return result;
        }
        config.default_locale = std::move(*parsed_locale);
    }
    const auto& package = *package_it;
    if (!exact_keys(package, {"path", "sha256"}, {}, result, "/package"))
        return result;
    const auto package_path = json_access::member_as<std::string>(package, "path");
    const auto package_sha = json_access::member_as<std::string>(package, "sha256");
    if (!package_path || !package_sha) {
        fail(result, PlayerBootstrapError::ConfigParse, "/package",
             "package fields have invalid types");
        return result;
    }
    config.package_path = *package_path;
    config.package_sha256 = *package_sha;
    const auto& display = *display_it;
    if (!exact_keys(display, {"referenceResolution", "worldRasterPolicy", "barColor"}, {}, result,
                    "/display"))
        return result;
    const auto* resolution = json_access::member(display, "referenceResolution");
    const auto raster_policy = json_access::member_as<std::string>(display, "worldRasterPolicy");
    const auto bar_color = json_access::member_as<std::string>(display, "barColor");
    if (!resolution || !resolution->is_object() || !raster_policy || !bar_color ||
        !exact_keys(*resolution, {"width", "height"}, {}, result, "/display/referenceResolution"))
        return result;
    const auto width = json_access::member_as<std::uint32_t>(*resolution, "width");
    const auto height = json_access::member_as<std::uint32_t>(*resolution, "height");
    if (!width || !height) {
        fail(result, PlayerBootstrapError::ConfigParse, "/display/referenceResolution",
             "expected unsigned dimensions");
        return result;
    }
    config.display.reference_width = *width;
    config.display.reference_height = *height;
    config.display.world_raster_policy = *raster_policy;
    config.display.bar_color = *bar_color;
    const auto& accessibility = *accessibility_it;
    if (!exact_keys(accessibility, {"uiScale", "textScale"}, {}, result, "/accessibility"))
        return result;
    const auto parse_scale_policy = [&](std::string_view name,
                                        PlayerAccessibilityScaleConfig& policy) -> bool {
        const auto* policy_it = json_access::member(accessibility, name);
        const std::string path = "/accessibility/" + std::string(name);
        if (!policy_it || !policy_it->is_object() ||
            !exact_keys(*policy_it, {"enabled", "minimum", "maximum"}, {}, result, path))
            return false;
        const auto enabled = json_access::member_as<bool>(*policy_it, "enabled");
        const auto minimum = json_access::member_as<double>(*policy_it, "minimum");
        const auto maximum = json_access::member_as<double>(*policy_it, "maximum");
        if (!enabled || !minimum || !maximum) {
            fail(result, PlayerBootstrapError::ConfigParse, path,
                 "accessibility policy fields have invalid types");
            return false;
        }
        policy.enabled = *enabled;
        policy.minimum = *minimum;
        policy.maximum = *maximum;
        if (!std::isfinite(policy.minimum) || !std::isfinite(policy.maximum) ||
            policy.minimum <= 0.0 || policy.maximum <= 0.0 || policy.minimum > policy.maximum ||
            (policy.enabled && (policy.minimum > 1.0 || policy.maximum < 1.0))) {
            fail(result, PlayerBootstrapError::ConfigParse, path,
                 "invalid accessibility scale range");
            return false;
        }
        return true;
    };
    if (!parse_scale_policy("uiScale", config.accessibility.ui_scale) ||
        !parse_scale_policy("textScale", config.accessibility.text_scale))
        return result;
    if (const auto* memory_it = json_access::member(root, "assetMemory")) {
        if (!memory_it->is_object() ||
            !exact_keys(*memory_it,
                        {"preset", "preparedCpuBytes", "gpuBytes", "audioBytes", "temporaryBytes",
                         "warmPreparedCpuBytes", "warmGpuBytes", "warmAudioBytes"},
                        {}, result, "/assetMemory"))
            return result;
        const auto preset = json_access::member_as<std::string>(*memory_it, "preset");
        const auto prepared_cpu =
            json_access::member_as<std::uint64_t>(*memory_it, "preparedCpuBytes");
        const auto gpu = json_access::member_as<std::uint64_t>(*memory_it, "gpuBytes");
        const auto audio = json_access::member_as<std::uint64_t>(*memory_it, "audioBytes");
        const auto temporary = json_access::member_as<std::uint64_t>(*memory_it, "temporaryBytes");
        const auto warm_prepared_cpu =
            json_access::member_as<std::uint64_t>(*memory_it, "warmPreparedCpuBytes");
        const auto warm_gpu = json_access::member_as<std::uint64_t>(*memory_it, "warmGpuBytes");
        const auto warm_audio = json_access::member_as<std::uint64_t>(*memory_it, "warmAudioBytes");
        if (!preset || !prepared_cpu || !gpu || !audio || !temporary || !warm_prepared_cpu ||
            !warm_gpu || !warm_audio) {
            fail(result, PlayerBootstrapError::ConfigParse, "/assetMemory",
                 "asset memory fields have invalid types");
            return result;
        }
        PlayerAssetMemoryConfig memory{
            .preset = *preset,
            .prepared_cpu_bytes = *prepared_cpu,
            .gpu_bytes = *gpu,
            .audio_bytes = *audio,
            .temporary_bytes = *temporary,
            .warm_prepared_cpu_bytes = *warm_prepared_cpu,
            .warm_gpu_bytes = *warm_gpu,
            .warm_audio_bytes = *warm_audio,
        };
        if (memory.preset != "low" && memory.preset != "balanced" && memory.preset != "high" &&
            memory.preset != "custom") {
            fail(result, PlayerBootstrapError::ConfigParse, "/assetMemory/preset",
                 "unknown asset memory preset");
        }
        if (memory.prepared_cpu_bytes == 0)
            fail(result, PlayerBootstrapError::ConfigParse, "/assetMemory/preparedCpuBytes",
                 "prepared CPU budget must be positive");
        if (memory.gpu_bytes == 0)
            fail(result, PlayerBootstrapError::ConfigParse, "/assetMemory/gpuBytes",
                 "GPU budget must be positive");
        if (memory.audio_bytes == 0)
            fail(result, PlayerBootstrapError::ConfigParse, "/assetMemory/audioBytes",
                 "audio budget must be positive");
        if (memory.temporary_bytes < 1024u * 1024u)
            fail(result, PlayerBootstrapError::ConfigParse, "/assetMemory/temporaryBytes",
                 "temporary preparation budget must be at least 1 MiB");
        if (memory.warm_prepared_cpu_bytes > memory.prepared_cpu_bytes)
            fail(result, PlayerBootstrapError::ConfigParse, "/assetMemory/warmPreparedCpuBytes",
                 "Warm prepared CPU ceiling must not exceed the prepared CPU residency ceiling");
        if (memory.warm_gpu_bytes > memory.gpu_bytes)
            fail(result, PlayerBootstrapError::ConfigParse, "/assetMemory/warmGpuBytes",
                 "Warm GPU ceiling must not exceed the GPU residency ceiling");
        if (memory.warm_audio_bytes > memory.audio_bytes)
            fail(result, PlayerBootstrapError::ConfigParse, "/assetMemory/warmAudioBytes",
                 "Warm audio ceiling must not exceed the audio residency ceiling");
        config.asset_memory = std::move(memory);
    }
    for (const auto& capability : capabilities->array_range()) {
        auto capability_text = json_access::get<std::string>(capability);
        if (!capability_text) {
            fail(result, PlayerBootstrapError::ConfigParse, "/capabilities",
                 "expected string entries");
            return result;
        }
        config.capabilities.push_back(std::move(*capability_text));
    }
    if (config.display_name.empty() || config.application_id.empty() ||
        config.save_namespace.empty() || config.version_name.empty())
        fail(result, PlayerBootstrapError::ConfigParse, "", "identity strings must not be empty");
    if (!is_safe_player_relative_path(config.package_path.generic_string()))
        fail(result, PlayerBootstrapError::ConfigParse, "/package/path",
             "package path must be normalized and relative");
    if (config.package_sha256.size() != 64 ||
        !std::all_of(config.package_sha256.begin(), config.package_sha256.end(),
                     [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
        fail(result, PlayerBootstrapError::ConfigParse, "/package/sha256",
             "SHA-256 must be 64 lowercase hexadecimal characters");
    if (config.display.reference_width == 0 || config.display.reference_height == 0 ||
        config.display.reference_width > compiled::max_reference_resolution_dimension ||
        config.display.reference_height > compiled::max_reference_resolution_dimension ||
        (config.display.world_raster_policy != "capped" &&
         config.display.world_raster_policy != "native"))
        fail(result, PlayerBootstrapError::ConfigParse, "/display", "invalid display metadata");
    std::set<std::string> unique;
    for (const auto& capability : config.capabilities) {
        if (std::find(known_capabilities.begin(), known_capabilities.end(), capability) ==
            known_capabilities.end())
            fail(result, PlayerBootstrapError::Capability, "/capabilities",
                 "unknown capability: " + capability);
        if (!unique.insert(capability).second)
            fail(result, PlayerBootstrapError::Capability, "/capabilities",
                 "duplicate capability: " + capability);
    }
    return result;
}

PlayerBootstrapResult load_and_verify_player(const std::filesystem::path& config_path,
                                             std::span<const std::string> supported,
                                             std::span<const std::string> compiled_features)
{
    std::ifstream config_file(config_path, std::ios::binary);
    if (!config_file) {
        PlayerBootstrapResult result;
        fail(result, PlayerBootstrapError::ConfigDiscovery, path_to_utf8(config_path),
             "player config was not found");
        return result;
    }
    std::string text{std::istreambuf_iterator<char>(config_file), std::istreambuf_iterator<char>()};
    auto parsed = parse_player_config(text);
    if (!parsed.success())
        return parsed;
    const auto package_path = config_path.parent_path() / parsed.config.package_path;
    const auto package_bytes = read_file(package_path);
    auto result =
        verify_player_config_and_package(text, package_bytes, supported, compiled_features);
    if (package_bytes.empty() && result.diagnostics.empty())
        fail(result, PlayerBootstrapError::PackageDiscovery, path_to_utf8(package_path),
             "game package was not found or is empty");
    for (auto& diagnostic : result.diagnostics)
        if (diagnostic.path == "/package")
            diagnostic.path = path_to_utf8(package_path);
    return result;
}

PlayerBootstrapResult
verify_player_config_and_package(std::string_view text, std::span<const std::byte> package_bytes,
                                 std::span<const std::string> supported,
                                 std::span<const std::string> compiled_features)
{
    auto result =
        verify_player_config_and_package_view(text, package_bytes, supported, compiled_features);
    if (result.success())
        result.package_bytes.assign(package_bytes.begin(), package_bytes.end());
    return result;
}

PlayerBootstrapResult verify_player_config_and_package_view(
    std::string_view text, std::span<const std::byte> package_bytes,
    std::span<const std::string> supported, std::span<const std::string> compiled_features)
{
    auto result = parse_player_config(text);
    if (!result.success())
        return result;
    for (const auto& capability : result.config.capabilities) {
        if (std::find(supported.begin(), supported.end(), capability) == supported.end())
            fail(result, PlayerBootstrapError::Capability, "/capabilities",
                 "player template does not support: " + capability);
    }
    if (!result.success())
        return result;
    if (package_bytes.empty()) {
        fail(result, PlayerBootstrapError::PackageDiscovery, "/package",
             "game package was not found or is empty");
        return result;
    }
    if (sha256_hex(package_bytes) != result.config.package_sha256) {
        fail(result, PlayerBootstrapError::PackageChecksum, "/package",
             "game package checksum does not match player config");
        return result;
    }
    verify_manifest(package_bytes, result, compiled_features);
    return result;
}

PlayerBootstrapMaterializationResult
materialize_packaged_player(const std::filesystem::path& bootstrap_root,
                            std::string_view asset_prefix, const PlayerBootstrapAssetReader& reader,
                            std::span<const std::string> supported,
                            std::span<const std::string> compiled_features)
{
    PlayerBootstrapMaterializationResult output;
    auto prefix = std::string(asset_prefix);
    if (!prefix.empty() && prefix.back() != '/')
        prefix.push_back('/');
    const auto config_bytes = reader(prefix + "player.json");
    if (config_bytes.empty()) {
        fail(output.bootstrap, PlayerBootstrapError::ConfigDiscovery, prefix + "player.json",
             "packaged player config was not found or is empty");
        return output;
    }
    const std::string config_text(reinterpret_cast<const char*>(config_bytes.data()),
                                  config_bytes.size());
    auto parsed = parse_player_config(config_text);
    if (!parsed.success()) {
        output.bootstrap = std::move(parsed);
        return output;
    }
    const auto package_asset = prefix + parsed.config.package_path.generic_string();
    const auto package_bytes = reader(package_asset);
    output.bootstrap =
        verify_player_config_and_package(config_text, package_bytes, supported, compiled_features);
    if (!output.bootstrap.success())
        return output;

    const auto final_root = bootstrap_root / output.bootstrap.config.package_sha256;
    const auto final_config = final_root / "player.json";
    std::error_code final_config_error;
    if (std::filesystem::is_regular_file(final_config, final_config_error) && !final_config_error) {
        auto existing = load_and_verify_player(final_config, supported, compiled_features);
        if (existing.success()) {
            output.bootstrap = std::move(existing);
            output.config_path = final_config;
            return output;
        }
        std::error_code discard_error;
        std::filesystem::remove_all(final_root, discard_error);
    }

    std::error_code error;
    std::filesystem::create_directories(bootstrap_root, error);
    const auto nonce = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto temporary_root = bootstrap_root / (".incoming-" + nonce);
    std::filesystem::remove_all(temporary_root, error);
    error.clear();
    std::filesystem::create_directories(temporary_root, error);
    if (!error) {
        std::ofstream config_file(temporary_root / "player.json", std::ios::binary);
        config_file.write(config_text.data(), static_cast<std::streamsize>(config_text.size()));
        std::ofstream package_file(temporary_root / output.bootstrap.config.package_path,
                                   std::ios::binary);
        package_file.write(reinterpret_cast<const char*>(package_bytes.data()),
                           static_cast<std::streamsize>(package_bytes.size()));
        if (!config_file || !package_file)
            error = std::make_error_code(std::errc::io_error);
    }
    if (!error) {
        auto staged =
            load_and_verify_player(temporary_root / "player.json", supported, compiled_features);
        if (!staged.success()) {
            output.bootstrap = std::move(staged);
            error = std::make_error_code(std::errc::invalid_argument);
        }
    }
    if (!error) {
        std::filesystem::rename(temporary_root, final_root, error);
        std::error_code final_root_error;
        if (error && std::filesystem::is_directory(final_root, final_root_error) &&
            !final_root_error) {
            error.clear();
            std::filesystem::remove_all(temporary_root, error);
            error.clear();
        }
    }
    if (error) {
        std::filesystem::remove_all(temporary_root, error);
        if (output.bootstrap.diagnostics.empty())
            fail(output.bootstrap, PlayerBootstrapError::Materialization,
                 path_to_utf8(bootstrap_root),
                 "could not atomically materialize the packaged game");
        return output;
    }
    output.config_path = final_config;
    output.copied = true;
    for (const auto& entry : std::filesystem::directory_iterator(bootstrap_root, error)) {
        if (error)
            break;
        std::error_code entry_error;
        const bool is_directory = entry.is_directory(entry_error);
        if (!entry_error && is_directory && entry.path() != final_root &&
            !path_to_utf8(entry.path().filename()).starts_with(".incoming-"))
            std::filesystem::remove_all(entry.path(), error);
    }
    output.bootstrap = load_and_verify_player(final_config, supported, compiled_features);
    return output;
}

const char* player_bootstrap_error_name(PlayerBootstrapError error) noexcept
{
    switch (error) {
    case PlayerBootstrapError::ConfigDiscovery:
        return "config-discovery";
    case PlayerBootstrapError::ConfigParse:
        return "config-parse";
    case PlayerBootstrapError::PackageDiscovery:
        return "package-discovery";
    case PlayerBootstrapError::PackageChecksum:
        return "package-checksum";
    case PlayerBootstrapError::Capability:
        return "capability";
    case PlayerBootstrapError::PackageContent:
        return "package-content";
    case PlayerBootstrapError::WritableRoot:
        return "writable-root";
    case PlayerBootstrapError::Materialization:
        return "materialization";
    }
    return "unknown";
}

} // namespace noveltea::core
