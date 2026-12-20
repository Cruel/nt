#include <catch2/catch_test_macros.hpp>

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/boundary/running_game_loader.hpp"
#include "noveltea/core/compiled_project_codec.hpp"
#include "noveltea/core/player_bootstrap.hpp"
#include "noveltea/script/script_runtime.hpp"

#include <noveltea/core/json_access.hpp>

#include <array>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define MINIZ_NO_ZLIB_APIS
#if __has_include(<miniz/miniz.h>)
#include <miniz/miniz.h>
#else
#include <miniz.h>
#endif

using namespace noveltea;

namespace {

constexpr std::string_view empty_project_notice_index =
    R"({"schema":"noveltea.project-notices","notices":[]})";

struct ZipFixtureEntry {
    std::string path;
    assets::AssetBytes bytes;
    mz_uint compression = MZ_DEFAULT_COMPRESSION;
};

assets::AssetBytes bytes(std::string_view value)
{
    return assets::AssetBytes(value.begin(), value.end());
}

assets::AssetBytes json_bytes(const jsoncons::json& value)
{
    return bytes(noveltea::core::json_access::dump(value));
}

jsoncons::json minimal_gameplay()
{
    const std::string path = std::string(NOVELTEA_SOURCE_DIR) +
                             "/editor/src/renderer/test/fixtures/compiled-project-golden/"
                             "minimal.json";
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    auto value = noveltea::core::json_access::parse(text).value();

    return value;
}

jsoncons::json runtime_manifest(const jsoncons::json& gameplay,
                                std::span<const std::pair<std::string, std::uint64_t>> entries)
{
    auto decoded = core::decode_compiled_project(gameplay, "game");
    REQUIRE(decoded.has_value());
    const auto& project = *decoded.value_if();
    const auto& settings = project.settings();

    jsoncons::json package_entries = jsoncons::json::array();
    for (const auto& [path, size] : entries)
        package_entries.push_back(jsoncons::json::object({{"path", path}, {"size", size}}));
    if (std::none_of(entries.begin(), entries.end(),
                     [](const auto& entry) { return entry.first == "licenses/index.json"; }))
        package_entries.push_back(jsoncons::json::object(
            {{"path", "licenses/index.json"}, {"size", empty_project_notice_index.size()}}));

    return jsoncons::json::object({
        {"format", "noveltea.runtime-package"},
        {"runtime_api_version", noveltea::core::player_runtime_api_version},
        {"kind", "runtime"},
        {"created_by", "runtime-package-loader-test"},
        {"project", jsoncons::json::object({{"name", project.identity().name},
                                            {"version", project.identity().version}})},
        {"display",
         jsoncons::json::object(
             {{"reference_resolution",
               jsoncons::json::object({{"width", settings.display.reference_resolution.width},
                                       {"height", settings.display.reference_resolution.height}})},
              {"world_raster_policy",
               settings.display.world_raster_policy == core::compiled::WorldRasterPolicy::Native
                   ? "native"
                   : "capped"},
              {"bar_color", settings.display.bar_color}})},
        {"accessibility",
         jsoncons::json::object(
             {{"ui_scale",
               jsoncons::json::object({{"enabled", settings.accessibility.ui_scale.enabled},
                                       {"minimum", settings.accessibility.ui_scale.minimum},
                                       {"maximum", settings.accessibility.ui_scale.maximum}})},
              {"text_scale",
               jsoncons::json::object({{"enabled", settings.accessibility.text_scale.enabled},
                                       {"minimum", settings.accessibility.text_scale.minimum},
                                       {"maximum", settings.accessibility.text_scale.maximum}})}})},
        {"shader_variants", jsoncons::json::array()},
        {"entries", std::move(package_entries)},
    });
}

assets::AssetBytes make_zip(std::span<const ZipFixtureEntry> entries)
{
    mz_zip_archive archive{};
    REQUIRE(mz_zip_writer_init_heap(&archive, 0, 0));
    for (const auto& entry : entries) {
        REQUIRE(mz_zip_writer_add_mem(&archive, entry.path.c_str(), entry.bytes.data(),
                                      entry.bytes.size(), entry.compression));
    }
    if (std::none_of(entries.begin(), entries.end(),
                     [](const auto& entry) { return entry.path == "licenses/index.json"; }))
        REQUIRE(mz_zip_writer_add_mem(&archive, "licenses/index.json",
                                      empty_project_notice_index.data(),
                                      empty_project_notice_index.size(), MZ_DEFAULT_COMPRESSION));
    void* data = nullptr;
    size_t size = 0;
    REQUIRE(mz_zip_writer_finalize_heap_archive(&archive, &data, &size));
    REQUIRE(data != nullptr);
    const auto* first = static_cast<const std::uint8_t*>(data);
    assets::AssetBytes result(first, first + size);
    mz_free(data);
    REQUIRE(mz_zip_writer_end(&archive));
    return result;
}

void write_bytes(const std::filesystem::path& path, std::span<const std::uint8_t> contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(contents.data()),
               static_cast<std::streamsize>(contents.size()));
    REQUIRE(file.good());
}

std::uint16_t little_u16(const std::uint8_t* value)
{
    return static_cast<std::uint16_t>(value[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(value[1]) << 8u);
}

std::size_t stored_data_offset(const assets::AssetBytes& archive_bytes, std::string_view path)
{
    mz_zip_archive archive{};
    REQUIRE(mz_zip_reader_init_mem(&archive, archive_bytes.data(), archive_bytes.size(), 0));
    const int index = mz_zip_reader_locate_file(&archive, std::string(path).c_str(), nullptr, 0);
    REQUIRE(index >= 0);
    mz_zip_archive_file_stat stat{};
    REQUIRE(mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(index), &stat));
    REQUIRE(stat.m_method == 0);
    const auto offset = static_cast<std::size_t>(stat.m_local_header_ofs);
    REQUIRE(offset + 30u <= archive_bytes.size());
    const auto result = offset + 30u + little_u16(archive_bytes.data() + offset + 26u) +
                        little_u16(archive_bytes.data() + offset + 28u);
    REQUIRE(mz_zip_reader_end(&archive));
    return result;
}

std::filesystem::path test_root(std::string_view name)
{
    static std::atomic_uint64_t sequence = 0;
    auto root = std::filesystem::temp_directory_path() /
                ("noveltea-runtime-package-loader-" + std::string(name) + "-" +
                 std::to_string(sequence.fetch_add(1)));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    return root;
}

class CountingDirectorySource final : public assets::AssetSource {
public:
    explicit CountingDirectorySource(std::filesystem::path root) : m_source(std::move(root)) {}

    assets::AssetResult<assets::AssetEntryMetadata>
    stat(const assets::AssetPath& path) const override
    {
        ++m_stat_calls;
        return m_source.stat(path);
    }

    assets::AssetResult<assets::AssetReaderPtr> open(const assets::AssetPath& path) const override
    {
        ++m_open_calls;
        return m_source.open(path);
    }

    assets::AssetResult<assets::AssetBlob> read_binary(const assets::AssetPath& path) const override
    {
        ++m_read_binary_calls;
        return m_source.read_binary(path);
    }

    bool exists(const assets::AssetPath& path) const override { return m_source.exists(path); }
    std::string describe() const override { return m_source.describe(); }
    const char* kind() const override { return "counting-directory"; }

    [[nodiscard]] std::size_t open_calls() const { return m_open_calls; }
    [[nodiscard]] std::size_t read_binary_calls() const { return m_read_binary_calls; }

private:
    assets::DirectoryAssetSource m_source;
    mutable std::size_t m_stat_calls = 0;
    mutable std::size_t m_open_calls = 0;
    mutable std::size_t m_read_binary_calls = 0;
};

bool has_code(const core::Diagnostics& diagnostics, std::string_view code)
{
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.code == code)
            return true;
    }
    return false;
}

} // namespace

TEST_CASE("runtime package retains only source plus the negotiated startup locale catalog",
          "[assets][localization][residency-matrix]")
{
    auto gameplay = minimal_gameplay();
    auto locale = (gameplay["localization"]["locales"]).at(0);
    locale["catalogPath"] = "localization/es.json";
    locale["displayName"] = "español";
    locale["locale"] = "es";
    locale["nativeName"] = "español";
    gameplay["localization"]["locales"].push_back(std::move(locale));

    auto catalog = (gameplay["localization"]["catalogs"]).at(0);
    catalog["locale"] = "es";
    for (auto& entry : (catalog["entries"]).array_range())
        if (entry.contains("value"))
            entry["value"] = "ES " + entry["value"].as<std::string>();
    const auto gameplay_bytes = json_bytes(gameplay);
    const auto catalog_bytes = json_bytes(catalog);
    const std::array declared = {
        std::pair<std::string, std::uint64_t>{"game", gameplay_bytes.size()},
        std::pair<std::string, std::uint64_t>{"localization/es.json", catalog_bytes.size()},
    };
    const auto manifest = runtime_manifest(gameplay, declared);
    const auto archive = make_zip(std::array{
        ZipFixtureEntry{"manifest.json", json_bytes(manifest)},
        ZipFixtureEntry{"game", gameplay_bytes},
        ZipFixtureEntry{"localization/es.json", catalog_bytes},
    });

    auto resolved = runtime::resolve_running_game_package_source(
        std::make_shared<assets::ZipAssetSource>(archive), "memory.ntpkg", "es-MX");
    REQUIRE(resolved.has_value());
    CHECK(resolved.value_if()->input.runtime_locale == "es");
    const auto& localization = resolved.value_if()->input.package.project().localization();
    REQUIRE(localization.catalogs.size() == 2);
    CHECK(std::ranges::any_of(localization.catalogs,
                              [](const auto& value) { return value.locale == "en"; }));
    CHECK(std::ranges::any_of(localization.catalogs,
                              [](const auto& value) { return value.locale == "es"; }));

    auto default_resolved = runtime::resolve_running_game_package_source(
        std::make_shared<assets::ZipAssetSource>(archive), "memory.ntpkg");
    REQUIRE(default_resolved.has_value());
    const auto& default_localization =
        default_resolved.value_if()->input.package.project().localization();
    REQUIRE(default_localization.catalogs.size() == 1);
    CHECK(default_localization.catalogs.front().locale == "en");
}

TEST_CASE("packaged JSON data Assets load through the native Lua Asset boundary", "[assets][data]")
{
    auto gameplay = minimal_gameplay();
    gameplay["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "catalog"},
                                {"kind", "data"},
                                {"path", "data/catalog.json"},
                                {"aliases", jsoncons::json::array()}}));
    const auto gameplay_bytes = json_bytes(gameplay);
    const auto catalog = bytes(R"({"name":"packaged","slots":[null,7]})");
    const std::array declared = {
        std::pair<std::string, std::uint64_t>{"game", gameplay_bytes.size()},
        std::pair<std::string, std::uint64_t>{"data/catalog.json", catalog.size()},
    };
    const auto archive = make_zip(std::array{
        ZipFixtureEntry{"manifest.json", json_bytes(runtime_manifest(gameplay, declared))},
        ZipFixtureEntry{"game", gameplay_bytes},
        ZipFixtureEntry{"data/catalog.json", catalog},
    });
    auto resolved = runtime::resolve_running_game_package_source(
        std::make_shared<assets::ZipAssetSource>(archive), "memory.ntpkg");
    REQUIRE(resolved);
    assets::AssetManager manager;
    for (const auto& source : resolved.value().project_mounts)
        manager.mount("project", source);
    script::ScriptRuntime scripts;
    REQUIRE(scripts.initialize({&manager}));
    REQUIRE(scripts.prepare_project_modules(resolved.value().input.package.project()));
    REQUIRE(scripts.execute(R"(
        local data = assert(Data.load('catalog'))
        assert(data.name == 'packaged' and #data.slots == 2)
        assert(data.slots[1] == Data.null and data.slots[2] == 7)
        data.slots[2] = 100
        assert(Data.load('catalog').slots[2] == 7)
    )"));
}

TEST_CASE("loose compiled Project admits prepared video motions for Play")
{
    auto gameplay = minimal_gameplay();
    gameplay["resources"]["assets"].push_back(
        jsoncons::json::object({{"id", "video-source"},
                                {"kind", "video"},
                                {"path", "assets/video/source.mov"},
                                {"aliases", jsoncons::json::array()}}));
    gameplay["resources"]["animations"] = jsoncons::json::array({
        jsoncons::json::object(
            {{"id", "video-animation"},
             {"canvas", jsoncons::json::object({{"width", 320}, {"height", 180}})},
             {"defaultMotionId", "idle"},
             {"motions",
              jsoncons::json::array({jsoncons::json::object(
                  {{"id", "idle"},
                   {"kind", "video"},
                   {"video", jsoncons::json::object({{"kind", "asset"}, {"id", "video-source"}})},
                   {"sourceRange", jsoncons::json::object({{"startMs", 100}, {"endMs", 1100}})},
                   {"markers", jsoncons::json::array()}})})}}),
    });
    const std::string media_path =
        "assets/.prepared-media/" + std::string(64, 'a') + "/opaque.webm";
    jsoncons::json catalog = jsoncons::json::object({
        {"schema", "noveltea.private.prepared-media"},
        {"version", 1},
        {"motions",
         jsoncons::json::array({
             jsoncons::json::object(
                 {{"animationId", "video-animation"},
                  {"motionId", "idle"},
                  {"representation", "opaque-vp9-webm"},
                  {"contentHash", std::string(64, 'a')},
                  {"browserVideo",
                   jsoncons::json::object({{"path", media_path}, {"width", 320}, {"height", 180}})},
                  {"frames",
                   jsoncons::json::array({jsoncons::json::object({{"durationMs", 500}}),
                                          jsoncons::json::object({{"durationMs", 500}})})}}),
         })},
    });
    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/game", json_bytes(gameplay));
    source->add("project:/assets/video/source.mov", bytes("original"));
    source->add(std::string("project:/") + media_path, bytes("prepared"));
    assets::AssetManager manager;
    manager.mount("project", source);
    const auto missing = runtime::resolve_running_game_source(manager, "project:/game", "en");
    REQUIRE_FALSE(missing.has_value());
    CHECK(std::ranges::any_of(missing.error(), [](const auto& diagnostic) {
        return diagnostic.code == "runtime_package.missing_prepared_video_motion";
    }));

    source->add("project:/assets/.prepared-media/manifest.json", json_bytes(catalog));
    const auto resolved = runtime::resolve_running_game_source(manager, "project:/game", "en");
    if (!resolved)
        for (const auto& diagnostic : resolved.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(resolved.has_value());
    CHECK(resolved.value_if()->input.package.prepared_media().motions.size() == 1);
    CHECK(
        std::ranges::any_of(resolved.value_if()->input.package.manifest().entries,
                            [media_path](const auto& entry) { return entry.path == media_path; }));
}

TEST_CASE("loose compiled project strips shader sources before runtime package assembly")
{
    // Editor Play mounts authored shader metadata beside the loose compiled project; the runtime
    // package boundary must receive only the compiled stage payloads.
    auto gameplay = minimal_gameplay();
    jsoncons::json shader_materials = jsoncons::json::object({
        {"schema", "noveltea.shader-materials"},
        {"shaders",
         jsoncons::json::object(
             {{"custom",
               jsoncons::json::object(
                   {{"display_name", "Custom"},
                    {"interface_contract", "noveltea.material-preset:engine-2d:1"},
                    {"interface_fingerprint",
                     "sha256:49111ad3e9c928953f510a57100419f761118d42f65bafe1786d56a858ae74b9"},
                    {"stages",
                     jsoncons::json::object(
                         {{"vertex",
                           jsoncons::json::object(
                               {{"source_text", "void main() {}"},
                                {"compiled",
                                 jsoncons::json::object(
                                     {{"glsl-330",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "project:/shaders/derived/glsl-330/custom.vs.bin"},
                                            {"byteHash", "sha256:"
                                                         "00000000000000000000000000000000000000000"
                                                         "00000000000000000000000"},
                                            {"byteSize", 1}})}})}})},
                          {"fragment",
                           jsoncons::json::object(
                               {{"source_text", "void main() {}"},
                                {"compiled",
                                 jsoncons::json::object(
                                     {{"glsl-330",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "project:/shaders/derived/glsl-330/custom.fs.bin"},
                                            {"byteHash", "sha256:"
                                                         "00000000000000000000000000000000000000000"
                                                         "00000000000000000000000"},
                                            {"byteSize", 1}})}})}})}})},
                    {"uniforms", jsoncons::json::object()},
                    {"samplers", jsoncons::json::object()},
                    {"roles", jsoncons::json::array({"engine-2d"})},
                    {"role_bindings", jsoncons::json::object()}})}})},
        {"materials",
         jsoncons::json::object(
             {{"preview", jsoncons::json::object({{"display_name", "Preview"},
                                                  {"role", "engine-2d"},
                                                  {"shader", "custom"},
                                                  {"uniforms", jsoncons::json::object()},
                                                  {"textures", jsoncons::json::object()}})}})},
    });

    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/game", json_bytes(gameplay));
    source->add("project:/shader-materials.json", json_bytes(shader_materials));
    assets::AssetManager manager;
    manager.mount("project", source);

    auto resolved = runtime::resolve_running_game_source(manager, "project:/game", "en");
    if (!resolved.has_value()) {
        for (const auto& diagnostic : resolved.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    }
    REQUIRE(resolved.has_value());
    REQUIRE(resolved.value_if()->input.package.shader_materials().has_value());
    const auto& shaders = resolved.value_if()->input.package.shader_materials()->shaders;
    REQUIRE(shaders.size() == 1);
    REQUIRE(shaders.front().stages.size() == 2);
    for (const auto& stage : shaders.front().stages) {
        CHECK(stage.source.empty());
        CHECK(stage.source_text.empty());
    }
}

TEST_CASE("loose compiled project infers shader variants only from project binaries")
{
    auto gameplay = minimal_gameplay();
    jsoncons::json shader_materials = jsoncons::json::object({
        {"schema", "noveltea.shader-materials"},
        {"shaders",
         jsoncons::json::object(
             {{"preset",
               jsoncons::json::object(
                   {{"display_name", "Preset"},
                    {"interface_contract", "noveltea.material-preset:engine-2d:1"},
                    {"interface_fingerprint",
                     "sha256:49111ad3e9c928953f510a57100419f761118d42f65bafe1786d56a858ae74b9"},
                    {"stages",
                     jsoncons::json::object(
                         {{"vertex",
                           jsoncons::json::object(
                               {{"compiled",
                                 jsoncons::json::object(
                                     {{"glsl-330",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/glsl-330/quad.vs.bin"}})},
                                      {"essl-300",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/essl-300/quad.vs.bin"}})},
                                      {"metal",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/metal/quad.vs.bin"}})}})}})},
                          {"fragment",
                           jsoncons::json::object(
                               {{"compiled",
                                 jsoncons::json::object(
                                     {{"glsl-330",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/glsl-330/quad.fs.bin"}})},
                                      {"essl-300",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/essl-300/quad.fs.bin"}})},
                                      {"metal",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "system:/shaders/bgfx/metal/quad.fs.bin"}})}})}})}})},
                    {"uniforms", jsoncons::json::object()},
                    {"samplers", jsoncons::json::object()},
                    {"roles", jsoncons::json::array({"engine-2d"})},
                    {"role_bindings", jsoncons::json::object()}})},
              {"custom",
               jsoncons::json::object(
                   {{"display_name", "Custom"},
                    {"interface_contract", "noveltea.material-preset:engine-2d:1"},
                    {"interface_fingerprint",
                     "sha256:49111ad3e9c928953f510a57100419f761118d42f65bafe1786d56a858ae74b9"},
                    {"stages",
                     jsoncons::json::object(
                         {{"vertex",
                           jsoncons::json::object(
                               {{"compiled",
                                 jsoncons::json::object(
                                     {{"essl-300",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "project:/shaders/derived/essl-300/custom.vs.bin"},
                                            {"byteHash", "sha256:"
                                                         "00000000000000000000000000000000000000000"
                                                         "00000000000000000000000"},
                                            {"byteSize", 1}})}})}})},
                          {"fragment",
                           jsoncons::json::object(
                               {{"compiled",
                                 jsoncons::json::object(
                                     {{"essl-300",
                                       jsoncons::json::object(
                                           {{"runtimePath",
                                             "project:/shaders/derived/essl-300/custom.fs.bin"},
                                            {"byteHash", "sha256:"
                                                         "00000000000000000000000000000000000000000"
                                                         "00000000000000000000000"},
                                            {"byteSize", 1}})}})}})}})},
                    {"uniforms", jsoncons::json::object()},
                    {"samplers", jsoncons::json::object()},
                    {"roles", jsoncons::json::array({"engine-2d"})},
                    {"role_bindings", jsoncons::json::object()}})}})},
        {"materials",
         jsoncons::json::object(
             {{"preset", jsoncons::json::object({{"display_name", "Preset"},
                                                 {"role", "engine-2d"},
                                                 {"shader", "preset"},
                                                 {"uniforms", jsoncons::json::object()},
                                                 {"textures", jsoncons::json::object()}})},
              {"custom", jsoncons::json::object({{"display_name", "Custom"},
                                                 {"role", "engine-2d"},
                                                 {"shader", "custom"},
                                                 {"uniforms", jsoncons::json::object()},
                                                 {"textures", jsoncons::json::object()}})}})},
    });

    shader_materials["shaders"]["custom-copy"] =
        jsoncons::json(shader_materials.at("shaders").at("custom"));

    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/game", json_bytes(gameplay));
    source->add("project:/shader-materials.json", json_bytes(shader_materials));
    source->add("project:/shaders/derived/essl-300/custom.vs.bin", bytes("v"));
    source->add("project:/shaders/derived/essl-300/custom.fs.bin", bytes("f"));
    assets::AssetManager manager;
    manager.mount("project", source);

    auto resolved = runtime::resolve_running_game_source(manager, "project:/game", "en");
    if (!resolved.has_value()) {
        for (const auto& diagnostic : resolved.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    }
    REQUIRE(resolved.has_value());
    CHECK(resolved.value_if()->input.package.manifest().shader_variants ==
          std::vector<std::string>{"essl-300"});
}

TEST_CASE("loose compiled project includes locale catalog paths in its synthetic package")
{
    auto gameplay = minimal_gameplay();
    (gameplay["localization"]["locales"]).at(0)["catalogPath"] = "localization/en.json";

    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/game", json_bytes(gameplay));
    source->add("project:/localization/en.json",
                json_bytes((gameplay["localization"]["catalogs"]).at(0)));
    assets::AssetManager manager;
    manager.mount("project", source);

    auto resolved = runtime::resolve_running_game_source(manager, "project:/game", "en");
    if (!resolved.has_value()) {
        for (const auto& diagnostic : resolved.error())
            UNSCOPED_INFO(diagnostic.code << ": " << diagnostic.message);
    }
    REQUIRE(resolved.has_value());
    CHECK(std::ranges::any_of(
        resolved.value_if()->input.package.manifest().entries,
        [](const auto& entry) { return entry.path == "localization/en.json"; }));
}

TEST_CASE("loose compiled project propagates the negotiated startup locale")
{
    auto gameplay = minimal_gameplay();
    auto locale = (gameplay["localization"]["locales"]).at(0);
    locale["displayName"] = "español";
    locale["locale"] = "es";
    locale["nativeName"] = "español";
    gameplay["localization"]["locales"].push_back(std::move(locale));

    auto catalog = (gameplay["localization"]["catalogs"]).at(0);
    catalog["locale"] = "es";
    gameplay["localization"]["catalogs"].push_back(std::move(catalog));

    auto source = std::make_shared<assets::MemoryAssetSource>();
    source->add("project:/game", json_bytes(gameplay));
    assets::AssetManager manager;
    manager.mount("project", source);

    auto resolved = runtime::resolve_running_game_source(manager, "project:/game", "es-MX");
    REQUIRE(resolved.has_value());
    CHECK(resolved.value_if()->input.runtime_locale == "es");
}

TEST_CASE("runtime package accepts detached locale-specific plural branches",
          "[assets][localization][residency-matrix]")
{
    auto gameplay = minimal_gameplay();
    auto& source_entry = ((gameplay["localization"]["catalogs"]).at(0)["entries"]).at(0);

    source_entry["arguments"] = jsoncons::json::array(
        {jsoncons::json::object({{"name", "count"}, {"type", "plural-number"}})});
    source_entry["pattern"] = jsoncons::json::object(
        {{"root", 0},
         {"nodes",
          jsoncons::json::array(
              {jsoncons::json::object(
                   {{"kind", "plural"},
                    {"argument", "count"},
                    {"cases", jsoncons::json::array(
                                  {jsoncons::json::object({{"key", "one"}, {"node", 1}}),
                                   jsoncons::json::object({{"key", "other"}, {"node", 2}})})}}),
               jsoncons::json::object({{"kind", "text"}, {"text", "One"}}),
               jsoncons::json::object({{"kind", "text"}, {"text", "Many"}})})}});
    auto locale = (gameplay["localization"]["locales"]).at(0);
    locale["catalogPath"] = "localization/ja.json";
    locale["displayName"] = "日本語";
    locale["locale"] = "ja";
    locale["pluralCategories"] = jsoncons::json::array({"other"});
    locale["pluralRules"] = jsoncons::json::array();
    locale["nativeName"] = "日本語";
    gameplay["localization"]["locales"].push_back(std::move(locale));

    auto catalog = (gameplay["localization"]["catalogs"]).at(0);
    catalog["locale"] = "ja";
    for (auto& entry : (catalog["entries"]).array_range())
        if (entry.contains("value"))
            entry["value"] = "ES " + entry["value"].as<std::string>();
    auto& pattern = (catalog["entries"]).at(0)["pattern"];
    pattern["nodes"][0]["cases"] =
        jsoncons::json::array({jsoncons::json::object({{"key", "other"}, {"node", 1}})});
    pattern["nodes"].erase(pattern["nodes"].array_range().begin() + 2);
    pattern["nodes"][1]["text"] = "個";
    const auto gameplay_bytes = json_bytes(gameplay);
    const auto catalog_bytes = json_bytes(catalog);
    const std::array declared = {
        std::pair<std::string, std::uint64_t>{"game", gameplay_bytes.size()},
        std::pair<std::string, std::uint64_t>{"localization/ja.json", catalog_bytes.size()},
    };
    const auto manifest = runtime_manifest(gameplay, declared);
    const auto archive = make_zip(std::array{
        ZipFixtureEntry{"manifest.json", json_bytes(manifest)},
        ZipFixtureEntry{"game", gameplay_bytes},
        ZipFixtureEntry{"localization/ja.json", catalog_bytes},
    });

    auto resolved = runtime::resolve_running_game_package_source(
        std::make_shared<assets::ZipAssetSource>(archive), "memory.ntpkg", "ja-JP");
    REQUIRE(resolved.has_value());
    CHECK(resolved.value_if()->input.runtime_locale == "ja");
    const auto& localization = resolved.value_if()->input.package.project().localization();
    REQUIRE(localization.catalogs.size() == 2);
    CHECK(std::ranges::any_of(localization.catalogs,
                              [](const auto& value) { return value.locale == "en"; }));
    CHECK(std::ranges::any_of(localization.catalogs,
                              [](const auto& value) { return value.locale == "ja"; }));

    auto default_resolved = runtime::resolve_running_game_package_source(
        std::make_shared<assets::ZipAssetSource>(archive), "memory.ntpkg");
    REQUIRE(default_resolved.has_value());
    const auto& default_localization =
        default_resolved.value_if()->input.package.project().localization();
    REQUIRE(default_localization.catalogs.size() == 1);
    CHECK(default_localization.catalogs.front().locale == "en");
}

TEST_CASE("runtime package startup mounts a path-backed ZIP without eager extraction",
          "[assets][residency-matrix]")
{
    const auto root = test_root("large");
    const auto package_path = root / "game.ntpkg";
    const auto gameplay = minimal_gameplay();
    const auto gameplay_bytes = json_bytes(gameplay);
    assets::AssetBytes sentinel(16u * 1024u * 1024u, std::uint8_t{'s'});
    const std::array declared = {
        std::pair<std::string, std::uint64_t>{"game", gameplay_bytes.size()},
        std::pair<std::string, std::uint64_t>{"assets/large-sentinel.bin", sentinel.size()},
    };
    const auto manifest_bytes = json_bytes(runtime_manifest(gameplay, declared));
    const std::array entries = {
        ZipFixtureEntry{"game", gameplay_bytes, MZ_BEST_COMPRESSION},
        ZipFixtureEntry{"manifest.json", manifest_bytes, MZ_BEST_COMPRESSION},
        ZipFixtureEntry{"assets/large-sentinel.bin", std::move(sentinel), MZ_BEST_COMPRESSION},
    };
    auto archive = make_zip(entries);
    write_bytes(package_path, archive);
    archive.clear();
    archive.shrink_to_fit();

    auto directory = std::make_shared<CountingDirectorySource>(root);
    assets::AssetManager manager;
    manager.mount("project", directory);

    auto resolved = runtime::resolve_running_game_source(manager, "project:/game.ntpkg", "en");
    REQUIRE(resolved.has_value());
    CHECK(directory->open_calls() == 1);
    CHECK(directory->read_binary_calls() == 0);
    CHECK(resolved.value_if()->replaces_project_namespace);
    REQUIRE(resolved.value_if()->project_mounts.size() == 1);
    CHECK(resolved.value_if()->project_mounts.front()->kind() == std::string_view("ZIP"));
    CHECK(resolved.value_if()->project_mounts.front()->describe().find("ZIP read-only:path:") == 0);
    CHECK(resolved.value_if()->input.package.project().identity().name == "Golden Minimal");
    CHECK(resolved.value_if()->input.package.manifest().project.name == "Golden Minimal");

    (void)manager.replace_namespace("project", std::move(resolved.value_if()->project_mounts));
    {
        auto loaded = manager.read_binary("project:/assets/large-sentinel.bin");
        REQUIRE(loaded);
        REQUIRE(loaded.value->bytes.size() == 16u * 1024u * 1024u);
        CHECK(loaded.value->bytes.front() == std::uint8_t{'s'});
        CHECK(loaded.value->bytes.back() == std::uint8_t{'s'});
    }
    auto loaded_again = manager.read_binary("project:/assets/large-sentinel.bin");
    REQUIRE(loaded_again);
    CHECK(loaded_again.value->bytes.size() == 16u * 1024u * 1024u);

    std::filesystem::remove_all(root);
}

TEST_CASE("Web runtime package startup consumes one immutable memory-backed ZIP",
          "[assets][residency-matrix]")
{
    const auto gameplay = minimal_gameplay();
    const auto gameplay_bytes = json_bytes(gameplay);
    const auto sentinel = bytes("web-on-demand-sentinel");
    const std::array declared = {
        std::pair<std::string, std::uint64_t>{"game", gameplay_bytes.size()},
        std::pair<std::string, std::uint64_t>{"assets/web-sentinel.bin", sentinel.size()},
    };
    const auto manifest_bytes = json_bytes(runtime_manifest(gameplay, declared));
    const std::array entries = {
        ZipFixtureEntry{"game", gameplay_bytes, MZ_BEST_COMPRESSION},
        ZipFixtureEntry{"manifest.json", manifest_bytes, MZ_BEST_COMPRESSION},
        ZipFixtureEntry{"assets/web-sentinel.bin", sentinel, MZ_BEST_COMPRESSION},
    };

    auto mutable_backing = std::make_shared<assets::AssetBytes>(make_zip(entries));
    std::weak_ptr<const assets::AssetBytes> backing_lifetime = mutable_backing;
    std::shared_ptr<const assets::AssetBytes> immutable_backing = std::move(mutable_backing);
    auto source = std::make_shared<assets::ZipAssetSource>(std::move(immutable_backing));

    assets::AssetManager manager;
    auto resolved = runtime::resolve_running_game_package_source(std::move(source),
                                                                 "project:/game.ntpkg", "en");
    REQUIRE(resolved.has_value());
    REQUIRE_FALSE(backing_lifetime.expired());
    CHECK_FALSE(manager.has_namespace("project"));
    CHECK(resolved.value_if()->replaces_project_namespace);
    REQUIRE(resolved.value_if()->project_mounts.size() == 1);
    CHECK(resolved.value_if()->project_mounts.front()->describe().find("ZIP read-only:memory:") ==
          0);
    CHECK(resolved.value_if()->input.package.project().identity().name == "Golden Minimal");
    CHECK(resolved.value_if()->input.package.manifest().project.name == "Golden Minimal");

    (void)manager.replace_namespace("project", std::move(resolved.value_if()->project_mounts));
    auto loaded = manager.read_text("project:/assets/web-sentinel.bin");
    REQUIRE(loaded);
    CHECK(*loaded.value == "web-on-demand-sentinel");

    manager.clear_namespace("project");
    CHECK(backing_lifetime.expired());
}

TEST_CASE("runtime package validates Project distribution notice index and original bytes",
          "[assets][notices]")
{
    const auto gameplay = minimal_gameplay();
    const auto gameplay_bytes = json_bytes(gameplay);
    const std::string notice = "Copyright © author\r\n";
    const std::string notice_path = "licenses/support/licenses/NOTICE.md";
    const auto hash =
        "sha256:" + core::sha256_hex(std::as_bytes(std::span(notice.data(), notice.size())));
    const auto index = jsoncons::json(jsoncons::json::object({
        {"schema", "noveltea.project-notices"},
        {"notices",
         jsoncons::json::array({jsoncons::json::object({{"path", notice_path},
                                                        {"source", "support/licenses/NOTICE.md"},
                                                        {"displayName", "Author"},
                                                        {"contentHash", hash}})})},
    }));
    const auto run = [&](jsoncons::json catalog, std::string_view notice_text, bool include_index,
                         bool include_notice, bool extra_notice) {
        std::vector<ZipFixtureEntry> files = {{"game", gameplay_bytes, MZ_BEST_COMPRESSION}};
        std::vector<std::pair<std::string, std::uint64_t>> declared = {
            {"game", gameplay_bytes.size()}};
        if (include_index) {
            const auto index_bytes = json_bytes(catalog);
            declared.emplace_back("licenses/index.json", index_bytes.size());
            files.push_back({"licenses/index.json", index_bytes, MZ_BEST_COMPRESSION});
        }
        if (include_notice) {
            const auto raw = bytes(notice_text);
            declared.emplace_back(notice_path, raw.size());
            files.push_back({notice_path, raw, MZ_BEST_COMPRESSION});
        }
        if (extra_notice) {
            const auto raw = bytes("unindexed");
            declared.emplace_back("licenses/extra.txt", raw.size());
            files.push_back({"licenses/extra.txt", raw, MZ_BEST_COMPRESSION});
        }
        files.push_back({"manifest.json", json_bytes(runtime_manifest(gameplay, declared)),
                         MZ_BEST_COMPRESSION});
        std::shared_ptr<const assets::AssetBytes> raw =
            std::make_shared<assets::AssetBytes>(make_zip(files));
        return runtime::resolve_running_game_package_source(
                   std::make_shared<assets::ZipAssetSource>(std::move(raw)),
                   "project:/notice-test.ntpkg", "en")
            .has_value();
    };
    CHECK(run(index, notice, true, true, false));
    CHECK_FALSE(run(index, notice, false, true, false));
    CHECK_FALSE(run(index, notice, true, false, false));
    CHECK_FALSE(run(index, notice, true, true, true));
    auto wrong_hash = index;
    wrong_hash["notices"][0]["contentHash"] = "sha256:" + std::string(64, '0');
    CHECK_FALSE(run(wrong_hash, notice, true, true, false));
    auto empty_index = index;
    empty_index["notices"][0]["contentHash"] =
        "sha256:" + core::sha256_hex(std::span<const std::byte>{});
    CHECK_FALSE(run(empty_index, "", true, true, false));
    CHECK_FALSE(run(index, "invalid\xFF", true, true, false));
    auto control_text_index = index;
    const std::string control_text("illegal\0control", 15);
    control_text_index["notices"][0]["contentHash"] =
        "sha256:" + core::sha256_hex(std::as_bytes(std::span(control_text)));
    CHECK_FALSE(run(control_text_index, control_text, true, true, false));
    auto malformed = index;
    malformed["notices"][0].erase("source");
    CHECK_FALSE(run(malformed, notice, true, true, false));
    malformed = index;
    malformed["schema"] = 42;
    CHECK_FALSE(run(malformed, notice, true, true, false));
    malformed = index;
    malformed["notices"] = jsoncons::json::array();
    for (int i = 0; i < 513; ++i)
        malformed["notices"].push_back(index["notices"][0]);
    CHECK_FALSE(run(malformed, notice, true, true, false));
}

TEST_CASE("runtime package startup leaves an unrequested corrupt entry untouched")
{
    const auto root = test_root("corrupt-sentinel");
    const auto package_path = root / "game.ntpkg";
    const auto gameplay = minimal_gameplay();
    const auto gameplay_bytes = json_bytes(gameplay);
    const auto sentinel = bytes("unrequested-sentinel");
    const std::array declared = {
        std::pair<std::string, std::uint64_t>{"game", gameplay_bytes.size()},
        std::pair<std::string, std::uint64_t>{"assets/sentinel.bin", sentinel.size()},
    };
    const auto manifest_bytes = json_bytes(runtime_manifest(gameplay, declared));
    const std::array entries = {
        ZipFixtureEntry{"game", gameplay_bytes, MZ_NO_COMPRESSION},
        ZipFixtureEntry{"manifest.json", manifest_bytes, MZ_NO_COMPRESSION},
        ZipFixtureEntry{"assets/sentinel.bin", sentinel, MZ_NO_COMPRESSION},
    };
    auto archive = make_zip(entries);
    const auto offset = stored_data_offset(archive, "assets/sentinel.bin");
    REQUIRE(offset < archive.size());
    archive[offset] ^= 0x20u;
    write_bytes(package_path, archive);

    assets::AssetManager manager;
    manager.mount_directory("project", root);
    auto resolved = runtime::resolve_running_game_source(manager, "project:/game.ntpkg");
    REQUIRE(resolved.has_value());
    (void)manager.replace_namespace("project", std::move(resolved.value_if()->project_mounts));
    const auto sentinel_read = manager.read_binary("project:/assets/sentinel.bin");
    REQUIRE_FALSE(sentinel_read);
    CHECK(sentinel_read.error.code == assets::asset_source_error_code::corrupt);

    std::filesystem::remove_all(root);
}

TEST_CASE("runtime package startup rejects corruption in a required metadata entry")
{
    const auto root = test_root("corrupt-game");
    const auto package_path = root / "game.ntpkg";
    const auto gameplay = minimal_gameplay();
    const auto gameplay_bytes = json_bytes(gameplay);
    const std::array declared = {
        std::pair<std::string, std::uint64_t>{"game", gameplay_bytes.size()},
    };
    const auto manifest_bytes = json_bytes(runtime_manifest(gameplay, declared));
    const std::array entries = {
        ZipFixtureEntry{"game", gameplay_bytes, MZ_NO_COMPRESSION},
        ZipFixtureEntry{"manifest.json", manifest_bytes, MZ_NO_COMPRESSION},
    };
    auto archive = make_zip(entries);
    const auto offset = stored_data_offset(archive, "game");
    REQUIRE(offset < archive.size());
    archive[offset] ^= 0x01u;
    write_bytes(package_path, archive);

    assets::AssetManager manager;
    manager.mount_directory("project", root);
    const auto resolved = runtime::resolve_running_game_source(manager, "project:/game.ntpkg");
    REQUIRE_FALSE(resolved.has_value());
    CHECK(has_code(resolved.error(), "content.runtime_package_invalid"));

    std::filesystem::remove_all(root);
}

TEST_CASE("materialized Android-style packages release and reload through path-backed sources",
          "[assets][residency-matrix]")
{
    const auto root = test_root("android-materialized");
    const auto materialized_root = root / "bootstrap";
    const auto package_path = materialized_root / "game.ntpkg";
    const auto gameplay = minimal_gameplay();
    const auto gameplay_bytes = json_bytes(gameplay);

    const auto write_package = [&](std::string_view value) {
        const auto payload = bytes(value);
        const std::array declared = {
            std::pair<std::string, std::uint64_t>{"game", gameplay_bytes.size()},
            std::pair<std::string, std::uint64_t>{"assets/reload.txt", payload.size()},
        };
        const auto manifest_bytes = json_bytes(runtime_manifest(gameplay, declared));
        const std::array entries = {
            ZipFixtureEntry{"game", gameplay_bytes, MZ_BEST_COMPRESSION},
            ZipFixtureEntry{"manifest.json", manifest_bytes, MZ_BEST_COMPRESSION},
            ZipFixtureEntry{"assets/reload.txt", payload, MZ_NO_COMPRESSION},
        };
        write_bytes(package_path, make_zip(entries));
    };

    assets::AssetManager manager;
    manager.mount_directory("project", materialized_root);
    write_package("first");
    auto first = runtime::resolve_running_game_source(manager, "project:/game.ntpkg");
    REQUIRE(first.has_value());
    CHECK(first.value_if()->project_mounts.front()->describe().find("ZIP read-only:path:") == 0);
    (void)manager.replace_namespace("project", std::move(first.value_if()->project_mounts));
    auto first_value = manager.read_text("project:/assets/reload.txt");
    REQUIRE(first_value);
    CHECK(*first_value.value == "first");

    manager.clear_namespace("project");
    write_package("second");
    manager.mount_directory("project", materialized_root);
    auto second = runtime::resolve_running_game_source(manager, "project:/game.ntpkg");
    REQUIRE(second.has_value());
    (void)manager.replace_namespace("project", std::move(second.value_if()->project_mounts));
    auto second_value = manager.read_text("project:/assets/reload.txt");
    REQUIRE(second_value);
    CHECK(*second_value.value == "second");

    std::filesystem::remove_all(root);
}
