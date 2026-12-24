#include "noveltea/core/player_profile_storage.hpp"
#include "noveltea/core/path_utf8.hpp"

#include <array>
#include <fstream>
#include <limits>

namespace noveltea::core {
namespace {
template<class T>
Result<T, Diagnostics> io_error(std::string operation, const std::filesystem::path& path,
                                std::string message)
{
    return Result<T, Diagnostics>::failure({Diagnostic{.code = "player_profile." + operation,
                                                       .message = std::move(message),
                                                       .source_path = path_to_utf8(path)}});
}
} // namespace

Result<std::optional<std::string>, Diagnostics>
MemoryPlayerProfileStorage::read(const ProfileStorageFile& file) const
{
    auto found = m_documents.find(file);
    return Result<std::optional<std::string>, Diagnostics>::success(
        found == m_documents.end() ? std::nullopt : std::optional(found->second));
}

Result<void, Diagnostics> MemoryPlayerProfileStorage::write(const ProfileStorageFile& file,
                                                            std::string_view bytes)
{
    m_documents.insert_or_assign(file, std::string(bytes));
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> MemoryPlayerProfileStorage::backup(const ProfileStorageFile& file)
{
    auto found = m_documents.find(file);
    if (found == m_documents.end())
        return io_error<void>("backup_failed", {}, "Profile document does not exist.");
    m_backups.emplace_back(file, found->second);
    return Result<void, Diagnostics>::success();
}

Result<std::set<PlayerProfileId>, Diagnostics> MemoryPlayerProfileStorage::directories() const
{
    std::set<PlayerProfileId> ids;
    for (const auto& [file, bytes] : m_documents)
        if (const auto* profile = std::get_if<ProfileDataFile>(&file))
            ids.insert(profile->profile);
    for (const auto& [id, slots] : m_saves)
        ids.insert(id);
    return Result<std::set<PlayerProfileId>, Diagnostics>::success(std::move(ids));
}

Result<void, Diagnostics> MemoryPlayerProfileStorage::remove_profile(const PlayerProfileId& id)
{
    m_documents.erase(ProfileDataFile{id, ProfileFileKind::Progression});
    m_documents.erase(ProfileDataFile{id, ProfileFileKind::Settings});
    std::erase_if(m_backups, [&](const auto& backup) {
        const auto* profile = std::get_if<ProfileDataFile>(&backup.first);
        return profile && profile->profile == id;
    });
    m_saves.erase(id);
    return Result<void, Diagnostics>::success();
}

TypedSaveSlotStore& MemoryPlayerProfileStorage::save_slots(const PlayerProfileId& id)
{
    return m_saves.try_emplace(id).first->second;
}

std::filesystem::path FilesystemPlayerProfileStorage::profile_path(const PlayerProfileId& id) const
{
    return m_root / "profiles" / id.text();
}

std::filesystem::path FilesystemPlayerProfileStorage::path(const ProfileStorageFile& file) const
{
    if (const auto* data = std::get_if<ProfileDataFile>(&file))
        return profile_path(data->profile) /
               (data->kind == ProfileFileKind::Progression ? "profile.json" : "settings.json");
    return m_root / "profiles.json";
}

void FilesystemPlayerProfileStorage::notify_write() const
{
    if (m_on_write)
        m_on_write();
}

Result<std::optional<std::string>, Diagnostics>
FilesystemPlayerProfileStorage::read(const ProfileStorageFile& file) const
{
    const auto source = path(file);
    std::error_code error;
    const bool exists = std::filesystem::exists(source, error);
    if (error)
        return io_error<std::optional<std::string>>("read_failed", source, error.message());
    if (!exists)
        return Result<std::optional<std::string>, Diagnostics>::success(std::nullopt);
    if (!std::filesystem::is_regular_file(source, error) || error)
        return io_error<std::optional<std::string>>("read_failed", source,
                                                    "Expected a regular profile document.");
    std::ifstream stream(source, std::ios::binary);
    if (!stream)
        return io_error<std::optional<std::string>>("read_failed", source,
                                                    "Could not open profile document.");
    std::string bytes;
    std::array<char, 8192> chunk;
    while (stream.read(chunk.data(), static_cast<std::streamsize>(chunk.size())) || stream.gcount())
        bytes.append(chunk.data(), static_cast<std::size_t>(stream.gcount()));
    if (stream.bad() || !stream.eof())
        return io_error<std::optional<std::string>>("read_failed", source,
                                                    "Could not read complete profile document.");
    return Result<std::optional<std::string>, Diagnostics>::success(std::move(bytes));
}

Result<void, Diagnostics> FilesystemPlayerProfileStorage::write(const ProfileStorageFile& file,
                                                                std::string_view bytes)
{
    const auto destination = path(file);
    if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
        return io_error<void>("write_failed", destination, "Profile document is too large.");
    std::error_code error;
    std::filesystem::create_directories(destination.parent_path(), error);
    if (error)
        return io_error<void>("write_failed", destination, error.message());
    auto temporary = destination;
    temporary += ".tmp";
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (stream) {
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        stream.close();
    }
    if (!stream) {
        std::filesystem::remove(temporary, error);
        return io_error<void>("write_failed", destination,
                              "Could not write complete profile document.");
    }
    std::filesystem::rename(temporary, destination, error);
    if (error) {
        auto message = error.message();
        std::filesystem::remove(temporary, error);
        return io_error<void>("atomic_replace_failed", destination, std::move(message));
    }
    notify_write();
    return Result<void, Diagnostics>::success();
}

Result<void, Diagnostics> FilesystemPlayerProfileStorage::backup(const ProfileStorageFile& file)
{
    const auto source = path(file);
    std::error_code error;
    auto destination = source;
    destination += ".bak";
    for (std::uint64_t suffix = 1; std::filesystem::exists(destination, error) && !error;
         ++suffix) {
        destination = source;
        destination += ".bak-" + std::to_string(suffix);
    }
    if (error || !std::filesystem::copy_file(source, destination, error))
        return io_error<void>("backup_failed", source,
                              "Could not preserve original profile document: " + error.message());
    notify_write();
    return Result<void, Diagnostics>::success();
}

Result<std::set<PlayerProfileId>, Diagnostics> FilesystemPlayerProfileStorage::directories() const
{
    std::set<PlayerProfileId> ids;
    const auto root = m_root / "profiles";
    std::error_code error;
    if (!std::filesystem::exists(root, error) && !error)
        return Result<std::set<PlayerProfileId>, Diagnostics>::success(std::move(ids));
    std::filesystem::directory_iterator iterator(root, error), end;
    for (; !error && iterator != end; iterator.increment(error)) {
        const auto status = iterator->symlink_status(error);
        if (error)
            break;
        if (!std::filesystem::is_directory(status))
            continue;
        auto id = PlayerProfileId::create(path_to_utf8(iterator->path().filename()));
        if (id)
            ids.insert(std::move(id).value());
    }
    if (error)
        return io_error<std::set<PlayerProfileId>>("scan_failed", root, error.message());
    return Result<std::set<PlayerProfileId>, Diagnostics>::success(std::move(ids));
}

Result<void, Diagnostics> FilesystemPlayerProfileStorage::remove_profile(const PlayerProfileId& id)
{
    const auto directory = profile_path(id);
    std::error_code error;
    std::filesystem::remove_all(directory, error);
    if (error)
        return io_error<void>("delete_failed", directory, error.message());
    m_saves.erase(id);
    notify_write();
    return Result<void, Diagnostics>::success();
}

TypedSaveSlotStore& FilesystemPlayerProfileStorage::save_slots(const PlayerProfileId& id)
{
    return m_saves.try_emplace(id, profile_path(id) / "saves", m_on_write).first->second;
}
} // namespace noveltea::core
