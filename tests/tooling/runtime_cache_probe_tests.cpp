#include "tooling_native_c.h"

#include <noveltea/core/player_bootstrap.hpp>

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <chrono>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace {

using Json = jsoncons::json;

struct TempRoot {
    explicit TempRoot(std::filesystem::path root_path) : path(std::move(root_path)) {}
    TempRoot(const TempRoot&) = delete;
    TempRoot& operator=(const TempRoot&) = delete;
    TempRoot(TempRoot&& other) noexcept : path(std::move(other.path)) { other.path.clear(); }
    TempRoot& operator=(TempRoot&&) = delete;

    ~TempRoot()
    {
        if (path.empty())
            return;
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }

    std::filesystem::path path;
};

TempRoot temp_root()
{
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path =
        std::filesystem::temp_directory_path() / ("noveltea-cache-probe-" + std::to_string(nonce));
    std::filesystem::create_directories(path);
    return TempRoot{path};
}

void write_text(const std::filesystem::path& path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    REQUIRE(output.good());
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    REQUIRE(output.good());
}

std::optional<std::string> read_text(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::string sha256_prefixed(std::string_view text)
{
    return "sha256:" +
           noveltea::core::sha256_hex(std::as_bytes(std::span(text.data(), text.size())));
}

Json invoke(const auto& function, const Json& request)
{
    const auto text = noveltea::core::json_access::dump(request);
    std::vector<std::uint8_t> response(64 * 1024);
    const auto required = function(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(),
                                   response.data(), response.size());
    REQUIRE(required <= response.size());
    return noveltea::core::json_access::parse(
               std::string(reinterpret_cast<const char*>(response.data()),
                           static_cast<std::size_t>(required)))
        .value();
}

Json metadata(const std::filesystem::path& path)
{
    auto result = invoke(noveltea_tooling_path_metadata_json,
                         Json(Json::object({{"path", path.generic_string()}})));
    REQUIRE(result["ok"] == true);
    REQUIRE(result["kind"] == "file");
    return result;
}

Json input_entry(const std::filesystem::path& root, std::string_view relative)
{
    const auto info = metadata(root / std::filesystem::path(relative));
    return jsoncons::json::object({{"path", relative},
                                   {"byteSize", info["byteSize"]},
                                   {"mtimeNanoseconds", info["mtimeNanoseconds"]}});
}

Json canonical_scopes()
{
    return Json::array(
        {jsoncons::json::object(
             {{"root", "records"},
              {"extensions", Json::array({".yaml", ".json", ".lua", ".rcss", ".rml"})},
              {"excludedPrefixes", Json::array({"records/tests/"})}}),
         jsoncons::json::object({{"root", "scripts"},
                                 {"extensions", Json::array({".lua"})},
                                 {"excludedPrefixes", Json::array()}}),
         jsoncons::json::object({{"root", "i18n"},
                                 {"extensions", Json::array({".yaml", ".json"})},
                                 {"excludedPrefixes", Json::array()}}),
         jsoncons::json::object({{"root", "speech"},
                                 {"extensions", Json::array({".json"})},
                                 {"excludedPrefixes", Json::array()}})});
}

void create_cache(const std::filesystem::path& root)
{
    const std::string project = "schema: noveltea.project.workspace\nschemaVersion: 1\n";
    const std::string test = "id: smoke\n";
    write_text(root / "project.yaml", project);
    write_text(root / "records/tests/smoke.yaml", test);

    // A cache hit must prove a genuinely engine-decodable compiled wire, not
    // the incomplete schema-only placeholder that older probe tests accepted.
    const auto compiled_text =
        read_text(std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                  "editor/src/renderer/test/fixtures/compiled-project-golden/minimal.json");
    REQUIRE(compiled_text.has_value());
    const auto compiled = noveltea::core::json_access::parse(*compiled_text).value();
    const std::string artifact = noveltea::core::json_access::dump(Json(
        Json::object({{"schema", "noveltea.prepared-runtime-artifact"},
                      {"compiledProject", compiled},
                      {"gameplayJson", noveltea::core::json_access::dump(compiled)},
                      {"fileEntries", Json::array()},
                      {"packageOptions",
                       jsoncons::json::object({{"fileEntries", Json::array()},
                                               {"requiredShaderBinaryPaths", Json::array()}})}})));
    const std::string catalog =
        R"({"schema":"noveltea.runtime-test-catalog","entries":[{"id":"smoke","status":"runnable","runner":"runtime","spec":{}}]})";
    const std::string generation = "11111111-1111-4111-8111-111111111111";
    const auto directory = root / ".noveltea/cache/runtime/generations" / generation;
    write_text(directory / "artifact.json", artifact);
    write_text(directory / "tests.json", catalog);

    const Json manifest = jsoncons::json::object({
        {"schema", "noveltea.runtime-build-cache"},
        {"variant", "canonical-runtime"},
        {"compilerIdentity", "test-compiler"},
        {"projectWorkspace",
         jsoncons::json::object({{"schema", "noveltea.project.workspace"}, {"formatVersion", 1}})},
        {"compiledProject",
         jsoncons::json::object({{"schema", "noveltea.compiled.project"}, {"formatVersion", 1}})},
        {"preparedArtifactSchema", "noveltea.prepared-runtime-artifact"},
        {"discoveryScopes", canonical_scopes()},
        {"authoringDiagnostics", Json::array()},
        {"inputs", Json::array({input_entry(root, "project.yaml")})},
        {"artifactFile", "artifact.json"},
        {"artifactSha256", sha256_prefixed(artifact)},
        {"testCatalog",
         jsoncons::json::object(
             {{"inputs", Json::array({input_entry(root, "records/tests/smoke.yaml")})},
              {"catalogFile", "tests.json"},
              {"catalogSha256", sha256_prefixed(catalog)}})},
    });
    write_text(directory / "manifest.json", noveltea::core::json_access::dump(manifest));
    write_text(root / ".noveltea/cache/runtime/current", generation + "\n");
}

} // namespace

TEST_CASE("native runtime cache probe admits a fresh canonical generation")
{
    auto root = temp_root();
    create_cache(root.path);
    const auto result = invoke(noveltea_tooling_probe_runtime_cache_json,
                               jsoncons::json::object({{"projectRoot", root.path.generic_string()},
                                                       {"compilerIdentity", "test-compiler"}}));
    REQUIRE(result["ok"] == true);
    CHECK(result["status"] == "hit");
    CHECK(result["reason"] == "current-generation-valid");
    CHECK(result["testCatalogStatus"] == "hit");
    CHECK(result["testCatalogReason"] == "current-test-catalog-valid");
    CHECK(result["catalog"]["entries"][0]["id"] == "smoke");
    CHECK(result["artifact"]["compiledProject"]["schema"] == "noveltea.compiled.project");
}

TEST_CASE("native runtime cache probe does not admit the retired JSON Project owner")
{
    auto root = temp_root();
    create_cache(root.path);
    std::filesystem::rename(root.path / "project.yaml", root.path / "project.json");

    const auto result = invoke(noveltea_tooling_probe_runtime_cache_json,
                               jsoncons::json::object({{"projectRoot", root.path.generic_string()},
                                                       {"compilerIdentity", "test-compiler"}}));
    REQUIRE(result["ok"] == true);
    CHECK(result["status"] == "unusable");
    CHECK(result["reason"] == "project-manifest-unavailable");
}

TEST_CASE(
    "native runtime cache admission uses exact metadata without hashing authored source bytes")
{
    auto root = temp_root();
    create_cache(root.path);
    const auto project_path = root.path / "project.yaml";
    const auto timestamp = std::filesystem::last_write_time(project_path);
    write_text(project_path, "schema: noveltea.project.workspace\nschemaVersion: 2\n");
    std::filesystem::last_write_time(project_path, timestamp);

    const auto result = invoke(noveltea_tooling_probe_runtime_cache_json,
                               jsoncons::json::object({{"projectRoot", root.path.generic_string()},
                                                       {"compilerIdentity", "test-compiler"}}));
    REQUIRE(result["ok"] == true);
    CHECK(result["status"] == "hit");
}

TEST_CASE("native runtime cache probe preserves a runtime hit when authored Test content is stale")
{
    auto root = temp_root();
    create_cache(root.path);
    write_text(root.path / "records/tests/smoke.yaml", "id: smoke\nchanged: true\n");
    const auto result = invoke(noveltea_tooling_probe_runtime_cache_json,
                               jsoncons::json::object({{"projectRoot", root.path.generic_string()},
                                                       {"compilerIdentity", "test-compiler"}}));
    REQUIRE(result["ok"] == true);
    CHECK(result["status"] == "hit");
    CHECK(result["reason"] == "current-runtime-generation-valid");
    CHECK(result["testCatalogStatus"] == "stale");
    CHECK(result["testCatalogReason"] == "test-input-metadata-changed");
    CHECK(result["artifact"]["compiledProject"]["schema"] == "noveltea.compiled.project");
    CHECK_FALSE(result.contains("catalog"));
}

TEST_CASE("native runtime cache probe preserves a runtime hit when the test catalog is corrupt")
{
    auto root = temp_root();
    create_cache(root.path);
    const auto generation =
        read_text(root.path / ".noveltea/cache/runtime/current").value_or(std::string{});
    auto trimmed = generation;
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back())))
        trimmed.pop_back();
    write_text(root.path / ".noveltea/cache/runtime/generations" / trimmed / "tests.json",
               "{broken");

    const auto result = invoke(noveltea_tooling_probe_runtime_cache_json,
                               jsoncons::json::object({{"projectRoot", root.path.generic_string()},
                                                       {"compilerIdentity", "test-compiler"}}));
    REQUIRE(result["ok"] == true);
    CHECK(result["status"] == "hit");
    CHECK(result["reason"] == "current-runtime-generation-valid");
    CHECK(result["testCatalogStatus"] == "unusable");
    CHECK(result["testCatalogReason"] == "test-catalog-digest-mismatch");
    CHECK(result["artifact"]["compiledProject"]["schema"] == "noveltea.compiled.project");
    CHECK_FALSE(result.contains("catalog"));
}

TEST_CASE("native runtime cache probe treats malformed typed manifest fields as unusable")
{
    auto root = temp_root();
    create_cache(root.path);
    const auto generation =
        read_text(root.path / ".noveltea/cache/runtime/current").value_or(std::string{});
    auto trimmed = generation;
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back())))
        trimmed.pop_back();
    const auto manifest_path =
        root.path / ".noveltea/cache/runtime/generations" / trimmed / "manifest.json";
    auto manifest =
        noveltea::core::json_access::parse(read_text(manifest_path).value_or("{}")).value();
    manifest["schema"] = 17;
    write_text(manifest_path, noveltea::core::json_access::dump(manifest));

    const auto result = invoke(noveltea_tooling_probe_runtime_cache_json,
                               jsoncons::json::object({{"projectRoot", root.path.generic_string()},
                                                       {"compilerIdentity", "test-compiler"}}));
    REQUIRE(result["ok"] == true);
    CHECK(result["status"] == "unusable");
    CHECK(result["reason"] == "manifest-invalid");
}

#if !defined(_WIN32)
TEST_CASE("native runtime cache probe rejects a non-regular plausible source candidate")
{
    auto root = temp_root();
    create_cache(root.path);
    const auto fifo = root.path / "scripts/new.lua";
    std::filesystem::create_directories(fifo.parent_path());
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);

    const auto result = invoke(noveltea_tooling_probe_runtime_cache_json,
                               jsoncons::json::object({{"projectRoot", root.path.generic_string()},
                                                       {"compilerIdentity", "test-compiler"}}));
    REQUIRE(result["ok"] == true);
    CHECK(result["status"] == "stale");
    CHECK(result["reason"] == "discovery-inputs-changed");
}
#endif
