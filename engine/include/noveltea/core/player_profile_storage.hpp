#pragma once
#ifndef NOVELTEA_CORE_PLAYER_PROFILE_STORAGE_HPP
#define NOVELTEA_CORE_PLAYER_PROFILE_STORAGE_HPP

#include "noveltea/core/player_profile.hpp"
#include "noveltea/core/typed_save_slot_store.hpp"

#include <functional>

namespace noveltea::core {

struct ProfileRegistryFile {
    auto operator<=>(const ProfileRegistryFile&) const = default;
};
enum class ProfileFileKind {
    Progression,
    Settings
};
struct ProfileDataFile {
    PlayerProfileId profile;
    ProfileFileKind kind;
    auto operator<=>(const ProfileDataFile&) const = default;
};
using ProfileStorageFile = std::variant<ProfileRegistryFile, ProfileDataFile>;

// Both stores expose the same physical text-codec boundary. Missing files are distinct from
// unreadable files, and successful writes replace an entire document.
class PlayerProfileStorage {
public:
    virtual ~PlayerProfileStorage() = default;
    [[nodiscard]] virtual Result<std::optional<std::string>, Diagnostics>
    read(const ProfileStorageFile&) const = 0;
    [[nodiscard]] virtual Result<void, Diagnostics> write(const ProfileStorageFile&,
                                                          std::string_view) = 0;
    [[nodiscard]] virtual Result<void, Diagnostics> backup(const ProfileStorageFile&) = 0;
    [[nodiscard]] virtual Result<std::set<PlayerProfileId>, Diagnostics> directories() const = 0;
    [[nodiscard]] virtual Result<void, Diagnostics> remove_profile(const PlayerProfileId&) = 0;
    [[nodiscard]] virtual TypedSaveSlotStore& save_slots(const PlayerProfileId&) = 0;
};

class MemoryPlayerProfileStorage : public PlayerProfileStorage {
public:
    [[nodiscard]] Result<std::optional<std::string>, Diagnostics>
    read(const ProfileStorageFile&) const override;
    [[nodiscard]] Result<void, Diagnostics> write(const ProfileStorageFile&,
                                                  std::string_view) override;
    [[nodiscard]] Result<void, Diagnostics> backup(const ProfileStorageFile&) override;
    [[nodiscard]] Result<std::set<PlayerProfileId>, Diagnostics> directories() const override;
    [[nodiscard]] Result<void, Diagnostics> remove_profile(const PlayerProfileId&) override;
    [[nodiscard]] TypedSaveSlotStore& save_slots(const PlayerProfileId&) override;

private:
    std::map<ProfileStorageFile, std::string> m_documents;
    std::vector<std::pair<ProfileStorageFile, std::string>> m_backups;
    std::map<PlayerProfileId, TypedMemorySaveSlotStore> m_saves;
};

class FilesystemPlayerProfileStorage final : public PlayerProfileStorage {
public:
    explicit FilesystemPlayerProfileStorage(std::filesystem::path root,
                                            std::function<void()> on_write = {})
        : m_root(std::move(root)), m_on_write(std::move(on_write))
    {
    }
    [[nodiscard]] Result<std::optional<std::string>, Diagnostics>
    read(const ProfileStorageFile&) const override;
    [[nodiscard]] Result<void, Diagnostics> write(const ProfileStorageFile&,
                                                  std::string_view) override;
    [[nodiscard]] Result<void, Diagnostics> backup(const ProfileStorageFile&) override;
    [[nodiscard]] Result<std::set<PlayerProfileId>, Diagnostics> directories() const override;
    [[nodiscard]] Result<void, Diagnostics> remove_profile(const PlayerProfileId&) override;
    [[nodiscard]] TypedSaveSlotStore& save_slots(const PlayerProfileId&) override;

private:
    [[nodiscard]] std::filesystem::path path(const ProfileStorageFile&) const;
    [[nodiscard]] std::filesystem::path profile_path(const PlayerProfileId&) const;
    void notify_write() const;
    std::filesystem::path m_root;
    std::function<void()> m_on_write;
    std::map<PlayerProfileId, TypedFilesystemSaveSlotStore> m_saves;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PLAYER_PROFILE_STORAGE_HPP
