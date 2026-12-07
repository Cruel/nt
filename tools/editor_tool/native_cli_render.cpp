#include "native_cli_render.hpp"
#include "native_cli_paths.hpp"
#include "native_focused_preview_preparation.hpp"
#include "native_runtime_media.hpp"

#include <noveltea/core/player_bootstrap.hpp>
#include <nlohmann/json.hpp>
#include <miniz/miniz.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <limits>
#include <set>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace noveltea::cli {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

struct Failure : std::runtime_error {
    int code;
    std::string category;
    Failure(int value, std::string name, std::string message)
        : std::runtime_error(std::move(message)), code(value), category(std::move(name))
    {
    }
};

[[noreturn]] void fail(int code, std::string category, std::string message)
{
    throw Failure(code, std::move(category), std::move(message));
}

Json diagnostic(std::string code, std::string message, std::string severity = "error")
{
    return {{"code", std::move(code)},
            {"path", "/"},
            {"severity", std::move(severity)},
            {"message", std::move(message)}};
}

struct Options {
    bool status = false;
    std::string backend = "auto";
    std::uint64_t timeout_ms = 120000;
    fs::path output;
    FocusedStageOptions stage;
    std::optional<fs::path> inputs_path;
    std::set<std::string> input_owners;
    std::string inputs_digest;
};

Options parse_options(const std::vector<std::string>& args, const std::string& project)
{
    const auto usage = [](std::string message) { fail(2, "CLI_USAGE", std::move(message)); };
    Options result;
    if (args.size() < 2 || (args[1] != "status" && args[1] != "stage" && args[1] != "animation" &&
                            args[1] != "composition" && args[1] != "layout" && args[1] != "room" &&
                            args[1] != "text-style"))
        usage("Expected render status or render stage|composition|animation|layout|room|text-style "
              "<id> "
              "--output "
              "<path>.");
    result.status = args[1] == "status";
    result.stage.subject = args[1];
    std::size_t index = 2;
    if (result.status) {
        if (!project.empty())
            usage("render status does not accept --project.");
    } else {
        if (index == args.size() || args[index].empty() || args[index].starts_with("--"))
            usage("render requires an exact record ID.");
        result.stage.id = args[index++];
    }
    std::set<std::string> seen;
    const auto number = [&](std::string_view value, std::uint64_t minimum, std::uint64_t maximum) {
        std::uint64_t n = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), n);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || n < minimum ||
            n > maximum)
            usage("Invalid decimal render option: " + std::string(value));
        return n;
    };
    while (index < args.size()) {
        const auto flag = args[index++];
        if (!seen.insert(flag).second || index == args.size() || args[index].empty() ||
            args[index].starts_with("--"))
            usage("Unknown, repeated, or missing-value render option: " + flag);
        const auto& value = args[index++];
        if (flag == "--backend") {
            if (value != "auto" && value != "hardware" && value != "software")
                usage("Expected --backend auto|hardware|software.");
            result.backend = value;
        } else if (flag == "--timeout-ms")
            result.timeout_ms = number(value, 1, 600000);
        else if (result.status)
            usage("render status does not accept " + flag);
        else if (flag == "--output")
            result.output = native_path_from_utf8(value);
        else if (flag == "--time-ms")
            result.stage.time_ms = number(value, 0, 86400000);
        else if (flag == "--width")
            result.stage.width = static_cast<std::uint32_t>(number(value, 1, 8192));
        else if (flag == "--height")
            result.stage.height = static_cast<std::uint32_t>(number(value, 1, 8192));
        else if (flag == "--locale")
            result.stage.locale = value;
        else if (flag == "--sample-text" && result.stage.subject == "text-style")
            result.stage.sample_text = value;
        else if (flag == "--camera" && result.stage.subject == "stage")
            result.stage.camera = value;
        else if (flag == "--motion" && result.stage.subject == "animation")
            result.stage.motion = value;
        else if (flag == "--space" && result.stage.subject == "composition") {
            if (value != "canvas-2d" && value != "world-3d")
                usage("Expected --space canvas-2d|world-3d.");
            result.stage.space = value;
        } else if (flag == "--inputs" && result.stage.subject == "composition")
            result.inputs_path = fs::absolute(native_path_from_utf8(value));
        else
            usage("Unknown render option: " + flag);
    }
    if (!result.status && (result.output.empty() || result.output.extension() != ".png"))
        usage("render requires --output with a .png extension.");
    return result;
}

#if defined(__linux__)
constexpr std::size_t wire_limit = 16 * 1024 * 1024;
constexpr std::size_t png_limit = 80 * 1024 * 1024;
volatile std::sig_atomic_t interrupted = 0;
void interrupt_handler(int) { interrupted = 1; }

struct Deadline {
    Clock::time_point end;
    using Handler = void (*)(int);
    Handler previous_int;
    Handler previous_term;
    explicit Deadline(std::uint64_t ms)
        : end(Clock::now() + std::chrono::milliseconds(ms)),
          previous_int(std::signal(SIGINT, interrupt_handler)),
          previous_term(std::signal(SIGTERM, interrupt_handler))
    {
        interrupted = 0;
    }
    ~Deadline()
    {
        std::signal(SIGINT, previous_int);
        std::signal(SIGTERM, previous_term);
    }
    void check() const
    {
        if (interrupted)
            fail(130, "render.interrupted", "Render interrupted.");
        if (Clock::now() >= end)
            fail(6, "render.timeout", "Render deadline expired.");
    }
    std::uint64_t remaining() const
    {
        check();
        return static_cast<std::uint64_t>(std::max<std::int64_t>(
            1, std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count()));
    }
};

struct Fd {
    int value = -1;
    Fd() = default;
    explicit Fd(int fd) : value(fd) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : value(std::exchange(other.value, -1)) {}
    Fd& operator=(Fd&& other) noexcept
    {
        if (this != &other) {
            if (value >= 0)
                close(value);
            value = std::exchange(other.value, -1);
        }
        return *this;
    }
    ~Fd()
    {
        if (value >= 0)
            close(value);
    }
    explicit operator bool() const { return value >= 0; }
};

struct PrivateRoot {
    fs::path path;
    fs::path media_work;
    PrivateRoot()
    {
        auto pattern = (fs::temp_directory_path() / "noveltea-render-XXXXXX").string();
        if (!mkdtemp(pattern.data()))
            fail(6, "render.private_root", "Cannot create private render staging.");
        path = fs::canonical(pattern);
    }
    ~PrivateRoot()
    {
        std::error_code ignored;
        if (!media_work.empty()) {
            // The job directory name binds the randomly created private
            // root. Never follow a Project cache ancestor replaced by a link.
            bool safe = true;
            for (auto parent = media_work.parent_path();
                 !parent.empty() && parent != parent.root_path(); parent = parent.parent_path())
                if (fs::is_symlink(fs::symlink_status(parent, ignored))) {
                    safe = false;
                    break;
                }
            if (safe)
                fs::remove_all(media_work, ignored);
        }
        fs::remove_all(path, ignored);
    }
};

struct ProcessResult {
    int status = -1;
    std::string log;
};

// The CLI remains the sole supervisor. Preparation also runs in a supervised
// process, so a blocking validator/compiler cannot exceed the overall deadline.
ProcessResult supervise(const Deadline& deadline, const std::function<int()>& child)
{
    deadline.check();
    int descriptors[2];
    if (pipe2(descriptors, O_CLOEXEC) != 0)
        fail(6, "render.process", "Cannot create worker log pipe.");
    Fd read_end(descriptors[0]), write_end(descriptors[1]);
    if (fcntl(read_end.value, F_SETFL, O_NONBLOCK) != 0)
        fail(6, "render.process", "Cannot configure worker log pipe.");
    const pid_t pid = fork();
    if (pid < 0)
        fail(6, "render.process", "Cannot spawn render process.");
    if (pid == 0) {
        if (setpgid(0, 0) != 0)
            _exit(127);
        std::signal(SIGINT, SIG_DFL);
        std::signal(SIGTERM, SIG_DFL);
        const int input = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (input < 0 || dup2(input, STDIN_FILENO) < 0 ||
            dup2(write_end.value, STDOUT_FILENO) < 0 || dup2(write_end.value, STDERR_FILENO) < 0)
            _exit(127);
        close(input);
        close(read_end.value);
        close(write_end.value);
        try {
            _exit(child());
        } catch (const std::exception& error) {
            const auto message = std::string(error.what()) + "\n";
            // Best-effort diagnostics; the exit status is authoritative.
            const auto written = write(STDERR_FILENO, message.data(), message.size());
            (void)written;
            _exit(127);
        }
    }
    (void)setpgid(pid, pid);
    write_end = Fd{};
    bool reaped = false;
    struct Cleanup {
        pid_t pid;
        bool& reaped;
        ~Cleanup()
        {
            (void)kill(-pid, SIGKILL);
            if (!reaped) {
                (void)kill(pid, SIGKILL);
                while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
            }
            // Reap descendants adopted by this CLI subreaper, including
            // tool subprocesses left behind by a failed worker.
            while (waitpid(-pid, nullptr, 0) > 0 || errno == EINTR) {}
        }
    } cleanup{pid, reaped};
    ProcessResult result;
    for (;;) {
        deadline.check();
        char buffer[4096];
        // Bound both retained log size and work per iteration; flooders must
        // not starve cancellation/deadline polling.
        for (int i = 0; i < 16; ++i) {
            const auto count = read(read_end.value, buffer, sizeof(buffer));
            if (count <= 0)
                break;
            const auto retained =
                std::min<std::size_t>(static_cast<std::size_t>(count), 65536 - result.log.size());
            result.log.append(buffer, retained);
        }
        int status = 0;
        const auto waited = waitpid(pid, &status, WNOHANG);
        if (waited == pid) {
            reaped = true;
            result.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            deadline.check();
            return result;
        }
        if (waited < 0 && errno != EINTR)
            fail(6, "render.process", "Cannot reap render process.");
        pollfd descriptor{read_end.value, POLLIN, 0};
        (void)poll(&descriptor, 1, 10);
    }
}

std::string read_bounded(const fs::path& path, std::size_t limit, int code)
{
    Fd input(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
    struct stat stat {};
    if (!input || fstat(input.value, &stat) != 0 || !S_ISREG(stat.st_mode) || stat.st_size < 0 ||
        static_cast<std::uint64_t>(stat.st_size) > limit)
        fail(code, "render.invalid_file",
             "Invalid or oversized render file: " + path.filename().string());
    std::string bytes(static_cast<std::size_t>(stat.st_size), '\0');
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto count = read(input.value, bytes.data() + offset, bytes.size() - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            fail(code, "render.invalid_file", "Incomplete render file.");
        offset += static_cast<std::size_t>(count);
    }
    char extra;
    if (read(input.value, &extra, 1) != 0)
        fail(code, "render.invalid_file", "Render file changed during read.");
    return bytes;
}

void write_all(int fd, std::string_view bytes, int code)
{
    while (!bytes.empty()) {
        const auto count = write(fd, bytes.data(), bytes.size());
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            fail(code, "render.write_failed", "Could not write render file.");
        bytes.remove_prefix(static_cast<std::size_t>(count));
    }
}

void write_json(const fs::path& path, const Json& value)
{
    const auto bytes = value.dump();
    if (bytes.size() > wire_limit)
        fail(4, "render.request_limit", "Render IPC exceeds the 16 MiB limit.");
    Fd file(open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
    if (!file)
        fail(6, "render.private_write", "Cannot create private render file.");
    write_all(file.value, bytes, 6);
}

Json parse_unique_object(std::string_view bytes, int code)
{
    bool duplicate = false;
    std::vector<std::set<std::string>> objects;
    auto result = Json::parse(
        bytes,
        [&](int, Json::parse_event_t event, Json& parsed) {
            if (event == Json::parse_event_t::object_start)
                objects.emplace_back();
            else if (event == Json::parse_event_t::key) {
                if (!objects.back().insert(parsed.get<std::string>()).second)
                    duplicate = true;
            } else if (event == Json::parse_event_t::object_end)
                objects.pop_back();
            return true;
        },
        false);
    if (!result.is_object() || duplicate)
        fail(code, code == 70 ? "render.invalid_response" : "render.invalid_inputs",
             "Expected a JSON object without duplicate keys.");
    return result;
}

Json read_json(const fs::path& path)
{
    return parse_unique_object(read_bounded(path, wire_limit, 70), 70);
}

std::string digest(std::string_view bytes)
{
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

void load_composition_inputs(Options& options)
{
    if (!options.inputs_path)
        return;
    const auto bytes = read_bounded(*options.inputs_path, wire_limit, 4);
    options.inputs_digest = digest(bytes);
    options.stage.inputs = parse_unique_object(bytes, 4);
    for (const auto& [name, value] : options.stage.inputs.items()) {
        if (!value.is_object())
            continue;
        // Text Styles are a closed registry domain, not an independent
        // record collection. The pinned Typography owner already covers
        // every permitted alternative; the typed contract checks membership.
        if (value.size() == 2 && value.value("kind", Json{}) == "text-style" &&
            value.contains("id") && value.at("id").is_string() &&
            core::TextStyleId::create(value.at("id").get<std::string>()))
            continue;
        if (value.size() != 1 || !value.contains("$ref"))
            fail(4, "render.invalid_inputs", "Invalid typed Composition input: " + name);
        const auto& ref = value.at("$ref");
        if (!ref.is_object() || ref.size() != 2 || !ref.contains("collection") ||
            !ref.at("collection").is_string() || !ref.contains("id") || !ref.at("id").is_string())
            fail(4, "render.invalid_inputs", "Invalid Composition resource reference: " + name);
        const auto family = ref.at("collection").get<std::string>();
        const auto id = ref.at("id").get<std::string>();
        if ((family != "assets" && family != "animations" && family != "materials" &&
             family != "motion-tracks") ||
            id.empty())
            fail(4, "render.invalid_inputs", "Invalid Composition resource reference: " + name);
        options.input_owners.insert(family + "/" + id);
    }
}

void verify_composition_inputs(const Options& options)
{
    if (options.inputs_path &&
        digest(read_bounded(*options.inputs_path, wire_limit, 5)) != options.inputs_digest)
        fail(5, "render.source_drift", "Composition inputs changed during rendering.");
}

bool same_inode(const struct stat& a, const struct stat& b)
{
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool same_file(const struct stat& a, const struct stat& b)
{
    return same_inode(a, b) && a.st_mode == b.st_mode && a.st_nlink == b.st_nlink &&
           a.st_size == b.st_size && a.st_mtim.tv_sec == b.st_mtim.tv_sec &&
           a.st_mtim.tv_nsec == b.st_mtim.tv_nsec && a.st_ctim.tv_sec == b.st_ctim.tv_sec &&
           a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}

Fd open_parent(const fs::path& absolute_parent)
{
    Fd dir(open("/", O_DIRECTORY | O_RDONLY | O_CLOEXEC));
    for (const auto& part : absolute_parent.relative_path()) {
        if (part.empty() || part == ".")
            continue;
        Fd next(openat(dir.value, part.c_str(), O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!next)
            fail(5, "render.destination", "Output parent must exist without symlink components.");
        dir = std::move(next);
    }
    return dir;
}

struct Destination {
    fs::path original_parent, path;
    Fd directory;
    struct stat directory_identity {};
    std::optional<struct stat> existing;
    struct stat temporary_identity {};
    std::string name, temporary;
    explicit Destination(const fs::path& requested)
    {
        const auto absolute = fs::absolute(requested);
        original_parent = absolute.parent_path();
        name = absolute.filename().string();
        directory = open_parent(original_parent);
        if (!directory || fstat(directory.value, &directory_identity) != 0)
            fail(5, "render.destination", "Cannot inspect output parent.");
        path = fs::canonical("/proc/self/fd/" + std::to_string(directory.value)) / name;
        struct stat stat {};
        if (fstatat(directory.value, name.c_str(), &stat, AT_SYMLINK_NOFOLLOW) == 0) {
            // Reject hard-linked destinations as possible aliases, including
            // authored resources outside the selected dependency closure.
            if (!S_ISREG(stat.st_mode) || stat.st_nlink != 1)
                fail(5, "render.destination", "Output must be a regular, non-aliased file.");
            existing = stat;
        } else if (errno != ENOENT)
            fail(5, "render.destination", "Cannot inspect output destination.");
    }
    ~Destination()
    {
        if (!temporary.empty())
            (void)unlinkat(directory.value, temporary.c_str(), 0);
    }
    void reject_sources(const fs::path& root, const Json& revisions) const
    {
        const auto relative = path.lexically_relative(root);
        if (!relative.empty() && *relative.begin() != "..") {
            const auto first = relative.begin()->string();
            if (first == "project.yaml" || first == "records" || first == "assets" ||
                first == "i18n" || first == "shaders" || first == "support" ||
                first == ".noveltea" || first == ".git" ||
                revisions.contains(relative.generic_string()))
                fail(5, "render.destination",
                     "Output aliases an authored source or Project cache.");
        }
        if (existing)
            for (const auto& [source, revision] : revisions.items()) {
                (void)revision;
                struct stat stat {};
                if (::stat((root / source).c_str(), &stat) == 0 && same_inode(*existing, stat))
                    fail(5, "render.destination", "Output aliases an admitted source.");
            }
    }
    void reject_inputs(const Options& options) const
    {
        if (!options.inputs_path)
            return;
        struct stat stat {};
        if (existing && ::stat(options.inputs_path->c_str(), &stat) == 0 &&
            same_inode(*existing, stat))
            fail(5, "render.destination", "Output aliases Composition inputs.");
    }
    void stage(std::string_view png, const Deadline& deadline)
    {
        // Exclusive sibling temp; no destination file is truncated.
        const auto nonce = Clock::now().time_since_epoch().count();
        for (int i = 0; i < 64; ++i) {
            deadline.check();
            auto candidate = ".noveltea-render-" + std::to_string(getpid()) + "-" +
                             std::to_string(nonce) + "-" + std::to_string(i);
            Fd file(openat(directory.value, candidate.c_str(),
                           O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
            if (!file) {
                if (errno == EEXIST)
                    continue;
                fail(5, "render.destination", "Cannot create exclusive sibling output.");
            }
            temporary = std::move(candidate);
            const auto staged = supervise(deadline, [&] {
                write_all(file.value, png, 5);
                return fsync(file.value) == 0 ? 0 : 1;
            });
            if (staged.status != 0)
                fail(5, "render.destination", "Cannot flush temporary PNG.");
            if (fstat(file.value, &temporary_identity) != 0 ||
                !S_ISREG(temporary_identity.st_mode) || temporary_identity.st_nlink != 1)
                fail(5, "render.destination", "Cannot establish temporary PNG identity.");
            return;
        }
        fail(5, "render.destination", "Cannot allocate exclusive sibling output.");
    }
    void publish(const Deadline& deadline)
    {
        auto current = open_parent(original_parent);
        struct stat parent {
        }, target{};
        if (fstat(current.value, &parent) != 0 || !same_inode(parent, directory_identity))
            fail(5, "render.destination", "Output parent changed during render.");
        const auto status = fstatat(directory.value, name.c_str(), &target, AT_SYMLINK_NOFOLLOW);
        if ((existing && (status != 0 || !same_file(*existing, target))) ||
            (!existing && (status == 0 || errno != ENOENT)))
            fail(5, "render.destination", "Output destination changed during render.");
        struct stat staged {};
        if (fstatat(directory.value, temporary.c_str(), &staged, AT_SYMLINK_NOFOLLOW) != 0 ||
            !same_file(staged, temporary_identity))
            fail(5, "render.destination", "Temporary PNG changed during render.");
        deadline.check();
        if (existing) {
            // POSIX rename is atomic but has no expected-inode predicate.
            // The caller must exclude competing writers during publication.
            if (renameat(directory.value, temporary.c_str(), directory.value, name.c_str()) != 0)
                fail(5, "render.destination", "Atomic PNG replacement failed.");
        } else {
            // An absent destination must remain absent until the atomic rename.
            if (syscall(SYS_renameat2, directory.value, temporary.c_str(), directory.value,
                        name.c_str(), RENAME_NOREPLACE) != 0)
                fail(5, "render.destination", "Atomic PNG publication failed.");
        }
        temporary.clear();
    }
};

std::optional<fs::path> worker_path()
{
    const char* selected = std::getenv("NOVELTEA_ENGINE_WORKER");
    auto path = selected && *selected
                    ? fs::absolute(selected)
                    : fs::read_symlink("/proc/self/exe").parent_path() / "noveltea-engine-worker";
    std::error_code error;
    if (!fs::is_regular_file(path, error) || access(path.c_str(), X_OK) != 0)
        return std::nullopt;
    auto resolved = fs::canonical(path, error);
    if (error)
        return std::nullopt;
    return resolved;
}

bool exact_keys(const Json& value, std::initializer_list<const char*> keys)
{
    return value.is_object() && value.size() == keys.size() &&
           std::ranges::all_of(keys, [&](const char* key) { return value.contains(key); });
}

bool valid_diagnostics(const Json& values)
{
    if (!values.is_array())
        return false;
    for (const auto& value : values) {
        if (!exact_keys(value, {"code", "path", "message", "severity"}) ||
            !value["code"].is_string() || !value["path"].is_string() ||
            !value["message"].is_string() || !value["severity"].is_string() ||
            (value["severity"] != "error" && value["severity"] != "warning" &&
             value["severity"] != "info"))
            return false;
    }
    return true;
}

bool valid_renderer(const Json& value)
{
    return exact_keys(value, {"backend", "acceleration", "vendor", "device"}) &&
           value["backend"] == "opengl" &&
           (value["acceleration"] == "hardware" || value["acceleration"] == "software" ||
            value["acceleration"] == "unknown") &&
           value["vendor"].is_string() && value["device"].is_string();
}

// Check full RGBA PNG structure, chunk CRCs and the complete zlib scanline
// stream using the existing host miniz dependency (no graphics linkage).
void verify_png(std::string_view bytes, std::uint32_t width, std::uint32_t height)
{
    const auto invalid = [] { fail(70, "render.invalid_png", "Worker returned an invalid PNG."); };
    if (!bytes.starts_with("\x89PNG\r\n\x1a\n"))
        invalid();
    const auto u32 = [&](std::size_t offset) {
        if (offset > bytes.size() || bytes.size() - offset < 4)
            invalid();
        std::uint32_t n = 0;
        for (std::size_t i = 0; i < 4; ++i)
            n = (n << 8) | static_cast<unsigned char>(bytes[offset + i]);
        return n;
    };
    std::string compressed;
    bool header = false, end = false, after_idat = false;
    std::size_t offset = 8;
    while (offset < bytes.size()) {
        const auto size = u32(offset);
        if (bytes.size() - offset < 12 || size > bytes.size() - offset - 12)
            invalid();
        const auto kind = bytes.substr(offset + 4, 4);
        const auto payload = bytes.substr(offset + 8, size);
        if (mz_crc32(0, reinterpret_cast<const unsigned char*>(bytes.data() + offset + 4),
                     static_cast<std::size_t>(size) + 4) != u32(offset + 8 + size))
            invalid();
        if (kind == "IHDR") {
            if (header || offset != 8 || size != 13 || u32(offset + 8) != width ||
                u32(offset + 12) != height ||
                payload.substr(8) != std::string_view("\x08\x06\0\0\0", 5))
                invalid();
            header = true;
        } else if (!header)
            invalid();
        else if (kind == "IDAT") {
            if (after_idat)
                invalid();
            compressed.append(payload);
        } else if (kind == "IEND") {
            if (size != 0 || offset + 12 != bytes.size())
                invalid();
            end = true;
            break;
        } else {
            if ((static_cast<unsigned char>(kind[0]) & 32) == 0)
                invalid();
            if (!compressed.empty())
                after_idat = true;
        }
        offset += static_cast<std::size_t>(size) + 12;
    }
    if (!header || !end || compressed.empty())
        invalid();
    const auto stride = static_cast<std::size_t>(width) * 4 + 1;
    const auto expected = stride * height;
    std::vector<unsigned char> raw(expected + 1);
    mz_stream stream{};
    stream.next_in = reinterpret_cast<const unsigned char*>(compressed.data());
    stream.avail_in = static_cast<unsigned int>(compressed.size());
    stream.next_out = raw.data();
    stream.avail_out = static_cast<unsigned int>(raw.size());
    if (mz_inflateInit(&stream) != MZ_OK)
        invalid();
    const auto inflate = mz_inflate(&stream, MZ_FINISH);
    const bool complete =
        inflate == MZ_STREAM_END && stream.avail_in == 0 && stream.total_out == expected;
    (void)mz_inflateEnd(&stream);
    if (!complete)
        invalid();
    for (std::uint32_t y = 0; y < height; ++y)
        if (raw[y * stride] > 4)
            invalid();
}

Json source_proof(const authoring::ProjectSession::FocusedWorkingPreparation& snapshot)
{
    return {{"projectDigest", digest(snapshot.project_json)},
            {"owners", snapshot.owners},
            {"sourceRevisions", snapshot.source_revisions}};
}

Json prepare_request(const Options& options, const fs::path& root, const fs::path& staging,
                     const Deadline& deadline)
{
    const auto process = supervise(deadline, [&] {
        Json result{{"exitCode", 4}, {"diagnostics", Json::array()}};
        std::string error;
        auto session = authoring::ProjectSession::open_editor(root, error);
        if (!session) {
            result["exitCode"] = 3;
            result["diagnostics"].push_back(diagnostic("render.workspace", error));
        } else {
            auto snapshot = session->prepare_focused_working(
                session->working_revision(), options.stage.subject, options.stage.id,
                options.stage.locale, options.input_owners);
            if (!snapshot.accepted) {
                result["diagnostics"].push_back(diagnostic("render.admission", snapshot.error));
                for (const auto& item : snapshot.diagnostics)
                    if (item.severity == "error") {
                        auto entry = diagnostic(item.code, item.message);
                        entry["path"] = item.path;
                        result["diagnostics"].push_back(std::move(entry));
                    }
            } else {
                auto prepared = prepare_focused_stage(snapshot, root, staging, options.stage);
                result["exitCode"] = prepared.exit_code;
                for (const auto& item : prepared.diagnostics)
                    result["diagnostics"].push_back(diagnostic(
                        item.code, item.message,
                        item.severity == core::ErrorSeverity::Warning ? "warning" : "error"));
                if (prepared.prepared) {
                    const auto& value = *prepared.prepared;
                    result["proof"] = source_proof(snapshot);
                    result["request"] = {{"schema", "noveltea.engine-render-request"},
                                         {"version", 1},
                                         {"operation", "render-frame"},
                                         {"requestId", options.stage.request_id},
                                         {"backend", options.backend},
                                         {"timeoutMs", options.timeout_ms},
                                         {"sourceRevision", value.source_revision},
                                         {"subject", options.stage.subject},
                                         {"id", options.stage.id},
                                         {"locale", value.locale},
                                         {"timeMs", options.stage.time_ms},
                                         {"width", value.width},
                                         {"height", value.height},
                                         {"document", value.request_wire},
                                         {"resourceRoot", value.resource_root.string()}};
                }
            }
        }
        write_json(staging / "preparation.json", result);
        return 0;
    });
    if (process.status != 0)
        fail(6, "render.preparation_process", "Focused preparation process failed.");
    return read_json(staging / "preparation.json");
}

void reprove(const Options& options, const fs::path& root, const fs::path& staging,
             const Json& proof, const Deadline& deadline)
{
    const auto process = supervise(deadline, [&] {
        std::string error;
        auto session = authoring::ProjectSession::open_editor(root, error);
        if (!session)
            return 1;
        auto snapshot = session->prepare_focused_working(
            session->working_revision(), options.stage.subject, options.stage.id,
            options.stage.locale, options.input_owners);
        if (!snapshot.accepted || source_proof(snapshot) != proof ||
            !verify_focused_source_revisions(snapshot, root))
            return 1;
        try {
            verify_composition_inputs(options);
        } catch (const Failure&) {
            return 1;
        }
        write_json(staging / "fence.json", {{"verified", true}});
        return 0;
    });
    if (process.status != 0 || read_json(staging / "fence.json") != Json{{"verified", true}})
        fail(5, "render.source_drift", "Focused Project source or dependency closure changed.");
}

Json run_worker(const fs::path& worker, const fs::path& staging, Json request,
                const Deadline& deadline, Json& warnings)
{
    for (int attempt = 0; attempt < 2; ++attempt) {
        request["timeoutMs"] = deadline.remaining();
        const auto request_path = staging / "request.json";
        const auto response_path = staging / "response.json";
        write_json(request_path, request);
        const auto process = supervise(deadline, [&] {
            execl(worker.c_str(), worker.c_str(), "--render", request_path.c_str(),
                  response_path.c_str(), static_cast<char*>(nullptr));
            return 127;
        });
        const bool has_response = fs::exists(fs::symlink_status(response_path));
        Json response;
        bool retryable = false;
        if (!has_response) {
            if (process.status == 0 || process.status == 2)
                fail(70, "render.invalid_response", "Worker did not return its required response.");
            retryable = process.status >= 128;
            response = {{"ok", false},
                        {"exitCode", 6},
                        {"renderer", nullptr},
                        {"diagnostics",
                         Json::array({diagnostic("render.worker_failed",
                                                 "Worker terminated without a response (status " +
                                                     std::to_string(process.status) + ").")})}};
        } else {
            response = read_json(response_path);
            const bool frame = request["operation"] == "render-frame";
            const bool success = response.contains("ok") && response["ok"] == true;
            if (!(success && frame
                      ? exact_keys(response, {"schema", "version", "requestId", "ok", "exitCode",
                                              "diagnostics", "renderer", "sourceRevision", "width",
                                              "height", "timeMs", "pngSha256"})
                      : exact_keys(response, {"schema", "version", "requestId", "ok", "exitCode",
                                              "diagnostics", "renderer"})) ||
                response["schema"] != "noveltea.engine-render-response" ||
                !response["version"].is_number_unsigned() || response["version"] != 1 ||
                response["requestId"] != request["requestId"] || !response["ok"].is_boolean() ||
                !response["exitCode"].is_number_integer() ||
                !valid_diagnostics(response["diagnostics"]) ||
                !(valid_renderer(response["renderer"]) ||
                  (!success && response["renderer"].is_null())) ||
                (success && (process.status != 0 || response["exitCode"] != 0)) ||
                (!success &&
                 (process.status != 1 || (response["exitCode"] != 4 && response["exitCode"] != 6 &&
                                          response["exitCode"] != 70))))
                fail(70, "render.invalid_response",
                     "Worker response schema or process identity mismatch.");
            if (success) {
                if (request["backend"] != "auto" &&
                    response["renderer"]["acceleration"] != request["backend"])
                    fail(70, "render.invalid_response", "Worker returned the wrong renderer.");
                if (frame &&
                    (response["sourceRevision"] != request["sourceRevision"] ||
                     !response["width"].is_number_unsigned() ||
                     response["width"] != request["width"] ||
                     !response["height"].is_number_unsigned() ||
                     response["height"] != request["height"] ||
                     !response["timeMs"].is_number_unsigned() ||
                     response["timeMs"] != request["timeMs"] || !response["pngSha256"].is_string()))
                    fail(70, "render.invalid_response", "Worker frame identity mismatch.");
            } else if (response["exitCode"] == 6) {
                for (const auto& item : response["diagnostics"])
                    retryable |= item["code"] == "render.graphics_init_failed";
            }
        }
        if (attempt == 0 && request["backend"] == "auto" && retryable) {
            for (auto item : response["diagnostics"]) {
                item["severity"] = "warning";
                warnings.push_back(std::move(item));
            }
            warnings.push_back(diagnostic("render.software_fallback",
                                          "Retrying with software OpenGL.", "warning"));
            fs::remove(request_path);
            fs::remove(response_path);
            fs::remove(staging / "frame.png");
            fs::remove_all(staging / "cache");
            if (request["operation"] == "render-status")
                fs::remove_all(staging / "resources");
            request["backend"] = "software";
            continue;
        }
        return response;
    }
    fail(70, "render.invariant", "Unexpected render retry state.");
}
#endif
} // namespace

NativeRenderResult run_native_render(const std::vector<std::string>& command,
                                     const std::string& selected_project,
                                     const fs::path& project_root)
{
    Json envelope{{"success", false}, {"exitCode", 6}, {"diagnostics", Json::array()}};
    std::string message;
    std::optional<Options> options;
    Json renderer = nullptr;
    try {
        options = parse_options(command, selected_project);
#if !defined(__linux__)
        (void)project_root;
        fail(6, "render.unsupported_platform", "Windowless rendering is supported on Linux only.");
#else
        Deadline deadline(options->timeout_ms);
        if (prctl(PR_SET_CHILD_SUBREAPER, 1) != 0)
            fail(6, "render.process", "Cannot establish render process supervision.");
        if (!options->status && project_root.empty())
            fail(3, "render.workspace", "Cannot find a saved Project Workspace.");
        const auto worker = worker_path();
        if (!worker)
            fail(6, "render.worker_unavailable", "Private engine worker is unavailable.");
        PrivateRoot staging;
        options->stage.request_id = staging.path.filename().string();
        Json request, proof;
        std::optional<Destination> destination;
        fs::path root;
        if (options->status) {
            request = {{"schema", "noveltea.engine-render-request"},
                       {"version", 1},
                       {"operation", "render-status"},
                       {"requestId", options->stage.request_id},
                       {"backend", options->backend},
                       {"timeoutMs", options->timeout_ms}};
        } else {
            root = fs::canonical(project_root);
            const auto media_work = focused_media_work_directory(root, staging.path);
            if (fs::exists(fs::symlink_status(media_work)))
                fail(6, "render.private_root", "Focused media work directory already exists.");
            staging.media_work = media_work;
            destination.emplace(options->output);
            destination->reject_sources(root, Json::object());
            load_composition_inputs(*options);
            destination->reject_inputs(*options);
            auto preparation = prepare_request(*options, root, staging.path, deadline);
            if (preparation.at("exitCode") != 0) {
                envelope["exitCode"] = preparation.at("exitCode");
                envelope["diagnostics"] = preparation.at("diagnostics");
                return {envelope.dump(), "Focused preparation failed."};
            }
            request = std::move(preparation.at("request"));
            proof = std::move(preparation.at("proof"));
            envelope["diagnostics"] = std::move(preparation.at("diagnostics"));
            destination->reject_sources(root, proof.at("sourceRevisions"));
        }
        const auto response =
            run_worker(*worker, staging.path, request, deadline, envelope["diagnostics"]);
        renderer = response.at("renderer");
        for (const auto& item : response.at("diagnostics"))
            envelope["diagnostics"].push_back(item);
        envelope["exitCode"] = response.at("exitCode");
        if (response.at("ok") == true) {
            if (options->status) {
                envelope["success"] = true;
                message = "Rendering available: OpenGL (" +
                          renderer.at("acceleration").get<std::string>() + ").";
            } else {
                auto png = read_bounded(staging.path / "frame.png", png_limit, 70);
                if (Json(digest(png)) != response.at("pngSha256"))
                    fail(70, "render.invalid_png", "Worker PNG digest mismatch.");
                const auto width = request.at("width").get<std::uint32_t>();
                const auto height = request.at("height").get<std::uint32_t>();
                verify_png(png, width, height);
                deadline.check();
                destination->stage(png, deadline);
                reprove(*options, root, staging.path, proof, deadline);
                // The supervised reproof is the final content fence. Never
                // reopen mutable sources in the unsupervised publication tail.
                destination->reject_sources(root, proof.at("sourceRevisions"));
                destination->reject_inputs(*options);
                Json published = renderer;
                published.update({{"subject", options->stage.subject},
                                  {"id", options->stage.id},
                                  {"sourceRevision", request.at("sourceRevision")},
                                  {"output", destination->path.string()},
                                  {"width", width},
                                  {"height", height},
                                  {"timeMs", request.at("timeMs")},
                                  {"locale", request.at("locale")},
                                  {"requestedBackend", options->backend}});
                message = "Rendered " + destination->path.string() + " (" + std::to_string(width) +
                          "x" + std::to_string(height) + ").";
                destination->publish(deadline);
                envelope["render"] = std::move(published);
                envelope["success"] = true;
            }
        } else
            message = "Rendering failed.";
#endif
    } catch (const Failure& error) {
        envelope["exitCode"] = error.code;
        envelope["diagnostics"].push_back(diagnostic(error.category, error.what()));
        message = error.what();
    } catch (const std::exception& error) {
        envelope["exitCode"] = 70;
        envelope["diagnostics"].push_back(diagnostic("render.internal", error.what()));
        message = error.what();
    }
    if (options && options->status) {
        Json status = renderer.is_object() ? renderer
                                           : Json{{"backend", nullptr},
                                                  {"acceleration", nullptr},
                                                  {"vendor", nullptr},
                                                  {"device", nullptr}};
        status["requestedBackend"] = options->backend;
        status["available"] = envelope.at("success");
        envelope["renderStatus"] = std::move(status);
    }
    return {envelope.dump(), std::move(message)};
}
} // namespace noveltea::cli
