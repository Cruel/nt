#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <noveltea/core/package_export.hpp>
#include <noveltea/core/player_bootstrap.hpp>

#include <array>
#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#define MINIZ_NO_ZLIB_APIS
#if __has_include(<miniz/miniz.h>)
#include <miniz/miniz.h>
#else
#include <miniz.h>
#endif

using namespace noveltea::core;

namespace {

void write_file(const std::filesystem::path& path, std::string_view contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    REQUIRE(file.good());
}

mz_uint16 method_for(mz_zip_archive& archive, const char* path)
{
    const int index = mz_zip_reader_locate_file(&archive, path, nullptr, 0);
    REQUIRE(index >= 0);
    mz_zip_archive_file_stat stat{};
    REQUIRE(mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(index), &stat));
    return stat.m_method;
}

} // namespace

TEST_CASE("runtime package notice source bytes are unchanged and pinned to their prepared revision")
{
    const auto root = std::filesystem::temp_directory_path() / "noveltea-notice-export-test";
    std::filesystem::remove_all(root);
    const std::string text = "Line 1\r\nLine 2: café\r\n";
    const auto notice_path = root / "NOTICE.md";
    write_file(notice_path, text);
    PackageExportOptions options;
    options.project_name = "Notice Test";
    options.project_version = "1.0.0";
    options.display = jsoncons::json::object();
    options.accessibility = jsoncons::json::object();
    options.file_entries.push_back({
        .source = notice_path,
        .package_path = "licenses/support/NOTICE.md",
        .storage = PackageExportStorage::Stored,
        .expected_sha256 = "sha256:" + sha256_hex(std::as_bytes(std::span(text))),
    });
    options.text_entries.push_back({.text = R"({"schema":"noveltea.project-notices","notices":[]})",
                                    .package_path = "licenses/index.json"});
    std::vector<std::byte> package;
    const auto output =
        ProjectPackageWriter::write_to_memory(jsoncons::json::object(), options, package);
    REQUIRE(output.success);
    mz_zip_archive zip{};
    REQUIRE(mz_zip_reader_init_mem(&zip, package.data(), package.size(), 0));
    size_t extracted_size = 0;
    void* original =
        mz_zip_reader_extract_file_to_heap(&zip, "licenses/support/NOTICE.md", &extracted_size, 0);
    REQUIRE(original != nullptr);
    CHECK(std::string(static_cast<const char*>(original), extracted_size) == text);
    mz_free(original);
    REQUIRE(mz_zip_reader_end(&zip));

    write_file(notice_path, text + "modified");
    const auto stale =
        ProjectPackageWriter::write_to_memory(jsoncons::json::object(), options, package);
    CHECK_FALSE(stale.success);
    CHECK(std::ranges::any_of(stale.diagnostics, [](const auto& issue) {
        return issue.message.find("changed since export preparation") != std::string::npos;
    }));
    std::filesystem::remove_all(root);
}

TEST_CASE("runtime package exporter writes canonical ZIP timestamps")
{
    PackageExportOptions options;
    options.project_name = "Deterministic Package";
    options.project_version = "1.0.0";
    options.display = jsoncons::json::object();
    options.accessibility = jsoncons::json::object();

    std::vector<std::byte> package;
    const auto result =
        ProjectPackageWriter::write_to_memory(jsoncons::json::object(), options, package);
    REQUIRE(result.success);

    mz_zip_archive archive{};
    REQUIRE(mz_zip_reader_init_mem(&archive, package.data(), package.size(), 0));
    const int index = mz_zip_reader_locate_file(&archive, "game", nullptr, 0);
    REQUIRE(index >= 0);
    mz_zip_archive_file_stat stat{};
    REQUIRE(mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(index), &stat));
    const auto* local = std::localtime(&stat.m_time);
    REQUIRE(local != nullptr);
    CHECK(local->tm_year == 80);
    CHECK(local->tm_mon == 0);
    CHECK(local->tm_mday == 1);
    CHECK(local->tm_hour == 0);
    CHECK(local->tm_min == 0);
    CHECK(local->tm_sec == 0);
    REQUIRE(mz_zip_reader_end(&archive));
}

TEST_CASE("runtime package exporter stores compressed media and long-form audio entries")
{
    const auto root =
        std::filesystem::temp_directory_path() / "noveltea-package-storage-policy-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    write_file(root / "voice.ogg", std::string(1024, 'o'));
    write_file(root / "voice.opus", std::string(1024, 'u'));
    write_file(root / "voice.mp3", std::string(1024, 'm'));
    write_file(root / "background.png", std::string(1024, 'p'));
    write_file(root / "photo.jpg", std::string(1024, 'j'));
    write_file(root / "photo.jpeg", std::string(1024, 'e'));
    write_file(root / "background.webp", std::string(1024, 'w'));
    write_file(root / "theme.wav", std::string(4096, 'm'));
    write_file(root / "config.json", std::string(4096, 'j'));

    PackageExportOptions options;
    options.project_name = "Storage Policy";
    options.project_version = "1.0.0";
    options.display = jsoncons::json::object();
    options.accessibility = jsoncons::json::object();
    options.file_entries = {
        PackageExportFileEntry{root / "voice.ogg", "audio/voice.ogg"},
        PackageExportFileEntry{root / "voice.opus", "audio/voice.opus"},
        PackageExportFileEntry{root / "voice.mp3", "audio/voice.mp3"},
        PackageExportFileEntry{root / "background.png", "textures/background.png"},
        PackageExportFileEntry{root / "photo.jpg", "textures/photo.jpg"},
        PackageExportFileEntry{root / "photo.jpeg", "textures/photo.jpeg"},
        PackageExportFileEntry{root / "background.webp", "textures/background.webp"},
        PackageExportFileEntry{root / "theme.wav", "music/theme.wav"},
        PackageExportFileEntry{root / "config.json", "data/config.json"},
    };

    std::vector<std::byte> package;
    const auto result =
        ProjectPackageWriter::write_to_memory(jsoncons::json::object(), options, package);
    REQUIRE(result.success);

    mz_zip_archive archive{};
    REQUIRE(mz_zip_reader_init_mem(&archive, package.data(), package.size(), 0));
    constexpr std::array stored_paths = {
        "audio/voice.ogg",          "audio/voice.opus",   "audio/voice.mp3",
        "textures/background.png",  "textures/photo.jpg", "textures/photo.jpeg",
        "textures/background.webp", "music/theme.wav",
    };
    for (const char* path : stored_paths)
        CHECK(method_for(archive, path) == 0);
    CHECK(method_for(archive, "data/config.json") != 0);
    REQUIRE(mz_zip_reader_end(&archive));

    std::filesystem::remove_all(root);
}

TEST_CASE("runtime package exporter honors semantic streaming storage at arbitrary asset paths")
{
    const auto root =
        std::filesystem::temp_directory_path() / "noveltea-package-streaming-storage-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    write_file(root / "theme.wav", std::string(4096, 'w'));
    write_file(root / "voice.flac", std::string(4096, 'f'));
    write_file(root / "ambience.m4a", std::string(4096, 'a'));

    PackageExportOptions options;
    options.project_name = "Streaming Storage";
    options.project_version = "1.0.0";
    options.display = jsoncons::json::object();
    options.accessibility = jsoncons::json::object();
    options.file_entries = {
        PackageExportFileEntry{root / "theme.wav", "assets/audio/theme.wav",
                               PackageExportStorage::Stored},
        PackageExportFileEntry{root / "voice.flac", "assets/audio/voice.flac",
                               PackageExportStorage::Stored},
        PackageExportFileEntry{root / "ambience.m4a", "assets/audio/ambience.m4a",
                               PackageExportStorage::Stored},
    };
    options.required_seekable_paths = {
        "assets/audio/theme.wav",
        "assets/audio/voice.flac",
        "assets/audio/ambience.m4a",
    };

    std::vector<std::byte> package;
    const auto result =
        ProjectPackageWriter::write_to_memory(jsoncons::json::object(), options, package);
    REQUIRE(result.success);

    mz_zip_archive archive{};
    REQUIRE(mz_zip_reader_init_mem(&archive, package.data(), package.size(), 0));
    for (const char* path :
         {"assets/audio/theme.wav", "assets/audio/voice.flac", "assets/audio/ambience.m4a"}) {
        CHECK(method_for(archive, path) == 0);
    }
    REQUIRE(mz_zip_reader_end(&archive));

    std::filesystem::remove_all(root);
}

TEST_CASE("runtime package exporter rejects compressed entries required for streaming")
{
    const auto root =
        std::filesystem::temp_directory_path() / "noveltea-package-streaming-validation-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    write_file(root / "theme.wav", std::string(4096, 'w'));

    PackageExportOptions options;
    options.project_name = "Streaming Validation";
    options.project_version = "1.0.0";
    options.display = jsoncons::json::object();
    options.accessibility = jsoncons::json::object();
    options.file_entries = {
        PackageExportFileEntry{root / "theme.wav", "assets/audio/theme.wav",
                               PackageExportStorage::Compressed},
    };
    options.required_seekable_paths = {"assets/audio/theme.wav"};

    std::vector<std::byte> package;
    const auto result =
        ProjectPackageWriter::write_to_memory(jsoncons::json::object(), options, package);
    CHECK_FALSE(result.success);
    CHECK(package.empty());
    REQUIRE_FALSE(result.diagnostics.empty());
    CHECK(result.diagnostics.back().category == "audio");
    CHECK(result.diagnostics.back().path == "assets/audio/theme.wav");

    std::filesystem::remove_all(root);
}

TEST_CASE("runtime package exporter packages one stored stream for deduplicated video motions")
{
    const auto root =
        std::filesystem::temp_directory_path() / "noveltea-package-dedup-prepared-media-test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const std::string video_hash(64, 'd');
    const std::string alpha_hash(64, 'e');
    const std::string video_path = "assets/.prepared-media/" + video_hash + "/opaque.webm";
    const std::string alpha_path = "assets/.prepared-media/" + alpha_hash + "/alpha.webp";
    const std::string video_bytes = "VP9-DEDUP-PAYLOAD";
    const std::string alpha_bytes = "WEBP-ALPHA-PAYLOAD";
    write_file(root / "opaque.webm", video_bytes);
    write_file(root / "alpha.webp", alpha_bytes);

    const jsoncons::json manifest = jsoncons::json::object(
        {{"schema", "noveltea.private.prepared-media"},
         {"version", 1},
         {"videos",
          jsoncons::json::array({jsoncons::json::object(
              {{"assetId", "video-source"},
               {"representation", "opaque-vp9-webm"},
               {"contentHash", video_hash},
               {"browserVideo",
                jsoncons::json::object({{"path", video_path}, {"width", 96}, {"height", 64}})},
               {"alphaWebp", jsoncons::json::object({{"contentHash", alpha_hash},
                                                     {"path", alpha_path},
                                                     {"width", 96},
                                                     {"height", 64}})},
               {"samples",
                jsoncons::json::array({jsoncons::json::object({{"durationMs", 500}})})}})})}});

    PackageExportOptions options;
    options.project_name = "Dedup Prepared Media";
    options.project_version = "1.0.0";
    options.display = jsoncons::json::object();
    options.accessibility = jsoncons::json::object();
    options.file_entries = {
        PackageExportFileEntry{
            .source = root / "opaque.webm",
            .package_path = video_path,
            .storage = PackageExportStorage::Stored,
            .expected_sha256 = "sha256:" + sha256_hex(std::as_bytes(std::span(video_bytes))),
        },
        PackageExportFileEntry{
            .source = root / "alpha.webp",
            .package_path = alpha_path,
            .storage = PackageExportStorage::Stored,
            .expected_sha256 = "sha256:" + sha256_hex(std::as_bytes(std::span(alpha_bytes))),
        },
    };
    options.text_entries = {
        PackageExportTextEntry{
            .text = json_access::dump(manifest),
            .package_path = "assets/.prepared-media/manifest.json",
            .storage = PackageExportStorage::Compressed,
        },
    };

    std::vector<std::byte> package;
    const auto result =
        ProjectPackageWriter::write_to_memory(jsoncons::json::object(), options, package);
    REQUIRE(result.success);
    CHECK(result.diagnostics.empty());

    mz_zip_archive archive{};
    REQUIRE(mz_zip_reader_init_mem(&archive, package.data(), package.size(), 0));
    CHECK(method_for(archive, video_path.c_str()) == 0);
    CHECK(method_for(archive, alpha_path.c_str()) == 0);
    int video_entries = 0;
    int alpha_entries = 0;
    const auto total = mz_zip_reader_get_num_files(&archive);
    for (mz_uint i = 0; i < total; ++i) {
        mz_zip_archive_file_stat stat{};
        REQUIRE(mz_zip_reader_file_stat(&archive, i, &stat));
        if (video_path == stat.m_filename)
            ++video_entries;
        if (alpha_path == stat.m_filename)
            ++alpha_entries;
    }
    CHECK(video_entries == 1);
    CHECK(alpha_entries == 1);
    REQUIRE(mz_zip_reader_end(&archive));
    std::filesystem::remove_all(root);
}
