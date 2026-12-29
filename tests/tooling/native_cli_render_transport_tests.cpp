#include "native_cli_paths.hpp"
#include "native_cli_render_protocol.hpp"

#include <atomic>
#include <fstream>
#include <iostream>
#include <thread>
#if defined(_WIN32)
#include <winioctl.h>
#endif

namespace {
using namespace noveltea::cli::render_transport;
using noveltea::cli::native_path_from_utf8;
using noveltea::cli::native_process_arguments;

void require(bool condition, std::string_view message)
{
    if (!condition)
        throw std::runtime_error(std::string(message));
}

template<typename Fn> void rejected(int code, Fn&& action)
{
    try {
        action();
    } catch (const Failure& failure) {
        require(failure.code == code, failure.what());
        return;
    }
    throw std::runtime_error("Expected render transport rejection.");
}

void spawn_descendant(const std::vector<fs::path>& arguments)
{
    const auto program = executable_path();
#if defined(_WIN32)
    auto command = quote(program.native());
    for (const auto& arg : arguments)
        command += L" " + quote(arg.native());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    require(CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process),
            "Cannot spawn test descendant.");
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
#else
    std::vector<std::string> strings{program.string()};
    for (const auto& arg : arguments)
        strings.push_back(arg.string());
    std::vector<char*> argv;
    for (auto& string : strings)
        argv.push_back(string.data());
    argv.push_back(nullptr);
    const auto pid = fork();
    require(pid >= 0, "Cannot fork test descendant.");
    if (pid == 0) {
        execv(program.c_str(), argv.data());
        _exit(127);
    }
#endif
}

std::uint64_t process_id()
{
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

bool process_alive(std::uint64_t pid)
{
#if defined(_WIN32)
    Handle handle(OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
    if (!handle) {
        require(GetLastError() == ERROR_INVALID_PARAMETER, "Cannot inspect test descendant.");
        return false;
    }
    return WaitForSingleObject(handle.value, 0) == WAIT_TIMEOUT;
#else
    return kill(static_cast<pid_t>(pid), 0) == 0 || errno != ESRCH;
#endif
}

void wait_for_file(const fs::path& path)
{
    const auto end = Clock::now() + std::chrono::seconds(8);
    for (;;) {
        std::error_code error;
        const auto size = fs::file_size(path, error);
        if (!error && size > 0)
            return;
        require(Clock::now() < end, "Test descendant did not start.");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

[[noreturn]] void idle()
{
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}

int child(const std::vector<std::string>& args)
{
    const auto mode = args.at(2);
    const auto root = native_path_from_utf8(args.at(3));
    if (mode == "echo") {
        write_private(root / "echo", args.at(4));
        std::cout << std::string(128 * 1024, 'x') << std::flush;
        return 0;
    }
#if defined(_WIN32)
    if (mode == "check-handle") {
        const auto handle =
            reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(std::stoull(args.at(4))));
        // If a handle leaks, the child can signal the parent's private event.
        SetEvent(handle);
        return 0;
    }
#endif
    if (mode == "leaf") {
        write_private(root / "leaf.pid", std::to_string(process_id()));
        idle();
    }
    if (mode == "middle") {
        spawn_descendant({"--child", "leaf", root});
        wait_for_file(root / "leaf.pid");
        write_private(root / "middle.pid", std::to_string(process_id()));
        idle();
    }
    spawn_descendant({"--child", "middle", root});
    wait_for_file(root / "middle.pid");
    write_private(root / "ready", "ready");
    if (mode == "success")
        return 0;
    if (mode == "abort") {
#if defined(_WIN32)
        SetErrorMode(SEM_NOGPFAULTERRORBOX);
        RaiseException(0xE0000001, EXCEPTION_NONCONTINUABLE, 0, nullptr);
#endif
        std::abort();
    }
    idle();
}

void verify_descendants_gone(const fs::path& root)
{
    const auto middle = std::stoull(read_bounded(root / "middle.pid", 64, 70));
    const auto leaf = std::stoull(read_bounded(root / "leaf.pid", 64, 70));
    const auto end = Clock::now() + std::chrono::seconds(3);
    while (process_alive(middle) || process_alive(leaf)) {
        require(Clock::now() < end, "Render supervisor left a live descendant.");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// Act as the private engine worker with no graphics initialization. Exercise
// the same parent-side protocol implementation used by the production CLI.
int protocol_child(const std::vector<std::string>& args)
{
    const auto request = read_json(native_path_from_utf8(args[2]));
    const auto response_path = native_path_from_utf8(args[3]);
    const auto mode = request.at("requestId").as<std::string>();
    if (mode == "malformed") {
        write_private(response_path, "{invalid");
        return 0;
    }
    if (mode == "duplicate") {
        write_private(response_path, R"({"ok":true,"ok":false})");
        return 0;
    }
    if (mode == "oversized") {
        write_private(response_path, std::string(wire_limit + 1, 'x'));
        return 0;
    }
    if (mode == "absent")
        return 0;
    Json response = Json::object(
        {{"schema", "noveltea.engine-render-response"},
         {"version", 1},
         {"requestId", mode},
         {"ok", true},
         {"exitCode", 0},
         {"diagnostics", Json::array()},
         {"renderer", Json::object({{"backend", native_render_backend},
                                    {"acceleration",
                                     native_render_backend == "metal" ? "hardware" : "software"},
                                    {"vendor", "test"},
                                    {"device", "test"},
                                    {"version", "4.6 test"}})}});
    if (request.at("operation") == "render-frame") {
        const Json frame_fields = Json::object({{"sourceRevision", request.at("sourceRevision")},
                                                {"width", request.at("width")},
                                                {"height", request.at("height")},
                                                {"timeMs", request.at("timeMs")},
                                                {"pngSha256", "sha256:test"}});
        response.merge_or_update(frame_fields);
    }
    if (mode == "identity")
        response["requestId"] = "unrelated";
    if (mode == "version")
        response["version"] = 2;
    if (mode == "missing-gl-version")
        response["renderer"].erase("version");
    if (mode == "renderer")
        response["renderer"]["backend"] = native_render_backend == "metal" ? "opengl" : "metal";
    if (mode == "renderer-type")
        response["renderer"]["backend"] = 17;
    if (mode == "acceleration")
        response["renderer"]["acceleration"] = "unknown";
    if (mode == "frame")
        response["width"] = 17;
    if (mode == "fallback" && request.at("backend") == "auto") {
        response["ok"] = false;
        response["exitCode"] = 6;
        response["renderer"] = nullptr;
        response["diagnostics"] = Json::array({diagnostic("render.graphics_init_failed", "test")});
        write_json(response_path, response);
        return 1;
    }
    write_json(response_path, response);
    return mode == "status" ? 1 : 0;
}

void protocol_tests(const fs::path& root)
{
    // Reject duplicates at any depth, including escaped spellings of one key.
    for (const auto* bytes :
         {R"({"outer":[{"a":1,"a":2}]})", R"({"a":1,"\u0061":2})", R"({"value":1e999})",
          R"({"value":1,})", R"({"value":/*comment*/1})", R"({"value":1} false)", "[]", "null"})
        rejected(4, [&] { (void)parse_unique_object(bytes, 4); });
    const auto valid = parse_unique_object(R"({"a":1,"nested":[{"a":2},{"a":3}]})", 4);
    require(valid.at("nested").at(1).at("a") == 3, "Distinct object scopes must be accepted.");
    for (const auto* mode : {"success", "malformed", "duplicate", "oversized", "absent", "identity",
                             "version", "missing-gl-version", "renderer", "renderer-type",
                             "acceleration", "frame", "material-frame", "status", "fallback"}) {
        const auto staging = root / (std::string("protocol-") + mode);
        fs::create_directory(staging);
        const Deadline deadline(15000);
        Json request =
            Json::object({{"schema", "noveltea.engine-render-request"},
                          {"version", 1},
                          {"requestId", mode},
                          {"operation", "render-status"},
                          {"backend", native_render_backend == "metal" ? "hardware" : "software"}});
        const std::string_view kind(mode);
        if (kind == "frame" || kind == "material-frame") {
            const Json frame_fields = Json::object({{"operation", "render-frame"},
                                                    {"sourceRevision", "sha256:revision"},
                                                    {"width", 16},
                                                    {"height", 16},
                                                    {"timeMs", 0}});
            request.merge_or_update(frame_fields);
            if (kind == "material-frame")
                request["subject"] = "material";
        }
        if (kind == "fallback")
            request["backend"] = "auto";
        Json warnings = Json::array();
        const auto invoke = [&] {
            return run_worker(executable_path(), staging, request, deadline, warnings);
        };
        if (kind == "fallback") {
#if defined(_WIN32) || defined(__APPLE__)
            require(invoke().at("exitCode") == 6 && warnings.empty(),
                    "Platform must not retry with an unadmitted software driver.");
#else
            require(invoke().at("ok") == true && warnings.size() == 2,
                    "Worker fallback warnings mismatch.");
#endif
        } else if (kind == "success" || kind == "material-frame") {
            require(invoke().at("ok") == true, "Valid worker response rejected.");
            require(warnings.empty(), "Unexpected worker warnings.");
        } else {
            try {
                rejected(70, invoke);
            } catch (const std::exception& error) {
                throw std::runtime_error(std::string(mode) + ": " + error.what());
            }
        }
    }
}

void process_tests(const fs::path& root)
{
    const auto program = executable_path();
    establish_supervision();
    const auto unicode = native_path_from_utf8("r\xc3\xa9nder \xe6\xb5\x8b\xe8\xaf\x95");
    const auto unicode_root = root / unicode;
    fs::create_directory(unicode_root);
#if defined(_WIN32)
    {
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        Handle event(CreateEventW(&security, TRUE, FALSE, nullptr));
        require(static_cast<bool>(event), "Cannot create inherited-handle witness.");
        const Deadline deadline(10000);
        const auto value = std::to_string(reinterpret_cast<std::uintptr_t>(event.value));
        require(supervise(deadline, program, {"--child", "check-handle", root, value}).status == 0,
                "Handle witness did not succeed.");
        require(WaitForSingleObject(event.value, 0) == WAIT_TIMEOUT,
                "Render child inherited an unauthorized handle.");
    }
#endif
    {
        const Deadline deadline(10000);
        const auto argument = native_path_from_utf8("quoted \"value\" \xc3\xa9\\");
        const auto response =
            supervise(deadline, program, {"--child", "echo", unicode_root, argument});
        require(response.status == 0, "Unicode subprocess did not succeed.");
        require(!response.log.empty() && response.log.size() <= 65536, "Log cap failed.");
        require(read_bounded(unicode_root / "echo", 1024, 70) == path_text(argument),
                "Subprocess argv was not preserved.");
        rejected(70, [&] { (void)read_bounded(unicode_root / "echo", 1, 70); });
        rejected(6, [&] { write_private(unicode_root / "echo", "overwrite"); });
    }
    for (const auto* mode : {"success", "abort", "timeout", "cancel"}) {
        const auto directory = root / mode;
        fs::create_directory(directory);
        const Deadline deadline(std::string_view(mode) == "timeout" ? 2500 : 10000);
        std::jthread canceller;
        if (std::string_view(mode) == "cancel") {
            canceller = std::jthread([&](std::stop_token stop) {
                while (!stop.stop_requested() && !fs::exists(directory / "ready"))
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                if (!stop.stop_requested()) {
#if defined(_WIN32)
                    console_handler(CTRL_BREAK_EVENT);
#else
                    (void)kill(getpid(), SIGINT);
#endif
                }
            });
        }
        const auto invoke = [&] {
            return supervise(deadline, program, {"--child", mode, directory});
        };
        if (std::string_view(mode) == "timeout")
            rejected(6, invoke);
        else if (std::string_view(mode) == "cancel")
            rejected(130, invoke);
        else {
            const auto status = invoke().status;
            require(std::string_view(mode) == "success" ? status == 0 : status >= 128,
                    "Unexpected render child status.");
        }
        require(fs::exists(directory / "ready"), "Descendant witness never reached readiness.");
        verify_descendants_gone(directory);
    }
    {
        const Deadline deadline(1000);
#if defined(_WIN32)
        rejected(6, [&] { (void)supervise(deadline, root / "missing.exe", {}); });
#else
        require(supervise(deadline, root / "missing", {}).status == 127,
                "Missing executable did not fail.");
#endif
    }
}

void publication_tests(const fs::path& root)
{
    const Deadline deadline(15000);
    const auto directory = root / native_path_from_utf8("output-\xc3\xa9");
    fs::create_directory(directory);
    const auto output = directory / "frame.png";
    {
        Destination destination(output);
        destination.stage("first", deadline);
        require(!fs::exists(output), "Staged PNG was visible prematurely.");
        destination.publish(deadline);
    }
    require(read_bounded(output, 64, 70) == "first", "New output publication failed.");
    {
        Destination destination(output);
        destination.stage("second", deadline);
        require(read_bounded(output, 64, 70) == "first", "Existing output was truncated.");
        destination.publish(deadline);
    }
    require(read_bounded(output, 64, 70) == "second", "Atomic replacement failed.");
    {
        Destination destination(output);
        destination.stage("stale", deadline);
        fs::remove(output);
        write_private(output, "incumbent");
        rejected(5, [&] { destination.publish(deadline); });
    }
    require(read_bounded(output, 64, 70) == "incumbent", "Destination swap was overwritten.");
    {
        const auto absent = directory / "absent.png";
        Destination destination(absent);
        destination.stage("stale", deadline);
        write_private(absent, "racer");
        rejected(5, [&] { destination.publish(deadline); });
        require(read_bounded(absent, 64, 70) == "racer", "No-clobber failure lost prior output.");
    }
    {
        const auto alias = directory / "alias.png";
        fs::create_hard_link(output, alias);
        rejected(5, [&] { Destination destination(output); });
        rejected(5, [&] { Destination destination(alias); });
        fs::remove(alias);
    }
    rejected(5, [&] { Destination destination(directory); });
    {
        const auto folder = directory / "capture";
        const auto marker = capture_folder_marker();
        const std::string manifest = R"({"schema":"noveltea.capture-manifest","version":1})";
        const auto count = [&] {
            return std::distance(fs::directory_iterator(directory), fs::directory_iterator{});
        };
        const auto before = count();
        rejected(6, [&] {
            DirectoryDestination abandoned(folder, marker);
            abandoned.add_stream("capture.webm", [&](const auto& write) {
                write("partial");
                fail(6, "render.timeout", "Output stream was interrupted.");
            });
        });
        require(count() == before, "Abandoned folder was left behind.");
        fs::create_directory(folder);
        DirectoryDestination loser(folder / "", marker);
        loser.add("a", "loser");
        {
            DirectoryDestination winner(folder, marker);
            winner.add("a", "winner");
            require(fs::is_empty(folder), "Staged folder was visible prematurely.");
            winner.publish(deadline);
        }
        rejected(5, [&] { loser.publish(deadline); });
        require(read_bounded(folder / "a", 64, 70) == "winner", "Published folder was replaced.");
        rejected(5, [&] { DirectoryDestination destination(folder, marker); });
        rejected(5, [&] { DirectoryDestination destination(output, marker); });

        // Only a regular marker file with the current identity makes a folder replaceable.
        for (const auto* bytes : {"", "{}", "[]", R"({"schema":"other","version":1})",
                                  R"({"schema":"noveltea.capture-manifest","version":2})"}) {
            write_private(folder / "capture.json", bytes);
            rejected(5, [&] { DirectoryDestination destination(folder, marker); });
            fs::remove(folder / "capture.json");
        }
        std::error_code link_error;
        write_private(directory / "foreign.json", manifest);
        fs::create_symlink(directory / "foreign.json", folder / "capture.json", link_error);
        if (!link_error) {
            rejected(5, [&] { DirectoryDestination destination(folder, marker); });
            fs::remove(folder / "capture.json");
        }
        fs::remove(directory / "foreign.json");
        write_private(folder / "capture.json", manifest);
        fs::create_directory_symlink(folder, directory / "linked", link_error);
        if (!link_error) {
            rejected(5, [&] { DirectoryDestination destination(directory / "linked", marker); });
            fs::remove(directory / "linked");
        }

        const auto stage = [&](DirectoryDestination& destination, std::string_view bytes) {
            destination.add("b", bytes);
            destination.add("capture.json", manifest);
        };
        const auto earlier = [&] {
            return read_bounded(folder / "a", 64, 70) == "winner" && !fs::exists(folder / "b");
        };
        const auto entries = count();
        for (const auto expected : {6, 130}) {
            DirectoryDestination destination(folder, marker);
            stage(destination, "late");
            const Deadline ending(expected == 6 ? 0 : 15000);
            if (expected == 130)
                interrupted = 1;
            rejected(expected, [&] { destination.publish(ending); });
            interrupted = 0;
            require(earlier(), "A failed replacement changed the earlier folder.");
        }
        require(count() == entries, "A failed replacement left private files.");
        {
            // The folder stops being ours while the new one is prepared.
            DirectoryDestination destination(folder, marker);
            stage(destination, "stale");
            fs::rename(folder, directory / "aside");
            fs::create_directory(folder);
            write_private(folder / "capture.json", manifest);
            rejected(5, [&] { destination.publish(deadline); });
            fs::remove_all(folder);
            fs::rename(directory / "aside", folder);
            fs::remove(folder / "capture.json");
            rejected(5, [&] { destination.publish(deadline); });
            write_private(folder / "capture.json", manifest);
            require(earlier(), "A refused replacement changed the folder.");
        }
        {
            DirectoryDestination destination(folder, marker);
            stage(destination, "new");
            require(earlier(), "The earlier folder changed before publishing.");
            destination.publish(deadline);
            require(destination.leftover.empty(), "The earlier folder was not deleted.");
        }
        require(read_bounded(folder / "b", 64, 70) == "new" && !fs::exists(folder / "a"),
                "Replacement kept earlier files.");
        require(count() == entries, "Replacement left private files.");
    }
    rejected(70, [&] { (void)read_bounded(directory, 64, 70); });
    {
        const auto link = directory / "symlink.png";
        std::error_code error;
        fs::create_symlink(output, link, error);
        if (!error) {
            rejected(5, [&] { Destination destination(link); });
            rejected(70, [&] { (void)read_bounded(link, 64, 70); });
        }
#if !defined(_WIN32)
        else
            require(false, "Cannot create POSIX test symlink.");
        const auto fifo = directory / "pipe.png";
        require(mkfifo(fifo.c_str(), 0600) == 0, "Cannot create test FIFO.");
        rejected(5, [&] { Destination destination(fifo); });
        rejected(70, [&] { (void)read_bounded(fifo, 64, 70); });
#endif
    }
    {
        const auto link = root / "linked-parent";
        std::error_code error;
        fs::create_directory_symlink(directory, link, error);
        if (!error) {
            rejected(5, [&] { Destination destination(link / "frame.png"); });
            fs::remove(link);
        }
#if !defined(_WIN32)
        else
            require(false, "Cannot create POSIX test directory symlink.");
#endif
    }
#if defined(_WIN32)
    {
        // A directory junction is a reparse point and does not require the
        // symbolic-link privilege that may be unavailable on a CI runner.
        const auto link = root / "junction";
        fs::create_directory(link);
        const auto substitute = L"\\??\\" + directory.native();
        const auto printable = directory.native();
        struct MountPoint {
            DWORD tag;
            WORD data_length, reserved;
            WORD substitute_offset, substitute_length, print_offset, print_length;
            wchar_t names[16384];
        } buffer{};
        const auto substitute_bytes = substitute.size() * sizeof(wchar_t);
        const auto printable_bytes = printable.size() * sizeof(wchar_t);
        const auto names_bytes = substitute_bytes + printable_bytes + 2 * sizeof(wchar_t);
        require(names_bytes < sizeof(buffer.names) && names_bytes + 8 < 65536,
                "Junction witness path is too long.");
        buffer.tag = IO_REPARSE_TAG_MOUNT_POINT;
        buffer.data_length = static_cast<WORD>(8 + names_bytes);
        buffer.substitute_length = static_cast<WORD>(substitute_bytes);
        buffer.print_offset = static_cast<WORD>(substitute_bytes + sizeof(wchar_t));
        buffer.print_length = static_cast<WORD>(printable_bytes);
        std::memcpy(buffer.names, substitute.data(), substitute_bytes);
        std::memcpy(reinterpret_cast<BYTE*>(buffer.names) + buffer.print_offset, printable.data(),
                    printable_bytes);
        {
            auto handle = open_path(link, GENERIC_WRITE, 0);
            DWORD bytes = 0;
            require(handle && DeviceIoControl(handle.value, FSCTL_SET_REPARSE_POINT, &buffer,
                                              8 + buffer.data_length, nullptr, 0, &bytes, nullptr),
                    "Cannot create directory junction witness.");
        }
        rejected(5, [&] { Destination destination(link / "frame.png"); });
        rejected(70, [&] { (void)read_bounded(link, 64, 70); });
        require(RemoveDirectoryW(link.c_str()), "Cannot remove junction witness.");
    }
#endif
    {
        const auto swap = root / "swap";
        const auto moved = root / "moved";
        fs::create_directory(swap);
        Destination destination(swap / "frame.png");
        destination.stage("stale", deadline);
        std::error_code error;
        fs::rename(swap, moved, error);
#if defined(_WIN32)
        require(static_cast<bool>(error), "Windows output ancestor was not pinned.");
#else
        require(!error, "Cannot exchange test destination parent.");
        fs::create_directory(swap);
        rejected(5, [&] { destination.publish(deadline); });
        require(!fs::exists(moved / "frame.png"), "Output was published in displaced directory.");
#endif
        require(!fs::exists(swap / "frame.png"), "Output was published without authorization.");
    }
    for (const auto& entry : fs::directory_iterator(directory))
        require(!path_text(entry.path().filename()).starts_with(".noveltea-render-"),
                "Exclusive sibling temporary leaked.");
}
} // namespace

int main(int argc, char** argv)
{
    try {
        const auto args = native_process_arguments(argc, argv);
        if (args.size() > 1 && args[1] == "--child")
            return child(args);
        if (args.size() == 4 && args[1] == "--render" &&
            native_path_from_utf8(args[2]).filename() == "request.json")
            return protocol_child(args);
        PrivateRoot root;
        process_tests(root.path);
        protocol_tests(root.path);
        publication_tests(root.path);
        std::cout << "Native render transport: process tree, worker protocol and publication "
                     "checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
