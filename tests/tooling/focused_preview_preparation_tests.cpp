#include "native_focused_preview_preparation.hpp"
#include <noveltea/core/json_access.hpp>
#include "native_focused_room_projection.hpp"
#include "native_authoring_messages.hpp"
#include "native_runtime_media.hpp"
#include "native_runtime_physical.hpp"
#include "pseudo_localization.hpp"
#include "source_authority.hpp"
#include <noveltea/core/player_bootstrap.hpp>
#include <noveltea/core/editor_runtime_protocol.hpp>
#include <noveltea/core/prepared_model_codec.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numbers>
#include <span>
#include <sstream>
#include <stdexcept>
#include <thread>
#if !defined(_WIN32)
#include <cerrno>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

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

#if !defined(_WIN32)
struct ScopedEnv {
    std::string name;
    std::optional<std::string> previous;
    ScopedEnv(std::string key, const std::string& value) : name(std::move(key))
    {
        if (const auto* old = std::getenv(name.c_str()))
            previous = std::string(old);
        ::setenv(name.c_str(), value.c_str(), 1);
    }
    ~ScopedEnv()
    {
        if (previous)
            ::setenv(name.c_str(), previous->c_str(), 1);
        else
            ::unsetenv(name.c_str());
    }
};

std::string read_file_bytes(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    require(bool(input), "Could not read file: " + path.string());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void write_file_bytes(const fs::path& path, std::string_view bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    require(bool(output), "Could not write file: " + path.string());
}

struct FfmpegCounts {
    int video_encodes = 0;
    int alpha_encodes = 0;
    int probes = 0;
    int versions = 0;
};

FfmpegCounts parse_ffmpeg_counts(const fs::path& log_path)
{
    FfmpegCounts counts;
    if (!fs::is_regular_file(log_path))
        return counts;
    std::istringstream lines(read_file_bytes(log_path));
    std::string line;
    while (std::getline(lines, line)) {
        if (line == "video_encode")
            ++counts.video_encodes;
        else if (line == "alpha_encode")
            ++counts.alpha_encodes;
        else if (line == "probe")
            ++counts.probes;
        else if (line == "version")
            ++counts.versions;
    }
    return counts;
}

jsoncons::json make_empty_media_artifact()
{
    return jsoncons::json::object(
        {{"fileEntries", jsoncons::json::array()},
         {"diagnostics", jsoncons::json::array()},
         {"packageOptions", jsoncons::json::object({{"fileEntries", jsoncons::json::array()},
                                                    {"textEntries", jsoncons::json::array()}})},
         {"manifestPreview", jsoncons::json::object({{"entryCount", 0}, {"assetCount", 0}})}});
}

jsoncons::json extract_prepared_manifest(const jsoncons::json& artifact)
{
    for (const auto& entry : artifact.at("packageOptions").at("textEntries").array_range()) {
        if (entry.at("packagePath") == "assets/.prepared-media/manifest.json")
            return core::json_access::parse(entry.at("text").as<std::string>()).value();
    }
    throw std::runtime_error("Missing assets/.prepared-media/manifest.json in prepared artifact.");
}

jsoncons::json make_video_project(const std::string& source_path,
                                  const jsoncons::json& animations_obj)
{
    return jsoncons::json::object(
        {{"assets",
          jsoncons::json::object(
              {{"opaque-colors",
                jsoncons::json::object(
                    {{"data",
                      jsoncons::json::object(
                          {{"kind", "video"},
                           {"source", jsoncons::json::object({{"path", source_path}})}})}})}})},
         {"animations", animations_obj}});
}

jsoncons::json make_animation_record(const std::string& label, int width, int height,
                                     const jsoncons::json& motions)
{
    return jsoncons::json::object(
        {{"data", jsoncons::json::object(
                      {{"label", label},
                       {"canvas", jsoncons::json::object({{"width", width}, {"height", height}})},
                       {"motions", motions}})}});
}

jsoncons::json make_video_motion(const std::string& id, int start_ms, int end_ms)
{
    return jsoncons::json::object(
        {{"id", id},
         {"kind", "video"},
         {"video",
          jsoncons::json::object({{"$ref", jsoncons::json::object({{"id", "opaque-colors"}})}})},
         {"sourceRange", jsoncons::json::object({{"startMs", start_ms}, {"endMs", end_ms}})}});
}

int run_prepare_video_child(const fs::path& request_file)
{
    const auto request = core::json_access::parse(read_file_bytes(request_file)).value();
    const auto root = fs::path(request.at("root").as<std::string>());
    const auto output_file = fs::path(request.at("output").as<std::string>());
    auto artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(artifact, request.at("project"),
                                      request.at("sourceRevisions"), root, {});
    write_file_bytes(output_file, core::json_access::dump(artifact));
    return 0;
}

void run_child_process(const fs::path& exe, const fs::path& req_file, pid_t& out_pid)
{
    const pid_t pid = ::fork();
    require(pid >= 0, "Failed to fork cross-process prepared-media child.");
    if (pid == 0) {
        std::string exe_str = exe.string();
        std::string flag = "--prepare-video-child";
        std::string req_str = req_file.string();
        char* child_argv[] = {exe_str.data(), flag.data(), req_str.data(), nullptr};
        ::execv(exe_str.c_str(), child_argv);
        ::_exit(127);
    }
    out_pid = pid;
}

void wait_child_success(pid_t pid, const char* label)
{
    int status = 0;
    require(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
            std::string("Cross-process prepared-media child failed: ") + label);
}

void run_ffmpeg_direct(const fs::path& ffmpeg, const std::vector<std::string>& args)
{
    const pid_t pid = ::fork();
    require(pid >= 0, "Failed to fork FFmpeg fixture helper.");
    if (pid == 0) {
        std::vector<char*> argv;
        std::string bin = ffmpeg.string();
        argv.push_back(bin.data());
        std::vector<std::string> owned = args;
        for (auto& arg : owned)
            argv.push_back(arg.data());
        argv.push_back(nullptr);
        ::execv(bin.c_str(), argv.data());
        ::_exit(127);
    }
    int status = 0;
    require(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0,
            "Direct FFmpeg fixture command failed.");
}

void certify_shared_verified_video_encodes(const fs::path& self_exe, const fs::path& projects_dir)
{
    const auto feature_lab = projects_dir / "feature-lab";
    const auto video_fixture = feature_lab / "assets/video/opaque-colors.mp4";
    if (!fs::is_regular_file(video_fixture))
        return;
    fs::path real_ffmpeg;
    if (const auto* env_ffmpeg = std::getenv("NOVELTEA_FFMPEG"); env_ffmpeg && *env_ffmpeg)
        real_ffmpeg = env_ffmpeg;
    else
        real_ffmpeg =
            projects_dir.parent_path().parent_path() / "build/cli/linux/tools/ffmpeg/bin/ffmpeg";
    if (!fs::is_regular_file(real_ffmpeg)) {
        std::cout << "Skipping shared video encode certification (pinned FFmpeg unavailable).\n";
        return;
    }

    const auto scratch =
        fs::temp_directory_path() /
        ("noveltea-shared-video-cert-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct ScratchGuard {
        fs::path path;
        ~ScratchGuard()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } guard{scratch};
    fs::create_directories(scratch);
    ScopedEnv isolated_user_config("NOVELTEA_USER_CONFIG_ROOT", (scratch / "config").string());
    const auto project_root = scratch / "project";
    fs::copy(feature_lab, project_root, fs::copy_options::recursive);
    fs::remove_all(project_root / ".noveltea");

    const auto log_path = scratch / "ffmpeg-invocations.log";
    const auto delay_file = scratch / "encode-delay-ms";
    const auto signal_file = scratch / "encode-started";
    const auto release_file = scratch / "encode-release";
    const auto wrapper = scratch / "counting-ffmpeg.sh";
    write_file_bytes(wrapper, "#!/usr/bin/env bash\n"
                              "set -euo pipefail\n"
                              "REAL_FFMPEG=\"" +
                                  real_ffmpeg.string() +
                                  "\"\n"
                                  "LOG_PATH=\"" +
                                  log_path.string() +
                                  "\"\n"
                                  "DELAY_FILE=\"" +
                                  delay_file.string() +
                                  "\"\n"
                                  "SIGNAL_FILE=\"" +
                                  signal_file.string() +
                                  "\"\n"
                                  "RELEASE_FILE=\"" +
                                  release_file.string() +
                                  "\"\n"
                                  "kind=\"other\"\n"
                                  "prev=\"\"\n"
                                  "for arg in \"$@\"; do\n"
                                  "  if [[ \"$arg\" == \"-version\" ]]; then kind=\"version\"; fi\n"
                                  "  if [[ \"$prev\" == \"-c:v\" && \"$arg\" == \"libvpx-vp9\" ]]; "
                                  "then kind=\"video_encode\"; fi\n"
                                  "  if [[ \"$prev\" == \"-c:v\" && \"$arg\" == \"libwebp_anim\" "
                                  "]]; then kind=\"alpha_encode\"; fi\n"
                                  "  if [[ \"$prev\" == \"-f\" && \"$arg\" == \"null\" && "
                                  "\"$kind\" == \"other\" ]]; then kind=\"probe\"; fi\n"
                                  "  prev=\"$arg\"\n"
                                  "done\n"
                                  "echo \"$kind\" >> \"$LOG_PATH\"\n"
                                  "if [[ \"$kind\" == \"video_encode\" ]]; then\n"
                                  "  if [[ -f \"$DELAY_FILE\" ]]; then\n"
                                  "    touch \"$SIGNAL_FILE\"\n"
                                  "    ms=$(cat \"$DELAY_FILE\")\n"
                                  "    if [[ \"$ms\" == \"wait\" ]]; then\n"
                                  "      for _ in $(seq 1 100); do\n"
                                  "        [[ -f \"$RELEASE_FILE\" ]] && break\n"
                                  "        sleep 0.05\n"
                                  "      done\n"
                                  "    else\n"
                                  "      sleep \"$ms\"\n"
                                  "    fi\n"
                                  "  fi\n"
                                  "fi\n"
                                  "exec \"$REAL_FFMPEG\" \"$@\"\n");
    fs::permissions(wrapper, fs::perms::owner_all, fs::perm_options::replace);
    ScopedEnv env_ffmpeg("NOVELTEA_FFMPEG", wrapper.string());

    const auto reset_counts = [&]() {
        std::error_code ignored;
        fs::remove(log_path, ignored);
    };

    const std::string video_rel = "assets/video/opaque-colors.mp4";
    const auto original_video_bytes = read_file_bytes(project_root / video_rel);
    const auto original_rev = authoring::exact_source_revision(original_video_bytes);
    jsoncons::json revisions = jsoncons::json::object({{video_rel, original_rev}});

    // 1. Cold focused preview miss encodes once and populates the verified cache.
    reset_counts();
    std::string open_error;
    auto session = authoring::ProjectSession::open(project_root, open_error);
    require(bool(session),
            "Could not open Feature Lab copy for shared video checks: " + open_error);
    const auto anim_snapshot =
        session->prepare_focused_working(0, "animation", "opaque-color-loop");
    require(anim_snapshot.accepted, anim_snapshot.error);
    const auto focused_dir_1 = scratch / "focused-1";
    fs::create_directory(focused_dir_1);
    cli::FocusedStageOptions anim_opts{.id = "opaque-color-loop", .request_id = "video-cold"};
    anim_opts.subject = "animation";
    const auto focused_1 =
        cli::prepare_focused_stage(anim_snapshot, project_root, focused_dir_1, anim_opts);
    require(focused_1.prepared.has_value(), "Cold focused Animation video preparation failed.");
    const auto cold_counts = parse_ffmpeg_counts(log_path);
    require(cold_counts.video_encodes == 1 && cold_counts.probes >= 2,
            "Cold focused preview must run exactly 1 full video encode separately from probes.");

    // 2. Saved export uses its own delivery recipe and deduplicates motions.
    reset_counts();
    auto target_fps_motion = make_video_motion("fps-motion", 500, 1500);
    target_fps_motion["frameSampling"] = jsoncons::json::object(
        {{"mode", "target-fps"},
         {"fps", jsoncons::json::object({{"numerator", 30000}, {"denominator", 1001}})}});
    auto retain_motion = make_video_motion("retain-motion", 500, 2000);
    retain_motion["frameSampling"] =
        jsoncons::json::object({{"mode", "retain-percent"}, {"percent", 50}});
    const auto shared_project = make_video_project(
        video_rel,
        jsoncons::json::object(
            {{"opaque-color-loop",
              make_animation_record(
                  "Original Label", 96, 64,
                  jsoncons::json::array({make_video_motion("colors", 500, 2500),
                                         make_video_motion("short-trim", 500, 1200)}))},
             {"other-animation",
              make_animation_record("Second Canvas", 160, 160,
                                    jsoncons::json::array({std::move(target_fps_motion),
                                                           std::move(retain_motion)}))}}));
    auto saved_artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(saved_artifact, shared_project, revisions, project_root, {});
    const auto dedup_counts = parse_ffmpeg_counts(log_path);
    require(dedup_counts.video_encodes == 1 && dedup_counts.probes >= 2,
            "Saved export must prepare its distinct delivery recipe once.");
    const auto dedup_manifest = extract_prepared_manifest(saved_artifact);
    require(dedup_manifest.at("videos").size() == 1,
            "All motions over one Video Asset must share one prepared-media videos[] entry.");
    const auto& v0 = dedup_manifest.at("videos").at(0);
    const auto base_hash = v0.at("contentHash").as<std::string>();
    const auto expected_pkg_path = "assets/.prepared-media/" + base_hash + "/opaque.webm";
    require(v0.at("assetId").as<std::string>() == "opaque-colors" &&
                v0.at("browserVideo").at("path").as<std::string>() == expected_pkg_path &&
                v0.at("samples").size() > 0,
            "Prepared video entry must reference the physical Video Asset and timed samples.");
    require(saved_artifact.at("fileEntries").size() == 1 &&
                saved_artifact.at("packageOptions").at("fileEntries").size() == 1 &&
                saved_artifact.at("fileEntries").at(0).at("assetId").as<std::string>() ==
                    "prepared-media:" + base_hash + ":browser",
            "Shared video motions must deduplicate into one physical archive file entry.");

    // 3. Relabeling and cold restart (fresh ProjectSession) hit warm cache with 0 FFmpeg calls.
    reset_counts();
    const auto relabeled_project = make_video_project(
        video_rel,
        jsoncons::json::object(
            {{"opaque-color-loop", make_animation_record("Renamed Label After Restart", 96, 64,
                                                         jsoncons::json::array({make_video_motion(
                                                             "colors", 500, 2500)}))}}));
    auto relabeled_artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(relabeled_artifact, relabeled_project, revisions,
                                      project_root, {});
    open_error.clear();
    auto restarted_session = authoring::ProjectSession::open(project_root, open_error);
    require(bool(restarted_session),
            "Could not reopen ProjectSession for warm restart: " + open_error);
    const auto restarted_snapshot =
        restarted_session->prepare_focused_working(0, "animation", "opaque-color-loop");
    require(restarted_snapshot.accepted, restarted_snapshot.error);
    const auto focused_dir_2 = scratch / "focused-2";
    fs::create_directory(focused_dir_2);
    const auto focused_2 =
        cli::prepare_focused_stage(restarted_snapshot, project_root, focused_dir_2, anim_opts);
    require(focused_2.prepared.has_value(), "Warm restart focused preview failed.");
    const auto restart_counts = parse_ffmpeg_counts(log_path);
    require(restart_counts.video_encodes == 0 && restart_counts.probes == 0,
            "Relabeling and cold restart with warm cache must incur 0 encodes and 0 probes.");

    // 4. Two distinct trims and a second logical canvas share the single physical encode (0 new
    //    encodes) and preserve distinct runtime sample mappings.
    reset_counts();
    const auto two_trims_project = make_video_project(
        video_rel, jsoncons::json::object(
                       {{"opaque-color-loop",
                         make_animation_record(
                             "Two Trims", 96, 64,
                             jsoncons::json::array({make_video_motion("colors", 500, 2500),
                                                    make_video_motion("short-trim", 500, 1200)}))},
                        {"canvas-b", make_animation_record("Tall Canvas", 64, 128,
                                                           jsoncons::json::array({make_video_motion(
                                                               "tall-clip", 200, 1600)}))}}));
    auto trims_artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(trims_artifact, two_trims_project, revisions, project_root,
                                      {});
    const auto trim_counts = parse_ffmpeg_counts(log_path);
    require(trim_counts.video_encodes == 0 && trim_counts.probes == 0,
            "Distinct trims and logical canvases over the same Video Asset must trigger 0 "
            "additional encodes.");
    const auto trims_manifest = extract_prepared_manifest(trims_artifact);
    require(trims_manifest.at("videos").size() == 1,
            "Expected one shared physical video entry for all trims and canvases.");

    // 5. Working vs saved consumers: shared read-only fallback preserves working write isolation,
    //    and Play (share_verified_media_cache) reuses warm cache even for an unsaved trim.
    reset_counts();
    const auto isolated_working_root = scratch / "isolated-working-cache";
    fs::create_directory(isolated_working_root);
    auto working_hit_artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(working_hit_artifact, relabeled_project, revisions,
                                      project_root, {}, isolated_working_root, project_root, {},
                                      std::nullopt, nullptr, 720);
    const auto working_hit_counts = parse_ffmpeg_counts(log_path);
    require(working_hit_counts.video_encodes == 0 && working_hit_counts.probes == 0 &&
                !fs::exists(isolated_working_root / ".noveltea/build/prepared-media"),
            "Isolated working consumer must reuse verified project cache read-only.");
    const auto unsaved_trim_project = make_video_project(
        video_rel,
        jsoncons::json::object(
            {{"opaque-color-loop", make_animation_record("Unsaved Trim", 96, 64,
                                                         jsoncons::json::array({make_video_motion(
                                                             "colors", 1000, 1800)}))}}));
    auto unsaved_artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(unsaved_artifact, unsaved_trim_project, revisions,
                                      project_root, {}, isolated_working_root, project_root, {},
                                      std::nullopt, nullptr, 720);
    require(parse_ffmpeg_counts(log_path).video_encodes == 0 &&
                !fs::exists(isolated_working_root / ".noveltea/build/prepared-media"),
            "Unsaved trim over a cached Video Asset must reuse read-only cache with 0 encodes.");

    // 6. Concurrent same-process requests join (1 encode), and cancelling one consumer never
    //    kills work still needed by another consumer.
    fs::remove_all(project_root / ".noveltea/build/prepared-media" / base_hash);
    reset_counts();
    write_file_bytes(delay_file, "wait");
    std::error_code ignored_ec;
    fs::remove(signal_file, ignored_ec);
    fs::remove(release_file, ignored_ec);
    {
        auto a1 = make_empty_media_artifact();
        auto a2 = make_empty_media_artifact();
        std::string err1, err2;
        std::thread t1([&]() {
            try {
                cli::prepare_native_runtime_media(a1, relabeled_project, revisions, project_root,
                                                  {});
            } catch (const std::exception& e) {
                err1 = e.what();
            }
        });
        // Wait until t1 is inside FFmpeg video_encode, then start t2 to join it.
        for (int i = 0; i < 200 && !fs::exists(signal_file); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        require(fs::exists(signal_file), "Timed out waiting for concurrent encode to start.");
        std::thread t2([&]() {
            try {
                cli::prepare_native_runtime_media(a2, relabeled_project, revisions, project_root,
                                                  {});
            } catch (const std::exception& e) {
                err2 = e.what();
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        write_file_bytes(release_file, "go");
        t1.join();
        t2.join();
        require(err1.empty() && err2.empty(),
                "Concurrent same-process join failed: " + err1 + " / " + err2);
        require(parse_ffmpeg_counts(log_path).video_encodes == 1,
                "Simultaneous equivalent same-process requests must share exactly 1 encode.");
    }

    // 6b. Cancelling the initiator while a second consumer is joined must NOT kill the encode.
    fs::remove_all(project_root / ".noveltea/build/prepared-media" / base_hash);
    reset_counts();
    fs::remove(signal_file, ignored_ec);
    fs::remove(release_file, ignored_ec);
    {
        std::atomic<bool> cancel_initiator{false};
        auto a1 = make_empty_media_artifact();
        auto a2 = make_empty_media_artifact();
        bool initiator_failed = false;
        std::string survivor_error;
        std::thread t1([&]() {
            try {
                cli::prepare_native_runtime_media(a1, relabeled_project, revisions, project_root,
                                                  [&]() { return cancel_initiator.load(); });
            } catch (const std::exception&) {
                initiator_failed = true;
            }
        });
        for (int i = 0; i < 200 && !fs::exists(signal_file); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        require(fs::exists(signal_file), "Timed out waiting for cancellation-isolation encode.");
        std::thread t2([&]() {
            try {
                cli::prepare_native_runtime_media(a2, relabeled_project, revisions, project_root,
                                                  {});
            } catch (const std::exception& e) {
                survivor_error = e.what();
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        cancel_initiator.store(true);
        t1.join();
        require(initiator_failed, "Cancelled initiator must exit with cancellation error.");
        write_file_bytes(release_file, "go");
        t2.join();
        require(survivor_error.empty(),
                "Cancelling one consumer must not kill work needed by another: " + survivor_error);
        require(parse_ffmpeg_counts(log_path).video_encodes == 1,
                "Survivor after peer cancellation must reuse the single in-flight encode.");
    }

    // 7. Cross-process concurrent requests serialize on per-key lock and perform 1 encode total.
    fs::remove_all(project_root / ".noveltea/build/prepared-media" / base_hash);
    reset_counts();
    write_file_bytes(delay_file, "0.35");
    fs::remove(signal_file, ignored_ec);
    fs::remove(release_file, ignored_ec);
    {
        const auto req1 = scratch / "child1-req.json";
        const auto req2 = scratch / "child2-req.json";
        const auto out1 = scratch / "child1-out.json";
        const auto out2 = scratch / "child2-out.json";
        const auto make_child_req = [&](const fs::path& out) {
            return core::json_access::dump(
                jsoncons::json::object({{"root", project_root.string()},
                                        {"output", out.string()},
                                        {"project", relabeled_project},
                                        {"sourceRevisions", revisions}}));
        };
        write_file_bytes(req1, make_child_req(out1));
        write_file_bytes(req2, make_child_req(out2));
        pid_t p1 = -1, p2 = -1;
        run_child_process(self_exe, req1, p1);
        run_child_process(self_exe, req2, p2);
        wait_child_success(p1, "child1");
        wait_child_success(p2, "child2");
        const auto m_c1 =
            extract_prepared_manifest(core::json_access::parse(read_file_bytes(out1)).value());
        const auto m_c2 =
            extract_prepared_manifest(core::json_access::parse(read_file_bytes(out2)).value());
        require(m_c1.at("videos").at(0).at("contentHash") ==
                    m_c2.at("videos").at(0).at("contentHash"),
                "Concurrent cross-process consumers must receive the same contentHash.");
        require(parse_ffmpeg_counts(log_path).video_encodes == 1,
                "Concurrent cross-process producers must share 1 full encode via lock + recheck.");
    }
    fs::remove(delay_file, ignored_ec);

    // 8. Transparent (alpha) video deduplication and warm-cache reuse.
    const auto alpha_rel = "assets/video/transparent-test.mov";
    const auto alpha_path_disk = project_root / alpha_rel;
    run_ffmpeg_direct(real_ffmpeg, {"-hide_banner",
                                    "-loglevel",
                                    "error",
                                    "-nostdin",
                                    "-y",
                                    "-i",
                                    (project_root / video_rel).string(),
                                    "-an",
                                    "-vf",
                                    "format=yuva444p,geq=lum='lum(X,Y)':cb='cb(X,Y)':cr='cr(X,Y)':"
                                    "a='if(lt(X,32),0,if(lt(X,64),128,255))'",
                                    "-c:v",
                                    "prores_ks",
                                    "-profile:v",
                                    "4444",
                                    "-pix_fmt",
                                    "yuva444p10le",
                                    "-alpha_bits",
                                    "16",
                                    "-threads",
                                    "2",
                                    alpha_path_disk.string()});
    const jsoncons::json alpha_revisions = jsoncons::json::object(
        {{alpha_rel, authoring::exact_source_revision(read_file_bytes(alpha_path_disk))}});
    const auto alpha_project = make_video_project(
        alpha_rel,
        jsoncons::json::object(
            {{"alpha-a",
              make_animation_record("Alpha A", 96, 64,
                                    jsoncons::json::array({make_video_motion("m1", 500, 1500)}))},
             {"alpha-b", make_animation_record(
                             "Alpha B", 96, 64,
                             jsoncons::json::array({make_video_motion("m2", 500, 1500)}))}}));
    reset_counts();
    auto alpha_artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(alpha_artifact, alpha_project, alpha_revisions, project_root,
                                      {});
    const auto alpha_cold = parse_ffmpeg_counts(log_path);
    require(alpha_cold.video_encodes == 1 && alpha_cold.alpha_encodes == 1,
            "Two identical transparent motions must encode color once and alpha once.");
    require(alpha_artifact.at("fileEntries").size() == 2 &&
                alpha_artifact.at("packageOptions").at("fileEntries").size() == 2,
            "Two identical transparent motions must deduplicate to one WebM and one WebP entry.");
    const auto alpha_manifest = extract_prepared_manifest(alpha_artifact);
    const auto& alpha_video = alpha_manifest.at("videos").at(0);
    const auto alpha_content_hash = alpha_video.at("alphaWebp").at("contentHash").as<std::string>();
    const auto alpha_video_hash = alpha_video.at("contentHash").as<std::string>();
    require(alpha_content_hash != alpha_video_hash &&
                alpha_video.at("alphaWebp").at("path").as<std::string>() ==
                    "assets/.prepared-media/" + alpha_content_hash + "/alpha.webp",
            "Transparent alpha WebP must be decoupled under its own contentHash.");
    reset_counts();
    auto alpha_warm = make_empty_media_artifact();
    cli::prepare_native_runtime_media(alpha_warm, alpha_project, alpha_revisions, project_root, {});
    const auto alpha_warm_counts = parse_ffmpeg_counts(log_path);
    require(alpha_warm_counts.video_encodes == 0 && alpha_warm_counts.alpha_encodes == 0 &&
                alpha_warm_counts.probes == 0,
            "Warm transparent media cache must incur 0 encodes and 0 probes.");

    const auto working_alpha = cli::prepare_import_video(
        project_root, alpha_rel, alpha_revisions.at(alpha_rel).as<std::string>(),
        512ULL * 1024 * 1024, project_root, 32);
    require(working_alpha.at("browserVideo").at("width") == 48 &&
                working_alpha.at("alphaWebp").at("width") == 48 &&
                working_alpha.at("alphaWebp").at("height") == 32 &&
                working_alpha.at("samples") == alpha_video.at("samples"),
            "Working color and alpha must fit together without changing presentation timing.");

    // 9. Corrupt metadata and corrupt stream never satisfy a request and self-repair atomically.
    const auto cache_dir = project_root / ".noveltea/build/prepared-media" / base_hash;
    write_file_bytes(cache_dir / "focused-cache.json", "{not valid json");
    reset_counts();
    auto repaired_meta = make_empty_media_artifact();
    cli::prepare_native_runtime_media(repaired_meta, relabeled_project, revisions, project_root,
                                      {});
    require(parse_ffmpeg_counts(log_path).video_encodes == 1,
            "Corrupt focused-cache.json must trigger a fresh verified encode.");
    reset_counts();
    auto after_meta_repair = make_empty_media_artifact();
    cli::prepare_native_runtime_media(after_meta_repair, relabeled_project, revisions, project_root,
                                      {});
    require(parse_ffmpeg_counts(log_path).video_encodes == 0,
            "Repaired focused-cache.json must satisfy subsequent requests.");

    write_file_bytes(cache_dir / "opaque.webm", "corrupted stream bytes");
    reset_counts();
    auto repaired_stream = make_empty_media_artifact();
    cli::prepare_native_runtime_media(repaired_stream, relabeled_project, revisions, project_root,
                                      {});
    require(parse_ffmpeg_counts(log_path).video_encodes == 1 &&
                read_file_bytes(cache_dir / "opaque.webm").starts_with("\x1a\x45\xdf\xa3"),
            "Corrupt cached opaque.webm must be rejected and repaired atomically.");

    // 10. Changed source invalidates stale revisions (0 encodes) and produces fresh media once
    //     re-admitted while preserving the authoritative original file bytes.
    const auto negated_video = scratch / "negated.mp4";
    run_ffmpeg_direct(real_ffmpeg, {"-hide_banner", "-loglevel", "error", "-nostdin", "-y", "-i",
                                    (project_root / video_rel).string(), "-an", "-vf", "negate",
                                    "-c:v", "mpeg4", "-q:v", "4", negated_video.string()});
    const auto changed_bytes = read_file_bytes(negated_video);
    write_file_bytes(project_root / video_rel, changed_bytes);
    reset_counts();
    bool drift_caught = false;
    try {
        auto stale = make_empty_media_artifact();
        cli::prepare_native_runtime_media(stale, relabeled_project, revisions, project_root, {});
    } catch (const cli::MediaPreparationError& error) {
        drift_caught = error.kind == cli::MediaFailureKind::SourceDrift;
    }
    require(drift_caught && parse_ffmpeg_counts(log_path).video_encodes == 0,
            "Unadmitted source drift must fail closed before consulting cache or encoding.");
    const auto changed_revisions =
        jsoncons::json::object({{video_rel, authoring::exact_source_revision(changed_bytes)}});
    auto changed_artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(changed_artifact, relabeled_project, changed_revisions,
                                      project_root, {});
    const auto changed_hash = extract_prepared_manifest(changed_artifact)
                                  .at("videos")
                                  .at(0)
                                  .at("contentHash")
                                  .as<std::string>();
    require(changed_hash != base_hash && parse_ffmpeg_counts(log_path).video_encodes == 1 &&
                read_file_bytes(project_root / video_rel) == changed_bytes,
            "Admitted source change must produce fresh media while preserving original bytes.");

    // 11. Two visibly different locale variants produce two distinct physical videos[] entries.
    const auto loc_revisions = jsoncons::json::object(
        {{video_rel, authoring::exact_source_revision(changed_bytes)},
         {alpha_rel, authoring::exact_source_revision(read_file_bytes(alpha_path_disk))}});
    auto localized_project = make_video_project(
        video_rel,
        jsoncons::json::object(
            {{"opaque-color-loop", make_animation_record("Localized", 96, 64,
                                                         jsoncons::json::array({make_video_motion(
                                                             "colors", 0, 500)}))}}));
    localized_project["assets"]["localized-variant"] = jsoncons::json::object(
        {{"data",
          jsoncons::json::object(
              {{"kind", "video"}, {"source", jsoncons::json::object({{"path", alpha_rel}})}})}});
    reset_counts();
    auto loc_artifact = make_empty_media_artifact();
    loc_artifact["compiledProject"] = core::json_access::parse(R"({
        "resources":{"assets":[{"id":"opaque-colors","kind":"video","localized":[
            {"locale":"en","state":"source"},
            {"locale":"fr","state":"variant","asset":{"kind":"asset","id":"localized-variant"}},
            {"locale":"fr-CA","state":"variant","asset":{"kind":"asset","id":"localized-variant"}}
        ]}]}
    })")
                                          .value();
    cli::prepare_native_runtime_media(loc_artifact, localized_project, loc_revisions, project_root,
                                      {});
    require(parse_ffmpeg_counts(log_path).video_encodes == 0,
            "Cached base and localized Video Assets must reuse their verified encodes.");
    const auto loc_manifest = extract_prepared_manifest(loc_artifact);
    require(loc_manifest.at("videos").size() == 2,
            "Localized Video Asset variant must produce its own videos[] entry.");
    require(loc_manifest.at("videos").at(0).at("contentHash") !=
                loc_manifest.at("videos").at(1).at("contentHash"),
            "Visibly different locale variants must map to distinct prepared content hashes.");
    auto marked = make_empty_media_artifact();
    marked["compiledProject"] = loc_artifact.at("compiledProject");
    auto& logical = marked["compiledProject"]["resources"]["assets"][0];
    logical["markers"] = core::json_access::parse(R"([{"id":"beat","timeMs":250}])").value();
    logical["markerOverrides"] =
        core::json_access::parse(
            R"([{"locale":"fr-CA","markers":[{"id":"beat","timeMs":999999}]}])")
            .value();
    bool rejected_marker = false;
    try {
        cli::prepare_native_runtime_media(marked, localized_project, loc_revisions, project_root,
                                          {});
    } catch (const cli::MediaPreparationError& error) {
        rejected_marker = error.kind == cli::MediaFailureKind::InvalidContent &&
                          std::string_view(error.what()).find("beat") != std::string_view::npos;
    }
    require(rejected_marker, "Export must reject an override beyond the realized footage.");
    auto repaired = make_empty_media_artifact();
    repaired["compiledProject"] = marked.at("compiledProject");
    repaired["compiledProject"]["resources"]["assets"][0]["markerOverrides"][0]["markers"][0]
            ["timeMs"] = 350;
    cli::prepare_native_runtime_media(repaired, localized_project, loc_revisions, project_root, {});
    require(parse_ffmpeg_counts(log_path).video_encodes == 0,
            "Repairing a localized cue must reuse both verified encodes.");
    auto incomplete = make_empty_media_artifact();
    incomplete["compiledProject"] = loc_artifact.at("compiledProject");
    bool missing_variant = false;
    try {
        cli::prepare_native_runtime_media(incomplete, localized_project, changed_revisions,
                                          project_root, {});
    } catch (const cli::MediaPreparationError& error) {
        missing_variant = error.kind == cli::MediaFailureKind::InvalidContent;
    }
    require(missing_variant, "A selected translation without a pinned source must block export.");
    std::cout << "Shared verified video encode certification passed.\n";
}

void certify_video_cache_storage_management(const fs::path& projects_dir)
{
    const auto feature_lab = projects_dir / "feature-lab";
    const auto video_fixture = feature_lab / "assets/video/opaque-colors.mp4";
    if (!fs::is_regular_file(video_fixture))
        return;
    fs::path real_ffmpeg;
    if (const auto* env_ffmpeg = std::getenv("NOVELTEA_FFMPEG"); env_ffmpeg && *env_ffmpeg)
        real_ffmpeg = env_ffmpeg;
    else
        real_ffmpeg =
            projects_dir.parent_path().parent_path() / "build/cli/linux/tools/ffmpeg/bin/ffmpeg";
    if (!fs::is_regular_file(real_ffmpeg)) {
        std::cout << "Skipping video cache storage certification (pinned FFmpeg unavailable).\n";
        return;
    }

    const auto scratch =
        fs::temp_directory_path() /
        ("noveltea-video-cache-storage-cert-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct ScratchGuard {
        fs::path path;
        ~ScratchGuard()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } guard{scratch};
    fs::create_directories(scratch);
    const auto project_root = scratch / "project";
    fs::copy(feature_lab, project_root, fs::copy_options::recursive);
    fs::remove_all(project_root / ".noveltea");

    // 1. User-config disk budget resolution stays separate from Project sources.
    const auto user_config_root = scratch / "user-config";
    fs::create_directories(user_config_root);
    {
        ScopedEnv env_cfg("NOVELTEA_USER_CONFIG_ROOT", user_config_root.string());
        require(cli::resolve_prepared_media_cache_budget_bytes() ==
                    cli::kDefaultPreparedMediaCacheBudgetBytes,
                "Missing user config must resolve to the default 2 GiB video cache budget.");
        write_file_bytes(
            user_config_root / "config.json",
            R"({"format":"noveltea.user-config","formatVersion":1,)"
            R"("preferences":{"videoCache":{"workingHeight":480,"maxBytes":536870912}}})");
        require(cli::resolve_prepared_media_cache_budget_bytes() == 512ULL * 1024 * 1024,
                "User config videoCache.maxBytes must configure the local disk budget.");
        require(cli::resolve_working_video_height() == 480,
                "User config workingHeight must control the working video ceiling.");
        write_file_bytes(user_config_root / "config.json",
                         R"({"format":"noveltea.user-config","formatVersion":1,)"
                         R"("preferences":{"videoCache":{"workingHeight":720,"maxBytes":1024}}})");
        require(
            cli::resolve_prepared_media_cache_budget_bytes() ==
                cli::kMinPreparedMediaCacheBudgetBytes,
            "User config budget below minimum must clamp to kMinPreparedMediaCacheBudgetBytes.");
    }
    require(!fs::exists(project_root / "config.json"),
            "User cache preferences must never be written into authored Project sources.");

    const auto log_path = scratch / "ffmpeg-cache-invocations.log";
    const auto wrapper = scratch / "counting-ffmpeg.sh";
    write_file_bytes(wrapper, "#!/usr/bin/env bash\n"
                              "set -euo pipefail\n"
                              "REAL_FFMPEG=\"" +
                                  real_ffmpeg.string() +
                                  "\"\n"
                                  "LOG_PATH=\"" +
                                  log_path.string() +
                                  "\"\n"
                                  "kind=\"other\"\n"
                                  "prev=\"\"\n"
                                  "seen_input=0\n"
                                  "for arg in \"$@\"; do\n"
                                  "  if [[ \"$prev\" == \"-c:v\" && \"$arg\" == \"libvpx-vp9\" && "
                                  "\"$seen_input\" == 1 ]]; "
                                  "then kind=\"video_encode\"; fi\n"
                                  "  if [[ \"$arg\" == -i ]]; then seen_input=1; fi\n"
                                  "  prev=\"$arg\"\n"
                                  "done\n"
                                  "echo \"$kind\" >> \"$LOG_PATH\"\n"
                                  "exec \"$REAL_FFMPEG\" \"$@\"\n");
    fs::permissions(wrapper, fs::perms::owner_all, fs::perm_options::replace);
    ScopedEnv env_ffmpeg("NOVELTEA_FFMPEG", wrapper.string());
    const auto reset_counts = [&]() {
        std::error_code ignored;
        fs::remove(log_path, ignored);
    };

    const std::string video_rel = "assets/video/opaque-colors.mp4";
    const std::string video_b_rel = "assets/video/opaque-b.mp4";
    const std::string video_c_rel = "assets/video/opaque-c.mp4";
    run_ffmpeg_direct(real_ffmpeg,
                      {"-hide_banner", "-loglevel", "error", "-nostdin", "-y", "-i",
                       (project_root / video_rel).string(), "-an", "-vf", "negate", "-c:v", "mpeg4",
                       "-q:v", "4", (project_root / video_b_rel).string()});
    run_ffmpeg_direct(real_ffmpeg,
                      {"-hide_banner", "-loglevel", "error", "-nostdin", "-y", "-i",
                       (project_root / video_rel).string(), "-an", "-vf", "hflip", "-c:v", "mpeg4",
                       "-q:v", "4", (project_root / video_c_rel).string()});
    const auto working_cache = scratch / "working-cache";
    const auto working_revision =
        authoring::exact_source_revision(read_file_bytes(project_root / video_rel));
    reset_counts();
    const auto working = cli::prepare_import_video(project_root, video_rel, working_revision,
                                                   512ULL * 1024 * 1024, working_cache, 32);
    require(working.at("browserVideo").at("height").as<int>() <= 32 &&
                !working.at("sampleTimesMs").empty(),
            "Working preparation must respect the height ceiling and return timing.");
    require(parse_ffmpeg_counts(log_path).video_encodes == 1,
            "Conversion-required source must be encoded once.");
    reset_counts();
    const auto cached = cli::prepare_import_video(project_root, video_rel, working_revision,
                                                  512ULL * 1024 * 1024, working_cache, 32);
    require(cached.at("contentHash") == working.at("contentHash") &&
                parse_ffmpeg_counts(log_path).video_encodes == 0,
            "Identical working recipe must reuse its verified cache entry.");
    const auto source_bytes = read_file_bytes(project_root / video_rel);
    const auto sha_revision =
        "sha256:" +
        core::sha256_hex(std::as_bytes(std::span(source_bytes.data(), source_bytes.size())));
    const auto sha_cached = cli::prepare_import_video(project_root, video_rel, sha_revision,
                                                      512ULL * 1024 * 1024, working_cache, 32);
    require(sha_cached.at("contentHash") == working.at("contentHash"),
            "An admitted SHA-256 revision must reuse the same verified working media.");
    bool rejected_sha = false;
    try {
        (void)cli::prepare_import_video(project_root, video_rel, "sha256:" + std::string(64, '0'),
                                        512ULL * 1024 * 1024, working_cache, 32);
    } catch (const cli::MediaPreparationError& error) {
        rejected_sha = error.kind == cli::MediaFailureKind::SourceDrift;
    }
    require(rejected_sha, "A mismatched SHA-256 admission revision must fail.");
    {
        const auto oversized_wrapper = scratch / "oversized-ffmpeg.sh";
        write_file_bytes(
            oversized_wrapper,
            "#!/usr/bin/env bash\n"
            "set -euo pipefail\n"
            "prev=\"\"; encode=0; output=\"\"\n"
            "for arg in \"$@\"; do\n"
            "  if [[ \"$prev\" == -c:v && \"$arg\" == libvpx-vp9 ]]; then encode=1; fi\n"
            "  prev=\"$arg\"; output=\"$arg\"\n"
            "done\n"
            "if [[ $encode == 1 ]]; then truncate -s 135266304 \"$output\"; exec sleep 10; fi\n"
            "exec \"" +
                real_ffmpeg.string() + "\" \"$@\"\n");
        fs::permissions(oversized_wrapper, fs::perms::owner_all, fs::perm_options::replace);
        ScopedEnv oversized_ffmpeg("NOVELTEA_FFMPEG", oversized_wrapper.string());
        const auto started = std::chrono::steady_clock::now();
        bool rejected = false;
        cli::MediaFailureKind failure_kind = cli::MediaFailureKind::Infrastructure;
        try {
            (void)cli::prepare_import_video(project_root, video_rel, working_revision,
                                            512ULL * 1024 * 1024, working_cache, 31);
        } catch (const cli::MediaPreparationError& error) {
            rejected = std::string(error.what()).find("output limit") != std::string::npos;
            failure_kind = error.kind;
        }
        require(rejected && failure_kind == cli::MediaFailureKind::OutputSizeLimit &&
                    std::chrono::steady_clock::now() - started < std::chrono::seconds(8),
                "Oversized video output must stop the encoder with OutputSizeLimit before exit.");
    }
    // Distinct MediaFailureKind coverage: Cancelled (with process-group cleanup), Timeout,
    // and DiagnosticOverflow.
    {
        const auto slow_wrapper = scratch / "slow-ffmpeg.sh";
        const auto child_pid_file = scratch / "slow-child.pid";
        write_file_bytes(
            slow_wrapper,
            "#!/usr/bin/env bash\n"
            "set -euo pipefail\n"
            "prev=\"\"; encode=0\n"
            "for arg in \"$@\"; do\n"
            "  if [[ \"$prev\" == -c:v && \"$arg\" == libvpx-vp9 ]]; then encode=1; fi\n"
            "  prev=\"$arg\"\n"
            "done\n"
            "if [[ $encode == 1 ]]; then\n"
            "  sleep 30 &\n"
            "  echo $! > \"" +
                child_pid_file.string() +
                "\"\n"
                "  wait\n"
                "fi\n"
                "exec \"" +
                real_ffmpeg.string() + "\" \"$@\"\n");
        fs::permissions(slow_wrapper, fs::perms::owner_all, fs::perm_options::replace);
        ScopedEnv slow_ffmpeg("NOVELTEA_FFMPEG", slow_wrapper.string());

        // 1. Cancellation + process-group cleanup.
        std::atomic<bool> cancel_flag{false};
        std::thread trigger([&]() {
            for (int i = 0; i < 60 && !fs::exists(child_pid_file); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            cancel_flag.store(true);
        });
        cli::MediaPreparationOptions cancel_opts;
        cancel_opts.cancelled = [&]() { return cancel_flag.load(); };
        cli::MediaFailureKind cancel_kind = cli::MediaFailureKind::Infrastructure;
        try {
            (void)cli::prepare_import_video(project_root, video_rel, working_revision,
                                            512ULL * 1024 * 1024, working_cache, 29, cancel_opts);
        } catch (const cli::MediaPreparationError& error) {
            cancel_kind = error.kind;
        }
        trigger.join();
        require(cancel_kind == cli::MediaFailureKind::Cancelled,
                "Cancelled FFmpeg encode must report MediaFailureKind::Cancelled.");
#if !defined(_WIN32)
        if (fs::exists(child_pid_file)) {
            const auto pid = static_cast<pid_t>(std::stol(read_file_bytes(child_pid_file)));
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            require(::kill(pid, 0) != 0 && errno == ESRCH,
                    "Cancelling FFmpeg must terminate its entire process group.");
            std::error_code ignored;
            fs::remove(child_pid_file, ignored);
        }
#endif

        // 2. Timeout failure kind.
        cli::MediaPreparationOptions timeout_opts;
        timeout_opts.ffmpeg_timeout = std::chrono::milliseconds(250);
        cli::MediaFailureKind timeout_kind = cli::MediaFailureKind::Infrastructure;
        try {
            (void)cli::prepare_import_video(project_root, video_rel, working_revision,
                                            512ULL * 1024 * 1024, working_cache, 27, timeout_opts);
        } catch (const cli::MediaPreparationError& error) {
            timeout_kind = error.kind;
        }
        require(timeout_kind == cli::MediaFailureKind::Timeout,
                "Timed-out FFmpeg encode must report MediaFailureKind::Timeout.");
    }
    {
        const auto noisy_wrapper = scratch / "noisy-ffmpeg.sh";
        write_file_bytes(
            noisy_wrapper,
            "#!/usr/bin/env bash\n"
            "set -euo pipefail\n"
            "prev=\"\"; encode=0\n"
            "for arg in \"$@\"; do\n"
            "  if [[ \"$prev\" == -c:v && \"$arg\" == libvpx-vp9 ]]; then encode=1; fi\n"
            "  prev=\"$arg\"\n"
            "done\n"
            "if [[ $encode == 1 ]]; then\n"
            "  head -c 8192 /dev/zero | tr '\\0' 'x' >&2\n"
            "  exec sleep 5\n"
            "fi\n"
            "exec \"" +
                real_ffmpeg.string() + "\" \"$@\"\n");
        fs::permissions(noisy_wrapper, fs::perms::owner_all, fs::perm_options::replace);
        ScopedEnv noisy_ffmpeg("NOVELTEA_FFMPEG", noisy_wrapper.string());
        cli::MediaPreparationOptions diag_opts;
        diag_opts.max_diagnostic_bytes = 2048;
        cli::MediaFailureKind diag_kind = cli::MediaFailureKind::Infrastructure;
        try {
            (void)cli::prepare_import_video(project_root, video_rel, working_revision,
                                            512ULL * 1024 * 1024, working_cache, 25, diag_opts);
        } catch (const cli::MediaPreparationError& error) {
            diag_kind = error.kind;
        }
        require(diag_kind == cli::MediaFailureKind::DiagnosticOverflow,
                "Oversized FFmpeg diagnostics must report MediaFailureKind::DiagnosticOverflow.");
    }
    {
        // Background processing resource preset thread resolution from user config.
        const auto preset_config_root = scratch / "bg-preset-config";
        fs::create_directories(preset_config_root);
        ScopedEnv user_cfg("NOVELTEA_USER_CONFIG_ROOT", preset_config_root.string());
        write_file_bytes(
            preset_config_root / "config.json",
            R"({"format":"noveltea.user-config","formatVersion":1,)"
            R"("preferences":{"backgroundProcessing":{"resourcePreset":"low","paused":false}}})");
        require(cli::resolve_background_ffmpeg_threads() == 1,
                "Low background preset must resolve to 1 FFmpeg thread.");
        write_file_bytes(
            preset_config_root / "config.json",
            R"({"format":"noveltea.user-config","formatVersion":1,)"
            R"("preferences":{"backgroundProcessing":{"resourcePreset":"balanced","paused":false}}})");
        require(cli::resolve_background_ffmpeg_threads() == 2,
                "Balanced background preset must resolve to 2 FFmpeg threads.");
        write_file_bytes(
            preset_config_root / "config.json",
            R"({"format":"noveltea.user-config","formatVersion":1,)"
            R"("preferences":{"backgroundProcessing":{"resourcePreset":"maximum","paused":true}}})");
        require(cli::resolve_background_ffmpeg_threads() == 4,
                "Maximum background preset must resolve to 4 FFmpeg threads.");
    }
    const std::string compatible_rel = "assets/video/compatible-working.webm";
    run_ffmpeg_direct(real_ffmpeg, {"-hide_banner",
                                    "-loglevel",
                                    "error",
                                    "-nostdin",
                                    "-y",
                                    "-i",
                                    (project_root / video_rel).string(),
                                    "-an",
                                    "-vf",
                                    "scale=48:32,format=yuv420p,setparams=color_primaries=bt709:"
                                    "color_trc=bt709:colorspace=bt709:range=tv",
                                    "-c:v",
                                    "libvpx-vp9",
                                    "-color_primaries",
                                    "bt709",
                                    "-color_trc",
                                    "bt709",
                                    "-colorspace",
                                    "bt709",
                                    "-color_range",
                                    "tv",
                                    "-g",
                                    "30",
                                    "-lag-in-frames",
                                    "0",
                                    "-auto-alt-ref",
                                    "0",
                                    (project_root / compatible_rel).string()});
    reset_counts();
    const auto compatible_revision =
        authoring::exact_source_revision(read_file_bytes(project_root / compatible_rel));
    const auto compatible = cli::prepare_import_video(
        project_root, compatible_rel, compatible_revision, 512ULL * 1024 * 1024, working_cache, 32);
    require(compatible.at("browserVideo").at("height").as<int>() == 32 &&
                parse_ffmpeg_counts(log_path).video_encodes == 0,
            "Compatible working source must be reused without an encode.");
    reset_counts();
    const auto original_source_bytes = read_file_bytes(project_root / video_rel);
    const auto original_project_yaml = read_file_bytes(project_root / "project.yaml");
    const auto published_pkg = scratch / "published-game.ntpkg";
    write_file_bytes(published_pkg, "published-package-witness-bytes");
    const auto revisions = jsoncons::json::object(
        {{video_rel, authoring::exact_source_revision(original_source_bytes)},
         {video_b_rel,
          authoring::exact_source_revision(read_file_bytes(project_root / video_b_rel))},
         {video_c_rel,
          authoring::exact_source_revision(read_file_bytes(project_root / video_c_rel))}});

    const auto prepare_source = [&](const std::string& source_rel) {
        auto project = make_video_project(
            source_rel,
            jsoncons::json::object(
                {{"anim-a", make_animation_record(
                                "Cache Test", 96, 64,
                                jsoncons::json::array({make_video_motion("m", 0, 800)}))}}));
        auto artifact = make_empty_media_artifact();
        cli::prepare_native_runtime_media(artifact, project, revisions, project_root, {});
        return extract_prepared_manifest(artifact)
            .at("videos")
            .at(0)
            .at("contentHash")
            .as<std::string>();
    };

    // 2. Populate three distinct verified entries (A, B, C) plus obsolete/corrupt/temp entries.
    const auto key_a = prepare_source(video_rel);
    const auto key_b = prepare_source(video_b_rel);
    const auto key_c = prepare_source(video_c_rel);
    require(key_a != key_b && key_b != key_c && key_a != key_c,
            "Distinct Video Asset sources must produce distinct cache keys.");

    const auto cache_parent = cli::prepared_media_cache_dir(project_root);
    const auto entry_size = [&](const std::string& key) {
        std::uint64_t total = 0;
        for (const auto& item : fs::recursive_directory_iterator(cache_parent / key))
            if (item.is_regular_file())
                total += static_cast<std::uint64_t>(item.file_size());
        return total;
    };

    // Set deterministic access times so A is oldest, B is middle, C is newest.
    const auto now = fs::file_time_type::clock::now();
    fs::last_write_time(cache_parent / key_a / "focused-cache.json",
                        now - std::chrono::seconds(30));
    fs::last_write_time(cache_parent / key_b / "focused-cache.json",
                        now - std::chrono::seconds(20));
    fs::last_write_time(cache_parent / key_c / "focused-cache.json",
                        now - std::chrono::seconds(10));

    // Seed Tier-0 obsolete/corrupt/orphan-temp artifacts with *newer* timestamps
    // to prove obsolete-first ordering beats recency.
    const std::string obsolete_key(64, 'a');
    fs::create_directories(cache_parent / obsolete_key);
    write_file_bytes(cache_parent / obsolete_key / "opaque.webm", std::string(4096, 'x'));
    write_file_bytes(
        cache_parent / obsolete_key / "focused-cache.json",
        R"({"schema":"noveltea.private.prepared-media-cache","version":1,)"
        R"("contentHash":")" +
            obsolete_key +
            R"(","representationVersion":4,"toolRelease":"ffmpeg-r2",)"
            R"("reducedPrecision":false,"audioIgnored":false,)"
            R"("frames":[{"durationMs":100}],"videoSha256":"sha256:0","alphaSha256":null})");
    const std::string corrupt_key(64, 'b');
    fs::create_directories(cache_parent / corrupt_key);
    write_file_bytes(cache_parent / corrupt_key / "opaque.webm", std::string(4096, 'y'));
    write_file_bytes(cache_parent / corrupt_key / "focused-cache.json", "{corrupt");
    const auto orphan_temp = cache_parent / ".partial-orphan-123";
    fs::create_directories(orphan_temp);
    write_file_bytes(orphan_temp / "partial.webm", std::string(4096, 'z'));

    const auto size_b = entry_size(key_b);
    const auto size_c = entry_size(key_c);
    const auto tight_budget = size_b + size_c + 512;

    const auto pruned = cli::enforce_prepared_media_cache_budget(project_root, tight_budget);
    require(!fs::exists(cache_parent / obsolete_key) && !fs::exists(cache_parent / corrupt_key) &&
                !fs::exists(orphan_temp),
            "Obsolete representation, corrupt, and orphaned temp entries must be evicted first.");
    require(!fs::exists(cache_parent / key_a) && fs::exists(cache_parent / key_b) &&
                fs::exists(cache_parent / key_c),
            "Oldest LRU verified entry must be evicted once obsolete entries are gone.");
    require(pruned.evicted_obsolete_entries >= 3 && !pruned.overshoot &&
                pruned.retained_bytes <= tight_budget,
            "Budget enforcement must report obsolete evictions and stay within budget.");

    // 3. Active leases protect entries and report explicit overshoot when leases exceed budget.
    {
        auto lease_b = cli::acquire_prepared_media_lease(project_root, key_b, tight_budget);
        auto lease_c = cli::acquire_prepared_media_lease(project_root, key_c, tight_budget);
        const auto tiny_budget = std::uint64_t{64};
        const auto overshot = cli::enforce_prepared_media_cache_budget(project_root, tiny_budget);
        require(fs::exists(cache_parent / key_b) && fs::exists(cache_parent / key_c),
                "Active leases must never be deleted during budget eviction.");
        require(overshot.overshoot &&
                    overshot.overshoot_bytes == overshot.retained_bytes - tiny_budget &&
                    overshot.protected_leased_entries == 2 && overshot.evicted_entries == 0,
                "Active leases exceeding budget must report explicit overshoot.");
    }

    // 4. In-flight writes (both key and staging directory) are protected during clear/eviction.
    const auto active_stage = cache_parent / ".partial-active-456";
    fs::create_directories(active_stage);
    write_file_bytes(active_stage / "in-progress.webm", std::string(2048, 'w'));
    {
        auto keep_b = cli::acquire_prepared_media_lease(project_root, key_b, tight_budget);
        auto in_flight_stage =
            cli::register_prepared_media_in_flight(project_root, key_c, active_stage);
        const auto during_write = cli::enforce_prepared_media_cache_budget(project_root, 64);
        require(fs::exists(active_stage) && fs::exists(cache_parent / key_c) &&
                    during_write.protected_in_flight_entries >= 2,
                "In-flight staging dir and active encode key must never be evicted.");
    }
    fs::remove_all(active_stage);

    // 5. Manual Clear Cache during active consumption protects leased entry, removes unused
    //    entries immediately, preserves sources/records/packages, and reclaims safely on release.
    {
        auto active_lease_b = cli::acquire_prepared_media_lease(project_root, key_b);
        const auto cleared = cli::clear_prepared_media_cache(project_root);
        require(!fs::exists(cache_parent / key_c) && fs::exists(cache_parent / key_b),
                "Manual Clear Cache must delete unused entries while protecting active leases.");
        require(cleared.protected_leased_entries == 1 && cleared.deferred_reclaim_entries >= 1 &&
                    cleared.evicted_entries >= 1,
                "Manual Clear Cache must report protected active leases and deferred reclamation.");
        require(
            read_file_bytes(project_root / video_rel) == original_source_bytes &&
                read_file_bytes(project_root / "project.yaml") == original_project_yaml &&
                read_file_bytes(published_pkg) == "published-package-witness-bytes",
            "Clearing cache must never alter source files, project records, or exported packages.");
        active_lease_b.release();
    }
    require(!fs::exists(cache_parent / key_b),
            "Releasing the final lease on a cleared entry must reclaim its unused storage safely.");

    // 6. On-demand regeneration after clear and warm reuse of surviving verified entries after
    // restart.
    reset_counts();
    const auto regenerated_b = prepare_source(video_b_rel);
    require(regenerated_b == key_b && parse_ffmpeg_counts(log_path).video_encodes == 1,
            "Cleared cache entry must regenerate on demand.");
    const auto regenerated_c = prepare_source(video_c_rel);
    require(regenerated_c == key_c && parse_ffmpeg_counts(log_path).video_encodes == 2,
            "Second cleared entry must regenerate on demand.");

    // Inspect and clear via the JSON editor-native operation boundary while protecting key_b.
    const auto inspect_json = cli::handle_editor_prepared_media_cache_operation(
        "inspect-prepared-media-cache",
        jsoncons::json(jsoncons::json::object(
                           {{"projectRoot", project_root.string()}, {"budgetBytes", 1048576}}))
            .to_string());
    require(inspect_json.at("ok") == true &&
                inspect_json.at("stats").at("retainedEntries").as<std::size_t>() == 2,
            "JSON inspect operation must report both surviving verified entries.");

    const auto clear_json = cli::handle_editor_prepared_media_cache_operation(
        "clear-prepared-media-cache",
        jsoncons::json(jsoncons::json::object({{"projectRoot", project_root.string()},
                                               {"protectedKeys", jsoncons::json::array({key_b})}}))
            .to_string());
    require(
        clear_json.at("ok") == true &&
            clear_json.at("stats").at("protectedLeasedEntries").as<std::size_t>() == 1 &&
            fs::exists(cache_parent / key_b) && !fs::exists(cache_parent / key_c),
        "JSON clear operation must protect externally leased keys and remove unleased entries.");

    // Simulate restart reuse: surviving verified key_b incurs 0 encodes; cleared key_c regenerates.
    reset_counts();
    require(prepare_source(video_b_rel) == key_b &&
                parse_ffmpeg_counts(log_path).video_encodes == 0,
            "Surviving verified cache entry must be reused with 0 encodes after restart.");
    require(prepare_source(video_c_rel) == key_c &&
                parse_ffmpeg_counts(log_path).video_encodes == 1,
            "Cleared cache entry must recreate on demand while surviving entries stay warm.");

    std::cout << "Video cache storage management certification passed.\n";
}

void certify_cinematic_video_audio_preparation(const fs::path& projects_dir)
{
    const auto feature_lab = projects_dir / "feature-lab";
    const auto video_fixture = feature_lab / "assets/video/opaque-colors.mp4";
    if (!fs::is_regular_file(video_fixture))
        return;
    fs::path real_ffmpeg;
    if (const auto* env_ffmpeg = std::getenv("NOVELTEA_FFMPEG"); env_ffmpeg && *env_ffmpeg)
        real_ffmpeg = env_ffmpeg;
    else
        real_ffmpeg =
            projects_dir.parent_path().parent_path() / "build/cli/linux/tools/ffmpeg/bin/ffmpeg";
    if (!fs::is_regular_file(real_ffmpeg)) {
        std::cout << "Skipping cinematic video audio certification (pinned FFmpeg unavailable).\n";
        return;
    }

    const auto scratch =
        fs::temp_directory_path() /
        ("noveltea-cinematic-audio-cert-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct ScratchGuard {
        fs::path path;
        ~ScratchGuard()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } guard{scratch};
    fs::create_directories(scratch);
    ScopedEnv isolated_user_config("NOVELTEA_USER_CONFIG_ROOT", (scratch / "config").string());
    const auto project_root = scratch / "project";
    fs::create_directories(project_root / "assets/video");

    const auto write_tone_wav = [](const fs::path& path, double freq_hz) {
        constexpr std::uint32_t sample_rate = 48000;
        constexpr std::uint32_t channels = 2;
        constexpr std::uint32_t frames = sample_rate / 2; // 500 ms
        constexpr std::uint32_t data_bytes = frames * channels * sizeof(std::int16_t);
        std::string wav;
        wav.reserve(44 + data_bytes);
        const auto put_le = [&](std::uint32_t value, unsigned count) {
            for (unsigned i = 0; i < count; ++i)
                wav.push_back(static_cast<char>((value >> (8 * i)) & 0xffU));
        };
        wav += "RIFF";
        put_le(36 + data_bytes, 4);
        wav += "WAVEfmt ";
        put_le(16, 4);
        put_le(1, 2);
        put_le(channels, 2);
        put_le(sample_rate, 4);
        put_le(sample_rate * channels * 2, 4);
        put_le(channels * 2, 2);
        put_le(16, 2);
        wav += "data";
        put_le(data_bytes, 4);
        for (std::uint32_t frame = 0; frame < frames; ++frame) {
            const auto s = static_cast<std::int16_t>(
                12000.0 * std::sin(2.0 * std::numbers::pi * freq_hz * frame / sample_rate));
            put_le(static_cast<std::uint16_t>(s), 2);
            put_le(static_cast<std::uint16_t>(s), 2);
        }
        write_file_bytes(path, wav);
    };

    const auto wav_en = scratch / "tone-en.wav";
    const auto wav_fr = scratch / "tone-fr.wav";
    write_tone_wav(wav_en, 440.0);
    write_tone_wav(wav_fr, 660.0);

    const std::string muxed_en_rel = "assets/video/muxed-en.mkv";
    const std::string muxed_fr_rel = "assets/video/muxed-fr.mkv";
    const std::string silent_rel = "assets/video/silent.mp4";
    run_ffmpeg_direct(real_ffmpeg, {"-hide_banner", "-loglevel", "error", "-nostdin", "-y", "-i",
                                    video_fixture.string(), "-i", wav_en.string(), "-map", "0:v:0",
                                    "-map", "1:a:0", "-c:v", "copy", "-c:a", "pcm_s16le",
                                    (project_root / muxed_en_rel).string()});
    run_ffmpeg_direct(real_ffmpeg, {"-hide_banner", "-loglevel", "error", "-nostdin", "-y", "-i",
                                    video_fixture.string(), "-i", wav_fr.string(), "-map", "0:v:0",
                                    "-map", "1:a:0", "-c:v", "copy", "-c:a", "pcm_s16le",
                                    (project_root / muxed_fr_rel).string()});
    run_ffmpeg_direct(real_ffmpeg, {"-hide_banner", "-loglevel", "error", "-nostdin", "-y", "-i",
                                    video_fixture.string(), "-an", "-c:v", "copy",
                                    (project_root / silent_rel).string()});

    const auto log_path = scratch / "ffmpeg-cinematic.log";
    const auto wrapper = scratch / "counting-cinematic-ffmpeg.sh";
    write_file_bytes(
        wrapper,
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "prev=\"\"; kind=\"other\"\n"
        "for arg in \"$@\"; do\n"
        "  if [[ \"$prev\" == -c:v && \"$arg\" == libvpx-vp9 ]]; then kind=\"video_encode\"; fi\n"
        "  if [[ \"$prev\" == -c:a && \"$arg\" == flac ]]; then kind=\"audio_encode\"; fi\n"
        "  prev=\"$arg\"\n"
        "done\n"
        "echo \"$kind\" >> \"" +
            log_path.string() +
            "\"\n"
            "exec \"" +
            real_ffmpeg.string() + "\" \"$@\"\n");
    fs::permissions(wrapper, fs::perms::owner_all, fs::perm_options::replace);
    ScopedEnv ffmpeg_env("NOVELTEA_FFMPEG", wrapper.string());

    const auto count_kind = [&](std::string_view target) {
        int count = 0;
        if (!fs::is_regular_file(log_path))
            return count;
        std::istringstream lines(read_file_bytes(log_path));
        std::string line;
        while (std::getline(lines, line))
            if (line == target)
                ++count;
        return count;
    };
    const auto reset_log = [&]() {
        std::error_code ignored;
        fs::remove(log_path, ignored);
    };

    const auto revisions = jsoncons::json::object(
        {{muxed_en_rel,
          authoring::exact_source_revision(read_file_bytes(project_root / muxed_en_rel))},
         {muxed_fr_rel,
          authoring::exact_source_revision(read_file_bytes(project_root / muxed_fr_rel))},
         {silent_rel,
          authoring::exact_source_revision(read_file_bytes(project_root / silent_rel))}});

    // 1. Silent-only Animation referencing muxed source: encodes video once, emits NO
    // cinematicAudio,
    //    and reports animation.video.audio-ignored warning.
    auto silent_anim_project = make_video_project(
        muxed_en_rel,
        jsoncons::json::object(
            {{"anim-a",
              make_animation_record("Silent Stage", 96, 64,
                                    jsoncons::json::array({make_video_motion("m", 0, 500)}))}}));
    auto silent_anim_artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(silent_anim_artifact, silent_anim_project, revisions,
                                      project_root, {});
    const auto silent_anim_manifest = extract_prepared_manifest(silent_anim_artifact);
    require(silent_anim_manifest.at("videos").size() == 1 &&
                !silent_anim_manifest.at("videos").at(0).contains("cinematicAudio"),
            "Silent-only Animation must not extract or ship cinematicAudio.");
    require(count_kind("video_encode") == 1 && count_kind("audio_encode") == 0,
            "Silent-only Animation must encode picture once and skip audio extraction.");
    bool saw_audio_ignored = false;
    for (const auto& d : silent_anim_artifact.at("diagnostics").array_range())
        if (d.at("code") == "animation.video.audio-ignored")
            saw_audio_ignored = true;
    require(saw_audio_ignored,
            "Silent-only Animation on muxed video must still warn animation.video.audio-ignored.");

    // 2. Adding a Scene play-video on the SAME muxed source reuses the cached video encode (0 new
    //    video encodes!) and extracts a separate deterministic FLAC cinematicAudio artifact.
    reset_log();
    auto shared_cinematic_project = silent_anim_project;
    auto shared_cinematic_artifact = make_empty_media_artifact();
    shared_cinematic_artifact["compiledProject"] = core::json_access::parse(R"({
        "resources":{"assets":[{"id":"opaque-colors","kind":"video"}]},
        "definitions":{"scenes":[{"id":"intro","program":{"events":[
            {"id":"pv","instruction":{"id":"pv","kind":"play-video","owner":"invocation",
             "video":{"kind":"asset","id":"opaque-colors"},"waitForCompletion":true}}
        ]}}]}
    })")
                                                       .value();
    cli::prepare_native_runtime_media(shared_cinematic_artifact, shared_cinematic_project,
                                      revisions, project_root, {});
    require(count_kind("video_encode") == 0 && count_kind("audio_encode") == 1,
            "Cinematic use of already-prepared silent video must reuse opaque.webm and only "
            "extract audio.flac.");
    const auto shared_manifest = extract_prepared_manifest(shared_cinematic_artifact);
    require(shared_manifest.at("videos").size() == 1 &&
                shared_manifest.at("videos").at(0).contains("cinematicAudio"),
            "Cinematic video must include separate cinematicAudio in prepared-media manifest.");
    const auto& ca = shared_manifest.at("videos").at(0).at("cinematicAudio");
    const auto audio_pkg_path = ca.at("path").as<std::string>();
    require(ca.at("durationMs").as<std::uint64_t>() >= 450 &&
                ca.at("durationMs").as<std::uint64_t>() <= 550,
            "Extracted cinematic FLAC audio duration must match 500 ms tone.");
    bool found_flac = false;
    for (const auto& entry :
         shared_cinematic_artifact.at("packageOptions").at("fileEntries").array_range()) {
        if (entry.at("packagePath") == audio_pkg_path) {
            const auto flac_bytes = read_file_bytes(entry.at("source").as<std::string>());
            require(flac_bytes.size() > 4 && flac_bytes.substr(0, 4) == "fLaC",
                    "Packaged cinematic audio artifact must be a valid FLAC stream.");
            found_flac = true;
        }
    }
    require(found_flac, "Cinematic audio FLAC must be attached to packageOptions.fileEntries.");

    // Warm cache reuse hits both video and audio with 0 encodes.
    reset_log();
    auto warm_artifact = make_empty_media_artifact();
    warm_artifact["compiledProject"] = shared_cinematic_artifact.at("compiledProject");
    cli::prepare_native_runtime_media(warm_artifact, shared_cinematic_project, revisions,
                                      project_root, {});
    require(count_kind("video_encode") == 0 && count_kind("audio_encode") == 0,
            "Warm cinematic video + audio cache must incur 0 encodes.");

    // An audible Stage use shares both artifacts with the cinematic.
    auto stage_audio_artifact = make_empty_media_artifact();
    stage_audio_artifact["compiledProject"] = core::json_access::parse(R"({
        "resources":{"assets":[{"id":"opaque-colors","kind":"video","directVideo":true,
                                "stageVideoAudio":true}]}
    })")
                                                  .value();
    cli::prepare_native_runtime_media(stage_audio_artifact, silent_anim_project, revisions,
                                      project_root, {});
    require(count_kind("video_encode") == 0 && count_kind("audio_encode") == 0,
            "Audible Stage video must reuse the cinematic picture and soundtrack.");
    require(extract_prepared_manifest(stage_audio_artifact).at("videos") ==
                shared_manifest.at("videos"),
            "Audible Stage video must ship the soundtrack that a cinematic ships.");

    // Focused previews have no compiled Project resource catalog.
    cli::MediaPreparationOptions focused_audio;
    focused_audio.focused_direct_videos = {"opaque-colors"};
    focused_audio.focused_audible_videos = {"opaque-colors"};
    auto focused_artifact = make_empty_media_artifact();
    cli::prepare_native_runtime_media(focused_artifact, silent_anim_project, revisions,
                                      project_root, {}, {}, {}, {}, std::nullopt, nullptr, 0,
                                      focused_audio);
    const auto focused_manifest = extract_prepared_manifest(focused_artifact);
    require(focused_manifest.at("videos").at(0).at("cinematicAudio") == ca &&
                count_kind("video_encode") == 0 && count_kind("audio_encode") == 0,
            "Focused audition must reuse the exact prepared soundtrack without re-encoding.");

    Fixture focused_fixture(projects_dir / "spatial-reference-a");
    const auto focused_root = focused_fixture.directory / "project";
    const auto muxed = read_file_bytes(project_root / muxed_en_rel);
    write_file_bytes(focused_root / muxed_en_rel, muxed);
    write_file_bytes(focused_root / "records/assets/audible-video.yaml",
                     "id: audible-video\nlabel: Audible Video\ndata:\n  kind: video\n"
                     "  source: {type: project-file, path: " +
                         muxed_en_rel +
                         "}\n"
                         "  extension: .mkv\n  imageMetadata: null\n  contentHash: " +
                         authoring::exact_source_revision(muxed) + "\n");
    write_file_bytes(focused_root / "records/stages/audible-video.yaml", R"(id: audible-video
label: Audible Video
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}
    - id: movie
      bounds: {x: 0, "y": 0, width: 96, height: 64}
      visual: {kind: video, video: audible-video, startMs: 0, endMs: null, speed: 1, autoplay: true, loop: true, audio: {}}
)");
    std::string focused_error;
    const auto session = authoring::ProjectSession::open_editor(focused_root, focused_error);
    require(bool(session), focused_error);
    const auto snapshot = session->prepare_focused_working(0, "stage", "audible-video");
    require(snapshot.accepted, snapshot.error);
    for (const bool interactive : {false, true}) {
        const auto output = focused_fixture.directory / (interactive ? "editor" : "capture");
        fs::create_directory(output);
        cli::FocusedStageOptions opts{.id = "audible-video", .request_id = "confirm-soundtrack"};
        if (interactive)
            opts.context = cli::FocusedPreparationContext::InteractiveEditor;
        const auto candidate = cli::prepare_focused_stage(snapshot, focused_root, output, opts);
        require(bool(candidate.prepared), candidate.diagnostics.empty()
                                              ? "Focused soundtrack preparation failed."
                                              : candidate.diagnostics.front().message);
        const auto& prepared = *candidate.prepared;
        const auto track =
            std::ranges::find_if(prepared.request.resources, [](const auto& resource) {
                return resource.kind == "audio" && resource.source_kind == "prepared-media";
            });
        require((track != prepared.request.resources.end()) == interactive,
                "Only interactive focused documents may stage the video soundtrack.");
        if (interactive)
            require(read_file_bytes(prepared.resource_root / track->logical_path.substr(9))
                        .starts_with("fLaC"),
                    "Focused soundtrack must point to the pinned FLAC bytes.");
    }

    // 3. Silent cinematic video prepares opaque.webm cleanly with NO cinematicAudio.
    reset_log();
    auto silent_cinematic_project = jsoncons::json::object(
        {{"assets",
          jsoncons::json::object(
              {{"silent-movie", jsoncons::json::object(
                                    {{"data", jsoncons::json::object(
                                                  {{"kind", "video"},
                                                   {"source", jsoncons::json::object(
                                                                  {{"path", silent_rel}})}})}})}})},
         {"animations", jsoncons::json::object()}});
    auto silent_cinematic_artifact = make_empty_media_artifact();
    silent_cinematic_artifact["compiledProject"] = core::json_access::parse(R"({
        "resources":{"assets":[{"id":"silent-movie","kind":"video","cinematic":true}]}
    })")
                                                       .value();
    cli::prepare_native_runtime_media(silent_cinematic_artifact, silent_cinematic_project,
                                      revisions, project_root, {});
    const auto silent_cin_manifest = extract_prepared_manifest(silent_cinematic_artifact);
    require(silent_cin_manifest.at("videos").size() == 1 &&
                !silent_cin_manifest.at("videos").at(0).contains("cinematicAudio"),
            "Silent cinematic video must prepare without cinematicAudio.");
    auto trackless_artifact = make_empty_media_artifact();
    trackless_artifact["compiledProject"] = core::json_access::parse(R"({
        "resources":{"assets":[{"id":"silent-movie","kind":"video","directVideo":true,
                                "stageVideoAudio":true}]}
    })")
                                                .value();
    cli::prepare_native_runtime_media(trackless_artifact, silent_cinematic_project, revisions,
                                      project_root, {});
    const auto trackless_manifest = extract_prepared_manifest(trackless_artifact);
    require(trackless_manifest.at("videos").at(0).contains("cinematicAudio") &&
                trackless_manifest.at("videos").at(0).at("cinematicAudio").is_null(),
            "Audible Stage video without a track must say so in the manifest.");

    // 4. Localized cinematic videos extract distinct localized cinematicAudio artifacts.
    auto loc_project = jsoncons::json::object(
        {{"assets",
          jsoncons::json::object(
              {{"intro-en", jsoncons::json::object(
                                {{"data", jsoncons::json::object(
                                              {{"kind", "video"},
                                               {"source", jsoncons::json::object(
                                                              {{"path", muxed_en_rel}})}})}})},
               {"intro-fr", jsoncons::json::object(
                                {{"data", jsoncons::json::object(
                                              {{"kind", "video"},
                                               {"source", jsoncons::json::object(
                                                              {{"path", muxed_fr_rel}})}})}})}})},
         {"animations", jsoncons::json::object()}});
    auto loc_artifact = make_empty_media_artifact();
    loc_artifact["compiledProject"] = core::json_access::parse(R"({
        "resources":{"assets":[
            {"id":"intro-en","kind":"video","cinematic":true,"localized":[
                {"locale":"en","state":"source"},
                {"locale":"fr","state":"variant","asset":{"kind":"asset","id":"intro-fr"}}
            ]},
            {"id":"intro-fr","kind":"video"}
        ]}
    })")
                                          .value();
    cli::prepare_native_runtime_media(loc_artifact, loc_project, revisions, project_root, {});
    const auto loc_manifest = extract_prepared_manifest(loc_artifact);
    require(loc_manifest.at("videos").size() == 2 &&
                loc_manifest.at("videos").at(0).contains("cinematicAudio") &&
                loc_manifest.at("videos").at(1).contains("cinematicAudio") &&
                loc_manifest.at("videos").at(0).at("cinematicAudio").at("contentHash") !=
                    loc_manifest.at("videos").at(1).at("cinematicAudio").at("contentHash"),
            "Localized cinematic videos must prepare distinct localized cinematicAudio artifacts.");
    auto loc_stage_artifact = make_empty_media_artifact();
    loc_stage_artifact["compiledProject"] = loc_artifact.at("compiledProject");
    auto& loc_stage_asset = loc_stage_artifact["compiledProject"]["resources"]["assets"][0];
    loc_stage_asset["cinematic"] = false;
    loc_stage_asset["directVideo"] = true;
    loc_stage_asset["stageVideoAudio"] = true;
    cli::prepare_native_runtime_media(loc_stage_artifact, loc_project, revisions, project_root, {});
    require(extract_prepared_manifest(loc_stage_artifact).at("videos") == loc_manifest.at("videos"),
            "Audible Stage video must prepare the soundtrack of every language.");

    // 5. External-audio cinematic play-video prepares picture only (omits cinematicAudio) and
    //    reuses the cached opaque.webm with 0 video encodes when the external dub changes.
    reset_log();
    auto external_dub_project = silent_anim_project;
    external_dub_project["assets"]["dub-en"] = jsoncons::json::object(
        {{"data",
          jsoncons::json::object(
              {{"kind", "audio"},
               {"source", jsoncons::json::object({{"path", "assets/audio/dub-en.flac"}})}})}});
    external_dub_project["assets"]["dub-fr"] = jsoncons::json::object(
        {{"data",
          jsoncons::json::object(
              {{"kind", "audio"},
               {"source", jsoncons::json::object({{"path", "assets/audio/dub-fr.flac"}})}})}});
    auto external_dub_artifact = make_empty_media_artifact();
    external_dub_artifact["compiledProject"] = core::json_access::parse(R"({
        "resources":{"assets":[
            {"id":"opaque-colors","kind":"video"},
            {"id":"dub-en","kind":"audio","localized":[
                {"locale":"en","state":"source"},
                {"locale":"fr","state":"variant","asset":{"kind":"asset","id":"dub-fr"}}
            ]},
            {"id":"dub-fr","kind":"audio"}
        ]},
        "definitions":{"scenes":[{"id":"intro","program":{"events":[
            {"id":"pv","instruction":{"id":"pv","kind":"play-video","owner":"invocation",
             "video":{"kind":"asset","id":"opaque-colors"},"audioSource":"external",
             "audioAsset":{"kind":"asset","id":"dub-en"},"volume":0.8,"muted":false,
             "backgroundAudioMix":"duck","waitForCompletion":true}}
        ]}}]}
    })")
                                                   .value();
    cli::prepare_native_runtime_media(external_dub_artifact, external_dub_project, revisions,
                                      project_root, {});
    require(count_kind("video_encode") == 0 && count_kind("audio_encode") == 0,
            "External-audio cinematic play-video must reuse cached picture with 0 video or "
            "embedded audio encodes.");
    const auto ext_manifest = extract_prepared_manifest(external_dub_artifact);
    require(ext_manifest.at("videos").size() == 1 &&
                !ext_manifest.at("videos").at(0).contains("cinematicAudio") &&
                ext_manifest.at("videos").at(0).at("contentHash") ==
                    shared_manifest.at("videos").at(0).at("contentHash"),
            "External-audio cinematic play-video must omit embedded cinematicAudio and reuse "
            "the exact same picture contentHash.");

    std::cout << "Cinematic video audio preparation certification passed.\n";
}

void certify_video_quality_and_resolution(const fs::path& projects_dir)
{
    const auto feature_lab = projects_dir / "feature-lab";
    const auto video_fixture = feature_lab / "assets/video/opaque-colors.mp4";
    if (!fs::is_regular_file(video_fixture))
        return;
    fs::path real_ffmpeg;
    if (const auto* env_ffmpeg = std::getenv("NOVELTEA_FFMPEG"); env_ffmpeg && *env_ffmpeg)
        real_ffmpeg = env_ffmpeg;
    else
        real_ffmpeg =
            projects_dir.parent_path().parent_path() / "build/cli/linux/tools/ffmpeg/bin/ffmpeg";
    if (!fs::is_regular_file(real_ffmpeg)) {
        std::cout << "Skipping video quality/resolution certification: pinned FFmpeg not staged.\n";
        return;
    }

    const auto scratch =
        fs::temp_directory_path() /
        ("noveltea-video-quality-certify-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Guard {
        fs::path path;
        ~Guard()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } guard{scratch};
    fs::create_directories(scratch);
    const auto project_root = scratch / "project";
    fs::copy(feature_lab, project_root, fs::copy_options::recursive);
    fs::remove_all(project_root / ".noveltea");

    const std::string video_rel = "assets/video/opaque-colors.mp4";
    const auto source_bytes = read_file_bytes(project_root / video_rel);
    const auto revisions =
        jsoncons::json::object({{video_rel, authoring::exact_source_revision(source_bytes)}});

    // 1. Precedence: Built-in default -> Project default -> Video Asset override + working ceiling.
    auto project = make_video_project(
        video_rel, jsoncons::json::object(
                       {{"anim-a", make_animation_record(
                                       "Quality Test", 1920, 1080,
                                       jsoncons::json::array({make_video_motion("m", 0, 800)}))}}));
    project["settings"] = jsoncons::json::object(
        {{"display",
          jsoncons::json::object({{"referenceResolution",
                                   jsoncons::json::object({{"width", 64}, {"height", 48}})}})}});

    const auto default_recipe =
        cli::resolve_effective_video_picture_recipe(project, "opaque-colors", 0);
    require(!default_recipe.working && default_recipe.quality == cli::VideoPictureQuality::High &&
                default_recipe.max_width == 64 && default_recipe.max_height == 48,
            "Default distribution recipe must be High quality bounded by Project reference "
            "resolution.");

    project["settings"]["video"] = jsoncons::json::object(
        {{"quality", "medium"},
         {"maxResolution",
          jsoncons::json::object({{"kind", "custom"}, {"width", 80}, {"height", 60}})}});
    const auto project_recipe =
        cli::resolve_effective_video_picture_recipe(project, "opaque-colors", 0);
    require(project_recipe.quality == cli::VideoPictureQuality::Medium &&
                project_recipe.max_width == 80 && project_recipe.max_height == 60,
            "Project video defaults must override built-in defaults.");

    project["assets"]["opaque-colors"]["data"]["videoEncoding"] = jsoncons::json::object(
        {{"quality", "lossless"},
         {"maxResolution",
          jsoncons::json::object({{"kind", "custom"}, {"width", 48}, {"height", 48}})}});
    const auto asset_recipe =
        cli::resolve_effective_video_picture_recipe(project, "opaque-colors", 0);
    require(asset_recipe.quality == cli::VideoPictureQuality::Lossless &&
                asset_recipe.max_width == 48 && asset_recipe.max_height == 48,
            "Video Asset encoding override must take precedence over Project defaults.");

    const auto working_capped =
        cli::resolve_effective_video_picture_recipe(project, "opaque-colors", 720);
    require(working_capped.working && working_capped.max_width == 48 &&
                working_capped.max_height == 48,
            "Working preview recipe must respect the smaller Asset maxResolution limit.");

    project["assets"]["opaque-colors"]["data"]["videoEncoding"] = jsoncons::json::object(
        {{"quality", "lossless"}, {"maxResolution", jsoncons::json::object({{"kind", "source"}})}});
    const auto working_ceiling =
        cli::resolve_effective_video_picture_recipe(project, "opaque-colors", 32);
    require(working_ceiling.working && working_ceiling.max_width == 56 &&
                working_ceiling.max_height == 32,
            "Working preview recipe must clamp source-size Assets to the local editor ceiling.");

    // 2. Actual output inspection across lossy presets, lossless, fitted bounds, smaller inputs,
    //    and working preview (fast lossy even when distribution quality is lossless).
    ScopedEnv env_ffmpeg("NOVELTEA_FFMPEG", real_ffmpeg.string());
    const auto run_prepare = [&](const jsoncons::json& encoding, unsigned working_height) {
        auto copy = project;
        copy["assets"]["opaque-colors"]["data"]["videoEncoding"] = encoding;
        auto artifact = make_empty_media_artifact();
        cli::prepare_native_runtime_media(artifact, copy, revisions, project_root, {}, {}, {}, {},
                                          std::nullopt, nullptr, working_height);
        return extract_prepared_manifest(artifact).at("videos").at(0);
    };

    const auto low_out = run_prepare(
        jsoncons::json::object(
            {{"quality", "low"}, {"maxResolution", jsoncons::json::object({{"kind", "source"}})}}),
        0);
    const auto high_out = run_prepare(
        jsoncons::json::object(
            {{"quality", "high"}, {"maxResolution", jsoncons::json::object({{"kind", "source"}})}}),
        0);
    const auto lossless_out = run_prepare(
        jsoncons::json::object({{"quality", "lossless"},
                                {"maxResolution", jsoncons::json::object({{"kind", "source"}})}}),
        0);
    require(low_out.at("contentHash") != high_out.at("contentHash") &&
                high_out.at("contentHash") != lossless_out.at("contentHash") &&
                low_out.at("contentHash") != lossless_out.at("contentHash"),
            "Distinct quality presets must produce distinct prepared-media cache keys.");
    require(low_out.at("browserVideo").at("width") == 96 &&
                low_out.at("browserVideo").at("height") == 64 &&
                lossless_out.at("browserVideo").at("width") == 96 &&
                lossless_out.at("browserVideo").at("height") == 64,
            "Source maxResolution must preserve native 96x64 dimensions.");
    require(low_out.at("samples") == lossless_out.at("samples"),
            "Quality presets must preserve authored sample timing identically.");

    // Verify actual encoded file bytes, WebM headers, and canonical recipe metadata in
    // focused-cache.json across lossy and lossless profiles.
    const auto cache_dir = cli::prepared_media_cache_dir(project_root);
    const auto low_dir = cache_dir / low_out.at("contentHash").as<std::string>();
    const auto lossless_dir = cache_dir / lossless_out.at("contentHash").as<std::string>();
    const auto low_bytes = read_file_bytes(low_dir / "opaque.webm");
    const auto lossless_bytes = read_file_bytes(lossless_dir / "opaque.webm");
    require(low_bytes.starts_with("\x1a\x45\xdf\xa3") &&
                lossless_bytes.starts_with("\x1a\x45\xdf\xa3") && low_bytes != lossless_bytes,
            "Low and Lossless profiles must emit distinct valid VP9 WebM streams.");
    const auto low_meta =
        noveltea::core::json_access::parse(read_file_bytes(low_dir / "focused-cache.json")).value();
    const auto lossless_meta =
        noveltea::core::json_access::parse(read_file_bytes(lossless_dir / "focused-cache.json"))
            .value();
    require(low_meta.at("recipe").at("profile") == "low-crf38-good4" &&
                low_meta.at("recipe").at("gop") == 120 &&
                low_meta.at("recipe").at("mode") == "distribution" &&
                lossless_meta.at("recipe").at("profile") == "lossless-good2" &&
                lossless_meta.at("recipe").at("gop") == 120 &&
                lossless_meta.at("recipe").at("colorConversion") == "bt709-yuv420p-8bit-tv",
            "focused-cache.json must record the canonical distribution picture recipe.");

    // On textured footage (deterministic spatial/temporal pattern), Lossless must be strictly
    // larger than Low lossy.
    const std::string textured_rel = "assets/video/textured-quality.mp4";
    run_ffmpeg_direct(
        real_ffmpeg, {"-hide_banner", "-loglevel", "error", "-nostdin", "-y", "-i",
                      (project_root / video_rel).string(), "-an", "-vf",
                      "format=yuv420p,geq=lum='mod(X*13+Y*7+N*29,256)':cb='mod(X*5+Y*11+N*17,256)':"
                      "cr='mod(X*17+Y*3+N*23,256)'",
                      "-c:v", "mpeg4", "-q:v", "2", (project_root / textured_rel).string()});
    const auto textured_revisions = jsoncons::json::object(
        {{textured_rel,
          authoring::exact_source_revision(read_file_bytes(project_root / textured_rel))}});
    auto textured_project = make_video_project(
        textured_rel,
        jsoncons::json::object(
            {{"anim-a",
              make_animation_record("Textured Quality", 96, 64,
                                    jsoncons::json::array({make_video_motion("m", 0, 500)}))}}));
    const auto prepare_textured = [&](const std::string& quality) {
        auto copy = textured_project;
        copy["assets"]["opaque-colors"]["data"]["videoEncoding"] = jsoncons::json::object(
            {{"quality", quality},
             {"maxResolution", jsoncons::json::object({{"kind", "source"}})}});
        auto artifact = make_empty_media_artifact();
        cli::prepare_native_runtime_media(artifact, copy, textured_revisions, project_root, {});
        const auto hash = extract_prepared_manifest(artifact)
                              .at("videos")
                              .at(0)
                              .at("contentHash")
                              .as<std::string>();
        return fs::file_size(cache_dir / hash / "opaque.webm");
    };
    const auto textured_low_size = prepare_textured("low");
    const auto textured_lossless_size = prepare_textured("lossless");
    require(textured_low_size > 0 && textured_lossless_size > textured_low_size,
            "Lossless VP9 output must be larger than Low lossy output on textured footage.");

    // Smaller input must never upscale when maxResolution exceeds source dimensions.
    const auto no_upscale = run_prepare(
        jsoncons::json::object(
            {{"quality", "high"},
             {"maxResolution", jsoncons::json::object({{"kind", "preset"}, {"preset", "1080p"}})}}),
        0);
    require(no_upscale.at("browserVideo").at("width") == 96 &&
                no_upscale.at("browserVideo").at("height") == 64,
            "Max resolution larger than the 96x64 input must not upscale.");

    // Aspect-preserving fit downscale without stretching.
    const auto fitted = run_prepare(
        jsoncons::json::object(
            {{"quality", "high"},
             {"maxResolution",
              jsoncons::json::object({{"kind", "custom"}, {"width", 48}, {"height", 48}})}}),
        0);
    require(fitted.at("browserVideo").at("width") == 48 &&
                fitted.at("browserVideo").at("height") == 32 &&
                fitted.at("samples") == lossless_out.at("samples"),
            "Custom 48x48 bound must fit 96x64 to 48x32 without stretching or altering timing.");

    // Export-only quality change (High vs. Lossless) must reuse the exact same working cache entry.
    const auto working_high = run_prepare(
        jsoncons::json::object(
            {{"quality", "high"}, {"maxResolution", jsoncons::json::object({{"kind", "source"}})}}),
        32);
    const auto working_lossless = run_prepare(
        jsoncons::json::object({{"quality", "lossless"},
                                {"maxResolution", jsoncons::json::object({{"kind", "source"}})}}),
        32);
    require(working_high.at("contentHash") == working_lossless.at("contentHash") &&
                working_high.at("browserVideo").at("width") == 48 &&
                working_high.at("browserVideo").at("height") == 32,
            "Export-only quality changes (including Lossless) must reuse the same working media.");

    std::cout << "Video quality and resolution certification passed.\n";
}

void certify_platform_video_exports(const fs::path& projects_dir)
{
    const auto feature_lab = projects_dir / "feature-lab";
    const auto video_fixture = feature_lab / "assets/video/opaque-colors.mp4";
    if (!fs::is_regular_file(video_fixture))
        return;
    fs::path real_ffmpeg;
    if (const auto* env_ffmpeg = std::getenv("NOVELTEA_FFMPEG"); env_ffmpeg && *env_ffmpeg)
        real_ffmpeg = env_ffmpeg;
    else
        real_ffmpeg =
            projects_dir.parent_path().parent_path() / "build/cli/linux/tools/ffmpeg/bin/ffmpeg";
    if (!fs::is_regular_file(real_ffmpeg)) {
        std::cout << "Skipping platform video export certification (pinned FFmpeg unavailable).\n";
        return;
    }

    const auto scratch =
        fs::temp_directory_path() /
        ("noveltea-platform-video-export-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct ScratchGuard {
        fs::path path;
        ~ScratchGuard()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } guard{scratch};

    const auto project_root = scratch / "project";
    const auto video_rel = std::string("assets/video/opaque-colors.mp4");
    fs::create_directories((project_root / video_rel).parent_path());
    fs::copy_file(video_fixture, project_root / video_rel);
    const auto source_bytes = read_file_bytes(project_root / video_rel);
    const auto source_rev = "sha256:" + noveltea::core::sha256_hex(std::as_bytes(
                                            std::span(source_bytes.data(), source_bytes.size())));
    jsoncons::json revisions =
        jsoncons::json::object({{video_rel, authoring::exact_source_revision(source_bytes)}});

    const auto make_project = [&]() {
        return jsoncons::json::object(
            {{"settings",
              jsoncons::json::object(
                  {{"display",
                    jsoncons::json::object(
                        {{"referenceResolution",
                          jsoncons::json::object({{"width", 1920}, {"height", 1080}})}})},
                   {"video",
                    jsoncons::json::object(
                        {{"quality", "medium"},
                         {"maxResolution",
                          jsoncons::json::object({{"kind", "preset"}, {"preset", "1080p"}})}})}})},
             {"assets",
              jsoncons::json::object(
                  {{"opaque-colors",
                    jsoncons::json::object(
                        {{"data",
                          jsoncons::json::object(
                              {{"kind", "video"},
                               {"source", jsoncons::json::object({{"path", video_rel}})},
                               {"videoEncoding",
                                jsoncons::json::object(
                                    {{"quality", "high"},
                                     {"maxResolution",
                                      jsoncons::json::object({{"kind", "source"}})}})}})}})}})},
             {"animations",
              jsoncons::json::object(
                  {{"anim-a", make_animation_record(
                                  "Platform Export", 96, 64,
                                  jsoncons::json::array({make_video_motion("m", 0, 500)}))}})}});
    };
    const auto project = make_project();

    // 1. Platform overrides apply after Project and Asset settings.
    const jsoncons::json platform_low = jsoncons::json::object(
        {{"quality", "low"},
         {"maxResolution",
          jsoncons::json::object({{"kind", "custom"}, {"width", 48}, {"height", 48}})}});
    const auto recipe_default =
        cli::resolve_effective_video_picture_recipe(project, "opaque-colors", 0, nullptr);
    require(recipe_default.quality == cli::VideoPictureQuality::High &&
                recipe_default.max_width == 0 && recipe_default.max_height == 0,
            "Without platform override, Asset settings must win over Project defaults.");
    const auto recipe_platform =
        cli::resolve_effective_video_picture_recipe(project, "opaque-colors", 0, &platform_low);
    require(recipe_platform.quality == cli::VideoPictureQuality::Low &&
                recipe_platform.max_width == 48 && recipe_platform.max_height == 48,
            "Platform override must win over both Project defaults and Asset overrides.");

    // 2. Inspect before build reports cached=false; Prepare for Export builds directly from source
    //    and populates verified cached bytes without a full export.
    const auto log_path = scratch / "ffmpeg-platform.log";
    const auto wrapper = scratch / "ffmpeg-platform-wrapper.sh";
    {
        std::ofstream out(wrapper, std::ios::binary | std::ios::trunc);
        out << "#!/usr/bin/env bash\n"
               "set -euo pipefail\n"
               "REAL_FFMPEG=\""
            << real_ffmpeg.string() << "\"\nLOG_PATH=\"" << log_path.string()
            << "\"\nkind=\"other\"\nprev=\"\"\n"
               "for arg in \"$@\"; do\n"
               "  if [[ \"$arg\" == \"-version\" ]]; then kind=\"version\"; fi\n"
               "  if [[ \"$prev\" == \"-c:v\" && \"$arg\" == \"libvpx-vp9\" ]]; then "
               "kind=\"video_encode\"; fi\n"
               "  if [[ \"$prev\" == \"-c:v\" && \"$arg\" == \"libwebp_anim\" ]]; then "
               "kind=\"alpha_encode\"; fi\n"
               "  if [[ \"$prev\" == \"-f\" && \"$arg\" == \"null\" && \"$kind\" == \"other\" ]]; "
               "then kind=\"probe\"; fi\n"
               "  prev=\"$arg\"\n"
               "done\n"
               "echo \"$kind\" >> \"$LOG_PATH\"\n"
               "exec \"$REAL_FFMPEG\" \"$@\"\n";
    }
    fs::permissions(wrapper, fs::perms::owner_all, fs::perm_options::replace);
    ScopedEnv ffmpeg_guard("NOVELTEA_FFMPEG", wrapper.string());
    const auto reset_counts = [&]() {
        std::error_code ignored;
        fs::remove(log_path, ignored);
    };

    const jsoncons::json before_inspect = cli::inspect_prepared_video_cache_entry(
        project_root, video_rel, source_rev, project_root, recipe_platform);
    require(before_inspect.at("cached") == false &&
                !before_inspect.at("contentHash").as<std::string>().empty(),
            "Inspecting an unbuilt export recipe must report cached=false without running FFmpeg.");
    require(parse_ffmpeg_counts(log_path).video_encodes == 0,
            "Cache inspection must not invoke FFmpeg.");

    reset_counts();
    const jsoncons::json prepared_single = cli::prepare_export_video(
        project_root, video_rel, source_rev, cli::kDefaultPreparedMediaCacheBudgetBytes,
        project_root, recipe_platform);
    require(parse_ffmpeg_counts(log_path).video_encodes == 1 &&
                prepared_single.at("contentHash") == before_inspect.at("contentHash") &&
                prepared_single.at("totalBytes").as<std::uint64_t>() > 0 &&
                prepared_single.at("browserVideo").at("width") == 48 &&
                prepared_single.at("browserVideo").at("height") == 32,
            "Prepare for Export must build the selected platform recipe directly from source.");

    const jsoncons::json after_inspect = cli::inspect_prepared_video_cache_entry(
        project_root, video_rel, source_rev, project_root, recipe_platform);
    require(after_inspect.at("cached") == true &&
                after_inspect.at("totalBytes") == prepared_single.at("totalBytes") &&
                after_inspect.at("contentHash") == prepared_single.at("contentHash"),
            "Inspecting after Prepare for Export must report the verified cached size.");

    // 3. Matching platform export reuses the prepared result (0 encodes), another platform with
    //    identical requirements also reuses it (0 encodes), and changing only one platform
    //    regenerates only that target while leaving the first target warm.
    reset_counts();
    const auto run_platform_export = [&](const jsoncons::json& platform_override) {
        auto artifact = make_empty_media_artifact();
        if (!platform_override.is_null())
            artifact["profile"] = jsoncons::json::object({{"video", platform_override}});
        cli::prepare_native_runtime_media(artifact, project, revisions, project_root, {});
        return extract_prepared_manifest(artifact).at("videos").at(0);
    };
    const auto web_export = run_platform_export(platform_low);
    const auto android_matching_export = run_platform_export(platform_low);
    require(parse_ffmpeg_counts(log_path).video_encodes == 0 &&
                web_export.at("contentHash") == prepared_single.at("contentHash") &&
                android_matching_export.at("contentHash") == prepared_single.at("contentHash"),
            "Matching platform exports must reuse the exact prepared result with 0 encodes.");

    const auto desktop_high = jsoncons::json::object({{"quality", "very-high"}});
    const auto desktop_export = run_platform_export(desktop_high);
    require(parse_ffmpeg_counts(log_path).video_encodes == 1 &&
                desktop_export.at("contentHash") != web_export.at("contentHash") &&
                desktop_export.at("browserVideo").at("width") == 96 &&
                desktop_export.at("browserVideo").at("height") == 64,
            "Changing one platform override must encode only that distinct target.");
    const auto web_repeat = run_platform_export(platform_low);
    require(parse_ffmpeg_counts(log_path).video_encodes == 1 &&
                web_repeat.at("contentHash") == web_export.at("contentHash"),
            "Re-exporting the unchanged platform must still hit cache with 0 additional encodes.");

    // 4. Stale source revision fails closed with SourceDrift.
    bool drift_rejected = false;
    try {
        (void)cli::prepare_export_video(project_root, video_rel, "sha256:" + std::string(64, '0'),
                                        cli::kDefaultPreparedMediaCacheBudgetBytes, project_root,
                                        recipe_platform);
    } catch (const cli::MediaPreparationError& error) {
        drift_rejected = (error.kind == cli::MediaFailureKind::SourceDrift);
    }
    require(drift_rejected, "Stale source revision must fail closed with SourceDrift.");

    std::cout << "Platform video export certification passed.\n";
}

void certify_video_transparency_and_filtering(const fs::path& projects_dir)
{
    const auto feature_lab = projects_dir / "feature-lab";
    const auto video_fixture = feature_lab / "assets/video/opaque-colors.mp4";
    if (!fs::is_regular_file(video_fixture))
        return;
    fs::path real_ffmpeg;
    if (const auto* env_ffmpeg = std::getenv("NOVELTEA_FFMPEG"); env_ffmpeg && *env_ffmpeg)
        real_ffmpeg = env_ffmpeg;
    else
        real_ffmpeg =
            projects_dir.parent_path().parent_path() / "build/cli/linux/tools/ffmpeg/bin/ffmpeg";
    if (!fs::is_regular_file(real_ffmpeg)) {
        std::cout
            << "Skipping video transparency/filtering certification (pinned FFmpeg unavailable).\n";
        return;
    }

    const auto scratch =
        fs::temp_directory_path() /
        ("noveltea-video-transparency-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct ScratchGuard {
        fs::path path;
        ~ScratchGuard()
        {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } guard{scratch};

    const auto project_root = scratch / "project";
    const auto pic_rel = std::string("assets/video/picture.mp4");
    const auto mask_a_rel = std::string("assets/video/mask-a.mp4");
    const auto mask_b_rel = std::string("assets/video/mask-b.mp4");
    fs::create_directories((project_root / pic_rel).parent_path());
    fs::copy_file(video_fixture, project_root / pic_rel);
    fs::copy_file(video_fixture, project_root / mask_a_rel);
    // Slightly modify mask-b metadata so it has a distinct source hash with identical timing.
    const auto mask_b_cmd =
        "\"" + real_ffmpeg.string() + "\" -nostdin -hide_banner -loglevel error -y -i \"" +
        (project_root / pic_rel).string() + "\" -metadata comment=mask-b -c copy \"" +
        (project_root / mask_b_rel).string() + "\"";
    require(std::system(mask_b_cmd.c_str()) == 0 && fs::is_regular_file(project_root / mask_b_rel),
            "Failed to generate distinct mask-b video fixture.");

    const auto pic_bytes = read_file_bytes(project_root / pic_rel);
    const auto mask_a_bytes = read_file_bytes(project_root / mask_a_rel);
    const auto mask_b_bytes = read_file_bytes(project_root / mask_b_rel);
    const jsoncons::json revisions =
        jsoncons::json::object({{pic_rel, authoring::exact_source_revision(pic_bytes)},
                                {mask_a_rel, authoring::exact_source_revision(mask_a_bytes)},
                                {mask_b_rel, authoring::exact_source_revision(mask_b_bytes)}});

    const auto wrapper = scratch / "counting-ffmpeg.sh";
    const auto log_path = scratch / "ffmpeg-transparency.log";
    write_file_bytes(wrapper, "#!/usr/bin/env bash\n"
                              "set -euo pipefail\n"
                              "REAL_FFMPEG=\"" +
                                  real_ffmpeg.string() +
                                  "\"\n"
                                  "LOG_PATH=\"" +
                                  log_path.string() +
                                  "\"\n"
                                  "kind=\"other\"\n"
                                  "prev=\"\"\n"
                                  "seen_input=0\n"
                                  "for arg in \"$@\"; do\n"
                                  "  if [[ \"$prev\" == \"-c:v\" && \"$arg\" == \"libvpx-vp9\" && "
                                  "\"$seen_input\" == 1 ]]; "
                                  "then kind=\"video_encode\"; fi\n"
                                  "  if [[ \"$arg\" == -i ]]; then seen_input=1; fi\n"
                                  "  prev=\"$arg\"\n"
                                  "done\n"
                                  "echo \"$kind\" >> \"$LOG_PATH\"\n"
                                  "exec \"$REAL_FFMPEG\" \"$@\"\n");
    fs::permissions(wrapper, fs::perms::owner_all, fs::perm_options::replace);
    const ScopedEnv env_ffmpeg("NOVELTEA_FFMPEG", wrapper.string());
    const auto reset_counts = [&]() {
        std::error_code ignored;
        fs::remove(log_path, ignored);
    };

    const auto make_video_asset = [](const std::string& rel_path) {
        return jsoncons::json::object(
            {{"data",
              jsoncons::json::object(
                  {{"kind", "video"}, {"source", jsoncons::json::object({{"path", rel_path}})}})}});
    };
    const auto make_asset_ref = [](const std::string& id) {
        return jsoncons::json::object(
            {{"$ref", jsoncons::json::object({{"collection", "assets"}, {"id", id}})}});
    };
    const auto make_project = [&](const std::string& filtering, const std::string& mask_id) {
        auto visual = jsoncons::json::object(
            {{"kind", "video"},
             {"video", make_asset_ref("pic")},
             {"startMs", 0},
             {"endMs", jsoncons::json::null()},
             {"autoplay", true},
             {"speed", 1},
             {"loop", true},
             {"filtering", filtering},
             {"transparency", jsoncons::json::object({{"mode", "external-mask"},
                                                      {"mask", make_asset_ref(mask_id)}})}});
        auto node = jsoncons::json::object({{"id", "vid-node"}, {"visual", std::move(visual)}});
        auto stage = jsoncons::json::object(
            {{"data",
              jsoncons::json::object({{"nodes", jsoncons::json::array({std::move(node)})}})}});
        return jsoncons::json::object(
            {{"settings",
              jsoncons::json::object(
                  {{"display",
                    jsoncons::json::object(
                        {{"referenceResolution",
                          jsoncons::json::object({{"width", 1920}, {"height", 1080}})}})}})},
             {"assets", jsoncons::json::object({{"pic", make_video_asset(pic_rel)},
                                                {"mask-a", make_video_asset(mask_a_rel)},
                                                {"mask-b", make_video_asset(mask_b_rel)}})},
             {"stages", jsoncons::json::object({{"stage-1", std::move(stage)}})},
             {"animations", jsoncons::json::object()}});
    };

    const auto run_prepare = [&](const std::string& filtering, const std::string& mask_id) {
        auto artifact = make_empty_media_artifact();
        cli::MediaPreparationOptions opts;
        opts.focused_direct_videos = {"pic"};
        cli::prepare_native_runtime_media(artifact, make_project(filtering, mask_id), revisions,
                                          project_root, {}, {}, {}, {}, std::nullopt, nullptr, 0,
                                          opts);
        return extract_prepared_manifest(artifact).at("videos");
    };

    reset_counts();
    const auto videos_linear = run_prepare("linear", "mask-a");
    std::string pic_hash_1;
    bool mask_a_has_luma = false;
    for (const auto& entry : videos_linear.array_range()) {
        if (entry.at("assetId") == "pic")
            pic_hash_1 = entry.at("contentHash").as<std::string>();
        if (entry.at("assetId") == "mask-a" && entry.contains("maskAlphaWebp"))
            mask_a_has_luma = true;
    }
    require(!pic_hash_1.empty() && mask_a_has_luma,
            "External mask video must produce a maskAlphaWebp sidecar alongside picture video.");

    // Toggling filtering Linear -> Nearest triggers zero new encodes.
    reset_counts();
    const auto videos_nearest = run_prepare("nearest", "mask-a");
    require(parse_ffmpeg_counts(log_path).video_encodes == 0,
            "Changing video filtering from linear to nearest must trigger 0 new encodes.");

    // Swapping only the external mask video reuses the unchanged picture bytes (exact contentHash).
    reset_counts();
    const auto videos_mask_b = run_prepare("nearest", "mask-b");
    std::string pic_hash_2;
    bool mask_b_has_luma = false;
    for (const auto& entry : videos_mask_b.array_range()) {
        if (entry.at("assetId") == "pic")
            pic_hash_2 = entry.at("contentHash").as<std::string>();
        if (entry.at("assetId") == "mask-b" && entry.contains("maskAlphaWebp"))
            mask_b_has_luma = true;
    }
    require(pic_hash_2 == pic_hash_1 && mask_b_has_luma,
            "Changing only the external mask must reuse unchanged picture bytes and produce the "
            "new maskAlphaWebp.");

    std::cout << "Video transparency and filtering certification passed.\n";
}
#endif
} // namespace

int main(int argc, char** argv)
{
    try {
#if !defined(_WIN32)
        if (argc == 3 && std::string_view(argv[1]) == "--prepare-video-child")
            return run_prepare_video_child(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--certify-cinematic-video-audio") {
            certify_cinematic_video_audio_preparation(fs::weakly_canonical(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--certify-video-transparency-filtering") {
            certify_video_transparency_and_filtering(fs::weakly_canonical(argv[2]));
            return 0;
        }
#endif
        if (argc == 3 && std::string_view(argv[1]) == "--model-package-admission") {
            // Exercise the actual exported ZIP through the ordinary player
            // bootstrap boundary, not a synthetic manifest or mocked loader.
            const auto request = noveltea::core::json_access::parse(std::cin).value();
            const auto read = [](const fs::path& path) {
                std::ifstream stream(path, std::ios::binary);
                require(bool(stream), "Could not read " + path.string());
                return std::string{std::istreambuf_iterator<char>(stream),
                                   std::istreambuf_iterator<char>()};
            };
            const auto bytes = read(argv[2]);
            const auto package = std::as_bytes(std::span(bytes));
            const auto features = request.at("features").as<std::vector<std::string>>();
            const auto config =
                noveltea::core::json_access::dump(jsoncons::json(jsoncons::json::object(
                    {{"format", "noveltea.player-config"},
                     {"formatVersion", 1},
                     {"displayName", "Model Reference"},
                     {"applicationId", "org.noveltea.model-reference"},
                     {"saveNamespace", "org.noveltea.model-reference"},
                     {"versionName", "0.1.0"},
                     {"package", jsoncons::json::object({{"path", "fixture.ntpkg"},
                                                         {"sha256", core::sha256_hex(package)}})},
                     {"capabilities", jsoncons::json::array()},
                     {"display", jsoncons::json::object(
                                     {{"referenceResolution",
                                       jsoncons::json::object({{"width", 1280}, {"height", 720}})},
                                      {"worldRasterPolicy", "capped"},
                                      {"barColor", "#000000"}})},
                     {"accessibility",
                      jsoncons::json::object(
                          {{"uiScale", jsoncons::json::object(
                                           {{"enabled", true}, {"minimum", 1}, {"maximum", 2}})},
                           {"textScale",
                            jsoncons::json::object(
                                {{"enabled", true}, {"minimum", 1}, {"maximum", 2}})}})}})));
            const auto admit = [&](const std::vector<std::string>& available) {
                return core::verify_player_config_and_package_view(config, package, {}, available);
            };
            const auto admitted = admit(features);
            for (const auto& diagnostic : admitted.diagnostics)
                std::cerr << diagnostic.path << ": " << diagnostic.message << '\n';
            require(admitted.success(), "Actual package rejected with its required features.");
            for (const std::string feature : {"model-3d", "model-3d-ozz"}) {
                if (std::ranges::find(features, feature) == features.end())
                    continue;
                auto available = features;
                std::erase(available, feature);
                const auto rejected = admit(available);
                require(!rejected.success() &&
                            std::ranges::any_of(
                                rejected.diagnostics,
                                [&](const auto& d) {
                                    return d.category ==
                                               core::PlayerBootstrapError::PackageContent &&
                                           d.path == "/package/required_features" &&
                                           d.message.find(feature) != std::string::npos;
                                }),
                        "Missing " + feature + " did not fail closed at package admission.");
            }
            if (request.contains("preparedModel")) {
                const auto source = read(request.at("preparedModel").as<std::string>());
                const auto artifact = std::as_bytes(std::span(source));
                const auto decoded = core::decode_prepared_model(artifact);
                require(bool(decoded), "Exported Prepared Model cannot be decoded.");
                require(!core::decode_prepared_model(artifact.first(artifact.size() - 1)),
                        "Truncated exported Prepared Model was admitted.");
                const auto& clips = decoded.value().clips;
                require(!clips.empty(), "Animated package did not contain Ozz clips.");
                // The Prepared Model can have a humanoid/VRM tail after its
                // length-prefixed Ozz clips. Locate the actual clip payload
                // instead of assuming it ends at the artifact boundary.
                const auto& clip = clips.back();
                require(!clip.empty(), "Invalid embedded clip length.");
                const auto found =
                    std::search(artifact.begin(), artifact.end(), clip.begin(), clip.end());
                require(found != artifact.end(), "Prepared Model clip payload missing.");
                const auto offset = static_cast<std::size_t>(found - artifact.begin());
                std::vector<std::byte> corrupt(artifact.begin(), artifact.end());
                corrupt[offset] ^= std::byte{0xff};
                require(!core::decode_prepared_model(corrupt),
                        "Outer-valid corrupt Ozz clip was admitted.");
            }
            std::cout
                << "Model Reference actual package admission and negative feature gates passed.\n";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--model-texture-journal") {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            const auto model_owner = "assets/" + request.at("assetId").as<std::string>();
            const auto image_record = request.at("image");
            const auto image_owner = "assets/" + image_record.at("id").as<std::string>();
            const auto image_path =
                image_record.at("data").at("source").at("path").as<std::string>();
            const auto binding_path = "/" + model_owner + "/data/modelBindings";
            const auto model_file = root / ("records/" + model_owner + ".yaml");
            const auto image_file = root / ("records/" + image_owner + ".yaml");
            const auto staged =
                ".noveltea/native-asset-import/123e4567-e89b-12d3-a456-426614174000";
            const auto read = [](const fs::path& file) {
                std::ifstream stream(file, std::ios::binary);
                require(bool(stream), "Could not read " + file.string());
                return std::string(std::istreambuf_iterator<char>(stream), {});
            };
            const auto original_model = read(model_file);
            const auto bytes = read(request.at("extractedFile").as<std::string>());
            fs::create_directories((root / staged).parent_path());
            std::ofstream(root / staged, std::ios::binary).write(bytes.data(), bytes.size());
            std::string error;
            auto project = authoring::ProjectSession::open_editor(root, error);
            require(project != nullptr, error);
            require(project->inspect_record(model_owner).accepted, "Model record not admitted.");
            const auto source = noveltea::core::json_access::parse(
                                    project->record_snapshots().at(model_owner).source_json)
                                    .value();
            const auto& data = source.at("data");
            const auto had_bindings = data.contains("modelBindings");
            const auto original_bindings = noveltea::core::json_access::value_or(
                data, "modelBindings", jsoncons::json(jsoncons::json::array()));
            auto bindings = original_bindings;
            bindings.push_back(request.at("binding"));
            using Operation = authoring::RoomPatch::Operation;
            const std::vector<authoring::RoomPatch> forward{
                {Operation::Add, "/" + image_owner,
                 noveltea::core::json_access::dump(image_record)},
                {had_bindings ? Operation::Replace : Operation::Add, binding_path,
                 noveltea::core::json_access::dump(bindings)},
            };
            const std::vector<authoring::RoomPatch> inverse{
                {had_bindings ? Operation::Replace : Operation::Remove, binding_path,
                 had_bindings ? noveltea::core::json_access::dump(original_bindings) : ""},
                {Operation::Remove, "/" + image_owner, ""},
            };
            const std::vector<std::string> owners{model_owner, image_owner};
            const auto edit = [&](const std::vector<authoring::RoomPatch>& patches) {
                const auto edited = project->patch(project->snapshot().working_revision, patches);
                require(edited.accepted, edited.error);
            };
            const auto save = [&](const authoring::ProjectAssetTransition& transition) {
                return project->save_owners(project->snapshot().working_revision, owners, false,
                                            authoring::TransactionDecision::KeepComments, {}, {},
                                            transition);
            };
            edit(forward);
            authoring::ProjectAssetTransition publish;
            publish.kind = authoring::ProjectAssetTransition::Kind::Publish;
            publish.publications.push_back(
                {image_path, staged, authoring::exact_source_revision(bytes)});
            auto stale = publish;
            stale.publications.front().source_revision =
                "xxh3-128:00000000000000000000000000000000";
            require(!save(stale).accepted && read(model_file) == original_model &&
                        !fs::exists(image_file) && !fs::exists(root / image_path) &&
                        read(root / staged) == bytes,
                    "Rejected extraction must leave both records and the binary unchanged.");
            const auto saved = save(publish);
            require(saved.accepted, saved.error);
            require(fs::exists(image_file) && read(model_file) != original_model &&
                        read(root / image_path) == bytes && !fs::exists(root / staged),
                    "Extraction must publish both records and exact bytes.");
            edit(inverse);
            authoring::ProjectAssetTransition trash;
            trash.paths = {image_path};
            const auto undone = save(trash);
            require(undone.accepted && undone.asset_trash_moves.size() == 1, undone.error);
            const auto trash_path = root / undone.asset_trash_moves.front().second;
            require(!fs::exists(image_file) && !fs::exists(root / image_path) &&
                        read(trash_path) == bytes,
                    "Undo must remove the image record and binary together.");
            const auto reverted = noveltea::core::json_access::parse(
                                      project->record_snapshots().at(model_owner).source_json)
                                      .value();
            require(noveltea::core::json_access::value_or(
                        reverted.at("data"), "modelBindings",
                        jsoncons::json(jsoncons::json::array())) == original_bindings,
                    "Undo must restore the original bindings.");
            edit(forward);
            authoring::ProjectAssetTransition restore;
            restore.kind = authoring::ProjectAssetTransition::Kind::Restore;
            restore.moves = undone.asset_trash_moves;
            const auto reverted_yaml = read(model_file);
            auto wrong_restore = restore;
            wrong_restore.moves.front().second += ".invalid";
            require(!save(wrong_restore).accepted && read(model_file) == reverted_yaml &&
                        !fs::exists(image_file) && !fs::exists(root / image_path) &&
                        read(trash_path) == bytes,
                    "Invalid restore identity must not publish either owner or consume trash.");
            const auto redone = save(restore);
            require(redone.accepted && fs::exists(image_file) && !fs::exists(trash_path) &&
                        read(root / image_path) == bytes,
                    "Redo must restore exact bytes and both records: " + redone.error);
            const auto restored = noveltea::core::json_access::parse(
                                      project->record_snapshots().at(model_owner).normalized_json)
                                      .value();
            require(restored.at("data").at("modelBindings") == bindings,
                    "Redo must restore the binding key and image reference: " +
                        noveltea::core::json_access::dump(restored.at("data").at("modelBindings")) +
                        " expected " + noveltea::core::json_access::dump(bindings));
            std::cout << "{\"ok\":true}";
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--detached-document-witness") {
            // A normalized, already-detached test fixture. Source-admission
            // itself is exercised by the real ProjectSession witnesses below.
            const auto root = fs::canonical(argv[2]);
            const auto private_root = root / "private";
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            authoring::ProjectSession::FocusedWorkingPreparation snapshot;
            snapshot.accepted = true;
            snapshot.graph_generation = 1;
            snapshot.project_json = noveltea::core::json_access::dump(request.at("project"));
            snapshot.locale = request.at("locale").as<std::string>();
            for (const auto& entry : fs::recursive_directory_iterator(root)) {
                if (!entry.is_regular_file())
                    continue;
                std::ifstream file(entry.path(), std::ios::binary);
                const std::string bytes{std::istreambuf_iterator<char>(file),
                                        std::istreambuf_iterator<char>()};
                snapshot.source_revisions.emplace(
                    entry.path().lexically_relative(root).generic_string(),
                    authoring::exact_source_revision(bytes));
            }
            fs::create_directory(private_root);
            cli::FocusedStageOptions options{.id = request.at("recordId").as<std::string>(),
                                             .request_id = "detached-test-witness"};
            options.subject = request.at("subject").as<std::string>();
            options.locale = snapshot.locale;
            options.context = cli::FocusedPreparationContext::InteractiveEditor;
            options.inputs = noveltea::core::json_access::value_or(
                request, "testInputs", jsoncons::json(jsoncons::json::object()));
            options.space =
                noveltea::core::json_access::value_or(request, "space", std::string("canvas-2d"));
            if (request.contains("sampleTimeMs") && !request.at("sampleTimeMs").is_null())
                options.editor_sample_time_ms = request.at("sampleTimeMs").as<std::uint64_t>();
            if (request.contains("roomContext"))
                options.room_context = cli::FocusedStageOptions::RoomContext{
                    request.at("roomContext").at("room").as<std::string>(),
                    request.at("roomContext").at("slot").as<std::string>()};
            const auto prepared = cli::prepare_focused_stage(snapshot, root, private_root, options);
            std::string diagnostics;
            for (const auto& item : prepared.diagnostics)
                diagnostics += item.message + "\n";
            require(prepared.prepared.has_value(), diagnostics);
            std::cout << noveltea::core::json_access::dump(prepared.prepared->request_wire);
            return 0;
        }
        if (argc == 6 && std::string_view(argv[1]) == "--humanoid-audition-witness") {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto inputs = noveltea::core::json_access::parse(input).value();
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            std::set<std::string> extra_owners;
            if (inputs.contains("externalVrma"))
                extra_owners.insert("assets/" +
                                    inputs.at("externalVrma").at("assetId").as<std::string>());
            const auto admitted =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], extra_owners, true);
            require(admitted.accepted, admitted.error);
            const jsoncons::json request = jsoncons::json::object(
                {{"expectedWorkingRevision", admitted.working_revision},
                 {"requestId", "humanoid-audition"},
                 {"shaderVariant", "glsl-330"},
                 {"projectRoot", root.string()},
                 {"privateRoot", (fixture.directory / "private").string()},
                 {"snapshot",
                  jsoncons::json::object(
                      {{"accepted", true},
                       {"workingRevision", admitted.working_revision},
                       {"sourceRevision", "xxh3-128:" + std::string(32, 'a')},
                       {"graphGeneration", *admitted.graph_generation},
                       {"project",
                        noveltea::core::json_access::parse(admitted.project_json).value()},
                       {"sourceRevisions", admitted.source_revisions},
                       {"textOverlays", admitted.text_overlays},
                       {"shaderOverlays", admitted.shader_overlays},
                       {"localizedAssets", admitted.localized_assets},
                       {"owners", admitted.owners},
                       {"locale", admitted.locale}})},
                 {"request",
                  jsoncons::json::object(
                      {{"subject", argv[3]},
                       {"recordId", argv[4]},
                       {"locale", admitted.locale},
                       {"displayPreference", jsoncons::json::object({{"mode", "project"}})},
                       {"previewInputs", inputs}})}});
            const auto reply =
                cli::prepare_editor_focused_working(noveltea::core::json_access::dump(request));
            const auto after =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], extra_owners, true);
            require(after.accepted && admitted.project_json == after.project_json,
                    "Humanoid audition changed authored records.");
            std::cout << noveltea::core::json_access::dump(reply);
            return 0;
        }
        if ((argc == 6 || argc == 7) &&
            (std::string_view(argv[1]) == "--model-audition-witness" ||
             std::string_view(argv[1]) == "--dialogue-speech-witness")) {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const bool speech = std::string_view(argv[3]) == "dialogue-speech";
            const auto line = speech ? request.at("lineId").as<std::string>() : std::string{};
            const auto snapshot =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], {}, true, {}, line);
            require(snapshot.accepted, snapshot.error);
            cli::FocusedStageOptions options{.id = argv[4], .request_id = "model-audition-witness"};
            options.subject = argv[3];
            options.locale = snapshot.locale;
            options.shader_variant = argc == 7 && !speech ? "essl-300" : "glsl-330";
            options.context = cli::FocusedPreparationContext::InteractiveEditor;
            if (options.subject == "composition")
                options.space = "world-3d";
            if (options.subject == "model") {
                options.model_scene = request.at("sceneIndex").as<std::uint32_t>();
                if (request.contains("clipIndex") && !request.at("clipIndex").is_null())
                    options.model_clip = request.at("clipIndex").as<std::uint32_t>();
                options.model_source_revision = request.at("sourceRevision").as<std::string>();
                for (const auto* key : {"morphWeights", "nodeVisibility", "layers"})
                    if (request.contains(key)) {
                        if (options.model_preview_inputs.is_null())
                            options.model_preview_inputs = jsoncons::json::object();
                        options.model_preview_inputs[key] = request.at(key);
                    }
            } else if (options.subject == "character") {
                options.character_profile = request.at("profileId").as<std::string>();
                options.character_pose = request.at("poseId").as<std::string>();
                options.character_expression = request.at("expressionId").as<std::string>();
                if (request.contains("appearanceId"))
                    options.character_appearance = request.at("appearanceId").as<std::string>();
                if (request.contains("idleId"))
                    options.character_idle = request.at("idleId").as<std::string>();
                if (request.contains("gestureId"))
                    options.character_gesture = request.at("gestureId").as<std::string>();
                if (request.contains("sampleTimeMs") && !request.at("sampleTimeMs").is_null())
                    options.editor_sample_time_ms = request.at("sampleTimeMs").as<std::uint64_t>();
                if (request.contains("speechPreviewLevel"))
                    options.character_speech_preview =
                        request.at("speechPreviewLevel").as<double>();
                if (request.contains("framing"))
                    options.character_framing = request.at("framing").as<std::string>();
            } else if (speech) {
                options.dialogue_line = line;
                options.editor_sample_time_ms = 0;
            } else {
                options.model_audition = request;
            }
            const auto prepared =
                cli::prepare_focused_stage(snapshot, root, fixture.directory / "private", options);
            auto result = jsoncons::json(jsoncons::json::object(
                {{"ok", prepared.prepared.has_value()}, {"diagnostics", jsoncons::json::array()}}));
            for (const auto& item : prepared.diagnostics)
                result["diagnostics"].push_back(
                    jsoncons::json::object({{"code", item.code}, {"message", item.message}}));
            if (prepared.prepared) {
                result["document"] = prepared.prepared->request_wire;
                if (argc == 7) {
                    const auto output = fs::absolute(argv[6]);
                    require(fs::is_directory(output) && fs::is_empty(output),
                            "Model audition witness needs an empty directory.");
                    const auto& envelope = prepared.prepared->request_wire;
                    const auto fetch = output / "__focused-prepared" / std::string(32, 'a');
                    fs::create_directories(fetch);
                    for (std::size_t i = 0; i < envelope.at("resources").size(); ++i) {
                        const auto logical =
                            envelope.at("resources").at(i).at("logicalPath").as<std::string>();
                        require(logical.starts_with("project:/"), "Invalid Model witness path.");
                        fs::copy_file(prepared.prepared->resource_root / logical.substr(9),
                                      fetch / std::to_string(i));
                    }
                    std::ofstream(output / "focused-document.json")
                        << noveltea::core::json_access::dump(envelope);
                }
            }
            const auto after =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], {}, true, {}, line);
            require(after.accepted && snapshot.project_json == after.project_json,
                    "Model audition must not mutate the working source.");
            std::cout << noveltea::core::json_access::dump(result);
            return 0;
        }
        if ((argc == 7 || argc == 8 || argc == 9 || argc == 10) &&
            std::string_view(argv[1]) == "--emit-interactive-witness") {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            const auto output = fs::absolute(argv[6]);
            require(fs::is_directory(output) && fs::is_empty(output),
                    "Witness output must be an empty directory.");
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const auto snapshot =
                session->prepare_focused_working(0, argv[3], argv[4], argv[5], {}, true);
            require(snapshot.accepted, snapshot.error);
            cli::FocusedStageOptions options{.id = argv[4],
                                             .request_id = "native-interactive-witness"};
            options.subject = argv[3];
            options.locale = snapshot.locale;
            options.shader_variant = argc >= 8 ? argv[7] : "essl-300";
            options.context = cli::FocusedPreparationContext::InteractiveEditor;
            if (argc == 9) {
                require(options.subject == "material",
                        "Shape selection requires a Material witness.");
                options.material_shape = argv[8];
            }
            if (options.subject == "material")
                options.editor_sample_time_ms = 0;
            if (argc == 10) {
                require(options.subject == "model", "Scene selection requires a Model witness.");
                options.model_scene = static_cast<std::uint32_t>(std::stoul(argv[8]));
                options.model_source_revision = argv[9];
            }
            if (options.subject == "text-style") {
                options.text_playback = true;
                options.editor_sample_time_ms = 0;
                options.sample_text = "Alpha[wait]Beta[pause 500ms lock]Gamma[page]Next page";
            }
            const auto prepared =
                cli::prepare_focused_stage(snapshot, root, fixture.directory / "private", options);
            std::string diagnostics;
            for (const auto& item : prepared.diagnostics)
                diagnostics += item.message + "\n";
            require(prepared.prepared.has_value(), diagnostics);
            const auto& envelope = prepared.prepared->request_wire;
            const auto token = std::string(32, 'a');
            const auto fetch_root = output / "__focused-prepared" / token;
            fs::create_directories(fetch_root);
            for (std::size_t i = 0; i < envelope.at("resources").size(); ++i) {
                const auto logical =
                    envelope.at("resources").at(i).at("logicalPath").as<std::string>();
                require(logical.starts_with("project:/"), "Unexpected witness resource path.");
                fs::copy_file(prepared.prepared->resource_root / logical.substr(9),
                              fetch_root / std::to_string(i));
            }
            std::ofstream(output / "focused-document.json")
                << noveltea::core::json_access::dump(envelope);
            return 0;
        }
        if (argc == 5 && std::string_view(argv[1]) == "--room-document-witness") {
            Fixture fixture(fs::canonical(argv[2]));
            const auto root = fixture.directory / "project";
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const auto snapshot =
                session->prepare_focused_working(0, "room", argv[3], argv[4], {}, true);
            require(snapshot.accepted, snapshot.error);
            cli::FocusedStageOptions options{.id = argv[3], .request_id = "room-document-witness"};
            options.subject = "room";
            options.locale = snapshot.locale;
            options.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto prepared =
                cli::prepare_focused_stage(snapshot, root, fixture.directory / "private", options);
            std::string diagnostics;
            for (const auto& item : prepared.diagnostics)
                diagnostics += item.message + "\n";
            require(prepared.prepared.has_value(), diagnostics);
            std::cout << noveltea::core::json_access::dump(prepared.prepared->request_wire);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--room-projection-witness") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto request = noveltea::core::json_access::parse(input).value();
            auto project = request.at("project");
            if (noveltea::core::json_access::value_or(request, "managedLua", false))
                project = cli::lower_focused_room_managed_lua(
                    project, cli::lower_authoring_messages(project, true),
                    request.at("locale").as<std::string>());
            const auto projected =
                cli::lower_focused_room_semantics(project, request.at("roomId").as<std::string>(),
                                                  request.at("locale").as<std::string>());
            auto result = jsoncons::json(jsoncons::json::object(
                {{"room", projected.room},
                 {"world", projected.world},
                 {"ui", projected.ui},
                 {"layoutMounts", projected.layout_mounts},
                 {"animationIds", projected.animation_ids},
                 {"conditionVariableIds", projected.condition_variable_ids}}));
            if (request.contains("layoutDocuments"))
                result["layouts"] = cli::lower_focused_room_layout_mounts(
                    projected.layout_mounts, request.at("layoutDocuments"),
                    request.contains("executableRmlLayouts")
                        ? request.at("executableRmlLayouts").as<std::set<std::string>>()
                        : std::set<std::string>{});
            if (noveltea::core::json_access::value_or(request, "execution", false)) {
                const auto execution = cli::lower_focused_room_execution(
                    request.at("project"), request.at("roomId").as<std::string>(), projected,
                    [&](const std::string& path) {
                        return request.at("sources").at(path).as<std::string>();
                    });
                result["luaAdmission"] = execution.admission;
                result["queryState"] = execution.query_state;
                result["composition"] = execution.composition;
                result["executableRmlLayouts"] = execution.executable_rml_layouts;
            }
            std::cout << noveltea::core::json_access::dump(result);
            return 0;
        }
        if (argc == 5 && std::string_view(argv[1]) == "--room-semantics-witness") {
            const auto root = fs::canonical(argv[2]);
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const auto snapshot =
                session->prepare_focused_working(0, "room", argv[3], argv[4], {}, true);
            require(snapshot.accepted, snapshot.error);
            const auto projected = cli::lower_focused_room_semantics(
                noveltea::core::json_access::parse(snapshot.project_json).value(), argv[3],
                snapshot.locale);
            std::cout << noveltea::core::json_access::dump(jsoncons::json(jsoncons::json::object(
                {{"room", projected.room},
                 {"world", projected.world},
                 {"ui", projected.ui},
                 {"layoutMounts", projected.layout_mounts},
                 {"animationIds", projected.animation_ids},
                 {"conditionVariableIds", projected.condition_variable_ids}})));
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--pseudo-witness") {
            const std::string input{std::istreambuf_iterator<char>(std::cin),
                                    std::istreambuf_iterator<char>()};
            const auto witness = noveltea::core::json_access::parse(input).value();
            jsoncons::json results = jsoncons::json::array();
            for (const auto& source : (witness.at("texts")).array_range()) {
                const auto text = source.as<std::string>();
                const auto boundaries = [&](core::TextMarkup markup) {
                    return authoring::pseudo_localized_boundaries(
                        text, core::message_has_arguments(text), markup);
                };
                results.push_back(jsoncons::json::object(
                    {{"text", authoring::pseudo_localize_text(text).text},
                     {"plain", boundaries(core::TextMarkup::Plain)},
                     {"activeText", boundaries(core::TextMarkup::ActiveText)}}));
            }
            std::cout << noveltea::core::json_access::dump(jsoncons::json(jsoncons::json::object(
                {{"texts", results},
                 {"rml",
                  authoring::pseudo_localize_rml_messages(
                      witness.at("rml").as<std::string>(),
                      witness.at("namedSources").as<std::map<std::string, std::string>>())}})));
            return 0;
        }
        if ((argc == 6 || argc == 7) && std::string_view(argv[1]) == "--emit-worker-request") {
            const auto root = fs::canonical(argv[2]);
            const auto private_root = fs::canonical(argv[3]);
            std::string error;
            auto session = authoring::ProjectSession::open_editor(root, error);
            require(session != nullptr, error);
            const bool focus = argc == 7;
            const auto snapshot = session->prepare_focused_working(
                0, "stage", argv[4], "",
                focus ? std::set<std::string>{"assets/white", "materials/board-highlight"}
                      : std::set<std::string>{},
                focus);
            require(snapshot.accepted, snapshot.error);
            cli::FocusedStageOptions options{
                .id = argv[4], .request_id = "worker-witness", .width = 1280, .height = 720};
            if (std::string_view(argv[5]) != "-")
                options.camera = argv[5];
            if (focus) {
                options.context = cli::FocusedPreparationContext::InteractiveEditor;
                options.width.reset();
                options.height.reset();
                options.editor_sample_time_ms = 0;
                std::ifstream draft(argv[6]);
                require(bool(draft), "Could not read detached Focus draft.");
                draft >> options.hotspot_focus;
            }
            const auto result = cli::prepare_focused_stage(snapshot, root, private_root, options);
            std::string diagnostics;
            for (const auto& item : result.diagnostics)
                diagnostics += item.message + "\n";
            require(result.prepared.has_value(), diagnostics);
            const auto& prepared = *result.prepared;
            require(session->working_revision() == 0 &&
                        cli::verify_focused_source_revisions(snapshot, root),
                    "Worker preparation modified the admitted source.");
            const jsoncons::json request =
                jsoncons::json::object({{"schema", "noveltea.engine-render-request"},
                                        {"version", 1},
                                        {"operation", "render-frame"},
                                        {"requestId", options.request_id},
                                        {"backend", "software"},
                                        {"timeoutMs", 30'000},
                                        {"sourceRevision", prepared.source_revision},
                                        {"subject", "stage"},
                                        {"id", options.id},
                                        {"locale", prepared.locale},
                                        {"timeMs", options.time_ms},
                                        {"width", prepared.width},
                                        {"height", prepared.height},
                                        {"document", prepared.request_wire},
                                        {"resourceRoot", prepared.resource_root.string()}});
            std::ofstream output(private_root / "request.json", std::ios::binary);
            output << noveltea::core::json_access::dump(request);
            output.close();
            require(bool(output), "Could not write worker witness request.");
            return 0;
        }
        require(argc == 2 || argc == 3, "Expected spatial-reference-a and optional 3D fixture.");
        Fixture fixture(argv[1]);
        const auto root = fixture.directory / "project";
        const auto staging = fixture.directory / "private";
        {
            Fixture material_fixture(argv[1]);
            const auto material_root = material_fixture.directory / "project";
            fs::create_directories(material_root / "records/materials");
            for (const auto& [id, preset] :
                 {std::pair{"lit", "engine-3d-pbr"}, std::pair{"toon", "engine-3d-mtoon"},
                  std::pair{"flat", "engine-2d"}})
                std::ofstream(material_root / "records/materials" / (std::string(id) + ".yaml"))
                    << "id: " << id
                    << "\nlabel: Preview\ndata:\n  base:\n    kind: preset\n    preset: " << preset
                    << "\n";
            std::string material_error;
            const auto session =
                authoring::ProjectSession::open_editor(material_root, material_error);
            require(session != nullptr, material_error);
            const auto admitted = session->prepare_focused_working(0, "material", "lit");
            require(admitted.accepted, admitted.error);
            require(admitted.owners.contains("materials/lit") &&
                        !admitted.owners.contains("materials/flat"),
                    "Material preview did not pin its selected dependency closure.");
            cli::FocusedStageOptions options{.id = "lit", .request_id = "material-swatch"};
            options.subject = "material";
            for (const auto* shape : {"cube", "plane"}) {
                options.material_shape = shape;
                const auto directory = material_fixture.directory / shape;
                fs::create_directory(directory);
                const auto candidate =
                    cli::prepare_focused_stage(admitted, material_root, directory, options);
                require(candidate.prepared.has_value(),
                        candidate.diagnostics.empty() ? "Material swatch failed."
                                                      : candidate.diagnostics.front().message);
                const auto& request = candidate.prepared->request;
                require(request.kind == core::editor::FocusedEditorDocumentKind::Stage &&
                            request.material_adapter,
                        "Material swatch did not use the Stage adapter.");
                const auto& stage = candidate.prepared->request_wire.at("data").at("stages").at(0);
                require(
                    stage.at("space") == "world-3d" && stage.at("toneMapping") == "aces" &&
                        stage.at("nodes").size() == 5 &&
                        stage.at("nodes").at(1).at("mesh").at("primitive") ==
                            (std::string_view(shape) == "cube" ? "box" : "plane") &&
                        stage.at("nodes")
                                .at(1)
                                .at("mesh")
                                .at("materialApplication")
                                .at("material")
                                .at("id") == "lit" &&
                        stage.at("nodes").at(2).at("light").at("skyColor") == "#b8d0ff" &&
                        stage.at("nodes").at(3).at("light").at("intensity") == 1.8,
                    "Material swatch did not preserve its deterministic mesh and lighting rig.");
            }
            const auto toon = session->prepare_focused_working(0, "material", "toon");
            require(toon.accepted, toon.error);
            options.id = "toon";
            for (const auto* shape : {"cube", "plane"}) {
                options.material_shape = shape;
                const auto directory = material_fixture.directory / (std::string("toon-") + shape);
                fs::create_directory(directory);
                const auto candidate =
                    cli::prepare_focused_stage(toon, material_root, directory, options);
                require(candidate.prepared.has_value(),
                        candidate.diagnostics.empty() ? "MToon swatch failed."
                                                      : candidate.diagnostics.front().message);
                const auto& data = candidate.prepared->request_wire.at("data");
                require(noveltea::core::json_access::dump(data.at("shaderMaterials"))
                                    .find("engine-3d-mtoon") != std::string::npos &&
                            data.at("stages").at(0).at("nodes").at(1).at("mesh").at("primitive") ==
                                (std::string_view(shape) == "cube" ? "box" : "plane"),
                        "MToon swatch did not retain the native material and selected primitive.");
            }
            const auto flat = session->prepare_focused_working(0, "material", "flat");
            require(flat.accepted, flat.error);
            options.id = "flat";
            const auto rejected = cli::prepare_focused_stage(
                flat, material_root, material_fixture.directory / "private", options);
            require(!rejected.prepared && rejected.exit_code == 4,
                    "Non-Engine3D Material was admitted.");
            require(session->working_revision() == 0 &&
                        cli::verify_focused_source_revisions(admitted, material_root),
                    "Material swatch modified authored Project source.");
        }
        {
            Fixture text_fixture(argv[1]);
            const auto text_root = text_fixture.directory / "project";
            std::ofstream(text_root / "typography.yaml")
                << "styles:\n  sample:\n    fontFamily: sys\n    size: 96\n";
            std::ofstream(text_root / "i18n/project.yaml", std::ios::app)
                << "  fr: {supported: true, parentLocale: en, fontStack: null}\n";
            fs::create_directories(text_root / "i18n/assets");
            std::ofstream(text_root / "i18n/assets/fr.yaml")
                << "red:\n  asset: green\n  origin: ai\n  review: needs-review\n"
                   "  sourceFingerprint: fnv1a:ecfefeb37b02a0df67014ef9f7e899c3\n";
            std::string text_error;
            const auto text_session = authoring::ProjectSession::open_editor(text_root, text_error);
            require(text_session != nullptr, text_error);
            const std::string sample = "Sample [icon=red]";
            const auto admitted = text_session->prepare_focused_working(0, "text-style", "sample",
                                                                        "fr", {}, true, sample);
            require(admitted.accepted, admitted.error);
            require(admitted.owners.contains("assets/red") &&
                        admitted.owners.contains("assets/green") &&
                        !admitted.owners.contains("assets/blue") &&
                        admitted.localized_assets.at("red") == "green",
                    "Text Style sample did not pin precisely its localized icon.");
            cli::FocusedStageOptions live{.id = "sample", .request_id = "icon-sample"};
            live.subject = "text-style";
            live.locale = admitted.locale;
            live.sample_text = sample;
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto candidate = cli::prepare_focused_stage(
                admitted, text_root, text_fixture.directory / "private", live);
            require(candidate.prepared.has_value(), candidate.diagnostics.empty()
                                                        ? "Icon sample preparation failed."
                                                        : candidate.diagnostics.front().message);
            const auto& prepared = *candidate.prepared;
            const auto read = [](const fs::path& path) {
                std::ifstream input(path, std::ios::binary);
                require(input.is_open(), "Missing icon bytes: " + path.string());
                return std::string(std::istreambuf_iterator<char>(input), {});
            };
            require(read(prepared.resource_root / "assets/images/red.png") ==
                        read(text_root / "assets/images/green.png"),
                    "Focused icon did not stage the selected physical image.");
            const auto invalid_dir = text_fixture.directory / "invalid";
            fs::create_directory(invalid_dir);
            live.sample_text = "[icon=blue]";
            require(!cli::prepare_focused_stage(admitted, text_root, invalid_dir, live).prepared,
                    "Detached sample escaped its pinned icon authority.");
            require(text_session->working_revision() == 0 &&
                        cli::verify_focused_source_revisions(admitted, text_root),
                    "Text Style icon preparation mutated the working or disk source.");
        }
        // A real admitted standalone Stage, with a mask not referenced by its
        // persisted Visual. Focus may add that root without touching the source.
        {
            Fixture focus_fixture(argv[1]);
            const auto focus_root = focus_fixture.directory / "project";
            const auto file = focus_root / "records/stages/layered.yaml";
            std::ofstream(file, std::ios::trunc)
                << "id: layered\nlabel: Focus witness\ndata:\n  space: canvas-2d\n"
                   "  nodes:\n    - id: camera\n      camera: {projection: canvas-2d, "
                   "referenceSize: [1920, 1080]}\n"
                   "    - id: visual\n      bounds: {x: 0, \"y\": 0, width: 200, height: 200}\n"
                   "      visual: {kind: image, image: red}\n";
            fs::copy_file(fs::path(argv[1]).parent_path() /
                              "feature-lab/shaders/board-highlight.fs.sc",
                          focus_root / "shaders/board-highlight.fs.sc");
            fs::copy_file(fs::path(argv[1]).parent_path() /
                              "feature-lab/records/materials/board-highlight.yaml",
                          focus_root / "records/materials/board-highlight.yaml");
            std::string focus_error;
            const auto focus_session =
                authoring::ProjectSession::open_editor(focus_root, focus_error);
            require(focus_session != nullptr, focus_error);
            const auto admitted = focus_session->prepare_focused_working(
                0, "stage", "layered", "", {"assets/white", "materials/board-highlight"}, true);
            require(admitted.accepted && admitted.owners.contains("assets/white") &&
                        admitted.owners.contains("materials/board-highlight"),
                    admitted.error);
            cli::FocusedStageOptions live{.id = "layered", .request_id = "focus-witness"};
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            live.hotspot_focus = jsoncons::json::object(
                {{"nodePath", jsoncons::json::array({"visual"})},
                 {"storage", "named"},
                 {"regions",
                  jsoncons::json::array({jsoncons::json::object(
                      {{"id", "triangle"},
                       {"shape", "polygon"},
                       {"polygon", jsoncons::json::array({jsoncons::json::array({0, 0}),
                                                          jsoncons::json::array({1, 0}),
                                                          jsoncons::json::array({0, 1})})},
                       {"hitTolerance", 6},
                       {"alphaMask", jsoncons::json::object(
                                         {{"$ref", jsoncons::json::object({{"collection", "assets"},
                                                                           {"id", "white"}})}})},
                       {"maskMode", "indexed"},
                       {"maskIndex", 240},
                       {"highlight",
                        jsoncons::json::object(
                            {{"kind", "material"},
                             {"materialApplication",
                              jsoncons::json::object(
                                  {{"material", jsoncons::json::object(
                                                    {{"$ref", jsoncons::json::object(
                                                                  {{"collection", "materials"},
                                                                   {"id", "board-highlight"}})}})},
                                   {"parameters", jsoncons::json::object()},
                                   {"textures", jsoncons::json::object()}})}})}})})},
                 {"selectedRegion", "triangle"}});
            const auto focused = cli::prepare_focused_stage(
                admitted, focus_root, focus_fixture.directory / "private", live);
            require(focused.prepared.has_value(), focused.diagnostics.empty()
                                                      ? "Focus draft did not prepare."
                                                      : focused.diagnostics.front().message);
            const auto& wire = focused.prepared->request_wire.at("data");
            require(wire.at("hotspotFocus").at("regionId") == "triangle" &&
                        wire.at("stages")
                                .at(0)
                                .at("nodes")
                                .at(1)
                                .at("inputRegions")
                                .at(0)
                                .at("maskIndex") == 240 &&
                        wire.at("stages")
                                .at(0)
                                .at("nodes")
                                .at(1)
                                .at("inputRegions")
                                .at(0)
                                .at("highlight")
                                .at("kind") == "material",
                    "Draft geometry or selected highlight was lost during lowering.");
            require(focus_session->working_revision() == 0 &&
                        cli::verify_focused_source_revisions(admitted, focus_root),
                    "Focus preparation mutated admitted working or disk source.");
            const auto invalid_dir = focus_fixture.directory / "invalid";
            fs::create_directory(invalid_dir);
            live.hotspot_focus["nodePath"] = jsoncons::json::array({"camera"});
            require(!cli::prepare_focused_stage(admitted, focus_root, invalid_dir, live).prepared,
                    "Focus accepted a non-Visual origin.");
        }
        std::ofstream(root / "records/stages/layered-pan.yaml", std::ios::trunc) << "broken: [\n";
        std::string error;
        const auto session = authoring::ProjectSession::open_editor(root, error);
        require(session != nullptr, error);
        const auto snapshot = session->prepare_focused_working(0, "stage", "layered");
        require(snapshot.accepted, snapshot.error);
        // A qualified identity must never fall back to the standalone Stage
        // of the same local ID when the Room does not own that Stage.
        {
            Fixture video_fixture(argv[1]);
            const auto video_root = video_fixture.directory / "project";
            const auto lab = fs::path(argv[1]).parent_path() / "feature-lab";
            for (const auto* path :
                 {"records/assets/opaque-colors.yaml", "records/animations/opaque-color-loop.yaml",
                  "assets/video/opaque-colors.mp4"}) {
                fs::create_directories((video_root / path).parent_path());
                fs::copy_file(lab / path, video_root / path);
            }
            std::ofstream(video_root / "records/rooms/hall.yaml") << R"(id: hall
label: Hall
archetype: null
archetypeOverrides: {}
traits: []
localProperties: []
data:
  displayName: Hall
  stages:
    - inline:
        id: foreground
        space: canvas-2d
        nodes:
          - id: camera
            camera: {projection: canvas-2d, referenceSize: [1920, 1080]}
          - id: movie
            bounds: {x: 10, "y": 20, width: 312, height: 203}
            visual: {kind: animation, animation: opaque-color-loop, motionId: null, playback: null}
)";
            const auto editor = authoring::ProjectSession::open_editor(video_root, error);
            require(bool(editor), error);
            cli::FocusedStageOptions opts{.id = "room:hall:foreground", .request_id = "pending"};
            opts.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto source = editor->prepare_focused_working(0, "stage", opts.id);
            require(source.accepted, source.error);
            std::string previous;
            for (const auto* status : {"pending", "failed"}) {
                opts.video_placeholders["opaque-colors"] = status;
                const auto dir = video_fixture.directory / status;
                fs::create_directory(dir);
                const auto result = cli::prepare_focused_stage(source, video_root, dir, opts);
                require(result.prepared.has_value(), result.diagnostics.empty()
                                                         ? "Video placeholder failed"
                                                         : result.diagnostics.front().message);
                const auto& wire = result.prepared->request_wire;
                const auto& data = wire.at("data");
                const auto& animation = data.at("animations").at(0);
                require(animation.at("canvas").at("width") == 96 &&
                            animation.at("motions").at(0).at("kind") == "sprite-sequence" &&
                            !data.contains("preparedVideos") &&
                            wire.at("resources").at(0).at("kind") == "image",
                        "Unavailable video must retain its canvas without demanding a stream.");
                const auto revision = wire.at("resourceRevision").as<std::string>();
                require(previous != revision, "Failure must replace the pending picture.");
                previous = revision;
            }
            const auto moved =
                editor->patch(editor->working_revision(),
                              {{authoring::RoomPatch::Operation::Replace,
                                "/rooms/hall/data/stages/0/inline/nodes/1/bounds/x", "47"}});
            require(moved.accepted, moved.error);
            const auto saved =
                editor->save_owners(editor->working_revision(), {"rooms/hall"}, false,
                                    authoring::TransactionDecision::KeepComments);
            require(saved.accepted, saved.error);
            const auto reopened = authoring::ProjectSession::open_editor(video_root, error);
            require(bool(reopened), error);
            const auto restored = reopened->prepare_focused_working(0, "stage", opts.id);
            require(restored.accepted &&
                        restored.project_json.find("opaque-color-loop") != std::string::npos &&
                        restored.project_json.find(".focused-video") == std::string::npos &&
                        restored.project_json.find("\"x\":47") != std::string::npos,
                    "Save must preserve the moved Stage and original Animation reference.");
        }
        const auto inline_snapshot =
            session->prepare_focused_working(0, "stage", "room:hall:layered");
        require(!inline_snapshot.accepted,
                "Current-format source admitted an unowned inline Stage identity.");
        {
            Fixture inline_fixture(argv[1]);
            const auto inline_root = inline_fixture.directory / "project";
            std::ofstream(inline_root / "records/rooms/hall.yaml", std::ios::trunc) << R"(id: hall
label: Room hall
archetype: null
archetypeOverrides: {}
traits: []
localProperties: []
data:
  displayName: Room hall
  stages:
    - inline:
        id: foreground
        space: canvas-2d
        nodes:
          - id: camera
            camera: {projection: canvas-2d, referenceSize: [1920, 1080]}
)";
            const auto inline_session = authoring::ProjectSession::open_editor(inline_root, error);
            require(inline_session != nullptr, error);
            const auto admitted =
                inline_session->prepare_focused_working(0, "stage", "room:hall:foreground");
            require(admitted.accepted && admitted.owners.contains("rooms/hall") &&
                        !admitted.owners.contains("stages/foreground") &&
                        admitted.inline_stage_origin.has_value(),
                    admitted.error);
            cli::FocusedStageOptions inline_options{.id = "room:hall:foreground",
                                                    .request_id = "inline-source"};
            const auto candidate = cli::prepare_focused_stage(
                admitted, inline_root, inline_fixture.directory / "private", inline_options);
            require(candidate.prepared.has_value(),
                    candidate.diagnostics.empty() ? "Room-owned Stage source failed preparation."
                                                  : candidate.diagnostics.front().message);
            const auto decoded = core::editor::decode_editor_stage_preview_document_text(
                candidate.prepared->request.data_json);
            require(decoded && decoded.value().mounts.size() == 1 &&
                        decoded.value().mounts.front().stage.text() == inline_options.id &&
                        cli::verify_focused_source_revisions(admitted, inline_root),
                    "Room-owned Stage source lost its identity or source proof.");
        }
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
        {
            // Exercise the private normalized projection which #735 will
            // supply from a Room-owned source. No V1 source record is migrated.
            auto detached = snapshot;
            detached.owners.erase("stages/layered");
            detached.owners.insert("rooms/hall");
            const std::string room_path = "records/rooms/hall.yaml";
            std::ifstream room_source(root / room_path, std::ios::binary);
            require(room_source.is_open(), "Missing fixture Room source.");
            const std::string room_bytes{std::istreambuf_iterator<char>(room_source),
                                         std::istreambuf_iterator<char>()};
            detached.source_revisions[room_path] = authoring::exact_source_revision(room_bytes);
            detached.inline_stage_origin =
                authoring::ProjectSession::FocusedWorkingPreparation::InlineStageOrigin{"hall",
                                                                                        "layered"};
            const auto inline_dir = fixture.directory / "inline-stage";
            fs::create_directory(inline_dir);
            auto inline_options = options;
            inline_options.id = "room:hall:layered";
            inline_options.camera = "/camera";
            const auto candidate =
                cli::prepare_focused_stage(detached, root, inline_dir, inline_options);
            require(candidate.prepared.has_value(), candidate.diagnostics.empty()
                                                        ? "Inline Stage preparation failed."
                                                        : candidate.diagnostics.front().message);
            require(candidate.prepared->request.record_id == inline_options.id &&
                        candidate.prepared->source_revision != prepared.source_revision &&
                        candidate.prepared->request_wire.at("data").at("inlineStageRoom") == "hall",
                    "Inline Stage lost its private owner or source identity.");
            auto decoded = core::editor::decode_editor_stage_preview_document_text(
                candidate.prepared->request.data_json);
            require(decoded && decoded.value().mounts.size() == 1 &&
                        decoded.value().mounts.front().stage.text() == inline_options.id,
                    "Inline Stage did not survive focused preparation and decoding.");
            const auto wrong_dir = fixture.directory / "wrong-inline-stage";
            fs::create_directory(wrong_dir);
            inline_options.id = "room:lobby:layered";
            require(
                !cli::prepare_focused_stage(detached, root, wrong_dir, inline_options).prepared &&
                    fs::is_empty(wrong_dir),
                "Wrong inline Stage owner was admitted or leaked private resources.");
        }
        {
            require(!prepared.request_wire.at("data").contains("typography"),
                    "Absent Typography should use engine defaults.");
            Fixture styled_fixture(argv[1]);
            const auto styled_root = styled_fixture.directory / "project";
            const auto styled_session = authoring::ProjectSession::open_editor(styled_root, error);
            require(styled_session != nullptr, error);
            const auto edit = styled_session->patch(
                styled_session->working_revision(),
                {{authoring::RoomPatch::Operation::Add, "/typography",
                  R"({"defaultStyle":"body","styles":{"body":{"fontFamily":"sys","size":28,"letterSpacing":2}}})"}});
            require(edit.accepted && edit.snapshot.valid, "Working Typography was rejected.");
            const auto styled_snapshot = styled_session->prepare_focused_working(
                styled_session->working_revision(), "stage", "layered");
            require(styled_snapshot.accepted, styled_snapshot.error);
            require(styled_snapshot.owners.contains("typography"),
                    "Focused preparation omitted the Typography owner.");
            const auto styled_dir = styled_fixture.directory / "private";
            const auto styled =
                cli::prepare_focused_stage(styled_snapshot, styled_root, styled_dir, options);
            require(styled.prepared.has_value(), styled.diagnostics.empty()
                                                     ? "Styled focused Stage failed."
                                                     : styled.diagnostics.front().message);
            const auto& typography = styled.prepared->request_wire.at("data").at("typography");
            require(typography.at("defaultStyle") == "body" &&
                        typography.at("styles").at("body").at("size") == 28,
                    "Focused preview did not carry the effective working Typography.");
            const auto settings_scopes = styled_session->resolve_save_units({"project:settings"});
            require(!settings_scopes.contains("typography"),
                    "Project Settings Save claimed Typography.");
            const auto typography_scopes =
                styled_session->resolve_save_units({"project:typography"});
            require(typography_scopes.size() == 1 && typography_scopes.contains("typography"),
                    "Typography did not resolve its own physical Save unit.");
            const auto saved = styled_session->save_owners(
                styled_session->working_revision(), {"typography"}, false,
                authoring::TransactionDecision::KeepComments, typography_scopes);
            require(saved.accepted && fs::exists(styled_root / "typography.yaml"),
                    "Native Typography Save failed: " + saved.error);
            const auto local =
                styled_session->patch(styled_session->working_revision(),
                                      {{authoring::RoomPatch::Operation::Replace,
                                        "/typography/styles/body/letterSpacing", "3"}});
            require(local.accepted, local.error);
            std::ofstream(styled_root / "typography.yaml")
                << "defaultStyle: body\nstyles:\n  body:\n    fontFamily: sys\n"
                   "    size: 36\n    letterSpacing: 2\n";
            const auto reconciled = styled_session->reconcile_owner("typography");
            require(reconciled.accepted, reconciled.error);
            const auto owner = styled_session->record_snapshot("typography");
            require(owner && owner->valid && owner->dirty && owner->conflicting_paths.empty(),
                    "Disjoint external Typography edit did not reconcile.");
            const auto merged = noveltea::core::json_access::parse(owner->source_json).value();
            require(merged.at("styles").at("body").at("size") == 36 &&
                        merged.at("styles").at("body").at("letterSpacing") == 3,
                    "Typography reconciliation lost a working or external edit.");
            const auto removed = styled_session->patch(
                styled_session->working_revision(),
                {{authoring::RoomPatch::Operation::Remove, "/typography", ""}});
            require(removed.accepted && removed.snapshot.valid,
                    "Working Typography deletion was rejected.");
        }
        {
            Fixture controller_fixture(argv[1]);
            const auto controller_root = controller_fixture.directory / "project";
            fs::create_directories(controller_root / "records/variables");
            std::ofstream(controller_root / "records/variables/preview-count.yaml")
                << "id: preview-count\nlabel: Preview Count\ndata:\n  type: integer\n  value: 7\n";
            const auto controller_session =
                authoring::ProjectSession::open_editor(controller_root, error);
            require(controller_session != nullptr, error);
            const auto edit = controller_session->patch(
                controller_session->working_revision(),
                {{authoring::RoomPatch::Operation::Add, "/stages/layered/data/nodes/0/controller",
                  R"({"script":{"$ref":{"collection":"scripts","id":"bootstrap"}},"fixedStepMs":10})"},
                 {authoring::RoomPatch::Operation::Replace, "/rooms/hall-pan/localProperties",
                  R"([{"id":"locked","type":"boolean","nullable":false,"value":true}])"}});
            require(edit.accepted && edit.snapshot.valid,
                    "Working Stage Controller attachment was rejected: " + edit.error);
            const auto admitted = controller_session->prepare_focused_working(
                controller_session->working_revision(), "stage", "layered", "", {}, true);
            require(admitted.accepted, admitted.error);
            cli::FocusedStageOptions live{.id = "layered", .request_id = "controller-live"};
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto candidate = cli::prepare_focused_stage(
                admitted, controller_root, controller_fixture.directory / "private", live);
            require(candidate.prepared.has_value(), candidate.diagnostics.empty()
                                                        ? "Controller preview preparation failed."
                                                        : candidate.diagnostics.front().message);
            const auto& data = candidate.prepared->request_wire.at("data");
            require(data.contains("controllerResources") && data.contains("localization"),
                    "Interactive Controller preview omitted its execution catalog.");
            auto decoded = core::editor::decode_editor_stage_preview_document_text(
                noveltea::core::json_access::dump(data));
            require(decoded && decoded.value().controllers &&
                        decoded.value().controllers->catalog.graph.has_value(),
                    "Controller catalog did not decode into a validated dependency graph.");
            const auto& catalog = decoded.value().controllers->catalog;
            const auto& queries = decoded.value().controllers->queries;
            require(std::ranges::any_of(queries.variables,
                                        [](const auto& value) {
                                            return value.id == "preview-count" &&
                                                   value.value == core::editor::TypedFocusedScalar{
                                                                      std::int64_t{7}};
                                        }),
                    "Detached Controller cannot query unreferenced Global Properties.");
            require(std::ranges::any_of(queries.properties,
                                        [](const auto& value) {
                                            return value.identity.owner_kind == "room" &&
                                                   value.identity.owner_id == "hall-pan" &&
                                                   value.identity.property_id == "locked" &&
                                                   !value.missing &&
                                                   value.value ==
                                                       core::editor::TypedFocusedScalar{true};
                                        }),
                    "Detached Controller omitted an unsaved Room Property.");
            require(!admitted.owners.contains("rooms/hall-pan") &&
                        !admitted.owners.contains("stages/layered-pan") &&
                        admitted.source_revisions.contains("records/rooms/hall-pan.yaml") &&
                        admitted.source_revisions.contains("records/variables/preview-count.yaml"),
                    "Controller query state did not retain its independent source fence.");
            const auto script = std::ranges::find_if(catalog.scripts, [](const auto& script) {
                return script.id.text() == "bootstrap";
            });
            require(script != catalog.scripts.end(), "Controller Script Module was not retained.");
            require(std::ranges::any_of(candidate.prepared->request.resources,
                                        [](const auto& resource) {
                                            return resource.logical_path ==
                                                       "project:/scripts/bootstrap.lua" &&
                                                   resource.kind == "lua";
                                        }),
                    "Controller Script source was not pinned.");
            auto malformed = data;
            malformed["controllerResources"]["scripts"] = jsoncons::json::array();
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted a missing Script Module.");
            malformed = data;
            malformed["controllerResources"]["variables"].push_back(jsoncons::json::object(
                {{"id", "invalid"}, {"type", "unknown"}, {"value", nullptr}}));
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted an unknown Global Property type.");
            malformed = data;
            malformed["controllerResources"]["properties"].push_back(
                (malformed["controllerResources"]["properties"]).at(0));
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted a duplicate Property identity.");
            malformed = data;
            malformed["controllerResources"]["characterLocations"].push_back(jsoncons::json::object(
                {{"characterId", "guide"},
                 {"location", jsoncons::json::object({{"kind", "unknown"}})}}));
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted a malformed Character location.");
            malformed = data;
            malformed["controllerResources"]["bootstrap"] = "bootstrap";
            require(!core::editor::decode_editor_stage_preview_document_text(
                        noveltea::core::json_access::dump(malformed)),
                    "Controller preview admitted bootstrap execution authority.");
            const auto static_dir = controller_fixture.directory / "static";
            fs::create_directory(static_dir);
            const auto neutral =
                cli::prepare_focused_stage(admitted, controller_root, static_dir, options);
            require(neutral.prepared &&
                        !neutral.prepared->request_wire.at("data").contains("controllerResources"),
                    "Static rendering received live Controller execution authority.");
            const auto room_admission = controller_session->prepare_focused_working(
                controller_session->working_revision(), "room", "hall", "", {}, true);
            require(room_admission.accepted, room_admission.error);
            cli::FocusedStageOptions room_live{.id = "hall", .request_id = "room-controller-live"};
            room_live.subject = "room";
            room_live.locale = room_admission.locale;
            room_live.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto room_live_dir = controller_fixture.directory / "room-live";
            fs::create_directory(room_live_dir);
            const auto room_candidate = cli::prepare_focused_stage(room_admission, controller_root,
                                                                   room_live_dir, room_live);
            require(room_candidate.prepared.has_value(),
                    room_candidate.diagnostics.empty()
                        ? "Room Controller preview preparation failed."
                        : room_candidate.diagnostics.front().message);
            const auto& room_data = room_candidate.prepared->request_wire.at("data");
            require(room_data.at("spatial").contains("controllerResources"),
                    "Interactive Room omitted its mounted Controller execution catalog.");
            auto decoded_room = core::editor::decode_editor_room_preview_document_text(
                noveltea::core::json_access::dump(room_data));
            require(decoded_room && decoded_room.value().spatial &&
                        decoded_room.value().spatial->controllers &&
                        decoded_room.value().spatial->controllers->catalog.graph.has_value(),
                    "Room Controller resources failed native preview decoding.");
            require(std::ranges::any_of(
                        decoded_room.value().spatial->controllers->queries.variables,
                        [](const auto& value) {
                            return value.id == "preview-count" &&
                                   value.value == core::editor::TypedFocusedScalar{std::int64_t{7}};
                        }),
                    "Mounted Room Controller omitted its independent Global query evidence.");
            const auto saved = controller_session->save_owners(
                controller_session->working_revision(), {"stages/layered", "rooms/hall-pan"}, false,
                authoring::TransactionDecision::KeepComments);
            require(saved.accepted, "Native Controller Save failed: " + saved.error);
            const auto reopened = authoring::ProjectSession::open_editor(controller_root, error);
            require(reopened != nullptr, error);
            const auto inspected = reopened->inspect_record("stages/layered");
            require(inspected.accepted, inspected.error);
            const auto reopened_stage = reopened->record_snapshot("stages/layered");
            require(reopened_stage && reopened_stage->valid && !reopened_stage->dirty,
                    "Saved Controller Stage could not be reopened cleanly.");
            const auto reopened_admission = reopened->prepare_focused_working(
                reopened->working_revision(), "stage", "layered", "", {}, true);
            require(reopened_admission.accepted, reopened_admission.error);
            const auto reopened_dir = controller_fixture.directory / "reopened";
            fs::create_directory(reopened_dir);
            const auto reopened_candidate =
                cli::prepare_focused_stage(reopened_admission, controller_root, reopened_dir, live);
            require(reopened_candidate.prepared.has_value(),
                    "Saved Controller Stage did not prepare after reopening.");
            require(reopened_candidate.prepared->request_wire.at("data").at(
                        "controllerResources") == data.at("controllerResources"),
                    "Saved and working Controller query/resource projections diverged.");
        }
        {
            Fixture authoring_fixture(argv[1]);
            const auto authoring_root = authoring_fixture.directory / "project";
            fs::create_directories(authoring_root / "records/scenes");
            fs::create_directories(authoring_root / "records/tests");
            fs::create_directories(authoring_root / "records/variables");
            std::ofstream(authoring_root / "records/variables/preview-count.yaml")
                << "id: preview-count\nlabel: Preview Count\ndata:\n  type: integer\n  value: 7\n";
            std::ofstream(authoring_root / "records/stages/activity.yaml") << R"(id: activity
label: Activity
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera: {projection: canvas-2d, referenceSize: [1920, 1080]}
)";
            std::ofstream(authoring_root / "records/scenes/activity.yaml") << R"(id: activity
label: Activity Scene
data:
  displayName: Activity Scene
  stage: {kind: inherited}
  events:
    - id: after
      label: Continue
      type: wait
      timeline: {trackId: main, startMs: 0, durationMs: 0}
      waitKind: input
      skippable: false
  terminal: {kind: complete-game}
)";
            std::ofstream(authoring_root / "records/tests/activity.yaml") << R"(id: activity
label: Activity Test
data:
  displayName: Activity Test
  steps:
    - {id: start, label: Start, input: tick}
)";
            auto authoring = authoring::ProjectSession::open_editor(authoring_root, error);
            require(authoring != nullptr, error);
            const auto
                edit =
                    authoring
                        ->patch(authoring->working_revision(),
                                {{authoring::RoomPatch::Operation::Add,
                                  "/stages/activity/data/nodes/0/controller",
                                  R"({"script":{"$ref":{"collection":"scripts","id":"bootstrap"}},"activityContract":{"inputs":{"count":{"type":"integer"}},"outcomes":{"done":{"payload":{"type":"integer"}}},"allowCancel":true},"escapeBehavior":"cancel-activity"})"},
                                 {authoring::RoomPatch::Operation::Add, "/sessionStages",
                                  R"([{"slotId":"overlay","stage":{"$ref":{"collection":"stages","id":"layered-pan"}},"order":2,"visible":true,"admitsInput":false,"duringModalActivity":"hide"}])"},
                                 {authoring::RoomPatch::Operation::Add, "/rooms/hall/data/features",
                                  R"([{"id":"panel","label":"Panel","traits":[],"localProperties":[],"defaultProperties":[],"inventories":[]}])"},
                                 {authoring::RoomPatch::Operation::Replace, "/scenes/activity/data/events", R"([{"id":"mount","label":"Mount","type":"mount-stage","timeline":{"trackId":"main","startMs":0,"durationMs":0},"owner":"invocation","slotId":"overlay","stage":{"$ref":{"collection":"stages","id":"layered-pan"}},"order":1,"bounds":{"x":0.1,"y":0.1,"width":0.8,"height":0.8},"visible":true,"admitsInput":false,"duringModalActivity":"visible"},{"id":"activity","label":"Play","type":"run-stage-activity","timeline":{"trackId":"main","startMs":0,"durationMs":0},"inputs":{"count":{"globalProperty":{"$ref":{"collection":"variables","id":"preview-count"}}}},"stage":{"$ref":{"collection":"stages","id":"activity"}},"outcomes":{"done":{"targetStepId":"unmount","payloadProperty":{"$ref":{"collection":"variables","id":"preview-count"}}}},"onCancel":"after","onFault":"after","bounds":{"x":0,"y":0,"width":1,"height":1}},{"id":"unmount","label":"Unmount","type":"unmount-stage","timeline":{"trackId":"main","startMs":0,"durationMs":0},"owner":"invocation","slotId":"overlay"},{"id":"after","label":"Continue","type":"wait","timeline":{"trackId":"main","startMs":0,"durationMs":0},"waitKind":"input","skippable":false}])"},
                                 {authoring::RoomPatch::Operation::Replace,
                                  "/tests/activity/data/steps",
                                  R"([{"id":"start","label":"Start","input":"stage-activity-outcome","stageActivityOutcome":{"outcome":"done","payload":8,"expectInputs":{"count":7}},"expectations":[{"id":"exit","type":"spatial-clickable","operator":"present","spatialClickable":{"targetKind":"exit","targetId":"pan","roomId":"hall","allowInconclusive":true}}]},{"id":"activate","label":"Activate panel","input":"primary-activate","verifyClickable":true,"subjectAction":{"subject":{"kind":"feature","feature":{"ownerKind":"room","room":{"$ref":{"collection":"rooms","id":"hall"}},"featureId":"panel"}}}}])"}});
            require(edit.accepted, "Native Activity authoring edit failed: " + edit.error);
            const std::vector<std::string> owners{"project", "stages/activity", "scenes/activity",
                                                  "tests/activity", "rooms/hall"};
            std::map<std::string, jsoncons::json> working;
            for (const auto& owner : owners) {
                const auto state = owner == "project" ? std::optional{authoring->snapshot()}
                                                      : authoring->record_snapshot(owner);
                require(state && state->valid,
                        "Invalid working Activity authoring owner: " + owner);
                working.emplace(owner,
                                noveltea::core::json_access::parse(state->normalized_json).value());
            }
            const auto working_validation = authoring->validate_working_project();
            const auto relevant_diagnostics = [](const auto& validation) {
                std::set<std::tuple<std::string, std::string, std::string>> result;
                for (const auto& issue : validation.diagnostics) {
                    require(!issue.code.starts_with("test.spatial."),
                            "Test-run spatial warning leaked into Project validation.");
                    result.emplace(issue.path, issue.code, issue.severity);
                }
                return result;
            };
            const auto saved = authoring->save_owners(authoring->working_revision(), owners, false,
                                                      authoring::TransactionDecision::KeepComments);
            require(saved.accepted, "Native Activity authoring Save failed: " + saved.error);
            authoring.reset();
            const auto reopened = authoring::ProjectSession::open_editor(authoring_root, error);
            require(reopened != nullptr, error);
            const auto cold_validation =
                authoring::ProjectSession::validate_cold_project(authoring_root, error);
            require(cold_validation && cold_validation->valid == working_validation.valid &&
                        relevant_diagnostics(*cold_validation) ==
                            relevant_diagnostics(working_validation),
                    "Saved and working Activity authoring validation diverged.");
            for (const auto& owner : owners) {
                if (owner != "project")
                    require(reopened->inspect_record(owner).accepted, "Cannot reopen " + owner);
                const auto state = owner == "project" ? std::optional{reopened->snapshot()}
                                                      : reopened->record_snapshot(owner);
                require(state && state->valid && !state->dirty &&
                            noveltea::core::json_access::parse(state->normalized_json).value() ==
                                working.at(owner),
                        "Native Activity authoring round trip changed " + owner);
            }
        }
        {
            const auto interactive_dir = fixture.directory / "interactive";
            fs::create_directory(interactive_dir);
            cli::FocusedStageOptions live{.id = "layered", .request_id = "live"};
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            live.editor_display = cli::FocusedEditorDisplayPreference{4, 3, true};
            const auto admitted =
                session->prepare_focused_working(0, "stage", "layered", "", {}, true);
            require(admitted.accepted, admitted.error);
            const auto candidate =
                cli::prepare_focused_stage(admitted, root, interactive_dir, live);
            require(candidate.prepared.has_value(), candidate.diagnostics.empty()
                                                        ? "Interactive Stage failed."
                                                        : candidate.diagnostics.front().message);
            const auto& data = candidate.prepared->request_wire.at("data");
            const auto& profile = data.at("environment").at("profile");
            require(data.at("sampleTimeMs").is_null() && !data.contains("localization") &&
                        !data.contains("typography") &&
                        profile.at("name") == "custom-4x3-portrait" &&
                        candidate.prepared->width == candidate.prepared->height * 3 / 4,
                    "Interactive Stage retained static execution or lost the editor profile.");
            const auto scrub_dir = fixture.directory / "scrub";
            fs::create_directory(scrub_dir);
            live.editor_sample_time_ms = 750;
            const auto scrub = cli::prepare_focused_stage(admitted, root, scrub_dir, live);
            require(scrub.prepared &&
                        scrub.prepared->request_wire.at("data").at("sampleTimeMs") == 750 &&
                        scrub.prepared->request_wire.at("resourceRevision") ==
                            candidate.prepared->request_wire.at("resourceRevision"),
                    "Interactive scrubbing changed physical resource identity.");
            const auto private_dir = fixture.directory / "host-operation";
            fs::create_directory(private_dir);
            const std::string proof = "xxh3-128:" + std::string(32, 'a');
            jsoncons::json request = jsoncons::json::object(
                {{"expectedWorkingRevision", admitted.working_revision},
                 {"requestId", "detached-host"},
                 {"shaderVariant", "glsl-330"},
                 {"projectRoot", root.string()},
                 {"privateRoot", private_dir.string()},
                 {"snapshot",
                  jsoncons::json::object(
                      {{"accepted", true},
                       {"workingRevision", admitted.working_revision},
                       {"sourceRevision", proof},
                       {"graphGeneration", *admitted.graph_generation},
                       {"project",
                        noveltea::core::json_access::parse(admitted.project_json).value()},
                       {"sourceRevisions", admitted.source_revisions},
                       {"textOverlays", admitted.text_overlays},
                       {"shaderOverlays", admitted.shader_overlays},
                       {"localizedAssets", admitted.localized_assets},
                       {"owners", admitted.owners},
                       {"locale", admitted.locale}})},
                 {"request",
                  jsoncons::json::object(
                      {{"subject", "stage"},
                       {"recordId", "layered"},
                       {"locale", admitted.locale},
                       {"displayPreference", jsoncons::json::object({{"mode", "project"}})},
                       {"previewInputs", jsoncons::json::object({{"sampleTimeMs", nullptr}})}})}});
            request["expectedWorkingRevision"] = admitted.working_revision + 1;
            const auto wrong =
                cli::prepare_editor_focused_working(noveltea::core::json_access::dump(request));
            require(wrong.at("ok") == false && fs::is_empty(private_dir),
                    "Host operation accepted a mismatched working revision.");
            request["expectedWorkingRevision"] = admitted.working_revision;
            const auto reply =
                cli::prepare_editor_focused_working(noveltea::core::json_access::dump(request));
            require(reply.at("ok") == true,
                    "Detached host operation failed: " + noveltea::core::json_access::dump(reply));
            require(reply.at("admissionSourceRevision") == proof &&
                        reply.at("document").at("requestId") == "detached-host" &&
                        reply.at("document").at("data").at("sampleTimeMs").is_null(),
                    "Host operation lost the detached admission identity.");
        }
        const auto selected_dir = fixture.directory / "selected";
        fs::create_directory(selected_dir);
        options.camera = "camera";
        const auto selected = cli::prepare_focused_stage(snapshot, root, selected_dir, options);
        require(selected.prepared && selected.prepared->request_wire.at("data")
                                             .at("stages")
                                             .at(0)
                                             .at("outputs")
                                             .size() == 1,
                "Canonical default camera selection failed.");
        const auto invalid_dir = fixture.directory / "invalid";
        fs::create_directory(invalid_dir);
        options.camera = "missing-camera";
        const auto invalid = cli::prepare_focused_stage(snapshot, root, invalid_dir, options);
        require(invalid.exit_code == 4 && !invalid.prepared && fs::is_empty(invalid_dir),
                "Invalid camera did not fail closed.");
        options.camera.reset();
        {
            // A chosen Room supplies the sibling Stages that the focused Stage samples.
            Fixture siblings(argv[1]);
            const auto sibling_root = siblings.directory / "project";
            std::ofstream(sibling_root / "records/stages/wall.yaml")
                << "id: wall\nlabel: Wall\ndata:\n  space: canvas-2d\n  nodes:\n"
                   "    - {id: camera, camera: {projection: canvas-2d}}\n"
                   "    - {id: screen, visualOutput: {surface: feed, mount: cam}}\n";
            std::ofstream(sibling_root / "records/stages/street.yaml")
                << "id: street\nlabel: Street\ndata:\n  space: canvas-2d\n  nodes:\n"
                   "    - {id: camera, camera: {projection: canvas-2d}}\n  outputs:\n"
                   "    - camera: {compositionInstances: [], terminal: [camera]}\n"
                   "      target: {kind: surface, surface: feed}\n";
            std::ofstream(sibling_root / "records/rooms/lounge.yaml")
                << "id: lounge\nlabel: Lounge\ndata:\n  displayName: Lounge\n  stages:\n"
                   "    - {slotId: view, stage: wall}\n    - {slotId: cam, stage: street}\n"
                   "  exits:\n    - {id: out, label: Out, direction: east, target: hall}\n";
            auto sibling_session = authoring::ProjectSession::open_editor(sibling_root, error);
            require(sibling_session != nullptr, error);
            const auto prepare = [&](const std::string& name, std::optional<std::string> room) {
                std::set<std::string> owners;
                cli::FocusedStageOptions wall{.id = "wall", .request_id = name};
                wall.context = cli::FocusedPreparationContext::InteractiveEditor;
                if (room) {
                    owners.insert("rooms/" + *room);
                    wall.room_context = cli::FocusedStageOptions::RoomContext{*room, "view"};
                }
                const auto admitted =
                    sibling_session->prepare_focused_working(0, "stage", "wall", "", owners, true);
                require(admitted.accepted, admitted.error);
                const auto directory = siblings.directory / name;
                fs::create_directory(directory);
                return cli::prepare_focused_stage(admitted, sibling_root, directory, wall);
            };
            const auto alone = prepare("alone", std::nullopt);
            require(alone.prepared &&
                        alone.prepared->request_wire.at("data").at("mounts").size() == 1 &&
                        alone.prepared->request_wire.at("data").at("stages").size() == 1,
                    alone.diagnostics.empty() ? "A Stage without its siblings did not open alone."
                                              : alone.diagnostics.front().message);
            const auto lounge = prepare("lounge", "lounge");
            require(lounge.prepared.has_value(), lounge.diagnostics.empty()
                                                     ? "Room context preparation failed."
                                                     : lounge.diagnostics.front().message);
            const auto& data = lounge.prepared->request_wire.at("data");
            require(data.at("stages").size() == 2 && data.at("mounts").size() == 2 &&
                        data.at("mounts").at(1).at("stageId") == "street" &&
                        data.at("mounts").at(1).at("contextSlotId") == "cam",
                    "The chosen Room did not supply its sibling Stage.");
            require(!prepare("hall", "hall").prepared,
                    "A Room that does not mount the Stage was accepted as its context.");
        }
        {
            Fixture explicit_camera(argv[1]);
            const auto explicit_root = explicit_camera.directory / "project";
            const auto stage_file = explicit_root / "records/stages/layered.yaml";
            std::ofstream(stage_file, std::ios::app)
                << "\n  outputs:\n"
                   "    - camera: {compositionInstances: [], terminal: [camera]}\n"
                   "      target: {kind: viewport, bounds: {x: 0.25, \"y\": 0.25, width: 0.5, "
                   "height: 0.5}}\n";
            auto explicit_session = authoring::ProjectSession::open_editor(explicit_root, error);
            require(explicit_session != nullptr, error);
            auto explicit_snapshot =
                explicit_session->prepare_focused_working(0, "stage", "layered");
            require(explicit_snapshot.accepted, explicit_snapshot.error);
            options.camera = "/camera";
            const auto explicit_result = cli::prepare_focused_stage(
                explicit_snapshot, explicit_root, explicit_camera.directory / "private", options);
            require(explicit_result.prepared.has_value(), "Explicit viewport preparation failed.");
            const auto& output = explicit_result.prepared->request_wire.at("data")
                                     .at("stages")
                                     .at(0)
                                     .at("outputs")
                                     .at(0)
                                     .at("target");
            require(output.at("bounds").at("x") == 0.25 && output.at("bounds").at("width") == 0.5,
                    "Camera selection changed the authored viewport.");
            std::ofstream(stage_file, std::ios::app)
                << "    - camera: {compositionInstances: [], terminal: [camera]}\n"
                   "      target: {kind: viewport}\n";
            explicit_session = authoring::ProjectSession::open_editor(explicit_root, error);
            require(explicit_session != nullptr, error);
            explicit_snapshot = explicit_session->prepare_focused_working(0, "stage", "layered");
            require(explicit_snapshot.accepted, explicit_snapshot.error);
            const auto ambiguous_dir = explicit_camera.directory / "ambiguous";
            fs::create_directory(ambiguous_dir);
            const auto ambiguous = cli::prepare_focused_stage(explicit_snapshot, explicit_root,
                                                              ambiguous_dir, options);
            require(ambiguous.exit_code == 4 && !ambiguous.prepared && fs::is_empty(ambiguous_dir),
                    "Ambiguous Camera output was accepted.");
            options.camera.reset();
        }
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
                        !data.at("layouts").at(0).at("rml").at("text").as<std::string>().empty(),
                    "World Stage omitted its integral LayoutSurface document.");
            const auto layout_snapshot =
                world_session->prepare_focused_working(0, "layout", "monitor");
            require(layout_snapshot.accepted, layout_snapshot.error);
            require(!layout_snapshot.owners.contains("stages/world"),
                    "Standalone Layout admitted its unrelated containing Stage.");
            const auto layout_dir = world.directory / "standalone-layout";
            fs::create_directory(layout_dir);
            options.id = "monitor";
            options.subject = "layout";
            options.time_ms = 750;
            const auto layout_result =
                cli::prepare_focused_stage(layout_snapshot, world_root, layout_dir, options);
            diagnostics.clear();
            for (const auto& item : layout_result.diagnostics)
                diagnostics += item.message + "\n";
            require(layout_result.prepared.has_value(), diagnostics);
            const auto& wire = layout_result.prepared->request_wire;
            require(wire.at("kind") == "layout-preview" &&
                        wire.at("data").at("layoutId") == "monitor" &&
                        wire.at("data").at("sampleTimeMs") == 750 &&
                        wire.at("data").contains("localization") &&
                        !wire.at("data").contains("stages"),
                    "Standalone Layout did not retain its native subject and fixed context.");
            const auto live_dir = world.directory / "live-layout";
            fs::create_directory(live_dir);
            cli::FocusedStageOptions live{.id = "monitor", .request_id = "live-layout"};
            live.subject = "layout";
            live.context = cli::FocusedPreparationContext::InteractiveEditor;
            const auto live_snapshot =
                world_session->prepare_focused_working(0, "layout", "monitor", "", {}, true);
            require(live_snapshot.accepted, live_snapshot.error);
            const auto live_layout =
                cli::prepare_focused_stage(live_snapshot, world_root, live_dir, live);
            require(live_layout.prepared.has_value(),
                    live_layout.diagnostics.empty() ? "Interactive Layout failed."
                                                    : live_layout.diagnostics.front().message);
            const auto& live_data = live_layout.prepared->request_wire.at("data");
            require(!live_data.contains("sampleTimeMs") && !live_data.contains("localization") &&
                        !live_data.contains("typography") &&
                        live_data.at("script").at("enabled") == true &&
                        live_data.at("sourceUrl") ==
                            "project:/__noveltea_inline_layout_monitor.rml" &&
                        live_data.at("rml").at("text").as<std::string>().find("onclick") !=
                            std::string::npos &&
                        live_data.at("cursors").at("hotspotCursor") == "pointer",
                    "Live Layout lost interactive source, event behavior or cursor settings.");
        }
#if !defined(_WIN32)
        certify_shared_verified_video_encodes(fs::weakly_canonical(argv[0]),
                                              fs::path(argv[1]).parent_path());
        certify_video_cache_storage_management(fs::path(argv[1]).parent_path());
        certify_cinematic_video_audio_preparation(fs::path(argv[1]).parent_path());
        certify_video_quality_and_resolution(fs::path(argv[1]).parent_path());
        certify_platform_video_exports(fs::path(argv[1]).parent_path());
        certify_video_transparency_and_filtering(fs::path(argv[1]).parent_path());
#endif
        std::cout << "Focused Stage preparation certification passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
