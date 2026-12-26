#pragma once
#ifndef NOVELTEA_CORE_PLAYER_PROFILE_HPP
#define NOVELTEA_CORE_PLAYER_PROFILE_HPP

#include "noveltea/core/layout_contracts.hpp"

#include <map>
#include <set>
#include <vector>

namespace noveltea::core {

using ProfileGeneration = std::uint64_t;

struct PlayerProfileRegistry {
    PlayerProfileId active;
    std::map<PlayerProfileId, std::string> profiles;
    bool operator==(const PlayerProfileRegistry&) const = default;
};

enum class UnlockKind {
    Cg,
    Music,
    Ending,
    Achievement,
    Custom
};

struct UnlockDefinition {
    UnlockKind kind;
    std::optional<MessageRef> title;
    std::optional<MessageRef> description;
    std::optional<AssetId> asset;
};

struct ProfilePropertyDefinition {
    LayoutStateShape shape;
    PersistableValue default_value;
};

struct ProfileDeclarations {
    std::map<UnlockId, UnlockDefinition> unlocks;
    std::map<ProfilePropertyId, ProfilePropertyDefinition> properties;
    bool allow_multiple = true;
};

struct SeenDialogueLine {
    DialogueId record_id;
    DialogueSegmentId segment_id;
    auto operator<=>(const SeenDialogueLine&) const = default;
};
struct SeenDialogueChoice {
    DialogueId record_id;
    DialogueEdgeId edge_id;
    auto operator<=>(const SeenDialogueChoice&) const = default;
};
struct SeenSceneText {
    SceneId record_id;
    SceneStepId step_id;
    auto operator<=>(const SeenSceneText&) const = default;
};
struct SeenSceneChoice {
    SceneId record_id;
    SceneStepId step_id;
    SceneChoiceOptionId option_id;
    auto operator<=>(const SeenSceneChoice&) const = default;
};
struct SeenExplicitKey {
    std::variant<DialogueId, SceneId> record_id;
    std::string key;
    auto operator<=>(const SeenExplicitKey&) const = default;
};
// Tracks completed cinematic viewing per logical Video Asset so locale variants
// share viewing history across the active Player Profile.
struct SeenVideoAsset {
    AssetId asset_id;
    auto operator<=>(const SeenVideoAsset&) const = default;
};
using SeenContentId = std::variant<SeenDialogueLine, SeenDialogueChoice, SeenSceneText,
                                   SeenSceneChoice, SeenExplicitKey, SeenVideoAsset>;

struct ProfileStateSeed {
    std::vector<UnlockId> unlocks;
    std::map<ProfilePropertyId, PersistableValue> properties;
    std::vector<SeenContentId> seen;
};

[[nodiscard]] std::optional<SeenContentId>
resolve_seen_content_id(SeenContentId authored, bool never,
                        std::optional<std::string_view> explicit_key);

class PlayerProfileState {
public:
    [[nodiscard]] static PlayerProfileState defaults(const ProfileDeclarations& declarations);
    // A persisted snapshot is reconciled with current declarations, not with a Save Contract.
    [[nodiscard]] static Result<PlayerProfileState, Diagnostics>
    reconcile(const ProfileDeclarations& declarations, std::set<SeenContentId> seen,
              std::set<UnlockId> unlocked,
              std::map<ProfilePropertyId, PersistableValue> properties);

    void credit_seen(SeenContentId);
    [[nodiscard]] Result<void, Diagnostics> unlock(const ProfileDeclarations&, const UnlockId&);
    [[nodiscard]] Result<void, Diagnostics>
    set_property(const ProfileDeclarations&, const ProfilePropertyId&, PersistableValue);
    [[nodiscard]] Result<void, Diagnostics> clear_property(const ProfileDeclarations&,
                                                           const ProfilePropertyId&);

    [[nodiscard]] const auto& seen() const noexcept { return m_seen; }
    [[nodiscard]] const auto& unlocked() const noexcept { return m_unlocked; }
    [[nodiscard]] const auto& properties() const noexcept { return m_properties; }
    bool operator==(const PlayerProfileState&) const = default;

private:
    std::set<SeenContentId> m_seen;
    std::set<UnlockId> m_unlocked;
    std::map<ProfilePropertyId, PersistableValue> m_properties;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_PLAYER_PROFILE_HPP
