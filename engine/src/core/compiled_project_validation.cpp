#include "compiled_project_validation.hpp"
#include "noveltea/core/video_motion_markers.hpp"

#include "noveltea/core/audio_spatial_source.hpp"
#include "noveltea/core/character_automatic_motion.hpp"
#include "noveltea/core/data_asset.hpp"
#include "noveltea/core/displayed_text.hpp"
#include "noveltea/core/flow.hpp"
#include "noveltea/core/presentation_contracts.hpp"
#include "noveltea/core/rich_text.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_motion.hpp"
#include "noveltea/core/typography.hpp"
#include "noveltea/render/material.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace noveltea::core::compiled::detail {
namespace {

bool valid_message_argument_name(std::string_view value) noexcept
{
    if (value.empty() || !((value.front() >= 'A' && value.front() <= 'Z') ||
                           (value.front() >= 'a' && value.front() <= 'z') || value.front() == '_'))
        return false;
    return std::all_of(value.begin() + 1, value.end(), [](char ch) {
        return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
               ch == '_' || ch == '-';
    });
}

std::unordered_set<std::string> message_placeholders(std::string_view value)
{
    std::unordered_set<std::string> result;
    for (std::size_t index = 0; index < value.size(); ++index) {
        if (value[index] != '{')
            continue;
        if (index + 1 < value.size() && value[index + 1] == '{') {
            ++index;
            continue;
        }
        const auto close = value.find('}', index + 1);
        if (close == std::string_view::npos)
            continue;
        const auto name = value.substr(index + 1, close - index - 1);
        if (valid_message_argument_name(name))
            result.emplace(name);
        index = close;
    }
    return result;
}

class Validator {
public:
    explicit Validator(const CompiledProjectInput& input) : m_input(input)
    {
#define INDEX(member, id_expression)                                                               \
    for (std::size_t index = 0; index < input.member.size(); ++index)                              \
    m_##member.emplace(id_expression, index)
        for (std::size_t index = 0; index < input.properties.size(); ++index) {
            if (!input.properties[index].exact_owner())
                m_properties.emplace(input.properties[index].id(), index);
        }
        INDEX(traits, input.traits[index].id);
        INDEX(assets, input.assets[index].id);
        INDEX(animations, input.animations[index].id);
        INDEX(layouts, input.layouts[index].id);
        INDEX(material_interfaces, input.material_interfaces[index].id);
        INDEX(scripts, input.scripts[index].id);
        INDEX(characters, input.characters[index].identity.id);
        INDEX(rooms, input.rooms[index].identity.id);
        INDEX(interactables, input.interactables[index].identity.id);
        INDEX(interactable_instances, input.interactable_instances[index].id);
        INDEX(verbs, input.verbs[index].identity.id);
        INDEX(interactions, input.interactions[index].identity.id);
        INDEX(scenes, input.scenes[index].identity.id);
        INDEX(dialogues, input.dialogues[index].identity.id);
        INDEX(maps, input.maps[index].identity.id);
#undef INDEX
    }

    Diagnostics run(std::set<MessageId>* active_text_messages,
                    std::set<AssetId>* literal_text_icons)
    {
        validate_localization();
        validate_profiles();
        auto actions = build_input_action_catalog(m_input.input_actions);
        if (!actions)
            append_diagnostics(m_diagnostics, std::move(actions).error());
        validate_typography();
        validate_traits();
        validate_root_and_resources();
        validate_definitions();
        validate_spatial_references();
        if (active_text_messages)
            active_text_messages->insert(m_validated_active_text_messages.begin(),
                                         m_validated_active_text_messages.end());
        if (literal_text_icons)
            *literal_text_icons = std::move(m_literal_text_icons);
        return std::move(m_diagnostics);
    }

private:
    void validate_profiles()
    {
        for (const auto& [id, unlock] : m_input.profile_declarations.unlocks) {
            const auto path = "/unlocks/" + id.text();
            for (const auto& [name, message] :
                 {std::pair{"title", unlock.title}, std::pair{"description", unlock.description}}) {
                if (message && !m_message_ids.contains(message->id))
                    error("compiled_project.unresolved_message",
                          "Unlock Message is absent from the source locale catalog.",
                          path + "/" + name);
            }
            if (unlock.asset && !m_assets.contains(*unlock.asset))
                error("compiled_project.unresolved_asset", "Unlock Asset does not exist.",
                      path + "/asset");
        }
        for (const auto& [id, property] : m_input.profile_declarations.properties) {
            if (!layout_state_shape_valid(property.shape) ||
                !persistable_value_matches(property.shape, property.default_value))
                error("player_profile.invalid_property",
                      "Profile Property requires a valid State Shape and matching default.",
                      "/profileProperties/" + id.text());
        }
    }

    void validate_speech_blip(const SpeechBlipConfig& blip, const std::string& path,
                              const std::string& code)
    {
        require(m_assets, blip.asset, "asset", path + "/asset");
        const auto* resource = asset(blip.asset);
        if (resource && resource->kind != AssetKind::Audio)
            error(code, "Speech blip requires an audio Asset.", path + "/asset");
        if (!std::isfinite(blip.gain) || blip.gain < 0.0 || blip.gain > 1.0)
            error(code, "Speech blip gain must be a finite number in [0, 1].", path + "/gain");
        if (blip.cadence_graphemes < 1 || blip.cadence_graphemes > 64)
            error(code, "Speech blip cadence must be an integer in [1, 64].",
                  path + "/cadenceGraphemes");
        if (blip.min_interval_ms > 5000)
            error(code, "Speech blip minimum interval must be in [0, 5000] ms.",
                  path + "/minIntervalMs");
        if (!std::isfinite(blip.pitch_jitter) || blip.pitch_jitter < 0.0 || blip.pitch_jitter > 0.5)
            error(code, "Speech blip pitch jitter must be a finite number in [0, 0.5].",
                  path + "/pitchJitter");
    }

    void validate_typography()
    {
        const auto& typography = m_input.typography;
        const auto family = [&](const FontFamilyId& id, const std::string& path) {
            if (id.text() != "sys" && !typography.font_families.contains(id))
                error("typography.unknown_family", "Unknown Font Family: " + id.text(), path);
        };
        const auto face = [&](const AssetId& id, const std::string& path) {
            require(m_assets, id, "font asset", path);
            if (const auto* value = asset(id); value && value->kind != AssetKind::Font)
                error("typography.invalid_face", "Font Family faces must reference font Assets.",
                      path);
        };
        if (typography.default_font_family)
            family(*typography.default_font_family, "/typography/defaultFontFamily");
        for (std::size_t i = 0; i < typography.fallback_font_stack.size(); ++i)
            family(typography.fallback_font_stack[i],
                   "/typography/fallbackFontStack/" + std::to_string(i));
        for (std::size_t index = 0; index < m_input.localization.locales.size(); ++index) {
            const auto& stack = m_input.localization.locales[index].font_stack;
            for (std::size_t i = 0; i < stack.size(); ++i)
                family(stack[i], "/localization/locales/" + std::to_string(index) + "/fontStack/" +
                                     std::to_string(i));
        }
        for (const auto& [id, definition] : typography.font_families) {
            const auto path = "/typography/fontFamilies/" + id.text();
            if (id.text() == "sys")
                error("typography.reserved_family", "The sys Font Family is engine-owned.", path);
            face(definition.regular, path + "/regular");
            if (definition.bold)
                face(*definition.bold, path + "/bold");
            if (definition.italic)
                face(*definition.italic, path + "/italic");
            if (definition.bold_italic)
                face(*definition.bold_italic, path + "/boldItalic");
        }
        if (typography.default_style && !typography.styles.contains(*typography.default_style))
            error("typography.unknown_style", "Unknown default Text Style.",
                  "/typography/defaultStyle");
        for (const auto& [id, style] : typography.styles) {
            const auto path = "/typography/styles/" + id.text();
            if (style.fields.font_family)
                family(*style.fields.font_family, path + "/fontFamily");
            for (const auto& [locale, overrides] : style.locale_overrides) {
                const auto locale_path = path + "/localeOverrides/" + locale;
                if (std::ranges::none_of(m_input.localization.locales,
                                         [&](const auto& entry) { return entry.locale == locale; }))
                    error("typography.unknown_locale", "Unknown locale: " + locale, locale_path);
                if (overrides.font_family)
                    family(*overrides.font_family, locale_path + "/fontFamily");
                if (overrides.size_scale &&
                    (!std::isfinite(*overrides.size_scale) || *overrides.size_scale <= 0))
                    error("typography.invalid_size_scale",
                          "Size scale must be positive and finite.", locale_path + "/sizeScale");
                if (overrides.line_height &&
                    (!std::isfinite(*overrides.line_height) || *overrides.line_height <= 0))
                    error("typography.invalid_line_height",
                          "Line height must be positive and finite.", locale_path + "/lineHeight");
                if (overrides.letter_spacing && !std::isfinite(*overrides.letter_spacing))
                    error("typography.invalid_spacing", "Letter spacing must be finite.",
                          locale_path + "/letterSpacing");
            }
            for (const auto& [tag, value] : style.fields.open_type_features) {
                (void)value;
                if (tag.size() != 4 ||
                    std::ranges::any_of(tag, [](char ch) { return ch < 0x20 || ch > 0x7e; }))
                    error("typography.invalid_feature", "OpenType tags must have four ASCII bytes.",
                          path + "/openTypeFeatures");
            }
            if (style.fields.material) {
                const auto& application = *style.fields.material;
                const auto* material = material_interface(application.material);
                if (!material || material->role != MaterialRole::ActiveText)
                    error("typography.invalid_material",
                          "Text Style requires an active-text Material.", path + "/material");
                std::set<std::string> names;
                for (const auto& parameter : application.parameters) {
                    const auto parameter_path = path + "/material/parameters/" + parameter.name;
                    if (!names.insert(parameter.name).second)
                        error("typography.duplicate_parameter", "Duplicate Text Style parameter.",
                              parameter_path);
                    if (material) {
                        const auto declaration =
                            std::ranges::find(material->parameters, parameter.name,
                                              &MaterialParameterDeclaration::name);
                        if (declaration == material->parameters.end() ||
                            declaration->renderer_binding || declaration->type != parameter.type)
                            error("typography.invalid_parameter",
                                  "Text Style parameter must match a non-renderer-bound uniform.",
                                  parameter_path);
                    }
                    if (const auto* literal =
                            std::get_if<MaterialApplicationLiteralSource>(&parameter.source);
                        !literal || !material_value_matches(parameter.type, literal->value))
                        error("typography.invalid_parameter_value",
                              "Text Style parameters require matching literal values.",
                              parameter_path);
                }
                for (const auto& texture : application.textures) {
                    const auto texture_path = path + "/material/textures/" + texture.name;
                    require(m_assets, texture.source, "asset", texture_path);
                    const auto* source = asset(texture.source);
                    if (texture.name == "s_textAtlas" ||
                        (source && source->kind != AssetKind::Image))
                        error("typography.invalid_texture",
                              "Text Style texture must use an image Asset and not the text atlas.",
                              texture_path);
                }
            }
            if (style.fields.speech_blip)
                validate_speech_blip(*style.fields.speech_blip, path + "/speechBlip",
                                     "typography.invalid_speech_blip");
            // Resolve every style even when no current Message selects it.
            const auto report = [&](const Result<ResolvedTypography, Diagnostics>& result) {
                if (!result)
                    for (const auto& diagnostic : result.error())
                        error(diagnostic.code, diagnostic.message, path);
            };
            if (m_input.localization.locales.empty()) {
                report(resolve_typography(typography, m_input.localization, {}, id));
            } else {
                for (const auto& locale : m_input.localization.locales)
                    report(resolve_typography(typography, m_input.localization, locale.locale, id));
            }
        }
    }

    enum class CommandResultKind : std::uint8_t {
        Room,
        Character,
        Interactable,
    };
    using CommandResultKinds = std::unordered_map<CommandResultBindingId, CommandResultKind>;

    static std::string_view command_result_kind_name(CommandResultKind kind) noexcept
    {
        switch (kind) {
        case CommandResultKind::Room:
            return "Room";
        case CommandResultKind::Character:
            return "Character";
        case CommandResultKind::Interactable:
            return "Interactable";
        }
        return "Gameplay Instance";
    }

    void validate_audio_spatial_binding(const AudioSpatialBinding& binding, AudioPurpose purpose,
                                        double pan, const std::string& path)
    {
        if (!valid_audio_spatial_binding(binding, purpose, pan))
            error("compiled_project.invalid_audio_policy",
                  "Audio Spatial Binding settings are out of range or do not apply to this mode, "
                  "pan or purpose.",
                  path);
        const auto missing = unresolved_audio_spatial_member(
            binding.target, m_input.spatial.get(), [&](const RoomId& id) -> const RoomDefinition* {
                const auto found = m_rooms.find(id);
                return found == m_rooms.end() ? nullptr : &m_input.rooms[found->second];
            });
        if (missing)
            error("compiled_project.unresolved_nested_reference",
                  "Audio Spatial Binding target is missing or private.",
                  path + std::string(*missing));
        if (const auto* actor =
                std::get_if<CharacterPresentationAudioSpatialBinding>(&binding.target))
            if (const auto* character = std::get_if<CharacterActorKey>(&actor->actor))
                require(m_characters, character->character, "character", path + "/actor/character");
    }

    template<class Id>
    void require(const std::unordered_map<Id, std::size_t>& index, const Id& id,
                 std::string_view kind, std::string path)
    {
        if (!index.contains(id))
            error("compiled_project.unresolved_reference",
                  "Unresolved " + std::string(kind) + " reference '" + id.text() + "'.",
                  std::move(path));
    }

    void error(std::string code, std::string message, std::string path)
    {
        m_diagnostics.push_back(Diagnostic{.code = std::move(code),
                                           .message = std::move(message),
                                           .severity = ErrorSeverity::Error,
                                           .json_pointer = std::move(path)});
    }

    void validate_audio_filter(const AudioFilterMutation& filter, const std::string& path)
    {
        bool valid = filter.fade_ms <= max_audio_filter_fade_ms &&
                     (!filter.kind || *filter.kind <= AudioFilterKind::Reverb) &&
                     (!filter.params ||
                      (filter.kind && valid_audio_filter_parameters(*filter.kind, *filter.params)));
        if (const auto* bus = std::get_if<AudioFilterBusSelector>(&filter.target)) {
            valid =
                valid &&
                (bus->purpose == AudioPurpose::Music || bus->purpose == AudioPurpose::Ambience ||
                 bus->purpose == AudioPurpose::Voice || bus->purpose == AudioPurpose::SoundEffect);
        } else {
            const auto& instance = std::get<AudioFilterInstanceSelector>(filter.target);
            valid =
                valid && instance.owner <= AudioFilterOwnerSelector::Room &&
                (instance.room.has_value() == (instance.owner == AudioFilterOwnerSelector::Room));
            if (instance.room)
                require(m_rooms, *instance.room, "room", path + "/target/instanceRoom");
        }
        if (!valid)
            error("compiled_project.invalid_audio_filter", "Invalid Audio Filter mutation.", path);
    }

    static std::string item(std::string_view collection, std::size_t index)
    {
        return std::string(collection) + "/" + std::to_string(index);
    }

    const PropertyDefinition* property(const PropertyId& id) const
    {
        const auto found = m_properties.find(id);
        return found == m_properties.end() ? nullptr : &m_input.properties[found->second];
    }

    const PropertyDefinition* property(const PropertyOwnerRef& owner, const PropertyId& id) const
    {
        const auto exact = std::find_if(m_input.properties.begin(), m_input.properties.end(),
                                        [&](const PropertyDefinition& value) {
                                            return value.id() == id && value.exact_owner() &&
                                                   *value.exact_owner() == owner;
                                        });
        return exact == m_input.properties.end() ? property(id) : &*exact;
    }

    const TraitDefinition* trait(const TraitId& id) const
    {
        const auto found = m_traits.find(id);
        return found == m_traits.end() ? nullptr : &m_input.traits[found->second];
    }

    const MaterialInterfaceResource* material_interface(const MaterialId& id) const
    {
        const auto found = m_material_interfaces.find(id);
        return found == m_material_interfaces.end() ? nullptr
                                                    : &m_input.material_interfaces[found->second];
    }

    static bool material_property_matches(MaterialParameterType type,
                                          const PropertyValueType& value) noexcept
    {
        switch (type) {
        case MaterialParameterType::Float:
            return std::holds_alternative<NumberPropertyType>(value) ||
                   std::holds_alternative<IntegerPropertyType>(value);
        case MaterialParameterType::Int:
            return std::holds_alternative<IntegerPropertyType>(value);
        case MaterialParameterType::Bool:
            return std::holds_alternative<BooleanPropertyType>(value);
        default:
            return false;
        }
    }

    static bool material_value_matches(MaterialParameterType type,
                                       const MaterialParameterValue& value) noexcept
    {
        switch (type) {
        case MaterialParameterType::Float:
            return std::holds_alternative<double>(value);
        case MaterialParameterType::Vec2:
            return std::holds_alternative<std::array<double, 2>>(value);
        case MaterialParameterType::Vec3:
            return std::holds_alternative<std::array<double, 3>>(value);
        case MaterialParameterType::Vec4:
            return std::holds_alternative<std::array<double, 4>>(value);
        case MaterialParameterType::Color:
            return std::holds_alternative<MaterialColorValue>(value);
        case MaterialParameterType::Int: {
            const auto* integer = std::get_if<std::int64_t>(&value);
            return integer != nullptr && material_int_is_exact(*integer);
        }
        case MaterialParameterType::Bool:
            return std::holds_alternative<bool>(value);
        case MaterialParameterType::Curve: {
            const auto* curve = std::get_if<MaterialCurveValue>(&value);
            return curve != nullptr && valid_material_curve(*curve);
        }
        case MaterialParameterType::Gradient: {
            const auto* gradient = std::get_if<MaterialGradientValue>(&value);
            return gradient != nullptr && valid_material_gradient(*gradient);
        }
        }
        return false;
    }

    const CharacterDefinition* character(const CharacterId& id) const
    {
        const auto found = m_characters.find(id);
        return found == m_characters.end() ? nullptr : &m_input.characters[found->second];
    }

    const RoomDefinition* room(const RoomId& id) const
    {
        const auto found = m_rooms.find(id);
        return found == m_rooms.end() ? nullptr : &m_input.rooms[found->second];
    }

    const InteractableDefinition* interactable_definition(const InteractableDefinitionId& id) const
    {
        const auto found = m_interactables.find(id);
        return found == m_interactables.end() ? nullptr : &m_input.interactables[found->second];
    }

    const InteractableInstanceDeclaration*
    interactable_instance(const InteractableInstanceId& id) const
    {
        const auto found = m_interactable_instances.find(id);
        return found == m_interactable_instances.end()
                   ? nullptr
                   : &m_input.interactable_instances[found->second];
    }

    const InteractableDefinition* interactable(const InteractableInstanceId& id) const
    {
        const auto* instance = interactable_instance(id);
        return instance ? interactable_definition(instance->definition) : nullptr;
    }

    const FeatureDefinition* feature(const RoomFeatureRef& reference) const
    {
        const auto* owner = room(reference.room);
        if (!owner)
            return nullptr;
        const auto found = std::ranges::find_if(owner->features, [&](const auto& value) {
            return value.identity.id == reference.feature_id;
        });
        return found == owner->features.end() ? nullptr : &*found;
    }

    const FeatureDefinition* feature(const InteractableFeatureRef& reference) const
    {
        const auto* owner = interactable(reference.interactable);
        if (!owner)
            return nullptr;
        const auto found = std::ranges::find_if(owner->features, [&](const auto& value) {
            return value.identity.id == reference.feature_id;
        });
        return found == owner->features.end() ? nullptr : &*found;
    }

    const std::vector<InventoryDefinition>* inventories(const InventoryOwnerRef& owner) const
    {
        return std::visit(
            [&](const auto& reference) -> const std::vector<InventoryDefinition>* {
                using T = std::decay_t<decltype(reference)>;
                if constexpr (std::is_same_v<T, ProjectInventoryOwner>)
                    return &m_input.inventories;
                else if constexpr (std::is_same_v<T, CharacterInventoryOwner>) {
                    const auto* definition = character(reference.character);
                    return definition ? &definition->inventories : nullptr;
                } else if constexpr (std::is_same_v<T, InteractableInventoryOwner>) {
                    const auto* definition = interactable(reference.interactable);
                    return definition ? &definition->inventories : nullptr;
                } else {
                    const auto* definition = feature(reference);
                    return definition ? &definition->inventories : nullptr;
                }
            },
            owner);
    }

    const InventoryDefinition* inventory(const InventoryRef& reference) const
    {
        const auto* owned = inventories(reference.owner);
        if (!owned)
            return nullptr;
        const auto found = std::ranges::find_if(*owned, [&](const InventoryDefinition& value) {
            return value.id == reference.inventory_id;
        });
        return found == owned->end() ? nullptr : &*found;
    }

    void validate_inventories(const std::vector<InventoryDefinition>& values,
                              const std::string& path)
    {
        std::unordered_set<InventoryId> ids;
        for (std::size_t index = 0; index < values.size(); ++index)
            if (!ids.insert(values[index].id).second)
                error("compiled_project.duplicate_nested_id", "Duplicate Inventory ID.",
                      path + "/" + std::to_string(index) + "/id");
    }

    void validate_inventory_ref(const InventoryRef& reference, const std::string& path)
    {
        std::visit(
            [&](const auto& owner) {
                using T = std::decay_t<decltype(owner)>;
                if constexpr (std::is_same_v<T, CharacterInventoryOwner>)
                    require(m_characters, owner.character, "character", path + "/owner/character");
                else if constexpr (std::is_same_v<T, InteractableInventoryOwner>)
                    require(m_interactable_instances, owner.interactable, "interactable instance",
                            path + "/owner/interactable");
                else if constexpr (std::is_same_v<T, RoomFeatureRef>) {
                    require(m_rooms, owner.room, "room", path + "/owner/room");
                    if (!feature(owner))
                        error("compiled_project.unresolved_nested_reference",
                              "Inventory owner Feature does not exist in its Room.",
                              path + "/owner/featureId");
                } else if constexpr (std::is_same_v<T, InteractableFeatureRef>) {
                    require(m_interactable_instances, owner.interactable, "interactable instance",
                            path + "/owner/interactable");
                    if (!feature(owner))
                        error("compiled_project.unresolved_nested_reference",
                              "Inventory owner Feature does not exist in its Interactable.",
                              path + "/owner/featureId");
                }
            },
            reference.owner);
        if (!inventory(reference))
            error("compiled_project.unresolved_nested_reference",
                  "Inventory reference does not identify an Inventory on its owner.",
                  path + "/inventoryId");
    }

    std::optional<InteractableInstanceId>
    inventory_interactable_owner(const InventoryRef& reference) const
    {
        return std::visit(
            [](const auto& owner) -> std::optional<InteractableInstanceId> {
                using T = std::decay_t<decltype(owner)>;
                if constexpr (std::is_same_v<T, InteractableInventoryOwner>)
                    return owner.interactable;
                else if constexpr (std::is_same_v<T, InteractableFeatureRef>)
                    return owner.interactable;
                else
                    return std::nullopt;
            },
            reference.owner);
    }

    const VerbDefinition* verb(const VerbId& id) const
    {
        const auto found = m_verbs.find(id);
        return found == m_verbs.end() ? nullptr : &m_input.verbs[found->second];
    }

    const DialogueDefinition* dialogue(const DialogueId& id) const
    {
        const auto found = m_dialogues.find(id);
        return found == m_dialogues.end() ? nullptr : &m_input.dialogues[found->second];
    }

    const AssetResource* asset(const AssetId& id) const
    {
        const auto found = m_assets.find(id);
        return found == m_assets.end() ? nullptr : &m_input.assets[found->second];
    }

    void validate_indexed_mask_sampling(const AssetResource& mask, const std::string& path)
    {
        if (mask.sampling != ImageSampling::Nearest)
            error("spatial.indexed_mask_requires_nearest",
                  "Indexed Input Region mask requires Nearest Image sampling.", path);
        for (const auto& localized : mask.localized)
            if (localized.asset)
                if (const auto* variant = asset(*localized.asset);
                    variant && variant->sampling != ImageSampling::Nearest)
                    error("spatial.indexed_mask_requires_nearest",
                          "Localized indexed mask requires Nearest sampling.", path);
    }

    const AnimationResource* animation(const AnimationId& id) const
    {
        const auto found = m_animations.find(id);
        return found == m_animations.end() ? nullptr : &m_input.animations[found->second];
    }

    void validate_visual(const Visual& visual, const std::string& path, bool stage = false)
    {
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, ImageVisual>) {
                    require(m_assets, value.image, "asset", path + "/image");
                    const auto* source = asset(value.image);
                    if (source && source->kind != AssetKind::Image)
                        error("compiled_project.invalid_asset_kind",
                              "Image Visual must reference an image Asset.", path + "/image");
                } else if constexpr (std::is_same_v<T, VideoVisual>) {
                    require(m_assets, value.video, "asset", path + "/video");
                    const auto* source = asset(value.video);
                    if (!stage || (source && source->kind != AssetKind::Video) ||
                        !valid_motion_policy(value.policy()) ||
                        (value.end_ms && *value.end_ms <= value.start_ms))
                        error("compiled_project.invalid_video_visual",
                              "Stage video requires a Video Asset and valid playback range and "
                              "speed.",
                              path);
                    if (value.transparency.mode == VideoTransparencyMode::ExternalMask) {
                        if (!value.transparency.mask) {
                            error("compiled_project.invalid_video_mask",
                                  "External mask video transparency requires a mask Asset.",
                                  path + "/transparency/mask");
                        } else {
                            require(m_assets, *value.transparency.mask, "asset",
                                    path + "/transparency/mask");
                            const auto* mask = asset(*value.transparency.mask);
                            if (mask && mask->kind != AssetKind::Image &&
                                mask->kind != AssetKind::Video)
                                error("compiled_project.invalid_video_mask",
                                      "Video mask Asset must be an Image or Video Asset.",
                                      path + "/transparency/mask");
                        }
                    } else if (value.transparency.mask.has_value()) {
                        error("compiled_project.invalid_video_mask",
                              "Non-external video transparency mode must not specify a mask Asset.",
                              path + "/transparency/mask");
                    }
                } else {
                    if (value.playback && path.find("/animationClips/") != std::string::npos)
                        error("compiled_project.unsupported_motion_policy",
                              "Character clip Visuals use choreography timing; explicit playback "
                              "policy is not admitted.",
                              path + "/playback");
                    require(m_animations, value.animation, "animation", path + "/animation");
                    const auto* resource = animation(value.animation);
                    if (!resource)
                        return;
                    const auto motion = value.motion.value_or(resource->default_motion);
                    const auto selected =
                        std::ranges::find_if(resource->motions, [&](const auto& candidate) {
                            return candidate.id == motion;
                        });
                    if (selected != resource->motions.end() && value.playback) {
                        if (!valid_selection(*selected, *value.playback,
                                             selected->video ? asset(*selected->video) : nullptr))
                            error("compiled_project.invalid_motion_policy",
                                  "Invalid playback policy or initial marker.", path + "/playback");
                    }
                    if (selected == resource->motions.end())
                        error("compiled_project.unresolved_animation_motion",
                              "Animation Visual selects unknown motion '" + motion.text() + "'.",
                              path + "/motionId");
                }
            },
            visual);
    }

    void validate_hotspot_motion_tracks(const RectHotspotShape& shape,
                                        const std::optional<Visual>& visual,
                                        const std::string& path)
    {
        if (shape.motion_tracks.empty())
            return;
        const auto* animation_visual = visual ? std::get_if<AnimationVisual>(&*visual) : nullptr;
        const auto* resource = animation_visual ? animation(animation_visual->animation) : nullptr;
        if (resource == nullptr) {
            error("compiled_project.hotspot_motion_track_requires_animation",
                  "Motion-keyed Hotspot geometry requires an Animation Visual.",
                  path + "/motionTracks");
            return;
        }
        std::unordered_set<AnimationMotionId> motion_ids;
        for (std::size_t track_index = 0; track_index < shape.motion_tracks.size(); ++track_index) {
            const auto& track = shape.motion_tracks[track_index];
            const auto track_path = path + "/motionTracks/" + std::to_string(track_index);
            if (!motion_ids.insert(track.motion_id).second)
                error("compiled_project.duplicate_hotspot_motion_track",
                      "Hotspot motion tracks must be unique per motion.", track_path + "/motionId");
            const auto motion = std::ranges::find_if(resource->motions, [&](const auto& candidate) {
                return candidate.id == track.motion_id;
            });
            if (motion == resource->motions.end()) {
                error("compiled_project.unresolved_hotspot_motion",
                      "Hotspot motion track references unknown Animation motion '" +
                          track.motion_id.text() + "'.",
                      track_path + "/motionId");
                continue;
            }
            const auto duration = motion_duration_ms(*motion);
            for (std::size_t keyframe_index = 0; keyframe_index < track.keyframes.size();
                 ++keyframe_index) {
                if (duration && track.keyframes[keyframe_index].time_ms > *duration)
                    error("compiled_project.hotspot_motion_keyframe_out_of_range",
                          "Hotspot motion keyframe exceeds its Animation motion duration.",
                          track_path + "/keyframes/" + std::to_string(keyframe_index) + "/timeMs");
            }
        }
    }

    void validate_active_text(std::string_view value, const std::string& path,
                              bool static_text = false, bool literal = false)
    {
        RichTextParseOptions options;
        options.static_text = static_text;
        options.validate_reference = [&](std::string_view tag, std::string_view id,
                                         const std::vector<RichTextMaterialAttribute>& attributes)
            -> std::optional<std::string> {
            if (tag == "icon") {
                const auto typed = AssetId::create(std::string(id));
                const auto* image = typed ? asset(typed.value()) : nullptr;
                if (!image || image->kind != AssetKind::Image)
                    return "Unknown or non-Image icon Asset: " + std::string(id);
            } else if (tag == "style") {
                const auto typed = TextStyleId::create(std::string(id));
                if (!typed || !m_input.typography.styles.contains(typed.value()))
                    return "Unknown Text Style: " + std::string(id);
            } else if (tag == "font") {
                const auto typed = FontFamilyId::create(std::string(id));
                if (id != "sys" &&
                    (!typed || !m_input.typography.font_families.contains(typed.value())))
                    return "Unknown Font Family: " + std::string(id);
            } else if (tag == "obj") {
                const auto typed = InteractableInstanceId::create(std::string(id));
                if (!typed || !m_interactable_instances.contains(typed.value()))
                    return "Unknown Interactable Instance: " + std::string(id);
            } else if (tag == "fx") {
                const auto typed = MaterialId::create(std::string(id));
                const auto* material = typed ? material_interface(typed.value()) : nullptr;
                if (!material || material->role != MaterialRole::ActiveText)
                    return "Unknown or incompatible ActiveText Material: " + std::string(id);
                for (const auto& attribute : attributes) {
                    const auto parameter =
                        std::find_if(material->parameters.begin(), material->parameters.end(),
                                     [&](const auto& item) { return item.name == attribute.name; });
                    if (parameter == material->parameters.end() || parameter->renderer_binding ||
                        !noveltea::valid_active_text_material_parameter(
                            static_cast<noveltea::ShaderUniformType>(parameter->type),
                            attribute.value))
                        return "Invalid ActiveText Material parameter: " + attribute.name;
                }
            }
            return std::nullopt;
        };
        const auto document = parse_rich_text(value, options);
        if (literal)
            for (const auto& run : document.runs)
                if (run.icon)
                    m_literal_text_icons.insert(run.icon->asset_id);
        for (const auto& diagnostic : document.diagnostics)
            error(diagnostic.code, diagnostic.message, path + diagnostic.json_pointer);
    }

    void validate_text(const TextContent& text, const std::string& path, bool static_text = false)
    {
        const auto* message = std::get_if<MessageRef>(&text.source);
        if (message && !m_message_ids.contains(message->id))
            error("compiled_project.unresolved_message",
                  "Message ID '" + std::to_string(message->id) +
                      "' is absent from the source locale catalog.",
                  path + "/source/id");
        if (text.markup != TextMarkup::ActiveText)
            return;
        if (const auto* literal = std::get_if<InlineText>(&text.source))
            validate_active_text(literal->value, path + "/source/value", static_text, true);
        if (!message)
            return;
        const bool first = m_validated_active_text_messages.insert(message->id).second;
        if (static_text ? !m_validated_static_text_messages.insert(message->id).second : !first)
            return;
        for (std::size_t i = 0; i < m_input.localization.catalogs.size(); ++i) {
            const auto& catalog = m_input.localization.catalogs[i];
            for (std::size_t j = 0; j < catalog.entries.size(); ++j) {
                const auto& entry = catalog.entries[j];
                if (entry.message_id != message->id)
                    continue;
                const auto entry_path =
                    "/localization/catalogs/" + std::to_string(i) + "/entries/" + std::to_string(j);
                validate_active_text(entry.value, entry_path + "/value", static_text);
                if (entry.pattern)
                    for (std::size_t k = 0; k < entry.pattern->nodes.size(); ++k) {
                        const auto& node = entry.pattern->nodes[k];
                        if (node.kind == MessagePatternNodeKind::Text)
                            validate_active_text(node.text,
                                                 entry_path + "/pattern/nodes/" +
                                                     std::to_string(k) + "/text",
                                                 static_text);
                    }
            }
        }
    }

    const DialogueInterruptPayloadField* interrupt_field(const DialogueInterruptFieldId& id,
                                                         const std::string& path)
    {
        if (m_interrupt_payload != nullptr) {
            const auto found =
                std::ranges::find(*m_interrupt_payload, id, &DialogueInterruptPayloadField::id);
            if (found != m_interrupt_payload->end())
                return &*found;
        }
        error("compiled_project.interrupt_payload_out_of_scope",
              "Line Interrupt payload field '" + id.text() +
                  "' is not declared by an enclosing Line Interrupt.",
              path + "/fieldId");
        return nullptr;
    }

    void validate_interrupt_instance(const InterruptPayloadOperand& operand,
                                     const std::string& path)
    {
        const auto* field = interrupt_field(operand.field, path);
        if (field && field->type != DialogueInterruptValueType::InteractableInstance)
            error("compiled_project.interrupt_payload_type_mismatch",
                  "This operand requires an Interactable Instance payload field.",
                  path + "/fieldId");
    }

    void validate_interrupt_value(const InterruptPayloadOperand& operand,
                                  const PropertyDefinition* declaration, const std::string& path)
    {
        const auto* field = interrupt_field(operand.field, path);
        if (field == nullptr || declaration == nullptr)
            return;
        const auto& type = declaration->value_type();
        const bool compatible = [&] {
            switch (field->type) {
            case DialogueInterruptValueType::Boolean:
                return std::holds_alternative<BooleanPropertyType>(type);
            case DialogueInterruptValueType::Integer:
                return std::holds_alternative<IntegerPropertyType>(type) ||
                       std::holds_alternative<NumberPropertyType>(type);
            case DialogueInterruptValueType::Number:
                return std::holds_alternative<NumberPropertyType>(type);
            // The value of an Enum is checked when the command runs.
            case DialogueInterruptValueType::String:
                return std::holds_alternative<StringPropertyType>(type) ||
                       std::holds_alternative<EnumPropertyType>(type);
            case DialogueInterruptValueType::InteractableInstance:
                return std::holds_alternative<StringPropertyType>(type);
            }
            return false;
        }();
        if (!compatible)
            error("compiled_project.interrupt_payload_type_mismatch",
                  "Line Interrupt payload field does not match the Property type.",
                  path + "/fieldId");
    }

    void validate_interrupt_comparison(const InterruptPayloadComparison& comparison,
                                       const std::string& path)
    {
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                const auto* field = interrupt_field(value.field, path);
                if (field == nullptr)
                    return;
                if constexpr (std::is_same_v<T, InterruptPayloadTruthiness>) {
                    if (field->type != DialogueInterruptValueType::Boolean)
                        error("compiled_project.interrupt_payload_type_mismatch",
                              "Truthy/Falsy requires a Boolean payload field.", path + "/operator");
                } else {
                    if (const auto* instance = std::get_if<InteractableInstanceId>(&value.value))
                        require(m_interactable_instances, *instance, "interactable instance",
                                path + "/value/interactable");
                    if (!interrupt_payload_matches(field->type, value.value))
                        error("compiled_project.interrupt_payload_type_mismatch",
                              "Comparison value does not match the payload field type.",
                              path + "/value");
                    const bool ordered = value.operation != ValueComparisonOperator::Equal &&
                                         value.operation != ValueComparisonOperator::NotEqual;
                    if (ordered &&
                        (field->type == DialogueInterruptValueType::Boolean ||
                         field->type == DialogueInterruptValueType::InteractableInstance))
                        error("compiled_project.interrupt_payload_type_mismatch",
                              "Ordered comparison requires a number or string payload field.",
                              path + "/operator");
                }
            },
            comparison);
    }

    void validate_condition(const Condition& condition, const std::string& path,
                            const std::unordered_set<VerbSlotId>* interaction_slots = nullptr,
                            const CommandResultKinds* command_results = nullptr)
    {
        const auto validate_slot = [&](const InteractionSlotOperand& slot,
                                       const std::string& operand_path) {
            if (interaction_slots == nullptr || !interaction_slots->contains(slot.slot_id))
                error("compiled_project.condition_slot_out_of_scope",
                      "Condition references Interaction slot '" + slot.slot_id.text() +
                          "' outside its host scope.",
                      operand_path + "/slotId");
        };
        const auto validate_result = [&](const CommandResultOperand& result,
                                         std::initializer_list<CommandResultKind> allowed,
                                         const std::string& operand_path) {
            const auto found = command_results == nullptr
                                   ? CommandResultKinds::const_iterator{}
                                   : command_results->find(result.binding_id);
            if (command_results == nullptr || found == command_results->end()) {
                error("compiled_project.condition_result_out_of_scope",
                      "Condition references command result binding '" + result.binding_id.text() +
                          "' outside its command-program result scope.",
                      operand_path + "/bindingId");
                return;
            }
            if (std::find(allowed.begin(), allowed.end(), found->second) == allowed.end())
                error("compiled_project.command_result_type_mismatch",
                      "Condition uses " + std::string(command_result_kind_name(found->second)) +
                          " result binding '" + result.binding_id.text() +
                          "' in an incompatible operand.",
                      operand_path + "/bindingId");
        };
        const auto validate_identity = [&](const GameplayIdentityOperand& operand,
                                           const std::string& operand_path) {
            std::visit(
                [&](const auto& exact) {
                    using T = std::decay_t<decltype(exact)>;
                    if constexpr (std::is_same_v<T, RoomId>)
                        require(m_rooms, exact, "room", operand_path + "/room");
                    else if constexpr (std::is_same_v<T, CharacterId>)
                        require(m_characters, exact, "character", operand_path + "/character");
                    else if constexpr (std::is_same_v<T, InteractableInstanceId>)
                        require(m_interactable_instances, exact, "interactable instance",
                                operand_path + "/interactable");
                    else if constexpr (std::is_same_v<T, RoomFeatureRef>) {
                        require(m_rooms, exact.room, "room", operand_path + "/room");
                        if (room(exact.room) && !feature(exact))
                            error("compiled_project.unresolved_feature",
                                  "Condition references an unknown Room Feature.", operand_path);
                    } else if constexpr (std::is_same_v<T, InteractableFeatureRef>) {
                        require(m_interactable_instances, exact.interactable,
                                "interactable instance", operand_path + "/interactable");
                        if (interactable(exact.interactable) && !feature(exact))
                            error("compiled_project.unresolved_feature",
                                  "Condition references an unknown Interactable Feature.",
                                  operand_path);
                    } else if constexpr (std::is_same_v<T, InteractionSlotOperand>)
                        validate_slot(exact, operand_path);
                    else if constexpr (std::is_same_v<T, InterruptPayloadOperand>)
                        validate_interrupt_instance(exact, operand_path);
                    else if constexpr (std::is_same_v<T, CommandResultOperand>)
                        validate_result(exact,
                                        {CommandResultKind::Room, CommandResultKind::Character,
                                         CommandResultKind::Interactable},
                                        operand_path);
                },
                operand);
        };
        const auto validate_interactable_operand = [&](const InteractableOperand& operand,
                                                       const std::string& operand_path) {
            std::visit(
                [&](const auto& exact) {
                    using T = std::decay_t<decltype(exact)>;
                    if constexpr (std::is_same_v<T, InteractableInstanceId>)
                        require(m_interactable_instances, exact, "interactable instance",
                                operand_path + "/interactable");
                    else if constexpr (std::is_same_v<T, InteractionSlotOperand>)
                        validate_slot(exact, operand_path);
                    else if constexpr (std::is_same_v<T, InterruptPayloadOperand>)
                        validate_interrupt_instance(exact, operand_path);
                    else
                        validate_result(exact, {CommandResultKind::Interactable}, operand_path);
                },
                operand);
        };
        const auto validate_inventory_owner_operand = [&](const InventoryOwnerOperand& operand,
                                                          const std::string& operand_path) {
            std::visit(
                [&](const auto& exact) {
                    using T = std::decay_t<decltype(exact)>;
                    if constexpr (std::is_same_v<T, CharacterId>)
                        require(m_characters, exact, "character", operand_path + "/character");
                    else if constexpr (std::is_same_v<T, InteractableInstanceId>)
                        require(m_interactable_instances, exact, "interactable instance",
                                operand_path + "/interactable");
                    else if constexpr (std::is_same_v<T, RoomFeatureRef>) {
                        if (!feature(exact))
                            error("compiled_project.unresolved_feature",
                                  "Condition Inventory owner references an unknown Room Feature.",
                                  operand_path);
                    } else if constexpr (std::is_same_v<T, InteractableFeatureRef>) {
                        if (!feature(exact))
                            error("compiled_project.unresolved_feature",
                                  "Condition Inventory owner references an unknown Interactable "
                                  "Feature.",
                                  operand_path);
                    } else if constexpr (std::is_same_v<T, InteractionSlotOperand>)
                        validate_slot(exact, operand_path);
                    else if constexpr (std::is_same_v<T, InterruptPayloadOperand>)
                        validate_interrupt_instance(exact, operand_path);
                    else if constexpr (std::is_same_v<T, CommandResultOperand>)
                        validate_result(
                            exact, {CommandResultKind::Character, CommandResultKind::Interactable},
                            operand_path);
                },
                operand);
        };
        const auto validate_inventory_operand = [&](const InventoryOperand& operand,
                                                    const std::string& operand_path) {
            std::visit(
                [&](const auto& exact) {
                    using T = std::decay_t<decltype(exact)>;
                    if constexpr (std::is_same_v<T, ExactInventoryOperand>)
                        validate_inventory_ref(exact.inventory, operand_path + "/inventory");
                    else if constexpr (std::is_same_v<T, PlayerInventoryOperand>) {
                        // #125 supplies the Project setting. The shared operand is valid now even
                        // when no Player Inventory has yet been configured.
                    } else if constexpr (std::is_same_v<T, OwnerInventoryOperand>)
                        validate_inventory_owner_operand(exact.owner, operand_path + "/owner");
                    else
                        validate_result(exact, {}, operand_path);
                },
                operand);
        };
        const auto validate_location_operand = [&](const LocationOperand& operand,
                                                   const std::string& operand_path) {
            std::visit(
                [&](const auto& location) {
                    using T = std::decay_t<decltype(location)>;
                    if constexpr (std::is_same_v<T, RoomLocationOperand>) {
                        std::visit(
                            [&](const auto& room_operand) {
                                using R = std::decay_t<decltype(room_operand)>;
                                if constexpr (std::is_same_v<R, RoomId>)
                                    require(m_rooms, room_operand, "room",
                                            operand_path + "/room/room");
                                else if constexpr (std::is_same_v<R, CommandResultOperand>)
                                    validate_result(room_operand, {CommandResultKind::Room},
                                                    operand_path + "/room");
                            },
                            location.room);
                    } else if constexpr (std::is_same_v<T, InventoryLocationOperand>)
                        validate_inventory_operand(location.inventory, operand_path + "/inventory");
                },
                operand);
        };
        const auto validate_property_comparison =
            [&](const PropertyDefinition* declaration, ValueComparisonOperator operation,
                const RuntimeValue& value, const std::string& value_path) {
                if (declaration && !property_value_matches(*declaration, value))
                    error("compiled_project.property_type_mismatch",
                          "Comparison value does not match the Property declaration.", value_path);
                if (!declaration)
                    return;
                const bool ordered = operation != ValueComparisonOperator::Equal &&
                                     operation != ValueComparisonOperator::NotEqual;
                const bool orderable =
                    std::holds_alternative<IntegerPropertyType>(declaration->value_type()) ||
                    std::holds_alternative<NumberPropertyType>(declaration->value_type()) ||
                    std::holds_alternative<StringPropertyType>(declaration->value_type());
                if (ordered && (!orderable || std::holds_alternative<std::monostate>(value)))
                    error("compiled_project.invalid_property_operator",
                          "Ordered comparison is incompatible with the Property declaration.",
                          path + "/operator");
            };

        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, AllCondition> || std::is_same_v<T, AnyCondition>) {
                    for (std::size_t index = 0; index < value.conditions.size(); ++index)
                        validate_condition(value.conditions[index],
                                           path + "/conditions/" + std::to_string(index),
                                           interaction_slots, command_results);
                } else if constexpr (std::is_same_v<T, NotCondition>) {
                    if (value.condition.size() != 1)
                        error("compiled_project.invalid_condition_shape",
                              "Not Condition must contain exactly one nested Condition.", path);
                    else
                        validate_condition(value.condition.front(), path + "/condition",
                                           interaction_slots, command_results);
                } else if constexpr (std::is_same_v<T, ProfileUnlockedCondition>) {
                    if (!m_input.profile_declarations.unlocks.contains(value.unlock_id))
                        error("compiled_project.unknown_unlock", "Unknown Profile Unlock.",
                              path + "/unlockId");
                } else if constexpr (std::is_same_v<T, ProfilePropertyComparison>) {
                    const auto& properties = m_input.profile_declarations.properties;
                    const auto declaration = properties.find(value.property_id);
                    if (declaration == properties.end()) {
                        error("compiled_project.unknown_profile_property",
                              "Unknown Profile Property.", path + "/propertyId");
                    } else {
                        const auto& shape = declaration->second.shape;
                        if (!persistable_value_matches(shape, value.value))
                            error("compiled_project.profile_property_type_mismatch",
                                  "Comparison value does not match the Profile Property shape.",
                                  path + "/value");
                        const bool ordered = value.operation != ValueComparisonOperator::Equal &&
                                             value.operation != ValueComparisonOperator::NotEqual;
                        if (ordered && ((shape.type != LayoutStateShapeType::Integer &&
                                         shape.type != LayoutStateShapeType::Number &&
                                         shape.type != LayoutStateShapeType::String) ||
                                        std::holds_alternative<std::monostate>(value.value.value)))
                            error("compiled_project.invalid_profile_property_operator",
                                  "Ordered comparison requires a non-null number or string.",
                                  path + "/operator");
                    }
                } else if constexpr (std::is_same_v<T, GlobalPropertyComparison>) {
                    std::visit(
                        [&](const auto& comparison) {
                            const auto* declaration = property(comparison.property_id);
                            if (!declaration) {
                                require(m_properties, comparison.property_id, "property",
                                        path + "/property");
                                return;
                            }
                            if (!declaration->is_global()) {
                                error("compiled_project.property_scope_mismatch",
                                      "Condition requires a Global Property.", path + "/property");
                                return;
                            }
                            using C = std::decay_t<decltype(comparison)>;
                            if constexpr (std::is_same_v<C, GlobalPropertyValueComparison>)
                                validate_property_comparison(declaration, comparison.operation,
                                                             comparison.value, path + "/value");
                            else if (!std::holds_alternative<BooleanPropertyType>(
                                         declaration->value_type()))
                                error("compiled_project.invalid_property_operator",
                                      "Truthy/Falsy requires a Boolean Property.",
                                      path + "/operator");
                        },
                        value);
                } else if constexpr (std::is_same_v<T, IdentityPropertyComparison>) {
                    std::visit(
                        [&](const auto& comparison) {
                            validate_identity(comparison.owner, path + "/owner");
                            const PropertyDefinition* declaration = nullptr;
                            std::visit(
                                [&](const auto& owner) {
                                    using O = std::decay_t<decltype(owner)>;
                                    if constexpr (std::is_same_v<O, RoomId> ||
                                                  std::is_same_v<O, CharacterId> ||
                                                  std::is_same_v<O, InteractableInstanceId> ||
                                                  std::is_same_v<O, RoomFeatureRef> ||
                                                  std::is_same_v<O, InteractableFeatureRef>)
                                        declaration = property(PropertyOwnerRef{owner},
                                                               comparison.property_id);
                                },
                                comparison.owner);
                            if (!declaration &&
                                (std::holds_alternative<InteractionSlotOperand>(comparison.owner) ||
                                 std::holds_alternative<InterruptPayloadOperand>(comparison.owner)))
                                declaration = property(comparison.property_id);
                            using C = std::decay_t<decltype(comparison)>;
                            if constexpr (std::is_same_v<C, IdentityPropertyValueComparison>)
                                validate_property_comparison(declaration, comparison.operation,
                                                             comparison.value, path + "/value");
                            else if (declaration && !std::holds_alternative<BooleanPropertyType>(
                                                        declaration->value_type()))
                                error("compiled_project.invalid_property_operator",
                                      "Truthy/Falsy requires a Boolean Property.",
                                      path + "/operator");
                        },
                        value);
                } else if constexpr (std::is_same_v<T, InterruptPayloadComparison>) {
                    validate_interrupt_comparison(value, path);
                } else if constexpr (std::is_same_v<T, TraitPresenceCondition>) {
                    validate_identity(value.owner, path + "/owner");
                    require(m_traits, value.trait, "trait", path + "/trait");
                } else if constexpr (std::is_same_v<T, LocationComparisonCondition>) {
                    std::visit(
                        [&](const auto& subject) {
                            using S = std::decay_t<decltype(subject)>;
                            if constexpr (std::is_same_v<S, CharacterId>)
                                require(m_characters, subject, "character",
                                        path + "/subject/character");
                            else if constexpr (std::is_same_v<S, InteractableInstanceId>)
                                require(m_interactable_instances, subject, "interactable instance",
                                        path + "/subject/interactable");
                            else if constexpr (std::is_same_v<S, InteractionSlotOperand>)
                                validate_slot(subject, path + "/subject");
                            else if constexpr (std::is_same_v<S, InterruptPayloadOperand>)
                                validate_interrupt_instance(subject, path + "/subject");
                            else
                                validate_result(
                                    subject,
                                    {CommandResultKind::Character, CommandResultKind::Interactable},
                                    path + "/subject");
                        },
                        value.subject);
                    validate_location_operand(value.location, path + "/location");
                    if (std::holds_alternative<CharacterId>(value.subject) &&
                        std::holds_alternative<InventoryLocationOperand>(value.location))
                        error("compiled_project.condition_operand_type_mismatch",
                              "Character Location cannot be compared with an Inventory Location.",
                              path + "/location");
                } else if constexpr (std::is_same_v<T, InventoryQuantityComparisonCondition>) {
                    validate_inventory_operand(value.inventory, path + "/inventory");
                    if (value.matcher.definition)
                        require(m_interactables, *value.matcher.definition,
                                "interactable definition", path + "/matcher/definition");
                    for (std::size_t index = 0; index < value.matcher.traits.size(); ++index)
                        require(m_traits, value.matcher.traits[index], "trait",
                                path + "/matcher/traits/" + std::to_string(index));
                    for (std::size_t index = 0; index < value.matcher.properties.size(); ++index)
                        if (!property(value.matcher.properties[index].property_id))
                            require(m_properties, value.matcher.properties[index].property_id,
                                    "property",
                                    path + "/matcher/properties/" + std::to_string(index) +
                                        "/propertyId");
                    if (value.matcher.exact)
                        validate_interactable_operand(*value.matcher.exact,
                                                      path + "/matcher/exact");
                }
            },
            condition.value);
    }

    void validate_effect(const Effect& effect, const std::string& path)
    {
        const auto* assignment = std::get_if<SetGlobalProperty>(&effect);
        if (!assignment)
            return;
        const auto* declaration = property(assignment->property_id);
        if (!declaration) {
            require(m_properties, assignment->property_id, "property", path + "/property");
            return;
        }
        if (!declaration->is_global()) {
            error("compiled_project.property_scope_mismatch",
                  "Effect requires Global Property '" + assignment->property_id.text() + "'.",
                  path + "/property");
            return;
        }
        if (!property_value_matches(*declaration, assignment->value))
            error("compiled_project.property_type_mismatch",
                  "Assigned value does not match Global Property '" +
                      assignment->property_id.text() + "'.",
                  path + "/value");
    }

    void validate_flow_target(const FlowTarget& target, const std::string& path)
    {
        std::visit(
            [&](const auto& typed) {
                using T = std::decay_t<decltype(typed)>;
                if constexpr (std::is_same_v<T, SceneId>)
                    require(m_scenes, typed, "scene", path);
                else if constexpr (std::is_same_v<T, DialogueId>)
                    require(m_dialogues, typed, "dialogue", path);
                else if constexpr (std::is_same_v<T, RoomId>)
                    require(m_rooms, typed, "room", path);
            },
            target);
    }

    void validate_background(const BackgroundPresentation& background, const std::string& path)
    {
        if (background.asset)
            require(m_assets, *background.asset, "asset", path + "/asset");
    }

    const RoomPlacement* placement(const RoomPlacementRef& reference) const
    {
        const auto* owner = room(reference.room);
        if (!owner)
            return nullptr;
        const auto found = std::find_if(
            owner->placements.begin(), owner->placements.end(),
            [&](const RoomPlacement& value) { return value.id == reference.placement_id; });
        return found == owner->placements.end() ? nullptr : &*found;
    }

    const RoomExit* exit(const RoomExitRef& reference) const
    {
        const auto* owner = room(reference.room);
        if (!owner)
            return nullptr;
        const auto found =
            std::find_if(owner->exits.begin(), owner->exits.end(),
                         [&](const RoomExit& value) { return value.id == reference.exit_id; });
        return found == owner->exits.end() ? nullptr : &*found;
    }

    const RoomHotspot* room_hotspot(const RoomHotspotRef& reference) const
    {
        const auto* owner = room(reference.room);
        if (!owner)
            return nullptr;
        const auto found = std::ranges::find_if(owner->hotspots, [&](const RoomHotspot& value) {
            return value.id == reference.hotspot_id;
        });
        return found == owner->hotspots.end() ? nullptr : &*found;
    }

    const InteractableHotspotBehavior*
    interactable_hotspot(const InteractableHotspotRef& reference) const
    {
        const auto* owner = interactable(reference.interactable);
        if (!owner)
            return nullptr;
        const auto region =
            std::ranges::find_if(owner->presentation.input_regions, [&](const auto& value) {
                return value.id == reference.hotspot_id;
            });
        return region == owner->presentation.input_regions.end() ? nullptr : &*region;
    }

    void validate_interaction_subject(const InteractionSubject& subject, const std::string& path,
                                      std::string_view feature_field = "/featureId")
    {
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, CharacterInteractionSubject>)
                    require(m_characters, value.character, "character", path + "/character");
                else if constexpr (std::is_same_v<T, InteractableInteractionSubject>)
                    require(m_interactable_instances, value.interactable, "interactable instance",
                            path + "/interactable");
                else
                    std::visit(
                        [&](const auto& reference) {
                            using R = std::decay_t<decltype(reference)>;
                            if constexpr (std::is_same_v<R, RoomFeatureRef>) {
                                require(m_rooms, reference.room, "room", path + "/room");
                                if (!feature(reference))
                                    error("compiled_project.unresolved_nested_reference",
                                          "Feature reference does not identify a Feature in its "
                                          "owning Room.",
                                          path + std::string(feature_field));
                            } else {
                                require(m_interactable_instances, reference.interactable,
                                        "interactable instance", path + "/interactable");
                                if (!feature(reference))
                                    error("compiled_project.unresolved_nested_reference",
                                          "Feature reference does not identify a Feature in its "
                                          "owning Interactable.",
                                          path + std::string(feature_field));
                            }
                        },
                        value.feature);
            },
            subject);
    }

    void validate_spatial_references()
    {
        if (!m_input.spatial)
            return;
        std::map<AssetId, std::pair<std::uint32_t, std::string>> model_metadata;
        const auto check_motion_assets = [&](const MotionTrack& track, const std::string& path) {
            for (const auto& clip : motion_track_clips(track)) {
                const auto* source = asset(clip.asset);
                if (!source || source->kind != AssetKind::Model ||
                    (source->model_vrm && !source->model_vrm->animation_only))
                    error("motion.clip_asset",
                          "Unknown VRM Animation Asset '" + clip.asset.text() + "'.", path);
            }
        };
        const auto image = [&](const AssetId& id, const std::string& path) {
            require(m_assets, id, "asset", path);
            if (const auto* source = asset(id); source && source->kind != AssetKind::Image)
                error("compiled_project.invalid_asset_kind",
                      "Spatial texture or mask must reference an image Asset.", path);
        };
        for (std::size_t i = 0; i < m_input.assets.size(); ++i) {
            const auto& resource = m_input.assets[i];
            if (!resource.subtitles.empty()) {
                const auto sub_path = item("/resources/assets", i) + "/subtitles";
                if (resource.kind != AssetKind::Video) {
                    error("compiled_project.invalid_subtitle_owner",
                          "Only Video Assets may declare subtitle tracks.", sub_path);
                } else {
                    std::unordered_set<std::string> seen_locales;
                    for (std::size_t s = 0; s < resource.subtitles.size(); ++s) {
                        const auto& track = resource.subtitles[s];
                        const auto entry_path = item(sub_path, s);
                        if (track.locale.empty() || !seen_locales.insert(track.locale).second)
                            error("compiled_project.duplicate_subtitle_locale",
                                  "Subtitle track locale must be non-empty and unique.",
                                  entry_path + "/locale");
                        require(m_assets, track.asset, "asset", entry_path + "/asset");
                        if (const auto* target = asset(track.asset);
                            target && target->kind != AssetKind::Text)
                            error("compiled_project.invalid_subtitle_asset",
                                  "Subtitle track must reference a text Asset.",
                                  entry_path + "/asset");
                    }
                }
            }
            if (!resource.model_spawn)
                continue;
            const auto path = item("/resources/assets", i) + "/modelSpawn";
            if (resource.kind != AssetKind::Model || resource.model_spawn->scenes.empty()) {
                error("model.spawn_catalog", "Invalid Model Asset spawn catalog.", path);
                continue;
            }
            const auto& metadata = resource.model_spawn->scenes.front().model;
            model_metadata.emplace(resource.id,
                                   std::pair{metadata.ozz_clip_count, metadata.structure_hash});
            for (const auto& scene : resource.model_spawn->scenes) {
                if (scene.model.asset != resource.id ||
                    scene.model.ozz_clip_count != metadata.ozz_clip_count ||
                    scene.model.structure_hash != metadata.structure_hash)
                    error("model.inconsistent_metadata", "Conflicting Model spawn metadata.", path);
                for (const auto& [slot, texture] : scene.model.textures) {
                    (void)slot;
                    image(texture, path + "/textures");
                }
                for (const auto& [slot, override] : scene.model.material_overrides) {
                    (void)slot;
                    if (!override.application)
                        continue;
                    const auto& app = *override.application;
                    const auto* interface = material_interface(app.material);
                    if (const auto valid =
                            validate_model_slot_application(scene.model, slot, interface);
                        !valid)
                        for (const auto& diagnostic : valid.error())
                            error(diagnostic.code, diagnostic.message, path + "/materialOverrides");
                    for (const auto& texture : app.textures)
                        image(texture.source, path + "/materialOverrides/textures");
                }
            }
        }
        const auto material = [&](const std::optional<MaterialApplication>& application,
                                  const std::string& path) {
            if (!application)
                return;
            require(m_material_interfaces, application->material, "material interface",
                    path + "/material");
            for (std::size_t i = 0; i < application->textures.size(); ++i)
                image(application->textures[i].source, item(path + "/textures", i) + "/source");
        };
        const auto nodes = [&](const auto& self, const std::vector<StageNode>& values,
                               const std::string& path, std::size_t depth) -> void {
            if (depth >= max_stage_node_depth)
                return; // The graph validates expansion and nesting limits.
            for (std::size_t i = 0; i < values.size(); ++i) {
                const auto& node = values[i];
                const auto location = item(path, i);
                for (std::size_t j = 0; j < node.reactive_drivers.size(); ++j) {
                    const auto& driver = node.reactive_drivers[j];
                    if (const auto* speech = std::get_if<SpeechReactive>(&driver.filter);
                        speech && speech->speaker)
                        require(m_characters, *speech->speaker, "character",
                                item(location + "/reactiveDrivers", j) + "/speaker");
                    if (driver.property == ReactiveProperty::StageParameter) {
                        if (!stage_parameter_descriptor(
                                driver.parameter,
                                stage_node_registry::ParameterWriter::reactiveDriver) ||
                            !stage_parameter(node.attachments, node.flatten, driver.parameter))
                            error("spatial.invalid_reactive_stage_parameter",
                                  "Reactive Driver requires a compatible Compositing, "
                                  "Deformation, Audio Source or Simulation Surface parameter on "
                                  "its Stage Node.",
                                  item(location + "/reactiveDrivers", j) + "/parameter");
                        continue;
                    }
                    if (driver.property != ReactiveProperty::MaterialParameter)
                        continue;
                    std::size_t matches = 0;
                    const auto check = [&](const std::optional<MaterialApplication>& application) {
                        if (!application)
                            return;
                        const auto* interface = material_interface(application->material);
                        if (!interface)
                            return;
                        const auto declaration =
                            std::ranges::find(interface->parameters, driver.parameter,
                                              &MaterialParameterDeclaration::name);
                        if (declaration == interface->parameters.end() ||
                            declaration->type != MaterialParameterType::Float ||
                            declaration->renderer_binding)
                            return;
                        const auto binding =
                            std::ranges::find(application->parameters, driver.parameter,
                                              &MaterialApplicationParameterOverride::name);
                        if (binding != application->parameters.end() &&
                            binding->type == MaterialParameterType::Float &&
                            std::holds_alternative<MaterialApplicationLiteralSource>(
                                binding->source))
                            ++matches;
                    };
                    check(node.flatten_material);
                    for (const auto& attachment : node.attachments)
                        std::visit(
                            [&](const auto& feature) {
                                if constexpr (requires { feature.material; })
                                    check(feature.material);
                            },
                            attachment);
                    if (matches != 1)
                        error("spatial.invalid_reactive_material_parameter",
                              "Reactive Driver requires one explicitly bound, non-renderer-owned "
                              "float Material Parameter on its Stage Node.",
                              item(location + "/reactiveDrivers", j) + "/parameter");
                }
                material(node.flatten_material, location + "/flattenMaterialApplication");
                if (node.canvas_layout) {
                    require(m_layouts, node.canvas_layout->layout, "layout",
                            location + "/canvasLayout/layout");
                    if (const auto layout = std::ranges::find(
                            m_input.layouts, node.canvas_layout->layout, &LayoutResource::id);
                        layout != m_input.layouts.end()) {
                        const bool has_feed_rml =
                            std::holds_alternative<InlineLayoutSource>(layout->rml) &&
                            rml_has_camera_feed_element(
                                std::get<InlineLayoutSource>(layout->rml).text);
                        if (!layout->contract.feeds.empty() || has_feed_rml)
                            error("layout.camera_feed_unsupported_context",
                                  "Canvas Layouts cannot declare feed ports or embed "
                                  "<nt-camera-feed> elements.",
                                  location + "/canvasLayout/layout");
                    }
                }
                for (const auto& attachment : node.attachments) {
                    if (const auto* visual = std::get_if<core::Visual>(&attachment)) {
                        if (visual->source)
                            validate_visual(*visual->source, location + "/visual", true);
                        material(visual->material, location + "/materialApplication");
                    } else if (const auto* mesh = std::get_if<Mesh>(&attachment)) {
                        if (mesh->texture)
                            image(*mesh->texture, location + "/mesh/texture");
                        material(mesh->material, location + "/mesh/materialApplication");
                        if (mesh->material) {
                            const auto* interface = material_interface(mesh->material->material);
                            if (interface && interface->role != MaterialRole::Engine3D)
                                error("compiled_project.mesh_material_role_mismatch",
                                      "World Mesh requires an Engine3D Material.",
                                      location + "/mesh/materialApplication/material");
                        }
                    } else if (const auto* model = std::get_if<Model>(&attachment)) {
                        auto metadata = std::pair{model->ozz_clip_count, model->structure_hash};
                        auto [entry, inserted] = model_metadata.emplace(model->asset, metadata);
                        if (!inserted && entry->second != metadata)
                            error("model.inconsistent_metadata",
                                  "Conflicting metadata for the same Model Asset.",
                                  location + "/model");
                        const auto* resource = asset(model->asset);
                        if (!resource || resource->kind != AssetKind::Model)
                            error("model.asset_kind", "Model must reference a Model Asset.",
                                  location + "/model/asset");
                        else if (resource->model_vrm && resource->model_vrm->animation_only)
                            error("model.animation_only_asset",
                                  "Animation-only VRMA cannot be mounted.",
                                  location + "/model/asset");
                        for (const auto& clip : model->initial_clips)
                            if (clip.clip_asset) {
                                const auto* external = asset(*clip.clip_asset);
                                if (!external || external->kind != AssetKind::Model)
                                    error("model.asset_kind",
                                          "External Model Clip must reference a Model Asset.",
                                          location + "/model/clips/clipAsset");
                            }
                        if (model->playback_catalog)
                            for (const auto& [id, clips] :
                                 model->playback_catalog->external_clips) {
                                const auto* external = asset(id);
                                if (!external || external->kind != AssetKind::Model)
                                    error("model.asset_kind",
                                          "External clip catalog must reference a Model Asset.",
                                          location + "/model/playbackCatalog/externalClips/" +
                                              id.text());
                            }
                        for (const auto& [slot, texture] : model->textures) {
                            (void)slot;
                            image(texture, location + "/model/textures");
                        }
                        for (const auto& [slot, override] : model->material_overrides) {
                            (void)slot;
                            material(override.application, location + "/model/materialOverrides");
                            if (override.application) {
                                const auto* interface =
                                    material_interface(override.application->material);
                                if (const auto valid =
                                        validate_model_slot_application(*model, slot, interface);
                                    !valid)
                                    for (const auto& diagnostic : valid.error())
                                        error(diagnostic.code, diagnostic.message,
                                              location + "/model/materialOverrides");
                            }
                        }
                    } else if (const auto* region = std::get_if<InputRegion>(&attachment)) {
                        if (region->cursor && region->cursor->kind == CursorTargetKind::Named &&
                            std::ranges::none_of(m_input.settings.cursors.named,
                                                 [&](const auto& cursor) {
                                                     return cursor.id == region->cursor->named_id;
                                                 }))
                            error("compiled_project.unresolved_nested_reference",
                                  "Input Region references an unknown named cursor.",
                                  location + "/inputRegion/cursor");
                        validate_hotspot_common(Condition{}, region->highlight,
                                                location + "/inputRegion");
                        if (const auto* highlight =
                                std::get_if<MaterialHotspotHighlight>(&region->highlight))
                            for (const auto& parameter : highlight->material_parameters)
                                if (std::holds_alternative<MaterialApplicationPropertySource>(
                                        parameter.source))
                                    error("spatial.unresolved_region_highlight_property",
                                          "Stage Input Region highlight requires a literal or "
                                          "standard facet.",
                                          location + "/inputRegion/highlight");
                        if (region->alpha_mask)
                            image(*region->alpha_mask, location + "/inputRegion/alphaMask");
                        if (region->mask_mode == InputMaskMode::Indexed && region->alpha_mask) {
                            const auto* mask = asset(*region->alpha_mask);
                            if (mask)
                                validate_indexed_mask_sampling(*mask,
                                                               location + "/inputRegion/alphaMask");
                        }
                        if (!region->target)
                            continue;
                        const auto target_path = location + "/inputRegion/target";
                        if (const auto* subject = std::get_if<InteractionSubject>(&*region->target))
                            validate_interaction_subject(*subject, target_path, "/feature");
                        else {
                            const auto& target = std::get<RoomExitRef>(*region->target);
                            if (!room(target.room))
                                require(m_rooms, target.room, "room", target_path + "/room");
                            else if (!exit(target))
                                error("compiled_project.unresolved_nested_reference",
                                      "Input Region target does not identify an exit in its owning "
                                      "Room.",
                                      target_path + "/exit");
                        }
                    } else if (const auto* compositing = std::get_if<Compositing>(&attachment)) {
                        if (compositing->emission && compositing->emission->mask)
                            image(compositing->emission->mask->image,
                                  location + "/compositing/emission/mask/image");
                        if (compositing->mask && compositing->mask->image())
                            image(*compositing->mask->image(),
                                  location + "/compositing/mask/image");
                    } else if (const auto* source = std::get_if<AudioSource>(&attachment)) {
                        const auto* resource = asset(source->asset);
                        if (!resource || resource->kind != AssetKind::Audio)
                            error("compiled_project.stage_audio_asset",
                                  "Audio Source requires an audio Asset.",
                                  location + "/audioSource/asset");
                    } else if (const auto* simulation =
                                   std::get_if<SimulationAttachment>(&attachment)) {
                        const auto where = location + "/simulationSurface/material";
                        material(simulation->material, where);
                        const auto* interface = material_interface(simulation->material.material);
                        if (interface && interface->role != MaterialRole::Simulation)
                            error("compiled_project.simulation_material_role_mismatch",
                                  "Simulation Surface requires a Simulation Material.",
                                  where + "/material");
                    } else if (const auto* emitter = std::get_if<ParticleEmitter>(&attachment)) {
                        const auto check = [&](const MaterialApplication& application,
                                               std::string_view field, MaterialRole role,
                                               const char* message) {
                            const auto where = location + "/particleEmitter/" + std::string(field);
                            material(application, where);
                            const auto* interface = material_interface(application.material);
                            if (interface && interface->role != role)
                                error("compiled_project.particle_material_role_mismatch", message,
                                      where + "/material");
                        };
                        check(emitter->process_material, "processMaterial",
                              MaterialRole::ParticleProcess,
                              "Particle Emitter processMaterial requires a particle-process "
                              "Material.");
                        check(emitter->draw_material, "drawMaterial", MaterialRole::ParticleDraw,
                              "Particle Emitter drawMaterial requires a particle-draw Material.");
                    } else if (const auto* deformation = std::get_if<Deformation>(&attachment)) {
                        if (deformation->influence)
                            image(deformation->influence->image,
                                  location + "/deformation/influence/image");
                    } else if (const auto* drop = std::get_if<DropSurface>(&attachment)) {
                        std::visit(
                            [&](const auto& geometry) {
                                using G = std::decay_t<decltype(geometry)>;
                                if constexpr (std::is_same_v<G, CanvasDropRegion> ||
                                              std::is_same_v<G, WorldDropPlane>)
                                    if (geometry.region.mask)
                                        image(*geometry.region.mask,
                                              location + "/dropSurface/mask");
                                if constexpr (std::is_same_v<G, CanvasDropRegion>)
                                    if (geometry.depth)
                                        image(geometry.depth->image,
                                              location + "/dropSurface/depthMask/image");
                            },
                            drop->geometry);
                    } else if (const auto* text = std::get_if<StageText>(&attachment)) {
                        if (text->style && !m_input.typography.styles.contains(*text->style))
                            error("typography.unknown_style", "Unknown Stage Text Style.",
                                  location + "/text/style");
                        validate_text(text->content, location + "/text/content", true);
                    } else if (const auto* surface = std::get_if<LayoutSurface>(&attachment)) {
                        require(m_layouts, surface->layout, "layout",
                                location + "/layoutSurface/layout");
                        if (const auto layout = std::ranges::find(m_input.layouts, surface->layout,
                                                                  &LayoutResource::id);
                            layout != m_input.layouts.end()) {
                            const bool has_feed_rml =
                                std::holds_alternative<InlineLayoutSource>(layout->rml) &&
                                rml_has_camera_feed_element(
                                    std::get<InlineLayoutSource>(layout->rml).text);
                            if (!layout->contract.feeds.empty() || has_feed_rml)
                                error("layout.camera_feed_unsupported_context",
                                      "LayoutSurface documents cannot declare feed ports or embed "
                                      "<nt-camera-feed> elements.",
                                      location + "/layoutSurface/layout");
                        }
                        if (!valid_layout_surface_size(surface->width, surface->height))
                            error("spatial.invalid_layout_surface_size",
                                  "LayoutSurface requires integral positive width and height "
                                  "within 8192 per axis and 16777216 pixels.",
                                  location + "/layoutSurface");
                        material(surface->material,
                                 location + "/layoutSurface/materialApplication");
                    } else if (const auto* controller =
                                   std::get_if<StageControllerAttachment>(&attachment)) {
                        const auto base = location + "/controller";
                        require(m_scripts, controller->script, "script", base + "/script");
                        if (controller->hud_layout) {
                            require(m_layouts, *controller->hud_layout, "layout",
                                    base + "/hudLayout");
                            const auto layout = std::ranges::find(
                                m_input.layouts, *controller->hud_layout, &LayoutResource::id);
                            if (layout != m_input.layouts.end() && !layout->contract.hud)
                                error("stage.hud_layout_without_contract",
                                      "A Controller's hudLayout must declare contract.hud.",
                                      base + "/hudLayout");
                        }
                        for (const auto* deps :
                             {&controller->dependencies, &controller->inferred_dependencies}) {
                            const bool inferred = deps == &controller->inferred_dependencies;
                            const auto path =
                                base + (inferred ? "/inferredDependencies" : "/dependencies");
                            for (const auto& id : deps->assets) {
                                if (inferred)
                                    image(id, path + "/assets");
                                else
                                    require(m_assets, id, "asset", path + "/assets");
                            }
                            for (const auto& id : deps->audio) {
                                require(m_assets, id, "asset", path + "/audio");
                                if (const auto* source = asset(id);
                                    source && source->kind != AssetKind::Audio)
                                    error("compiled_project.invalid_asset_kind",
                                          "Controller audio dependency must be an Audio Asset.",
                                          path + "/audio");
                            }
                            for (const auto& id : deps->models) {
                                require(m_assets, id, "asset", path + "/models");
                                if (const auto* source = asset(id);
                                    source && source->kind != AssetKind::Model)
                                    error("compiled_project.invalid_asset_kind",
                                          "Controller model dependency must be a Model Asset.",
                                          path + "/models");
                            }
                            for (const auto& id : deps->animations)
                                require(m_animations, id, "animation", path + "/animations");
                            for (const auto& id : deps->materials)
                                require(m_material_interfaces, id, "material interface",
                                        path + "/materials");
                            for (const auto& id : deps->text_styles)
                                if (!m_input.typography.styles.contains(id))
                                    error("typography.unknown_style",
                                          "Unknown Controller Text Style.", path + "/textStyles");
                        }
                        if (controller->activity_contract)
                            for (const auto& [name, type] : controller->activity_contract->inputs)
                                for (const auto& id : type.allowed_styles)
                                    if (!m_input.typography.styles.contains(id))
                                        error("typography.unknown_style",
                                              "Unknown activity input Text Style.",
                                              composition_pointer_child(
                                                  base + "/activityContract/inputs", name));
                    }
                }
                self(self, node.children, location + "/children", depth + 1);
            }
        };
        const auto property_inputs = [&](const auto& self, const std::vector<StageNode>& values,
                                         const std::string& path, bool in_composition) -> void {
            for (std::size_t i = 0; i < values.size(); ++i) {
                const auto& node = values[i];
                const auto location = item(path, i);
                self(self, node.children, location + "/children", in_composition);
                if (node.input_properties.empty())
                    continue;
                const auto composition = node.composition
                                             ? m_input.spatial->compositions.find(*node.composition)
                                             : m_input.spatial->compositions.end();
                for (const auto& [name, id] : node.input_properties) {
                    const auto input_path = composition_pointer_child(location + "/inputs", name);
                    if (in_composition) {
                        error("composition.property_input_owner",
                              "Only a mount on a Stage may read a Property. Declare a Composition "
                              "input and bind it instead.",
                              input_path);
                        continue;
                    }
                    if (composition == m_input.spatial->compositions.end())
                        continue; // Expansion reports a missing mount or Composition.
                    const auto& inputs = composition->second.contract.inputs;
                    const auto input = inputs.find(name);
                    if (input == inputs.end()) {
                        error("composition.unknown_override_input",
                              "Unknown Composition input '" + name + "'.", input_path);
                        continue;
                    }
                    const auto* declaration = property(id);
                    if (!declaration) {
                        require(m_properties, id, "property", input_path + "/property");
                        continue;
                    }
                    if (!declaration->is_global()) {
                        error("compiled_project.property_scope_mismatch",
                              "Composition input requires a Global Property.",
                              input_path + "/property");
                        continue;
                    }
                    const auto type = property_composition_type(declaration->value_type());
                    if (!type || !composition_type_assignable(*type, input->second.type))
                        error("composition.property_input_type",
                              "Global Property type is incompatible with the input.",
                              input_path + "/property");
                }
            }
        };
        std::size_t index = 0;
        for (const auto& entry : m_input.spatial->stages) {
            const auto path = item("/stages", index++);
            for (std::size_t i = 0; i < entry.second.motion_tracks.size(); ++i)
                check_motion_assets(entry.second.motion_tracks[i], item(path + "/motionTracks", i));
            nodes(nodes, entry.second.nodes, path + "/nodes", 0);
            property_inputs(property_inputs, entry.second.nodes, path + "/nodes", false);
            for (std::size_t i = 0; i < entry.second.outputs.size(); ++i) {
                const auto& chain = entry.second.outputs[i].postprocess;
                const auto chain_path = item(path + "/outputs", i) + "/postprocess";
                if (chain.size() > max_stage_output_postprocess_passes)
                    error("spatial.postprocess_limit",
                          "Stage output supports at most four postprocess passes.", chain_path);
                for (std::size_t j = 0; j < chain.size(); ++j) {
                    const auto& pass = chain[j];
                    const auto pass_path = item(chain_path, j);
                    const auto* interface = material_interface(pass.material);
                    if (!interface || interface->role != MaterialRole::Postprocess)
                        error("spatial.postprocess_material_role",
                              "Stage output requires a postprocess Material.",
                              pass_path + "/material");
                    std::set<std::string> names;
                    for (const auto& parameter : pass.parameters) {
                        const auto parameter_path = pass_path + "/parameters/" + parameter.name;
                        if (!names.insert(parameter.name).second)
                            error("spatial.postprocess_parameter",
                                  "Expected a unique Material parameter.", parameter_path);
                        if (const auto* literal =
                                std::get_if<MaterialApplicationLiteralSource>(&parameter.source)) {
                            if (!material_value_matches(parameter.type, literal->value))
                                error("spatial.postprocess_parameter",
                                      "Expected a literal matching the parameter type.",
                                      parameter_path);
                        } else if (const auto* bound =
                                       std::get_if<MaterialApplicationPropertySource>(
                                           &parameter.source)) {
                            // A reusable Stage has no Property owner, so only globals resolve.
                            const auto* declaration = property(bound->property);
                            if (!declaration)
                                require(m_properties, bound->property, "property", parameter_path);
                            else if (!declaration->is_global())
                                error("compiled_project.property_scope_mismatch",
                                      "Stage output binding requires a Global Property.",
                                      parameter_path);
                            else if (!material_property_matches(parameter.type,
                                                                declaration->value_type()))
                                error("spatial.postprocess_parameter",
                                      "Global Property type is incompatible with the parameter.",
                                      parameter_path);
                        } else if (parameter.type != MaterialParameterType::Float)
                            error("spatial.postprocess_parameter",
                                  "Standard facets require a float parameter.", parameter_path);
                        if (interface) {
                            const auto declaration =
                                std::ranges::find(interface->parameters, parameter.name,
                                                  &MaterialParameterDeclaration::name);
                            if (declaration == interface->parameters.end() ||
                                declaration->renderer_binding ||
                                declaration->type != parameter.type)
                                error("spatial.postprocess_parameter",
                                      "Expected a matching author-owned Material parameter.",
                                      parameter_path);
                        }
                    }
                    names.clear();
                    for (const auto& texture : pass.textures) {
                        const auto texture_path = pass_path + "/textures/" + texture.name;
                        if (!names.insert(texture.name).second || texture.name == "s_texColor")
                            error("spatial.postprocess_texture",
                                  "Expected a unique author-owned texture sampler.", texture_path);
                        image(texture.source, texture_path + "/source");
                    }
                }
            }
            if (stage_has_hdr_output(entry.second.outputs)) {
                std::set<std::string> reported_hdr_materials;
                const auto check_hdr_material = [&](const std::optional<MaterialApplication>& app,
                                                    const std::string& location) {
                    if (!app)
                        return;
                    const auto* interface = material_interface(app->material);
                    if (!interface)
                        return;
                    if ((interface->role == MaterialRole::Engine2D ||
                         interface->role == MaterialRole::Engine3D ||
                         interface->role == MaterialRole::ParticleDraw) &&
                        interface->shader_output != MaterialShaderOutput::SdrAndLinearHdr &&
                        reported_hdr_materials.insert(location).second)
                        error("spatial.hdr_incompatible_material",
                              "Linear HDR output requires a Material certified for "
                              "sdr-and-linear-hdr.",
                              location + "/material");
                };
                for (const auto& output : entry.second.outputs) {
                    if (output.color_pipeline != ColorPipeline::Hdr)
                        continue;
                    std::set<StageNodeAddress> excluded;
                    if (const auto* surface = std::get_if<SurfaceOutput>(&output.target))
                        excluded.insert(surface->exclude.begin(), surface->exclude.end());
                    const auto walk_hdr = [&](auto& self, const std::vector<StageNode>& list,
                                              const std::string& base,
                                              const std::vector<StageNodePath>& instances,
                                              const StageNodePath& prefix, int depth) -> void {
                        if (depth > 64)
                            return;
                        for (std::size_t i = 0; i < list.size(); ++i) {
                            const auto& node = list[i];
                            StageNodePath next_path = prefix;
                            next_path.push_back(node.id);
                            StageNodeAddress address{instances, next_path};
                            if (excluded.contains(address))
                                continue;
                            const auto location = item(base, i);
                            check_hdr_material(node.flatten_material,
                                               location + "/flattenMaterialApplication");
                            for (const auto& attachment : node.attachments) {
                                if (const auto* visual = std::get_if<core::Visual>(&attachment)) {
                                    check_hdr_material(visual->material,
                                                       location + "/materialApplication");
                                } else if (const auto* mesh = std::get_if<Mesh>(&attachment)) {
                                    check_hdr_material(mesh->material,
                                                       location + "/mesh/materialApplication");
                                } else if (const auto* model = std::get_if<Model>(&attachment)) {
                                    for (const auto& [slot, override] : model->material_overrides) {
                                        (void)slot;
                                        check_hdr_material(override.application,
                                                           location + "/model/materialOverrides");
                                    }
                                } else if (const auto* surface =
                                               std::get_if<LayoutSurface>(&attachment)) {
                                    check_hdr_material(surface->material,
                                                       location +
                                                           "/layoutSurface/materialApplication");
                                } else if (const auto* emitter =
                                               std::get_if<ParticleEmitter>(&attachment)) {
                                    check_hdr_material(emitter->draw_material,
                                                       location + "/particleEmitter/drawMaterial");
                                }
                            }
                            if (node.composition) {
                                if (const auto found =
                                        m_input.spatial->compositions.find(*node.composition);
                                    found != m_input.spatial->compositions.end()) {
                                    auto next_instances = instances;
                                    next_instances.push_back(next_path);
                                    self(self, found->second.nodes, location + "/composition/nodes",
                                         next_instances, {}, depth + 1);
                                }
                            }
                            self(self, node.children, location + "/children", instances, next_path,
                                 depth + 1);
                        }
                    };
                    walk_hdr(walk_hdr, entry.second.nodes, path + "/nodes", {}, {}, 0);
                }
            }
            std::set<StageCastEntryId> ids;
            std::set<std::pair<StageNodePath, CharacterId>> slots;
            for (std::size_t i = 0; i < entry.second.cast.size(); ++i) {
                const auto& cast = entry.second.cast[i];
                const auto cast_path = item(path + "/cast", i);
                if (!ids.insert(cast.id).second || !slots.emplace(cast.node, cast.character).second)
                    error("compiled_project.duplicate_stage_cast",
                          "Stage cast ID and Character/slot pairs must be unique.", cast_path);
                if (!find_stage_slot(entry.second, cast.node))
                    error("compiled_project.invalid_stage_cast_slot",
                          "Stage cast requires a public Stage Node slot.", cast_path + "/node");
                require(m_characters, cast.character, "character", cast_path + "/character");
                validate_condition(cast.condition, cast_path + "/condition");
                const auto character = m_characters.find(cast.character);
                if (character == m_characters.end())
                    continue;
                const auto& definition = m_input.characters[character->second];
                const auto profile = std::ranges::find(
                    definition.profiles, cast.profile_id.value_or(definition.defaults.profile_id),
                    &CharacterPresentationProfile::id);
                if (profile == definition.profiles.end())
                    error("compiled_project.unresolved_nested_reference",
                          "Stage cast profile is absent from its Character.",
                          cast_path + "/profileId");
                else if (profile->model && entry.second.space != StageSpace::World3D)
                    error("character.model.canvas", "Model Character requires a World3D Stage.",
                          cast_path + "/profileId");
                if (cast.pose_id && profile != definition.profiles.end() &&
                    std::ranges::none_of(
                        profile->poses, [&](const auto& pose) { return pose.id == *cast.pose_id; }))
                    error("compiled_project.unresolved_nested_reference",
                          "Stage cast pose is absent from its selected profile.",
                          cast_path + "/poseId");
                if (cast.expression_id &&
                    std::ranges::none_of(definition.expressions, [&](const auto& expression) {
                        return expression.id == *cast.expression_id;
                    }))
                    error("compiled_project.unresolved_nested_reference",
                          "Stage cast expression is absent from its Character.",
                          cast_path + "/expressionId");
                if (cast.appearance_id &&
                    std::ranges::none_of(definition.appearances, [&](const auto& appearance) {
                        return appearance.id == *cast.appearance_id;
                    }))
                    error("compiled_project.unresolved_nested_reference",
                          "Stage cast appearance is absent from its Character.",
                          cast_path + "/appearanceId");
                if (cast.idle_id && std::ranges::none_of(definition.idles, [&](const auto& idle) {
                        return idle.id == *cast.idle_id;
                    }))
                    error("compiled_project.unresolved_nested_reference",
                          "Stage cast idle is absent from its Character.", cast_path + "/idleId");
            }
            const auto check_cast_socket_profile = [&](const CharacterDefinition& definition,
                                                       const StageCastEntry& cast,
                                                       const ModelSocket& socket,
                                                       const std::string& socket_path,
                                                       const std::string& profile_context) {
                const auto profile_id = cast.profile_id.value_or(definition.defaults.profile_id);
                const auto profile = std::ranges::find(definition.profiles, profile_id,
                                                       &CharacterPresentationProfile::id);
                if (profile == definition.profiles.end() || !profile->model)
                    return;
                const auto& header = *profile->model;
                const auto* resource = asset(header.asset);
                if (!resource || resource->kind != AssetKind::Model || !resource->model_spawn)
                    return;
                auto selected = select_spawn_model(
                    *resource->model_spawn,
                    header.scene ? std::optional<std::string_view>{*header.scene} : std::nullopt,
                    header.roots, {}, {}, {});
                if (!selected || !selected.value().playback_catalog)
                    return;
                auto model = std::move(selected).value();
                if (!apply_character_model_humanoid_profile(model, header))
                    return;
                auto& catalog = *model.playback_catalog;
                const auto block_clip = [&](const std::string& key,
                                            const std::optional<AssetId>& library) {
                    const auto index = model.resolve_clip(key, library);
                    const auto* clip = index ? model.clip_definition(*index, library) : nullptr;
                    if (clip)
                        for (const auto channel : clip->channels)
                            catalog.blocked_tracking_nodes.insert(channel.node);
                };
                for (const auto& candidate : profile->poses)
                    if (candidate.model && candidate.model->clip)
                        block_clip(*candidate.model->clip, candidate.model->clip_asset);
                for (const auto& candidate : definition.idles)
                    for (const auto& mapping : candidate.profiles)
                        if (mapping.profile_id == profile->id)
                            block_clip(mapping.clip.clip, mapping.clip.clip_asset);
                for (const auto& candidate : definition.expressions)
                    for (const auto& axis : candidate.profiles)
                        if (axis.profile_id == profile->id && axis.model && axis.model->clip)
                            block_clip(*axis.model->clip, axis.model->clip_asset);
                for (const auto& gesture : definition.gestures)
                    for (const auto& mapping : gesture.profiles)
                        if (mapping.profile_id == profile->id && mapping.model_clip)
                            block_clip(mapping.model_clip->clip, mapping.model_clip->clip_asset);
                if (!resolve_model_socket_node(model, socket))
                    error("model.socket_target",
                          "Cast Model Socket target '" + socket.key +
                              "' is missing or has blocked tracking ancestry in 3D profile '" +
                              profile->id.text() + "'" + profile_context + ".",
                          socket_path);
            };
            const auto walk_cast_sockets = [&](const auto& self, const std::vector<StageNode>& list,
                                               const StageNodePath& parent_path,
                                               const std::string& base) -> void {
                for (std::size_t i = 0; i < list.size(); ++i) {
                    const auto& node = list[i];
                    const auto node_path = item(base, i);
                    if (node.model_socket && node.model_socket->cast) {
                        const auto socket_path = node_path + "/modelSocket";
                        const auto cast = std::ranges::find(
                            entry.second.cast, *node.model_socket->cast, &StageCastEntry::id);
                        if (entry.second.space != StageSpace::World3D)
                            error("model.socket_parent",
                                  "A cast Model Socket requires a World3D Stage.",
                                  socket_path + "/cast");
                        else if (parent_path.empty() || cast == entry.second.cast.end() ||
                                 cast->node != parent_path)
                            error("model.socket_cast",
                                  "A cast Model Socket requires its Stage Cast entry on the "
                                  "immediate parent anchor.",
                                  socket_path + "/cast");
                        else if (const auto character = m_characters.find(cast->character);
                                 character != m_characters.end())
                            check_cast_socket_profile(m_input.characters[character->second], *cast,
                                                      *node.model_socket, socket_path, "");
                    }
                    auto next = parent_path;
                    next.push_back(node.id);
                    self(self, node.children, next, node_path + "/children");
                }
            };
            walk_cast_sockets(walk_cast_sockets, entry.second.nodes, {}, path + "/nodes");
        }
        index = 0;
        for (const auto& entry : m_input.spatial->compositions) {
            const auto path = item("/compositions", index++);
            for (std::size_t i = 0; i < entry.second.motion_tracks.size(); ++i)
                check_motion_assets(entry.second.motion_tracks[i], item(path + "/motionTracks", i));
            nodes(nodes, entry.second.nodes, path + "/nodes", 0);
            property_inputs(property_inputs, entry.second.nodes, path + "/nodes", true);
            const auto reject_cast_sockets = [&](const auto& self,
                                                 const std::vector<StageNode>& list,
                                                 const std::string& base) -> void {
                for (std::size_t i = 0; i < list.size(); ++i) {
                    const auto node_path = item(base, i);
                    if (list[i].model_socket && list[i].model_socket->cast)
                        error("model.socket_cast",
                              "A cast Model Socket cannot be used inside a Composition.",
                              node_path + "/modelSocket/cast");
                    self(self, list[i].children, node_path + "/children");
                }
            };
            reject_cast_sockets(reject_cast_sockets, entry.second.nodes, path + "/nodes");
        }
        index = 0;
        for (const auto& [id, track] : m_input.spatial->motion_tracks)
            check_motion_assets(track, item("/motionTracks", index++));
        const auto validate_bindings = [&](const compiled::RoomDefinition& room,
                                           const std::vector<RoomStageMount>& mounts,
                                           const std::string& base) {
            for (std::size_t i = 0; i < mounts.size(); ++i) {
                const auto& mount = mounts[i];
                std::set<std::pair<StageNodeAddress, InputRegionId>> seen;
                for (std::size_t j = 0; j < mount.region_bindings.size(); ++j) {
                    const auto& binding = mount.region_bindings[j];
                    const auto path = item(item(base, i) + "/regionBindings", j);
                    const auto* node =
                        find_mounted_stage_node(*m_input.spatial, mount, binding.node);
                    if (!seen.emplace(binding.node, binding.region).second || !node ||
                        !std::ranges::any_of(node->attachments, [&](const auto& attachment) {
                            const auto* region = std::get_if<InputRegion>(&attachment);
                            return region && region->id == binding.region && !region->signal &&
                                   !region->target;
                        }))
                        error("spatial.invalid_region_binding",
                              "Binding requires one unique neutral mounted Input Region.", path);
                    std::visit(
                        [&](const auto& target) {
                            using T = std::decay_t<decltype(target)>;
                            if constexpr (std::is_same_v<T, HotspotOwnerFeatureTarget>) {
                                if (std::ranges::none_of(room.features, [&](const auto& value) {
                                        return value.identity.id == target.feature_id;
                                    }))
                                    error("spatial.invalid_region_target",
                                          "Room Feature target is missing.", path + "/target");
                            } else if constexpr (std::is_same_v<T, HotspotSubjectTarget>) {
                                validate_interaction_subject(target.subject,
                                                             path + "/target/subject");
                            } else if constexpr (std::is_same_v<T, RoomExitHotspotTarget>) {
                                if (std::ranges::none_of(room.exits, [&](const auto& value) {
                                        return value.id == target.exit_id;
                                    }))
                                    error("spatial.invalid_region_target",
                                          "Room Exit target is missing.", path + "/target");
                            }
                        },
                        binding.target);
                }
            }
        };
        for (const auto& room : m_input.rooms)
            if (const auto mounts = m_input.spatial->room_mounts.find(room.identity.id);
                mounts != m_input.spatial->room_mounts.end())
                validate_bindings(room, mounts->second,
                                  "/roomStageMounts/" + room.identity.id.text());
        for (const auto& archetype : m_input.archetypes)
            if (const auto* room = std::get_if<compiled::RoomDefinition>(&archetype.configuration))
                if (const auto stack = m_input.spatial->room_archetypes.find(archetype.id);
                    stack != m_input.spatial->room_archetypes.end())
                    validate_bindings(*room, stack->second.mounts,
                                      "/roomArchetypeStageMounts/" + archetype.id.text());
    }

    void validate_subject_selector(const SubjectSelector& selector, const std::string& path)
    {
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, TraitSubjectSelector>)
                    require(m_traits, value.trait, "Trait", path + "/trait");
                else if constexpr (std::is_same_v<T, InteractableDefinitionSubjectSelector>)
                    require(m_interactables, value.interactable_definition,
                            "interactable definition", path + "/interactableDefinition");
                else if constexpr (std::is_same_v<T, InteractableFeatureSubjectSelector>) {
                    require(m_interactables, value.interactable_definition,
                            "interactable definition", path + "/interactableDefinition");
                    const auto* definition = interactable_definition(value.interactable_definition);
                    if (definition != nullptr &&
                        std::ranges::find(definition->features, value.feature_id,
                                          [](const FeatureDefinition& feature) {
                                              return feature.identity.id;
                                          }) == definition->features.end())
                        error("compiled_project.unresolved_nested_reference",
                              "Reusable Interactable Feature selector does not identify a Feature "
                              "on its Interactable definition.",
                              path + "/featureId");
                } else if constexpr (std::is_same_v<T, ExactSubjectSelector>)
                    validate_interaction_subject(value.subject, path + "/subject");
            },
            selector);
    }

    template<class Definition>
    void validate_features(const Definition& owner, const std::string& path)
    {
        std::unordered_set<FeatureId> ids;
        for (std::size_t index = 0; index < owner.features.size(); ++index) {
            const auto& feature = owner.features[index];
            const auto feature_path = path + "/features/" + std::to_string(index);
            if (!ids.insert(feature.identity.id).second)
                error("compiled_project.duplicate_nested_id", "Duplicate Feature ID.",
                      feature_path + "/id");
            validate_assignments(feature, PropertyOwnerKind::Feature, feature_path);
            validate_inventories(feature.inventories, feature_path + "/inventories");
        }
    }

    void validate_hotspot_common(const Condition& condition, const HotspotHighlight& highlight,
                                 const std::string& path)
    {
        validate_condition(condition, path + "/condition");
        const auto* application = std::get_if<MaterialHotspotHighlight>(&highlight);
        if (!application)
            return;
        if (application->material.text().empty()) {
            error("compiled_project.invalid_hotspot_material",
                  "Hotspot Material reference must not be empty.", path + "/highlight/material");
            return;
        }
        const auto* material = material_interface(application->material);
        if (!material) {
            require(m_material_interfaces, application->material, "material interface",
                    path + "/highlight/material");
        } else if (material->role != MaterialRole::HotspotOverlay) {
            error("compiled_project.hotspot_material_role_mismatch",
                  "Hotspot highlight requires a hotspot-overlay Material.",
                  path + "/highlight/material");
        }
        for (std::size_t parameter_index = 0;
             parameter_index < application->material_parameters.size(); ++parameter_index) {
            const auto& parameter = application->material_parameters[parameter_index];
            const auto parameter_path =
                path + "/highlight/materialParameters/" + std::to_string(parameter_index);
            if (material) {
                const auto declaration =
                    std::ranges::find_if(material->parameters, [&](const auto& candidate) {
                        return candidate.name == parameter.name;
                    });
                if (declaration == material->parameters.end())
                    error("compiled_project.material_parameter_unknown_uniform",
                          "Hotspot Material Application names an undeclared Shader uniform.",
                          parameter_path + "/name");
                else if (declaration->renderer_binding)
                    error("compiled_project.material_parameter_renderer_bound",
                          "Renderer-bound uniforms cannot be occurrence-controlled.",
                          parameter_path + "/name");
                else if (declaration->type != parameter.type)
                    error("compiled_project.material_parameter_type_mismatch",
                          "Hotspot Material Application parameter type does not match its Shader "
                          "uniform.",
                          parameter_path + "/type");
            }
            if (const auto* literal =
                    std::get_if<MaterialApplicationLiteralSource>(&parameter.source);
                literal != nullptr && !material_value_matches(parameter.type, literal->value))
                error("compiled_project.material_application_literal_type_mismatch",
                      "Material Application literal value does not match its stored type.",
                      parameter_path + "/source/value");
            if (std::holds_alternative<MaterialApplicationStandardFacetSource>(parameter.source) &&
                parameter.type != MaterialParameterType::Float)
                error("compiled_project.material_application_standard_facet_type_mismatch",
                      "Standard Material facets require float parameters.",
                      parameter_path + "/source");
        }
        for (std::size_t texture_index = 0; texture_index < application->material_textures.size();
             ++texture_index) {
            const auto& texture = application->material_textures[texture_index];
            const auto texture_path =
                path + "/highlight/materialTextures/" + std::to_string(texture_index);
            if (texture.name == "s_hotspotImage" || texture.name == "s_hotspotMask")
                error("compiled_project.hotspot_renderer_texture_override",
                      "Hotspot renderer-owned image and mask samplers cannot be overridden.",
                      texture_path + "/name");
            require(m_assets, texture.source, "asset", texture_path + "/source");
            const auto* source = asset(texture.source);
            if (source && source->kind != AssetKind::Image)
                error("compiled_project.invalid_asset_kind",
                      "Material Application texture source must use an image Asset.",
                      texture_path + "/source");
        }
    }

    void validate_location(const InteractableLocation& location, const std::string& path)
    {
        if (const auto* room_location = std::get_if<RoomLocation>(&location))
            require(m_rooms, room_location->room, "room", path + "/room");
        else if (const auto* inventory_location = std::get_if<InventoryLocation>(&location))
            validate_inventory_ref(inventory_location->inventory, path + "/inventory");
    }

    void validate_character_location(const CharacterInitialWorldLocation& location,
                                     const std::string& path)
    {
        if (const auto* room_location = std::get_if<RoomLocation>(&location))
            require(m_rooms, room_location->room, "room", path + "/room");
    }

    void validate_transition(const RoomNavigationTransition& transition, const std::string& path)
    {
        if (transition.kind > TransitionKind::CameraTrack ||
            transition.easing > TransitionEasing::EaseInOut)
            error("compiled_project.invalid_navigation_transition",
                  "Unknown Room navigation kind or easing.", path);
        if (transition.kind == TransitionKind::Cut && transition.duration_ms != 0)
            error("compiled_project.invalid_navigation_transition",
                  "Cut transitions require zero duration.", path + "/durationMs");
        if (transition.kind != TransitionKind::Cut && transition.duration_ms == 0)
            error("compiled_project.invalid_navigation_transition",
                  "Animated transitions require a positive duration.", path + "/durationMs");
        if (transition.kind != TransitionKind::Fade && transition.color)
            error("compiled_project.invalid_navigation_transition",
                  "Only Fade transitions may specify a color.", path + "/color");
        if ((transition.kind == TransitionKind::Material) != transition.material.has_value())
            error("compiled_project.invalid_navigation_transition",
                  "Only Material transitions require a Material reference.", path + "/material");
        const bool camera = is_room_camera_transition(transition.kind);
        if ((transition.camera_stage && !camera) || (camera && transition.reset_continuous) ||
            ((transition.kind == TransitionKind::CameraTrack) !=
             transition.camera_track.has_value()))
            error("compiled_project.invalid_navigation_transition",
                  "Invalid retained Camera navigation fields.", path);
        if (transition.camera_stage) {
            const auto* spatial = m_input.spatial.get();
            if (!spatial || !spatial->stages.contains(*transition.camera_stage) ||
                spatial->stages.find(*transition.camera_stage)->second.continuity !=
                    StageContinuity::Continuous)
                error("room_navigation.camera_stage_not_retained",
                      "Camera navigation must name a continuous Stage.", path + "/stage");
        }
        if (transition.camera_track) {
            const auto* spatial = m_input.spatial.get();
            if (!spatial || !spatial->motion_tracks.contains(*transition.camera_track))
                error("room_navigation.camera_track_missing", "Missing Camera Motion Track.",
                      path + "/track");
            else {
                const auto& track = spatial->motion_tracks.find(*transition.camera_track)->second;
                auto checked = validate_room_camera_track(track);
                if (!checked)
                    for (const auto& diagnostic : checked.error())
                        error(diagnostic.code, diagnostic.message, path + "/track");
            }
        }
        if (transition.material) {
            const auto* material = material_interface(*transition.material);
            if (!material || material->role != MaterialRole::Transition)
                error("compiled_project.transition_material_role_mismatch",
                      "Room navigation requires a Transition Material.", path + "/material");
            else
                for (const auto& id : material->texture_assets) {
                    require(m_assets, id, "asset", path + "/material");
                    if (const auto* source = asset(id); source && source->kind != AssetKind::Image)
                        error("compiled_project.invalid_asset_kind",
                              "Transition Material textures require Image Assets.",
                              path + "/material");
                }
        }
    }

    void
    validate_gameplay_commands(const std::vector<GameplayCommand>& commands,
                               const std::string& path,
                               const std::unordered_set<VerbSlotId>* interaction_slots = nullptr)
    {
        std::unordered_set<InteractionInstructionId> command_ids;
        CommandResultKinds initial_results;

        const auto validate_sequence =
            [&](const auto& self, const std::vector<GameplayCommand>& sequence,
                const std::string& sequence_path, CommandResultKinds& results) -> void {
            const auto validate_result = [&](const CommandResultOperand& result,
                                             std::initializer_list<CommandResultKind> allowed,
                                             const std::string& operand_path) {
                const auto found = results.find(result.binding_id);
                if (found == results.end()) {
                    error("compiled_project.command_result_out_of_scope",
                          "Gameplay Command references result binding '" +
                              result.binding_id.text() + "' before it is definitely bound.",
                          operand_path + "/bindingId");
                    return;
                }
                if (std::find(allowed.begin(), allowed.end(), found->second) == allowed.end())
                    error("compiled_project.command_result_type_mismatch",
                          "Gameplay Command uses " +
                              std::string(command_result_kind_name(found->second)) +
                              " result binding '" + result.binding_id.text() +
                              "' in an incompatible operand.",
                          operand_path + "/bindingId");
            };
            const auto validate_slot = [&](const InteractionSlotOperand& slot,
                                           const std::string& operand_path) {
                if (interaction_slots == nullptr || !interaction_slots->contains(slot.slot_id))
                    error("compiled_project.command_slot_out_of_scope",
                          "Gameplay Command references Interaction slot '" + slot.slot_id.text() +
                              "' outside its host scope.",
                          operand_path + "/slotId");
            };
            const auto validate_identity = [&](const GameplayIdentityOperand& operand,
                                               const std::string& operand_path) {
                std::visit(
                    [&](const auto& exact) {
                        using T = std::decay_t<decltype(exact)>;
                        if constexpr (std::is_same_v<T, RoomId>)
                            require(m_rooms, exact, "room", operand_path + "/room");
                        else if constexpr (std::is_same_v<T, CharacterId>)
                            require(m_characters, exact, "character", operand_path + "/character");
                        else if constexpr (std::is_same_v<T, InteractableInstanceId>)
                            require(m_interactable_instances, exact, "interactable instance",
                                    operand_path + "/interactable");
                        else if constexpr (std::is_same_v<T, RoomFeatureRef>) {
                            require(m_rooms, exact.room, "room", operand_path + "/room");
                            if (room(exact.room) && !feature(exact))
                                error("compiled_project.unresolved_feature",
                                      "Gameplay Command references an unknown Room Feature.",
                                      operand_path);
                        } else if constexpr (std::is_same_v<T, InteractableFeatureRef>) {
                            require(m_interactable_instances, exact.interactable,
                                    "interactable instance", operand_path + "/interactable");
                            if (interactable(exact.interactable) && !feature(exact))
                                error("compiled_project.unresolved_feature",
                                      "Gameplay Command references an unknown Interactable "
                                      "Feature.",
                                      operand_path);
                        } else if constexpr (std::is_same_v<T, InteractionSlotOperand>)
                            validate_slot(exact, operand_path);
                        else if constexpr (std::is_same_v<T, InterruptPayloadOperand>)
                            validate_interrupt_instance(exact, operand_path);
                        else if constexpr (std::is_same_v<T, CommandResultOperand>)
                            validate_result(exact,
                                            {CommandResultKind::Room, CommandResultKind::Character,
                                             CommandResultKind::Interactable},
                                            operand_path);
                    },
                    operand);
            };
            const auto validate_interactable_operand = [&](const InteractableOperand& operand,
                                                           const std::string& operand_path) {
                std::visit(
                    [&](const auto& exact) {
                        using T = std::decay_t<decltype(exact)>;
                        if constexpr (std::is_same_v<T, InteractableInstanceId>)
                            require(m_interactable_instances, exact, "interactable instance",
                                    operand_path + "/interactable");
                        else if constexpr (std::is_same_v<T, InteractionSlotOperand>)
                            validate_slot(exact, operand_path);
                        else if constexpr (std::is_same_v<T, InterruptPayloadOperand>)
                            validate_interrupt_instance(exact, operand_path);
                        else
                            validate_result(exact, {CommandResultKind::Interactable}, operand_path);
                    },
                    operand);
            };
            const auto validate_location_subject = [&](const LocationSubjectOperand& operand,
                                                       const std::string& operand_path) {
                std::visit(
                    [&](const auto& exact) {
                        using T = std::decay_t<decltype(exact)>;
                        if constexpr (std::is_same_v<T, CharacterId>)
                            require(m_characters, exact, "character", operand_path + "/character");
                        else if constexpr (std::is_same_v<T, InteractableInstanceId>)
                            require(m_interactable_instances, exact, "interactable instance",
                                    operand_path + "/interactable");
                        else if constexpr (std::is_same_v<T, InteractionSlotOperand>)
                            validate_slot(exact, operand_path);
                        else if constexpr (std::is_same_v<T, InterruptPayloadOperand>)
                            validate_interrupt_instance(exact, operand_path);
                        else
                            validate_result(
                                exact,
                                {CommandResultKind::Character, CommandResultKind::Interactable},
                                operand_path);
                    },
                    operand);
            };
            const auto validate_inventory_owner = [&](const InventoryOwnerOperand& owner,
                                                      const std::string& owner_path) {
                std::visit(
                    [&](const auto& exact) {
                        using T = std::decay_t<decltype(exact)>;
                        if constexpr (std::is_same_v<T, CharacterId>)
                            require(m_characters, exact, "character", owner_path + "/character");
                        else if constexpr (std::is_same_v<T, InteractableInstanceId>)
                            require(m_interactable_instances, exact, "interactable instance",
                                    owner_path + "/interactable");
                        else if constexpr (std::is_same_v<T, RoomFeatureRef>) {
                            if (!feature(exact))
                                error("compiled_project.unresolved_feature",
                                      "Gameplay Command Inventory owner references an unknown Room "
                                      "Feature.",
                                      owner_path);
                        } else if constexpr (std::is_same_v<T, InteractableFeatureRef>) {
                            if (!feature(exact))
                                error("compiled_project.unresolved_feature",
                                      "Gameplay Command Inventory owner references an unknown "
                                      "Interactable Feature.",
                                      owner_path);
                        } else if constexpr (std::is_same_v<T, InteractionSlotOperand>)
                            validate_slot(exact, owner_path);
                        else if constexpr (std::is_same_v<T, InterruptPayloadOperand>)
                            validate_interrupt_instance(exact, owner_path);
                        else if constexpr (std::is_same_v<T, CommandResultOperand>)
                            validate_result(
                                exact,
                                {CommandResultKind::Character, CommandResultKind::Interactable},
                                owner_path);
                    },
                    owner);
            };
            const auto validate_inventory_operand = [&](const InventoryOperand& operand,
                                                        const std::string& operand_path) {
                std::visit(
                    [&](const auto& exact) {
                        using T = std::decay_t<decltype(exact)>;
                        if constexpr (std::is_same_v<T, ExactInventoryOperand>)
                            validate_inventory_ref(exact.inventory, operand_path + "/inventory");
                        else if constexpr (std::is_same_v<T, PlayerInventoryOperand>) {
                            if (!m_input.settings.inventory.player_inventory)
                                error("compiled_project.player_inventory_unconfigured",
                                      "Player Inventory operand requires Project Settings to "
                                      "designate a Player Inventory.",
                                      operand_path);
                        } else if constexpr (std::is_same_v<T, OwnerInventoryOperand>)
                            validate_inventory_owner(exact.owner, operand_path + "/owner");
                        else if constexpr (std::is_same_v<T, CommandResultOperand>)
                            validate_result(exact, {}, operand_path);
                    },
                    operand);
            };
            const auto validate_location_operand = [&](const LocationOperand& operand,
                                                       const std::string& operand_path) {
                std::visit(
                    [&](const auto& location) {
                        using T = std::decay_t<decltype(location)>;
                        if constexpr (std::is_same_v<T, RoomLocationOperand>) {
                            std::visit(
                                [&](const auto& room_operand) {
                                    using R = std::decay_t<decltype(room_operand)>;
                                    if constexpr (std::is_same_v<R, RoomId>)
                                        require(m_rooms, room_operand, "room",
                                                operand_path + "/room/room");
                                    else if constexpr (std::is_same_v<R, CommandResultOperand>)
                                        validate_result(room_operand, {CommandResultKind::Room},
                                                        operand_path + "/room");
                                },
                                location.room);
                        } else if constexpr (std::is_same_v<T, InventoryLocationOperand>)
                            validate_inventory_operand(location.inventory,
                                                       operand_path + "/inventory");
                    },
                    operand);
            };
            const auto validate_room_operand = [&](const RoomOperand& operand,
                                                   const std::string& operand_path) {
                std::visit(
                    [&](const auto& room_operand) {
                        using T = std::decay_t<decltype(room_operand)>;
                        if constexpr (std::is_same_v<T, RoomId>)
                            require(m_rooms, room_operand, "room", operand_path);
                        else if constexpr (std::is_same_v<T, CommandResultOperand>)
                            validate_result(room_operand, {CommandResultKind::Room}, operand_path);
                    },
                    operand);
            };
            const auto validate_matcher = [&](const ConditionInteractableMatcher& matcher,
                                              const std::string& matcher_path) {
                if (matcher.definition)
                    require(m_interactables, *matcher.definition, "interactable definition",
                            matcher_path + "/definition");
                for (std::size_t index = 0; index < matcher.traits.size(); ++index)
                    require(m_traits, matcher.traits[index], "trait",
                            matcher_path + "/traits/" + std::to_string(index));
                for (std::size_t index = 0; index < matcher.properties.size(); ++index)
                    if (!property(matcher.properties[index].property_id))
                        require(m_properties, matcher.properties[index].property_id, "property",
                                matcher_path + "/properties/" + std::to_string(index) +
                                    "/propertyId");
                if (matcher.exact)
                    validate_interactable_operand(*matcher.exact, matcher_path + "/exact");
            };
            const auto validate_configuration_source =
                [&](const GameplayConfigurationSource& source, CommandResultKind expected_kind,
                    const std::string& source_path) {
                    if (source.kind == GameplayConfigurationSourceKind::Archetype) {
                        const auto* id = std::get_if<ArchetypeId>(&source.source);
                        const auto found =
                            id == nullptr
                                ? m_input.archetypes.end()
                                : std::find_if(
                                      m_input.archetypes.begin(), m_input.archetypes.end(),
                                      [&](const auto& archetype) { return archetype.id == *id; });
                        if (found == m_input.archetypes.end()) {
                            error("compiled_project.unresolved_reference",
                                  "Gameplay Command references an unknown Archetype.", source_path);
                            return;
                        }
                        const auto actual_kind = found->kind == GameplayInstanceKind::Room
                                                     ? CommandResultKind::Room
                                                 : found->kind == GameplayInstanceKind::Character
                                                     ? CommandResultKind::Character
                                                     : CommandResultKind::Interactable;
                        if (actual_kind != expected_kind)
                            error("compiled_project.command_operand_type_mismatch",
                                  "Gameplay Command requires a " +
                                      std::string(command_result_kind_name(expected_kind)) +
                                      " configuration source.",
                                  source_path);
                        return;
                    }
                    const auto* identity = std::get_if<GameplayIdentityOperand>(&source.source);
                    if (identity == nullptr) {
                        error("compiled_project.invalid_command_configuration_source",
                              "Gameplay Command configuration source has the wrong operand type.",
                              source_path);
                        return;
                    }
                    validate_identity(*identity, source_path + "/instance");
                    std::visit(
                        [&](const auto& exact) {
                            using T = std::decay_t<decltype(exact)>;
                            if constexpr (std::is_same_v<T, CommandResultOperand>) {
                                validate_result(exact, {expected_kind}, source_path + "/instance");
                            } else if constexpr (std::is_same_v<T, InterruptPayloadOperand>) {
                                if (expected_kind != CommandResultKind::Interactable)
                                    error("compiled_project.command_operand_type_mismatch",
                                          "Line Interrupt payload is not a compatible "
                                          "configuration source.",
                                          source_path + "/instance");
                            } else if constexpr (std::is_same_v<T, InteractionSlotOperand>) {
                                // A slot's live subject family is checked when the command
                                // executes.
                            } else {
                                const auto actual_kind = [&]() -> std::optional<CommandResultKind> {
                                    if constexpr (std::is_same_v<T, RoomId> ||
                                                  std::is_same_v<T, CurrentRoomOperand>)
                                        return CommandResultKind::Room;
                                    if constexpr (std::is_same_v<T, CharacterId>)
                                        return CommandResultKind::Character;
                                    if constexpr (std::is_same_v<T, InteractableInstanceId>)
                                        return CommandResultKind::Interactable;
                                    return std::nullopt;
                                }();
                                if (!actual_kind || *actual_kind != expected_kind)
                                    error("compiled_project.command_operand_type_mismatch",
                                          "Gameplay Command requires a " +
                                              std::string(command_result_kind_name(expected_kind)) +
                                              " configuration source.",
                                          source_path + "/instance");
                            }
                        },
                        *identity);
                };
            const auto bind_result = [&](const std::optional<CommandResultBindingId>& result,
                                         CommandResultKind kind, const std::string& result_path) {
                if (!result)
                    return;
                if (!results.emplace(*result, kind).second)
                    error("compiled_project.duplicate_command_result",
                          "Gameplay Command result binding '" + result->text() +
                              "' is already bound on this execution path.",
                          result_path);
            };

            for (std::size_t index = 0; index < sequence.size(); ++index) {
                const auto& command = sequence[index];
                const auto command_path = sequence_path + "/" + std::to_string(index);
                if (!command_ids.insert(command.id).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Gameplay Command ID '" + command.id.text() + "'.",
                          command_path + "/id");
                std::visit(
                    [&](const auto& value) {
                        using T = std::decay_t<decltype(value)>;
                        if constexpr (std::is_same_v<T, SetGlobalPropertyCommand>) {
                            if (const auto* scalar = std::get_if<RuntimeValue>(&value.value)) {
                                validate_effect(Effect{SetGlobalProperty{value.property, *scalar}},
                                                command_path);
                            } else {
                                const auto* declaration = property(value.property);
                                if (!declaration || !declaration->is_global())
                                    error("compiled_project.property_scope_mismatch",
                                          "Gameplay Command requires a Global Property.",
                                          command_path + "/property");
                                validate_interrupt_value(
                                    std::get<InterruptPayloadOperand>(value.value), declaration,
                                    command_path + "/value");
                            }
                        } else if constexpr (std::is_same_v<T, UnlockProfileEntryCommand>) {
                            if (!m_input.profile_declarations.unlocks.contains(value.unlock_id))
                                error("compiled_project.unknown_unlock", "Unknown Profile Unlock.",
                                      command_path + "/unlockId");
                        } else if constexpr (std::is_same_v<T, SetProfilePropertyCommand> ||
                                             std::is_same_v<T, ClearProfilePropertyCommand>) {
                            const auto& properties = m_input.profile_declarations.properties;
                            const auto declaration = properties.find(value.property_id);
                            if (declaration == properties.end())
                                error("compiled_project.unknown_profile_property",
                                      "Unknown Profile Property.", command_path + "/propertyId");
                            else if constexpr (std::is_same_v<T, SetProfilePropertyCommand>) {
                                if (!persistable_value_matches(declaration->second.shape,
                                                               value.value))
                                    error("compiled_project.profile_property_type_mismatch",
                                          "Assignment does not match the Profile Property shape.",
                                          command_path + "/value");
                            }
                        } else if constexpr (std::is_same_v<T, UnsetGlobalPropertyCommand>) {
                            const auto* declaration = property(value.property);
                            if (!declaration)
                                require(m_properties, value.property, "property",
                                        command_path + "/property");
                            else if (!declaration->is_global())
                                error("compiled_project.property_scope_mismatch",
                                      "Gameplay Command requires a Global Property.",
                                      command_path + "/property");
                        } else if constexpr (std::is_same_v<T, SetPropertyCommand> ||
                                             std::is_same_v<T, UnsetPropertyCommand>) {
                            validate_identity(value.owner, command_path + "/owner");
                            const PropertyDefinition* declaration = nullptr;
                            std::visit(
                                [&](const auto& owner) {
                                    using Owner = std::decay_t<decltype(owner)>;
                                    if constexpr (std::is_same_v<Owner, RoomId> ||
                                                  std::is_same_v<Owner, CharacterId> ||
                                                  std::is_same_v<Owner, InteractableInstanceId> ||
                                                  std::is_same_v<Owner, RoomFeatureRef> ||
                                                  std::is_same_v<Owner, InteractableFeatureRef>)
                                        declaration =
                                            property(PropertyOwnerRef{owner}, value.property);
                                },
                                value.owner);
                            if (declaration == nullptr &&
                                !std::holds_alternative<CurrentRoomOperand>(value.owner) &&
                                !std::holds_alternative<InteractionSlotOperand>(value.owner) &&
                                !std::holds_alternative<CommandResultOperand>(value.owner) &&
                                !std::holds_alternative<InterruptPayloadOperand>(value.owner))
                                error("compiled_project.unresolved_reference",
                                      "Unresolved property reference '" + value.property.text() +
                                          "'.",
                                      command_path + "/property");
                            else if constexpr (std::is_same_v<T, SetPropertyCommand>) {
                                const auto* scalar = std::get_if<RuntimeValue>(&value.value);
                                if (scalar == nullptr)
                                    validate_interrupt_value(
                                        std::get<InterruptPayloadOperand>(value.value), declaration,
                                        command_path + "/value");
                                else if (declaration != nullptr &&
                                         !property_value_matches(*declaration, *scalar))
                                    error("compiled_project.property_type_mismatch",
                                          "Gameplay Command assignment does not match the owner's "
                                          "Property.",
                                          command_path + "/value");
                            }
                        } else if constexpr (std::is_same_v<T, AddTraitCommand> ||
                                             std::is_same_v<T, RemoveTraitCommand>) {
                            validate_identity(value.owner, command_path + "/owner");
                            require(m_traits, value.trait, "trait", command_path + "/trait");
                        } else if constexpr (std::is_same_v<T, SetEnabledCommand> ||
                                             std::is_same_v<T, SetVisibleCommand>)
                            validate_location_subject(value.subject, command_path + "/subject");
                        else if constexpr (std::is_same_v<T, MoveInstanceCommand>) {
                            validate_location_subject(value.subject, command_path + "/subject");
                            validate_location_operand(value.location, command_path + "/location");
                            if (value.room_presentation == RoomPresentationPolicy::Drop &&
                                (std::holds_alternative<CharacterId>(value.subject) ||
                                 std::holds_alternative<InventoryLocationOperand>(value.location) ||
                                 std::holds_alternative<compiled::UnplacedLocation>(
                                     value.location)))
                                error("compiled_project.command_operand_type_mismatch",
                                      "Drop requires an Interactable and a Room Location.",
                                      command_path + "/roomPresentation");
                            if (std::holds_alternative<CharacterId>(value.subject) &&
                                std::holds_alternative<InventoryLocationOperand>(value.location))
                                error("compiled_project.command_operand_type_mismatch",
                                      "Character Gameplay Command cannot move to an Inventory.",
                                      command_path + "/location");
                        } else if constexpr (std::is_same_v<T, CreateRoomCommand>) {
                            validate_configuration_source(value.source, CommandResultKind::Room,
                                                          command_path + "/source");
                            bind_result(value.result, CommandResultKind::Room,
                                        command_path + "/result");
                        } else if constexpr (std::is_same_v<T, CreateCharacterCommand>) {
                            validate_configuration_source(value.source,
                                                          CommandResultKind::Character,
                                                          command_path + "/source");
                            validate_location_operand(value.location, command_path + "/location");
                            if (std::holds_alternative<InventoryLocationOperand>(value.location))
                                error("compiled_project.command_operand_type_mismatch",
                                      "Character Gameplay Command cannot create into an Inventory.",
                                      command_path + "/location");
                            bind_result(value.result, CommandResultKind::Character,
                                        command_path + "/result");
                        } else if constexpr (std::is_same_v<T, CreateInteractableCommand>) {
                            require(m_interactables, value.definition, "interactable definition",
                                    command_path + "/definition");
                            validate_location_operand(value.location, command_path + "/location");
                            if (value.quantity == 0 ||
                                value.quantity > compiled::max_interactable_quantity)
                                error("compiled_project.invalid_interactable_quantity",
                                      "Create Interactable quantity must be positive and within "
                                      "the checked quantity bound.",
                                      command_path + "/quantity");
                            if (value.result) {
                                const auto* definition = interactable_definition(value.definition);
                                if (definition != nullptr) {
                                    const auto limit =
                                        definition->stackable
                                            ? definition->stack_limit.value_or(
                                                  compiled::max_interactable_quantity)
                                            : std::uint64_t{1};
                                    if (value.quantity > limit)
                                        error(
                                            "compiled_project.multi_create_result_binding",
                                            "Create Interactable cannot bind one result when the "
                                            "requested quantity creates multiple exact Instances.",
                                            command_path + "/result");
                                }
                            }
                            bind_result(value.result, CommandResultKind::Interactable,
                                        command_path + "/result");
                        } else if constexpr (std::is_same_v<T, DestroyInstanceCommand>)
                            validate_identity(value.instance, command_path + "/instance");
                        else if constexpr (std::is_same_v<T, SplitQuantityCommand>) {
                            validate_interactable_operand(value.source, command_path + "/source");
                            bind_result(value.result, CommandResultKind::Interactable,
                                        command_path + "/result");
                        } else if constexpr (std::is_same_v<T, MergeQuantityCommand>) {
                            validate_interactable_operand(value.receiver,
                                                          command_path + "/receiver");
                            validate_interactable_operand(value.donor, command_path + "/donor");
                        } else if constexpr (std::is_same_v<T, TransferQuantityCommand> ||
                                             std::is_same_v<T, ConsumeQuantityCommand>) {
                            if (const auto* exact = std::get_if<InteractableOperand>(&value.source))
                                validate_interactable_operand(*exact, command_path + "/source");
                            else
                                validate_matcher(
                                    std::get<ConditionInteractableMatcher>(value.source),
                                    command_path + "/matcher");
                            if (value.source_inventory)
                                validate_inventory_operand(*value.source_inventory,
                                                           command_path + "/sourceInventory");
                            if constexpr (std::is_same_v<T, TransferQuantityCommand>) {
                                validate_location_operand(value.location,
                                                          command_path + "/location");
                                if (std::holds_alternative<ConditionInteractableMatcher>(
                                        value.source) &&
                                    value.result)
                                    error("compiled_project.aggregate_result_binding",
                                          "Aggregate Transfer cannot bind a singular result.",
                                          command_path + "/result");
                                else
                                    bind_result(value.result, CommandResultKind::Interactable,
                                                command_path + "/result");
                            }
                        } else if constexpr (std::is_same_v<T, AddQuantityCommand>) {
                            require(m_interactables, value.definition, "interactable definition",
                                    command_path + "/definition");
                            validate_location_operand(value.location, command_path + "/location");
                        } else if constexpr (std::is_same_v<T, PresentInventoryCommand>) {
                            validate_inventory_operand(value.inventory,
                                                       command_path + "/inventory");
                            if (value.layout)
                                require(m_layouts, *value.layout, "layout",
                                        command_path + "/layout");
                        } else if constexpr (std::is_same_v<T, NavigateExitCommand>) {
                            // Exit identity is Room-local and is resolved against Current Room at
                            // execution time. Strong-ID decoding validates the authored ID shape.
                        } else if constexpr (std::is_same_v<T, ChangeRoomCommand>) {
                            validate_room_operand(value.room, command_path + "/room");
                        } else if constexpr (std::is_same_v<T, CallSceneCommand>)
                            require(m_scenes, value.scene, "scene", command_path + "/scene");
                        else if constexpr (std::is_same_v<T, CallDialogueCommand>)
                            require(m_dialogues, value.dialogue, "dialogue",
                                    command_path + "/dialogue");
                        else if constexpr (std::is_same_v<T, NotifyCommand>)
                            validate_text(value.message, command_path + "/message");
                        else if constexpr (std::is_same_v<T, IfGameplayCommand>) {
                            validate_condition(value.condition, command_path + "/condition",
                                               interaction_slots, &results);
                            auto then_results = results;
                            auto else_results = results;
                            self(self, value.then_commands, command_path + "/then", then_results);
                            self(self, value.else_commands, command_path + "/else", else_results);
                            for (const auto& [result, kind] : then_results) {
                                const auto alternate = else_results.find(result);
                                if (alternate == else_results.end())
                                    continue;
                                if (alternate->second != kind) {
                                    error("compiled_project.command_result_type_mismatch",
                                          "Gameplay Command result binding '" + result.text() +
                                              "' has different types across If/Else branches.",
                                          command_path);
                                    continue;
                                }
                                results.emplace(result, kind);
                            }
                        }
                    },
                    command.value);
            }
        };

        validate_sequence(validate_sequence, commands, path, initial_results);
    }

    void validate_program(const InteractionProgram& program, const std::string& path,
                          const std::unordered_set<VerbSlotId>* interaction_slots = nullptr)
    {
        validate_gameplay_commands(program.instructions, path + "/instructions", interaction_slots);
        validate_flow_target(program.completion, path + "/completion");
    }

    template<class Definition>
    void validate_assignments(const Definition& definition, PropertyOwnerKind owner,
                              const std::string& path)
    {
        std::optional<PropertyOwnerRef> exact_owner;
        using Id = std::decay_t<decltype(definition.identity.id)>;
        if constexpr (std::is_same_v<Id, RoomId> || std::is_same_v<Id, CharacterId>)
            exact_owner = PropertyOwnerRef{definition.identity.id};
        std::unordered_set<PropertyId> own_properties;
        for (std::size_t index = 0; index < definition.identity.property_assignments.size();
             ++index) {
            const auto& assignment = definition.identity.property_assignments[index];
            own_properties.insert(assignment.property_id());
            std::optional<PropertyDefinition> owner_local_declaration;
            const auto owner_local = std::find_if(
                definition.properties.begin(), definition.properties.end(),
                [&](const auto& value) { return value.property_id == assignment.property_id(); });
            if (owner_local != definition.properties.end()) {
                auto realized = make_property_definition(PropertyDefinitionInput{
                    .id = owner_local->property_id,
                    .value_type = owner_local->value_type,
                    .nullable = owner_local->nullable,
                    .default_value = owner_local->configured_value,
                    .scope = PropertyScope::Identity,
                    .allowed_owners = {owner},
                    .label = owner_local->label,
                    .description = owner_local->description,
                });
                if (realized)
                    owner_local_declaration = *realized.value_if();
            }
            const auto* declaration =
                owner_local_declaration
                    ? &*owner_local_declaration
                    : (exact_owner ? property(*exact_owner, assignment.property_id()) : nullptr);
            if (!declaration) {
                error("compiled_project.unresolved_reference",
                      "Unresolved Property reference '" + assignment.property_id().text() + "'.",
                      path + "/propertyAssignments/" + std::to_string(index) + "/propertyId");
                continue;
            }
            const bool owner_allowed =
                declaration->exact_owner()
                    ? exact_owner && *declaration->exact_owner() == *exact_owner
                    : std::binary_search(declaration->allowed_owners().begin(),
                                         declaration->allowed_owners().end(), owner);
            if (!owner_allowed ||
                !property_value_matches(*declaration, assignment.assigned_value()))
                error("compiled_project.invalid_property_assignment",
                      "Property assignment is incompatible with its declaration.",
                      path + "/propertyAssignments/" + std::to_string(index));
        }

        std::unordered_set<TraitId> seen_traits;
        std::unordered_map<PropertyId, RuntimeValue> configured_values;
        std::unordered_map<PropertyId, const TraitProperty*> contributed_properties;
        std::vector<const TraitDefinition*> attached_traits;
        for (std::size_t index = 0; index < definition.identity.traits.size(); ++index) {
            const auto& trait_id = definition.identity.traits[index];
            const auto trait_path = path + "/traits/" + std::to_string(index);
            if (!seen_traits.insert(trait_id).second) {
                error("compiled_project.duplicate_trait_attachment",
                      "Trait '" + trait_id.text() + "' is attached more than once.", trait_path);
                continue;
            }
            const auto* attached = trait(trait_id);
            if (!attached) {
                require(m_traits, trait_id, "Trait", trait_path);
                continue;
            }
            if (std::find(attached->allowed_owners.begin(), attached->allowed_owners.end(),
                          owner) == attached->allowed_owners.end()) {
                error("compiled_project.invalid_trait_attachment",
                      "Trait '" + trait_id.text() + "' cannot be attached to this owner kind.",
                      trait_path);
                continue;
            }
            attached_traits.push_back(attached);
            for (const auto& member : attached->properties) {
                const auto [contributed, contributed_inserted] =
                    contributed_properties.emplace(member.property_id, &member);
                if (!contributed_inserted) {
                    const auto* previous = contributed->second;
                    const bool compatible =
                        previous->value_type.index() == member.value_type.index() &&
                        previous->nullable == member.nullable &&
                        previous->enum_values == member.enum_values;
                    if (!compatible)
                        error("compiled_project.invalid_trait_property",
                              "Attached Traits contribute incompatible schemas for Property '" +
                                  member.property_id.text() + "'.",
                              trait_path);
                }
                if (!member.configured_value)
                    continue;
                const auto [existing, inserted] =
                    configured_values.emplace(member.property_id, *member.configured_value);
                if (!inserted && existing->second != *member.configured_value)
                    error("compiled_project.conflicting_trait_configuration",
                          "Attached Traits configure Property '" + member.property_id.text() +
                              "' with conflicting values.",
                          trait_path);
            }
        }
        if constexpr (std::is_same_v<Id, RoomId> || std::is_same_v<Id, CharacterId>) {
            for (const auto* attached : attached_traits) {
                for (const auto& member : attached->properties) {
                    if (member.configured_value)
                        continue;
                    if (!own_properties.contains(member.property_id) &&
                        !configured_values.contains(member.property_id))
                        error("compiled_project.missing_trait_requirement",
                              "Trait '" + attached->id.text() + "' requires Property '" +
                                  member.property_id.text() + "' to have an authored value.",
                              path + "/traits");
                }
            }
        }
    }

    void validate_traits()
    {
        for (std::size_t index = 0; index < m_input.traits.size(); ++index) {
            const auto& definition = m_input.traits[index];
            const auto base = "/traits/" + std::to_string(index);
            if (definition.allowed_owners.empty())
                error("compiled_project.invalid_trait_definition",
                      "Trait must admit at least one owner kind.", base + "/ownerKinds");
            std::unordered_set<PropertyOwnerKind> owners;
            for (const auto owner : definition.allowed_owners) {
                if (owner > PropertyOwnerKind::Feature)
                    error("compiled_project.invalid_trait_definition",
                          "Trait owner kind is invalid.", base + "/ownerKinds");
                if (!owners.insert(owner).second)
                    error("compiled_project.invalid_trait_definition",
                          "Trait owner kinds must be unique.", base + "/ownerKinds");
            }
            std::unordered_set<PropertyId> property_ids;
            for (std::size_t member_index = 0; member_index < definition.properties.size();
                 ++member_index) {
                const auto& member = definition.properties[member_index];
                const auto member_path = base + "/properties/" + std::to_string(member_index);
                if (!property_ids.insert(member.property_id).second)
                    error("compiled_project.invalid_trait_definition",
                          "Trait Properties must be unique.", member_path + "/id");
                auto contract = make_property_definition(PropertyDefinitionInput{
                    .id = member.property_id,
                    .value_type = member.value_type,
                    .nullable = member.nullable,
                    .default_value = member.configured_value,
                    .scope = PropertyScope::Identity,
                    .allowed_owners = definition.allowed_owners,
                    .label = member.label,
                    .description = member.description,
                });
                if (!contract)
                    error("compiled_project.invalid_trait_property",
                          "Trait Property has an invalid typed contract or Default.", member_path);
            }
        }
    }

    void validate_localization()
    {
        const auto locale_exists = [&](std::string_view locale) {
            return std::any_of(
                m_input.localization.locales.begin(), m_input.localization.locales.end(),
                [locale](const LocaleDefinition& value) { return value.locale == locale; });
        };
        const auto catalog_for = [&](std::string_view locale) -> const LocalizationCatalog* {
            const auto found = std::find_if(
                m_input.localization.catalogs.begin(), m_input.localization.catalogs.end(),
                [locale](const LocalizationCatalog& value) { return value.locale == locale; });
            return found == m_input.localization.catalogs.end() ? nullptr : &*found;
        };
        const auto pattern_placeholders = [&](const LocalizationEntry& entry) {
            std::unordered_set<std::string> result;
            if (!entry.pattern)
                return result;
            for (const auto& node : entry.pattern->nodes) {
                if (node.kind != MessagePatternNodeKind::Text)
                    continue;
                const auto placeholders = message_placeholders(node.text);
                result.insert(placeholders.begin(), placeholders.end());
            }
            return result;
        };
        const auto required_plural_categories = [&](std::string_view locale) {
            const auto definition = std::ranges::find_if(
                m_input.localization.locales,
                [locale](const LocaleDefinition& value) { return value.locale == locale; });
            return definition == m_input.localization.locales.end()
                       ? std::vector<std::string>{"other"}
                       : definition->plural_categories;
        };
        const auto validate_pattern = [&](const LocalizationEntry& entry, const std::string& path,
                                          std::string_view locale) {
            if (!entry.pattern)
                return;
            const auto& pattern = *entry.pattern;
            if (pattern.nodes.empty()) {
                error("compiled_project.invalid_message_pattern",
                      "Message pattern must contain at least one node.", path + "/pattern/nodes");
                return;
            }
            if (pattern.root >= pattern.nodes.size())
                error("compiled_project.invalid_message_pattern",
                      "Message pattern root is out of range.", path + "/pattern/root");

            std::vector<std::uint8_t> colors(pattern.nodes.size());
            std::function<void(std::uint32_t)> visit = [&](std::uint32_t index) {
                if (index >= pattern.nodes.size())
                    return;
                if (colors[index] == 1) {
                    error("compiled_project.invalid_message_pattern",
                          "Message pattern contains a selector cycle.",
                          path + "/pattern/nodes/" + std::to_string(index));
                    return;
                }
                if (colors[index] == 2)
                    return;
                colors[index] = 1;
                const auto& node = pattern.nodes[index];
                const auto node_path = path + "/pattern/nodes/" + std::to_string(index);
                if (node.kind == MessagePatternNodeKind::Text) {
                    if (!node.argument.empty() || !node.cases.empty())
                        error("compiled_project.invalid_message_pattern",
                              "Text Message pattern nodes cannot declare selector data.",
                              node_path);
                    colors[index] = 2;
                    return;
                }
                if (!node.text.empty())
                    error("compiled_project.invalid_message_pattern",
                          "Selector Message pattern nodes cannot declare text.", node_path);
                const auto argument = std::find_if(
                    entry.arguments.begin(), entry.arguments.end(),
                    [&](const auto& candidate) { return candidate.name == node.argument; });
                const auto expected = node.kind == MessagePatternNodeKind::Plural
                                          ? MessageArgumentType::PluralNumber
                                          : MessageArgumentType::String;
                if (argument == entry.arguments.end() || argument->type != expected)
                    error("compiled_project.invalid_message_pattern",
                          "Message selector argument has an incompatible declared type.",
                          node_path + "/argument");
                std::unordered_set<std::string> keys;
                bool has_other = false;
                for (std::size_t case_index = 0; case_index < node.cases.size(); ++case_index) {
                    const auto& message_case = node.cases[case_index];
                    const auto case_path = node_path + "/cases/" + std::to_string(case_index);
                    if (!keys.insert(message_case.key).second)
                        error("compiled_project.invalid_message_pattern",
                              "Message selector case keys must be unique.", case_path + "/key");
                    has_other |= message_case.key == "other";
                    if (node.kind == MessagePatternNodeKind::Plural && message_case.key != "zero" &&
                        message_case.key != "one" && message_case.key != "two" &&
                        message_case.key != "few" && message_case.key != "many" &&
                        message_case.key != "other")
                        error("compiled_project.invalid_message_pattern",
                              "Plural Message case key is not a CLDR cardinal category.",
                              case_path + "/key");
                    if (message_case.node >= pattern.nodes.size())
                        error("compiled_project.invalid_message_pattern",
                              "Message selector case target is out of range.", case_path + "/node");
                    else
                        visit(message_case.node);
                }
                if (!has_other)
                    error("compiled_project.invalid_message_pattern",
                          "Message selector requires an 'other' fallback case.",
                          node_path + "/cases");
                if (node.kind == MessagePatternNodeKind::Plural) {
                    for (const auto& category : required_plural_categories(locale))
                        if (!keys.contains(std::string(category)))
                            error("compiled_project.invalid_message_pattern",
                                  "Plural Message is missing category '" + std::string(category) +
                                      "' required by locale '" + std::string(locale) + "'.",
                                  node_path + "/cases");
                }
                colors[index] = 2;
            };
            if (pattern.root < pattern.nodes.size())
                visit(pattern.root);
            for (std::size_t index = 0; index < colors.size(); ++index)
                if (colors[index] == 0)
                    error("compiled_project.invalid_message_pattern",
                          "Message pattern contains an unreachable node.",
                          path + "/pattern/nodes/" + std::to_string(index));
        };

        if (!locale_exists(m_input.localization.source_locale))
            error("compiled_project.unresolved_localization", "Source locale is not declared.",
                  "/localization/sourceLocale");
        if (!locale_exists(m_input.localization.default_locale))
            error("compiled_project.unresolved_localization", "Default locale is not declared.",
                  "/localization/defaultLocale");
        else {
            const auto default_definition = std::find_if(
                m_input.localization.locales.begin(), m_input.localization.locales.end(),
                [&](const LocaleDefinition& value) {
                    return value.locale == m_input.localization.default_locale;
                });
            if (default_definition != m_input.localization.locales.end() &&
                !default_definition->supported)
                error("compiled_project.invalid_localization_policy",
                      "Default locale must be Supported.", "/localization/defaultLocale");
        }

        const auto validate_dialogue_cues = [&](const LocalizationEntry& entry,
                                                const std::string& entry_path) {
            std::unordered_set<DialogueCueId> ids;
            for (std::size_t cue_index = 0; cue_index < entry.dialogue_cues.size(); ++cue_index) {
                const auto& cue = entry.dialogue_cues[cue_index];
                const auto cue_path = entry_path + "/dialogueCues/" + std::to_string(cue_index);
                if (!ids.insert(cue.id).second)
                    error("compiled_project.duplicate_dialogue_cue_placement",
                          "Localized Dialogue Cue placement IDs must be unique.", cue_path + "/id");
            }
        };

        const auto* source_catalog = catalog_for(m_input.localization.source_locale);
        if (!source_catalog)
            error("compiled_project.unresolved_localization",
                  "Source locale has no Message catalog.", "/localization/sourceLocale");
        else {
            for (std::size_t entry_index = 0; entry_index < source_catalog->entries.size();
                 ++entry_index) {
                const auto& entry = source_catalog->entries[entry_index];
                m_message_ids.insert(entry.message_id);
                std::unordered_set<std::string> argument_names;
                for (std::size_t argument_index = 0; argument_index < entry.arguments.size();
                     ++argument_index) {
                    const auto& argument = entry.arguments[argument_index];
                    const auto argument_path = "/localization/catalogs/source/entries/" +
                                               std::to_string(entry_index) + "/arguments/" +
                                               std::to_string(argument_index) + "/name";
                    if (!valid_message_argument_name(argument.name))
                        error("compiled_project.invalid_message_argument",
                              "Message argument name is invalid.", argument_path);
                    else if (!argument_names.insert(argument.name).second)
                        error("compiled_project.invalid_message_argument",
                              "Message argument names must be unique.", argument_path);
                }
                const auto entry_path =
                    "/localization/catalogs/source/entries/" + std::to_string(entry_index);
                validate_pattern(entry, entry_path, m_input.localization.source_locale);
                validate_dialogue_cues(entry, entry_path);
                const auto placeholders =
                    entry.pattern ? pattern_placeholders(entry) : message_placeholders(entry.value);
                for (const auto& placeholder : placeholders)
                    if (!argument_names.contains(placeholder))
                        error("compiled_project.invalid_message_argument",
                              "Message placeholder requires a declared argument.",
                              entry_path + (entry.pattern ? "/pattern" : "/value"));
            }
        }

        for (std::size_t index = 0; index < m_input.localization.locales.size(); ++index) {
            const auto& locale = m_input.localization.locales[index];
            if (!catalog_for(locale.locale) && !locale.catalog_path)
                error("compiled_project.unresolved_localization",
                      "Declared locale has neither a resident catalog nor a package catalog path.",
                      "/localization/locales/" + std::to_string(index) + "/locale");
            if (locale.parent_locale && !locale_exists(*locale.parent_locale))
                error("compiled_project.unresolved_localization", "Parent locale is not declared.",
                      "/localization/locales/" + std::to_string(index) + "/parentLocale");

            std::unordered_set<std::string_view> visited;
            const LocaleDefinition* current = &locale;
            while (current != nullptr && current->parent_locale) {
                if (!visited.insert(current->locale).second) {
                    error("compiled_project.invalid_localization_policy",
                          "Locale inheritance contains a cycle.",
                          "/localization/locales/" + std::to_string(index) + "/parentLocale");
                    break;
                }
                const auto parent = std::find_if(m_input.localization.locales.begin(),
                                                 m_input.localization.locales.end(),
                                                 [&](const LocaleDefinition& value) {
                                                     return value.locale == *current->parent_locale;
                                                 });
                current = parent == m_input.localization.locales.end() ? nullptr : &*parent;
            }
        }

        if (source_catalog) {
            for (std::size_t catalog_index = 0;
                 catalog_index < m_input.localization.catalogs.size(); ++catalog_index) {
                const auto& catalog = m_input.localization.catalogs[catalog_index];
                if (!locale_exists(catalog.locale))
                    error("compiled_project.unresolved_localization",
                          "Message catalog locale is not declared.",
                          "/localization/catalogs/" + std::to_string(catalog_index) + "/locale");
                if (catalog.locale == m_input.localization.source_locale)
                    continue;
                for (std::size_t entry_index = 0; entry_index < catalog.entries.size();
                     ++entry_index) {
                    const auto& entry = catalog.entries[entry_index];
                    const auto entry_path = "/localization/catalogs/" +
                                            std::to_string(catalog_index) + "/entries/" +
                                            std::to_string(entry_index);
                    if (!m_message_ids.contains(entry.message_id)) {
                        error("compiled_project.unresolved_message",
                              "Localized catalog entry references an unknown source Message ID.",
                              entry_path + "/messageId");
                        continue;
                    }
                    const auto source_entry =
                        std::find_if(source_catalog->entries.begin(), source_catalog->entries.end(),
                                     [&](const LocalizationEntry& candidate) {
                                         return candidate.message_id == entry.message_id;
                                     });
                    if (source_entry == source_catalog->entries.end())
                        continue;
                    if (entry.arguments != source_entry->arguments)
                        error("compiled_project.invalid_message_argument",
                              "Localized Message argument contract must match the source Message.",
                              entry_path + "/arguments");
                    validate_pattern(entry, entry_path, catalog.locale);
                    validate_dialogue_cues(entry, entry_path);
                    if (entry.dialogue_cues.size() != source_entry->dialogue_cues.size() ||
                        !std::equal(entry.dialogue_cues.begin(), entry.dialogue_cues.end(),
                                    source_entry->dialogue_cues.begin(),
                                    [](const auto& target, const auto& source) {
                                        return target.id == source.id;
                                    }))
                        error("compiled_project.invalid_dialogue_cue_contract",
                              "Localized Dialogue Cue placements must preserve source Cue IDs and "
                              "semantic order.",
                              entry_path + "/dialogueCues");
                    if (entry.pattern.has_value() != source_entry->pattern.has_value())
                        error("compiled_project.invalid_message_pattern",
                              "Localized Message pattern presence must match the source Message.",
                              entry_path + "/pattern");
                    else if (entry.pattern && source_entry->pattern &&
                             message_selector_contract(entry) !=
                                 message_selector_contract(*source_entry))
                        error("compiled_project.invalid_message_pattern",
                              "Localized Message selector contract must match the source Message.",
                              entry_path + "/pattern");
                    const auto entry_placeholders = entry.pattern
                                                        ? pattern_placeholders(entry)
                                                        : message_placeholders(entry.value);
                    const auto source_placeholders =
                        source_entry->pattern ? pattern_placeholders(*source_entry)
                                              : message_placeholders(source_entry->value);
                    if (entry_placeholders != source_placeholders)
                        error("compiled_project.invalid_message_argument",
                              "Localized Message must preserve the source placeholder contract.",
                              entry_path + (entry.pattern ? "/pattern" : "/value"));
                }
            }
        }
    }

    void validate_root_and_resources()
    {
        const auto& rollback = m_input.settings.rollback;
        if (rollback.max_steps == 0 || rollback.max_steps > RollbackSettings::max_steps_cap)
            error("compiled.rollback_limit", "Rollback step limit is outside the engine range.",
                  "/settings/rollback/maxSteps");
        if (rollback.memory_budget_bytes == 0 ||
            rollback.memory_budget_bytes > RollbackSettings::memory_budget_cap)
            error("compiled.rollback_limit", "Rollback byte budget is outside the engine range.",
                  "/settings/rollback/memoryBudgetBytes");
        validate_inventories(m_input.inventories, "/inventories");
        validate_transition(m_input.settings.room_navigation_transition,
                            "/settings/roomNavigationTransition");
        std::visit(
            [&](const auto& id) {
                using T = std::decay_t<decltype(id)>;
                if constexpr (std::is_same_v<T, RoomId>)
                    require(m_rooms, id, "room", "/entrypoint");
                else if constexpr (std::is_same_v<T, SceneId>)
                    require(m_scenes, id, "scene", "/entrypoint");
                else
                    require(m_dialogues, id, "dialogue", "/entrypoint");
            },
            m_input.entrypoint);
        require(m_scripts, m_input.bootstrap_module, "script", "/bootstrapModule");
        if (m_input.settings.inventory.player_inventory &&
            !inventory(InventoryRef{ProjectInventoryOwner{},
                                    *m_input.settings.inventory.player_inventory}))
            error("compiled_project.unresolved_inventory",
                  "Player Inventory references an unknown Project Inventory.",
                  "/settings/inventory/playerInventory");
        if (m_input.settings.inventory.default_layout)
            require(m_layouts, *m_input.settings.inventory.default_layout, "layout",
                    "/settings/inventory/defaultLayout");
        if (m_input.settings.interaction.default_verb_menu_layout)
            require(m_layouts, *m_input.settings.interaction.default_verb_menu_layout, "layout",
                    "/settings/interaction/defaultVerbMenuLayout");
        for (std::size_t index = 0; index < m_input.settings.system_layouts.size(); ++index) {
            if (!m_input.settings.system_layouts[index].layout)
                continue;
            const auto& layout_id = *m_input.settings.system_layouts[index].layout;
            const auto path = "/settings/systemLayouts/" + std::to_string(index) + "/layout";
            require(m_layouts, layout_id, "layout", path);
            const auto layout =
                std::find_if(m_input.layouts.begin(), m_input.layouts.end(),
                             [&](const LayoutResource& value) { return value.id == layout_id; });
            if (layout != m_input.layouts.end()) {
                const bool has_feed_rml =
                    std::holds_alternative<InlineLayoutSource>(layout->rml) &&
                    rml_has_camera_feed_element(std::get<InlineLayoutSource>(layout->rml).text);
                if (layout->contract.has_entries())
                    error("compiled_project.system_layout_custom_contract",
                          "System Layout Roles use fixed engine contracts; project Layouts "
                          "assigned to a System Layout Role must not declare custom inputs, "
                          "signals, State Shapes, HUD contracts, or feed ports.",
                          path);
                if (has_feed_rml)
                    error("layout.camera_feed_unsupported_context",
                          "System Layout Roles cannot embed <nt-camera-feed> elements.", path);
            }
        }
        if (m_input.settings.title_screen.title_image)
            require(m_assets, *m_input.settings.title_screen.title_image, "asset",
                    "/settings/titleScreen/titleImage");
        for (std::size_t asset_index = 0; asset_index < m_input.assets.size(); ++asset_index) {
            const auto& resource = m_input.assets[asset_index];
            const auto asset_path = item("/resources/assets", asset_index);
            if (!resource.markers.empty() && resource.kind != AssetKind::Video) {
                error("compiled_project.invalid_video_markers_owner",
                      "Only Video Assets may declare Playback Markers.", asset_path + "/markers");
            }
            std::unordered_set<std::string> base_marker_ids;
            if (resource.kind == AssetKind::Video && !resource.markers.empty()) {
                std::unordered_set<std::string> seen{"start", "end"};
                for (std::size_t m = 0; m < resource.markers.size(); ++m) {
                    const auto& marker = resource.markers[m];
                    if (!valid_strong_id(marker.id, StrongIdSyntax::KebabCase) ||
                        !seen.insert(marker.id).second) {
                        error("compiled_project.invalid_video_marker",
                              "Video Playback Marker IDs must be unique, non-reserved kebab-case.",
                              item(asset_path + "/markers", m) + "/id");
                    } else {
                        base_marker_ids.insert(marker.id);
                    }
                }
            }
            if (!resource.marker_overrides.empty()) {
                const auto overrides_path = asset_path + "/markerOverrides";
                if (resource.kind != AssetKind::Video) {
                    error("compiled_project.invalid_video_markers_owner",
                          "Only Video Assets may declare Playback Marker overrides.",
                          overrides_path);
                } else {
                    std::unordered_set<std::string> seen_locales;
                    for (std::size_t o = 0; o < resource.marker_overrides.size(); ++o) {
                        const auto& entry = resource.marker_overrides[o];
                        const auto entry_path = item(overrides_path, o);
                        if (entry.locale.empty() || !seen_locales.insert(entry.locale).second)
                            error("compiled_project.duplicate_video_marker_override_locale",
                                  "Playback Marker override locale must be non-empty and unique.",
                                  entry_path + "/locale");
                        std::unordered_set<std::string> seen_ids{"start", "end"};
                        for (std::size_t m = 0; m < entry.markers.size(); ++m) {
                            const auto& marker = entry.markers[m];
                            const auto marker_path = item(entry_path + "/markers", m);
                            if (!valid_strong_id(marker.id, StrongIdSyntax::KebabCase) ||
                                !seen_ids.insert(marker.id).second) {
                                error("compiled_project.invalid_video_marker_override",
                                      "Playback Marker override IDs must be unique, non-reserved "
                                      "kebab-case.",
                                      marker_path + "/id");
                            } else if (!base_marker_ids.contains(marker.id)) {
                                error("compiled_project.missing_video_marker_base",
                                      "Playback Marker override '" + marker.id +
                                          "' must name an existing base Video Playback Marker.",
                                      marker_path + "/id");
                            }
                        }
                    }
                }
            }
        }
        for (std::size_t animation_index = 0; animation_index < m_input.animations.size();
             ++animation_index) {
            const auto& resource = m_input.animations[animation_index];
            const auto path = item("/resources/animations", animation_index);
            if (resource.canvas.width == 0 || resource.canvas.height == 0 ||
                resource.canvas.width > max_reference_resolution_dimension ||
                resource.canvas.height > max_reference_resolution_dimension)
                error("compiled_project.invalid_animation_canvas",
                      "Animation logical canvas dimensions must be positive and within the "
                      "reference-resolution limit.",
                      path + "/canvas");
            std::unordered_set<AnimationMotionId> motion_ids;
            bool default_found = false;
            for (std::size_t motion_index = 0; motion_index < resource.motions.size();
                 ++motion_index) {
                const auto& motion = resource.motions[motion_index];
                const auto motion_path = path + "/motions/" + std::to_string(motion_index);
                if (!motion_ids.insert(motion.id).second)
                    error("compiled_project.duplicate_animation_motion",
                          "Animation motion IDs must be unique.", motion_path + "/id");
                default_found = default_found || motion.id == resource.default_motion;
                std::uint64_t duration = 0;
                bool duration_known = motion.kind == AnimationMotionKind::SpriteSequence;
                if (motion.kind == AnimationMotionKind::SpriteSequence) {
                    for (const auto& frame : motion.frames) {
                        if (frame.duration_ms >
                            std::numeric_limits<std::uint64_t>::max() - duration) {
                            error("compiled_project.invalid_animation_duration",
                                  "Animation duration overflows.", motion_path);
                            duration_known = false;
                            break;
                        }
                        duration += frame.duration_ms;
                    }
                } else if (motion.source_range &&
                           motion.source_range->end_ms > motion.source_range->start_ms) {
                    duration = motion.source_range->end_ms - motion.source_range->start_ms;
                    duration_known = true;
                }
                std::unordered_set<std::string> markers{"start", "end"};
                for (const auto& marker : motion.markers)
                    if (!valid_strong_id(marker.id, StrongIdSyntax::KebabCase) ||
                        !markers.insert(marker.id).second ||
                        (duration_known && marker.time_ms > duration))
                        error("compiled_project.invalid_animation_marker",
                              "Markers must be unique, non-reserved, and within the motion.",
                              motion_path + "/markers");
                if (motion.kind == AnimationMotionKind::SpriteSequence && motion.frames.empty())
                    error("compiled_project.empty_animation_motion",
                          "Animation motion must contain at least one sprite frame.",
                          motion_path + "/frames");
                if (motion.kind == AnimationMotionKind::SpriteSequence) {
                    if (motion.video || motion.source_range || motion.frame_sampling)
                        error("compiled_project.invalid_animation_motion_shape",
                              "Sprite Animation motions do not admit video fields.", motion_path);
                    for (std::size_t frame_index = 0; frame_index < motion.frames.size();
                         ++frame_index) {
                        const auto& frame = motion.frames[frame_index];
                        const auto frame_path =
                            motion_path + "/frames/" + std::to_string(frame_index);
                        require(m_assets, frame.image, "asset", frame_path + "/image");
                        const auto* source = asset(frame.image);
                        if (source && source->kind != AssetKind::Image)
                            error("compiled_project.invalid_animation_frame_asset",
                                  "Animation sprite frames must reference image Assets.",
                                  frame_path + "/image");
                        if (frame.duration_ms == 0)
                            error("compiled_project.invalid_animation_frame_duration",
                                  "Animation frame duration must be positive.",
                                  frame_path + "/durationMs");
                    }
                } else {
                    if (!motion.frames.empty())
                        error("compiled_project.invalid_animation_motion_shape",
                              "Video Animation motions do not admit sprite frames.", motion_path);
                    if (!motion.video) {
                        error("compiled_project.invalid_animation_video_asset",
                              "Video Animation motions require a Video Asset.",
                              motion_path + "/video");
                    } else {
                        require(m_assets, *motion.video, "asset", motion_path + "/video");
                        const auto* source = asset(*motion.video);
                        if (source && source->kind != AssetKind::Video)
                            error("compiled_project.invalid_animation_video_asset",
                                  "Video Animation motions must reference video Assets.",
                                  motion_path + "/video");
                    }
                    if (motion.source_range &&
                        motion.source_range->end_ms <= motion.source_range->start_ms)
                        error("compiled_project.invalid_animation_video_range",
                              "Video Animation source range end must be after its start.",
                              motion_path + "/sourceRange");
                    if (motion.frame_sampling) {
                        const auto& sampling = *motion.frame_sampling;
                        const bool valid =
                            (sampling.mode == VideoFrameSamplingMode::Source && !sampling.fps &&
                             !sampling.percent) ||
                            (sampling.mode == VideoFrameSamplingMode::TargetFps && sampling.fps &&
                             sampling.fps->numerator > 0 && sampling.fps->denominator > 0 &&
                             !sampling.percent) ||
                            (sampling.mode == VideoFrameSamplingMode::RetainPercent &&
                             sampling.percent && *sampling.percent >= 1 &&
                             *sampling.percent <= 100 && !sampling.fps);
                        if (!valid)
                            error("compiled_project.invalid_animation_video_sampling",
                                  "Video Animation frame sampling policy is invalid.",
                                  motion_path + "/frameSampling");
                    }
                }
            }
            if (!default_found)
                error("compiled_project.unresolved_animation_default_motion",
                      "Animation default motion must name one of its motions.",
                      path + "/defaultMotionId");
        }
        for (std::size_t index = 0; index < m_input.layouts.size(); ++index) {
            const auto path = item("/resources/layouts", index);
            const auto& layout = m_input.layouts[index];
            auto source = [&](const LayoutSource& value, const std::string& source_path) {
                if (const auto* asset = std::get_if<AssetLayoutSource>(&value))
                    require(m_assets, asset->asset, "asset", source_path);
            };
            source(layout.rml, path + "/rml");
            source(layout.rcss, path + "/rcss");
            if (std::holds_alternative<AssetLayoutSource>(layout.lua))
                error("compiled_project.invalid_layout_lua_source",
                      "Layout Lua source must be inline in compiled data; Project file source is "
                      "projected before compilation.",
                      path + "/lua");
            auto assets = [&](const std::vector<AssetId>& values, std::string_view field) {
                for (std::size_t dependency = 0; dependency < values.size(); ++dependency)
                    require(m_assets, values[dependency], "asset",
                            path + "/dependencies/" + std::string(field) + "/" +
                                std::to_string(dependency));
            };
            assets(layout.dependencies.fonts, "fonts");
            assets(layout.dependencies.images, "images");
            std::unordered_set<MaterialId> layout_material_ids;
            for (std::size_t dependency = 0; dependency < layout.dependencies.materials.size();
                 ++dependency) {
                const auto& application = layout.dependencies.materials[dependency];
                const auto application_path =
                    path + "/dependencies/materials/" + std::to_string(dependency);
                if (!layout_material_ids.insert(application.material).second)
                    error("compiled_project.duplicate_layout_material_application",
                          "Layout Material Applications must select unique Materials.",
                          application_path + "/material");
                const auto* material = material_interface(application.material);
                if (!material) {
                    require(m_material_interfaces, application.material, "material interface",
                            application_path + "/material");
                } else if (material->role != MaterialRole::RmlUiDecorator) {
                    error("compiled_project.layout_material_role_mismatch",
                          "Layout Material Application requires an rmlui-decorator Material.",
                          application_path + "/material");
                }
                for (std::size_t parameter_index = 0;
                     parameter_index < application.parameters.size(); ++parameter_index) {
                    const auto& parameter = application.parameters[parameter_index];
                    const auto parameter_path =
                        application_path + "/materialParameters/" + std::to_string(parameter_index);
                    if (material) {
                        const auto declaration =
                            std::ranges::find_if(material->parameters, [&](const auto& candidate) {
                                return candidate.name == parameter.name;
                            });
                        if (declaration == material->parameters.end())
                            error("compiled_project.material_parameter_unknown_uniform",
                                  "Layout Material Application names an undeclared Shader uniform.",
                                  parameter_path + "/name");
                        else if (declaration->renderer_binding)
                            error("compiled_project.material_parameter_renderer_bound",
                                  "Renderer-bound uniforms cannot be occurrence-controlled.",
                                  parameter_path + "/name");
                        else if (declaration->type != parameter.type)
                            error("compiled_project.material_parameter_type_mismatch",
                                  "Layout Material Application parameter type does not match its "
                                  "Shader uniform.",
                                  parameter_path + "/type");
                    }
                    if (const auto* literal =
                            std::get_if<MaterialApplicationLiteralSource>(&parameter.source);
                        literal != nullptr &&
                        !material_value_matches(parameter.type, literal->value))
                        error("compiled_project.material_application_literal_type_mismatch",
                              "Material Application literal value does not match its stored type.",
                              parameter_path + "/source/value");
                    if (std::holds_alternative<MaterialApplicationStandardFacetSource>(
                            parameter.source) &&
                        parameter.type != MaterialParameterType::Float)
                        error("compiled_project.material_application_standard_facet_type_mismatch",
                              "Standard Material facets require float parameters.",
                              parameter_path + "/source");
                }
                for (std::size_t texture_index = 0; texture_index < application.textures.size();
                     ++texture_index) {
                    const auto& texture = application.textures[texture_index];
                    const auto texture_path =
                        application_path + "/materialTextures/" + std::to_string(texture_index);
                    if (texture.name == "s_texColor")
                        error("compiled_project.layout_renderer_texture_override",
                              "RmlUi renderer-owned s_texColor cannot be overridden.",
                              texture_path + "/name");
                    require(m_assets, texture.source, "asset", texture_path + "/source");
                    const auto* source = asset(texture.source);
                    if (source && source->kind != AssetKind::Image)
                        error("compiled_project.invalid_asset_kind",
                              "Material Application texture source must use an image Asset.",
                              texture_path + "/source");
                }
            }
            for (std::size_t dependency = 0; dependency < layout.dependencies.scripts.size();
                 ++dependency) {
                const auto& script_path = layout.dependencies.scripts[dependency];
                if (!script_path.starts_with("project:/scripts/") ||
                    !script_path.ends_with(".lua") || script_path.size() <= 21 ||
                    script_path.find("..") != std::string::npos ||
                    script_path.find('\\') != std::string::npos)
                    error(
                        "compiled_project.invalid_layout_script_path",
                        "Layout script dependency must be a contained project:/scripts/*.lua path.",
                        path + "/dependencies/scripts/" + std::to_string(dependency));
            }
            assets(layout.dependencies.stylesheets, "stylesheets");
            assets(layout.dependencies.data, "data");
            for (std::size_t dependency = 0; dependency < layout.dependencies.data.size();
                 ++dependency) {
                const auto asset = std::find_if(
                    m_input.assets.begin(), m_input.assets.end(), [&](const AssetResource& value) {
                        return value.id == layout.dependencies.data[dependency];
                    });
                if (asset != m_input.assets.end() &&
                    (asset->kind != AssetKind::Data || !is_json_data_asset_path(asset->path)))
                    error("compiled_project.invalid_data_asset",
                          "Layout data dependencies must reference JSON data Assets.",
                          path + "/dependencies/data/" + std::to_string(dependency));
            }

            std::unordered_set<LayoutInputId> input_ids;
            for (std::size_t input_index = 0; input_index < layout.contract.inputs.size();
                 ++input_index) {
                const auto& input = layout.contract.inputs[input_index];
                if (!input_ids.insert(input.id).second)
                    error("compiled_project.duplicate_layout_input",
                          "Layout contract input IDs must be unique.",
                          path + "/contract/inputs/" + std::to_string(input_index) + "/id");
                if (input.default_value &&
                    !layout_contract_value_matches(input.shape, *input.default_value))
                    error("compiled_project.invalid_layout_input_default",
                          "Layout input default must match its declared type and nullability.",
                          path + "/contract/inputs/" + std::to_string(input_index) +
                              "/defaultValue");
            }
            if (layout.contract.state && !layout_state_shape_valid(*layout.contract.state))
                error("compiled_project.invalid_layout_state_shape",
                      "Layout State Shape defaults and recursive members must be valid.",
                      path + "/contract/state");
            if (layout.contract.hud) {
                Diagnostics hud_diagnostics;
                if (!layout_hud_contract_valid(*layout.contract.hud, &hud_diagnostics,
                                               path + "/contract/hud")) {
                    for (const auto& issue : hud_diagnostics)
                        error(issue.code, issue.message, issue.source_path);
                }
            }
            if (!layout.contract.feeds.empty()) {
                Diagnostics feed_diagnostics;
                if (!layout_feed_contract_valid(layout.contract.feeds, &feed_diagnostics,
                                                path + "/contract/feeds")) {
                    for (const auto& issue : feed_diagnostics)
                        error(issue.code, issue.message, issue.source_path);
                }
            }
            const bool is_world_overlay = layout.target == LayoutTarget::SceneOverlay ||
                                          layout.target == LayoutTarget::RoomOverlay ||
                                          layout.target == LayoutTarget::CustomOverlay;
            const bool has_feed_rml =
                std::holds_alternative<InlineLayoutSource>(layout.rml) &&
                rml_has_camera_feed_element(std::get<InlineLayoutSource>(layout.rml).text);
            if (is_world_overlay && (!layout.contract.feeds.empty() || has_feed_rml))
                error("layout.camera_feed_unsupported_context",
                      "Camera feed ports and <nt-camera-feed> elements are not supported in "
                      "WorldOverlay targets.",
                      path + "/target");
            if (std::holds_alternative<InlineLayoutSource>(layout.rml) && has_feed_rml) {
                Diagnostics feed_rml_diagnostics;
                if (!validate_layout_camera_feed_rml(std::get<InlineLayoutSource>(layout.rml).text,
                                                     layout.contract.feeds, &feed_rml_diagnostics,
                                                     path + "/rml/text")) {
                    for (const auto& issue : feed_rml_diagnostics)
                        error(issue.code, issue.message, issue.source_path);
                }
            }
            std::unordered_set<LayoutSignalId> signal_ids;
            for (std::size_t signal_index = 0; signal_index < layout.contract.signals.size();
                 ++signal_index) {
                const auto& signal = layout.contract.signals[signal_index];
                if (!signal_ids.insert(signal.id).second)
                    error("compiled_project.duplicate_layout_signal",
                          "Layout contract signal IDs must be unique.",
                          path + "/contract/signals/" + std::to_string(signal_index) + "/id");
                std::unordered_set<LayoutSignalFieldId> field_ids;
                for (std::size_t field_index = 0; field_index < signal.fields.size(); ++field_index)
                    if (!field_ids.insert(signal.fields[field_index].id).second)
                        error("compiled_project.duplicate_layout_signal_field",
                              "Layout signal field IDs must be unique.",
                              path + "/contract/signals/" + std::to_string(signal_index) +
                                  "/fields/" + std::to_string(field_index) + "/id");
            }
        }
        for (std::size_t index = 0; index < m_input.scripts.size(); ++index) {
            const auto* source =
                std::get_if<ProjectFileScriptSource>(&m_input.scripts[index].source);
            if (!source)
                continue;
            const auto& path = source->path;
            if (!path.starts_with("project:/scripts/") || path.size() <= 21 ||
                path.find("..") != std::string::npos || path.find('\\') != std::string::npos)
                error(
                    "compiled_project.invalid_script_source_path",
                    "Script Module project-file source must be a contained project:/scripts/ path.",
                    item("/resources/scripts", index) + "/source/path");
        }
    }

    void validate_definitions()
    {
        validate_characters();
        validate_rooms();
        validate_interactables();
        validate_interactable_instances();
        validate_inventory_cycles();
        validate_verbs_and_interactions();
        validate_scenes();
        validate_dialogues();
        validate_maps();
        validate_direct_entrypoint();
    }

    std::optional<Model> select_character_model(const CharacterModelProfile& profile,
                                                const CharacterModelMaterials& materials,
                                                const std::string& path)
    {
        const auto* resource = asset(profile.asset);
        if (resource && resource->model_vrm && resource->model_vrm->animation_only) {
            error("model.animation_only_asset", "Animation-only VRMA cannot be mounted.",
                  path + "/asset");
            return std::nullopt;
        }
        if (!resource || resource->kind != AssetKind::Model || !resource->model_spawn) {
            error("character.model.asset", "Model Character requires a prepared Model Asset.",
                  path + "/asset");
            return std::nullopt;
        }
        NamedModelMaterials named;
        for (const auto& [slot, app] : materials) {
            named.emplace(slot,
                          ModelSpawnMaterialOverride{app.material, app.parameters, app.textures,
                                                     std::nullopt, std::nullopt, std::nullopt});
            const auto app_path = composition_pointer_child(path + "/materialOverrides", slot);
            require(m_material_interfaces, app.material, "material interface",
                    app_path + "/material");
            for (const auto& texture : app.textures) {
                const auto* source = asset(texture.source);
                if (!source || source->kind != AssetKind::Image)
                    error("compiled_project.invalid_asset_kind",
                          "Model Character Material texture requires an Image Asset.",
                          app_path + "/textures");
            }
        }
        auto selected = select_spawn_model(
            *resource->model_spawn,
            profile.scene ? std::optional<std::string_view>{*profile.scene} : std::nullopt,
            profile.roots, {}, {}, named);
        if (!selected) {
            for (const auto& diagnostic : selected.error())
                error(diagnostic.code, diagnostic.message, path);
            return std::nullopt;
        }
        for (const auto& [slot, override] : selected.value().material_overrides)
            if (override.application) {
                const auto valid = validate_model_slot_application(
                    selected.value(), slot, material_interface(override.application->material));
                if (!valid)
                    for (const auto& diagnostic : valid.error())
                        error(diagnostic.code, diagnostic.message, path + "/materialOverrides");
            }
        return std::move(selected).value();
    }

    std::optional<double> character_model_clip(const Model& model, const std::string& selector,
                                               const std::string& path,
                                               const std::optional<AssetId>& library = std::nullopt)
    {
        const auto clip = model.resolve_clip(selector, library);
        const auto* definition = clip ? model.clip_definition(*clip, library) : nullptr;
        if (!definition || (!library && std::ranges::find(model.excluded_clips, *clip) !=
                                            model.excluded_clips.end())) {
            error("character.model.clip", "Unknown or excluded Character Model clip.", path);
            return std::nullopt;
        }
        if (std::ranges::any_of(definition->channels,
                                [&](auto channel) {
                                    return channel.node >=
                                               model.playback_catalog->writable.size() ||
                                           !model.playback_catalog->writable[channel.node];
                                }) ||
            !std::ranges::includes(model.playback_catalog->morph_channels,
                                   definition->morph_channels)) {
            error("character.model.clip",
                  "Character Model clip targets an unselected or locked node or mesh.", path);
            return std::nullopt;
        }
        return definition->duration;
    }

    void character_model_morphs(const Model& model, const CharacterModelMorphWeights& morphs,
                                const std::string& path, double minimum = -4, double maximum = 4)
    {
        for (const auto& [key, weight] : morphs) {
            const auto where = composition_pointer_child(path, key);
            if (!std::isfinite(weight) || weight < minimum || weight > maximum)
                error("character.model.morph_weight", "Invalid Character Model morph weight.",
                      where);
            if (!model.playback_catalog || !model.playback_catalog->morph_keys.contains(key))
                error("character.model.morph", "Unknown Character Model morph selector.", where);
        }
    }

    void character_model_mask(const CharacterModelProfile& profile,
                              const std::optional<std::string>& mask, const std::string& path)
    {
        if (mask && !profile.layer_masks.contains(*mask))
            error("character.model.mask", "Unknown Character Model layer mask.", path);
    }

    void validate_character_model_profile(const CharacterPresentationProfile& profile,
                                          const Model& selected, const std::string& path)
    {
        const auto& model = *profile.model;
        if (!profile.layers.empty() || !profile.animation_clips.empty() ||
            profile.automatic_animations.blink || profile.automatic_animations.speaking ||
            !local_matrix(model.transform))
            error("character.model.profile", "Invalid Model Character Profile fields.", path);
        auto humanoid = selected;
        if (auto checked = apply_character_model_humanoid_profile(humanoid, model); !checked)
            error(checked.error().code, checked.error().message, path);
        for (const auto& [mask, nodes] : model.layer_masks) {
            const auto where = composition_pointer_child(path + "/layerMasks", mask);
            if (mask.empty() || nodes.empty() || nodes.size() > 512)
                error("character.model.mask", "Invalid Character Model layer mask.", where);
            std::set<std::uint32_t> seen;
            for (const auto& node : nodes) {
                const auto index = selected.resolve_character_mask_node(node);
                if (!index || !seen.insert(*index).second)
                    error("character.model.node", "Unknown or duplicate Model mask node.", where);
            }
        }
        for (std::size_t i = 0; i < profile.poses.size(); ++i) {
            const auto& pose = profile.poses[i];
            const auto where = item(path + "/poses", i);
            if (!pose.model || !pose.layers.empty()) {
                error("character.model.pose", "Model Character requires a Model pose.", where);
                continue;
            }
            const auto& p = *pose.model;
            if (p.clip)
                character_model_clip(selected, *p.clip, where + "/clip", p.clip_asset);
            else if (p.clip_asset)
                error("character.model.clip", "clipAsset requires a clip selector.", where);
            if (!std::isfinite(p.rate) || p.rate <= 0 || p.rate > 64 || p.fade_ms > 10000 ||
                p.loop_mode > MotionTrackLoop::PingPong)
                error("character.model.pose", "Invalid Model Character pose playback policy.",
                      where);
            for (const auto& [node, override] : p.node_overrides) {
                const auto location = composition_pointer_child(where + "/nodeOverrides", node);
                if (!selected.resolve_writable_node(node))
                    error("character.model.node", "Unknown or unwritable Model pose node.",
                          location);
                if (!evaluate_transform(Transform{}, override.transform, {}, {}))
                    error("character.model.node", "Invalid Model pose transform.", location);
            }
            character_model_morphs(selected, p.morph_weights, where + "/morphWeights");
        }
        if (model.blink) {
            const auto where = path + "/automaticAnimations/blink";
            const auto& blink = *model.blink;
            if (!valid_character_blink_timing(blink.timing) || !blink.close_ms || !blink.open_ms)
                error("character.model.blink", "Invalid Model Character blink timing.", where);
            if (const auto* clip = std::get_if<std::string>(&blink.target))
                character_model_clip(selected, *clip, where + "/clip");
            else if (const auto* weights = std::get_if<CharacterModelMorphWeights>(&blink.target))
                character_model_morphs(selected, *weights, where + "/morphWeights", 0, 1);
            else {
                const auto& keys = selected.playback_catalog->vrm_expression_keys;
                if (!keys || (!keys->contains("blink") &&
                              !(keys->contains("blinkLeft") && keys->contains("blinkRight"))))
                    error("character.model.blink", "VRM blink requires blink or both eye presets.",
                          where);
            }
        }
        if (model.mouth_morphs) {
            const auto where = path + "/mouthMorphs";
            if (model.mouth_morphs->size() > 512)
                error("character.model.mouth_morphs", "mouthMorphs supports at most 512 entries.",
                      where);
            std::set<std::string> seen;
            for (const auto& morph : *model.mouth_morphs) {
                if (morph.empty() || !seen.insert(morph).second)
                    error("character.model.mouth_morphs", "Duplicate or empty mouthMorphs entry.",
                          where);
                else if (!selected.playback_catalog ||
                         !selected.playback_catalog->morph_keys.contains(morph))
                    error("character.model.morph", "Unknown Character Model mouth morph selector.",
                          where);
            }
        }
        if (model.speaking) {
            const auto where = path + "/automaticAnimations/speaking";
            const auto& speaking = *model.speaking;
            if (speaking.sync_mode > SpeechSyncMode::Always ||
                !std::isfinite(speaking.voice_threshold) || speaking.voice_threshold < .005 ||
                speaking.voice_threshold > .5 || !std::isfinite(speaking.loudness_emphasis) ||
                speaking.loudness_emphasis < 0.0 || speaking.loudness_emphasis > 1.0 ||
                (speaking.viseme_smooth_ms && *speaking.viseme_smooth_ms > 500))
                error("character.model.speaking", "Invalid Model Character speech policy.", where);
            for (const auto& [viseme, binding] : speaking.visemes) {
                const auto viseme_path =
                    where + "/visemes/" +
                    std::string(viseme_names[static_cast<std::size_t>(viseme)]);
                if (binding.morph_weights.empty() && binding.expression_weights.empty())
                    error("character.model.speaking",
                          "Viseme binding requires at least one morph or expression weight.",
                          viseme_path);
                character_model_morphs(selected, binding.morph_weights,
                                       viseme_path + "/morphWeights", 0, 1);
                for (const auto& [name, weight] : binding.expression_weights) {
                    const auto& keys = selected.playback_catalog->vrm_expression_keys;
                    if (!keys || !keys->contains(name) || !std::isfinite(weight) || weight < 0 ||
                        weight > 1)
                        error("character.model.expression",
                              "Unknown VRM expression or invalid weight.",
                              composition_pointer_child(viseme_path + "/expressionWeights", name));
                }
            }
            if (const auto* clip = std::get_if<CharacterModelClip>(&speaking.target)) {
                character_model_clip(selected, clip->clip, where + "/clip");
                character_model_mask(model, clip->layer_mask, where + "/layerMask");
            } else if (const auto* target =
                           std::get_if<CharacterModelSpeechMorphs>(&speaking.target)) {
                const auto& morphs = *target;
                if (!std::isfinite(morphs.attack_ms) || morphs.attack_ms < 0 ||
                    morphs.attack_ms > 1000 || !std::isfinite(morphs.release_ms) ||
                    morphs.release_ms < 0 || morphs.release_ms > 2000 ||
                    !std::isfinite(morphs.gain) || morphs.gain <= 0 || morphs.gain > 16)
                    error("character.model.speaking", "Invalid Model speech envelope policy.",
                          where);
                character_model_morphs(selected, morphs.weights, where + "/morphWeights", 0, 1);
            } else if (std::holds_alternative<CharacterModelSpeaking::VrmDefault>(
                           speaking.target)) {
                const auto& keys = selected.playback_catalog->vrm_expression_keys;
                if (!keys || !keys->contains("aa"))
                    error("character.model.speaking", "VRM speaking requires the aa preset.",
                          where);
            } else if (speaking.visemes.empty()) {
                error("character.model.speaking",
                      "Standalone viseme speaking requires at least one viseme binding.", where);
            }
        }
    }

    void validate_characters()
    {
        // Archetype configurations can introduce Model Profiles even when no
        // declared Character currently instantiates them. Validate their
        // presentation references before admitting their resource closure.
        const auto validate = [&](const CharacterDefinition& character, const std::string& path,
                                  bool archetype) {
            if (!archetype) {
                validate_assignments(character, PropertyOwnerKind::Character, path);
                validate_inventories(character.inventories, path + "/inventories");
            }
            std::unordered_set<CharacterPresentationProfileId> profiles;
            std::unordered_set<CharacterExpressionId> expressions;
            std::unordered_set<CharacterAppearanceId> appearances;
            std::unordered_set<CharacterIdleId> idles;
            std::map<CharacterPresentationProfileId, Model> model_profiles;
            for (std::size_t profile_index = 0; profile_index < character.profiles.size();
                 ++profile_index) {
                const auto& profile = character.profiles[profile_index];
                const auto profile_path = path + "/profiles/" + std::to_string(profile_index);
                if (!profiles.insert(profile.id).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Character presentation profile ID.", profile_path + "/id");
                if (profile.model) {
                    std::unordered_set<CharacterPoseId> poses;
                    for (const auto& pose : profile.poses)
                        if (!poses.insert(pose.id).second)
                            error("compiled_project.duplicate_nested_id",
                                  "Duplicate Character pose ID.", profile_path + "/poses");
                    if (!poses.contains(profile.default_pose_id))
                        error("compiled_project.unresolved_nested_reference",
                              "Character presentation profile default pose is missing.",
                              profile_path + "/defaultPoseId");
                    if (auto selected = select_character_model(
                            *profile.model, profile.model->material_overrides, profile_path)) {
                        validate_character_model_profile(profile, *selected, profile_path);
                        model_profiles.emplace(profile.id, std::move(*selected));
                    }
                    continue;
                }
                std::unordered_set<CharacterPresentationLayerId> layers;
                std::unordered_set<std::string> roles;
                for (std::size_t layer_index = 0; layer_index < profile.layers.size();
                     ++layer_index) {
                    if (!layers.insert(profile.layers[layer_index].id).second)
                        error("compiled_project.duplicate_nested_id",
                              "Duplicate Character presentation layer ID.",
                              profile_path + "/layers/" + std::to_string(layer_index) + "/id");
                    if (profile.layers[layer_index].role)
                        roles.insert(*profile.layers[layer_index].role);
                }
                std::unordered_set<CharacterPoseId> poses;
                for (std::size_t pose_index = 0; pose_index < profile.poses.size(); ++pose_index) {
                    const auto& pose = profile.poses[pose_index];
                    const auto pose_path = profile_path + "/poses/" + std::to_string(pose_index);
                    if (pose.model)
                        error("character.model.pose", "Layered Profile cannot use a Model pose.",
                              pose_path);
                    if (!poses.insert(pose.id).second)
                        error("compiled_project.duplicate_nested_id",
                              "Duplicate Character pose ID.", pose_path + "/id");
                    std::unordered_set<CharacterPresentationLayerId> pose_layers;
                    for (std::size_t layer_index = 0; layer_index < pose.layers.size();
                         ++layer_index) {
                        const auto& layer = pose.layers[layer_index];
                        const auto layer_path =
                            pose_path + "/layers/" + std::to_string(layer_index);
                        if (!pose_layers.insert(layer.layer_id).second)
                            error("compiled_project.duplicate_nested_id",
                                  "Duplicate Character pose layer ID.", layer_path + "/layerId");
                        if (!layers.contains(layer.layer_id))
                            error("compiled_project.unresolved_nested_reference",
                                  "Character pose references a missing presentation layer.",
                                  layer_path + "/layerId");
                        if (layer.visual)
                            validate_visual(*layer.visual, layer_path + "/visual");
                        if (layer.material)
                            require(m_material_interfaces, *layer.material, "material",
                                    layer_path + "/material");
                    }
                }
                if (!poses.contains(profile.default_pose_id))
                    error("compiled_project.unresolved_nested_reference",
                          "Character presentation profile default pose is missing.",
                          profile_path + "/defaultPoseId");
                std::unordered_set<CharacterAnimationClipId> clips;
                for (std::size_t clip_index = 0; clip_index < profile.animation_clips.size();
                     ++clip_index) {
                    const auto& clip = profile.animation_clips[clip_index];
                    const auto clip_path =
                        profile_path + "/animationClips/" + std::to_string(clip_index);
                    if (!clips.insert(clip.id).second)
                        error("compiled_project.duplicate_nested_id",
                              "Duplicate Character animation clip ID.", clip_path + "/id");
                    if (clip.frames.empty())
                        error("compiled_project.invalid_character_animation_clip",
                              "Character animation clip requires at least one frame.",
                              clip_path + "/frames");
                    for (std::size_t frame_index = 0; frame_index < clip.frames.size();
                         ++frame_index) {
                        const auto& frame = clip.frames[frame_index];
                        const auto frame_path =
                            clip_path + "/frames/" + std::to_string(frame_index);
                        if (frame.duration_ms == 0)
                            error("compiled_project.invalid_character_animation_clip",
                                  "Character animation frame duration must be positive.",
                                  frame_path + "/durationMs");
                        std::unordered_set<CharacterPresentationLayerId> frame_layers;
                        for (std::size_t layer_index = 0; layer_index < frame.layers.size();
                             ++layer_index) {
                            const auto& layer = frame.layers[layer_index];
                            const auto layer_path =
                                frame_path + "/layers/" + std::to_string(layer_index);
                            if (!frame_layers.insert(layer.layer_id).second)
                                error("compiled_project.duplicate_nested_id",
                                      "Duplicate Character animation frame layer ID.",
                                      layer_path + "/layerId");
                            if (!layers.contains(layer.layer_id))
                                error("compiled_project.unresolved_nested_reference",
                                      "Character animation frame references a missing layer.",
                                      layer_path + "/layerId");
                            if (layer.visual.specified && layer.visual.value)
                                validate_visual(*layer.visual.value, layer_path + "/visual");
                            if (layer.material.specified && layer.material.value)
                                require(m_material_interfaces, *layer.material.value, "material",
                                        layer_path + "/material");
                        }
                    }
                }
                const auto validate_automatic = [&](const auto& automatic,
                                                    const std::string& automatic_path) {
                    if (!clips.contains(automatic.clip_id))
                        error("compiled_project.unresolved_nested_reference",
                              "Character automatic animation references a missing clip.",
                              automatic_path + "/clipId");
                    if (!roles.contains(automatic.role))
                        error("compiled_project.unresolved_nested_reference",
                              "Character automatic animation references an unused semantic role.",
                              automatic_path + "/role");
                };
                if (profile.automatic_animations.blink) {
                    validate_automatic(*profile.automatic_animations.blink,
                                       profile_path + "/automaticAnimations/blink");
                    if (!valid_character_blink_timing(profile.automatic_animations.blink->timing()))
                        error("compiled_project.invalid_character_animation_clip",
                              "Invalid automatic blink timing.",
                              profile_path + "/automaticAnimations/blink");
                }
                if (profile.automatic_animations.speaking) {
                    validate_automatic(*profile.automatic_animations.speaking,
                                       profile_path + "/automaticAnimations/speaking");
                    const auto& speaking = *profile.automatic_animations.speaking;
                    if (speaking.sync_mode > SpeechSyncMode::Always ||
                        !std::isfinite(speaking.voice_threshold) ||
                        speaking.voice_threshold < .005 || speaking.voice_threshold > .5)
                        error("compiled_project.invalid_character_animation_clip",
                              "Invalid automatic speaking synchronization.",
                              profile_path + "/automaticAnimations/speaking");
                }
            }
            const auto validate_overrides = [&](const auto& entry, const std::string& entry_path) {
                std::unordered_set<CharacterPresentationProfileId> seen_profiles;
                for (std::size_t profile_index = 0; profile_index < entry.profiles.size();
                     ++profile_index) {
                    const auto& profile_override = entry.profiles[profile_index];
                    const auto override_path =
                        entry_path + "/profiles/" + std::to_string(profile_index);
                    if (!seen_profiles.insert(profile_override.profile_id).second)
                        error("compiled_project.duplicate_nested_id",
                              "Duplicate Character semantic profile override.",
                              override_path + "/profileId");
                    const auto profile =
                        std::ranges::find_if(character.profiles, [&](const auto& candidate) {
                            return candidate.id == profile_override.profile_id;
                        });
                    if (profile == character.profiles.end()) {
                        error("compiled_project.unresolved_nested_reference",
                              "Character semantic override references a missing profile.",
                              override_path + "/profileId");
                        continue;
                    }
                    if (profile->model) {
                        if (!profile_override.layers.empty())
                            error("character.model.override-kind",
                                  "Model Profile cannot use layered overrides.", override_path);
                        if (profile_override.model) {
                            const auto& override = *profile_override.model;
                            if constexpr (std::is_same_v<std::decay_t<decltype(entry)>,
                                                         CharacterAppearance>) {
                                if (override.clip || override.clip_asset || override.layer_mask ||
                                    override.fade_ms || !override.expression_weights.empty() ||
                                    override.blink_policy !=
                                        CharacterExpressionBlinkPolicy::Inherit ||
                                    override.mouth_policy !=
                                        CharacterExpressionMouthPolicy::Override)
                                    error("character.model.override-kind",
                                          "Model Appearance cannot use Expression playback.",
                                          override_path);
                            } else if (!override.node_visibility.empty())
                                error("character.model.override-kind",
                                      "Model Expression cannot override node visibility.",
                                      override_path);
                            if (override.fade_ms > 10000 || override.node_visibility.size() > 512)
                                error("character.model.override-kind",
                                      "Invalid Model semantic override bounds.", override_path);
                            if (const auto model = model_profiles.find(profile->id);
                                model != model_profiles.end()) {
                                character_model_morphs(model->second, override.morph_weights,
                                                       override_path + "/morphWeights");
                                for (const auto& [name, weight] : override.expression_weights) {
                                    const auto& keys =
                                        model->second.playback_catalog->vrm_expression_keys;
                                    if (!keys || !keys->contains(name) || !std::isfinite(weight) ||
                                        weight < 0 || weight > 1)
                                        error("character.model.expression",
                                              "Unknown VRM expression or invalid weight.",
                                              composition_pointer_child(
                                                  override_path + "/expressionWeights", name));
                                }
                                if (override.clip)
                                    character_model_clip(model->second, *override.clip,
                                                         override_path + "/clip",
                                                         override.clip_asset);
                                else if (override.clip_asset)
                                    error("character.model.clip",
                                          "clipAsset requires a clip selector.", override_path);
                                character_model_mask(*profile->model, override.layer_mask,
                                                     override_path + "/layerMask");
                                for (const auto& [node, visible] : override.node_visibility) {
                                    (void)visible;
                                    if (!model->second.resolve_node(node))
                                        error("character.model.node",
                                              "Unknown Model visibility node.",
                                              composition_pointer_child(
                                                  override_path + "/nodeVisibility", node));
                                }
                            }
                            if (!override.material_overrides.empty()) {
                                auto materials = profile->model->material_overrides;
                                for (const auto& [slot, material] : override.material_overrides)
                                    materials.insert_or_assign(slot, material);
                                select_character_model(*profile->model, materials, override_path);
                            }
                        }
                        continue;
                    }
                    if (profile_override.model) {
                        error("character.model.override-kind",
                              "Layered Profile cannot use Model overrides.", override_path);
                        continue;
                    }
                    std::unordered_set<CharacterPresentationLayerId> seen_layers;
                    for (std::size_t layer_index = 0; layer_index < profile_override.layers.size();
                         ++layer_index) {
                        const auto& layer = profile_override.layers[layer_index];
                        const auto layer_path =
                            override_path + "/layers/" + std::to_string(layer_index);
                        if (!seen_layers.insert(layer.layer_id).second)
                            error("compiled_project.duplicate_nested_id",
                                  "Duplicate Character semantic layer override.",
                                  layer_path + "/layerId");
                        if (std::ranges::none_of(profile->layers, [&](const auto& candidate) {
                                return candidate.id == layer.layer_id;
                            }))
                            error("compiled_project.unresolved_nested_reference",
                                  "Character semantic override references a missing layer.",
                                  layer_path + "/layerId");
                        if (layer.visual.specified && layer.visual.value)
                            validate_visual(*layer.visual.value, layer_path + "/visual");
                        if (layer.material.specified && layer.material.value)
                            require(m_material_interfaces, *layer.material.value, "material",
                                    layer_path + "/material");
                    }
                }
            };
            for (std::size_t expression_index = 0; expression_index < character.expressions.size();
                 ++expression_index) {
                const auto& expression = character.expressions[expression_index];
                if (!expressions.insert(expression.id).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Character expression ID.",
                          path + "/expressions/" + std::to_string(expression_index) + "/id");
                validate_overrides(expression,
                                   path + "/expressions/" + std::to_string(expression_index));
            }
            for (std::size_t appearance_index = 0; appearance_index < character.appearances.size();
                 ++appearance_index) {
                const auto& appearance = character.appearances[appearance_index];
                if (!appearances.insert(appearance.id).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Character appearance ID.",
                          path + "/appearances/" + std::to_string(appearance_index) + "/id");
                validate_overrides(appearance,
                                   path + "/appearances/" + std::to_string(appearance_index));
            }
            std::unordered_set<CharacterGestureId> gestures;
            for (std::size_t gesture_index = 0; gesture_index < character.gestures.size();
                 ++gesture_index) {
                const auto& gesture = character.gestures[gesture_index];
                const auto gesture_path = path + "/gestures/" + std::to_string(gesture_index);
                if (!gestures.insert(gesture.id).second)
                    error("compiled_project.duplicate_nested_id", "Duplicate Character gesture ID.",
                          gesture_path + "/id");
                std::unordered_set<CharacterPresentationProfileId> gesture_profiles;
                for (std::size_t profile_index = 0; profile_index < gesture.profiles.size();
                     ++profile_index) {
                    const auto& gesture_profile = gesture.profiles[profile_index];
                    const auto gesture_profile_path =
                        gesture_path + "/profiles/" + std::to_string(profile_index);
                    if (!gesture_profiles.insert(gesture_profile.profile_id).second)
                        error("compiled_project.duplicate_nested_id",
                              "Duplicate Character gesture profile mapping.",
                              gesture_profile_path + "/profileId");
                    const auto profile =
                        std::ranges::find_if(character.profiles, [&](const auto& candidate) {
                            return candidate.id == gesture_profile.profile_id;
                        });
                    if (profile == character.profiles.end()) {
                        error("compiled_project.unresolved_nested_reference",
                              "Character gesture references a missing presentation profile.",
                              gesture_profile_path + "/profileId");
                        continue;
                    }
                    std::uint64_t duration_ms = 0;
                    if (profile->model) {
                        if (!gesture_profile.model_clip || gesture_profile.clip_id) {
                            error("character.model.gesture", "Model Gesture requires a Model clip.",
                                  gesture_profile_path);
                            continue;
                        }
                        const auto& clip = *gesture_profile.model_clip;
                        character_model_mask(*profile->model, clip.layer_mask,
                                             gesture_profile_path + "/layerMask");
                        if (gesture_profile.fade_in_ms > 10000 ||
                            gesture_profile.fade_out_ms > 10000)
                            error("character.model.gesture", "Invalid Model Gesture fade timing.",
                                  gesture_profile_path);
                        const auto model = model_profiles.find(profile->id);
                        if (model == model_profiles.end())
                            continue;
                        const auto duration =
                            character_model_clip(model->second, clip.clip,
                                                 gesture_profile_path + "/clip", clip.clip_asset);
                        if (!duration || !std::isfinite(*duration) || *duration <= 0 ||
                            *duration >=
                                static_cast<double>(std::numeric_limits<std::uint64_t>::max()) /
                                    1000)
                            continue;
                        duration_ms = static_cast<std::uint64_t>(std::ceil(*duration * 1000));
                    } else {
                        if (gesture_profile.model_clip || !gesture_profile.clip_id) {
                            error("character.model.gesture",
                                  "Layered Gesture requires a layered clip.", gesture_profile_path);
                            continue;
                        }
                        const auto clip = std::ranges::find_if(
                            profile->animation_clips, [&](const auto& candidate) {
                                return candidate.id == gesture_profile.clip_id;
                            });
                        if (clip == profile->animation_clips.end()) {
                            error("compiled_project.unresolved_nested_reference",
                                  "Character gesture references a missing animation clip.",
                                  gesture_profile_path + "/clipId");
                            continue;
                        }
                        for (const auto& frame : clip->frames)
                            duration_ms += frame.duration_ms;
                    }
                    std::unordered_set<CharacterGestureCueId> cues;
                    for (std::size_t cue_index = 0; cue_index < gesture_profile.cues.size();
                         ++cue_index) {
                        const auto& cue = gesture_profile.cues[cue_index];
                        const auto cue_path =
                            gesture_profile_path + "/cues/" + std::to_string(cue_index);
                        std::visit(
                            [&](const auto& value) {
                                if (!cues.insert(value.id).second)
                                    error("compiled_project.duplicate_nested_id",
                                          "Duplicate Character gesture cue ID.", cue_path + "/id");
                                if (value.at_ms > duration_ms)
                                    error("compiled_project.invalid_character_gesture_cue",
                                          "Character gesture cue occurs after its animation clip.",
                                          cue_path + "/atMs");
                                using T = std::decay_t<decltype(value)>;
                                if constexpr (std::is_same_v<T, CharacterAudioGestureCue>)
                                    require(m_assets, value.asset, "asset", cue_path + "/asset");
                            },
                            cue);
                    }
                }
            }
            for (const auto& idle : character.idles) {
                idles.insert(idle.id);
                std::set<CharacterPresentationProfileId> mapped;
                for (const auto& mapping : idle.profiles) {
                    const auto where = path + "/idles/" + idle.id.text() + "/profiles";
                    const auto profile = std::ranges::find(character.profiles, mapping.profile_id,
                                                           &CharacterPresentationProfile::id);
                    if (!mapped.insert(mapping.profile_id).second ||
                        profile == character.profiles.end() || !profile->model) {
                        error("character.model.idle", "Idle clip requires a unique Model Profile.",
                              where);
                        continue;
                    }
                    if (!std::isfinite(mapping.weight) || mapping.weight < 0 || mapping.weight > 1)
                        error("character.model.idle", "Invalid Model Idle weight.", where);
                    character_model_mask(*profile->model, mapping.clip.layer_mask,
                                         where + "/layerMask");
                    if (const auto model = model_profiles.find(profile->id);
                        model != model_profiles.end())
                        character_model_clip(model->second, mapping.clip.clip, where + "/clip",
                                             mapping.clip.clip_asset);
                }
            }
            if (!profiles.contains(character.defaults.profile_id))
                error("compiled_project.unresolved_nested_reference", "Default profile is missing.",
                      path + "/defaults/profileId");
            if (!expressions.contains(character.defaults.expression_id))
                error("compiled_project.unresolved_nested_reference",
                      "Default expression is missing.", path + "/defaults/expressionId");
            if (character.defaults.appearance_id &&
                !appearances.contains(*character.defaults.appearance_id))
                error("compiled_project.unresolved_nested_reference",
                      "Default appearance is missing.", path + "/defaults/appearanceId");
            if (character.defaults.idle_id && !idles.contains(*character.defaults.idle_id))
                error("compiled_project.unresolved_nested_reference", "Default idle is missing.",
                      path + "/defaults/idleId");
            if (character.dialogue.speech_blip) {
                if (const auto* config =
                        std::get_if<SpeechBlipConfig>(&*character.dialogue.speech_blip))
                    validate_speech_blip(*config, path + "/dialogue/speechBlip",
                                         "character.invalid_speech_blip");
            }
            if (!archetype)
                validate_character_location(character.initial_world_state.location,
                                            path + "/initialWorldState/location");
        };
        for (std::size_t index = 0; index < m_input.characters.size(); ++index)
            validate(m_input.characters[index], item("/definitions/characters", index), false);
        for (std::size_t index = 0; index < m_input.archetypes.size(); ++index)
            if (const auto* character =
                    std::get_if<CharacterDefinition>(&m_input.archetypes[index].configuration);
                character && std::ranges::any_of(character->profiles, [](const auto& profile) {
                    return profile.model.has_value();
                }))
                validate(*character, item("/archetypes", index) + "/configuration", true);
    }

    void validate_rooms()
    {
        const auto command_is_immediate = [&](const auto& self,
                                              const GameplayCommand& command) -> bool {
            return std::visit(
                [&](const auto& typed) {
                    using T = std::decay_t<decltype(typed)>;
                    if constexpr (std::is_same_v<T, CallSceneCommand> ||
                                  std::is_same_v<T, CallDialogueCommand> ||
                                  std::is_same_v<T, NotifyCommand> ||
                                  std::is_same_v<T, RunLuaCommand>)
                        return false;
                    else if constexpr (std::is_same_v<T, IfGameplayCommand>)
                        return std::ranges::all_of(
                                   typed.then_commands,
                                   [&](const auto& child) { return self(self, child); }) &&
                               std::ranges::all_of(typed.else_commands, [&](const auto& child) {
                                   return self(self, child);
                               });
                    else
                        return true;
                },
                command.value);
        };
        const auto validate_precommit_program = [&](const std::vector<GameplayCommand>& commands,
                                                    const std::string& path) {
            validate_gameplay_commands(commands, path);
            if (!std::ranges::all_of(commands, [&](const auto& command) {
                    return command_is_immediate(command_is_immediate, command);
                }))
                error("compiled_project.yielding_room_precommit_command",
                      "Before Leave and Before Enter Room programs admit only immediate Gameplay "
                      "Commands.",
                      path);
        };
        for (std::size_t index = 0; index < m_input.rooms.size(); ++index) {
            const auto& value = m_input.rooms[index];
            const auto path = item("/definitions/rooms", index);
            std::array<std::unordered_map<std::int32_t, std::string>, 3> presentation_orders;
            const auto presentation_plane_index =
                [](PresentationPlane plane) -> std::optional<std::size_t> {
                switch (plane) {
                case PresentationPlane::WorldBackground:
                    return 0;
                case PresentationPlane::WorldContent:
                    return 1;
                case PresentationPlane::WorldOverlay:
                    return 2;
                default:
                    return std::nullopt;
                }
            };
            const auto register_presentation_order = [&](PresentationPlane plane,
                                                         std::int32_t order,
                                                         const std::string& order_path) {
                const auto plane_index = presentation_plane_index(plane);
                if (!plane_index) {
                    error("compiled_project.invalid_room_presentation_plane",
                          "Room author-ordered presentation occurrence uses an unsupported plane.",
                          order_path);
                    return;
                }
                auto& orders = presentation_orders[*plane_index];
                if (const auto [found, inserted] = orders.emplace(order, order_path); !inserted)
                    error("compiled_project.duplicate_room_presentation_order",
                          "Room presentation order must be unique within its Presentation Plane; "
                          "the same order is already used at '" +
                              found->second + "'.",
                          order_path);
            };
            validate_assignments(value, PropertyOwnerKind::Room, path);
            validate_features(value, path);
            validate_text(value.description, path + "/description");
            validate_background(value.background, path + "/background");
            validate_condition(value.lifecycle.can_enter, path + "/lifecycle/canEnter");
            validate_condition(value.lifecycle.can_leave, path + "/lifecycle/canLeave");
            validate_precommit_program(value.lifecycle.before_leave,
                                       path + "/lifecycle/beforeLeave");
            validate_precommit_program(value.lifecycle.before_enter,
                                       path + "/lifecycle/beforeEnter");
            validate_gameplay_commands(value.lifecycle.after_leave, path + "/lifecycle/afterLeave");
            validate_gameplay_commands(value.lifecycle.after_enter, path + "/lifecycle/afterEnter");
            validate_gameplay_commands(value.lifecycle.on_leave_rejected,
                                       path + "/lifecycle/onLeaveRejected");
            validate_gameplay_commands(value.lifecycle.on_enter_rejected,
                                       path + "/lifecycle/onEnterRejected");
            std::unordered_set<RoomOverlayId> overlay_ids;
            for (std::size_t overlay = 0; overlay < value.overlays.size(); ++overlay) {
                if (!overlay_ids.insert(value.overlays[overlay].id).second)
                    error("compiled_project.duplicate_nested_id", "Duplicate Room overlay ID.",
                          path + "/overlays/" + std::to_string(overlay) + "/id");
                require(m_layouts, value.overlays[overlay].layout, "layout",
                        path + "/overlays/" + std::to_string(overlay) + "/layout");
                validate_condition(value.overlays[overlay].condition,
                                   path + "/overlays/" + std::to_string(overlay) + "/condition");
                register_presentation_order(
                    PresentationPlane::WorldOverlay, value.overlays[overlay].order,
                    path + "/overlays/" + std::to_string(overlay) + "/order");
            }
            std::unordered_set<RoomPlacementId> placement_ids;
            for (std::size_t placement_index = 0; placement_index < value.placements.size();
                 ++placement_index) {
                const auto& placed = value.placements[placement_index];
                const auto placement_path = path + "/placements/" + std::to_string(placement_index);
                if (!placement_ids.insert(placed.id).second)
                    error("compiled_project.duplicate_nested_id", "Duplicate Room placement ID.",
                          placement_path + "/id");
                if (placed.presentation.layout)
                    require(m_layouts, *placed.presentation.layout, "layout",
                            placement_path + "/presentation/layout");
                if (placed.presentation.layout.has_value() !=
                    placed.presentation.layout_order.has_value())
                    error("compiled_project.invalid_room_placement_layout_order",
                          "Room placement layoutOrder must be present exactly when a Layout is "
                          "attached.",
                          placement_path + "/presentation/layoutOrder");
                if (placed.presentation.layout_order)
                    register_presentation_order(PresentationPlane::WorldOverlay,
                                                *placed.presentation.layout_order,
                                                placement_path + "/presentation/layoutOrder");
                if (placed.presentation.label)
                    validate_text(*placed.presentation.label,
                                  placement_path + "/presentation/label");
            }
            std::unordered_set<RoomCastEntryId> cast_ids;
            for (std::size_t cast_index = 0; cast_index < value.cast.size(); ++cast_index) {
                const auto& entry = value.cast[cast_index];
                const auto cast_path = path + "/cast/" + std::to_string(cast_index);
                if (!cast_ids.insert(entry.id).second)
                    error("compiled_project.duplicate_nested_id", "Duplicate Room cast ID.",
                          cast_path + "/id");
                require(m_characters, entry.character, "character", cast_path + "/character");
                if (!placement(RoomPlacementRef{value.identity.id, entry.placement_id}))
                    error("compiled_project.unresolved_nested_reference",
                          "Room cast references a missing placement.", cast_path + "/placementId");
                validate_condition(entry.condition, cast_path + "/condition");
                register_presentation_order(PresentationPlane::WorldContent, entry.order,
                                            cast_path + "/order");
                const auto character = m_characters.find(entry.character);
                if (character != m_characters.end()) {
                    const auto& definition = m_input.characters[character->second];
                    const auto profile_id =
                        entry.profile_id.value_or(definition.defaults.profile_id);
                    const auto profile =
                        std::ranges::find_if(definition.profiles, [&](const auto& candidate) {
                            return candidate.id == profile_id;
                        });
                    if (profile == definition.profiles.end())
                        error("compiled_project.unresolved_nested_reference",
                              "Room cast profile is absent from its Character.",
                              cast_path + "/profileId");
                    else if (profile->model)
                        error("character.model.canvas",
                              "Model Character requires a World3D Stage cast slot.",
                              cast_path + "/profileId");
                    if (entry.pose_id && profile != definition.profiles.end() &&
                        std::ranges::none_of(profile->poses, [&](const auto& pose) {
                            return pose.id == *entry.pose_id;
                        }))
                        error("compiled_project.unresolved_nested_reference",
                              "Room cast pose is absent from its Character.",
                              cast_path + "/poseId");
                    if (entry.expression_id) {
                        const auto found = std::ranges::find_if(
                            definition.expressions, [&](const auto& candidate) {
                                return candidate.id == *entry.expression_id;
                            });
                        if (found == definition.expressions.end())
                            error("compiled_project.unresolved_nested_reference",
                                  "Room cast expression is absent from its Character.",
                                  cast_path + "/expressionId");
                    }
                    if (entry.appearance_id &&
                        std::ranges::none_of(definition.appearances, [&](const auto& appearance) {
                            return appearance.id == *entry.appearance_id;
                        }))
                        error("compiled_project.unresolved_nested_reference",
                              "Room cast appearance is absent from its Character.",
                              cast_path + "/appearanceId");
                    if (entry.idle_id &&
                        std::ranges::none_of(definition.idles, [&](const auto& idle) {
                            return idle.id == *entry.idle_id;
                        }))
                        error("compiled_project.unresolved_nested_reference",
                              "Room cast idle is absent from its Character.",
                              cast_path + "/idleId");
                }
            }
            std::unordered_set<RoomInteractableEntryId> interactable_ids;
            for (std::size_t interactable_index = 0;
                 interactable_index < value.interactables.size(); ++interactable_index) {
                const auto& entry = value.interactables[interactable_index];
                const auto entry_path =
                    path + "/interactables/" + std::to_string(interactable_index);
                if (!interactable_ids.insert(entry.id).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Room interactable occurrence ID.", entry_path + "/id");
                require(m_interactable_instances, entry.interactable, "interactable instance",
                        entry_path + "/interactable");
                if (!placement(RoomPlacementRef{value.identity.id, entry.placement_id}))
                    error("compiled_project.unresolved_nested_reference",
                          "Room interactable occurrence references a missing placement.",
                          entry_path + "/placementId");
                validate_condition(entry.condition, entry_path + "/condition");
                register_presentation_order(PresentationPlane::WorldContent, entry.order,
                                            entry_path + "/order");
            }
            std::unordered_set<RoomPropId> prop_ids;
            for (std::size_t prop_index = 0; prop_index < value.props.size(); ++prop_index) {
                const auto& prop = value.props[prop_index];
                const auto prop_path = path + "/props/" + std::to_string(prop_index);
                if (!prop_ids.insert(prop.id).second)
                    error("compiled_project.duplicate_nested_id", "Duplicate Room prop ID.",
                          prop_path + "/id");
                if (!placement(RoomPlacementRef{value.identity.id, prop.placement_id}))
                    error("compiled_project.unresolved_nested_reference",
                          "Room prop references a missing placement.", prop_path + "/placementId");
                if (!prop.asset && !prop.material)
                    error("compiled_project.invalid_room_prop",
                          "Room prop requires an asset and/or material.", prop_path);
                if (prop.asset)
                    require(m_assets, *prop.asset, "asset", prop_path + "/asset");
                validate_condition(prop.condition, prop_path + "/condition");
                register_presentation_order(PresentationPlane::WorldContent, prop.order,
                                            prop_path + "/order");
            }
            std::unordered_set<RoomEnvironmentId> environment_ids;
            for (std::size_t environment_index = 0; environment_index < value.environments.size();
                 ++environment_index) {
                const auto& environment = value.environments[environment_index];
                const auto environment_path =
                    path + "/environments/" + std::to_string(environment_index);
                if (!environment_ids.insert(environment.id).second)
                    error("compiled_project.duplicate_nested_id", "Duplicate Room environment ID.",
                          environment_path + "/id");
                if (environment.visual)
                    validate_visual(*environment.visual, environment_path + "/visual");
                validate_condition(environment.condition, environment_path + "/condition");
                register_presentation_order(environment.plane, environment.order,
                                            environment_path + "/order");
            }
            std::unordered_set<RoomScriptHookKind> script_hook_kinds;
            for (std::size_t hook_index = 0; hook_index < value.script_hooks.size(); ++hook_index) {
                const auto& mapping = value.script_hooks[hook_index];
                const auto hook_path = path + "/scriptHooks/" + std::to_string(hook_index);
                if (!script_hook_kinds.insert(mapping.hook).second)
                    error("compiled_project.duplicate_hook_mapping",
                          "Duplicate Room script hook mapping.", hook_path + "/hook");
                require(m_scripts, mapping.handler.module, "script", hook_path + "/handler/module");
            }
            std::unordered_set<RoomExitId> exit_ids;
            std::unordered_set<RoomExitDirection> exit_directions;
            for (std::size_t exit_index = 0; exit_index < value.exits.size(); ++exit_index) {
                const auto& linked_exit = value.exits[exit_index];
                const auto exit_path = path + "/exits/" + std::to_string(exit_index);
                if (!exit_ids.insert(linked_exit.id).second)
                    error("compiled_project.duplicate_nested_id", "Duplicate Room exit ID.",
                          exit_path + "/id");
                if (!exit_directions.insert(linked_exit.direction).second)
                    error("compiled_project.duplicate_room_exit_direction",
                          "Each Room exit direction may be used once.", exit_path + "/direction");
                require(m_rooms, linked_exit.target, "room", exit_path + "/target");
                validate_condition(linked_exit.condition, exit_path + "/condition");
                validate_text(linked_exit.label, exit_path + "/label");
                if (linked_exit.transition) {
                    validate_transition(*linked_exit.transition, exit_path + "/transition");
                    if (is_room_camera_transition(linked_exit.transition->kind)) {
                        const auto* spatial = m_input.spatial.get();
                        if (!spatial || !spatial->room_mounts.contains(value.identity.id) ||
                            !spatial->room_mounts.contains(linked_exit.target)) {
                            error("room_navigation.camera_stage_not_retained",
                                  "Exit Camera transition requires a continuous Stage mounted by "
                                  "both Rooms.",
                                  exit_path + "/transition/stage");
                        } else {
                            std::vector<const Stage*> retained;
                            for (const auto& mount :
                                 spatial->room_mounts.find(value.identity.id)->second) {
                                const auto& selected = linked_exit.transition->camera_stage;
                                if (selected && *selected != mount.stage)
                                    continue;
                                if (find_continuous_room_mount(*spatial, value.identity.id,
                                                               mount.stage) &&
                                    find_continuous_room_mount(*spatial, linked_exit.target,
                                                               mount.stage))
                                    retained.push_back(&spatial->stages.find(mount.stage)->second);
                            }
                            if (retained.size() != 1)
                                error(retained.empty() ? "room_navigation.camera_stage_not_retained"
                                                       : "room_navigation.camera_stage_ambiguous",
                                      "Exit Camera transition must resolve exactly one retained "
                                      "continuous Stage.",
                                      exit_path + "/transition/stage");
                            else {
                                const auto* stage = retained.front();
                                const auto primary =
                                    resolve_stage_output(stage->outputs, std::nullopt);
                                const auto projection =
                                    [&](const RoomId& room) -> std::optional<std::size_t> {
                                    const auto* mount =
                                        find_continuous_room_mount(*spatial, room, stage->id);
                                    if (!primary)
                                        return std::nullopt;
                                    // An inherited Camera can depend on an earlier visit. Its
                                    // compatibility is resolved at runtime.
                                    if (!mount || !mount->camera)
                                        return std::nullopt;
                                    const auto find = [&](const auto& self,
                                                          const std::vector<StageNode>& nodes)
                                        -> std::optional<std::size_t> {
                                        for (const auto& node : nodes) {
                                            if (node.id == *mount->camera)
                                                for (const auto& attachment : node.attachments)
                                                    if (const auto* camera =
                                                            std::get_if<Camera>(&attachment))
                                                        return camera->projection.index();
                                            if (auto result = self(self, node.children))
                                                return result;
                                        }
                                        return std::nullopt;
                                    };
                                    return find(find, stage->nodes);
                                };
                                const auto from = projection(value.identity.id);
                                const auto to = projection(linked_exit.target);
                                if (from && to && *from != *to)
                                    error("room_navigation.camera_projection_incompatible",
                                          "Exit Camera transition has incompatible authored "
                                          "projections.",
                                          exit_path + "/transition");
                            }
                        }
                    }
                }
                validate_gameplay_commands(linked_exit.on_rejected, exit_path + "/onRejected");
            }
            std::vector<ReachabilityMatch> reachability_matches;
            for (std::size_t i = 0; i < value.reachability.size(); ++i) {
                const auto& rule = value.reachability[i];
                const auto rule_path = item(path + "/reachability", i);
                if (std::ranges::find(reachability_matches, rule.match) !=
                    reachability_matches.end())
                    error("compiled_project.duplicate_reachability_match",
                          "Each Reachability match may be declared only once.",
                          rule_path + "/match");
                reachability_matches.push_back(rule.match);
                if (const auto* subject = std::get_if<InteractionSubject>(&rule.match))
                    validate_interaction_subject(*subject, rule_path + "/match/subject");
                else if (const auto* sibling = std::get_if<RoomId>(&rule.match)) {
                    require(m_rooms, *sibling, "room", rule_path + "/match/room");
                    bool shared = false;
                    if (m_input.spatial && *sibling != value.identity.id) {
                        const auto mounts = m_input.spatial->room_mounts.find(value.identity.id);
                        if (mounts != m_input.spatial->room_mounts.end())
                            shared = std::ranges::any_of(mounts->second, [&](const auto& mount) {
                                return find_continuous_room_mount(*m_input.spatial, *sibling,
                                                                  mount.stage) != nullptr;
                            });
                    }
                    if (!shared)
                        error("compiled_project.invalid_reachability_room",
                              "Reachability Room match requires a sibling on a shared continuous "
                              "Stage.",
                              rule_path + "/match/room");
                }
                if (const auto* distant = std::get_if<DistantVerbReachability>(&rule.policy)) {
                    std::set<VerbId> verbs;
                    for (const auto& verb : distant->verbs) {
                        require(m_verbs, verb, "verb", rule_path + "/verbs");
                        if (!verbs.insert(verb).second)
                            error("compiled_project.duplicate_reachability_verb",
                                  "Distant Verb allowlist must contain unique Verbs.",
                                  rule_path + "/verbs");
                    }
                    if (verbs.empty())
                        error("compiled_project.empty_reachability_verbs",
                              "Distant Verb allowlist must not be empty.", rule_path + "/verbs");
                } else if (const auto* approach =
                               std::get_if<ApproachExitReachability>(&rule.policy);
                           approach && !exit_ids.contains(approach->exit))
                    error("compiled_project.invalid_reachability_exit",
                          "Approach Exit must belong to the Room declaring Reachability.",
                          rule_path + "/approachExit");
            }
            if (!value.hotspots.empty()) {
                if (!value.background.asset)
                    error("compiled_project.hotspot_source_image_required",
                          "Room hotspots require a background image Asset.",
                          path + "/background/asset");
                else if (const auto* source = asset(*value.background.asset);
                         source && source->kind != AssetKind::Image)
                    error("compiled_project.hotspot_source_image_invalid",
                          "Room hotspot source Asset must be an image.",
                          path + "/background/asset");
            }
            std::unordered_set<HotspotId> hotspot_ids;
            for (std::size_t hotspot_index = 0; hotspot_index < value.hotspots.size();
                 ++hotspot_index) {
                const auto& hotspot = value.hotspots[hotspot_index];
                const auto hotspot_path = path + "/hotspots/" + std::to_string(hotspot_index);
                if (!hotspot_ids.insert(hotspot.id).second)
                    error("compiled_project.duplicate_nested_id", "Duplicate Room hotspot ID.",
                          hotspot_path + "/id");
                validate_hotspot_common(hotspot.condition, hotspot.highlight, hotspot_path);
                std::visit(
                    [&](const auto& target) {
                        using T = std::decay_t<decltype(target)>;
                        if constexpr (std::is_same_v<T, HotspotOwnerFeatureTarget>) {
                            if (!feature(RoomFeatureRef{value.identity.id, target.feature_id}))
                                error("compiled_project.unresolved_nested_reference",
                                      "Room hotspot references a Feature outside its owning Room.",
                                      hotspot_path + "/target/featureId");
                        } else if constexpr (std::is_same_v<T, HotspotSubjectTarget>)
                            validate_interaction_subject(target.subject,
                                                         hotspot_path + "/target/subject");
                        else if constexpr (std::is_same_v<T, RoomExitHotspotTarget>) {
                            if (!exit_ids.contains(target.exit_id))
                                error("compiled_project.unresolved_nested_reference",
                                      "Room hotspot references an exit outside its owning Room.",
                                      hotspot_path + "/target/exitId");
                        }
                    },
                    hotspot.target);
            }
        }
    }

    void validate_interactables()
    {
        for (std::size_t index = 0; index < m_input.interactables.size(); ++index) {
            const auto& value = m_input.interactables[index];
            const auto path = item("/definitions/interactables", index);
            if (!value.stackable && value.stack_limit)
                error("compiled_project.invalid_interactable_stack_limit",
                      "Non-stackable Interactable definitions cannot declare a Stack limit.",
                      path + "/stackLimit");
            if (value.stack_limit &&
                (*value.stack_limit == 0 || *value.stack_limit > max_interactable_quantity))
                error("compiled_project.invalid_interactable_stack_limit",
                      "Interactable Stack limit must be a positive portable safe integer.",
                      path + "/stackLimit");
            if (value.stackable && (!value.features.empty() || !value.inventories.empty()))
                error(
                    "compiled_project.stackable_interactable_has_identity_children",
                    "Stackable Interactables cannot own identity-bearing Features or Inventories.",
                    path);
            validate_assignments(value, PropertyOwnerKind::Interactable, path);
            std::unordered_set<PropertyId> property_ids;
            for (std::size_t property_index = 0; property_index < value.properties.size();
                 ++property_index) {
                const auto& property = value.properties[property_index];
                const auto property_path = path + "/properties/" + std::to_string(property_index);
                if (!property_ids.insert(property.property_id).second)
                    error("compiled_project.duplicate_property_definition",
                          "Interactable definition Property contracts must be unique.",
                          property_path + "/id");
                auto contract = make_property_definition(PropertyDefinitionInput{
                    .id = property.property_id,
                    .value_type = property.value_type,
                    .nullable = property.nullable,
                    .default_value = property.configured_value,
                    .scope = PropertyScope::Identity,
                    .allowed_owners = {PropertyOwnerKind::Interactable},
                    .exact_owner = std::nullopt,
                    .label = property.label,
                    .description = property.description,
                });
                if (!contract)
                    error("compiled_project.invalid_property_definition",
                          "Interactable definition Property has an invalid typed contract or "
                          "Default.",
                          property_path);
                for (const auto& trait_id : value.identity.traits) {
                    const auto* attached = trait(trait_id);
                    if (attached == nullptr)
                        continue;
                    const auto member =
                        std::ranges::find_if(attached->properties, [&](const auto& candidate) {
                            return candidate.property_id == property.property_id;
                        });
                    if (member == attached->properties.end())
                        continue;
                    const bool compatible =
                        member->value_type.index() == property.value_type.index() &&
                        member->nullable == property.nullable &&
                        member->enum_values == property.enum_values;
                    if (!compatible)
                        error("compiled_project.invalid_trait_property",
                              "Interactable definition Property is incompatible with an attached "
                              "Trait contract for the same key.",
                              property_path);
                }
            }
            validate_features(value, path);
            validate_inventories(value.inventories, path + "/inventories");
            validate_interactable_presentation(value, path);
        }
        for (std::size_t index = 0; index < m_input.archetypes.size(); ++index)
            if (const auto* definition =
                    std::get_if<InteractableDefinition>(&m_input.archetypes[index].configuration);
                definition &&
                (definition->presentation.mesh || !definition->presentation.input_regions.empty()))
                validate_interactable_presentation(*definition,
                                                   item("/archetypes", index) + "/configuration");
    }

    void validate_interactable_presentation(const InteractableDefinition& value,
                                            const std::string& path)
    {
        if (value.presentation.visual)
            validate_visual(*value.presentation.visual, path + "/presentation/visual");
        const auto& mesh = value.presentation.mesh;
        if (mesh) {
            if (value.presentation.visual || value.presentation.material)
                error("spatial.cross_space_interactable",
                      "World3D mesh presentation cannot coexist with a Canvas Visual or Material.",
                      path + "/presentation/mesh");
            if (mesh->texture) {
                require(m_assets, *mesh->texture, "asset", path + "/presentation/mesh/texture");
                if (const auto* image = asset(*mesh->texture);
                    image && image->kind != AssetKind::Image)
                    error("compiled_project.invalid_asset_kind", "Mesh texture requires an Image.",
                          path + "/presentation/mesh/texture");
            }
            StageNode node{.id = StageNodeId::create("interactable-mesh-validation").value()};
            node.attachments.emplace_back(lower_interactable_mesh(*mesh));
            if (auto checked = validate_stage_node(node, StageSpace::World3D); !checked)
                for (const auto& issue : checked.error())
                    error(issue.code, issue.message, path + "/presentation/mesh");
        }
        if (value.presentation.material) {
            const auto* material = material_interface(*value.presentation.material);
            if (!material) {
                require(m_material_interfaces, *value.presentation.material, "material interface",
                        path + "/presentation/material");
            } else if (material->role != MaterialRole::Engine2D) {
                error("compiled_project.interactable_material_role_mismatch",
                      "Interactable presentation requires an engine-2d Material.",
                      path + "/presentation/material");
            }
            for (std::size_t parameter_index = 0;
                 parameter_index < value.presentation.material_parameters.size();
                 ++parameter_index) {
                const auto& parameter = value.presentation.material_parameters[parameter_index];
                const auto parameter_path =
                    path + "/presentation/materialParameters/" + std::to_string(parameter_index);
                if (const auto* literal =
                        std::get_if<MaterialApplicationLiteralSource>(&parameter.source);
                    literal != nullptr && !material_value_matches(parameter.type, literal->value))
                    error("compiled_project.material_application_literal_type_mismatch",
                          "Material Application literal value does not match its stored type.",
                          parameter_path + "/source/value");
            }
            for (std::size_t texture_index = 0;
                 texture_index < value.presentation.material_textures.size(); ++texture_index) {
                const auto& texture = value.presentation.material_textures[texture_index];
                const auto texture_path = path + "/presentation/materialTextures/" +
                                          std::to_string(texture_index) + "/source";
                require(m_assets, texture.source, "asset", texture_path);
                const auto* source = asset(texture.source);
                if (source && source->kind != AssetKind::Image)
                    error("compiled_project.invalid_asset_kind",
                          "Material Application texture source must use an image Asset.",
                          texture_path);
            }
        } else if (!value.presentation.material_parameters.empty() ||
                   !value.presentation.material_textures.empty()) {
            error("compiled_project.material_application_without_material",
                  "Interactable Material Application overrides require a selected Material.",
                  path + "/presentation");
        }
        if (!mesh && !value.presentation.input_regions.empty() && !value.presentation.visual)
            error("compiled_project.hotspot_source_image_required",
                  "Interactable Input Regions require a Visual.", path + "/presentation/visual");
        const auto validate_target = [&](const auto& hotspot, const std::string& hotspot_path) {
            std::visit(
                [&](const auto& target) {
                    using H = std::decay_t<decltype(target)>;
                    if constexpr (std::is_same_v<H, HotspotOwnerFeatureTarget>) {
                        const auto feature = std::ranges::find_if(
                            value.features, [&](const FeatureDefinition& candidate) {
                                return candidate.identity.id == target.feature_id;
                            });
                        if (feature == value.features.end())
                            error("compiled_project.unresolved_nested_reference",
                                  "Interactable hotspot references a Feature outside "
                                  "its owning Interactable.",
                                  hotspot_path + "/target/featureId");
                    } else if constexpr (std::is_same_v<H, HotspotSubjectTarget>)
                        validate_interaction_subject(target.subject,
                                                     hotspot_path + "/target/subject");
                },
                hotspot.target);
        };
        const auto& regions = value.presentation.input_regions;
        if (regions.empty())
            return;
        if (regions.size() > 128)
            error("spatial.too_many_input_regions", "At most 128 Input Regions are supported.",
                  path + "/presentation/inputRegions");
        StageNode node{.id = StageNodeId::create("interactable-region-validation").value()};
        if (mesh)
            node.attachments.emplace_back(lower_interactable_mesh(*mesh));
        else
            node.attachments.emplace_back(core::Visual{.source = value.presentation.visual,
                                                       .material = std::nullopt,
                                                       .color = std::nullopt,
                                                       .bounds = {0, 0, 1, 1}});
        for (std::size_t i = 0; i < regions.size(); ++i) {
            const auto& region = regions[i];
            const auto p = path + "/presentation/inputRegions/" + std::to_string(i);
            validate_hotspot_common(region.condition, region.highlight, p);
            validate_target(region, p);
            const auto* rect = std::get_if<RectHotspotShape>(&region.shape);
            if (rect) {
                validate_hotspot_motion_tracks(*rect, value.presentation.visual, p + "/shape");
                if (mesh && (mesh->primitive != MeshPrimitive::Plane ||
                             ((region.alpha_mask || region.sample_visual_alpha) && !mesh->texture)))
                    error("spatial.cross_space_interactable",
                          "UV regions require a plane, and masked regions require a "
                          "textured plane.",
                          p + "/shape");
            } else if (!mesh)
                error("spatial.cross_space_interactable",
                      "InputBox requires a World3D mesh presentation.", p + "/shape");
            if (region.alpha_mask && region.sample_visual_alpha)
                error("spatial.invalid_input_region",
                      "Explicit and visual-alpha masks are exclusive.", p);
            if (region.alpha_mask) {
                require(m_assets, *region.alpha_mask, "asset", p + "/alphaMask");
                const auto* mask = asset(*region.alpha_mask);
                if (mask && mask->kind != AssetKind::Image)
                    error("compiled_project.invalid_asset_kind",
                          "Input Region mask requires an Image.", p + "/alphaMask");
                if (mask && region.mask_mode == InputMaskMode::Indexed)
                    validate_indexed_mask_sampling(*mask, p + "/alphaMask");
            }
            if (const auto* highlight = std::get_if<MaterialHotspotHighlight>(&region.highlight))
                for (const auto& parameter : highlight->material_parameters)
                    if (std::holds_alternative<MaterialApplicationPropertySource>(parameter.source))
                        error("spatial.unresolved_region_highlight_property",
                              "Input Region highlight requires a literal or standard "
                              "facet.",
                              p + "/highlight");
            node.attachments.emplace_back(
                mesh ? lower_world_interactable_input_region(region, *mesh)
                     : lower_interactable_input_region(region, {0, 0, 1, 1}, false));
        }
        auto checked = validate_stage_node(node, mesh ? StageSpace::World3D : StageSpace::Canvas2D);
        if (!checked)
            for (const auto& issue : checked.error())
                error(issue.code, issue.message, path + "/presentation/inputRegions");
    }

    void validate_interactable_instances()
    {
        for (std::size_t index = 0; index < m_input.interactable_instances.size(); ++index) {
            const auto& value = m_input.interactable_instances[index];
            const auto path = item("/interactableInstances", index);
            require(m_interactables, value.definition, "interactable definition",
                    path + "/definition");
            const auto* definition = interactable_definition(value.definition);
            if (value.quantity == 0 || value.quantity > max_interactable_quantity)
                error("compiled_project.invalid_interactable_quantity",
                      "Interactable Instance quantity must be a positive portable safe integer.",
                      path + "/quantity");
            if (definition != nullptr) {
                if (!definition->stackable && value.quantity != 1)
                    error("compiled_project.invalid_interactable_quantity",
                          "Non-stackable Interactable Instances must have quantity 1.",
                          path + "/quantity");
                if (definition->stackable && definition->stack_limit &&
                    value.quantity > *definition->stack_limit)
                    error("compiled_project.interactable_stack_limit_exceeded",
                          "Interactable Instance quantity exceeds its definition Stack limit.",
                          path + "/quantity");
            }
            validate_location(value.location, path + "/location");
            std::unordered_set<TraitId> adds;
            std::unordered_set<TraitId> removes;
            for (std::size_t trait_index = 0; trait_index < value.trait_adds.size();
                 ++trait_index) {
                const auto& trait_id = value.trait_adds[trait_index];
                const auto trait_path = path + "/traitAdds/" + std::to_string(trait_index);
                if (!adds.insert(trait_id).second)
                    error("compiled_project.duplicate_trait_attachment",
                          "Interactable Instance Trait add is duplicated.", trait_path);
                const auto* declaration = trait(trait_id);
                if (!declaration)
                    require(m_traits, trait_id, "Trait", trait_path);
                else if (std::find(
                             declaration->allowed_owners.begin(), declaration->allowed_owners.end(),
                             PropertyOwnerKind::Interactable) == declaration->allowed_owners.end())
                    error("compiled_project.invalid_trait_attachment",
                          "Trait cannot be attached to an Interactable Instance.", trait_path);
                if (definition != nullptr &&
                    std::ranges::find(definition->identity.traits, trait_id) !=
                        definition->identity.traits.end())
                    error("compiled_project.conflicting_trait_delta",
                          "Interactable Instance Trait add is already inherited from its "
                          "definition.",
                          trait_path);
            }
            for (std::size_t trait_index = 0; trait_index < value.trait_removes.size();
                 ++trait_index) {
                const auto& trait_id = value.trait_removes[trait_index];
                const auto trait_path = path + "/traitRemoves/" + std::to_string(trait_index);
                if (!removes.insert(trait_id).second)
                    error("compiled_project.duplicate_trait_attachment",
                          "Interactable Instance Trait removal is duplicated.", trait_path);
                if (adds.contains(trait_id))
                    error("compiled_project.conflicting_trait_delta",
                          "An Interactable Instance cannot both add and remove the same Trait.",
                          trait_path);
                if (!trait(trait_id))
                    require(m_traits, trait_id, "Trait", trait_path);
                if (definition != nullptr &&
                    std::ranges::find(definition->identity.traits, trait_id) ==
                        definition->identity.traits.end())
                    error("compiled_project.conflicting_trait_delta",
                          "Interactable Instance Trait removal is not inherited from its "
                          "definition.",
                          trait_path);
            }

            std::unordered_map<PropertyId, const TraitProperty*> active_trait_properties;
            std::unordered_map<PropertyId, RuntimeValue> active_trait_defaults;
            const auto validate_active_trait = [&](const TraitId& trait_id,
                                                   const std::string& trait_path) {
                const auto* attached = trait(trait_id);
                if (attached == nullptr)
                    return;
                for (const auto& member : attached->properties) {
                    const auto [existing, inserted] =
                        active_trait_properties.emplace(member.property_id, &member);
                    if (!inserted) {
                        const auto* previous = existing->second;
                        const bool compatible =
                            previous->value_type.index() == member.value_type.index() &&
                            previous->nullable == member.nullable &&
                            previous->enum_values == member.enum_values;
                        if (!compatible)
                            error("compiled_project.invalid_trait_property",
                                  "Effective Interactable Instance Traits contribute incompatible "
                                  "schemas for Property '" +
                                      member.property_id.text() + "'.",
                                  trait_path);
                    }
                    if (member.configured_value) {
                        const auto [configured, configured_inserted] =
                            active_trait_defaults.emplace(member.property_id,
                                                          *member.configured_value);
                        if (!configured_inserted && configured->second != *member.configured_value)
                            error("compiled_project.conflicting_trait_configuration",
                                  "Effective Interactable Instance Traits configure Property '" +
                                      member.property_id.text() + "' with conflicting Defaults.",
                                  trait_path);
                    }
                    if (definition == nullptr)
                        continue;
                    const auto own =
                        std::ranges::find_if(definition->properties, [&](const auto& property) {
                            return property.property_id == member.property_id;
                        });
                    if (own != definition->properties.end() &&
                        (own->value_type.index() != member.value_type.index() ||
                         own->nullable != member.nullable ||
                         own->enum_values != member.enum_values))
                        error("compiled_project.invalid_trait_property",
                              "Effective Interactable Instance Trait Property is incompatible with "
                              "the definition contract for the same key.",
                              trait_path);
                }
            };
            if (definition != nullptr)
                for (const auto& trait_id : definition->identity.traits)
                    if (!removes.contains(trait_id))
                        validate_active_trait(trait_id, path + "/traitRemoves");
            for (std::size_t trait_index = 0; trait_index < value.trait_adds.size(); ++trait_index)
                validate_active_trait(value.trait_adds[trait_index],
                                      path + "/traitAdds/" + std::to_string(trait_index));

            std::unordered_set<PropertyId> properties;
            for (std::size_t property_index = 0; property_index < value.property_overrides.size();
                 ++property_index) {
                const auto& assignment = value.property_overrides[property_index];
                const auto assignment_path =
                    path + "/propertyOverrides/" + std::to_string(property_index);
                if (!properties.insert(assignment.property_id()).second)
                    error("compiled_project.duplicate_property_assignment",
                          "Interactable Instance Property override is duplicated.",
                          assignment_path + "/propertyId");
                const auto* declaration =
                    property(PropertyOwnerRef{value.id}, assignment.property_id());
                if (!declaration)
                    require(m_properties, assignment.property_id(), "property",
                            assignment_path + "/propertyId");
                else if ((declaration->exact_owner()
                              ? *declaration->exact_owner() != PropertyOwnerRef{value.id}
                              : !std::binary_search(declaration->allowed_owners().begin(),
                                                    declaration->allowed_owners().end(),
                                                    PropertyOwnerKind::Interactable)) ||
                         !property_value_matches(*declaration, assignment.assigned_value()))
                    error("compiled_project.invalid_property_assignment",
                          "Interactable Instance Property override is incompatible with its "
                          "declaration.",
                          assignment_path);
            }

            std::unordered_set<PropertyId> local_properties;
            for (std::size_t property_index = 0; property_index < value.local_properties.size();
                 ++property_index) {
                const auto& local = value.local_properties[property_index];
                const auto local_path = path + "/localProperties/" + std::to_string(property_index);
                if (!local_properties.insert(local.contract.property_id).second)
                    error("compiled_project.duplicate_property_definition",
                          "Interactable Instance-local Properties must be unique.",
                          local_path + "/id");
                auto contract = make_property_definition(PropertyDefinitionInput{
                    .id = local.contract.property_id,
                    .value_type = local.contract.value_type,
                    .nullable = local.contract.nullable,
                    .default_value = std::nullopt,
                    .scope = PropertyScope::Identity,
                    .allowed_owners = {},
                    .exact_owner = PropertyOwnerRef{value.id},
                    .label = local.contract.label,
                    .description = local.contract.description,
                });
                if (!contract || !property_value_matches(*contract.value_if(), local.value))
                    error("compiled_project.invalid_property_assignment",
                          "Interactable Instance-local Property Value does not match its typed "
                          "contract.",
                          local_path);
                const auto* inherited =
                    property(PropertyOwnerRef{value.id}, local.contract.property_id);
                const auto inherited_enum =
                    inherited != nullptr ? std::get_if<EnumPropertyType>(&inherited->value_type())
                                         : nullptr;
                const auto local_enum = std::get_if<EnumPropertyType>(&local.contract.value_type);
                if (inherited != nullptr && inherited->exact_owner() &&
                    (inherited->value_type().index() != local.contract.value_type.index() ||
                     inherited->nullable() != local.contract.nullable ||
                     (inherited_enum != nullptr && local_enum != nullptr &&
                      inherited_enum->values != local_enum->values)))
                    error("compiled_project.invalid_property_definition",
                          "Interactable Instance-local Property schema is incompatible with its "
                          "effective inherited schema.",
                          local_path);
            }

            if (value.material_override) {
                const auto* material = material_interface(*value.material_override);
                if (!material) {
                    require(m_material_interfaces, *value.material_override, "material interface",
                            path + "/materialOverride");
                } else if (material->role != MaterialRole::Engine2D) {
                    error("compiled_project.interactable_material_role_mismatch",
                          "Interactable Instance specialization requires an engine-2d Material.",
                          path + "/materialOverride");
                }
            }
            for (std::size_t parameter_index = 0;
                 parameter_index < value.material_parameters.size(); ++parameter_index) {
                const auto& parameter = value.material_parameters[parameter_index];
                const auto parameter_path =
                    path + "/materialParameters/" + std::to_string(parameter_index);
                if (const auto* literal =
                        std::get_if<MaterialApplicationLiteralSource>(&parameter.source);
                    literal != nullptr && !material_value_matches(parameter.type, literal->value))
                    error("compiled_project.material_application_literal_type_mismatch",
                          "Material Application literal value does not match its stored type.",
                          parameter_path + "/source/value");
            }
            for (std::size_t texture_index = 0; texture_index < value.material_textures.size();
                 ++texture_index) {
                const auto& texture = value.material_textures[texture_index];
                const auto texture_path =
                    path + "/materialTextures/" + std::to_string(texture_index) + "/source";
                require(m_assets, texture.source, "asset", texture_path);
                const auto* source = asset(texture.source);
                if (source && source->kind != AssetKind::Image)
                    error("compiled_project.invalid_asset_kind",
                          "Material Application texture source must use an image Asset.",
                          texture_path);
            }

            const auto has_instance_override = [&](const PropertyId& property_id) {
                return properties.contains(property_id) || local_properties.contains(property_id);
            };
            const auto active_trait_default = [&](const PropertyId& property_id) {
                if (definition != nullptr) {
                    for (const auto& trait_id : definition->identity.traits) {
                        if (removes.contains(trait_id))
                            continue;
                        const auto* attached = trait(trait_id);
                        if (attached != nullptr &&
                            std::ranges::any_of(attached->properties, [&](const auto& member) {
                                return member.property_id == property_id &&
                                       member.configured_value.has_value();
                            }))
                            return true;
                    }
                }
                for (const auto& trait_id : adds) {
                    const auto* attached = trait(trait_id);
                    if (attached != nullptr &&
                        std::ranges::any_of(attached->properties, [&](const auto& member) {
                            return member.property_id == property_id &&
                                   member.configured_value.has_value();
                        }))
                        return true;
                }
                return false;
            };
            const auto definition_default = [&](const PropertyId& property_id) {
                if (definition == nullptr)
                    return false;
                const auto contract =
                    std::ranges::find_if(definition->properties, [&](const auto& candidate) {
                        return candidate.property_id == property_id;
                    });
                return contract != definition->properties.end() &&
                       contract->configured_value.has_value();
            };
            if (definition != nullptr) {
                for (const auto& contract : definition->properties) {
                    if (!has_instance_override(contract.property_id) &&
                        !contract.configured_value.has_value() &&
                        !active_trait_default(contract.property_id))
                        error("compiled_project.missing_property_value",
                              "Concrete Interactable Instance requires Property '" +
                                  contract.property_id.text() + "' to have a Value.",
                              path + "/propertyOverrides");
                }
                const auto validate_trait_requirements = [&](const TraitDefinition* attached) {
                    if (attached == nullptr)
                        return;
                    for (const auto& member : attached->properties) {
                        if (!has_instance_override(member.property_id) &&
                            !definition_default(member.property_id) &&
                            !active_trait_default(member.property_id))
                            error("compiled_project.missing_property_value",
                                  "Concrete Interactable Instance requires Trait Property '" +
                                      member.property_id.text() + "' to have a Value.",
                                  path + "/propertyOverrides");
                    }
                };
                for (const auto& trait_id : definition->identity.traits)
                    if (!removes.contains(trait_id))
                        validate_trait_requirements(trait(trait_id));
                for (const auto& trait_id : adds)
                    validate_trait_requirements(trait(trait_id));
            }

            std::unordered_set<FeatureId> overridden_features;
            for (std::size_t override_index = 0; override_index < value.feature_overrides.size();
                 ++override_index) {
                const auto& feature_override = value.feature_overrides[override_index];
                const auto override_path =
                    path + "/featureOverrides/" + std::to_string(override_index);
                if (!overridden_features.insert(feature_override.feature_id).second)
                    error("compiled_project.duplicate_feature_override",
                          "Interactable Instance Feature override is duplicated.",
                          override_path + "/featureId");
                if (definition == nullptr)
                    continue;
                if (definition->stackable) {
                    error("compiled_project.invalid_feature_override",
                          "Stackable Interactable Instances cannot carry Feature overrides.",
                          override_path);
                    continue;
                }
                const auto feature = std::ranges::find_if(
                    definition->features, [&](const FeatureDefinition& candidate) {
                        return candidate.identity.id == feature_override.feature_id;
                    });
                if (feature == definition->features.end()) {
                    error("compiled_project.unresolved_nested_reference",
                          "Interactable Instance Feature override references a Feature outside its "
                          "definition.",
                          override_path + "/featureId");
                    continue;
                }

                std::unordered_set<TraitId> feature_adds;
                std::unordered_set<TraitId> feature_removes;
                for (std::size_t trait_index = 0; trait_index < feature_override.trait_adds.size();
                     ++trait_index) {
                    const auto& trait_id = feature_override.trait_adds[trait_index];
                    const auto trait_path =
                        override_path + "/traitAdds/" + std::to_string(trait_index);
                    if (!feature_adds.insert(trait_id).second)
                        error("compiled_project.duplicate_trait_attachment",
                              "Feature Trait add is duplicated.", trait_path);
                    const auto* attached = trait(trait_id);
                    if (!attached)
                        require(m_traits, trait_id, "Trait", trait_path);
                    else if (std::find(
                                 attached->allowed_owners.begin(), attached->allowed_owners.end(),
                                 PropertyOwnerKind::Feature) == attached->allowed_owners.end())
                        error("compiled_project.invalid_trait_attachment",
                              "Trait cannot be attached to a Feature.", trait_path);
                    if (std::ranges::find(feature->identity.traits, trait_id) !=
                        feature->identity.traits.end())
                        error("compiled_project.conflicting_trait_delta",
                              "Feature Trait add is already inherited from the definition.",
                              trait_path);
                }
                for (std::size_t trait_index = 0;
                     trait_index < feature_override.trait_removes.size(); ++trait_index) {
                    const auto& trait_id = feature_override.trait_removes[trait_index];
                    const auto trait_path =
                        override_path + "/traitRemoves/" + std::to_string(trait_index);
                    if (!feature_removes.insert(trait_id).second)
                        error("compiled_project.duplicate_trait_attachment",
                              "Feature Trait removal is duplicated.", trait_path);
                    if (feature_adds.contains(trait_id))
                        error("compiled_project.conflicting_trait_delta",
                              "A Feature cannot both add and remove the same Trait.", trait_path);
                    if (std::ranges::find(feature->identity.traits, trait_id) ==
                        feature->identity.traits.end())
                        error("compiled_project.conflicting_trait_delta",
                              "Feature Trait removal is not inherited from the definition.",
                              trait_path);
                    if (!trait(trait_id))
                        require(m_traits, trait_id, "Trait", trait_path);
                }

                std::vector<TraitId> active_feature_traits;
                for (const auto& trait_id : feature->identity.traits)
                    if (!feature_removes.contains(trait_id))
                        active_feature_traits.push_back(trait_id);
                for (const auto& trait_id : feature_override.trait_adds)
                    if (std::ranges::find(active_feature_traits, trait_id) ==
                        active_feature_traits.end())
                        active_feature_traits.push_back(trait_id);

                const auto feature_contract =
                    [&](const PropertyId& property_id) -> std::optional<PropertyDefinition> {
                    const auto own =
                        std::ranges::find_if(feature->properties, [&](const auto& candidate) {
                            return candidate.property_id == property_id;
                        });
                    if (own != feature->properties.end()) {
                        auto made = make_property_definition(PropertyDefinitionInput{
                            .id = own->property_id,
                            .value_type = own->value_type,
                            .nullable = own->nullable,
                            .default_value = own->configured_value,
                            .scope = PropertyScope::Identity,
                            .allowed_owners = {PropertyOwnerKind::Feature},
                            .exact_owner = std::nullopt,
                            .label = own->label,
                            .description = own->description,
                        });
                        if (made)
                            return *made.value_if();
                    }
                    for (const auto& trait_id : active_feature_traits) {
                        const auto* attached = trait(trait_id);
                        if (!attached)
                            continue;
                        const auto member =
                            std::ranges::find_if(attached->properties, [&](const auto& candidate) {
                                return candidate.property_id == property_id;
                            });
                        if (member == attached->properties.end())
                            continue;
                        auto made = make_property_definition(PropertyDefinitionInput{
                            .id = member->property_id,
                            .value_type = member->value_type,
                            .nullable = member->nullable,
                            .default_value = member->configured_value,
                            .scope = PropertyScope::Identity,
                            .allowed_owners = {PropertyOwnerKind::Feature},
                            .exact_owner = std::nullopt,
                            .label = member->label,
                            .description = member->description,
                        });
                        if (made)
                            return *made.value_if();
                    }
                    return std::nullopt;
                };

                std::unordered_set<PropertyId> feature_properties;
                for (std::size_t property_index = 0;
                     property_index < feature_override.property_overrides.size();
                     ++property_index) {
                    const auto& assignment = feature_override.property_overrides[property_index];
                    const auto assignment_path =
                        override_path + "/propertyOverrides/" + std::to_string(property_index);
                    if (!feature_properties.insert(assignment.property_id()).second)
                        error("compiled_project.duplicate_property_assignment",
                              "Feature Property override is duplicated.",
                              assignment_path + "/propertyId");
                    const auto declaration = feature_contract(assignment.property_id());
                    if (!declaration)
                        error("compiled_project.unresolved_reference",
                              "Feature Property override does not resolve against the effective "
                              "Feature contract.",
                              assignment_path + "/propertyId");
                    else if (!property_value_matches(*declaration, assignment.assigned_value()))
                        error("compiled_project.invalid_property_assignment",
                              "Feature Property override is incompatible with its declaration.",
                              assignment_path);
                }

                const auto feature_has_value = [&](const PropertyId& property_id) {
                    if (feature_properties.contains(property_id))
                        return true;
                    if (std::ranges::any_of(feature->identity.property_assignments,
                                            [&](const auto& assignment) {
                                                return assignment.property_id() == property_id;
                                            }))
                        return true;
                    const auto own =
                        std::ranges::find_if(feature->properties, [&](const auto& candidate) {
                            return candidate.property_id == property_id;
                        });
                    if (own != feature->properties.end() && own->configured_value)
                        return true;
                    for (const auto& trait_id : active_feature_traits) {
                        const auto* attached = trait(trait_id);
                        if (attached != nullptr &&
                            std::ranges::any_of(attached->properties, [&](const auto& member) {
                                return member.property_id == property_id &&
                                       member.configured_value.has_value();
                            }))
                            return true;
                    }
                    return false;
                };
                for (const auto& contract : feature->properties)
                    if (!feature_has_value(contract.property_id))
                        error("compiled_project.missing_property_value",
                              "Concrete Feature requires Property '" + contract.property_id.text() +
                                  "' to have a Value.",
                              override_path + "/propertyOverrides");
                for (const auto& trait_id : active_feature_traits) {
                    const auto* attached = trait(trait_id);
                    if (!attached)
                        continue;
                    for (const auto& member : attached->properties)
                        if (!feature_has_value(member.property_id))
                            error("compiled_project.missing_property_value",
                                  "Concrete Feature requires Trait Property '" +
                                      member.property_id.text() + "' to have a Value.",
                                  override_path + "/propertyOverrides");
                }
            }

            const PropertyOwnerRef exact_owner{value.id};
            for (const auto& declaration : m_input.properties) {
                if (!declaration.exact_owner() || *declaration.exact_owner() != exact_owner)
                    continue;
                const bool has_override =
                    std::ranges::any_of(value.property_overrides, [&](const auto& assignment) {
                        return assignment.property_id() == declaration.id();
                    });
                const bool has_local =
                    std::ranges::any_of(value.local_properties, [&](const auto& local) {
                        return local.contract.property_id == declaration.id();
                    });
                bool has_inherited_value = false;
                if (definition != nullptr) {
                    has_inherited_value = std::ranges::any_of(
                        definition->identity.property_assignments, [&](const auto& assignment) {
                            return assignment.property_id() == declaration.id();
                        });
                    const auto contract =
                        std::ranges::find_if(definition->properties, [&](const auto& candidate) {
                            return candidate.property_id == declaration.id();
                        });
                    if (contract != definition->properties.end() && contract->configured_value)
                        has_inherited_value = true;
                    for (const auto& trait_id : definition->identity.traits) {
                        if (removes.contains(trait_id))
                            continue;
                        const auto* attached = trait(trait_id);
                        if (attached != nullptr &&
                            std::ranges::any_of(attached->properties, [&](const auto& member) {
                                return member.property_id == declaration.id() &&
                                       member.configured_value.has_value();
                            }))
                            has_inherited_value = true;
                    }
                }
                for (const auto& trait_id : adds) {
                    const auto* attached = trait(trait_id);
                    if (attached != nullptr &&
                        std::ranges::any_of(attached->properties, [&](const auto& member) {
                            return member.property_id == declaration.id() &&
                                   member.configured_value.has_value();
                        }))
                        has_inherited_value = true;
                }
                if (!has_override && !has_local && !has_inherited_value)
                    error("compiled_project.missing_property_value",
                          "Concrete Interactable Instance requires Property '" +
                              declaration.id().text() + "' to have a Value.",
                          path + "/propertyOverrides");
            }
        }
    }

    void validate_inventory_cycles()
    {
        for (std::size_t index = 0; index < m_input.interactable_instances.size(); ++index) {
            const auto& start = m_input.interactable_instances[index];
            std::unordered_set<InteractableInstanceId> visited;
            visited.insert(start.id);
            const InteractableInstanceDeclaration* current = &start;
            while (const auto* location = std::get_if<InventoryLocation>(&current->location)) {
                const auto owner = inventory_interactable_owner(location->inventory);
                if (!owner)
                    break;
                if (!visited.insert(*owner).second) {
                    error("compiled_project.inventory_containment_cycle",
                          "Inventory containment must be acyclic.",
                          item("/interactableInstances", index) + "/location/inventory");
                    break;
                }
                current = interactable_instance(*owner);
                if (!current)
                    break;
            }
        }
    }

    void validate_verbs_and_interactions()
    {
        for (std::size_t index = 0; index < m_input.verbs.size(); ++index) {
            const auto& value = m_input.verbs[index];
            const auto path = item("/definitions/verbs", index);
            validate_text(value.action_text, path + "/actionText");
            validate_text(value.completed_command_text, path + "/completedCommandText");
            std::unordered_set<VerbSlotId> slot_ids;
            for (std::size_t slot_index = 0; slot_index < value.slots.size(); ++slot_index) {
                const auto& slot = value.slots[slot_index];
                const auto slot_path = path + "/slots/" + std::to_string(slot_index);
                slot_ids.insert(slot.id);
                validate_text(slot.label, slot_path + "/label");
                validate_text(slot.prompt, slot_path + "/prompt");
                for (std::size_t selector_index = 0; selector_index < slot.selectors.size();
                     ++selector_index)
                    validate_subject_selector(slot.selectors[selector_index],
                                              slot_path + "/selectors/" +
                                                  std::to_string(selector_index));
            }
            std::unordered_set<VerbSlotId> binding_ids;
            for (std::size_t order_index = 0; order_index < value.binding_order.size();
                 ++order_index) {
                const auto& slot_id = value.binding_order[order_index];
                const auto order_path = path + "/bindingOrder/" + std::to_string(order_index);
                if (!binding_ids.insert(slot_id).second || !slot_ids.contains(slot_id))
                    error("compiled_project.invalid_verb_binding_order",
                          "Verb bindingOrder must contain every slot exactly once.", order_path);
            }
            if (binding_ids.size() != slot_ids.size())
                error("compiled_project.invalid_verb_binding_order",
                      "Verb bindingOrder must contain every slot exactly once.",
                      path + "/bindingOrder");
            std::unordered_set<VerbOfferId> offer_ids;
            for (std::size_t offer_index = 0; offer_index < value.offers.size(); ++offer_index) {
                const auto& offer = value.offers[offer_index];
                const auto offer_path = path + "/offers/" + std::to_string(offer_index);
                if (!offer_ids.insert(offer.id).second)
                    error("compiled_project.duplicate_nested_id", "Duplicate Verb Offer ID.",
                          offer_path + "/id");
                if (!slot_ids.contains(offer.slot_id))
                    error("compiled_project.invalid_verb_offer_slot",
                          "Verb Offer starting slot must name a Verb slot.",
                          offer_path + "/slotId");
                for (std::size_t selector_index = 0; selector_index < offer.selectors.size();
                     ++selector_index)
                    validate_subject_selector(offer.selectors[selector_index],
                                              offer_path + "/selectors/" +
                                                  std::to_string(selector_index));
                if (offer.condition) {
                    const std::unordered_set<VerbSlotId> offer_slots{offer.slot_id};
                    validate_condition(*offer.condition, offer_path + "/condition", &offer_slots);
                }
            }
            validate_condition(value.availability, path + "/availability");
            validate_program(value.default_program, path + "/defaultProgram", &slot_ids);
        }
        if (m_input.undefined_interaction_program)
            validate_program(*m_input.undefined_interaction_program,
                             "/undefinedInteractionProgram");
        for (std::size_t index = 0; index < m_input.interactions.size(); ++index) {
            const auto& value = m_input.interactions[index];
            const auto path = item("/definitions/interactions", index);
            for (std::size_t rule_index = 0; rule_index < value.rules.size(); ++rule_index) {
                const auto& rule = value.rules[rule_index];
                const auto rule_path = path + "/rules/" + std::to_string(rule_index);
                require(m_verbs, rule.verb, "verb", rule_path + "/verb");
                const auto verb = m_verbs.find(rule.verb);
                std::unordered_set<VerbSlotId> rule_slots;
                for (std::size_t slot_index = 0; slot_index < rule.slots.size(); ++slot_index) {
                    const auto& slot = rule.slots[slot_index];
                    const auto slot_path = rule_path + "/slots/" + std::to_string(slot_index);
                    if (!rule_slots.insert(slot.slot_id).second)
                        error("compiled_project.duplicate_nested_id",
                              "Duplicate Interaction slot ID.", slot_path + "/slotId");
                    for (std::size_t selector_index = 0; selector_index < slot.selectors.size();
                         ++selector_index)
                        validate_subject_selector(slot.selectors[selector_index],
                                                  slot_path + "/selectors/" +
                                                      std::to_string(selector_index));
                }
                if (verb != m_verbs.end()) {
                    const auto& verb_definition = m_input.verbs[verb->second];
                    const bool all_known =
                        std::all_of(rule_slots.begin(), rule_slots.end(), [&](const auto& slot_id) {
                            return std::any_of(
                                verb_definition.slots.begin(), verb_definition.slots.end(),
                                [&](const auto& slot) { return slot.id == slot_id; });
                        });
                    if (!all_known || rule_slots.size() != verb_definition.slots.size())
                        error("compiled_project.interaction_slot_mismatch",
                              "Interaction rule must define every named Verb slot exactly once.",
                              rule_path + "/slots");
                    if (rule.offer && !rule_slots.contains(rule.offer->slot_id))
                        error("compiled_project.invalid_interaction_offer_slot",
                              "Rule-derived Offer starting slot must name a rule slot.",
                              rule_path + "/offer/slotId");
                }
                if (rule.offer && rule.offer->condition) {
                    const std::unordered_set<VerbSlotId> offer_slots{rule.offer->slot_id};
                    validate_condition(*rule.offer->condition, rule_path + "/offer/condition",
                                       &offer_slots);
                }
                validate_condition(rule.guard, rule_path + "/guard", &rule_slots);
                validate_program(rule.program, rule_path + "/program", &rule_slots);
            }
        }
    }

    // Every Stage that the slot could hold when the cue runs. An inherited Scene can run in any
    // Room, and a mount Event of any Scene can fill the slot. A Dialogue cue has no `scene`,
    // because any caller can start the Dialogue.
    [[nodiscard]] std::set<StageId> stages_for_cue(const SceneDefinition* scene,
                                                   ScenePresentationOwner owner,
                                                   const StageMountSlotId& slot) const
    {
        std::set<StageId> stages;
        const auto collect_room = [&](const RoomId& id) {
            const auto* mounts = room_configuration_mounts(*m_input.spatial, id, room(id));
            if (!mounts)
                return;
            for (const auto& mount : *mounts)
                if (mount.slot == slot)
                    stages.insert(mount.stage);
        };
        const auto* staged = scene && owner == ScenePresentationOwner::Invocation
                                 ? std::get_if<StagedRoomSceneStage>(&scene->stage)
                                 : nullptr;
        if (staged)
            collect_room(staged->room);
        else if (owner != ScenePresentationOwner::RuntimeSession) {
            for (const auto& [id, _] : m_input.spatial->room_mounts)
                collect_room(id);
            for (const auto& candidate : m_input.rooms)
                collect_room(candidate.identity.id);
        }
        if (owner != ScenePresentationOwner::ActiveRoom)
            for (const auto& mount : m_input.spatial->session_stages)
                if (mount.slot == slot)
                    stages.insert(mount.stage);
        for (const auto& candidate : m_input.scenes)
            for (const auto& instruction : candidate.program.instructions)
                if (const auto* mount = std::get_if<MountStageInstruction>(&instruction);
                    mount && mount->mount.slot == slot)
                    stages.insert(mount->mount.stage);
        return stages;
    }

    void validate_stage_transform_cue(const SceneDefinition* scene,
                                      const StageTransformCommand& cue, const std::string& path)
    {
        const auto report = [&](const Diagnostics& problems) {
            for (const auto& problem : problems)
                error(problem.code, problem.message, path);
        };
        if (auto valid = validate_stage_transform_change(cue.change); !valid)
            return report(valid.error());
        const auto invalid_target = [&](const char* message) {
            error("spatial.invalid_transform_target", message, path + "/target");
        };
        if (!m_input.spatial || !valid_stage_node_address(cue.target.address) ||
            !cue.target.address.composition_instances.empty())
            return invalid_target("A direct transform requires a public Stage Node.");
        const auto stages = stages_for_cue(scene, cue.owner, cue.target.slot);
        // Lua can still mount one, so the runtime checks the target.
        if (stages.empty())
            return;
        std::optional<Diagnostics> rejected;
        bool found = false;
        for (const auto& id : stages) {
            const auto* node = find_mounted_stage_node(
                *m_input.spatial, RoomStageMount{cue.target.slot, id}, cue.target.address);
            if (!node)
                continue;
            found = true;
            // One Stage that accepts the cue is enough. The runtime checks the mounted one.
            auto valid = validate_stage_transform_change(
                cue.change, m_input.spatial->stages.find(id)->second.space);
            if (valid)
                valid = validate_stage_lens_change(cue.change, node->attachments);
            if (valid)
                valid = validate_stage_look_at_target(*m_input.spatial,
                                                      RoomStageMount{cue.target.slot, id},
                                                      cue.target.address, cue.change);
            if (valid)
                return;
            rejected = std::move(valid).error();
        }
        if (!found)
            return invalid_target("No Stage in this slot has a public Node at this address.");
        report(*rejected);
    }

    void validate_stage_camera_cue(const SceneDefinition* scene, const StageCameraCommand& cue,
                                   const std::string& path)
    {
        const bool isolated = scene && !std::holds_alternative<InheritedSceneStage>(scene->stage);
        const bool owned_by_scene = isolated && cue.owner == ScenePresentationOwner::Invocation;
        const bool session_mount = cue.owner == ScenePresentationOwner::RuntimeSession;
        const auto invalid_owner = [&](const char* message) {
            error("spatial.invalid_camera_selection_owner", message, path + "/selectionOwner");
        };
        if (cue.selection_owner == CameraSelectionOwner::RuntimeSession && !session_mount)
            return invalid_owner("A Session Camera Selection requires a Session mount.");
        if (cue.selection_owner == CameraSelectionOwner::ActiveRoom &&
            (session_mount || owned_by_scene))
            return invalid_owner(
                "A Room visit Camera Selection requires a Room or continuous mount.");
        if (cue.selection_owner == CameraSelectionOwner::Continuous && (session_mount || isolated))
            return invalid_owner(
                "A continuous Camera Selection requires a continuous mount that the Scene can "
                "reach.");
        if (!m_input.spatial || (cue.camera && (!valid_stage_node_address(*cue.camera) ||
                                                !cue.camera->composition_instances.empty())))
            return error("spatial.invalid_camera_selection",
                         "A Camera Selection requires a public Camera Node.", path + "/camera");
        const auto stages = stages_for_cue(scene, cue.owner, cue.slot);
        // Lua can still mount one, so the runtime checks the target.
        if (stages.empty())
            return;
        // One Stage that accepts the cue is enough. The runtime checks the mounted one.
        bool reachable = false;
        bool lifetime = false;
        bool output = false;
        for (const auto& id : stages) {
            const auto stage = m_input.spatial->stages.find(id);
            if (stage == m_input.spatial->stages.end())
                continue;
            // An isolated Scene cannot reach a continuous Stage of the Room.
            if (isolated && cue.owner == ScenePresentationOwner::ActiveRoom &&
                stage->second.continuity == StageContinuity::Continuous)
                continue;
            reachable = true;
            if (cue.selection_owner == CameraSelectionOwner::Continuous &&
                stage->second.continuity != StageContinuity::Continuous)
                continue;
            lifetime = true;
            if (!resolve_stage_output(stage->second.outputs, cue.output))
                continue;
            output = true;
            if (!cue.camera || valid_public_stage_camera(*m_input.spatial,
                                                         RoomStageMount{cue.slot, id}, *cue.camera))
                return;
        }
        if (!reachable)
            return error("execution.scene_continuous_stage_isolated",
                         "An isolated Scene cannot mutate the Current Room's continuous Stage.",
                         path + "/owner");
        if (!lifetime)
            return invalid_owner("No Stage in this slot is continuous.");
        if (!output)
            return error("spatial.invalid_camera_selection_output",
                         cue.output ? "No Stage in this slot has this output."
                                    : "No Stage in this slot has a viewport. Name an output.",
                         path + "/target");
        error("spatial.invalid_camera_selection",
              "No Stage in this slot has a public Camera at this address.", path + "/camera");
    }

    void validate_scenes()
    {
        const auto scene_input_value_matches = [](SceneInputType type, bool nullable,
                                                  const RuntimeValue& value) {
            if (std::holds_alternative<std::monostate>(value))
                return nullable;
            switch (type) {
            case SceneInputType::Boolean:
                return std::holds_alternative<bool>(value);
            case SceneInputType::Integer:
                return std::holds_alternative<std::int64_t>(value);
            case SceneInputType::Number:
                return std::holds_alternative<std::int64_t>(value) ||
                       std::holds_alternative<double>(value);
            case SceneInputType::String:
                return std::holds_alternative<std::string>(value);
            }
            return false;
        };
        const auto validate_bindings = [&](SceneId target_id,
                                           const std::vector<SceneInputBinding>& bindings,
                                           const std::string& target_path) {
            require(m_scenes, target_id, "scene", target_path + "/scene");
            const auto target = m_scenes.find(target_id);
            if (target == m_scenes.end())
                return;
            const auto& target_scene = m_input.scenes[target->second];
            std::unordered_set<SceneInputId> supplied;
            for (std::size_t binding_index = 0; binding_index < bindings.size(); ++binding_index) {
                const auto& binding = bindings[binding_index];
                const auto binding_path = target_path + "/inputs/" + std::to_string(binding_index);
                if (!supplied.insert(binding.input_id).second)
                    error("compiled_project.duplicate_scene_input_binding",
                          "Scene input bindings must be unique.", binding_path + "/inputId");
                const auto declaration = std::ranges::find_if(
                    target_scene.inputs, [&](const SceneInputDefinition& input) {
                        return input.id == binding.input_id;
                    });
                if (declaration == target_scene.inputs.end()) {
                    error("compiled_project.unknown_scene_input",
                          "Scene input binding names an undeclared input.",
                          binding_path + "/inputId");
                } else if (!scene_input_value_matches(declaration->type, declaration->nullable,
                                                      binding.value)) {
                    error("compiled_project.scene_input_type_mismatch",
                          "Scene input value does not match its declaration.",
                          binding_path + "/value");
                }
            }
            for (const auto& input : target_scene.inputs) {
                if (!input.nullable && !input.default_value && !supplied.contains(input.id))
                    error("compiled_project.missing_scene_input",
                          "Scene invocation is missing a required input.", target_path + "/inputs");
            }
        };
        std::function<bool(SceneId, std::unordered_set<SceneId>&)> detached_scene_safe;
        detached_scene_safe = [&](SceneId scene_id, std::unordered_set<SceneId>& visiting) {
            const auto found = m_scenes.find(scene_id);
            if (found == m_scenes.end())
                return false;
            if (!visiting.insert(scene_id).second)
                return true;
            const auto& candidate = m_input.scenes[found->second];
            bool safe = true;
            for (const auto& instruction : candidate.program.instructions) {
                safe =
                    safe &&
                    std::visit(
                        [&](const auto& value) {
                            using T = std::decay_t<decltype(value)>;
                            if constexpr (std::is_same_v<T, CallDialogueSceneInstruction> ||
                                          std::is_same_v<T, ChoiceSceneInstruction> ||
                                          std::is_same_v<T, CallInteractionSceneInstruction> ||
                                          std::is_same_v<T, DirectedRoomChangeSceneInstruction> ||
                                          std::is_same_v<T, NavigationAttemptSceneInstruction> ||
                                          std::is_same_v<T, WaitInputInstruction> ||
                                          std::is_same_v<T, WaitOperationInstruction> ||
                                          std::is_same_v<T, WaitAudioInstruction> ||
                                          std::is_same_v<T, RunStageActivityInstruction> ||
                                          std::is_same_v<T, WaitLayoutSignalInstruction> ||
                                          std::is_same_v<T, WaitCompositionSignalInstruction>)
                                return false;
                            else if constexpr (std::is_same_v<T, ShowTextInstruction>)
                                return !std::holds_alternative<InputWait>(value.wait);
                            else if constexpr (std::is_same_v<T, RunLuaSceneInstruction>)
                                return !value.may_yield;
                            else if constexpr (std::is_same_v<T, CallSceneSceneInstruction> ||
                                               std::is_same_v<T, StartDetachedSceneInstruction>)
                                return detached_scene_safe(value.scene, visiting);
                            else if constexpr (std::is_same_v<T, SetBackgroundInstruction> ||
                                               std::is_same_v<T, ActorCueInstruction> ||
                                               std::is_same_v<T, SetLayoutInstruction> ||
                                               std::is_same_v<T, MaterialParameterInstruction> ||
                                               std::is_same_v<T, StageMotionInstruction> ||
                                               std::is_same_v<T, TransitionGroupInstruction>)
                                return std::holds_alternative<ImmediateWait>(value.wait);
                            else if constexpr (std::is_same_v<T, SetStageTransformInstruction> ||
                                               std::is_same_v<T, SetStageCameraInstruction>)
                                return std::holds_alternative<ImmediateWait>(value.command.wait);
                            else if constexpr (std::is_same_v<T, AudioCueInstruction>)
                                return std::holds_alternative<ImmediateWait>(value.wait);
                            else
                                return true;
                        },
                        instruction);
                if (!safe)
                    break;
            }
            if (safe) {
                safe = std::visit(
                    [&](const auto& terminal) {
                        using T = std::decay_t<decltype(terminal)>;
                        if constexpr (std::is_same_v<T, ReturnSceneTerminal>)
                            return true;
                        else if constexpr (std::is_same_v<T, ContinueSceneTerminal>)
                            return detached_scene_safe(terminal.scene, visiting);
                        else
                            return false;
                    },
                    candidate.terminal);
            }
            visiting.erase(scene_id);
            return safe;
        };
        for (std::size_t scene_index = 0; scene_index < m_input.scenes.size(); ++scene_index) {
            const auto& scene = m_input.scenes[scene_index];
            const auto path = item("/definitions/scenes", scene_index);
            std::unordered_set<SceneInputId> input_ids;
            for (std::size_t input_index = 0; input_index < scene.inputs.size(); ++input_index) {
                const auto& input = scene.inputs[input_index];
                const auto input_path = path + "/inputs/" + std::to_string(input_index);
                if (!input_ids.insert(input.id).second)
                    error("compiled_project.duplicate_id", "Scene input IDs must be unique.",
                          input_path + "/id");
                if (input.default_value &&
                    !scene_input_value_matches(input.type, input.nullable, *input.default_value))
                    error("compiled_project.scene_input_type_mismatch",
                          "Scene input default does not match its declaration.",
                          input_path + "/defaultValue");
            }
            std::unordered_set<SceneOutcomeId> outcome_ids;
            for (std::size_t outcome_index = 0; outcome_index < scene.outcomes.size();
                 ++outcome_index) {
                if (!outcome_ids.insert(scene.outcomes[outcome_index].id).second)
                    error("compiled_project.duplicate_id", "Scene Outcome IDs must be unique.",
                          path + "/outcomes/" + std::to_string(outcome_index) + "/id");
            }
            std::visit(
                [&](const auto& stage) {
                    using Stage = std::decay_t<decltype(stage)>;
                    if constexpr (std::is_same_v<Stage, StagedRoomSceneStage>)
                        require(m_rooms, stage.room, "room", path + "/stage/room");
                    else if constexpr (std::is_same_v<Stage, BlankSceneStage>) {
                        validate_background(stage.background, path + "/stage/background");
                        if (stage.layout)
                            require(m_layouts, *stage.layout, "layout", path + "/stage/layout");
                    }
                },
                scene.stage);
            std::unordered_set<SceneStepId> steps;
            for (const auto& instruction : scene.program.instructions)
                std::visit([&](const auto& typed) { steps.insert(typed.id); }, instruction);
            std::unordered_set<SceneStepId> completed;
            for (std::size_t instruction_index = 0;
                 instruction_index < scene.program.instructions.size(); ++instruction_index) {
                const auto instruction_path =
                    path + "/program/events/" + std::to_string(instruction_index) + "/instruction";
                if (instruction_index < scene.program.events.size()) {
                    const auto& event = scene.program.events[instruction_index];
                    const auto event_path =
                        path + "/program/events/" + std::to_string(instruction_index);
                    for (std::size_t dependency_index = 0;
                         dependency_index < event.completion_dependencies.size();
                         ++dependency_index) {
                        if (!completed.contains(event.completion_dependencies[dependency_index]))
                            error("project.scene_completion_dependency_order",
                                  "Scene Event completion dependency must reference an earlier "
                                  "Event.",
                                  event_path + "/completionDependencies/" +
                                      std::to_string(dependency_index));
                    }
                    completed.insert(event.id);
                }
                std::visit(
                    [&](const auto& instruction) {
                        using T = std::decay_t<decltype(instruction)>;
                        if (instruction.condition)
                            validate_condition(*instruction.condition,
                                               instruction_path + "/condition");
                        if constexpr (std::is_same_v<T, SetBackgroundInstruction>)
                            validate_background(instruction.background,
                                                instruction_path + "/background");
                        else if constexpr (std::is_same_v<T, ActorCueInstruction>) {
                            require(m_characters, instruction.character, "character",
                                    instruction_path + "/character");
                            const auto found = m_characters.find(instruction.character);
                            if (found != m_characters.end()) {
                                const auto& character = m_input.characters[found->second];
                                const auto profile_id =
                                    instruction.profile_id.value_or(character.defaults.profile_id);
                                const auto profile = std::ranges::find_if(
                                    character.profiles, [&](const auto& candidate) {
                                        return candidate.id == profile_id;
                                    });
                                if (profile == character.profiles.end())
                                    error("compiled_project.unresolved_nested_reference",
                                          "Actor cue profile is absent from its Character.",
                                          instruction_path + "/profileId");
                                if (instruction.pose_id && profile != character.profiles.end() &&
                                    std::ranges::none_of(profile->poses,
                                                         [&](const CharacterPose& p) {
                                                             return p.id == *instruction.pose_id;
                                                         }))
                                    error("compiled_project.unresolved_nested_reference",
                                          "Actor cue pose is absent from its Character.",
                                          instruction_path + "/poseId");
                                if (instruction.expression_id &&
                                    std::ranges::none_of(
                                        character.expressions,
                                        [&](const CharacterExpression& expression) {
                                            return expression.id == *instruction.expression_id;
                                        }))
                                    error("compiled_project.unresolved_nested_reference",
                                          "Actor cue expression is absent from its Character.",
                                          instruction_path + "/expressionId");
                                if (instruction.appearance_id &&
                                    std::ranges::none_of(
                                        character.appearances,
                                        [&](const CharacterAppearance& appearance) {
                                            return appearance.id == *instruction.appearance_id;
                                        }))
                                    error("compiled_project.unresolved_nested_reference",
                                          "Actor cue appearance is absent from its Character.",
                                          instruction_path + "/appearanceId");
                            }
                        } else if constexpr (std::is_same_v<T, CallSceneSceneInstruction>) {
                            validate_bindings(instruction.scene, instruction.inputs,
                                              instruction_path);
                        } else if constexpr (std::is_same_v<T, StartDetachedSceneInstruction>) {
                            validate_bindings(instruction.scene, instruction.inputs,
                                              instruction_path);
                            if (instruction.owner == DetachedSceneOwner::ActiveRoom &&
                                std::holds_alternative<SceneId>(m_input.entrypoint) &&
                                std::get<SceneId>(m_input.entrypoint) == scene.identity.id)
                                error("compiled_project.detached_scene_owner_unavailable",
                                      "Active Room detached ownership requires a Current Room.",
                                      instruction_path + "/owner");
                            std::unordered_set<SceneId> visiting;
                            if (!detached_scene_safe(instruction.scene, visiting))
                                error("compiled_project.detached_scene_not_background_safe",
                                      "Detached Scene target must be background-safe and must not "
                                      "capture exclusive player input or await foreground-only "
                                      "presentation/audio completion.",
                                      instruction_path + "/scene");
                        } else if constexpr (std::is_same_v<T, CallDialogueSceneInstruction>) {
                            require(m_dialogues, instruction.dialogue, "dialogue",
                                    instruction_path + "/dialogue");
                            if (instruction.start_block_id) {
                                const auto* target = dialogue(instruction.dialogue);
                                if (target &&
                                    std::ranges::none_of(
                                        target->program.blocks, [&](const DialogueBlock& block) {
                                            return std::visit(
                                                [&](const auto& typed) {
                                                    return typed.id == *instruction.start_block_id;
                                                },
                                                block);
                                        }))
                                    error("compiled_project.unresolved_nested_reference",
                                          "Dialogue start block is missing.",
                                          instruction_path + "/startBlockId");
                            }
                        } else if constexpr (std::is_same_v<T, ShowTextInstruction>) {
                            if (instruction.speaker)
                                require(m_characters, *instruction.speaker, "character",
                                        instruction_path + "/speaker");
                            validate_text(instruction.text, instruction_path + "/text");
                        } else if constexpr (std::is_same_v<T, AudioFilterInstruction>) {
                            validate_audio_filter(instruction.filter, instruction_path);
                        } else if constexpr (std::is_same_v<T, AudioCueInstruction>) {
                            const bool playing = instruction.action == AudioAction::Play ||
                                                 instruction.action == AudioAction::FadeIn;
                            if (instruction.speaker)
                                require(m_characters, *instruction.speaker, "character",
                                        instruction_path + "/speaker");
                            if ((instruction.speaker || !instruction.speech_sync) &&
                                (!playing || instruction.purpose != AudioPurpose::Voice))
                                error("compiled_project.invalid_audio_cue",
                                      "Speech options require Voice playback.",
                                      instruction_path + "/speaker");
                            if (playing != instruction.asset.has_value())
                                error("compiled_project.invalid_audio_cue",
                                      playing
                                          ? "Audio playback requires an audio Asset."
                                          : "Audio stop and fade-out must not include an Asset.",
                                      instruction_path + "/asset");
                            if (instruction.asset) {
                                require(m_assets, *instruction.asset, "asset",
                                        instruction_path + "/asset");
                                const auto* resource = asset(*instruction.asset);
                                if (resource && resource->kind != AssetKind::Audio)
                                    error("compiled_project.invalid_audio_cue",
                                          "Audio cue Asset must have kind Audio.",
                                          instruction_path + "/asset");
                            }
                            const bool desired = instruction.lifetime == AudioLifetime::DesiredLoop;
                            if (!valid_audio_loop_override(instruction.loop_range) ||
                                (!desired &&
                                 !std::holds_alternative<std::monostate>(instruction.loop_range)))
                                error("compiled_project.invalid_audio_cue",
                                      "Only desired looping audio accepts a valid loop range.",
                                      instruction_path + "/loopRange");
                            if (instruction.start_ms &&
                                (!playing || *instruction.start_ms > max_audio_time_ms))
                                error("compiled_project.invalid_audio_cue",
                                      "Audio startMs requires playback and a safe integer.",
                                      instruction_path + "/startMs");
                            if (desired && !instruction.instance_id)
                                error("compiled_project.invalid_audio_cue",
                                      "Desired looping audio requires a stable instance ID.",
                                      instruction_path + "/instanceId");
                            if (desired && instruction.purpose != AudioPurpose::Music &&
                                instruction.purpose != AudioPurpose::Ambience)
                                error("compiled_project.invalid_audio_cue",
                                      "Desired looping audio is supported only for Music and "
                                      "Ambience.",
                                      instruction_path + "/purpose");
                            if (desired &&
                                std::holds_alternative<AudioCompletionWait>(instruction.wait))
                                error("compiled_project.invalid_audio_cue",
                                      "Desired looping audio cannot wait for decoder completion.",
                                      instruction_path + "/waitForCompletion");
                            if (desired && (instruction.causality != AudioCausality::Causal ||
                                            instruction.synchronized ||
                                            instruction.skip_behavior != AudioSkipBehavior::Stop))
                                error("compiled_project.invalid_audio_cue",
                                      "Desired looping audio must use reconstructible causal state "
                                      "semantics.",
                                      instruction_path + "/lifetime");
                            if (!desired && !playing)
                                error("compiled_project.invalid_audio_cue",
                                      "One-shot audio starts a new playback and cannot use "
                                      "stop/fade-out.",
                                      instruction_path + "/action");
                            if (!desired && instruction.instance_id)
                                error("compiled_project.invalid_audio_cue",
                                      "One-shot audio does not use a desired instance ID.",
                                      instruction_path + "/instanceId");
                            if (!desired && instruction.replacement_group)
                                error("compiled_project.invalid_audio_cue",
                                      "One-shot audio cannot declare a replacement group.",
                                      instruction_path + "/replacementGroup");
                            if (!desired &&
                                (std::holds_alternative<AudioCompletionWait>(instruction.wait) ||
                                 instruction.synchronized) &&
                                instruction.causality != AudioCausality::Causal)
                                error("compiled_project.invalid_audio_cue",
                                      "Awaited or synchronized one-shot audio must be causal.",
                                      instruction_path + "/causality");
                            if (instruction.purpose == AudioPurpose::UiSound &&
                                (desired || instruction.causality != AudioCausality::Disposable ||
                                 std::holds_alternative<AudioCompletionWait>(instruction.wait) ||
                                 instruction.synchronized ||
                                 instruction.pause_policy != AudioPausePolicy::Unscaled))
                                error("compiled_project.invalid_audio_cue",
                                      "UI Sound is disposable, unscaled, and cannot control "
                                      "gameplay.",
                                      instruction_path + "/purpose");
                            if (instruction.spatial_binding) {
                                validate_audio_spatial_binding(
                                    *instruction.spatial_binding, instruction.purpose,
                                    instruction.pan, instruction_path + "/spatialBinding");
                                if (!playing)
                                    error("compiled_project.invalid_audio_policy",
                                          "Stopping audio cannot carry a Spatial Binding.",
                                          instruction_path + "/spatialBinding");
                                if (const auto* actor =
                                        std::get_if<CharacterPresentationAudioSpatialBinding>(
                                            &instruction.spatial_binding->target);
                                    actor &&
                                    std::holds_alternative<DialogueSlotActor>(actor->actor))
                                    error("compiled_project.invalid_audio_policy",
                                          "Only a Dialogue cue can bind to a Dialogue Stage Slot.",
                                          instruction_path + "/spatialBinding/actor");
                                if (desired && instruction.spatial_binding->sampling ==
                                                   AudioSpatialSampling::Snapshot)
                                    error("compiled_project.invalid_audio_policy",
                                          "Desired looping audio can only track its Spatial "
                                          "Binding.",
                                          instruction_path + "/spatialBinding/sampling");
                                const auto* node = std::get_if<StageNodeAudioSpatialBinding>(
                                    &instruction.spatial_binding->target);
                                if (desired && node &&
                                    node->owner == AudioSpatialNodeOwner::Invocation &&
                                    instruction.owner != ScenePresentationOwner::Invocation)
                                    error("compiled_project.invalid_audio_policy",
                                          "A desired loop cannot outlive the Scene invocation it "
                                          "is bound to.",
                                          instruction_path + "/spatialBinding/owner");
                            }
                        } else if constexpr (std::is_same_v<T,
                                                            GameplayEffectBatchSceneInstruction>) {
                            validate_gameplay_commands(instruction.operations,
                                                       instruction_path + "/operations");
                            const auto immediate = [&](const auto& self,
                                                       const GameplayCommand& command) -> bool {
                                return std::visit(
                                    [&](const auto& typed) {
                                        using Command = std::decay_t<decltype(typed)>;
                                        if constexpr (std::is_same_v<Command, CallSceneCommand> ||
                                                      std::is_same_v<Command,
                                                                     CallDialogueCommand> ||
                                                      std::is_same_v<Command, NotifyCommand> ||
                                                      std::is_same_v<Command, RunLuaCommand>)
                                            return false;
                                        else if constexpr (std::is_same_v<Command,
                                                                          IfGameplayCommand>)
                                            return std::ranges::all_of(typed.then_commands,
                                                                       [&](const auto& child) {
                                                                           return self(self, child);
                                                                       }) &&
                                                   std::ranges::all_of(typed.else_commands,
                                                                       [&](const auto& child) {
                                                                           return self(self, child);
                                                                       });
                                        else
                                            return true;
                                    },
                                    command.value);
                            };
                            for (std::size_t command = 0; command < instruction.operations.size();
                                 ++command)
                                if (!immediate(immediate, instruction.operations[command]))
                                    error("compiled_project.scene_gameplay_command_not_immediate",
                                          "Scene Gameplay Effect Batch admits only immediate "
                                          "Gameplay "
                                          "Commands.",
                                          instruction_path + "/operations/" +
                                              std::to_string(command));
                        } else if constexpr (std::is_same_v<T, WaitConditionInstruction>) {
                            validate_condition(instruction.wait_condition,
                                               instruction_path + "/waitCondition");
                        } else if constexpr (std::is_same_v<T, WaitOperationInstruction> ||
                                             std::is_same_v<T, WaitAudioInstruction>) {
                            const auto target = std::ranges::find_if(
                                scene.program.instructions, [&](const SceneInstruction& candidate) {
                                    return std::visit(
                                        [&](const auto& typed) {
                                            return typed.id == instruction.event;
                                        },
                                        candidate);
                                });
                            if (target == scene.program.instructions.end() ||
                                static_cast<std::size_t>(
                                    std::distance(scene.program.instructions.begin(), target)) >=
                                    instruction_index) {
                                error("compiled_project.scene_wait_target_order",
                                      "Scene semantic wait must reference an earlier Event.",
                                      instruction_path + "/eventId");
                            } else {
                                const bool compatible = std::visit(
                                    [&](const auto& typed) {
                                        using Target = std::decay_t<decltype(typed)>;
                                        if constexpr (std::is_same_v<T, WaitOperationInstruction>) {
                                            if constexpr (std::is_same_v<Target,
                                                                         StageMotionInstruction>)
                                                return typed.mode == StageMotionMode::Once;
                                            else
                                                return std::is_same_v<Target,
                                                                      SetBackgroundInstruction> ||
                                                       std::is_same_v<Target,
                                                                      ActorCueInstruction> ||
                                                       std::is_same_v<Target,
                                                                      SetLayoutInstruction> ||
                                                       std::is_same_v<
                                                           Target, MaterialParameterInstruction> ||
                                                       std::is_same_v<Target,
                                                                      TransitionGroupInstruction> ||
                                                       std::is_same_v<Target, PlayVideoInstruction>;
                                        } else if constexpr (std::is_same_v<Target,
                                                                            AudioCueInstruction>)
                                            return typed.lifetime == AudioLifetime::OneShot;
                                        else
                                            return false;
                                    },
                                    *target);
                                if (!compatible)
                                    error(
                                        std::is_same_v<T, WaitOperationInstruction>
                                            ? "compiled_project.scene_wait_operation_target_invalid"
                                            : "compiled_project.scene_wait_audio_target_invalid",
                                        std::is_same_v<T, WaitOperationInstruction>
                                            ? "Scene Operation wait must reference a presentation "
                                              "Event."
                                            : "Scene Audio wait must reference a one-shot Audio "
                                              "Cue Event.",
                                        instruction_path + "/eventId");
                            }
                        } else if constexpr (std::is_same_v<T, StagePlaybackInstruction>) {
                            if (instruction.wait) {
                                const auto& w = *instruction.wait;
                                if (std::holds_alternative<StageMotionStop>(instruction.command) ||
                                    std::holds_alternative<StageMotionPause>(instruction.command) ||
                                    std::holds_alternative<StageMotionCancelWaits>(
                                        instruction.command)) {
                                    error("compiled_project.stage_playback_wait_invalid",
                                          "Stage playback wait cannot be combined with stop, "
                                          "pause, or cancel-waits.",
                                          instruction_path + "/wait");
                                } else if (const auto* loop =
                                               std::get_if<StageMotionLoop>(&instruction.command)) {
                                    if (loop->loop && w.kind == PlaybackWaitKind::Completion)
                                        error("compiled_project.stage_playback_wait_invalid",
                                              "Wait for Completion is invalid when enabling loop.",
                                              instruction_path + "/wait");
                                    else if (!loop->loop && w.kind == PlaybackWaitKind::Loop)
                                        error("compiled_project.stage_playback_wait_invalid",
                                              "Wait for Loop is invalid when disabling loop.",
                                              instruction_path + "/wait");
                                } else if (const auto* range = std::get_if<StageMotionRange>(
                                               &instruction.command)) {
                                    if (w.kind == PlaybackWaitKind::Position &&
                                        w.time_ms >
                                            static_cast<double>(range->end_ms - range->start_ms))
                                        error("compiled_project.stage_playback_wait_invalid",
                                              "Wait for Position exceeds the selected clip range.",
                                              instruction_path + "/wait");
                                }
                            }
                        } else if constexpr (std::is_same_v<T, VideoPlaybackInstruction>) {
                            const auto target = std::ranges::find_if(
                                scene.program.instructions, [&](const SceneInstruction& candidate) {
                                    return std::visit(
                                        [&](const auto& typed) {
                                            return typed.id == instruction.event;
                                        },
                                        candidate);
                                });
                            if (target == scene.program.instructions.end() ||
                                static_cast<std::size_t>(
                                    std::distance(scene.program.instructions.begin(), target)) >=
                                    instruction_index) {
                                error("compiled_project.scene_video_playback_target_order",
                                      "Video playback control must reference an earlier "
                                      "Play Video Event.",
                                      instruction_path + "/eventId");
                            } else if (!std::holds_alternative<PlayVideoInstruction>(*target)) {
                                error("compiled_project.scene_video_playback_target_invalid",
                                      "Video playback control must reference a Play Video Event.",
                                      instruction_path + "/eventId");
                            }
                            if (instruction.wait) {
                                const auto& w = *instruction.wait;
                                if (const auto* stage_cmd =
                                        std::get_if<StageMotionControl>(&instruction.command)) {
                                    if (std::holds_alternative<StageMotionStop>(*stage_cmd) ||
                                        std::holds_alternative<StageMotionPause>(*stage_cmd) ||
                                        std::holds_alternative<StageMotionCancelWaits>(
                                            *stage_cmd)) {
                                        error("compiled_project.video_playback_wait_invalid",
                                              "Video playback wait cannot be combined with stop, "
                                              "pause, or cancel-waits.",
                                              instruction_path + "/wait");
                                    } else if (const auto* loop =
                                                   std::get_if<StageMotionLoop>(stage_cmd)) {
                                        if (loop->loop && w.kind == PlaybackWaitKind::Completion)
                                            error("compiled_project.video_playback_wait_invalid",
                                                  "Wait for Completion is invalid when enabling "
                                                  "loop.",
                                                  instruction_path + "/wait");
                                        else if (!loop->loop && w.kind == PlaybackWaitKind::Loop)
                                            error("compiled_project.video_playback_wait_invalid",
                                                  "Wait for Loop is invalid when disabling loop.",
                                                  instruction_path + "/wait");
                                    } else if (const auto* range =
                                                   std::get_if<StageMotionRange>(stage_cmd)) {
                                        if (w.kind == PlaybackWaitKind::Position &&
                                            w.time_ms > static_cast<double>(range->end_ms -
                                                                            range->start_ms))
                                            error("compiled_project.video_playback_wait_invalid",
                                                  "Wait for Position exceeds the selected clip "
                                                  "range.",
                                                  instruction_path + "/wait");
                                    }
                                }
                            }
                        } else if constexpr (std::is_same_v<T, WaitPlaybackInstruction>) {
                            if (const auto* video_target =
                                    std::get_if<VideoEventPlaybackWaitTarget>(
                                        &instruction.target)) {
                                const auto target = std::ranges::find_if(
                                    scene.program.instructions,
                                    [&](const SceneInstruction& candidate) {
                                        return std::visit(
                                            [&](const auto& typed) {
                                                return typed.id == video_target->event;
                                            },
                                            candidate);
                                    });
                                if (target == scene.program.instructions.end() ||
                                    static_cast<std::size_t>(std::distance(
                                        scene.program.instructions.begin(), target)) >=
                                        instruction_index) {
                                    error("compiled_project.scene_wait_target_order",
                                          "Scene playback wait must reference an earlier "
                                          "Play Video Event.",
                                          instruction_path + "/target/eventId");
                                } else if (!std::holds_alternative<PlayVideoInstruction>(*target)) {
                                    error("compiled_project.scene_wait_playback_target_invalid",
                                          "Scene video-event playback wait must reference a "
                                          "Play Video Event.",
                                          instruction_path + "/target/eventId");
                                } else if (instruction.wait.kind == PlaybackWaitKind::Loop) {
                                    const auto target_idx = static_cast<std::size_t>(
                                        std::distance(scene.program.instructions.begin(), target));
                                    bool loop_possibly_enabled = false;
                                    for (std::size_t mid = target_idx + 1; mid < instruction_index;
                                         ++mid) {
                                        const auto& inst = scene.program.instructions[mid];
                                        if (std::holds_alternative<RunLuaSceneInstruction>(inst)) {
                                            loop_possibly_enabled = true;
                                            break;
                                        }
                                        if (const auto* vp =
                                                std::get_if<VideoPlaybackInstruction>(&inst);
                                            vp && vp->event == video_target->event) {
                                            if (const auto* sc =
                                                    std::get_if<StageMotionControl>(&vp->command)) {
                                                if (const auto* loop =
                                                        std::get_if<StageMotionLoop>(sc);
                                                    loop && loop->loop) {
                                                    loop_possibly_enabled = true;
                                                    break;
                                                }
                                            }
                                        }
                                    }
                                    if (!loop_possibly_enabled) {
                                        error("compiled_project.scene_wait_playback_invalid",
                                              "Wait for Loop is invalid on non-looping cinematic "
                                              "playback.",
                                              instruction_path + "/wait");
                                    }
                                }
                            }
                        } else if constexpr (std::is_same_v<T, ConditionalBranchInstruction>) {
                            for (std::size_t branch = 0; branch < instruction.branches.size();
                                 ++branch) {
                                validate_condition(instruction.branches[branch].condition,
                                                   instruction_path + "/branches/" +
                                                       std::to_string(branch) + "/condition");
                                if (!steps.contains(
                                        instruction.branches[branch].target_instruction_id))
                                    error("compiled_project.unresolved_nested_reference",
                                          "Scene branch target is missing.",
                                          instruction_path + "/branches/" + std::to_string(branch) +
                                              "/targetInstructionId");
                            }
                            if (!steps.contains(instruction.fallback_instruction_id))
                                error("compiled_project.unresolved_nested_reference",
                                      "Scene fallback target is missing.",
                                      instruction_path + "/fallbackInstructionId");
                        } else if constexpr (std::is_same_v<T, ChoiceSceneInstruction>) {
                            for (std::size_t option = 0; option < instruction.options.size();
                                 ++option) {
                                const auto option_path =
                                    instruction_path + "/options/" + std::to_string(option);
                                if (instruction.options[option].condition)
                                    validate_condition(*instruction.options[option].condition,
                                                       option_path + "/condition");
                                validate_gameplay_commands(instruction.options[option].effects,
                                                           option_path + "/effects");
                                const auto choice_command_admitted =
                                    [&](const auto& self, const GameplayCommand& command,
                                        bool top_level) -> bool {
                                    return std::visit(
                                        [&](const auto& typed) {
                                            using Command = std::decay_t<decltype(typed)>;
                                            if constexpr (std::is_same_v<Command,
                                                                         CallSceneCommand> ||
                                                          std::is_same_v<Command,
                                                                         CallDialogueCommand> ||
                                                          std::is_same_v<Command, NotifyCommand>)
                                                return false;
                                            else if constexpr (std::is_same_v<Command,
                                                                              RunLuaCommand>)
                                                return top_level;
                                            else if constexpr (
                                                std::is_same_v<Command, CreateRoomCommand> ||
                                                std::is_same_v<Command, CreateCharacterCommand> ||
                                                std::is_same_v<Command,
                                                               CreateInteractableCommand> ||
                                                std::is_same_v<Command, SplitQuantityCommand> ||
                                                std::is_same_v<Command, TransferQuantityCommand>)
                                                return !typed.result.has_value();
                                            else if constexpr (std::is_same_v<Command,
                                                                              IfGameplayCommand>)
                                                return std::ranges::all_of(
                                                           typed.then_commands,
                                                           [&](const auto& child) {
                                                               return self(self, child, false);
                                                           }) &&
                                                       std::ranges::all_of(
                                                           typed.else_commands,
                                                           [&](const auto& child) {
                                                               return self(self, child, false);
                                                           });
                                            else
                                                return true;
                                        },
                                        command.value);
                                };
                                for (std::size_t effect = 0;
                                     effect < instruction.options[option].effects.size(); ++effect)
                                    if (!choice_command_admitted(
                                            choice_command_admitted,
                                            instruction.options[option].effects[effect], true))
                                        error("compiled_project.scene_choice_gameplay_command_not_"
                                              "admitted",
                                              "Scene choice admits only immediate Gameplay "
                                              "Commands and "
                                              "top-level Run Lua.",
                                              option_path + "/effects/" + std::to_string(effect));
                                validate_text(instruction.options[option].label,
                                              option_path + "/label");
                                if (!steps.contains(
                                        instruction.options[option].target_instruction_id))
                                    error("compiled_project.unresolved_nested_reference",
                                          "Scene choice target is missing.",
                                          option_path + "/targetInstructionId");
                            }
                            if (instruction.prompt)
                                validate_text(*instruction.prompt, instruction_path + "/prompt");
                        } else if constexpr (std::is_same_v<T, RunStageActivityInstruction>) {
                            const auto* spatial = m_input.spatial.get();
                            const Stage* stage = nullptr;
                            if (spatial) {
                                const auto found = spatial->stages.find(instruction.stage);
                                if (found != spatial->stages.end())
                                    stage = &found->second;
                            }
                            const auto* primary =
                                stage ? find_stage_activity_controller(*stage) : nullptr;
                            if (!stage || !valid_dynamic_stage_target(*stage) || !primary ||
                                stage->outputs.empty() ||
                                !std::ranges::all_of(stage->outputs, [](const auto& output) {
                                    return std::holds_alternative<ViewportOutput>(output.target);
                                })) {
                                error("stage.invalid_activity_target",
                                      "Activity requires a standalone viewport Stage with exactly "
                                      "one primary controller.",
                                      instruction_path + "/stage");
                                return;
                            }
                            const auto& contract = *primary->activity_contract;
                            CompositionAssetKinds asset_kinds;
                            for (const auto& asset : m_input.assets)
                                asset_kinds.emplace(asset.id, asset.kind);
                            const auto check_target = [&](const SceneStepId& target,
                                                          const std::string& field) {
                                if (!steps.contains(target))
                                    error("compiled_project.unresolved_nested_reference",
                                          "Activity branch target is missing.",
                                          instruction_path + field);
                            };
                            if (contract.inputs.size() != instruction.inputs.size())
                                error("stage.activity_input_mismatch",
                                      "Activity inputs must match its contract.",
                                      instruction_path + "/inputs");
                            for (const auto& [name, source] : instruction.inputs) {
                                const auto declaration = contract.inputs.find(name);
                                const auto path = instruction_path + "/inputs/" + name;
                                if (declaration == contract.inputs.end()) {
                                    error("stage.activity_input_mismatch",
                                          "Unknown Activity input.", path);
                                    continue;
                                }
                                if (const auto* literal = std::get_if<CompositionValue>(&source)) {
                                    if (!validate_composition_value(declaration->second, *literal,
                                                                    path, &asset_kinds))
                                        error("stage.activity_input_mismatch",
                                              "Activity input has the wrong type.", path);
                                } else if (const auto* global =
                                               std::get_if<StageActivityGlobalInput>(&source)) {
                                    const auto* definition = property(global->property);
                                    const auto source_type =
                                        definition
                                            ? property_composition_type(definition->value_type())
                                            : std::nullopt;
                                    if (!definition || !definition->is_global() || !source_type ||
                                        !composition_type_assignable(*source_type,
                                                                     declaration->second))
                                        error(
                                            "stage.activity_input_mismatch",
                                            "Activity input requires a compatible Global Property.",
                                            path);
                                } else {
                                    const auto& input = std::get<StageActivitySceneInput>(source);
                                    const auto found = std::ranges::find(scene.inputs, input.input,
                                                                         &SceneInputDefinition::id);
                                    const auto source_type =
                                        [&]() -> std::optional<CompositionInputType> {
                                        if (found == scene.inputs.end())
                                            return std::nullopt;
                                        using K = CompositionInputKind;
                                        switch (found->type) {
                                        case SceneInputType::Boolean:
                                            return CompositionInputType{K::Boolean};
                                        case SceneInputType::Integer:
                                            return CompositionInputType{K::Integer};
                                        case SceneInputType::Number:
                                            return CompositionInputType{K::Number};
                                        case SceneInputType::String:
                                            return CompositionInputType{K::String};
                                        }
                                        return std::nullopt;
                                    }();
                                    if (!source_type || !composition_type_assignable(
                                                            *source_type, declaration->second))
                                        error("stage.activity_input_mismatch",
                                              "Unknown or incompatible Scene input.", path);
                                }
                            }
                            if (contract.outcomes.size() != instruction.outcomes.size())
                                error("stage.activity_outcome_mismatch",
                                      "Every declared Activity outcome needs a branch.",
                                      instruction_path + "/outcomes");
                            for (const auto& [name, branch] : instruction.outcomes) {
                                const auto path = "/outcomes/" + name;
                                check_target(branch.target, path + "/targetInstructionId");
                                const auto outcome = contract.outcomes.find(name);
                                if (outcome == contract.outcomes.end()) {
                                    error("stage.activity_outcome_mismatch",
                                          "Unknown Activity outcome.", instruction_path + path);
                                    continue;
                                }
                                if (branch.payload_property) {
                                    const auto* definition = property(*branch.payload_property);
                                    const auto target_type =
                                        definition
                                            ? property_composition_type(definition->value_type())
                                            : std::nullopt;
                                    if (!outcome->second || !definition ||
                                        !definition->is_global() || !target_type ||
                                        !composition_type_assignable(*outcome->second,
                                                                     *target_type))
                                        error("stage.activity_payload_binding",
                                              "Payload binding requires a compatible declared "
                                              "payload and "
                                              "Global Property.",
                                              instruction_path + path + "/payloadProperty");
                                }
                            }
                            if (contract.allow_cancel != instruction.on_cancel.has_value())
                                error("stage.activity_cancel_branch",
                                      "Cancellable Activity requires an onCancel branch; other "
                                      "Activities cannot declare one.",
                                      instruction_path + "/onCancel");
                            if (instruction.on_cancel)
                                check_target(*instruction.on_cancel, "/onCancel");
                            if (instruction.on_fault)
                                check_target(*instruction.on_fault, "/onFault");
                        } else if constexpr (std::is_same_v<T, MountStageInstruction>) {
                            const auto* spatial = m_input.spatial.get();
                            if (!spatial ||
                                !valid_dynamic_stage_target(*spatial, instruction.mount.stage))
                                error("spatial.missing_stage", "Unknown Scene mount Stage.",
                                      instruction_path + "/stage");
                        } else if constexpr (std::is_same_v<T, SetLayoutInstruction>) {
                            if (instruction.layout) {
                                require(m_layouts, *instruction.layout, "layout",
                                        instruction_path + "/layout");
                                if (const auto layout_it = std::ranges::find(
                                        m_input.layouts, *instruction.layout, &LayoutResource::id);
                                    layout_it != m_input.layouts.end()) {
                                    const bool has_feed_rml =
                                        std::holds_alternative<InlineLayoutSource>(
                                            layout_it->rml) &&
                                        rml_has_camera_feed_element(
                                            std::get<InlineLayoutSource>(layout_it->rml).text);
                                    if (instruction.slot == LayoutSlot::Overlay &&
                                        (!layout_it->contract.feeds.empty() || has_feed_rml ||
                                         !instruction.feeds.empty()))
                                        error("layout.camera_feed_unsupported_context",
                                              "WorldOverlay Layout slot cannot host camera feeds.",
                                              instruction_path + "/slot");
                                    for (std::size_t feed_i = 0; feed_i < instruction.feeds.size();
                                         ++feed_i) {
                                        const auto& binding = instruction.feeds[feed_i];
                                        const auto feed_path =
                                            item(instruction_path + "/feeds", feed_i);
                                        const bool declared = std::ranges::any_of(
                                            layout_it->contract.feeds,
                                            [&](const LayoutFeedPortDefinition& port) {
                                                return port.id == binding.port;
                                            });
                                        if (!declared)
                                            error("runtime.undeclared_layout_feed_port",
                                                  "SetLayout binds undeclared feed port '" +
                                                      binding.port + "'.",
                                                  feed_path + "/port");
                                        if (const auto* continuous =
                                                std::get_if<SetLayoutFeedContinuousMount>(
                                                    &binding.mount)) {
                                            const auto* spatial = m_input.spatial.get();
                                            const auto stage =
                                                spatial
                                                    ? spatial->stages.find(continuous->stage)
                                                    : std::map<StageId, Stage>::const_iterator{};
                                            if (!spatial || stage == spatial->stages.end() ||
                                                stage->second.continuity !=
                                                    StageContinuity::Continuous ||
                                                !stage_has_surface_output(stage->second,
                                                                          binding.surface))
                                                error("layout.camera_feed_missing_producer",
                                                      "SetLayout camera feed targets an unknown "
                                                      "continuous Stage surface '" +
                                                          binding.surface.text() + "'.",
                                                      feed_path + "/surface");
                                        }
                                    }
                                }
                            } else if (!instruction.feeds.empty()) {
                                error("layout.camera_feed_unsupported_context",
                                      "Hide Layout changes cannot bind camera feeds.",
                                      instruction_path + "/feeds");
                            }
                        } else if constexpr (std::is_same_v<T, MaterialParameterInstruction>) {
                            const auto* material = material_interface(instruction.material);
                            if (!material) {
                                require(m_material_interfaces, instruction.material,
                                        "material interface", instruction_path + "/material");
                            } else {
                                const auto declaration = std::ranges::find_if(
                                    material->parameters, [&](const auto& parameter) {
                                        return parameter.name == instruction.parameter;
                                    });
                                if (declaration == material->parameters.end())
                                    error("compiled_project.material_parameter_unknown_uniform",
                                          "Material Parameter names an undeclared Shader uniform.",
                                          instruction_path + "/parameter");
                                else if (declaration->renderer_binding)
                                    error(
                                        "compiled_project.material_parameter_renderer_bound",
                                        "Renderer-bound uniforms cannot be occurrence-controlled.",
                                        instruction_path + "/parameter");
                                else if (!material_value_matches(declaration->type,
                                                                 instruction.value))
                                    error(
                                        "compiled_project.material_parameter_type_mismatch",
                                        "Material Parameter value does not match the uniform type.",
                                        instruction_path + "/value");
                                const auto role_valid = std::visit(
                                    [&](const auto& target) {
                                        using Target = std::decay_t<decltype(target)>;
                                        if constexpr (std::is_same_v<
                                                          Target, LayoutMaterialInstructionTarget>)
                                            return material->role == MaterialRole::RmlUiDecorator;
                                        else if constexpr (
                                            std::is_same_v<Target,
                                                           PostprocessMaterialInstructionTarget>)
                                            return material->role == MaterialRole::Postprocess;
                                        else
                                            return material->role == MaterialRole::Engine2D;
                                    },
                                    instruction.target);
                                if (!role_valid)
                                    error(
                                        "compiled_project.material_parameter_role_mismatch",
                                        "Material role is incompatible with the occurrence target.",
                                        instruction_path + "/material");
                            }
                            if (instruction.transition == MaterialParameterTransition::Tween &&
                                (std::holds_alternative<std::int64_t>(instruction.value) ||
                                 std::holds_alternative<bool>(instruction.value)))
                                error("compiled_project.material_parameter_not_interpolable",
                                      "Boolean and integer Material Parameters cannot be tweened.",
                                      instruction_path + "/transition");
                        } else if constexpr (std::is_same_v<T, PlayVideoInstruction>) {
                            const auto* video = asset(instruction.video);
                            if (!video)
                                error("compiled_project.unresolved_asset",
                                      "Play Video references a missing Asset.",
                                      instruction_path + "/video");
                            else if (video->kind != AssetKind::Video)
                                error("compiled_project.invalid_video_asset",
                                      "Play Video requires a Video Asset.",
                                      instruction_path + "/video");
                            if (!std::isfinite(instruction.volume) || instruction.volume < 0.0 ||
                                instruction.volume > 1.0)
                                error("compiled_project.invalid_cinematic_volume",
                                      "Cinematic volume must be between zero and one.",
                                      instruction_path + "/volume");
                            if (instruction.audio_source == CinematicAudioSource::External) {
                                if (!instruction.audio_asset) {
                                    error("compiled_project.missing_cinematic_audio_asset",
                                          "External cinematic audio requires an Audio Asset.",
                                          instruction_path + "/audioAsset");
                                } else {
                                    const auto* audio = asset(*instruction.audio_asset);
                                    if (!audio)
                                        error("compiled_project.unresolved_asset",
                                              "External cinematic audio references a missing "
                                              "Asset.",
                                              instruction_path + "/audioAsset");
                                    else if (audio->kind != AssetKind::Audio)
                                        error("compiled_project.invalid_audio_asset",
                                              "External cinematic audio requires an Audio Asset.",
                                              instruction_path + "/audioAsset");
                                }
                            } else if (instruction.audio_asset) {
                                error("compiled_project.unexpected_cinematic_audio_asset",
                                      "Embedded cinematic audio cannot configure an external "
                                      "Audio Asset.",
                                      instruction_path + "/audioAsset");
                            }
                            if (instruction.presentation.target_rect &&
                                !valid_cinematic_target_rect(*instruction.presentation.target_rect))
                                error("compiled_project.invalid_cinematic_target_rect",
                                      "Play Video targetRect must lie within normalized [0, 1] "
                                      "bounds.",
                                      instruction_path + "/targetRect");
                        } else if constexpr (std::is_same_v<T, SetStageTransformInstruction>) {
                            validate_stage_transform_cue(&scene, instruction.command,
                                                         instruction_path);
                        } else if constexpr (std::is_same_v<T, SetStageCameraInstruction>) {
                            validate_stage_camera_cue(&scene, instruction.command,
                                                      instruction_path);
                        } else if constexpr (std::is_same_v<T, SetStageLightInstruction>) {
                            if (!m_input.spatial ||
                                !valid_stage_node_address(instruction.target.address) ||
                                !valid_light_override(instruction.patch))
                                error("compiled_project.invalid_stage_light",
                                      "Invalid Stage Light cue target or patch.", instruction_path);
                        } else if constexpr (std::is_same_v<T, SetStageParametersInstruction>) {
                            if (!m_input.spatial ||
                                !valid_stage_node_address(instruction.target.address) ||
                                !valid_stage_parameters(
                                    instruction.patch, stage_node_registry::ParameterWriter::scene))
                                error("compiled_project.invalid_stage_parameters",
                                      "Invalid Stage parameter cue target or patch.",
                                      instruction_path);
                        } else if constexpr (std::is_same_v<T, InjectStageImpulseInstruction>) {
                            const bool valid = std::visit(
                                [](const auto& impulse) {
                                    using I = std::decay_t<decltype(impulse)>;
                                    if constexpr (std::is_same_v<I, SpatialImpulse>)
                                        return valid_spatial_impulse(impulse);
                                    else
                                        return valid_spring_kick(impulse);
                                },
                                instruction.impulse);
                            if (!m_input.spatial ||
                                !valid_stage_node_address(instruction.target.address) || !valid)
                                error("compiled_project.invalid_stage_impulse",
                                      "Invalid Stage impulse target or payload.", instruction_path);
                        } else if constexpr (std::is_same_v<T, SetParticleEmittingInstruction>) {
                            if (!m_input.spatial ||
                                !valid_stage_node_address(instruction.target.address))
                                error("compiled_project.invalid_particle_emitting",
                                      "Invalid Particle Emitter emitting target.",
                                      instruction_path);
                        } else if constexpr (std::is_same_v<T, TriggerParticleBurstInstruction>) {
                            if (!m_input.spatial ||
                                !valid_stage_node_address(instruction.target.address) ||
                                (instruction.count < 1) || (instruction.count > max_particle_count))
                                error("compiled_project.invalid_particle_burst",
                                      "Invalid Particle Emitter burst target or count.",
                                      instruction_path);
                        } else if constexpr (std::is_same_v<T, SetStageAudioInstruction>) {
                            const auto* range =
                                std::get_if<StageAudioLoopRangeWrite>(&instruction.write);
                            if (!m_input.spatial ||
                                !valid_stage_node_address(instruction.target.address) ||
                                (range && range->value &&
                                 !valid_audio_loop_override(*range->value)))
                                error("compiled_project.invalid_stage_audio",
                                      "Invalid Audio Source cue target or value.",
                                      instruction_path);
                        } else if constexpr (std::is_same_v<T, StageMotionInstruction>) {
                            if (instruction.mode == StageMotionMode::Ambient
                                    ? instruction.action == StageMotionAmbientAction::Set &&
                                          !instruction.entry
                                    : instruction.entry.has_value())
                                error("compiled_project.invalid_stage_motion_entry",
                                      "Only ambient stage-motion names an entry, and set must.",
                                      instruction_path + "/entry");
                            if (!instruction.track)
                                return;
                            const auto* spatial = m_input.spatial.get();
                            const auto& ref = *instruction.track;
                            const StageMountKey mount{
                                ShellPresentationOwner{ShellPresentationScopeId::from_number(1)},
                                instruction.target.slot};
                            std::optional<StageOccurrences> occurrences;
                            const auto expand_known_stage = [&] {
                                if (!spatial)
                                    return false;
                                // Inherited and dynamically mounted Stages are checked at runtime.
                                std::optional<StageId> stage_id;
                                if (instruction.owner == ScenePresentationOwner::Invocation) {
                                    if (const auto* staged =
                                            std::get_if<StagedRoomSceneStage>(&scene.stage))
                                        if (const auto* mounts = room_configuration_mounts(
                                                *spatial, staged->room, room(staged->room))) {
                                            const auto found =
                                                std::ranges::find(*mounts, instruction.target.slot,
                                                                  &RoomStageMount::slot);
                                            if (found != mounts->end())
                                                stage_id = found->stage;
                                        }
                                } else if (instruction.owner ==
                                           ScenePresentationOwner::RuntimeSession) {
                                    const auto found = std::ranges::find(
                                        spatial->session_stages, instruction.target.slot,
                                        &StageMountDeclaration::slot);
                                    if (found != spatial->session_stages.end())
                                        stage_id = found->stage;
                                }
                                return stage_id && occurrences.emplace().recompose(
                                                       *spatial, {{mount, *stage_id}});
                            };
                            const auto binding = [&] {
                                return occurrences->resolve({mount, instruction.target.address});
                            };
                            const MotionTrack* track = nullptr;
                            if (ref.kind == MotionTrackRefKind::Record) {
                                if (spatial)
                                    if (const auto found = spatial->motion_tracks.find(ref.id);
                                        found != spatial->motion_tracks.end())
                                        track = &found->second;
                                if (!track) {
                                    error("compiled_project.unresolved_motion_track",
                                          "Stage motion instruction references a missing "
                                          "standalone Motion Track.",
                                          instruction_path + "/track");
                                    return;
                                }
                            } else if (instruction.mode == StageMotionMode::Once &&
                                       instruction.persistence == StageMotionPersistence::Commit &&
                                       expand_known_stage()) {
                                if (const auto* node = binding()) {
                                    const auto tracks = inline_motion_tracks(
                                        occurrences->snapshot().stages.front(), *node);
                                    if (const auto found =
                                            std::ranges::find(tracks, ref.id, &MotionTrack::id);
                                        found != tracks.end())
                                        track = &*found;
                                }
                            }
                            if (!track)
                                return;
                            if (instruction.mode == StageMotionMode::Once &&
                                track->loop != MotionTrackLoop::Once) {
                                error("compiled_project.invalid_stage_motion_loop",
                                      "Finite stage-motion requires a once-mode Motion Track.",
                                      instruction_path + "/track");
                                return;
                            }
                            const auto channels = motion_track_channels(*track);
                            if (!channels)
                                return;
                            if (instruction.mode == StageMotionMode::Once &&
                                instruction.persistence == StageMotionPersistence::Commit &&
                                std::ranges::any_of(channels.value(), [](const auto& channel) {
                                    return is_avatar_motion_property(channel.property);
                                }))
                                error("motion.avatar_commit",
                                      "Avatar Motion Tracks require transient persistence.",
                                      instruction_path + "/persistence");
                            if (ref.kind == MotionTrackRefKind::Record &&
                                std::ranges::any_of(channels.value(),
                                                    [](const auto& channel) {
                                                        return is_attachment_motion_property(
                                                            channel.property);
                                                    }) &&
                                expand_known_stage()) {
                                const auto* node = binding();
                                if (!node || !validate_attachment_motion_targets(
                                                 occurrences->snapshot().stages.front(),
                                                 node->occurrence, ref.kind, *track))
                                    error("motion.attachment_target",
                                          "Motion Track requires a target with the matching "
                                          "attachment.",
                                          instruction_path + "/target");
                            }
                        } else if constexpr (std::is_same_v<T, PostprocessEffectInstruction>) {
                            if (instruction.action == PostprocessEffectAction::Upsert &&
                                instruction.material) {
                                const auto* material = material_interface(*instruction.material);
                                if (!material) {
                                    require(m_material_interfaces, *instruction.material,
                                            "material interface", instruction_path + "/material");
                                } else {
                                    if (material->role != MaterialRole::Postprocess)
                                        error("compiled_project.postprocess_role_mismatch",
                                              "Postprocess Effect requires a postprocess Material.",
                                              instruction_path + "/material");
                                    for (std::size_t parameter_index = 0;
                                         parameter_index < instruction.material_parameters.size();
                                         ++parameter_index) {
                                        const auto& parameter =
                                            instruction.material_parameters[parameter_index];
                                        const auto parameter_path = instruction_path +
                                                                    "/materialParameters/" +
                                                                    std::to_string(parameter_index);
                                        const auto declaration = std::ranges::find_if(
                                            material->parameters, [&](const auto& candidate) {
                                                return candidate.name == parameter.name;
                                            });
                                        if (declaration == material->parameters.end())
                                            error("compiled_project.material_parameter_unknown_"
                                                  "uniform",
                                                  "Postprocess Material Application names an "
                                                  "undeclared Shader uniform.",
                                                  parameter_path + "/name");
                                        else if (declaration->renderer_binding)
                                            error("compiled_project.material_parameter_renderer_"
                                                  "bound",
                                                  "Renderer-bound uniforms cannot be "
                                                  "occurrence-controlled.",
                                                  parameter_path + "/name");
                                        else if (declaration->type != parameter.type)
                                            error(
                                                "compiled_project.material_parameter_type_mismatch",
                                                "Postprocess Material Application parameter type "
                                                "does not match its Shader uniform.",
                                                parameter_path + "/type");
                                        if (const auto* literal =
                                                std::get_if<MaterialApplicationLiteralSource>(
                                                    &parameter.source);
                                            literal != nullptr &&
                                            !material_value_matches(parameter.type, literal->value))
                                            error("compiled_project.material_application_literal_"
                                                  "type_mismatch",
                                                  "Material Application literal value does not "
                                                  "match its stored type.",
                                                  parameter_path + "/source/value");
                                        if (std::holds_alternative<
                                                MaterialApplicationStandardFacetSource>(
                                                parameter.source) &&
                                            parameter.type != MaterialParameterType::Float)
                                            error("compiled_project.material_application_standard_"
                                                  "facet_type_mismatch",
                                                  "Standard Material facets require float "
                                                  "parameters.",
                                                  parameter_path + "/source");
                                    }
                                    for (std::size_t texture_index = 0;
                                         texture_index < instruction.material_textures.size();
                                         ++texture_index) {
                                        const auto& texture =
                                            instruction.material_textures[texture_index];
                                        const auto texture_path = instruction_path +
                                                                  "/materialTextures/" +
                                                                  std::to_string(texture_index);
                                        require(m_assets, texture.source, "asset",
                                                texture_path + "/source");
                                        const auto* source = asset(texture.source);
                                        if (source && source->kind != AssetKind::Image)
                                            error("compiled_project.invalid_asset_kind",
                                                  "Material Application texture source must use an "
                                                  "image Asset.",
                                                  texture_path + "/source");
                                    }
                                }
                            }
                        } else if constexpr (std::is_same_v<T, TransitionGroupInstruction>) {
                            std::unordered_set<TransitionGroupChildId> child_ids;
                            for (std::size_t child_index = 0;
                                 child_index < instruction.children.size(); ++child_index) {
                                const auto child_path =
                                    instruction_path + "/children/" + std::to_string(child_index);
                                std::visit(
                                    [&](const auto& child) {
                                        if (!child_ids.insert(child.id).second)
                                            error("compiled_project.duplicate_id",
                                                  "TransitionGroup child IDs must be unique.",
                                                  child_path + "/id");
                                        using C = std::decay_t<decltype(child)>;
                                        if constexpr (std::is_same_v<
                                                          C,
                                                          TransitionGroupSetBackgroundMutation>) {
                                            validate_background(child.background,
                                                                child_path + "/background");
                                        } else if constexpr (std::is_same_v<
                                                                 C, TransitionGroupActorMutation>) {
                                            require(m_characters, child.character, "character",
                                                    child_path + "/character");
                                            const auto found = m_characters.find(child.character);
                                            if (found != m_characters.end()) {
                                                const auto& character =
                                                    m_input.characters[found->second];
                                                const auto profile_id = child.profile_id.value_or(
                                                    character.defaults.profile_id);
                                                const auto profile = std::ranges::find_if(
                                                    character.profiles, [&](const auto& candidate) {
                                                        return candidate.id == profile_id;
                                                    });
                                                if (profile == character.profiles.end())
                                                    error("compiled_project.unresolved_nested_"
                                                          "reference",
                                                          "TransitionGroup actor profile is absent "
                                                          "from its Character.",
                                                          child_path + "/profileId");
                                                if (child.pose_id &&
                                                    profile != character.profiles.end() &&
                                                    std::ranges::none_of(
                                                        profile->poses,
                                                        [&](const CharacterPose& pose) {
                                                            return pose.id == *child.pose_id;
                                                        }))
                                                    error(
                                                        "compiled_project.unresolved_nested_"
                                                        "reference",
                                                        "TransitionGroup actor pose is absent from "
                                                        "its Character.",
                                                        child_path + "/poseId");
                                                if (child.expression_id &&
                                                    std::ranges::none_of(
                                                        character.expressions,
                                                        [&](const CharacterExpression& expression) {
                                                            return expression.id ==
                                                                   *child.expression_id;
                                                        }))
                                                    error("compiled_project.unresolved_nested_"
                                                          "reference",
                                                          "TransitionGroup actor expression is "
                                                          "absent "
                                                          "from its Character.",
                                                          child_path + "/expressionId");
                                                if (child.appearance_id &&
                                                    std::ranges::none_of(
                                                        character.appearances,
                                                        [&](const CharacterAppearance& appearance) {
                                                            return appearance.id ==
                                                                   *child.appearance_id;
                                                        }))
                                                    error("compiled_project.unresolved_nested_"
                                                          "reference",
                                                          "TransitionGroup actor appearance is "
                                                          "absent from its Character.",
                                                          child_path + "/appearanceId");
                                            }
                                        } else if constexpr (std::is_same_v<
                                                                 C,
                                                                 TransitionGroupLayoutMutation>) {
                                            if (!child.layout)
                                                return;
                                            require(m_layouts, *child.layout, "layout",
                                                    child_path + "/layout");
                                            const auto found = m_layouts.find(*child.layout);
                                            if (found == m_layouts.end())
                                                return;
                                            const auto target =
                                                m_input.layouts[found->second].target;
                                            if (target != LayoutTarget::SceneOverlay &&
                                                target != LayoutTarget::RoomOverlay &&
                                                target != LayoutTarget::CustomOverlay)
                                                error(
                                                    "compiled_project.excluded_transition_plane",
                                                    "TransitionGroup Layout children must resolve "
                                                    "to WorldOverlay.",
                                                    child_path + "/layout");
                                        }
                                    },
                                    instruction.children[child_index]);
                            }
                        }
                    },
                    scene.program.instructions[instruction_index]);
            }
            std::visit(
                [&](const auto& terminal) {
                    using T = std::decay_t<decltype(terminal)>;
                    if constexpr (std::is_same_v<T, ReturnSceneTerminal>) {
                        if (terminal.outcome && !outcome_ids.contains(*terminal.outcome))
                            error("compiled_project.unknown_scene_outcome",
                                  "Scene Return names an undeclared Outcome.",
                                  path + "/terminal/outcome");
                    } else if constexpr (std::is_same_v<T, ContinueSceneTerminal>) {
                        validate_bindings(terminal.scene, terminal.inputs, path + "/terminal");
                    } else if constexpr (std::is_same_v<T, ContinueDialogueSceneTerminal>) {
                        require(m_dialogues, terminal.dialogue, "dialogue",
                                path + "/terminal/dialogue");
                    }
                },
                scene.terminal);
        }

        enum class Visit : std::uint8_t {
            Fresh,
            Visiting,
            Done
        };
        std::unordered_map<SceneId, Visit> visits;
        std::function<bool(SceneId)> visits_unconditional_cycle;
        visits_unconditional_cycle = [&](SceneId scene_id) {
            const auto state = visits[scene_id];
            if (state == Visit::Visiting)
                return true;
            if (state == Visit::Done)
                return false;
            visits[scene_id] = Visit::Visiting;
            const auto found = m_scenes.find(scene_id);
            if (found == m_scenes.end()) {
                visits[scene_id] = Visit::Done;
                return false;
            }
            const auto& scene = m_input.scenes[found->second];
            const bool has_dynamic_control = std::ranges::any_of(
                scene.program.instructions, [](const SceneInstruction& instruction) {
                    return std::holds_alternative<ConditionalBranchInstruction>(instruction) ||
                           std::holds_alternative<ChoiceSceneInstruction>(instruction);
                });
            if (!has_dynamic_control) {
                for (const auto& instruction : scene.program.instructions) {
                    const auto* call = std::get_if<CallSceneSceneInstruction>(&instruction);
                    if (call != nullptr && !call->condition &&
                        visits_unconditional_cycle(call->scene))
                        return true;
                }
            }
            if (const auto* continuation = std::get_if<ContinueSceneTerminal>(&scene.terminal);
                continuation != nullptr && visits_unconditional_cycle(continuation->scene))
                return true;
            visits[scene_id] = Visit::Done;
            return false;
        };
        for (std::size_t scene_index = 0; scene_index < m_input.scenes.size(); ++scene_index) {
            const auto& scene = m_input.scenes[scene_index];
            if (visits_unconditional_cycle(scene.identity.id)) {
                error("compiled_project.unconditional_scene_cycle",
                      "Scene participates in a statically unconditional Scene call/continue cycle.",
                      item("/definitions/scenes", scene_index) + "/terminal");
                break;
            }
        }
    }

    void validate_dialogues()
    {
        const auto& shape = m_input.settings.dialogue_line_meta_shape;
        if (shape && (shape->type != LayoutStateShapeType::Object || shape->nullable ||
                      !layout_state_shape_valid(*shape)))
            error("compiled_project.invalid_dialogue_meta_shape",
                  "Dialogue Line Meta Shape must be a valid non-nullable object shape.",
                  "/settings/dialogueLineMetaShape");
        for (std::size_t dialogue_index = 0; dialogue_index < m_input.dialogues.size();
             ++dialogue_index) {
            const auto& value = m_input.dialogues[dialogue_index];
            const auto path = item("/definitions/dialogues", dialogue_index);
            if (value.layout) {
                require(m_layouts, *value.layout, "layout", path + "/layout");
                const auto layout =
                    std::ranges::find_if(m_input.layouts, [&](const auto& candidate) {
                        return candidate.id == *value.layout;
                    });
                if (layout != m_input.layouts.end()) {
                    const bool has_feed_rml =
                        std::holds_alternative<InlineLayoutSource>(layout->rml) &&
                        rml_has_camera_feed_element(std::get<InlineLayoutSource>(layout->rml).text);
                    if (layout->contract.has_entries())
                        error("compiled_project.dialogue_layout_custom_contract",
                              "Dialogue Layout overrides use the fixed Dialogue Layout contract.",
                              path + "/layout");
                    if (has_feed_rml)
                        error("layout.camera_feed_unsupported_context",
                              "Dialogue Layout overrides cannot embed <nt-camera-feed> elements.",
                              path + "/layout");
                }
            }
            if (value.max_window_entries == 0 || value.max_window_entries > 100000)
                error("compiled_project.invalid_dialogue_window_limit",
                      "Dialogue Window limit must be between 1 and 100000.",
                      path + "/maxWindowEntries");
            const auto validate_meta = [&](const DialogueWindowPresentation& block,
                                           const DialogueWindowPresentation& line,
                                           const std::string& meta_path) {
                const auto merged = resolve_dialogue_window_presentation(value.window, block, line);
                if (shape && !persistable_value_matches(*shape, PersistableValue{merged.meta}))
                    error(
                        "compiled_project.invalid_dialogue_meta",
                        "Inherited Dialogue Window metadata does not match dialogueLineMetaShape.",
                        meta_path);
            };
            const auto validate_character_presentation =
                [&](const CharacterId& character_id,
                    const CharacterPresentationProfileId& profile_id,
                    const CharacterPoseId& pose_id, const CharacterExpressionId& expression_id,
                    const std::optional<CharacterAppearanceId>& appearance_id,
                    const std::string& presentation_path) {
                    require(m_characters, character_id, "character",
                            presentation_path + "/character");
                    const auto character = m_characters.find(character_id);
                    if (character == m_characters.end())
                        return;
                    const auto& definition = m_input.characters[character->second];
                    const auto profile =
                        std::ranges::find_if(definition.profiles, [&](const auto& candidate) {
                            return candidate.id == profile_id;
                        });
                    if (profile == definition.profiles.end()) {
                        error("compiled_project.unresolved_nested_reference",
                              "Dialogue presentation Profile is absent from its Character.",
                              presentation_path + "/profileId");
                    } else if (std::ranges::none_of(profile->poses, [&](const auto& pose) {
                                   return pose.id == pose_id;
                               })) {
                        error("compiled_project.unresolved_nested_reference",
                              "Dialogue presentation Pose is absent from its Profile.",
                              presentation_path + "/poseId");
                    }
                    if (std::ranges::none_of(definition.expressions, [&](const auto& expression) {
                            return expression.id == expression_id;
                        }))
                        error("compiled_project.unresolved_nested_reference",
                              "Dialogue presentation Expression is absent from its Character.",
                              presentation_path + "/expressionId");
                    if (appearance_id &&
                        std::ranges::none_of(definition.appearances, [&](const auto& appearance) {
                            return appearance.id == *appearance_id;
                        }))
                        error("compiled_project.unresolved_nested_reference",
                              "Dialogue presentation Appearance is absent from its Character.",
                              presentation_path + "/appearanceId");
                };
            const auto validate_line_cue_placements = [&](const DialogueLineSegment& line,
                                                          const std::string& segment_path) {
                if (line.cues.empty())
                    return;
                const auto report = [&](const std::vector<DialogueCuePlacementInput>& placements,
                                        std::optional<std::size_t> length,
                                        const std::vector<std::string>& paths) {
                    for (const auto& issue :
                         validate_dialogue_cue_placements(placements, length, true)) {
                        const auto code =
                            issue.error == DialogueCuePlacementError::DuplicatePosition
                                ? "compiled_project.duplicate_dialogue_cue_position"
                            : issue.error == DialogueCuePlacementError::OutOfOrder
                                ? "compiled_project.invalid_dialogue_cue_order"
                                : "compiled_project.invalid_dialogue_cue_placement";
                        error(code, std::string(dialogue_cue_placement_message(issue.error)),
                              paths[issue.index] + "/position");
                    }
                };
                std::vector<DialogueCuePlacementInput> source;
                std::vector<std::string> paths;
                for (std::size_t index = 0; index < line.cues.size(); ++index) {
                    source.push_back(dialogue_cue_placement(line.cues[index]));
                    paths.push_back(segment_path + "/cues/" + std::to_string(index));
                }
                const auto* message = std::get_if<MessageRef>(&line.text.source);
                std::optional<std::size_t> source_length;
                // Generated text has no authored coordinates beyond the line start.
                if (std::holds_alternative<LuaTextExpression>(line.text.source))
                    source_length = 0;
                else if (const auto* literal = std::get_if<InlineText>(&line.text.source))
                    source_length = displayed_grapheme_count(literal->value, line.text.markup);
                for (std::size_t catalog_index = 0;
                     message && catalog_index < m_input.localization.catalogs.size();
                     ++catalog_index) {
                    const auto& catalog = m_input.localization.catalogs[catalog_index];
                    const auto entry = std::ranges::find(catalog.entries, message->id,
                                                         &LocalizationEntry::message_id);
                    if (entry == catalog.entries.end())
                        continue;
                    const auto length = authored_message_length(*entry, line.text.markup);
                    if (catalog.locale == m_input.localization.source_locale) {
                        source_length = length;
                        continue;
                    }
                    const auto entry_path =
                        "/localization/catalogs/" + std::to_string(catalog_index) + "/entries/" +
                        std::to_string(entry - catalog.entries.begin()) + "/dialogueCues/";
                    std::vector<DialogueCuePlacementInput> localized;
                    std::vector<std::string> localized_paths;
                    for (const auto& cue : line.cues) {
                        auto placement = dialogue_cue_placement(cue);
                        const auto id = std::visit([](const auto& value) { return value.id; }, cue);
                        const auto found = std::ranges::find(entry->dialogue_cues, id,
                                                             &LocalizedDialogueCuePlacement::id);
                        // Another Line may own this Message's cue contract.
                        if (found == entry->dialogue_cues.end())
                            continue;
                        const auto path =
                            entry_path + std::to_string(found - entry->dialogue_cues.begin());
                        if (placement.end.has_value() != found->position.end.has_value())
                            error("compiled_project.invalid_dialogue_cue_placement",
                                  "Localized cue must keep its source point or span form.",
                                  path + "/position");
                        placement.start = found->position.start;
                        placement.end = found->position.end;
                        placement.order = found->position.order;
                        localized.push_back(placement);
                        localized_paths.push_back(path);
                    }
                    report(localized, length, localized_paths);
                }
                report(source, source_length, paths);
            };
            const auto validate_media = [&](const compiled::DialogueMediaContent& media,
                                            const std::string& media_path) {
                std::visit(
                    [&](const auto& content) {
                        using M = std::decay_t<decltype(content)>;
                        if constexpr (std::is_same_v<M, DialogueImageMedia>) {
                            require(m_assets, content.asset, "asset", media_path + "/asset");
                            const auto asset = m_assets.find(content.asset);
                            if (asset != m_assets.end() &&
                                m_input.assets[asset->second].kind != AssetKind::Image)
                                error("compiled_project.invalid_asset_kind",
                                      "Dialogue image Media Slot content must use an image Asset.",
                                      media_path + "/asset");
                        } else {
                            validate_character_presentation(content.character, content.profile_id,
                                                            content.pose_id, content.expression_id,
                                                            content.appearance_id, media_path);
                        }
                    },
                    media);
            };
            const auto dialogue_scene_input_matches = [](SceneInputType type, bool nullable,
                                                         const RuntimeValue& runtime_value) {
                if (std::holds_alternative<std::monostate>(runtime_value))
                    return nullable;
                switch (type) {
                case SceneInputType::Boolean:
                    return std::holds_alternative<bool>(runtime_value);
                case SceneInputType::Integer:
                    return std::holds_alternative<std::int64_t>(runtime_value);
                case SceneInputType::Number:
                    return std::holds_alternative<std::int64_t>(runtime_value) ||
                           std::holds_alternative<double>(runtime_value);
                case SceneInputType::String:
                    return std::holds_alternative<std::string>(runtime_value);
                }
                return false;
            };
            const auto validate_dialogue_scene_call = [&](const DialogueCallSceneSegment& call,
                                                          const std::string& call_path) {
                require(m_scenes, call.scene, "scene", call_path + "/scene");
                const auto found = m_scenes.find(call.scene);
                if (found == m_scenes.end())
                    return;
                const auto& target = m_input.scenes[found->second];
                std::unordered_set<SceneInputId> supplied;
                for (std::size_t input_index = 0; input_index < call.inputs.size(); ++input_index) {
                    const auto& binding = call.inputs[input_index];
                    const auto binding_path = call_path + "/inputs/" + std::to_string(input_index);
                    if (!supplied.insert(binding.input_id).second)
                        error("compiled_project.duplicate_scene_input_binding",
                              "Scene input bindings must be unique.", binding_path + "/inputId");
                    const auto declaration =
                        std::ranges::find_if(target.inputs, [&](const SceneInputDefinition& input) {
                            return input.id == binding.input_id;
                        });
                    if (declaration == target.inputs.end()) {
                        error("compiled_project.unknown_scene_input",
                              "Dialogue child Scene input names an undeclared input.",
                              binding_path + "/inputId");
                    } else if (!dialogue_scene_input_matches(
                                   declaration->type, declaration->nullable, binding.value)) {
                        error("compiled_project.scene_input_type_mismatch",
                              "Dialogue child Scene input value does not match its declaration.",
                              binding_path + "/value");
                    }
                }
                for (const auto& input : target.inputs)
                    if (!input.nullable && !input.default_value && !supplied.contains(input.id))
                        error("compiled_project.missing_scene_input",
                              "Dialogue child Scene invocation is missing a required input.",
                              call_path + "/inputs");
            };
            if (value.default_speaker)
                require(m_characters, *value.default_speaker, "character",
                        path + "/defaultSpeaker");
            std::unordered_set<DialogueStageSlotId> stage_slots;
            for (std::size_t slot_index = 0; slot_index < value.stage_slots.size(); ++slot_index) {
                const auto& slot = value.stage_slots[slot_index];
                const auto slot_path = path + "/stageSlots/" + std::to_string(slot_index);
                if (!stage_slots.insert(slot.id).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Dialogue Stage Slot ID.", slot_path + "/id");
                if (slot.initial)
                    validate_character_presentation(
                        slot.initial->character, slot.initial->profile_id, slot.initial->pose_id,
                        slot.initial->expression_id, slot.initial->appearance_id,
                        slot_path + "/initial");
            }
            std::unordered_set<DialogueMediaSlotId> media_slots;
            for (std::size_t slot_index = 0; slot_index < value.media_slots.size(); ++slot_index) {
                const auto& slot = value.media_slots[slot_index];
                const auto slot_path = path + "/mediaSlots/" + std::to_string(slot_index);
                if (!media_slots.insert(slot.id).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Dialogue Media Slot ID.", slot_path + "/id");
                if (slot.initial)
                    validate_media(*slot.initial, slot_path + "/initial");
            }
            std::unordered_map<DialogueBlockId, std::size_t> blocks;
            for (std::size_t index = 0; index < value.program.blocks.size(); ++index)
                std::visit([&](const auto& block) { blocks.emplace(block.id, index); },
                           value.program.blocks[index]);
            if (!blocks.contains(value.program.entry_block_id))
                error("compiled_project.unresolved_nested_reference",
                      "Dialogue entry block is missing.", path + "/program/entryBlockId");
            std::unordered_set<DialogueCueId> cue_ids;
            for (std::size_t block_index = 0; block_index < value.program.blocks.size();
                 ++block_index) {
                const auto block_path = path + "/program/blocks/" + std::to_string(block_index);
                std::visit(
                    [&](const auto& block) {
                        using T = std::decay_t<decltype(block)>;
                        if constexpr (std::is_same_v<T, DialogueSequenceBlock>) {
                            if (block.default_speaker)
                                require(m_characters, *block.default_speaker, "character",
                                        block_path + "/defaultSpeaker");
                            for (std::size_t segment = 0; segment < block.segments.size();
                                 ++segment)
                                std::visit(
                                    [&](const auto& typed) {
                                        const auto segment_path =
                                            block_path + "/segments/" + std::to_string(segment);
                                        if (typed.condition)
                                            validate_condition(*typed.condition,
                                                               segment_path + "/condition");
                                        using S = std::decay_t<decltype(typed)>;
                                        if constexpr (std::is_same_v<S, DialogueLineSegment>) {
                                            validate_meta(block.window, typed.window,
                                                          segment_path + "/meta");
                                            if (typed.speaker)
                                                require(m_characters, *typed.speaker, "character",
                                                        segment_path + "/speaker");
                                            validate_text(typed.text, segment_path + "/text");
                                            validate_line_cue_placements(typed, segment_path);
                                            for (std::size_t cue_index = 0;
                                                 cue_index < typed.cues.size(); ++cue_index) {
                                                const auto cue_path = segment_path + "/cues/" +
                                                                      std::to_string(cue_index);
                                                std::visit(
                                                    [&](const auto& cue) {
                                                        if (!cue_ids.insert(cue.id).second)
                                                            error("compiled_project.duplicate_"
                                                                  "nested_id",
                                                                  "Duplicate Dialogue cue ID.",
                                                                  cue_path + "/id");
                                                        using C = std::decay_t<decltype(cue)>;
                                                        if constexpr (std::is_same_v<
                                                                          C, DialogueStageCue>) {
                                                            const auto& mutation = cue.mutation;
                                                            if (!stage_slots.contains(
                                                                    mutation.slot_id))
                                                                error(
                                                                    "compiled_project.unresolved_"
                                                                    "nested_reference",
                                                                    "Dialogue Stage cue references "
                                                                    "a missing Slot.",
                                                                    cue_path + "/mutation/slotId");
                                                            if (mutation.character)
                                                                require(m_characters,
                                                                        *mutation.character,
                                                                        "character",
                                                                        cue_path +
                                                                            "/mutation/character");
                                                            if (mutation.expression_weight &&
                                                                !valid_expression_weight(
                                                                    *mutation.expression_weight))
                                                                error("compiled_project.invalid_"
                                                                      "dialogue_presentation",
                                                                      "Dialogue Stage Expression "
                                                                      "weight must be from zero to "
                                                                      "one.",
                                                                      cue_path +
                                                                          "/mutation/weight");
                                                            if (mutation.scale &&
                                                                *mutation.scale <= 0.0)
                                                                error(
                                                                    "compiled_project.invalid_"
                                                                    "dialogue_presentation",
                                                                    "Dialogue Stage scale must be "
                                                                    "positive.",
                                                                    cue_path + "/mutation/scale");
                                                        } else if constexpr (
                                                            std::is_same_v<C, DialogueMediaCue>) {
                                                            const auto& mutation = cue.mutation;
                                                            if (!media_slots.contains(
                                                                    mutation.slot_id))
                                                                error(
                                                                    "compiled_project.unresolved_"
                                                                    "nested_reference",
                                                                    "Dialogue Media cue references "
                                                                    "a missing Slot.",
                                                                    cue_path + "/mutation/slotId");
                                                            if (mutation.content)
                                                                validate_media(
                                                                    *mutation.content,
                                                                    cue_path + "/mutation/content");
                                                        } else if constexpr (
                                                            std::is_same_v<C, DialogueGestureCue>) {
                                                            if (!stage_slots.contains(cue.slot_id))
                                                                error("compiled_project.unresolved_"
                                                                      "nested_reference",
                                                                      "Dialogue Gesture cue "
                                                                      "references "
                                                                      "a missing Stage Slot.",
                                                                      cue_path + "/slotId");
                                                        } else if constexpr (
                                                            std::is_same_v<C, DialogueVoiceCue> ||
                                                            std::is_same_v<
                                                                C, DialogueSoundEffectCue>) {
                                                            require(m_assets, cue.asset, "asset",
                                                                    cue_path + "/asset");
                                                            const auto asset =
                                                                m_assets.find(cue.asset);
                                                            if (asset != m_assets.end() &&
                                                                m_input.assets[asset->second]
                                                                        .kind != AssetKind::Audio)
                                                                error("compiled_project.invalid_"
                                                                      "asset_kind",
                                                                      "Dialogue audio cues require "
                                                                      "an audio Asset.",
                                                                      cue_path + "/asset");
                                                            if (!std::isfinite(cue.gain) ||
                                                                cue.gain < 0.0 || cue.gain > 1.0 ||
                                                                !std::isfinite(cue.pan) ||
                                                                cue.pan < -1.0 || cue.pan > 1.0)
                                                                error(
                                                                    "compiled_project.invalid_"
                                                                    "dialogue_audio",
                                                                    "Dialogue audio cue mix values "
                                                                    "are invalid.",
                                                                    cue_path);
                                                            if (cue.spatial_binding) {
                                                                constexpr auto purpose =
                                                                    std::is_same_v<C,
                                                                                   DialogueVoiceCue>
                                                                        ? AudioPurpose::Voice
                                                                        : AudioPurpose::SoundEffect;
                                                                const auto binding_path =
                                                                    cue_path + "/spatialBinding";
                                                                validate_audio_spatial_binding(
                                                                    *cue.spatial_binding, purpose,
                                                                    cue.pan, binding_path);
                                                                const auto* actor = std::get_if<
                                                                    CharacterPresentationAudioSpatialBinding>(
                                                                    &cue.spatial_binding->target);
                                                                const auto* slot =
                                                                    actor ? std::get_if<
                                                                                DialogueSlotActor>(
                                                                                &actor->actor)
                                                                          : nullptr;
                                                                if (slot && !stage_slots.contains(
                                                                                slot->slot))
                                                                    error("compiled_project."
                                                                          "unresolved_nested_"
                                                                          "reference",
                                                                          "Audio Spatial Binding "
                                                                          "references a missing "
                                                                          "Dialogue Stage Slot.",
                                                                          binding_path +
                                                                              "/actor/slotId");
                                                            }
                                                            if constexpr (std::is_same_v<
                                                                              C,
                                                                              DialogueVoiceCue>) {
                                                                if (cue.start_ms &&
                                                                    *cue.start_ms >
                                                                        max_audio_time_ms)
                                                                    error("compiled_project."
                                                                          "invalid_dialogue_audio",
                                                                          "Dialogue Voice startMs "
                                                                          "must be a safe integer.",
                                                                          cue_path + "/startMs");
                                                            }
                                                            if constexpr (
                                                                std::is_same_v<
                                                                    C, DialogueSoundEffectCue>) {
                                                                if ((cue.wait_for_completion ||
                                                                     cue.synchronized ||
                                                                     cue.skip_behavior ==
                                                                         AudioSkipBehavior::Play) &&
                                                                    cue.causality !=
                                                                        AudioCausality::Causal)
                                                                    error(
                                                                        "compiled_project.invalid_"
                                                                        "audio_causality",
                                                                        "Awaited, synchronized, "
                                                                        "and "
                                                                        "play-on-skip Dialogue SFX "
                                                                        "must "
                                                                        "be causal.",
                                                                        cue_path + "/causality");
                                                            }
                                                        } else if constexpr (
                                                            std::is_same_v<
                                                                C, DialogueAudioFilterCue>) {
                                                            validate_audio_filter(cue.filter,
                                                                                  cue_path);
                                                        } else if constexpr (
                                                            std::is_same_v<
                                                                C, DialogueStageTransformCue>) {
                                                            validate_stage_transform_cue(
                                                                nullptr, cue.command, cue_path);
                                                        } else if constexpr (
                                                            std::is_same_v<
                                                                C, DialogueStageCameraCue>) {
                                                            validate_stage_camera_cue(
                                                                nullptr, cue.command, cue_path);
                                                        } else if constexpr (
                                                            std::is_same_v<C, DialogueCameraCue>) {
                                                            std::visit(
                                                                [&](const auto& emphasis) {
                                                                    if (emphasis.duration_ms == 0)
                                                                        error("compiled_project."
                                                                              "invalid_"
                                                                              "dialogue_camera",
                                                                              "Dialogue camera "
                                                                              "emphasis "
                                                                              "duration must be "
                                                                              "positive.",
                                                                              cue_path +
                                                                                  "/emphasis/"
                                                                                  "durationMs");
                                                                    using E = std::decay_t<
                                                                        decltype(emphasis)>;
                                                                    if constexpr (
                                                                        std::is_same_v<
                                                                            E,
                                                                            DialogueCameraShakeEmphasis>) {
                                                                        if (!std::isfinite(
                                                                                emphasis
                                                                                    .frequency_hz) ||
                                                                            emphasis.frequency_hz <=
                                                                                0.0)
                                                                            error(
                                                                                "compiled_project."
                                                                                "invalid_"
                                                                                "dialogue_camera",
                                                                                "Dialogue camera "
                                                                                "shake "
                                                                                "frequency must be "
                                                                                "positive.",
                                                                                cue_path +
                                                                                    "/emphasis/"
                                                                                    "frequencyHz");
                                                                    } else if constexpr (
                                                                        std::is_same_v<
                                                                            E,
                                                                            DialogueCameraFlashEmphasis>) {
                                                                        if (!std::isfinite(
                                                                                emphasis.opacity) ||
                                                                            emphasis.opacity <
                                                                                0.0 ||
                                                                            emphasis.opacity >
                                                                                1.0 ||
                                                                            emphasis.color.empty())
                                                                            error(
                                                                                "compiled_project."
                                                                                "invalid_"
                                                                                "dialogue_camera",
                                                                                "Dialogue camera "
                                                                                "flash "
                                                                                "requires a color "
                                                                                "and "
                                                                                "opacity in [0,1].",
                                                                                cue_path +
                                                                                    "/emphasis");
                                                                    }
                                                                },
                                                                cue.emphasis);
                                                        }
                                                    },
                                                    typed.cues[cue_index]);
                                            }
                                            validate_gameplay_commands(typed.effects,
                                                                       segment_path + "/effects");
                                        } else if constexpr (std::is_same_v<
                                                                 S, DialogueCallSceneSegment>) {
                                            validate_dialogue_scene_call(typed, segment_path);
                                        }
                                    },
                                    block.segments[segment]);
                        } else if constexpr (std::is_same_v<T, DialogueChoiceBlock>) {
                            if (value.include_choices_in_window)
                                validate_meta(block.window, {}, block_path + "/meta");
                        } else if constexpr (std::is_same_v<T, DialogueRedirectBlock>) {
                            if (!blocks.contains(block.target_block_id))
                                error("compiled_project.unresolved_nested_reference",
                                      "Dialogue redirect target is missing.",
                                      block_path + "/targetBlockId");
                        }
                    },
                    value.program.blocks[block_index]);
            }
            for (const auto& candidate : value.program.blocks) {
                const auto* redirect = std::get_if<DialogueRedirectBlock>(&candidate);
                if (!redirect)
                    continue;
                std::unordered_set<DialogueBlockId> visited;
                const DialogueRedirectBlock* current = redirect;
                while (current) {
                    if (!visited.insert(current->id).second) {
                        error("compiled_project.invalid_dialogue_graph",
                              "Dialogue contains a redirect-only cycle.", path + "/program/blocks");
                        break;
                    }
                    const auto target = blocks.find(current->target_block_id);
                    current = target == blocks.end() ? nullptr
                                                     : std::get_if<DialogueRedirectBlock>(
                                                           &value.program.blocks[target->second]);
                }
            }
            std::unordered_map<DialogueBlockId, std::size_t> next_counts;
            for (std::size_t edge_index = 0; edge_index < value.program.edges.size();
                 ++edge_index) {
                const auto edge_path = path + "/program/edges/" + std::to_string(edge_index);
                std::visit(
                    [&](const auto& edge) {
                        if (!blocks.contains(edge.from_block_id))
                            error("compiled_project.unresolved_nested_reference",
                                  "Dialogue edge source is missing.", edge_path + "/fromBlockId");
                        if (!blocks.contains(edge.to_block_id))
                            error("compiled_project.unresolved_nested_reference",
                                  "Dialogue edge target is missing.", edge_path + "/toBlockId");
                        using T = std::decay_t<decltype(edge)>;
                        if constexpr (std::is_same_v<T, DialogueNextEdge>) {
                            ++next_counts[edge.from_block_id];
                            const auto source = blocks.find(edge.from_block_id);
                            if (source != blocks.end() &&
                                !std::holds_alternative<DialogueSequenceBlock>(
                                    value.program.blocks[source->second]))
                                error("compiled_project.invalid_dialogue_graph",
                                      "Next edges must originate from Sequence blocks.", edge_path);
                        } else {
                            const auto source = blocks.find(edge.from_block_id);
                            if (source != blocks.end() &&
                                !std::holds_alternative<DialogueChoiceBlock>(
                                    value.program.blocks[source->second]))
                                error("compiled_project.invalid_dialogue_graph",
                                      "Choice edges must originate from Choice blocks.", edge_path);
                            if (edge.condition)
                                validate_condition(*edge.condition, edge_path + "/condition");
                            validate_gameplay_commands(edge.effects, edge_path + "/effects");
                            validate_text(edge.label, edge_path + "/label");
                        }
                    },
                    value.program.edges[edge_index]);
            }
            for (const auto& [block, count] : next_counts)
                if (count > 1)
                    error("compiled_project.invalid_dialogue_graph",
                          "A Sequence block may have at most one Next edge.",
                          path + "/program/blocks/" + block.text());
            validate_flow_target(value.completion, path + "/completion");
            validate_dialogue_interrupts(value, path);
        }
    }

    void validate_interrupt_source(const DialogueInterruptDefinition& interrupt,
                                   const DialogueInterruptSource& source, const std::string& path)
    {
        if (const auto* action = std::get_if<DialogueInterruptInputActionSource>(&source)) {
            if (!m_input.input_actions.contains(action->action))
                error("compiled_project.unresolved_reference",
                      "Line Interrupt names an undeclared Input Action '" + action->action + "'.",
                      path + "/action");
        }
        const auto* connected = std::get_if<DialogueInterruptLayoutSignalSource>(&source);
        if (connected == nullptr) {
            if (!interrupt.payload.empty())
                error("compiled_project.interrupt_source_payload_unavailable",
                      "Only a Layout Signal can supply a Line Interrupt payload.", path);
            return;
        }
        require(m_layouts, connected->layout, "layout", path + "/layout");
        const auto layout = std::ranges::find_if(m_input.layouts, [&](const auto& candidate) {
            return candidate.id == connected->layout;
        });
        if (layout == m_input.layouts.end())
            return;
        const auto signal = std::ranges::find(layout->contract.signals, connected->signal,
                                              &LayoutSignalDefinition::id);
        if (signal == layout->contract.signals.end()) {
            error("compiled_project.unresolved_nested_reference",
                  "Line Interrupt names an undeclared Layout Signal.", path + "/signalId");
            return;
        }
        for (const auto& field : interrupt.payload) {
            const auto declared =
                std::ranges::find_if(signal->fields, [&](const LayoutSignalFieldDefinition& item) {
                    return item.id.text() == field.id.text();
                });
            const bool compatible =
                declared != signal->fields.end() && declared->required &&
                !declared->shape.nullable && [&] {
                    switch (field.type) {
                    case DialogueInterruptValueType::Boolean:
                        return declared->shape.type == LayoutContractValueType::Boolean;
                    case DialogueInterruptValueType::Integer:
                        return declared->shape.type == LayoutContractValueType::Integer;
                    case DialogueInterruptValueType::Number:
                        return declared->shape.type == LayoutContractValueType::Integer ||
                               declared->shape.type == LayoutContractValueType::Number;
                    case DialogueInterruptValueType::String:
                    case DialogueInterruptValueType::InteractableInstance:
                        return declared->shape.type == LayoutContractValueType::String;
                    }
                    return false;
                }();
            if (!compatible)
                error("compiled_project.interrupt_source_payload_mismatch",
                      "Layout Signal does not supply required payload field '" + field.id.text() +
                          "' with a compatible type.",
                      path + "/signalId");
        }
    }

    void validate_dialogue_interrupts(const DialogueDefinition& dialogue, const std::string& path)
    {
        std::unordered_set<DialogueBlockId> blocks;
        for (const auto& block : dialogue.program.blocks)
            std::visit([&](const auto& value) { blocks.insert(value.id); }, block);

        std::unordered_set<DialogueInterruptRouteId> route_ids;
        const auto validate_routes = [&](const DialogueInterruptDefinition& interrupt,
                                         const std::vector<DialogueInterruptRoute>& routes,
                                         const std::string& routes_path) {
            m_interrupt_payload = &interrupt.payload;
            for (std::size_t index = 0; index < routes.size(); ++index) {
                const auto& route = routes[index];
                const auto route_path = routes_path + "/" + std::to_string(index);
                if (!route_ids.insert(route.id).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Line Interrupt route ID in this Dialogue.",
                          route_path + "/id");
                if (route.condition)
                    validate_condition(*route.condition, route_path + "/condition");
                validate_gameplay_commands(route.effects, route_path + "/effects");
                const auto* handoff = std::get_if<DialogueInterruptHandoffTarget>(&route.target);
                const auto& target =
                    handoff ? handoff->resume_block
                            : std::get<DialogueInterruptBlockTarget>(route.target).block;
                if (!blocks.contains(target))
                    error("compiled_project.unresolved_nested_reference",
                          "Line Interrupt target block is missing.",
                          route_path + (handoff ? "/target/resumeBlockId" : "/target/blockId"));
                if (handoff && handoff->payload)
                    if (const auto* operand =
                            std::get_if<InterruptPayloadOperand>(&*handoff->payload))
                        interrupt_field(operand->field, route_path + "/target/payload");
            }
            m_interrupt_payload = nullptr;
        };

        std::unordered_set<DialogueInterruptId> interrupt_ids;
        for (std::size_t index = 0; index < dialogue.interrupts.size(); ++index) {
            const auto& interrupt = dialogue.interrupts[index];
            const auto item_path = path + "/interrupts/" + std::to_string(index);
            if (!interrupt_ids.insert(interrupt.id).second)
                error("compiled_project.duplicate_nested_id", "Duplicate Line Interrupt ID.",
                      item_path + "/id");
            if (interrupt.label)
                validate_text(*interrupt.label, item_path + "/label");
            if (interrupt.icon)
                require(m_assets, *interrupt.icon, "asset", item_path + "/icon");
            std::unordered_set<DialogueInterruptFieldId> fields;
            for (std::size_t field = 0; field < interrupt.payload.size(); ++field)
                if (!fields.insert(interrupt.payload[field].id).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Line Interrupt payload field.",
                          item_path + "/payload/" + std::to_string(field) + "/id");
            for (std::size_t source = 0; source < interrupt.sources.size(); ++source)
                validate_interrupt_source(interrupt, interrupt.sources[source],
                                          item_path + "/sources/" + std::to_string(source));
            validate_routes(interrupt, interrupt.routes, item_path + "/routes");
        }

        const auto validate_overrides = [&](const std::vector<DialogueInterruptOverride>& overrides,
                                            const std::string& overrides_path) {
            std::unordered_set<DialogueInterruptId> seen;
            for (std::size_t index = 0; index < overrides.size(); ++index) {
                const auto& item = overrides[index];
                const auto item_path = overrides_path + "/" + std::to_string(index);
                if (!seen.insert(item.interrupt).second)
                    error("compiled_project.duplicate_nested_id",
                          "Duplicate Line Interrupt override.", item_path + "/interruptId");
                if (item.disabled && !item.routes.empty())
                    error("compiled_project.invalid_interrupt_override",
                          "A disabled Line Interrupt cannot declare routes.",
                          item_path + "/routes");
                if (const auto* interrupt = find_dialogue_interrupt(dialogue, item.interrupt))
                    validate_routes(*interrupt, item.routes, item_path + "/routes");
                else
                    error("compiled_project.unresolved_nested_reference",
                          "Line Interrupt override names an undeclared interrupt.",
                          item_path + "/interruptId");
            }
        };
        for (std::size_t index = 0; index < dialogue.program.blocks.size(); ++index) {
            const auto* sequence =
                std::get_if<DialogueSequenceBlock>(&dialogue.program.blocks[index]);
            if (sequence == nullptr)
                continue;
            const auto block_path = path + "/program/blocks/" + std::to_string(index);
            validate_overrides(sequence->interrupts, block_path + "/interrupts");
            for (std::size_t segment = 0; segment < sequence->segments.size(); ++segment) {
                const auto segment_path = block_path + "/segments/" + std::to_string(segment);
                const auto* line = std::get_if<DialogueLineSegment>(&sequence->segments[segment]);
                if (line)
                    validate_overrides(line->interrupts, segment_path + "/interrupts");
                else if (sequence->statement_navigation)
                    error("compiled_project.invalid_statement_navigation",
                          "A Sequence with Statement Navigation may contain only Lines.",
                          segment_path);
            }
        }
        validate_interrupt_returns(dialogue, path);
    }

    // Reports a return that no path can reach with an Interrupt Continuation. Every block is a
    // possible entry because a Scene may start a Dialogue at any block.
    void validate_interrupt_returns(const DialogueDefinition& dialogue, const std::string& path)
    {
        std::unordered_map<DialogueBlockId, std::size_t> indices;
        for (std::size_t index = 0; index < dialogue.program.blocks.size(); ++index)
            std::visit([&](const auto& block) { indices.emplace(block.id, index); },
                       dialogue.program.blocks[index]);
        // Bit N means that the block can start with N continuations.
        using Depths = std::uint32_t;
        std::vector<Depths> depths(dialogue.program.blocks.size(), 1);
        bool changed = true;
        const auto reach = [&](const DialogueBlockId& target, Depths incoming) {
            const auto found = indices.find(target);
            if (found == indices.end() ||
                (depths[found->second] | incoming) == depths[found->second])
                return;
            depths[found->second] |= incoming;
            changed = true;
        };
        const auto discard = [](Depths incoming, InterruptContinuationPolicy policy) -> Depths {
            if (policy == InterruptContinuationPolicy::DiscardAll)
                return incoming ? 1 : 0;
            if (policy == InterruptContinuationPolicy::DiscardCurrent)
                return (incoming >> 1) | (incoming & 1);
            return incoming;
        };
        while (changed) {
            changed = false;
            for (std::size_t index = 0; index < dialogue.program.blocks.size(); ++index) {
                const auto incoming = depths[index];
                const auto& block = dialogue.program.blocks[index];
                if (const auto* redirect = std::get_if<DialogueRedirectBlock>(&block))
                    reach(redirect->target_block_id,
                          discard(incoming, redirect->interrupt_continuations));
                const auto* sequence = std::get_if<DialogueSequenceBlock>(&block);
                if (sequence == nullptr)
                    continue;
                for (const auto& segment : sequence->segments) {
                    const auto* line = std::get_if<DialogueLineSegment>(&segment);
                    if (line == nullptr)
                        continue;
                    for (const auto& interrupt : dialogue.interrupts)
                        for (const auto* route :
                             effective_interrupt_routes(interrupt, *sequence, *line)) {
                            const auto* handoff =
                                std::get_if<DialogueInterruptHandoffTarget>(&route->target);
                            constexpr Depths mask =
                                (Depths{1} << (max_interrupt_continuations + 1)) - 1;
                            reach(handoff
                                      ? handoff->resume_block
                                      : std::get<DialogueInterruptBlockTarget>(route->target).block,
                                  route->returnable ? (incoming << 1) & mask : incoming);
                        }
                }
            }
            for (const auto& edge : dialogue.program.edges)
                std::visit(
                    [&](const auto& value) {
                        const auto source = indices.find(value.from_block_id);
                        if (source != indices.end())
                            reach(value.to_block_id,
                                  discard(depths[source->second], value.interrupt_continuations));
                    },
                    edge);
        }
        for (std::size_t index = 0; index < dialogue.program.blocks.size(); ++index) {
            const auto* sequence =
                std::get_if<DialogueSequenceBlock>(&dialogue.program.blocks[index]);
            if (sequence == nullptr || (depths[index] & ~Depths{1}) != 0)
                continue;
            for (std::size_t segment = 0; segment < sequence->segments.size(); ++segment)
                if (std::holds_alternative<DialogueReturnFromInterruptSegment>(
                        sequence->segments[segment]))
                    error("compiled_project.interrupt_return_unreachable",
                          "No Line Interrupt route can reach this return with a continuation.",
                          path + "/program/blocks/" + std::to_string(index) + "/segments/" +
                              std::to_string(segment));
        }
    }

    void validate_maps()
    {
        for (std::size_t map_index = 0; map_index < m_input.maps.size(); ++map_index) {
            const auto& value = m_input.maps[map_index];
            const auto path = item("/definitions/maps", map_index);
            std::unordered_map<MapLocationId, const MapLocation*> locations;
            std::unordered_map<RoomId, const MapLocation*> locations_by_room;
            for (std::size_t location_index = 0; location_index < value.locations.size();
                 ++location_index) {
                const auto& location = value.locations[location_index];
                const auto location_path = path + "/locations/" + std::to_string(location_index);
                locations.emplace(location.id, &location);
                require(m_rooms, location.room, "room", location_path + "/room");
                if (!locations_by_room.emplace(location.room, &location).second)
                    error("compiled_project.duplicate_map_room",
                          "A Room may have only one Map Location in a Map.",
                          location_path + "/room");
                if (location.label)
                    validate_text(*location.label, location_path + "/label");
                if (location.icon)
                    require(m_assets, *location.icon, "asset", location_path + "/icon");
                validate_condition(location.visibility, location_path + "/visibility");
            }
            for (std::size_t connection_index = 0; connection_index < value.connections.size();
                 ++connection_index) {
                const auto& connection = value.connections[connection_index];
                const auto connection_path =
                    path + "/connections/" + std::to_string(connection_index);
                const auto source = locations.find(connection.source_location_id);
                const auto target = locations.find(connection.target_location_id);
                if (source == locations.end())
                    error("compiled_project.unresolved_nested_reference",
                          "Map source location is missing.", connection_path + "/sourceLocationId");
                if (target == locations.end())
                    error("compiled_project.unresolved_nested_reference",
                          "Map target location is missing.", connection_path + "/targetLocationId");
                if (connection.exits.empty() || connection.exits.size() > 2) {
                    error("compiled_project.invalid_map_connection",
                          "Map Connection must reference one directed Exit or one reciprocal pair.",
                          connection_path + "/exits");
                    continue;
                }
                std::vector<const RoomExit*> linked_exits;
                linked_exits.reserve(connection.exits.size());
                for (std::size_t exit_index = 0; exit_index < connection.exits.size();
                     ++exit_index) {
                    const auto& reference = connection.exits[exit_index];
                    const auto exit_path = connection_path + "/exits/" + std::to_string(exit_index);
                    require(m_rooms, reference.room, "room", exit_path + "/room");
                    const auto* linked_exit = exit(reference);
                    if (!linked_exit)
                        error("compiled_project.unresolved_nested_reference",
                              "Map Connection Exit is missing from its Room.",
                              exit_path + "/exitId");
                    linked_exits.push_back(linked_exit);
                }
                if (!linked_exits.empty() && linked_exits.front() != nullptr) {
                    if (source != locations.end() &&
                        source->second->room != connection.exits.front().room)
                        error("compiled_project.inconsistent_map_topology",
                              "Map Connection source must be derived from its first Exit Room.",
                              connection_path + "/sourceLocationId");
                    if (target != locations.end() &&
                        target->second->room != linked_exits.front()->target)
                        error("compiled_project.inconsistent_map_topology",
                              "Map Connection target must be derived from its first Exit target "
                              "Room.",
                              connection_path + "/targetLocationId");
                }
                if (connection.exits.size() == 2 && linked_exits.size() == 2 &&
                    linked_exits[0] != nullptr && linked_exits[1] != nullptr &&
                    (connection.exits[1].room != linked_exits[0]->target ||
                     connection.exits[0].room != linked_exits[1]->target ||
                     connection.exits[0].room == connection.exits[1].room))
                    error("compiled_project.invalid_map_connection",
                          "Two-Exit Map Connections must be an explicit reciprocal pair.",
                          connection_path + "/exits");
                if (connection.label)
                    validate_text(*connection.label, connection_path + "/label");
                if (connection.icon)
                    require(m_assets, *connection.icon, "asset", connection_path + "/icon");
                validate_condition(connection.visibility, connection_path + "/visibility");
            }
            if (value.presentation.background)
                require(m_assets, *value.presentation.background, "asset",
                        path + "/presentation/background");
            if (value.presentation.layout)
                require(m_layouts, *value.presentation.layout, "layout",
                        path + "/presentation/layout");
            if (value.presentation.title)
                validate_text(*value.presentation.title, path + "/presentation/title");
        }
    }

    void validate_direct_entrypoint()
    {
        std::visit(
            [&](const auto& entrypoint) {
                using T = std::decay_t<decltype(entrypoint)>;
                if constexpr (std::is_same_v<T, SceneId>) {
                    const auto found = m_scenes.find(entrypoint);
                    if (found != m_scenes.end()) {
                        const auto& scene = m_input.scenes[found->second];
                        const auto& terminal = scene.terminal;
                        for (const auto& input : scene.inputs) {
                            if (!input.nullable && !input.default_value)
                                error("compiled_project.invalid_entrypoint_scene_input",
                                      "A direct Scene entrypoint input must be nullable or declare "
                                      "a default value.",
                                      "/entrypoint");
                        }
                        if (std::holds_alternative<ReturnSceneTerminal>(terminal))
                            error("compiled_project.invalid_entrypoint_terminal",
                                  "A direct Scene entrypoint cannot Return.", "/entrypoint");
                        if (std::holds_alternative<ReleaseToExplorationSceneTerminal>(terminal))
                            error("compiled_project.invalid_entrypoint_terminal",
                                  "A direct Scene entrypoint cannot Release to Exploration before "
                                  "a Current Room exists.",
                                  "/entrypoint");
                    }
                } else if constexpr (std::is_same_v<T, DialogueId>) {
                    const auto found = m_dialogues.find(entrypoint);
                    if (found != m_dialogues.end() &&
                        std::holds_alternative<ReturnFlow>(
                            m_input.dialogues[found->second].completion))
                        error("compiled_project.invalid_entrypoint_continuation",
                              "A direct Dialogue entrypoint cannot return.", "/entrypoint");
                }
            },
            m_input.entrypoint);
    }

    const CompiledProjectInput& m_input;
    Diagnostics m_diagnostics;
    // Payload declaration in scope while a Line Interrupt route is validated.
    const std::vector<DialogueInterruptPayloadField>* m_interrupt_payload = nullptr;
    std::unordered_set<MessageId> m_message_ids;
    std::unordered_set<MessageId> m_validated_active_text_messages;
    std::unordered_set<MessageId> m_validated_static_text_messages;
    std::set<AssetId> m_literal_text_icons;
#define MAP(member, id_type) std::unordered_map<id_type, std::size_t> m_##member
    MAP(properties, PropertyId);
    MAP(traits, TraitId);
    MAP(assets, AssetId);
    MAP(animations, AnimationId);
    MAP(layouts, LayoutId);
    MAP(material_interfaces, MaterialId);
    MAP(scripts, ScriptId);
    MAP(characters, CharacterId);
    MAP(rooms, RoomId);
    MAP(interactables, InteractableDefinitionId);
    MAP(interactable_instances, InteractableInstanceId);
    MAP(verbs, VerbId);
    MAP(interactions, InteractionId);
    MAP(scenes, SceneId);
    MAP(dialogues, DialogueId);
    MAP(maps, MapId);
#undef MAP
};

} // namespace

std::vector<std::string> message_selector_contract(const LocalizationEntry& entry)
{
    std::vector<std::string> result;
    if (!entry.pattern)
        return result;
    for (const auto& node : entry.pattern->nodes) {
        if (node.kind == MessagePatternNodeKind::Text)
            continue;
        std::string signature = node.kind == MessagePatternNodeKind::Plural ? "plural:" : "select:";
        signature += node.argument;
        if (node.kind == MessagePatternNodeKind::Select) {
            std::vector<std::string_view> keys;
            keys.reserve(node.cases.size());
            for (const auto& message_case : node.cases)
                keys.push_back(message_case.key);
            std::sort(keys.begin(), keys.end());
            for (const auto key : keys) {
                signature.push_back(':');
                signature.append(key);
            }
        }
        result.push_back(std::move(signature));
    }
    std::sort(result.begin(), result.end());
    return result;
}

Diagnostics validate_semantics(const CompiledProjectInput& input,
                               std::set<MessageId>* active_text_messages,
                               std::set<AssetId>* literal_text_icons)
{
    return Validator(input).run(active_text_messages, literal_text_icons);
}

} // namespace noveltea::core::compiled::detail
