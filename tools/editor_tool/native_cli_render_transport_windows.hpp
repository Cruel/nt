#pragma once

// Included by native_cli_render_transport.hpp on Windows only.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <random>
#include <thread>

namespace noveltea::cli::render_transport {

struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE handle) : value(handle) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, INVALID_HANDLE_VALUE)) {}
    Handle& operator=(Handle&& other) noexcept
    {
        if (this != &other) {
            if (*this)
                CloseHandle(value);
            value = std::exchange(other.value, INVALID_HANDLE_VALUE);
        }
        return *this;
    }
    ~Handle()
    {
        if (*this)
            CloseHandle(value);
    }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
};

inline std::atomic_bool console_interrupted{false};
inline volatile std::sig_atomic_t interrupted = 0;
inline void interrupt_handler(int) { interrupted = 1; }
inline BOOL WINAPI console_handler(DWORD event)
{
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT)
        return FALSE;
    console_interrupted.store(true);
    return TRUE;
}

struct Deadline {
    Clock::time_point end;
    using Handler = void (*)(int);
    Handler previous_term;
    explicit Deadline(std::uint64_t ms)
        : end(Clock::now() + std::chrono::milliseconds(ms)),
          previous_term(std::signal(SIGTERM, interrupt_handler))
    {
        interrupted = 0;
        console_interrupted.store(false);
        if (!SetConsoleCtrlHandler(console_handler, TRUE)) {
            std::signal(SIGTERM, previous_term);
            fail(6, "render.process", "Cannot establish render interruption handler.");
        }
    }
    ~Deadline()
    {
        SetConsoleCtrlHandler(console_handler, FALSE);
        std::signal(SIGTERM, previous_term);
    }
    bool cancelled() const
    {
        return interrupted || console_interrupted.load() || Clock::now() >= end;
    }
    bool was_interrupted() const { return interrupted != 0 || console_interrupted.load(); }
    void reset(std::uint64_t ms) { end = Clock::now() + std::chrono::milliseconds(ms); }
    void check() const
    {
        if (interrupted || console_interrupted.load())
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

inline void establish_supervision() {}

// Protected DACL: only the current user may access the directory and its children.
struct OwnerSecurity {
    std::vector<BYTE> user, acl;
    SECURITY_DESCRIPTOR descriptor{};
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), &descriptor, FALSE};

    explicit OwnerSecurity(bool directory)
    {
        HANDLE raw = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw))
            fail(6, "render.private_root", "Cannot identify staging owner.");
        Handle token(raw);
        DWORD size = 0;
        GetTokenInformation(token.value, TokenUser, nullptr, 0, &size);
        user.resize(size);
        if (!size || !GetTokenInformation(token.value, TokenUser, user.data(), size, &size))
            fail(6, "render.private_root", "Cannot read staging owner SID.");
        const auto sid = reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid;
        acl.resize(sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(sid));
        auto* access = reinterpret_cast<ACL*>(acl.data());
        if (!InitializeAcl(access, static_cast<DWORD>(acl.size()), ACL_REVISION) ||
            !AddAccessAllowedAceEx(access, ACL_REVISION,
                                   directory ? OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE : 0,
                                   FILE_ALL_ACCESS, sid) ||
            !InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION) ||
            !SetSecurityDescriptorDacl(&descriptor, TRUE, access, FALSE) ||
            !SetSecurityDescriptorControl(&descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
            fail(6, "render.private_root", "Cannot establish owner-only staging permissions.");
    }
};

inline Handle open_path(const fs::path& path, DWORD access, DWORD share, bool follow = false)
{
    return Handle(CreateFileW(
        path.c_str(), access, share, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | (follow ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), nullptr));
}

struct FileIdentity {
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic{};
};

inline bool identify(const Handle& handle, FileIdentity& identity)
{
    return handle && GetFileType(handle.value) == FILE_TYPE_DISK &&
           GetFileInformationByHandle(handle.value, &identity.info) &&
           GetFileInformationByHandleEx(handle.value, FileBasicInfo, &identity.basic,
                                        sizeof(identity.basic));
}

inline bool same_inode(const FileIdentity& a, const FileIdentity& b)
{
    return a.info.dwVolumeSerialNumber == b.info.dwVolumeSerialNumber &&
           a.info.nFileIndexHigh == b.info.nFileIndexHigh &&
           a.info.nFileIndexLow == b.info.nFileIndexLow;
}

inline bool same_file(const FileIdentity& a, const FileIdentity& b)
{
    return same_inode(a, b) && a.info.dwFileAttributes == b.info.dwFileAttributes &&
           a.info.nNumberOfLinks == b.info.nNumberOfLinks &&
           a.info.nFileSizeHigh == b.info.nFileSizeHigh &&
           a.info.nFileSizeLow == b.info.nFileSizeLow &&
           a.basic.LastWriteTime.QuadPart == b.basic.LastWriteTime.QuadPart &&
           a.basic.ChangeTime.QuadPart == b.basic.ChangeTime.QuadPart;
}

inline bool regular(const FileIdentity& identity)
{
    return !(identity.info.dwFileAttributes &
             (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE));
}

inline bool directory(const FileIdentity& identity)
{
    return (identity.info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
           !(identity.info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

inline fs::path final_path(const Handle& handle)
{
    const auto size = GetFinalPathNameByHandleW(handle.value, nullptr, 0, FILE_NAME_NORMALIZED);
    std::wstring path(size, L'\0');
    const auto count =
        GetFinalPathNameByHandleW(handle.value, path.data(), size, FILE_NAME_NORMALIZED);
    if (!size || !count || count >= size)
        fail(5, "render.destination", "Cannot resolve output path identity.");
    path.resize(count);
    if (path.starts_with(L"\\\\?\\UNC\\"))
        path = L"\\\\" + path.substr(8);
    else if (path.starts_with(L"\\\\?\\"))
        path.erase(0, 4);
    return fs::path(path);
}

inline std::wstring nonce()
{
    std::random_device random;
    return std::to_wstring(GetCurrentProcessId()) + L"-" +
           std::to_wstring(Clock::now().time_since_epoch().count()) + L"-" +
           std::to_wstring(random());
}

struct PrivateRoot {
    fs::path path;
    fs::path media_work;
    Handle retained;
    PrivateRoot()
    {
        const auto parent = fs::canonical(fs::temp_directory_path());
        OwnerSecurity security(true);
        for (int i = 0; i < 64; ++i) {
            auto candidate = parent / (L"noveltea-render-" + nonce());
            if (CreateDirectoryW(candidate.c_str(), &security.attributes)) {
                retained =
                    open_path(candidate, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE);
                FileIdentity identity;
                if (!identify(retained, identity) || !directory(identity)) {
                    retained = Handle{};
                    RemoveDirectoryW(candidate.c_str());
                    fail(6, "render.private_root", "Cannot retain private staging directory.");
                }
                path = std::move(candidate);
                return;
            }
            if (GetLastError() != ERROR_ALREADY_EXISTS)
                break;
        }
        fail(6, "render.private_root", "Cannot create private render staging.");
    }
    ~PrivateRoot()
    {
        std::error_code ignored;
        if (!media_work.empty()) {
            bool safe = true;
            for (auto parent = media_work.parent_path();
                 !parent.empty() && parent != parent.root_path(); parent = parent.parent_path()) {
                const auto attributes = GetFileAttributesW(parent.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES ||
                    (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    safe = false;
                    break;
                }
            }
            if (safe)
                fs::remove_all(media_work, ignored);
        }
        retained = Handle{};
        fs::remove_all(path, ignored);
    }
};

inline std::wstring quote(std::wstring_view argument)
{
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (wchar_t c : argument) {
        if (c == L'\\') {
            ++slashes;
        } else {
            result.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
            result.push_back(c);
            slashes = 0;
        }
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

struct Job {
    Handle handle{CreateJobObjectW(nullptr, nullptr)};
    Job()
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!handle || !SetInformationJobObject(handle.value, JobObjectExtendedLimitInformation,
                                                &limits, sizeof(limits)))
            fail(6, "render.process", "Cannot establish render Job Object.");
    }
    ~Job()
    {
        if (TerminateJobObject(handle.value, 1)) {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION state{};
            while (QueryInformationJobObject(handle.value, JobObjectBasicAccountingInformation,
                                             &state, sizeof(state), nullptr) &&
                   state.ActiveProcesses != 0)
                Sleep(1);
        }
    }
};

inline ProcessResult supervise(const Deadline& deadline, const fs::path& program,
                               const std::vector<fs::path>& arguments)
{
    deadline.check();
    Job job;
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE raw_read = nullptr, raw_write = nullptr;
    if (!CreatePipe(&raw_read, &raw_write, &security, 0))
        fail(6, "render.process", "Cannot create worker log pipe.");
    Handle read_end(raw_read), write_end(raw_write);
    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!input || !SetHandleInformation(read_end.value, HANDLE_FLAG_INHERIT, 0))
        fail(6, "render.process", "Cannot secure worker standard handles.");
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<BYTE> storage(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!size || !InitializeProcThreadAttributeList(attributes, 1, 0, &size))
        fail(6, "render.process", "Cannot allocate process handle allowlist.");
    struct AttributeCleanup {
        LPPROC_THREAD_ATTRIBUTE_LIST value;
        ~AttributeCleanup() { DeleteProcThreadAttributeList(value); }
    } attribute_cleanup{attributes};
    HANDLE inherited[] = {input.value, write_end.value};
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                   sizeof(inherited), nullptr, nullptr))
        fail(6, "render.process", "Cannot configure process handle allowlist.");
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.value;
    startup.StartupInfo.hStdOutput = write_end.value;
    startup.StartupInfo.hStdError = write_end.value;
    startup.lpAttributeList = attributes;
    auto command = quote(program.native());
    for (const auto& argument : arguments)
        command += L" " + quote(argument.native());
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                        nullptr, &startup.StartupInfo, &child))
        fail(6, "render.process", "Cannot spawn render process.");
    Handle process(child.hProcess), thread(child.hThread);
    if (!AssignProcessToJobObject(job.handle.value, process.value)) {
        TerminateProcess(process.value, 1);
        WaitForSingleObject(process.value, INFINITE);
        fail(6, "render.process", "Cannot contain render process in Job Object.");
    }
    if (ResumeThread(thread.value) == static_cast<DWORD>(-1))
        fail(6, "render.process", "Cannot resume contained render process.");
    thread = Handle{};
    write_end = Handle{};
    ProcessResult result;
    for (;;) {
        deadline.check();
        char buffer[4096];
        for (int i = 0; i < 16; ++i) {
            DWORD available = 0, received = 0;
            if (!PeekNamedPipe(read_end.value, nullptr, 0, nullptr, &available, nullptr) ||
                !available ||
                !ReadFile(read_end.value, buffer, std::min<DWORD>(available, sizeof(buffer)),
                          &received, nullptr))
                break;
            result.log.append(buffer, std::min<std::size_t>(received, 65536 - result.log.size()));
        }
        const auto waited = WaitForSingleObject(process.value, 10);
        if (waited == WAIT_OBJECT_0) {
            DWORD status = 0;
            if (!GetExitCodeProcess(process.value, &status))
                fail(6, "render.process", "Cannot read render process status.");
            result.status = status > 255 ? 128 : static_cast<int>(status);
            deadline.check();
            return result;
        }
        if (waited != WAIT_TIMEOUT)
            fail(6, "render.process", "Cannot wait for render process.");
    }
}

struct PipelineProcessResult {
    ProcessResult producer;
    ProcessResult consumer;
};

inline PipelineProcessResult supervise_pipeline(const Deadline& deadline,
                                                const fs::path& producer_program,
                                                const std::vector<fs::path>& producer_arguments,
                                                const fs::path& consumer_program,
                                                const std::vector<fs::path>& consumer_arguments)
{
    deadline.check();
    Job job;
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const auto make_pipe = [&]() -> std::pair<Handle, Handle> {
        HANDLE r = nullptr, w = nullptr;
        if (!CreatePipe(&r, &w, &security, 0))
            fail(6, "render.process", "Cannot create render pipeline pipe.");
        return {Handle(r), Handle(w)};
    };
    auto [producer_log_read, producer_log_write] = make_pipe();
    auto [consumer_log_read, consumer_log_write] = make_pipe();
    auto [data_read, data_write] = make_pipe();
    Handle dev_null(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!dev_null || !SetHandleInformation(producer_log_read.value, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(consumer_log_read.value, HANDLE_FLAG_INHERIT, 0))
        fail(6, "render.process", "Cannot secure pipeline standard handles.");

    const auto spawn_child = [&](const fs::path& program, const std::vector<fs::path>& arguments,
                                 HANDLE stdin_h, HANDLE stdout_h, HANDLE stderr_h) -> Handle {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<BYTE> storage(size);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!size || !InitializeProcThreadAttributeList(attributes, 1, 0, &size))
            fail(6, "render.process", "Cannot allocate pipeline handle allowlist.");
        struct AttributeCleanup {
            LPPROC_THREAD_ATTRIBUTE_LIST value;
            ~AttributeCleanup() { DeleteProcThreadAttributeList(value); }
        } attribute_cleanup{attributes};
        std::vector<HANDLE> inherited{stdin_h, stdout_h};
        if (stderr_h != stdout_h)
            inherited.push_back(stderr_h);
        if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                       inherited.data(), inherited.size() * sizeof(HANDLE), nullptr,
                                       nullptr))
            fail(6, "render.process", "Cannot configure pipeline handle allowlist.");
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = stdin_h;
        startup.StartupInfo.hStdOutput = stdout_h;
        startup.StartupInfo.hStdError = stderr_h;
        startup.lpAttributeList = attributes;
        auto command = quote(program.native());
        for (const auto& argument : arguments)
            command += L" " + quote(argument.native());
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE,
                            CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                            nullptr, nullptr, &startup.StartupInfo, &child))
            fail(6, "render.process", "Cannot spawn pipeline process.");
        Handle process(child.hProcess), thread(child.hThread);
        if (!AssignProcessToJobObject(job.handle.value, process.value)) {
            TerminateProcess(process.value, 1);
            WaitForSingleObject(process.value, INFINITE);
            fail(6, "render.process", "Cannot contain pipeline process in Job Object.");
        }
        if (ResumeThread(thread.value) == static_cast<DWORD>(-1))
            fail(6, "render.process", "Cannot resume contained pipeline process.");
        return process;
    };

    Handle consumer_proc = spawn_child(consumer_program, consumer_arguments, data_read.value,
                                       consumer_log_write.value, consumer_log_write.value);
    Handle producer_proc = spawn_child(producer_program, producer_arguments, dev_null.value,
                                       data_write.value, producer_log_write.value);
    data_read = Handle{};
    data_write = Handle{};
    producer_log_write = Handle{};
    consumer_log_write = Handle{};
    dev_null = Handle{};

    PipelineProcessResult result;
    bool producer_done = false, consumer_done = false;
    const auto drain_log = [](const Handle& h, std::string& log) {
        char buffer[4096];
        for (int i = 0; i < 16; ++i) {
            DWORD available = 0, received = 0;
            if (!PeekNamedPipe(h.value, nullptr, 0, nullptr, &available, nullptr) || !available ||
                !ReadFile(h.value, buffer, std::min<DWORD>(available, sizeof(buffer)), &received,
                          nullptr))
                break;
            log.append(buffer, std::min<std::size_t>(received, 65536 - log.size()));
        }
    };
    const auto poll_proc = [](const Handle& proc, bool& done, ProcessResult& out) {
        if (done)
            return;
        const auto waited = WaitForSingleObject(proc.value, 0);
        if (waited == WAIT_OBJECT_0) {
            DWORD status = 0;
            if (!GetExitCodeProcess(proc.value, &status))
                fail(6, "render.process", "Cannot read pipeline process status.");
            out.status = status > 255 ? 128 : static_cast<int>(status);
            done = true;
        } else if (waited != WAIT_TIMEOUT) {
            fail(6, "render.process", "Cannot wait for pipeline process.");
        }
    };
    while (!producer_done || !consumer_done) {
        deadline.check();
        drain_log(producer_log_read, result.producer.log);
        drain_log(consumer_log_read, result.consumer.log);
        poll_proc(producer_proc, producer_done, result.producer);
        poll_proc(consumer_proc, consumer_done, result.consumer);
        if (!producer_done || !consumer_done)
            Sleep(10);
    }
    drain_log(producer_log_read, result.producer.log);
    drain_log(consumer_log_read, result.consumer.log);
    deadline.check();
    return result;
}

inline std::string read_bounded(const fs::path& path, std::size_t limit, int code)
{
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes &
         (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)))
        fail(code, "render.invalid_file", "Invalid render file: " + path_text(path.filename()));
    auto input = open_path(path, GENERIC_READ, FILE_SHARE_READ);
    FileIdentity identity;
    if (!identify(input, identity) || !regular(identity))
        fail(code, "render.invalid_file", "Invalid render file: " + path_text(path.filename()));
    const auto size = (static_cast<std::uint64_t>(identity.info.nFileSizeHigh) << 32) |
                      identity.info.nFileSizeLow;
    if (size > limit)
        fail(code, "render.invalid_file", "Oversized render file: " + path_text(path.filename()));
    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        DWORD count = 0;
        if (!ReadFile(input.value, bytes.data() + offset,
                      static_cast<DWORD>(std::min<std::size_t>(bytes.size() - offset, 1024 * 1024)),
                      &count, nullptr) ||
            !count)
            fail(code, "render.invalid_file", "Incomplete render file.");
        offset += count;
    }
    char extra;
    DWORD count = 0;
    FileIdentity after;
    if (!ReadFile(input.value, &extra, 1, &count, nullptr) || count || !identify(input, after) ||
        !same_file(identity, after))
        fail(code, "render.invalid_file", "Render file changed during read.");
    return bytes;
}

inline void write_all(HANDLE handle, std::string_view bytes, int code)
{
    while (!bytes.empty()) {
        DWORD count = 0;
        if (!WriteFile(handle, bytes.data(),
                       static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1024 * 1024)), &count,
                       nullptr) ||
            !count)
            fail(code, "render.write_failed", "Could not write render file.");
        bytes.remove_prefix(count);
    }
}

inline void write_private(const fs::path& path, std::string_view bytes)
{
    Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file)
        fail(6, "render.private_write", "Cannot create private render file.");
    write_all(file.value, bytes, 6);
}

inline void validate_component(const fs::path& component)
{
    const auto& text = component.native();
    if (text == L"." || text == L".." || text.empty() || text.find(L':') != std::wstring::npos ||
        text.back() == L'.' || text.back() == L' ')
        fail(5, "render.destination", "Output path contains an ambiguous Windows component.");
}

inline std::vector<Handle> open_parent(const fs::path& parent)
{
    std::vector<Handle> retained;
    auto current = parent.root_path();
    const auto retain = [&] {
        // Denying delete sharing pins every ancestor against rename/removal.
        auto handle = open_path(current, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE);
        FileIdentity identity;
        if (!identify(handle, identity) || !directory(identity))
            fail(5, "render.destination", "Output parent must exist without reparse components.");
        retained.push_back(std::move(handle));
    };
    retain();
    for (const auto& part : parent.relative_path()) {
        validate_component(part);
        current /= part;
        retain();
    }
    return retained;
}

inline std::optional<FileIdentity> inspect_destination(const fs::path& path)
{
    auto file = open_path(path, FILE_READ_ATTRIBUTES,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    if (!file) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND)
            return std::nullopt;
        fail(5, "render.destination", "Cannot inspect output destination.");
    }
    FileIdentity identity;
    if (!identify(file, identity) || !regular(identity) || identity.info.nNumberOfLinks != 1)
        fail(5, "render.destination", "Output must be a regular, non-aliased file.");
    return identity;
}

struct Destination {
    fs::path original_parent, path, temporary;
    std::vector<Handle> ancestors;
    std::optional<FileIdentity> existing;
    FileIdentity temporary_identity{};
    Handle staged;
    explicit Destination(const fs::path& requested)
    {
        const auto absolute = fs::absolute(requested);
        validate_component(absolute.filename());
        original_parent = absolute.parent_path();
        ancestors = open_parent(original_parent);
        path = final_path(ancestors.back()) / absolute.filename();
        existing = inspect_destination(path);
    }
    ~Destination()
    {
        if (staged && !temporary.empty()) {
            FILE_DISPOSITION_INFO remove{TRUE};
            SetFileInformationByHandle(staged.value, FileDispositionInfo, &remove, sizeof(remove));
        }
    }
    bool aliases(const fs::path& candidate) const
    {
        if (!existing)
            return false;
        auto file = open_path(candidate, FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, true);
        FileIdentity identity;
        return identify(file, identity) && same_inode(*existing, identity);
    }
    void reprove_parent() const
    {
        const auto current = open_parent(original_parent);
        if (current.size() != ancestors.size())
            fail(5, "render.destination", "Output parent changed during render.");
        for (std::size_t i = 0; i < current.size(); ++i) {
            FileIdentity before, after;
            if (!identify(ancestors[i], before) || !directory(before) ||
                !identify(current[i], after) || !directory(after) || !same_inode(before, after))
                fail(5, "render.destination", "Output parent changed during render.");
        }
        if (final_path(current.back()) != path.parent_path())
            fail(5, "render.destination", "Output parent path changed during render.");
    }
    void stage(std::string_view png, const Deadline& deadline)
    {
        reprove_parent();
        OwnerSecurity security(false);
        for (int i = 0; i < 64; ++i) {
            deadline.check();
            auto candidate = path.parent_path() / (L".noveltea-render-" + nonce());
            Handle file(CreateFileW(candidate.c_str(),
                                    GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE, FILE_SHARE_READ,
                                    &security.attributes, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (!file) {
                if (GetLastError() == ERROR_FILE_EXISTS || GetLastError() == ERROR_ALREADY_EXISTS)
                    continue;
                fail(5, "render.destination", "Cannot create exclusive sibling output.");
            }
            temporary = std::move(candidate);
            staged = std::move(file);
            write_all(staged.value, png, 5);
            if (!FlushFileBuffers(staged.value) || !identify(staged, temporary_identity) ||
                !regular(temporary_identity) || temporary_identity.info.nNumberOfLinks != 1)
                fail(5, "render.destination", "Cannot flush or identify temporary PNG.");
            return;
        }
        fail(5, "render.destination", "Cannot allocate exclusive sibling output.");
    }
    void publish(const Deadline& deadline)
    {
        reprove_parent();
        const auto target = inspect_destination(path);
        if (existing.has_value() != target.has_value() ||
            (existing && !same_file(*existing, *target)))
            fail(5, "render.destination", "Output destination changed during render.");
        FileIdentity current;
        if (!identify(staged, current) || !same_file(current, temporary_identity))
            fail(5, "render.destination", "Temporary PNG changed during render.");
        deadline.check();
        // Rename the retained sibling handle, not a path that could be exchanged.
        // ReplaceIfExists=false is the atomic no-clobber case.
        const auto& name = path.native();
        const auto bytes = name.size() * sizeof(wchar_t);
        std::vector<BYTE> buffer(sizeof(FILE_RENAME_INFO) + bytes);
        auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
        rename->ReplaceIfExists = existing.has_value();
        rename->RootDirectory = nullptr;
        rename->FileNameLength = static_cast<DWORD>(bytes);
        std::memcpy(rename->FileName, name.data(), bytes);
        if (!SetFileInformationByHandle(staged.value, FileRenameInfo, rename,
                                        static_cast<DWORD>(buffer.size())))
            fail(5, "render.destination", "Atomic PNG publication failed.");
        temporary.clear();
        staged = Handle{};
    }
};

// A folder that appears complete or not at all. It may replace an empty folder or one that carries
// the marker. The earlier folder is only moved aside once the finished one is ready.
struct DirectoryDestination {
    // leftover names an earlier folder that was replaced but could not be deleted.
    fs::path original_parent, path, temporary, leftover;
    FolderMarker marker;
    bool replace = false;
    std::vector<Handle> ancestors;
    std::optional<FileIdentity> existing;
    DirectoryDestination(const fs::path& requested, FolderMarker expected)
        : marker(std::move(expected))
    {
        auto absolute = fs::absolute(requested);
        if (!absolute.has_filename())
            absolute = absolute.parent_path();
        validate_component(absolute.filename());
        original_parent = absolute.parent_path();
        ancestors = open_parent(original_parent);
        path = final_path(ancestors.back()) / absolute.filename();
        existing = inspect();
        std::error_code error;
        replace = existing && !fs::is_empty(path, error);
        if (error || (replace && !recognized()))
            fail(5, "render.destination",
                 "Output folder must be missing, empty or an earlier result.");
    }
    ~DirectoryDestination()
    {
        std::error_code ignored;
        if (!temporary.empty())
            fs::remove_all(temporary, ignored);
    }
    std::optional<FileIdentity> inspect() const
    {
        const auto folder = open_path(path, FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
        if (!folder) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND)
                return std::nullopt;
            fail(5, "render.destination", "Cannot inspect output destination.");
        }
        FileIdentity identity;
        if (!identify(folder, identity) || !directory(identity))
            fail(5, "render.destination", "Output folder is a file or a link.");
        return identity;
    }
    bool recognized() const
    {
        try {
            return marker.accepts(read_bounded(path / marker.file, folder_marker_limit, 5));
        } catch (const Failure&) {
            return false;
        }
    }
    bool aliases(const fs::path& candidate) const
    {
        if (!existing)
            return false;
        const auto file = open_path(candidate, FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, true);
        FileIdentity identity;
        return identify(file, identity) && same_inode(*existing, identity);
    }
    void add(const std::string& file, std::string_view bytes)
    {
        add_stream(file, [&](const auto& write) { write(bytes); });
    }
    void ensure_staged()
    {
        if (!temporary.empty())
            return;
        OwnerSecurity security(true);
        auto candidate = path.parent_path() / (L".noveltea-render-" + nonce());
        if (!CreateDirectoryW(candidate.c_str(), &security.attributes))
            fail(5, "render.destination", "Cannot create exclusive sibling output.");
        temporary = std::move(candidate);
    }
    void add_in_subdir(const std::vector<std::string>& dirs, const std::string& file,
                       std::string_view bytes)
    {
        ensure_staged();
        fs::path dir = temporary;
        for (const auto& segment : dirs) {
            if (segment.empty() || segment == "." || segment == ".." ||
                segment.find_first_of("/\\") != std::string::npos)
                fail(5, "render.destination", "Invalid output subdirectory name.");
            dir /= native_path_from_utf8(segment);
            OwnerSecurity security(true);
            if (!CreateDirectoryW(dir.c_str(), &security.attributes) &&
                GetLastError() != ERROR_ALREADY_EXISTS)
                fail(5, "render.destination", "Cannot create output subdirectory.");
            const DWORD attrs = GetFileAttributesW(dir.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
                (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                fail(5, "render.destination", "Invalid output subdirectory.");
        }
        Handle output(CreateFileW((dir / native_path_from_utf8(file)).c_str(), GENERIC_WRITE, 0,
                                  nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!output)
            fail(5, "render.destination", "Cannot create output file.");
        write_all(output.value, bytes, 5);
        if (!FlushFileBuffers(output.value))
            fail(5, "render.destination", "Cannot flush output file.");
    }
    template <class Produce>
    void add_stream(const std::string& file, Produce produce)
    {
        ensure_staged();
        Handle output(CreateFileW((temporary / file).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!output)
            fail(5, "render.destination", "Cannot create output file.");
        produce([&](std::string_view chunk) { write_all(output.value, chunk, 5); });
        // The earlier folder is deleted after the swap, so the new one must be on disk.
        if (!FlushFileBuffers(output.value))
            fail(5, "render.destination", "Cannot flush output file.");
    }
    void publish(const Deadline& deadline)
    {
        // The retained ancestor handles already pin the parent.
        const auto target = inspect();
        if (replace && (!target || !same_inode(*existing, *target) || !recognized()))
            fail(5, "render.destination", "Output folder changed during render.");
        deadline.check();
        if (!replace) {
            // Windows cannot rename over a folder, but RemoveDirectory only succeeds on an
            // empty one.
            if (target && !RemoveDirectoryW(path.c_str()))
                fail(5, "render.destination",
                     "Output folder must be missing, empty or an earlier result.");
            if (!MoveFileExW(temporary.c_str(), path.c_str(), 0)) {
                if (target)
                    CreateDirectoryW(path.c_str(), nullptr);
                fail(5, "render.destination", "Atomic folder publication failed.");
            }
            temporary.clear();
            return;
        }
        // Windows cannot exchange two folders, so move the earlier one aside and restore it if
        // the finished one cannot take its place.
        const auto earlier = path.parent_path() / (L".noveltea-render-" + nonce());
        if (!MoveFileExW(path.c_str(), earlier.c_str(), 0))
            fail(5, "render.destination", "Cannot replace the output folder. Is it in use?");
        if (!MoveFileExW(temporary.c_str(), path.c_str(), 0)) {
            if (!MoveFileExW(earlier.c_str(), path.c_str(), 0))
                fail(5, "render.destination",
                     "Folder replacement failed. The earlier folder is now " + path_text(earlier));
            fail(5, "render.destination", "Atomic folder publication failed.");
        }
        temporary.clear();
        std::error_code error;
        fs::remove_all(earlier, error);
        if (error)
            leftover = earlier;
    }
};

inline fs::path executable_path()
{
    std::wstring path(32768, L'\0');
    const auto count = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!count || count >= path.size())
        fail(6, "render.process", "Cannot locate CLI executable.");
    path.resize(count);
    return fs::path(path);
}

inline std::optional<fs::path> worker_path()
{
    const auto size = GetEnvironmentVariableW(L"NOVELTEA_ENGINE_WORKER", nullptr, 0);
    std::wstring selected(size, L'\0');
    if (size) {
        const auto count =
            GetEnvironmentVariableW(L"NOVELTEA_ENGINE_WORKER", selected.data(), size);
        if (!count || count >= size)
            return std::nullopt;
        selected.resize(count);
    }
    auto path = selected.empty() ? executable_path().parent_path() / L"noveltea-engine-worker.exe"
                                 : fs::absolute(fs::path(selected));
    std::error_code error;
    if (!fs::is_regular_file(path, error))
        return std::nullopt;
    auto resolved = fs::canonical(path, error);
    if (error)
        return std::nullopt;
    return resolved;
}

} // namespace noveltea::cli::render_transport
