#pragma once

// Private host-only transport. Shared render semantics stay in native_cli_render.cpp.
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::cli::render_transport {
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

[[noreturn]] inline void fail(int code, std::string category, std::string message)
{
    throw Failure(code, std::move(category), std::move(message));
}

struct ProcessResult {
    int status = -1;
    std::string log;
};

// Recognizes a folder NovelTea published by the content of one file it always contains.
struct FolderMarker {
    std::string file;
    std::function<bool(std::string_view)> accepts;
};
inline constexpr std::size_t folder_marker_limit = 64 * 1024 * 1024;

inline std::string path_text(const fs::path& path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

} // namespace noveltea::cli::render_transport

#if defined(__linux__) || defined(__APPLE__)
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/fs.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#else
#include <mach-o/dyld.h>
#include <limits.h>
#include <stdio.h>
#endif
extern char** environ;

namespace noveltea::cli::render_transport {
inline volatile std::sig_atomic_t interrupted = 0;
inline void interrupt_handler(int) { interrupted = 1; }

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
    bool cancelled() const { return interrupted || Clock::now() >= end; }
    bool was_interrupted() const { return interrupted != 0; }
    void reset(std::uint64_t ms) { end = Clock::now() + std::chrono::milliseconds(ms); }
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

// A fresh process image is important on macOS: no C++ or media preparation
// runs in a fork-only child. The process group is established by spawn itself.
inline ProcessResult supervise(const Deadline& deadline, const fs::path& program,
                               const std::vector<fs::path>& arguments)
{
    deadline.check();
    int descriptors[2];
#if defined(__linux__)
    if (pipe2(descriptors, O_CLOEXEC) != 0)
#else
    if (pipe(descriptors) != 0)
#endif
        fail(6, "render.process", "Cannot create worker log pipe.");
    Fd read_end(descriptors[0]), write_end(descriptors[1]);
    if (fcntl(read_end.value, F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(write_end.value, F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(read_end.value, F_SETFL, O_NONBLOCK) != 0)
        fail(6, "render.process", "Cannot secure worker log pipe.");
    Fd input(open("/dev/null", O_RDONLY | O_CLOEXEC));
    if (!input)
        fail(6, "render.process", "Cannot open worker stdin.");
    // dup2 and the close actions must never overlap the standard descriptors.
    for (auto* fd : {&input, &read_end, &write_end}) {
        if (fd->value <= STDERR_FILENO) {
            Fd duplicate(fcntl(fd->value, F_DUPFD_CLOEXEC, STDERR_FILENO + 1));
            if (!duplicate)
                fail(6, "render.process", "Cannot isolate worker standard descriptors.");
            *fd = std::move(duplicate);
        }
    }
    posix_spawn_file_actions_t actions{};
    if (posix_spawn_file_actions_init(&actions) != 0)
        fail(6, "render.process", "Cannot allocate worker file actions.");
    struct FileActionsCleanup {
        posix_spawn_file_actions_t& value;
        ~FileActionsCleanup() { posix_spawn_file_actions_destroy(&value); }
    } actions_cleanup{actions};
    if (posix_spawn_file_actions_adddup2(&actions, input.value, STDIN_FILENO) != 0 ||
        posix_spawn_file_actions_adddup2(&actions, write_end.value, STDOUT_FILENO) != 0 ||
        posix_spawn_file_actions_adddup2(&actions, write_end.value, STDERR_FILENO) != 0 ||
        posix_spawn_file_actions_addclose(&actions, input.value) != 0 ||
        posix_spawn_file_actions_addclose(&actions, read_end.value) != 0 ||
        posix_spawn_file_actions_addclose(&actions, write_end.value) != 0)
        fail(6, "render.process", "Cannot configure worker file actions.");
    posix_spawnattr_t attributes{};
    if (posix_spawnattr_init(&attributes) != 0)
        fail(6, "render.process", "Cannot allocate worker spawn attributes.");
    struct AttributesCleanup {
        posix_spawnattr_t& value;
        ~AttributesCleanup() { posix_spawnattr_destroy(&value); }
    } attributes_cleanup{attributes};
    sigset_t defaults, mask;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGINT);
    sigaddset(&defaults, SIGTERM);
    sigemptyset(&mask);
    short flags = POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
#if defined(__APPLE__)
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    if (posix_spawnattr_setflags(&attributes, flags) != 0 ||
        posix_spawnattr_setpgroup(&attributes, 0) != 0 ||
        posix_spawnattr_setsigdefault(&attributes, &defaults) != 0 ||
        posix_spawnattr_setsigmask(&attributes, &mask) != 0)
        fail(6, "render.process", "Cannot configure render process group.");
    std::vector<std::string> strings{program.string()};
    for (const auto& argument : arguments)
        strings.push_back(argument.string());
    std::vector<char*> argv;
    for (auto& string : strings)
        argv.push_back(string.data());
    argv.push_back(nullptr);
    // This is a private, cooperative subprocess constraint, not a sandbox for
    // arbitrary executables that deliberately detach from their process group.
    std::vector<char*> environment;
    for (auto** entry = environ; *entry; ++entry)
        if (!std::string_view(*entry).starts_with("NOVELTEA_RENDER_CONTAINED="))
            environment.push_back(*entry);
    char contained[] = "NOVELTEA_RENDER_CONTAINED=1";
    environment.push_back(contained);
    environment.push_back(nullptr);
    pid_t pid = -1;
    const auto spawned =
        posix_spawn(&pid, program.c_str(), &actions, &attributes, argv.data(), environment.data());
    if (spawned != 0) {
        if (spawned == ENOENT || spawned == EACCES || spawned == ENOEXEC)
            return {127, {}};
        fail(6, "render.process", "Cannot spawn render process.");
    }
    write_end = Fd{};
    bool reaped = false;
    struct Cleanup {
        pid_t pid;
        bool& reaped;
        ~Cleanup()
        {
            if (!reaped) {
                (void)kill(-pid, SIGKILL);
                (void)kill(pid, SIGKILL);
                while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
            }
#if defined(__linux__)
            // Reap the descendants adopted by the Linux CLI subreaper.
            while (waitpid(-pid, nullptr, 0) > 0 || errno == EINTR) {}
#endif
        }
    } cleanup{pid, reaped};
    ProcessResult result;
    for (;;) {
        deadline.check();
        char buffer[4096];
        for (int i = 0; i < 16; ++i) {
            const auto count = read(read_end.value, buffer, sizeof(buffer));
            if (count <= 0)
                break;
            const auto retained =
                std::min<std::size_t>(static_cast<std::size_t>(count), 65536 - result.log.size());
            result.log.append(buffer, retained);
        }
        // Observe exit without releasing its PID. Kill the group before
        // reaping the leader so a reused group ID cannot target other work.
        siginfo_t info{};
        if (waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) == 0) {
            if (info.si_pid == pid) {
                (void)kill(-pid, SIGKILL);
                int status = 0;
                pid_t waited;
                do {
                    waited = waitpid(pid, &status, 0);
                } while (waited < 0 && errno == EINTR);
                if (waited != pid)
                    fail(6, "render.process", "Cannot reap render process.");
                reaped = true;
                result.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
                deadline.check();
                return result;
            }
        } else if (errno != EINTR)
            fail(6, "render.process", "Cannot observe render process.");
        pollfd descriptor{read_end.value, POLLIN, 0};
        (void)poll(&descriptor, 1, 10);
    }
}

struct PipelineProcessResult {
    ProcessResult producer;
    ProcessResult consumer;
};

// Runs a producer (worker) whose stdout pipes directly into a consumer's (FFmpeg) stdin,
// supervising both process groups under one deadline and reaping both on exit or failure.
inline PipelineProcessResult supervise_pipeline(const Deadline& deadline,
                                                const fs::path& producer_program,
                                                const std::vector<fs::path>& producer_arguments,
                                                const fs::path& consumer_program,
                                                const std::vector<fs::path>& consumer_arguments)
{
    deadline.check();
    const auto make_pipe = [](bool nonblock_read) -> std::pair<Fd, Fd> {
        int descriptors[2];
#if defined(__linux__)
        if (pipe2(descriptors, O_CLOEXEC) != 0)
#else
        if (pipe(descriptors) != 0)
#endif
            fail(6, "render.process", "Cannot create render pipeline pipe.");
        Fd read_end(descriptors[0]), write_end(descriptors[1]);
        if (fcntl(read_end.value, F_SETFD, FD_CLOEXEC) != 0 ||
            fcntl(write_end.value, F_SETFD, FD_CLOEXEC) != 0 ||
            (nonblock_read && fcntl(read_end.value, F_SETFL, O_NONBLOCK) != 0))
            fail(6, "render.process", "Cannot secure render pipeline pipe.");
        for (auto* fd : {&read_end, &write_end}) {
            if (fd->value <= STDERR_FILENO) {
                Fd duplicate(fcntl(fd->value, F_DUPFD_CLOEXEC, STDERR_FILENO + 1));
                if (!duplicate)
                    fail(6, "render.process", "Cannot isolate pipeline standard descriptors.");
                *fd = std::move(duplicate);
            }
        }
        return {std::move(read_end), std::move(write_end)};
    };

    auto [producer_log_read, producer_log_write] = make_pipe(true);
    auto [consumer_log_read, consumer_log_write] = make_pipe(true);
    auto [data_read, data_write] = make_pipe(false);
#if defined(__linux__) && defined(F_SETPIPE_SZ)
    (void)fcntl(data_write.value, F_SETPIPE_SZ, 1024 * 1024);
#endif
    Fd dev_null(open("/dev/null", O_RDONLY | O_CLOEXEC));
    if (!dev_null)
        fail(6, "render.process", "Cannot open worker stdin.");
    if (dev_null.value <= STDERR_FILENO) {
        Fd duplicate(fcntl(dev_null.value, F_DUPFD_CLOEXEC, STDERR_FILENO + 1));
        if (!duplicate)
            fail(6, "render.process", "Cannot isolate worker stdin descriptor.");
        dev_null = std::move(duplicate);
    }

    std::vector<char*> environment;
    for (auto** entry = environ; *entry; ++entry)
        if (!std::string_view(*entry).starts_with("NOVELTEA_RENDER_CONTAINED="))
            environment.push_back(*entry);
    char contained[] = "NOVELTEA_RENDER_CONTAINED=1";
    environment.push_back(contained);
    environment.push_back(nullptr);

    const auto spawn_child = [&](const fs::path& program, const std::vector<fs::path>& arguments,
                                 int stdin_fd, int stdout_fd, int stderr_fd,
                                 pid_t& out_pid) -> int {
        posix_spawn_file_actions_t actions{};
        if (posix_spawn_file_actions_init(&actions) != 0)
            fail(6, "render.process", "Cannot allocate pipeline file actions.");
        struct FileActionsCleanup {
            posix_spawn_file_actions_t& value;
            ~FileActionsCleanup() { posix_spawn_file_actions_destroy(&value); }
        } actions_cleanup{actions};
        if (posix_spawn_file_actions_adddup2(&actions, stdin_fd, STDIN_FILENO) != 0 ||
            posix_spawn_file_actions_adddup2(&actions, stdout_fd, STDOUT_FILENO) != 0 ||
            posix_spawn_file_actions_adddup2(&actions, stderr_fd, STDERR_FILENO) != 0)
            fail(6, "render.process", "Cannot configure pipeline file actions.");
        for (const int fd : {dev_null.value, producer_log_read.value, producer_log_write.value,
                             consumer_log_read.value, consumer_log_write.value, data_read.value,
                             data_write.value}) {
            if (fd > STDERR_FILENO && posix_spawn_file_actions_addclose(&actions, fd) != 0)
                fail(6, "render.process", "Cannot close inherited pipeline descriptors.");
        }
        posix_spawnattr_t attributes{};
        if (posix_spawnattr_init(&attributes) != 0)
            fail(6, "render.process", "Cannot allocate pipeline spawn attributes.");
        struct AttributesCleanup {
            posix_spawnattr_t& value;
            ~AttributesCleanup() { posix_spawnattr_destroy(&value); }
        } attributes_cleanup{attributes};
        sigset_t defaults, mask;
        sigemptyset(&defaults);
        sigaddset(&defaults, SIGINT);
        sigaddset(&defaults, SIGTERM);
        sigemptyset(&mask);
        short flags = POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
#if defined(__APPLE__)
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
        if (posix_spawnattr_setflags(&attributes, flags) != 0 ||
            posix_spawnattr_setpgroup(&attributes, 0) != 0 ||
            posix_spawnattr_setsigdefault(&attributes, &defaults) != 0 ||
            posix_spawnattr_setsigmask(&attributes, &mask) != 0)
            fail(6, "render.process", "Cannot configure pipeline process group.");
        std::vector<std::string> strings{program.string()};
        for (const auto& argument : arguments)
            strings.push_back(argument.string());
        std::vector<char*> argv;
        for (auto& string : strings)
            argv.push_back(string.data());
        argv.push_back(nullptr);
        return posix_spawn(&out_pid, program.c_str(), &actions, &attributes, argv.data(),
                           environment.data());
    };

    pid_t consumer_pid = -1, producer_pid = -1;
    bool consumer_reaped = true, producer_reaped = true;
    struct Cleanup {
        pid_t& consumer_pid;
        bool& consumer_reaped;
        pid_t& producer_pid;
        bool& producer_reaped;
        static void kill_group(pid_t pid, bool& reaped)
        {
            if (pid <= 0)
                return;
            if (!reaped) {
                (void)kill(-pid, SIGKILL);
                (void)kill(pid, SIGKILL);
                while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
                reaped = true;
            }
#if defined(__linux__)
            while (waitpid(-pid, nullptr, 0) > 0 || errno == EINTR) {}
#endif
        }
        ~Cleanup()
        {
            kill_group(producer_pid, producer_reaped);
            kill_group(consumer_pid, consumer_reaped);
        }
    } cleanup{consumer_pid, consumer_reaped, producer_pid, producer_reaped};

    const auto consumer_spawn =
        spawn_child(consumer_program, consumer_arguments, data_read.value, consumer_log_write.value,
                    consumer_log_write.value, consumer_pid);
    if (consumer_spawn != 0) {
        if (consumer_spawn == ENOENT || consumer_spawn == EACCES || consumer_spawn == ENOEXEC)
            return {{}, {127, {}}};
        fail(6, "render.process", "Cannot spawn video encoder process.");
    }
    consumer_reaped = false;

    const auto producer_spawn =
        spawn_child(producer_program, producer_arguments, dev_null.value, data_write.value,
                    producer_log_write.value, producer_pid);
    if (producer_spawn != 0) {
        if (producer_spawn == ENOENT || producer_spawn == EACCES || producer_spawn == ENOEXEC)
            return {{127, {}}, {}};
        fail(6, "render.process", "Cannot spawn render worker process.");
    }
    producer_reaped = false;

    // Close parent copies of pipe endpoints so EOF and EPIPE propagate immediately.
    data_read = Fd{};
    data_write = Fd{};
    producer_log_write = Fd{};
    consumer_log_write = Fd{};
    dev_null = Fd{};

    PipelineProcessResult result;
    const auto drain_log = [](const Fd& fd, std::string& log) {
        char buffer[4096];
        for (int i = 0; i < 16; ++i) {
            const auto count = read(fd.value, buffer, sizeof(buffer));
            if (count <= 0)
                break;
            const auto retained =
                std::min<std::size_t>(static_cast<std::size_t>(count), 65536 - log.size());
            log.append(buffer, retained);
        }
    };
    const auto poll_child = [](pid_t pid, bool& reaped, ProcessResult& out) {
        if (reaped)
            return;
        siginfo_t info{};
        if (waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) == 0) {
            if (info.si_pid == pid) {
                (void)kill(-pid, SIGKILL);
                int status = 0;
                pid_t waited;
                do {
                    waited = waitpid(pid, &status, 0);
                } while (waited < 0 && errno == EINTR);
                if (waited != pid)
                    fail(6, "render.process", "Cannot reap pipeline process.");
                reaped = true;
                out.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            }
        } else if (errno != EINTR) {
            fail(6, "render.process", "Cannot observe pipeline process.");
        }
    };

    while (!producer_reaped || !consumer_reaped) {
        deadline.check();
        drain_log(producer_log_read, result.producer.log);
        drain_log(consumer_log_read, result.consumer.log);
        poll_child(producer_pid, producer_reaped, result.producer);
        poll_child(consumer_pid, consumer_reaped, result.consumer);
        if (producer_reaped && consumer_reaped)
            break;
        pollfd descriptors[2] = {{producer_log_read.value, POLLIN, 0},
                                 {consumer_log_read.value, POLLIN, 0}};
        (void)poll(descriptors, 2, 10);
    }
    drain_log(producer_log_read, result.producer.log);
    drain_log(consumer_log_read, result.consumer.log);
    deadline.check();
    return result;
}

inline std::string read_bounded(const Fd& input, const std::string& name, std::size_t limit,
                                int code)
{
    struct stat stat {};
    if (!input || fstat(input.value, &stat) != 0 || !S_ISREG(stat.st_mode) || stat.st_size < 0 ||
        static_cast<std::uint64_t>(stat.st_size) > limit)
        fail(code, "render.invalid_file",
             "Invalid or oversized render file: " + name);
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

inline std::string read_bounded(const fs::path& path, std::size_t limit, int code)
{
    const Fd input(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
    return read_bounded(input, path.filename().string(), limit, code);
}

inline void write_all(int fd, std::string_view bytes, int code)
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

inline void write_private(const fs::path& path, std::string_view bytes)
{
    Fd file(open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
    if (!file)
        fail(6, "render.private_write", "Cannot create private render file.");
    write_all(file.value, bytes, 6);
}

inline bool same_inode(const struct stat& a, const struct stat& b)
{
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

inline bool same_file(const struct stat& a, const struct stat& b)
{
#if defined(__APPLE__)
    const auto am = a.st_mtimespec, bm = b.st_mtimespec;
    const auto ac = a.st_ctimespec, bc = b.st_ctimespec;
#else
    const auto am = a.st_mtim, bm = b.st_mtim;
    const auto ac = a.st_ctim, bc = b.st_ctim;
#endif
    return same_inode(a, b) && a.st_mode == b.st_mode && a.st_nlink == b.st_nlink &&
           a.st_size == b.st_size && am.tv_sec == bm.tv_sec && am.tv_nsec == bm.tv_nsec &&
           ac.tv_sec == bc.tv_sec && ac.tv_nsec == bc.tv_nsec;
}

inline Fd open_parent(const fs::path& absolute_parent)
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
#if defined(__APPLE__)
        char resolved[PATH_MAX];
        if (fcntl(directory.value, F_GETPATH, resolved) != 0)
            fail(5, "render.destination", "Cannot resolve output parent identity.");
        path = fs::path(resolved) / name;
#else
        path = fs::canonical("/proc/self/fd/" + std::to_string(directory.value)) / name;
#endif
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
    bool aliases(const fs::path& candidate) const
    {
        struct stat stat {};
        return existing && ::stat(candidate.c_str(), &stat) == 0 && same_inode(*existing, stat);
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
            // Preserve the supervised POSIX flush without running C++ library
            // code in a fork-only child (notably unsafe on macOS).
            const auto pid = fork();
            if (pid < 0)
                fail(5, "render.destination", "Cannot supervise temporary PNG flush.");
            if (pid == 0) {
                const char* data = png.data();
                auto remaining = png.size();
                while (remaining) {
                    const auto count = write(file.value, data, remaining);
                    if (count < 0 && errno == EINTR)
                        continue;
                    if (count <= 0)
                        _exit(1);
                    data += count;
                    remaining -= static_cast<std::size_t>(count);
                }
                _exit(fsync(file.value) == 0 ? 0 : 1);
            }
            struct FlushChild {
                pid_t pid;
                ~FlushChild()
                {
                    if (pid > 0) {
                        (void)kill(pid, SIGKILL);
                        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
                    }
                }
            } child{pid};
            int status = 0;
            for (;;) {
                deadline.check();
                const auto waited = waitpid(pid, &status, WNOHANG);
                if (waited == pid) {
                    child.pid = -1;
                    break;
                }
                if (waited < 0 && errno != EINTR)
                    fail(5, "render.destination", "Cannot reap temporary PNG flush.");
                (void)poll(nullptr, 0, 10);
            }
            if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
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
            if (renameat(directory.value, temporary.c_str(), directory.value, name.c_str()) != 0)
                fail(5, "render.destination", "Atomic PNG replacement failed.");
        } else {
            // An absent destination must remain absent until the atomic rename.
#if defined(__APPLE__)
            if (renameatx_np(directory.value, temporary.c_str(), directory.value, name.c_str(),
                             RENAME_EXCL) != 0)
#else
            if (syscall(SYS_renameat2, directory.value, temporary.c_str(), directory.value,
                        name.c_str(), RENAME_NOREPLACE) != 0)
#endif
                fail(5, "render.destination", "Atomic PNG publication failed.");
        }
        temporary.clear();
    }
};

// A folder that appears complete or not at all. It may replace an empty folder or one that carries
// the marker. The earlier folder stays in place until the finished one is exchanged for it.
struct DirectoryDestination {
    // leftover names an earlier folder that was replaced but could not be deleted.
    fs::path original_parent, path, leftover;
    FolderMarker marker;
    bool replace = false;
    Fd directory, staged;
    struct stat directory_identity {};
    std::optional<struct stat> existing;
    std::string name, temporary;
    std::vector<std::string> files;
    std::vector<std::string> subdirs;
    DirectoryDestination(const fs::path& requested, FolderMarker expected)
        : marker(std::move(expected))
    {
        auto absolute = fs::absolute(requested);
        if (!absolute.has_filename())
            absolute = absolute.parent_path();
        name = absolute.filename().string();
        if (name.empty() || name == "." || name == "..")
            fail(5, "render.destination", "Output folder needs a name.");
        original_parent = absolute.parent_path();
        directory = open_parent(original_parent);
        if (!directory || fstat(directory.value, &directory_identity) != 0)
            fail(5, "render.destination", "Cannot inspect output parent.");
#if defined(__APPLE__)
        char resolved[PATH_MAX];
        if (fcntl(directory.value, F_GETPATH, resolved) != 0)
            fail(5, "render.destination", "Cannot resolve output parent identity.");
        path = fs::path(resolved) / name;
#else
        path = fs::canonical("/proc/self/fd/" + std::to_string(directory.value)) / name;
#endif
        struct stat stat {};
        if (fstatat(directory.value, name.c_str(), &stat, AT_SYMLINK_NOFOLLOW) == 0) {
            std::error_code error;
            if (!S_ISDIR(stat.st_mode))
                fail(5, "render.destination", "Output folder is a file or a link.");
            replace = !fs::is_empty(path, error);
            if (error || (replace && !recognized(stat)))
                fail(5, "render.destination",
                     "Output folder must be missing, empty or an earlier result.");
            existing = stat;
        } else if (errno != ENOENT)
            fail(5, "render.destination", "Cannot inspect output destination.");
    }
    ~DirectoryDestination()
    {
        if (temporary.empty())
            return;
        for (const auto& file : files)
            (void)unlinkat(staged.value, file.c_str(), 0);
        for (auto it = subdirs.rbegin(); it != subdirs.rend(); ++it)
            (void)unlinkat(staged.value, it->c_str(), AT_REMOVEDIR);
        (void)unlinkat(directory.value, temporary.c_str(), AT_REMOVEDIR);
    }
    bool aliases(const fs::path& candidate) const
    {
        struct stat stat {};
        return existing && ::stat(candidate.c_str(), &stat) == 0 && same_inode(*existing, stat);
    }
    bool recognized(const struct stat& expected) const
    {
        const Fd folder(openat(directory.value, name.c_str(),
                               O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        struct stat stat {};
        if (!folder || fstat(folder.value, &stat) != 0 || !same_inode(stat, expected))
            return false;
        const Fd file(openat(folder.value, marker.file.c_str(),
                             O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
        try {
            return marker.accepts(read_bounded(file, marker.file, folder_marker_limit, 5));
        } catch (const Failure&) {
            return false;
        }
    }
    void ensure_staged()
    {
        if (!temporary.empty())
            return;
        auto candidate = ".noveltea-render-" + std::to_string(getpid()) + "-" +
                         std::to_string(Clock::now().time_since_epoch().count());
        if (mkdirat(directory.value, candidate.c_str(), 0700) != 0)
            fail(5, "render.destination", "Cannot create exclusive sibling output.");
        temporary = std::move(candidate);
        staged = Fd(openat(directory.value, temporary.c_str(),
                           O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!staged)
            fail(5, "render.destination", "Cannot open exclusive sibling output.");
    }
    void add(const std::string& file, std::string_view bytes)
    {
        add_stream(file, [&](const auto& write) { write(bytes); });
    }
    void add_in_subdir(const std::vector<std::string>& dirs, const std::string& file,
                       std::string_view bytes)
    {
        ensure_staged();
        int parent_fd = staged.value;
        Fd owned;
        std::string rel;
        for (const auto& segment : dirs) {
            if (segment.empty() || segment == "." || segment == ".." ||
                segment.find('/') != std::string::npos)
                fail(5, "render.destination", "Invalid output subdirectory name.");
            rel = rel.empty() ? segment : rel + "/" + segment;
            if (mkdirat(parent_fd, segment.c_str(), 0700) == 0)
                subdirs.push_back(rel);
            else if (errno != EEXIST)
                fail(5, "render.destination", "Cannot create output subdirectory.");
            Fd next(openat(parent_fd, segment.c_str(),
                           O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
            if (!next)
                fail(5, "render.destination", "Cannot open output subdirectory.");
            owned = std::move(next);
            parent_fd = owned.value;
        }
        Fd output(openat(parent_fd, file.c_str(),
                         O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (!output)
            fail(5, "render.destination", "Cannot create output file.");
        files.push_back(rel.empty() ? file : rel + "/" + file);
        write_all(output.value, bytes, 5);
#if !defined(__linux__)
        if (fsync(output.value) != 0)
            fail(5, "render.destination", "Cannot flush output file.");
#endif
    }
    template <class Produce>
    void add_stream(const std::string& file, Produce produce)
    {
        ensure_staged();
        Fd output(openat(staged.value, file.c_str(),
                         O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (!output)
            fail(5, "render.destination", "Cannot create output file.");
        files.push_back(file);
        produce([&](std::string_view chunk) { write_all(output.value, chunk, 5); });
        // On non-Linux POSIX, flush per file; Linux batches durability in publish() via syncfs.
#if !defined(__linux__)
        if (fsync(output.value) != 0)
            fail(5, "render.destination", "Cannot flush output file.");
#endif
    }
    void publish(const Deadline& deadline)
    {
        const auto current = open_parent(original_parent);
        struct stat parent {};
        if (fstat(current.value, &parent) != 0 || !same_inode(parent, directory_identity))
            fail(5, "render.destination", "Output parent changed during render.");
        if (replace && !recognized(*existing))
            fail(5, "render.destination", "Output folder changed during render.");
        deadline.check();
#if defined(__linux__)
        // The earlier folder is deleted after the exchange, so flush all staged files once.
        if (staged && syncfs(staged.value) != 0)
            fail(5, "render.destination", "Cannot flush output folder.");
#endif
        if (!replace) {
            // rename() replaces an empty folder and refuses a file, a link or a used folder.
            if (renameat(directory.value, temporary.c_str(), directory.value, name.c_str()) != 0)
                fail(5, "render.destination",
                     "Output folder must be missing, empty or an earlier result.");
            temporary.clear();
            return;
        }
        if (!exchange())
            fail(5, "render.destination",
                 "The file system cannot replace the output folder atomically. Use a new folder.");
        struct stat displaced {};
        if (fstatat(directory.value, temporary.c_str(), &displaced, AT_SYMLINK_NOFOLLOW) != 0 ||
            !same_inode(displaced, *existing)) {
            if (!exchange())
                temporary.clear(); // The name now holds someone else's folder.
            fail(5, "render.destination", "Output folder changed during render.");
        }
        const auto earlier = path.parent_path() / std::exchange(temporary, {});
        std::error_code error;
        fs::remove_all(earlier, error);
        if (error)
            leftover = earlier;
    }
    bool exchange() const
    {
#if defined(__APPLE__)
        return renameatx_np(directory.value, temporary.c_str(), directory.value, name.c_str(),
                            RENAME_SWAP) == 0;
#else
        return syscall(SYS_renameat2, directory.value, temporary.c_str(), directory.value,
                       name.c_str(), RENAME_EXCHANGE) == 0;
#endif
    }
};

inline fs::path executable_path()
{
#if defined(__APPLE__)
    uint32_t size = 0;
    (void)_NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0)
        fail(6, "render.process", "Cannot locate CLI executable.");
    return fs::canonical(path.c_str());
#else
    return fs::read_symlink("/proc/self/exe");
#endif
}

inline void establish_supervision()
{
#if defined(__linux__)
    if (prctl(PR_SET_CHILD_SUBREAPER, 1) != 0)
        fail(6, "render.process", "Cannot establish render process supervision.");
#endif
}

inline std::optional<fs::path> worker_path()
{
    const char* selected = std::getenv("NOVELTEA_ENGINE_WORKER");
    auto path = selected && *selected ? fs::absolute(selected)
                                      : executable_path().parent_path() / "noveltea-engine-worker";
    std::error_code error;
    if (!fs::is_regular_file(path, error) || access(path.c_str(), X_OK) != 0)
        return std::nullopt;
    auto resolved = fs::canonical(path, error);
    if (error)
        return std::nullopt;
    return resolved;
}

} // namespace noveltea::cli::render_transport
#elif defined(_WIN32)
#include "native_cli_render_transport_windows.hpp"
#endif
