#include "native_focused_preview_preparation.hpp"
#include <noveltea/core/player_bootstrap.hpp>

#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace noveltea;

void require(bool condition, std::string message)
{
    if (!condition)
        throw std::runtime_error(std::move(message));
}

struct Fixture {
    fs::path directory =
        fs::temp_directory_path() /
        ("noveltea-focused-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Fixture(const fs::path& source)
    {
        fs::create_directory(directory);
        fs::permissions(directory, fs::perms::owner_all, fs::perm_options::replace);
        fs::copy(source, directory / "project", fs::copy_options::recursive);
        fs::create_directory(directory / "private");
    }
    ~Fixture()
    {
        std::error_code ignored;
        fs::remove_all(directory, ignored);
    }
};
} // namespace

int main(int argc, char** argv)
{
    try {
        require(argc == 2 || argc == 3, "Expected spatial-reference-a and optional 3D fixture.");
        Fixture fixture(argv[1]);
        const auto root = fixture.directory / "project";
        const auto staging = fixture.directory / "private";
        std::ofstream(root / "records/stages/layered-pan.yaml", std::ios::trunc) << "broken: [\n";
        std::string error;
        const auto session = authoring::ProjectSession::open_editor(root, error);
        require(session != nullptr, error);
        const auto snapshot = session->prepare_focused_working(0, "stage", "layered");
        require(snapshot.accepted, snapshot.error);
        cli::FocusedStageOptions options{
            .id = "layered", .request_id = "fixture", .width = 640, .height = 480};
        auto result = cli::prepare_focused_stage(snapshot, root, staging, options);
        std::string diagnostics;
        for (const auto& item : result.diagnostics)
            diagnostics += item.message + "\n";
        require(result.exit_code == 0 && result.prepared.has_value(), diagnostics);
        const auto& prepared = *result.prepared;
        require(prepared.width == 640 && prepared.height == 360 &&
                    prepared.source_revision.starts_with("sha256:") &&
                    prepared.request.record_id == "layered" && !prepared.request.room_adapter,
                "Focused Stage dimensions or request identity mismatch.");
        require(prepared.request.resources.size() >= 6,
                "Missing pinned assets or custom Shader outputs.");
        for (const auto& entry : prepared.request.resources) {
            const auto path = prepared.resource_root / entry.logical_path.substr(9);
            std::ifstream input(path, std::ios::binary);
            const std::string bytes{std::istreambuf_iterator<char>(input),
                                    std::istreambuf_iterator<char>()};
            const auto hash =
                "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
            require(input.is_open() && bytes.size() == entry.byte_size &&
                        hash == entry.content_hash,
                    "Staged resource digest mismatch: " + entry.logical_path);
        }
        require(!fs::exists(staging / "sources") &&
                    !fs::exists(prepared.resource_root / "records") &&
                    cli::verify_focused_source_revisions(snapshot, root),
                "Focused preparation retained scratch sources or lost source proof.");
        const auto repeated_dir = fixture.directory / "repeated";
        fs::create_directory(repeated_dir);
        const auto repeated = cli::prepare_focused_stage(snapshot, root, repeated_dir, options);
        require(repeated.prepared && repeated.prepared->request_wire == prepared.request_wire,
                "Repeated fixed-input preparation produced a different document or manifest.");
        const auto image = root / "assets/images/red.png";
        std::ofstream(image, std::ios::binary | std::ios::app) << "drift";
        require(!cli::verify_focused_source_revisions(snapshot, root),
                "Changed Asset was accepted as current.");
        const auto second = fixture.directory / "retry";
        fs::create_directory(second);
        const auto stale = cli::prepare_focused_stage(snapshot, root, second, options);
        require(stale.exit_code == 5 && !stale.prepared && fs::is_empty(second),
                "Stale focused preparation published resources.");
        if (argc == 3) {
            Fixture world(argv[2]);
            const auto world_root = world.directory / "project";
            const auto world_session = authoring::ProjectSession::open_editor(world_root, error);
            require(world_session != nullptr, error);
            const auto world_snapshot = world_session->prepare_focused_working(0, "stage", "world");
            require(world_snapshot.accepted, world_snapshot.error);
            options.id = "world";
            const auto world_result = cli::prepare_focused_stage(
                world_snapshot, world_root, world.directory / "private", options);
            diagnostics.clear();
            for (const auto& item : world_result.diagnostics)
                diagnostics += item.message + "\n";
            require(world_result.prepared.has_value(), diagnostics);
            const auto& data = world_result.prepared->request_wire.at("data");
            require(data.at("stages").size() == 1 &&
                        data.at("stages").at(0).at("space") == "world-3d" &&
                        data.at("layouts").size() == 1 &&
                        data.at("layouts").at(0).at("layoutId") == "monitor" &&
                        !data.at("layouts").at(0).at("rml").at("text").get<std::string>().empty(),
                    "World Stage omitted its integral LayoutSurface document.");
        }
        std::cout << "Focused Stage preparation certification passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
