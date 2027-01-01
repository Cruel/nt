#include "ui/rmlui/runtime_ui_data_model.hpp"

#include "ui/rmlui/runtime_ui_action_gateway.hpp"
#include "ui/rmlui/rmlui_custom_components.hpp"
#include "ui/rmlui/runtime_license_catalog.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"

#include <noveltea/active_text.hpp>

#include <RmlUi/Core.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace noveltea::ui::rmlui {
namespace {

std::string actor_instance_text(const core::ActorPresentationKey& key)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, core::CharacterActorKey>)
                return value.character.text();
            else if constexpr (std::is_same_v<T, core::RoomCastActorKey>)
                return value.entry.text();
            else if constexpr (std::is_same_v<T, core::SceneActorKey>)
                return value.slot.text();
            else
                return value.instance.text();
        },
        key);
}

std::pair<std::string_view, std::string_view>
direction_presentation(core::compiled::RoomExitDirection direction)
{
    using Direction = core::compiled::RoomExitDirection;
    switch (direction) {
    case Direction::Northwest:
        return {"northwest", "NW"};
    case Direction::North:
        return {"north", "N"};
    case Direction::Northeast:
        return {"northeast", "NE"};
    case Direction::West:
        return {"west", "W"};
    case Direction::Custom:
        return {"custom", "GO"};
    case Direction::East:
        return {"east", "E"};
    case Direction::Southwest:
        return {"southwest", "SW"};
    case Direction::South:
        return {"south", "S"};
    case Direction::Southeast:
        return {"southeast", "SE"};
    }
    return {"custom", "GO"};
}

std::string shell_screen_name(core::RuntimeShellScreen screen)
{
    using Screen = core::RuntimeShellScreen;
    switch (screen) {
    case Screen::None:
        return "none";
    case Screen::Title:
        return "title";
    case Screen::Pause:
        return "pause";
    case Screen::Settings:
        return "settings";
    case Screen::Save:
        return "save";
    case Screen::Load:
        return "load";
    case Screen::TextLog:
        return "text-log";
    case Screen::Confirmation:
        return "confirmation";
    case Screen::Debug:
        return "debug";
    case Screen::Licenses:
        return "licenses";
    }
    return "none";
}

std::string text_log_kind(core::TextLogEntryKind kind)
{
    using Kind = core::TextLogEntryKind;
    switch (kind) {
    case Kind::Line:
        return "line";
    case Kind::Choice:
        return "choice";
    case Kind::Notification:
        return "notification";
    }
    return "notification";
}

std::string paragraph_rml(std::string_view text)
{
    if (text.empty())
        return {};

    std::ostringstream out;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = text.find('\n', start);
        const auto line = text.substr(start, end == std::string_view::npos ? std::string_view::npos
                                                                           : end - start);
        if (!line.empty())
            out << "<p>" << escape_rml(line) << "</p>";
        if (end == std::string_view::npos)
            break;
        start = end + 1;
    }
    return out.str();
}

std::string color_attr(const core::RichTextColor& color)
{
    std::ostringstream out;
    out << '#' << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(color.r)
        << std::setw(2) << static_cast<int>(color.g) << std::setw(2) << static_cast<int>(color.b)
        << std::setw(2) << static_cast<int>(color.a);
    return out.str();
}

std::string run_class(const core::RichTextRun& run)
{
    std::string classes = "nt-active-text__run";
    if ((run.style.font_style & core::FontBold) != 0)
        classes += " nt-active-text__run--bold";
    if ((run.style.font_style & core::FontItalic) != 0)
        classes += " nt-active-text__run--italic";
    if ((run.style.font_style & core::FontUnderlined) != 0)
        classes += " nt-active-text__run--underlined";
    if ((run.style.font_style & core::FontStrikeThrough) != 0)
        classes += " nt-active-text__run--strike";
    if (run.style.diff)
        classes += " nt-active-text__run--diff";
    if (!run.style.object_id.empty())
        classes += " nt-active-text__run--object";
    return classes;
}

std::string glyph_text_rml(std::string_view text)
{
    return text == " " ? "&#160;" : escape_rml(text);
}

core::RichTextColor static_color(const core::compiled::MaterialColorValue& color,
                                 double intensity = 1.0)
{
    const auto channel = [](double value) {
        return static_cast<std::uint8_t>(std::clamp(value, 0.0, 1.0) * 255.0 + 0.5);
    };
    return {channel(color.r), channel(color.g), channel(color.b), channel(color.a * intensity)};
}

std::string glyph_style_rml(const ActiveTextGlyph& glyph,
                            const core::compiled::ResolvedTypography* named)
{
    std::ostringstream style;
    if (glyph.style.explicit_color)
        style << "color: " << color_attr(glyph.style.color) << ";";
    if ((glyph.style.font_style & core::FontBold) != 0)
        style << "font-weight: bold;";
    if ((glyph.style.font_style & core::FontItalic) != 0)
        style << "font-style: italic;";
    if ((glyph.style.font_style & core::FontStrikeThrough) != 0)
        style << "text-decoration: line-through;";
    else if ((glyph.style.font_style & core::FontUnderlined) != 0)
        style << "text-decoration: underline;";
    if (named) {
        style << "line-height: " << named->line_height
              << ";letter-spacing: " << named->letter_spacing << "px;";
        std::vector<std::string> effects;
        if (named->outline && named->outline->size > 0.0) {
            std::ostringstream effect;
            effect << "outline(" << named->outline->size << "px "
                   << color_attr(static_color(named->outline->color)) << ")";
            effects.push_back(effect.str());
        }
        if (named->shadow) {
            std::ostringstream effect;
            const auto& shadow = *named->shadow;
            if (shadow.softness > 0.0)
                effect << "glow(0px " << shadow.softness << "px ";
            else
                effect << "shadow(";
            effect << shadow.offset.x << "px " << shadow.offset.y << "px "
                   << color_attr(static_color(shadow.color)) << ")";
            effects.push_back(effect.str());
        }
        if (named->glow && named->glow->radius > 0.0 && named->glow->intensity > 0.0) {
            std::ostringstream effect;
            effect << "glow(" << named->glow->radius << "px "
                   << color_attr(static_color(named->glow->color, named->glow->intensity)) << ")";
            effects.push_back(effect.str());
        }
        if (!effects.empty()) {
            style << "font-effect: ";
            for (std::size_t i = 0; i < effects.size(); ++i)
                style << (i == 0 ? "" : ", ") << effects[i];
            style << ";";
        }
    }
    return style.str();
}

std::string glyph_rml(const ActiveTextGlyph& glyph, const core::compiled::ResolvedTypography* named)
{
    core::RichTextRun class_source;
    class_source.style = glyph.style;

    std::ostringstream out;
    out << "<span class=\"nt-active-text__glyph " << run_class(class_source) << "\"";
    out << " style=\"" << glyph_style_rml(glyph, named) << "\"";
    out << " data-run-index=\"" << glyph.run_index << "\"";
    out << " data-glyph-index=\"" << glyph.glyph_index << "\"";
    if (glyph.alpha != 1.0f)
        out << " data-alpha=\"" << std::fixed << std::setprecision(3) << glyph.alpha << "\"";
    if (glyph.style.diff)
        out << " data-diff=\"true\"";
    out << " data-color=\"" << color_attr(glyph.style.color) << "\">";
    const bool both = (glyph.style.font_style & (core::FontUnderlined | core::FontStrikeThrough)) ==
                      (core::FontUnderlined | core::FontStrikeThrough);
    if (both)
        out << "<span style=\"text-decoration: underline;\">";
    out << glyph_text_rml(glyph.text);
    if (both)
        out << "</span>";
    out << "</span>";
    return out.str();
}

using HistoryIcons = std::map<core::AssetId, assets::TextureAssetRequest>;

std::string icon_em(float value)
{
    // Icon scales and uint32 image dimensions bound these positive values. Use
    // integer formatting to keep RCSS decimals independent of the host locale.
    constexpr std::uint64_t units = 1'000'000'000'000;
    const auto whole = static_cast<std::uint64_t>(value);
    const auto fraction = static_cast<std::uint64_t>(
        std::round((static_cast<double>(value) - static_cast<double>(whole)) * units));
    auto result = std::to_string(whole + fraction / units);
    if (fraction % units != 0) {
        auto digits = std::to_string(units + fraction % units).substr(1);
        while (digits.back() == '0')
            digits.pop_back();
        result += '.' + digits;
    }
    return result + "em";
}

std::string static_text_body_rml(core::TextMarkup markup, const std::string& text,
                                 const assets::AssetManager* asset_manager,
                                 const core::CompiledProject* project, std::string_view locale,
                                 HistoryIcons& icons, bool log_entry = false)
{
    if (markup != core::TextMarkup::ActiveText)
        return paragraph_rml(text);
    auto document = core::parse_rich_text(text);
    for (auto& run : document.runs) {
        if (asset_manager && !run.style.explicit_color)
            if (const auto* style = asset_manager->font_config().named_style(run.style.style_id)) {
                run.style.color = static_color(style->color);
                run.style.explicit_color = true;
            }
        run.style.object_id.clear();
        run.style.font_alias.clear();
        run.style.material_id.clear();
        run.style.material_attributes.clear();
        run.style.material_overrides.clear();
        run.style.explicit_size = false;
    }
    if (document.runs.empty())
        return paragraph_rml(document.plain_text);

    const auto frame =
        build_active_text_frame(document, ActiveTextOptions{.reveal_progress = 1.0f});
    std::ostringstream out;
    bool paragraph_open = false;
    const auto open_paragraph = [&]() {
        if (!paragraph_open) {
            out << "<p>";
            paragraph_open = true;
        }
    };
    const auto close_paragraph = [&]() {
        if (paragraph_open) {
            out << "</p>";
            paragraph_open = false;
        }
    };
    for (const auto& run_frame : frame.runs) {
        const auto& run = document.runs[run_frame.run_index];
        if (run.start_on_new_line)
            close_paragraph();
        if (run.icon) {
            const auto& icon = *run.icon;
            const auto source = resolve_text_icon(project, locale, icon.asset_id);
            if (!source)
                continue;
            icons.try_emplace(icon.asset_id, source->request);
            const auto* align = icon.align == "bottom"     ? "text-bottom"
                                : icon.align == "baseline" ? "baseline"
                                                           : "middle";
            open_paragraph();
            const bool inherit_color = icon.tint == "current" && !run.style.explicit_color;
            out << "<img data-nt-history-source=\"" << escape_rml(source->request.path) << '"';
            if (log_entry)
                out << " data-nt-history-log=\"true\"";
            else
                out << " src=\"" << escape_rml(source->request.path) << '"';
            if (inherit_color)
                out << " data-nt-history-current-color=\"true\"";
            out << " style=\"height: " << icon_em(icon.scale)
                << "; width: " << icon_em(icon.scale * source->dimensions.x / source->dimensions.y)
                << "; vertical-align: " << align << ';';
            if (!inherit_color)
                out << " image-color: " << color_attr(core::icon_tint(icon, run.style.color))
                    << ';';
            out << "\" />";
            continue;
        }
        for (const auto& glyph : run_frame.glyphs) {
            if (glyph.text == "\n")
                close_paragraph();
            else {
                open_paragraph();
                const auto* named =
                    asset_manager ? asset_manager->font_config().named_style(run.style.style_id)
                                  : nullptr;
                out << glyph_rml(glyph, named);
            }
        }
    }
    close_paragraph();
    const auto rich = out.str();
    return rich.empty() && std::ranges::none_of(
                               document.runs, [](const auto& run) { return run.icon.has_value(); })
               ? paragraph_rml(document.plain_text)
               : rich;
}

template<class Id>
bool id_matches_selected(const std::vector<core::compiled::InteractionSubject>& selected,
                         const Id& id)
{
    const core::compiled::InteractionSubject subject = [&]() -> core::compiled::InteractionSubject {
        if constexpr (std::is_same_v<Id, core::CharacterId>)
            return core::compiled::CharacterInteractionSubject{id};
        else
            return core::compiled::InteractableInteractionSubject{id};
    }();
    return std::find(selected.begin(), selected.end(), subject) != selected.end();
}

std::pair<std::string, std::string>
subject_identity(const core::compiled::InteractionSubject& value)
{
    return std::visit(
        [](const auto& subject) -> std::pair<std::string, std::string> {
            using Subject = std::decay_t<decltype(subject)>;
            if constexpr (std::is_same_v<Subject, core::compiled::CharacterInteractionSubject>)
                return {"character", subject.character.text()};
            else if constexpr (std::is_same_v<Subject,
                                              core::compiled::InteractableInteractionSubject>)
                return {"interactable", subject.interactable.text()};
            else
                return {"feature",
                        std::visit(
                            [](const auto& feature) {
                                using Feature = std::decay_t<decltype(feature)>;
                                if constexpr (std::is_same_v<Feature, core::RoomFeatureRef>)
                                    return std::string("room:") + feature.room.text() + "#" +
                                           feature.feature_id.text();
                                else
                                    return std::string("interactable:") +
                                           feature.interactable.text() + "#" +
                                           feature.feature_id.text();
                            },
                            subject.feature)};
        },
        value);
}

template<class T> T event_arg(const Rml::VariantList& arguments, std::size_t index, T fallback = {})
{
    return index < arguments.size() ? arguments[index].Get<T>() : std::move(fallback);
}

std::optional<core::TriggerContext> trigger_context_from_event(Rml::Event& event)
{
    auto* element = event.GetCurrentElement();
    auto* context = element ? element->GetContext() : nullptr;
    if (!context)
        return std::nullopt;
    const auto dimensions = context->GetDimensions();
    if (dimensions.x <= 0 || dimensions.y <= 0)
        return std::nullopt;

    core::TriggerContext result;
    const float mouse_x = event.GetParameter<float>("mouse_x", -1.0f);
    const float mouse_y = event.GetParameter<float>("mouse_y", -1.0f);
    if (std::isfinite(mouse_x) && std::isfinite(mouse_y) && mouse_x >= 0.0f && mouse_y >= 0.0f)
        result.pointer = core::TriggerPoint{mouse_x / dimensions.x, mouse_y / dimensions.y};

    const auto offset = element->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto size = element->GetBox().GetSize(Rml::BoxArea::Border);
    result.source_bounds = core::TriggerRect{offset.x / dimensions.x, offset.y / dimensions.y,
                                             size.x / dimensions.x, size.y / dimensions.y};
    return result;
}

std::uint64_t event_slot_number_arg(const Rml::VariantList& arguments, std::size_t index)
{
    constexpr auto invalid = std::numeric_limits<std::uint64_t>::max();
    if (index >= arguments.size())
        return invalid;

    const auto type = arguments[index].GetType();
    switch (type) {
    case Rml::Variant::BYTE:
    case Rml::Variant::CHAR:
    case Rml::Variant::FLOAT:
    case Rml::Variant::DOUBLE:
    case Rml::Variant::INT:
    case Rml::Variant::INT64:
    case Rml::Variant::UINT:
    case Rml::Variant::UINT64:
        break;
    default:
        return invalid;
    }

    double value = 0.0;
    if (!arguments[index].GetInto(value) || !std::isfinite(value) || value < 0.0 ||
        std::trunc(value) != value ||
        value > static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
        return invalid;
    return static_cast<std::uint64_t>(value);
}

struct ActivityBoundsProjection {
    bool available = false;
    double x = 0;
    double y = 0;
    double width = 1;
    double height = 1;
    bool get_available() { return available; }
    double get_x() { return x; }
    double get_y() { return y; }
    double get_width() { return width; }
    double get_height() { return height; }
    bool operator==(const ActivityBoundsProjection&) const = default;
};

struct ChoiceProjection {
    std::string id;
    std::string label;
    bool enabled = false;
    bool seen = false;
    std::optional<core::SeenContentId> seen_identity;
    std::string get_id() { return id; }
    std::string get_label() { return label; }
    bool get_enabled() { return enabled; }
    bool get_seen() { return seen; }
};

struct ActorProjection {
    std::string character_id;
    std::string instance_id;
    std::string pose_id;
    std::string expression_id;
    bool presentation_complete = false;
    std::string get_character_id() { return character_id; }
    std::string get_instance_id() { return instance_id; }
    std::string get_pose_id() { return pose_id; }
    std::string get_expression_id() { return expression_id; }
    bool get_presentation_complete() { return presentation_complete; }
};

struct ExitProjection {
    std::string id;
    std::string target_id;
    std::string direction;
    std::string label;
    bool enabled = false;
    std::string glyph;
    std::string get_id() { return id; }
    std::string get_target_id() { return target_id; }
    std::string get_direction() { return direction; }
    std::string get_label() { return label; }
    bool get_enabled() { return enabled; }
    std::string get_glyph() { return glyph; }
};

struct ObjectProjection {
    std::string subject_kind;
    std::string subject_id;
    std::string label;
    bool enabled = false;
    bool selected = false;
    std::string get_subject_kind() { return subject_kind; }
    std::string get_subject_id() { return subject_id; }
    std::string get_label() { return label; }
    bool get_enabled() { return enabled; }
    bool get_selected() { return selected; }
};

struct InventoryItemProjection {
    std::string id;
    std::string definition_id;
    std::string inventory_key;
    std::string display_name;
    std::uint64_t quantity = 1;
    bool stackable = false;
    bool has_stack_limit = false;
    std::uint64_t stack_limit = 0;
    bool has_sprite = false;
    std::string sprite_id;
    bool has_material = false;
    std::string material_id;
    bool enabled = false;
    bool visible = false;
    bool selected = false;
    std::string get_id() { return id; }
    std::string get_definition_id() { return definition_id; }
    std::string get_inventory_key() { return inventory_key; }
    std::string get_display_name() { return display_name; }
    std::uint64_t get_quantity() { return quantity; }
    bool get_stackable() { return stackable; }
    bool get_has_stack_limit() { return has_stack_limit; }
    std::uint64_t get_stack_limit() { return stack_limit; }
    bool get_has_sprite() { return has_sprite; }
    std::string get_sprite_id() { return sprite_id; }
    bool get_has_material() { return has_material; }
    std::string get_material_id() { return material_id; }
    bool get_enabled() { return enabled; }
    bool get_visible() { return visible; }
    bool get_selected() { return selected; }
};

struct ActionProjection {
    std::string verb_id;
    std::string slot_id;
    std::string label;
    std::vector<std::string> binding_order;
    std::int64_t rank = 0;
    bool primary = false;
    bool enabled = false;
    std::string get_verb_id() { return verb_id; }
    std::string get_slot_id() { return slot_id; }
    std::string get_label() { return label; }
    std::vector<std::string>& get_binding_order() { return binding_order; }
    std::int64_t get_rank() { return rank; }
    bool get_primary() { return primary; }
    bool get_enabled() { return enabled; }
};

struct TextLogEntryProjection {
    std::uint64_t sequence = 0;
    std::string kind;
    bool has_speaker = false;
    std::string speaker_id;
    std::string text;
    std::string body_rml;
    std::string occurrence_id;
    bool jumpable = false;
    std::uint64_t get_sequence() { return sequence; }
    std::string get_kind() { return kind; }
    bool get_has_speaker() { return has_speaker; }
    std::string get_speaker_id() { return speaker_id; }
    std::string get_text() { return text; }
    std::string get_body_rml() { return body_rml; }
    std::string get_occurrence_id() { return occurrence_id; }
    bool get_jumpable() { return jumpable; }
};

// RmlUi data variables resolve the recursive PersistableValue at access time.
// The registered root is always an object; child definitions carry their actual type.
class DialogueMetaDefinition final : public Rml::VariableDefinition {
public:
    explicit DialogueMetaDefinition(Rml::DataVariableType type) : Rml::VariableDefinition(type) {}

    bool Get(void* ptr, Rml::Variant& variant) override
    {
        return std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, core::PersistableValue::Object> ||
                              std::is_same_v<T, core::PersistableValue::Array>)
                    return false;
                else if constexpr (std::is_same_v<T, std::monostate>) {
                    variant = Rml::Variant{};
                    return true;
                } else {
                    variant = value;
                    return true;
                }
            },
            static_cast<core::PersistableValue*>(ptr)->value);
    }

    int Size(void* ptr) override
    {
        const auto& value = static_cast<core::PersistableValue*>(ptr)->value;
        const auto* array = std::get_if<core::PersistableValue::Array>(&value);
        return array ? static_cast<int>(array->size()) : 0;
    }

    Rml::DataVariable Child(void* ptr, const Rml::DataAddressEntry& address) override
    {
        auto& value = static_cast<core::PersistableValue*>(ptr)->value;
        if (auto* object = std::get_if<core::PersistableValue::Object>(&value)) {
            if (address.index >= 0)
                return {};
            auto found = std::ranges::find(*object, address.name,
                                           &core::PersistableValue::Object::value_type::first);
            return found == object->end() ? Rml::DataVariable{} : child_variable(found->second);
        }
        if (auto* array = std::get_if<core::PersistableValue::Array>(&value)) {
            if (address.name == "size")
                return Rml::MakeLiteralIntVariable(static_cast<int>(array->size()));
            if (address.index >= 0 && static_cast<std::size_t>(address.index) < array->size())
                return child_variable((*array)[static_cast<std::size_t>(address.index)]);
        }
        return {};
    }

private:
    static Rml::DataVariable child_variable(core::PersistableValue& value)
    {
        static DialogueMetaDefinition scalar(Rml::DataVariableType::Scalar);
        static DialogueMetaDefinition array(Rml::DataVariableType::Array);
        static DialogueMetaDefinition object(Rml::DataVariableType::Struct);
        if (std::holds_alternative<core::PersistableValue::Array>(value.value))
            return {&array, &value};
        if (std::holds_alternative<core::PersistableValue::Object>(value.value))
            return {&object, &value};
        return {&scalar, &value};
    }
};

struct DialogueWindowEntryProjection {
    bool available = false;
    std::uint64_t sequence = 0;
    std::string kind;
    bool is_current = false;
    std::uint64_t age = 0;
    bool seen = false;
    std::optional<core::SeenContentId> seen_identity;
    std::string presentation_mode;
    bool has_speaker = false;
    std::string speaker_id;
    std::string body_rml;
    core::PersistableValue meta{core::PersistableValue::Object{}};
    bool get_available() { return available; }
    std::uint64_t get_sequence() { return sequence; }
    std::string get_kind() { return kind; }
    bool get_is_current() { return is_current; }
    std::uint64_t get_age() { return age; }
    bool get_seen() { return seen; }
    std::string get_presentation_mode() { return presentation_mode; }
    bool get_has_speaker() { return has_speaker; }
    std::string get_speaker_id() { return speaker_id; }
    std::string get_body_rml() { return body_rml; }
    core::PersistableValue& get_meta() { return meta; }
};

struct DialogueStageSlotProjection {
    std::string id;
    bool populated = false;
    std::string character_id;
    std::string profile_id;
    std::string pose_id;
    std::string expression_id;
    std::string appearance_id;
    std::string position;
    double offset_x = 0.0;
    double offset_y = 0.0;
    double scale = 1.0;
    bool visible = false;
    bool speaker_sync = false;
    bool speaking = false;
    std::string get_id() { return id; }
    bool get_populated() { return populated; }
    std::string get_character_id() { return character_id; }
    std::string get_profile_id() { return profile_id; }
    std::string get_pose_id() { return pose_id; }
    std::string get_expression_id() { return expression_id; }
    std::string get_appearance_id() { return appearance_id; }
    std::string get_position() { return position; }
    double get_offset_x() { return offset_x; }
    double get_offset_y() { return offset_y; }
    double get_scale() { return scale; }
    bool get_visible() { return visible; }
    bool get_speaker_sync() { return speaker_sync; }
    bool get_speaking() { return speaking; }
};

struct DialogueMediaSlotProjection {
    std::string id;
    bool populated = false;
    bool visible = false;
    std::string kind;
    std::string asset_id;
    std::string character_id;
    std::string profile_id;
    std::string pose_id;
    std::string expression_id;
    std::string appearance_id;
    std::string get_id() { return id; }
    bool get_populated() { return populated; }
    bool get_visible() { return visible; }
    std::string get_kind() { return kind; }
    std::string get_asset_id() { return asset_id; }
    std::string get_character_id() { return character_id; }
    std::string get_profile_id() { return profile_id; }
    std::string get_pose_id() { return pose_id; }
    std::string get_expression_id() { return expression_id; }
    std::string get_appearance_id() { return appearance_id; }
};

struct DialogueInterruptProjection {
    std::string id;
    std::string label;
    std::string icon_url;
    bool has_icon = false;
    bool enabled = false;
    std::string binding_hint;
    bool requires_payload = false;
    bool hidden_from_built_in = false;
    std::string get_id() { return id; }
    std::string get_label() { return label; }
    std::string get_icon_url() { return icon_url; }
    bool get_has_icon() { return has_icon; }
    bool get_enabled() { return enabled; }
    std::string get_binding_hint() { return binding_hint; }
    bool get_requires_payload() { return requires_payload; }
    bool get_hidden_from_built_in() { return hidden_from_built_in; }
};

struct DialogueProjection {
    bool available = false;
    bool foreground = false;
    bool line_available = false;
    std::string presentation_mode = "adv";
    std::vector<DialogueWindowEntryProjection> window_entries;
    DialogueWindowEntryProjection previous_line;
    std::string id;
    std::vector<ChoiceProjection> choices;
    std::vector<DialogueStageSlotProjection> stage_slots;
    std::vector<DialogueMediaSlotProjection> media_slots;
    bool manual_advance = false;
    bool can_previous = false;
    bool can_next = false;
    std::vector<DialogueInterruptProjection> interrupts;
    bool get_available() { return available; }
    bool get_foreground() { return foreground; }
    bool get_line_available() { return line_available; }
    std::string get_presentation_mode() { return presentation_mode; }
    std::vector<DialogueWindowEntryProjection>& get_window_entries() { return window_entries; }
    DialogueWindowEntryProjection& get_previous_line() { return previous_line; }
    std::string get_id() { return id; }
    std::vector<ChoiceProjection>& get_choices() { return choices; }
    std::vector<DialogueStageSlotProjection>& get_stage_slots() { return stage_slots; }
    std::vector<DialogueMediaSlotProjection>& get_media_slots() { return media_slots; }
    bool get_manual_advance() { return manual_advance; }
    bool get_can_previous() { return can_previous; }
    bool get_can_next() { return can_next; }
    std::vector<DialogueInterruptProjection>& get_interrupts() { return interrupts; }
};

struct SceneProjection {
    std::vector<ChoiceProjection> choices;
    std::vector<ChoiceProjection>& get_choices() { return choices; }
};

struct RoomProjection {
    bool available = false;
    bool has_enabled_exits = false;
    std::vector<ExitProjection> exits;
    std::vector<ObjectProjection> objects;
    bool get_available() { return available; }
    bool get_has_enabled_exits() { return has_enabled_exits; }
    std::vector<ExitProjection>& get_exits() { return exits; }
    std::vector<ObjectProjection>& get_objects() { return objects; }
};

struct InventoryProjection {
    std::vector<InventoryItemProjection> items;
    std::string presented_key;
    bool player_available = false;
    std::vector<InventoryItemProjection>& get_items() { return items; }
    std::string get_presented_key() { return presented_key; }
    bool get_player_available() { return player_available; }
};

struct InteractionProjection {
    bool has_selection = false;
    std::string selected_subject_kind;
    std::string selected_subject_id;
    bool verb_menu_open = false;
    std::vector<ActionProjection> actions;
    bool get_has_selection() { return has_selection; }
    std::string get_selected_subject_kind() { return selected_subject_kind; }
    std::string get_selected_subject_id() { return selected_subject_id; }
    bool get_verb_menu_open() { return verb_menu_open; }
    std::vector<ActionProjection>& get_actions() { return actions; }
};

struct CommandBuilderWatchedProjection {
    std::string subject_kind;
    std::string subject_id;
    bool live = false;
    bool available = false;
    bool enabled = false;
    bool visible = false;
    std::string room_id;
    std::vector<std::string> traits;
    std::vector<std::string> offers;
    std::string get_subject_kind() { return subject_kind; }
    std::string get_subject_id() { return subject_id; }
    bool get_live() { return live; }
    bool get_available() { return available; }
    bool get_enabled() { return enabled; }
    bool get_visible() { return visible; }
    std::string get_room_id() { return room_id; }
    std::vector<std::string>& get_traits() { return traits; }
    std::vector<std::string>& get_offers() { return offers; }
};

struct CommandBuilderProjection {
    bool active = false;
    std::uint64_t occurrence = 0;
    std::uint64_t capture_revision = 0;
    std::string captured_subject_kind;
    std::string captured_subject_id;
    std::string verb_id;
    std::string label;
    std::vector<std::string> binding_order;
    std::vector<std::string> bound_slots;
    std::string focused_slot;
    bool complete = false;
    std::vector<CommandBuilderWatchedProjection> watched;
    bool get_active() { return active; }
    std::uint64_t get_occurrence() { return occurrence; }
    std::uint64_t get_capture_revision() { return capture_revision; }
    std::string get_captured_subject_kind() { return captured_subject_kind; }
    std::string get_captured_subject_id() { return captured_subject_id; }
    std::string get_verb_id() { return verb_id; }
    std::string get_label() { return label; }
    std::vector<std::string>& get_binding_order() { return binding_order; }
    std::vector<std::string>& get_bound_slots() { return bound_slots; }
    std::string get_focused_slot() { return focused_slot; }
    bool get_complete() { return complete; }
    std::vector<CommandBuilderWatchedProjection>& get_watched() { return watched; }
};

struct TextLogProjection {
    std::vector<TextLogEntryProjection> entries;
    bool can_rollback = false;
    bool can_rollforward = false;
    std::vector<TextLogEntryProjection>& get_entries() { return entries; }
    bool get_can_rollback() { return can_rollback; }
    bool get_can_rollforward() { return can_rollforward; }
};

struct GameplayProjection {
    bool available = false;
    bool ui_hidden = false;
    bool auto_advance_active = false;
    bool skip_active = false;
    bool current_line_seen = false;
    std::string mode;
    std::string title;
    std::string notification;
    bool can_continue = false;
    bool active_text_available = false;
    bool scene_text_available = false;
    bool room_description_available = false;
    std::vector<ActorProjection> actors;
    SceneProjection scene;
    DialogueProjection dialogue;
    RoomProjection room;
    InventoryProjection inventory;
    InteractionProjection interaction;
    CommandBuilderProjection command_builder;
    TextLogProjection text_log;
    bool get_available() { return available; }
    bool get_ui_hidden() { return ui_hidden; }
    bool get_auto_advance_active() { return auto_advance_active; }
    bool get_skip_active() { return skip_active; }
    bool get_current_line_seen() { return current_line_seen; }
    bool get_can_rollback() { return text_log.can_rollback; }
    bool get_can_rollforward() { return text_log.can_rollforward; }
    std::string get_mode() { return mode; }
    std::string get_title() { return title; }
    std::string get_notification() { return notification; }
    bool get_can_continue() { return can_continue; }
    bool get_active_text_available() { return active_text_available; }
    bool get_scene_text_available() { return scene_text_available; }
    bool get_room_description_available() { return room_description_available; }
    std::vector<ActorProjection>& get_actors() { return actors; }
    SceneProjection& get_scene() { return scene; }
    DialogueProjection& get_dialogue() { return dialogue; }
    RoomProjection& get_room() { return room; }
    InventoryProjection& get_inventory() { return inventory; }
    InteractionProjection& get_interaction() { return interaction; }
    CommandBuilderProjection& get_command_builder() { return command_builder; }
    TextLogProjection& get_text_log() { return text_log; }
};

struct ProjectProjection {
    std::string title = "NovelTea";
    std::string subtitle;
    std::string start_label = "Start";
    std::string get_title() { return title; }
    std::string get_subtitle() { return subtitle; }
    std::string get_start_label() { return start_label; }
};

struct ScaleProjection {
    bool enabled = false;
    double value = 1.0;
    double minimum = 1.0;
    double default_value = 1.0;
    double maximum = 1.0;
    bool get_enabled() { return enabled; }
    double get_value() { return value; }
    double get_minimum() { return minimum; }
    double get_default_value() { return default_value; }
    double get_maximum() { return maximum; }
};

struct VolumeProjection {
    double master = 1.0;
    double music = 1.0;
    double ambience = 1.0;
    double voice = 1.0;
    double sfx = 1.0;
    double get_master() { return master; }
    double get_music() { return music; }
    double get_ambience() { return ambience; }
    double get_voice() { return voice; }
    double get_sfx() { return sfx; }
};

struct InputActionProjection {
    std::string id;
    std::string keyboard_first;
    std::string keyboard_second;
    std::string gamepad_first;
    std::string gamepad_second;
    std::string get_id() { return id; }
    std::string get_keyboard_first() { return keyboard_first; }
    std::string get_keyboard_second() { return keyboard_second; }
    std::string get_gamepad_first() { return gamepad_first; }
    std::string get_gamepad_second() { return gamepad_second; }
};

struct SettingsProjection {
    ScaleProjection ui_scale;
    ScaleProjection text_scale;
    VolumeProjection volumes;
    double text_reveal_speed = 1.0;
    bool text_reveal_instant = false;
    std::uint32_t auto_advance_delay_ms = 1500;
    bool auto_wait_for_voice = true;
    bool sync_text_to_voice = true;
    double speech_blip_volume = 1.0;
    bool skip_unseen = false;
    bool skip_after_choices = false;
    bool touch_gestures_enabled = true;
    bool subtitles_enabled = true;
    double subtitle_scale = 1.0;
    double subtitle_background_opacity = 0.65;
    bool subtitle_outline = true;
    std::string voice_locale;
    std::vector<InputActionProjection> input_actions;
    bool capturing_input = false;
    std::string capture_action;
    bool capture_gamepad = false;
    ScaleProjection& get_ui_scale() { return ui_scale; }
    ScaleProjection& get_text_scale() { return text_scale; }
    VolumeProjection& get_volumes() { return volumes; }
    double get_text_reveal_speed() { return text_reveal_speed; }
    bool get_text_reveal_instant() { return text_reveal_instant; }
    std::uint32_t get_auto_advance_delay_ms() { return auto_advance_delay_ms; }
    bool get_auto_wait_for_voice() { return auto_wait_for_voice; }
    bool get_sync_text_to_voice() { return sync_text_to_voice; }
    double get_speech_blip_volume() { return speech_blip_volume; }
    bool get_skip_unseen() { return skip_unseen; }
    bool get_skip_after_choices() { return skip_after_choices; }
    bool get_touch_gestures_enabled() { return touch_gestures_enabled; }
    bool get_subtitles_enabled() { return subtitles_enabled; }
    double get_subtitle_scale() { return subtitle_scale; }
    double get_subtitle_background_opacity() { return subtitle_background_opacity; }
    bool get_subtitle_outline() { return subtitle_outline; }
    std::string get_voice_locale() { return voice_locale; }
    std::vector<InputActionProjection>& get_input_actions() { return input_actions; }
    bool get_capturing_input() { return capturing_input; }
    std::string get_capture_action() { return capture_action; }
    bool get_capture_gamepad() { return capture_gamepad; }
};

struct CheckpointProjection {
    bool available = false;
    bool ready = false;
    bool retained = false;
    std::string retained_revision;
    std::uint64_t replay_structural_generations = 0;
    std::uint64_t replay_time_generations = 0;
    std::uint64_t replay_play_time_ms = 0;
    bool thumbnail_available = false;
    bool thumbnail_capture_pending = false;
    std::string summary = "Checkpoint status unavailable.";
    bool get_available() { return available; }
    bool get_ready() { return ready; }
    bool get_retained() { return retained; }
    std::string get_retained_revision() { return retained_revision; }
    std::uint64_t get_replay_structural_generations() { return replay_structural_generations; }
    std::uint64_t get_replay_time_generations() { return replay_time_generations; }
    std::uint64_t get_replay_play_time_ms() { return replay_play_time_ms; }
    bool get_thumbnail_available() { return thumbnail_available; }
    bool get_thumbnail_capture_pending() { return thumbnail_capture_pending; }
    std::string get_summary() { return summary; }
};

struct SaveSlotProjection {
    std::string kind;
    std::uint64_t number = 0;
    std::string label;
    bool occupied = false;
    bool has_metadata = false;
    std::uint64_t play_time_ms = 0;
    std::string project_version;
    std::string detail;
    bool thumbnail_available = false;
    std::string thumbnail_url;
    std::string get_kind() { return kind; }
    std::uint64_t get_number() { return number; }
    std::string get_label() { return label; }
    bool get_occupied() { return occupied; }
    bool get_has_metadata() { return has_metadata; }
    std::uint64_t get_play_time_ms() { return play_time_ms; }
    std::string get_project_version() { return project_version; }
    std::string get_detail() { return detail; }
    bool get_thumbnail_available() { return thumbnail_available; }
    std::string get_thumbnail_url() { return thumbnail_url; }
};

struct LocaleOptionProjection {
    std::string locale;
    std::string native_name;
    std::string display_name;
    bool right_to_left = false;
    std::string direction;
    std::string font_family;
    bool active = false;
    std::string get_locale() { return locale; }
    std::string get_native_name() { return native_name; }
    std::string get_display_name() { return display_name; }
    bool get_right_to_left() { return right_to_left; }
    std::string get_direction() { return direction; }
    std::string get_font_family() { return font_family; }
    bool get_active() { return active; }
};

struct LocaleChangeResultProjection {
    bool available = false;
    bool succeeded = false;
    std::string requested_locale;
    std::string diagnostic_code;
    std::string message;
    bool get_available() { return available; }
    bool get_succeeded() { return succeeded; }
    std::string get_requested_locale() { return requested_locale; }
    std::string get_diagnostic_code() { return diagnostic_code; }
    std::string get_message() { return message; }
};

struct ConfirmationProjection {
    bool active = false;
    std::string prompt;
    bool get_active() { return active; }
    std::string get_prompt() { return prompt; }
};

struct LicenseEntryProjection {
    std::string label;
    std::uint64_t index = 0;
    bool selected = false;
    std::string get_label() { return label; }
    std::uint64_t get_index() { return index; }
    bool get_selected() { return selected; }
};

struct LicensesProjection {
    std::vector<LicenseEntryProjection> engine;
    std::vector<LicenseEntryProjection> project;
    std::string selected_title;
    std::string selected_text;
    bool empty = true;
    bool engine_missing = false;
    bool invalid_inventory = false;
    std::vector<LicenseEntryProjection>& get_engine() { return engine; }
    std::vector<LicenseEntryProjection>& get_project() { return project; }
    std::string get_selected_title() { return selected_title; }
    std::string get_selected_text() { return selected_text; }
    bool get_empty() { return empty; }
    bool get_engine_missing() { return engine_missing; }
    bool get_invalid_inventory() { return invalid_inventory; }
};

struct ProfileEntryProjection {
    std::string id;
    std::string label;
    bool active = false;
    std::string get_id() { return id; }
    std::string get_label() { return label; }
    bool get_active() { return active; }
};

struct ShellProjection {
    bool available = false;
    std::string screen = "none";
    bool game_active = false;
    std::string status;
    SettingsProjection settings;
    std::string active_locale;
    std::vector<LocaleOptionProjection> locales;
    std::vector<LocaleOptionProjection> voice_locales;
    bool locale_change_pending = false;
    LocaleChangeResultProjection locale_change_result;
    CheckpointProjection checkpoint;
    std::vector<SaveSlotProjection> save_slots;
    ConfirmationProjection confirmation;
    LicensesProjection licenses;
    bool profiles_allow_multiple = false;
    std::vector<ProfileEntryProjection> profiles;
    bool get_available() { return available; }
    std::string get_screen() { return screen; }
    bool get_game_active() { return game_active; }
    std::string get_status() { return status; }
    SettingsProjection& get_settings() { return settings; }
    std::string get_active_locale() { return active_locale; }
    std::vector<LocaleOptionProjection>& get_locales() { return locales; }
    std::vector<LocaleOptionProjection>& get_voice_locales() { return voice_locales; }
    bool get_locale_change_pending() { return locale_change_pending; }
    LocaleChangeResultProjection& get_locale_change_result() { return locale_change_result; }
    CheckpointProjection& get_checkpoint() { return checkpoint; }
    std::vector<SaveSlotProjection>& get_save_slots() { return save_slots; }
    ConfirmationProjection& get_confirmation() { return confirmation; }
    LicensesProjection& get_licenses() { return licenses; }
    bool get_profiles_allow_multiple() { return profiles_allow_multiple; }
    std::vector<ProfileEntryProjection>& get_profiles() { return profiles; }
};

struct Projection {
    ProjectProjection project;
    GameplayProjection gameplay;
    ShellProjection shell;
    core::PersistableValue profile{core::PersistableValue::Object{}};
};

template<class T> struct is_std_vector : std::false_type {};
template<class T, class Alloc> struct is_std_vector<std::vector<T, Alloc>> : std::true_type {};

template<class MemberPtr> struct MemberReturnType;
template<class Struct, class Ret> struct MemberReturnType<Ret (Struct::*)()> {
    using type = std::remove_cvref_t<Ret>;
};
template<class Struct, class Ret> struct MemberReturnType<Ret (Struct::*)() const> {
    using type = std::remove_cvref_t<Ret>;
};

template<class T> constexpr std::string_view scalar_type_name()
{
    if constexpr (std::is_same_v<T, bool>)
        return "bool";
    else if constexpr (std::is_same_v<T, std::string>)
        return "string";
    else if constexpr (std::is_integral_v<T>)
        return "integer";
    else if constexpr (std::is_floating_point_v<T>)
        return "number";
    else
        return {};
}

struct PendingFieldSchema {
    RuntimeUiDataModelFieldSchema field;
    std::optional<Rml::FamilyId> type_id;
};

struct PendingStructSchema {
    std::string name;
    std::vector<PendingFieldSchema> fields;
};

struct SchemaRecorder {
    std::vector<PendingFieldSchema> roots;
    std::vector<PendingStructSchema> structs;
    std::map<Rml::FamilyId, std::string> type_names;
    std::vector<std::string> callbacks;

    template<class Value> static PendingFieldSchema describe_field(const char* name)
    {
        using Clean = std::remove_cvref_t<std::remove_pointer_t<Value>>;
        PendingFieldSchema pending;
        pending.field.name = name;
        if constexpr (std::is_same_v<Clean, core::PersistableValue>) {
            pending.field.kind = RuntimeUiDataModelFieldKind::DynamicObject;
        } else if constexpr (!scalar_type_name<Clean>().empty() || std::is_same_v<Clean, bool> ||
                             std::is_same_v<Clean, std::string> || std::is_integral_v<Clean> ||
                             std::is_floating_point_v<Clean>) {
            pending.field.kind = RuntimeUiDataModelFieldKind::Scalar;
            pending.field.scalar_type = std::string(scalar_type_name<Clean>());
        } else if constexpr (is_std_vector<Clean>::value) {
            using Elem = std::remove_cvref_t<typename Clean::value_type>;
            pending.field.kind = RuntimeUiDataModelFieldKind::Array;
            if constexpr (std::is_same_v<Elem, bool> || std::is_same_v<Elem, std::string> ||
                          std::is_integral_v<Elem> || std::is_floating_point_v<Elem>) {
                pending.field.items_are_scalar = true;
                pending.field.item_scalar_type = std::string(scalar_type_name<Elem>());
            } else {
                pending.field.items_are_scalar = false;
                pending.type_id = Rml::Family<Elem>::Id();
            }
        } else {
            pending.field.kind = RuntimeUiDataModelFieldKind::Object;
            pending.type_id = Rml::Family<Clean>::Id();
        }
        return pending;
    }

    RuntimeUiDataModelSchema finalize() const
    {
        const auto resolve = [&](const PendingFieldSchema& pending) {
            RuntimeUiDataModelFieldSchema field = pending.field;
            if (pending.type_id) {
                const auto found = type_names.find(*pending.type_id);
                if (found != type_names.end())
                    field.type_name = found->second;
            }
            return field;
        };
        RuntimeUiDataModelSchema out;
        out.roots.reserve(roots.size());
        for (const auto& root : roots)
            out.roots.push_back(resolve(root));
        out.structs.reserve(structs.size());
        for (const auto& entry : structs) {
            RuntimeUiDataModelStructSchema resolved;
            resolved.name = entry.name;
            resolved.fields.reserve(entry.fields.size());
            for (const auto& field : entry.fields)
                resolved.fields.push_back(resolve(field));
            out.structs.push_back(std::move(resolved));
        }
        out.callbacks = callbacks;
        return out;
    }
};

template<class Struct, class Member>
bool register_member(Rml::StructHandle<Struct>& handle, PendingStructSchema* record,
                     const char* name, Member member)
{
    if (record) {
        using Ret = typename MemberReturnType<Member>::type;
        record->fields.push_back(SchemaRecorder::describe_field<Ret>(name));
    }
    return handle.RegisterMember(name, member);
}

template<class Struct, class... MemberPairs>
bool register_struct(Rml::DataModelConstructor& constructor, SchemaRecorder* recorder,
                     const char* name, MemberPairs&&... members)
{
    auto handle = constructor.RegisterStruct<Struct>();
    if (!handle)
        return false;
    PendingStructSchema* record = nullptr;
    if (recorder) {
        recorder->type_names.insert_or_assign(Rml::Family<Struct>::Id(), name);
        recorder->structs.push_back(PendingStructSchema{.name = name, .fields = {}});
        record = &recorder->structs.back();
    }
    return (register_member(handle, record, members.first, members.second) && ...);
}

template<class T>
bool bind_root(Rml::DataModelConstructor& constructor, SchemaRecorder* recorder, const char* name,
               T* ptr)
{
    if (recorder)
        recorder->roots.push_back(SchemaRecorder::describe_field<T>(name));
    return constructor.Bind(name, ptr);
}

template<class Callback>
bool bind_callback(Rml::DataModelConstructor& constructor, SchemaRecorder* recorder,
                   const char* name, Callback&& callback)
{
    if (recorder)
        recorder->callbacks.emplace_back(name);
    return constructor.BindEventCallback(name, std::forward<Callback>(callback));
}

} // namespace

struct RuntimeUiDataModel::Impl {
    struct HudMountState {
        core::PersistableValue values{core::PersistableValue::Object{}};
        bool connected = false;
        ActivityBoundsProjection activity_bounds;
    };

    struct HandleRecord {
        Rml::Context* context = nullptr;
        Rml::DataModelHandle handle;
        // Stable heap address so RmlUi data-model bindings remain valid across vector growth.
        std::unique_ptr<HudMountState> hud;
    };

    RuntimeUiActionGateway& gateway;
    RuntimeUiDataModel::PresentationParentResolver presentation_parent_resolver;
    Projection projection;
    std::set<core::SeenContentId> seen_content;
    std::vector<HandleRecord> handles;
    const assets::AssetManager* asset_manager = nullptr;
    struct HistoryBinding {
        std::optional<assets::AssetRequestHandle<assets::TextureAsset>> pending;
        std::optional<assets::AssetLease<assets::TextureAsset>> lease;
    };
    HistoryIcons dialogue_icons;
    HistoryIcons log_icons;
    std::vector<std::vector<std::string>> dialogue_interrupt_actions;

    [[nodiscard]] std::string resolve_binding_hint(const std::vector<std::string>& action_ids) const
    {
        for (const auto& action_id : action_ids) {
            const auto found = std::find_if(
                projection.shell.settings.input_actions.begin(),
                projection.shell.settings.input_actions.end(),
                [&](const InputActionProjection& entry) { return entry.id == action_id; });
            if (found == projection.shell.settings.input_actions.end())
                continue;
            if (!found->keyboard_first.empty())
                return found->keyboard_first;
            if (!found->gamepad_first.empty())
                return found->gamepad_first;
        }
        return {};
    }

    void refresh_dialogue_interrupt_binding_hints()
    {
        auto& interrupts = projection.gameplay.dialogue.interrupts;
        for (std::size_t index = 0;
             index < interrupts.size() && index < dialogue_interrupt_actions.size(); ++index) {
            interrupts[index].binding_hint =
                resolve_binding_hint(dialogue_interrupt_actions[index]);
        }
    }
    bool log_visible = false;
    std::set<std::string> visible_log_paths;
    std::set<std::string> history_rml_paths;
    std::map<assets::AssetCacheKey, HistoryBinding> history;

    void reconcile_history_rml_paths()
    {
        auto next = log_visible ? visible_log_paths : std::set<std::string>{};
        for (const auto& [id, request] : dialogue_icons)
            next.insert(request.path);
        // RmlUi's file texture cache has its own lifetime, independent of the
        // typed asset lease. Explicitly retire images no longer used by history.
        for (const auto& path : history_rml_paths)
            if (!next.contains(path))
                Rml::ReleaseTexture(path);
        history_rml_paths = std::move(next);
    }

    void reconcile_history()
    {
        if (!asset_manager)
            return;
        const auto generation = asset_manager->source_generation_on_owner();
        decltype(history) next;
        const auto retain = [&](const HistoryIcons& icons, bool visible_only) {
            for (const auto& [id, request] : icons) {
                if (visible_only && !visible_log_paths.contains(request.path))
                    continue;
                const auto key = assets::make_texture_cache_key(request, generation);
                if (next.contains(key))
                    continue;
                if (auto existing = history.extract(key);
                    existing && (existing.mapped().pending || existing.mapped().lease)) {
                    next.insert(std::move(existing));
                    continue;
                }
                auto& binding = next[key];
                if (const auto* resident = asset_manager->leased_texture_on_owner(request))
                    binding.lease = *resident;
                else if (auto demand = asset_manager->request_texture(
                             request, assets::AssetRequestReason::Demand,
                             assets::AssetRequestUrgency::Background))
                    binding.pending = std::move(demand).value();
            }
        };
        retain(dialogue_icons, false);
        if (log_visible)
            retain(log_icons, true);
        history = std::move(next);
    }

    RuntimeLicenseCatalog license_catalog;
    bool licenses_open = false;
    std::size_t selected_license = 0;
    RuntimeUiDataModelSchema schema;

    Impl(RuntimeUiActionGateway& action_gateway,
         RuntimeUiDataModel::PresentationParentResolver resolver)
        : gateway(action_gateway), presentation_parent_resolver(std::move(resolver))
    {
    }

    void dirty_all()
    {
        for (auto& record : handles)
            record.handle.DirtyAllVariables();
    }

    void update_licenses()
    {
        auto& out = projection.shell.licenses;
        out = {};
        out.empty = license_catalog.notices.empty();
        out.engine_missing = license_catalog.engine_inventory_missing;
        out.invalid_inventory = license_catalog.invalid_inventory;
        for (std::size_t i = 0; i < license_catalog.notices.size(); ++i) {
            const auto& source = license_catalog.notices[i];
            auto& entries = source.group == "engine" ? out.engine : out.project;
            entries.push_back({source.label, static_cast<std::uint64_t>(i), i == selected_license});
        }
        if (asset_manager && !out.empty && selected_license < license_catalog.notices.size()) {
            out.selected_title = license_catalog.notices[selected_license].label;
            auto text = license_catalog.read_notice(*asset_manager, selected_license);
            if (text)
                out.selected_text = std::move(*text);
            else
                out.invalid_inventory = true;
        }
        dirty_all();
    }

    bool register_types(Rml::DataModelConstructor& c, SchemaRecorder* recorder)
    {
        bool ok = true;
#define NT_MEMBER(TYPE, NAME)                                                                      \
    std::pair { #NAME, &TYPE::get_##NAME }
        ok &= register_struct<ActivityBoundsProjection>(
            c, recorder, "ActivityBoundsProjection", NT_MEMBER(ActivityBoundsProjection, available),
            NT_MEMBER(ActivityBoundsProjection, x), NT_MEMBER(ActivityBoundsProjection, y),
            NT_MEMBER(ActivityBoundsProjection, width),
            NT_MEMBER(ActivityBoundsProjection, height));
        ok &= register_struct<ChoiceProjection>(
            c, recorder, "ChoiceProjection", NT_MEMBER(ChoiceProjection, id),
            NT_MEMBER(ChoiceProjection, label), NT_MEMBER(ChoiceProjection, enabled),
            NT_MEMBER(ChoiceProjection, seen));
        ok &= register_struct<ActorProjection>(
            c, recorder, "ActorProjection", NT_MEMBER(ActorProjection, character_id),
            NT_MEMBER(ActorProjection, instance_id), NT_MEMBER(ActorProjection, pose_id),
            NT_MEMBER(ActorProjection, expression_id),
            NT_MEMBER(ActorProjection, presentation_complete));
        ok &= register_struct<ExitProjection>(
            c, recorder, "ExitProjection", NT_MEMBER(ExitProjection, id),
            NT_MEMBER(ExitProjection, target_id), NT_MEMBER(ExitProjection, direction),
            NT_MEMBER(ExitProjection, label), NT_MEMBER(ExitProjection, enabled),
            NT_MEMBER(ExitProjection, glyph));
        ok &= register_struct<ObjectProjection>(
            c, recorder, "ObjectProjection", NT_MEMBER(ObjectProjection, subject_kind),
            NT_MEMBER(ObjectProjection, subject_id), NT_MEMBER(ObjectProjection, label),
            NT_MEMBER(ObjectProjection, enabled), NT_MEMBER(ObjectProjection, selected));
        ok &= register_struct<InventoryItemProjection>(
            c, recorder, "InventoryItemProjection", NT_MEMBER(InventoryItemProjection, id),
            NT_MEMBER(InventoryItemProjection, definition_id),
            NT_MEMBER(InventoryItemProjection, inventory_key),
            NT_MEMBER(InventoryItemProjection, display_name),
            NT_MEMBER(InventoryItemProjection, quantity),
            NT_MEMBER(InventoryItemProjection, stackable),
            NT_MEMBER(InventoryItemProjection, has_stack_limit),
            NT_MEMBER(InventoryItemProjection, stack_limit),
            NT_MEMBER(InventoryItemProjection, has_sprite),
            NT_MEMBER(InventoryItemProjection, sprite_id),
            NT_MEMBER(InventoryItemProjection, has_material),
            NT_MEMBER(InventoryItemProjection, material_id),
            NT_MEMBER(InventoryItemProjection, enabled),
            NT_MEMBER(InventoryItemProjection, visible),
            NT_MEMBER(InventoryItemProjection, selected));
        ok &= c.RegisterArray<std::vector<std::string>>();
        ok &= register_struct<ActionProjection>(
            c, recorder, "ActionProjection", NT_MEMBER(ActionProjection, verb_id),
            NT_MEMBER(ActionProjection, slot_id), NT_MEMBER(ActionProjection, label),
            NT_MEMBER(ActionProjection, binding_order), NT_MEMBER(ActionProjection, rank),
            NT_MEMBER(ActionProjection, primary), NT_MEMBER(ActionProjection, enabled));
        ok &= register_struct<TextLogEntryProjection>(
            c, recorder, "TextLogEntryProjection", NT_MEMBER(TextLogEntryProjection, sequence),
            NT_MEMBER(TextLogEntryProjection, kind), NT_MEMBER(TextLogEntryProjection, has_speaker),
            NT_MEMBER(TextLogEntryProjection, speaker_id), NT_MEMBER(TextLogEntryProjection, text),
            NT_MEMBER(TextLogEntryProjection, body_rml),
            NT_MEMBER(TextLogEntryProjection, occurrence_id),
            NT_MEMBER(TextLogEntryProjection, jumpable));
        ok &= c.RegisterCustomDataVariableDefinition<core::PersistableValue>(
            Rml::MakeUnique<DialogueMetaDefinition>(Rml::DataVariableType::Struct));
        ok &= register_struct<DialogueWindowEntryProjection>(
            c, recorder, "DialogueWindowEntryProjection",
            NT_MEMBER(DialogueWindowEntryProjection, available),
            NT_MEMBER(DialogueWindowEntryProjection, sequence),
            NT_MEMBER(DialogueWindowEntryProjection, kind),
            NT_MEMBER(DialogueWindowEntryProjection, is_current),
            NT_MEMBER(DialogueWindowEntryProjection, age),
            NT_MEMBER(DialogueWindowEntryProjection, seen),
            NT_MEMBER(DialogueWindowEntryProjection, presentation_mode),
            NT_MEMBER(DialogueWindowEntryProjection, has_speaker),
            NT_MEMBER(DialogueWindowEntryProjection, speaker_id),
            NT_MEMBER(DialogueWindowEntryProjection, body_rml),
            NT_MEMBER(DialogueWindowEntryProjection, meta));
        ok &= c.RegisterArray<std::vector<DialogueWindowEntryProjection>>();
        ok &= register_struct<DialogueStageSlotProjection>(
            c, recorder, "DialogueStageSlotProjection", NT_MEMBER(DialogueStageSlotProjection, id),
            NT_MEMBER(DialogueStageSlotProjection, populated),
            NT_MEMBER(DialogueStageSlotProjection, character_id),
            NT_MEMBER(DialogueStageSlotProjection, profile_id),
            NT_MEMBER(DialogueStageSlotProjection, pose_id),
            NT_MEMBER(DialogueStageSlotProjection, expression_id),
            NT_MEMBER(DialogueStageSlotProjection, appearance_id),
            NT_MEMBER(DialogueStageSlotProjection, position),
            NT_MEMBER(DialogueStageSlotProjection, offset_x),
            NT_MEMBER(DialogueStageSlotProjection, offset_y),
            NT_MEMBER(DialogueStageSlotProjection, scale),
            NT_MEMBER(DialogueStageSlotProjection, visible),
            NT_MEMBER(DialogueStageSlotProjection, speaker_sync),
            NT_MEMBER(DialogueStageSlotProjection, speaking));
        ok &= register_struct<DialogueMediaSlotProjection>(
            c, recorder, "DialogueMediaSlotProjection", NT_MEMBER(DialogueMediaSlotProjection, id),
            NT_MEMBER(DialogueMediaSlotProjection, populated),
            NT_MEMBER(DialogueMediaSlotProjection, visible),
            NT_MEMBER(DialogueMediaSlotProjection, kind),
            NT_MEMBER(DialogueMediaSlotProjection, asset_id),
            NT_MEMBER(DialogueMediaSlotProjection, character_id),
            NT_MEMBER(DialogueMediaSlotProjection, profile_id),
            NT_MEMBER(DialogueMediaSlotProjection, pose_id),
            NT_MEMBER(DialogueMediaSlotProjection, expression_id),
            NT_MEMBER(DialogueMediaSlotProjection, appearance_id));
        ok &= c.RegisterArray<std::vector<ChoiceProjection>>();
        ok &= c.RegisterArray<std::vector<ActorProjection>>();
        ok &= c.RegisterArray<std::vector<DialogueStageSlotProjection>>();
        ok &= c.RegisterArray<std::vector<DialogueMediaSlotProjection>>();
        ok &= c.RegisterArray<std::vector<ExitProjection>>();
        ok &= c.RegisterArray<std::vector<ObjectProjection>>();
        ok &= c.RegisterArray<std::vector<InventoryItemProjection>>();
        ok &= c.RegisterArray<std::vector<ActionProjection>>();
        ok &= c.RegisterArray<std::vector<TextLogEntryProjection>>();
        ok &= register_struct<RoomProjection>(
            c, recorder, "RoomProjection", NT_MEMBER(RoomProjection, available),
            NT_MEMBER(RoomProjection, has_enabled_exits), NT_MEMBER(RoomProjection, exits),
            NT_MEMBER(RoomProjection, objects));
        ok &= register_struct<InventoryProjection>(
            c, recorder, "InventoryProjection", NT_MEMBER(InventoryProjection, items),
            NT_MEMBER(InventoryProjection, presented_key),
            NT_MEMBER(InventoryProjection, player_available));
        ok &= register_struct<InteractionProjection>(
            c, recorder, "InteractionProjection", NT_MEMBER(InteractionProjection, has_selection),
            NT_MEMBER(InteractionProjection, selected_subject_kind),
            NT_MEMBER(InteractionProjection, selected_subject_id),
            NT_MEMBER(InteractionProjection, verb_menu_open),
            NT_MEMBER(InteractionProjection, actions));
        ok &= register_struct<CommandBuilderWatchedProjection>(
            c, recorder, "CommandBuilderWatchedProjection",
            NT_MEMBER(CommandBuilderWatchedProjection, subject_kind),
            NT_MEMBER(CommandBuilderWatchedProjection, subject_id),
            NT_MEMBER(CommandBuilderWatchedProjection, live),
            NT_MEMBER(CommandBuilderWatchedProjection, available),
            NT_MEMBER(CommandBuilderWatchedProjection, enabled),
            NT_MEMBER(CommandBuilderWatchedProjection, visible),
            NT_MEMBER(CommandBuilderWatchedProjection, room_id),
            NT_MEMBER(CommandBuilderWatchedProjection, traits),
            NT_MEMBER(CommandBuilderWatchedProjection, offers));
        ok &= c.RegisterArray<std::vector<CommandBuilderWatchedProjection>>();
        ok &= register_struct<CommandBuilderProjection>(
            c, recorder, "CommandBuilderProjection", NT_MEMBER(CommandBuilderProjection, active),
            NT_MEMBER(CommandBuilderProjection, occurrence),
            NT_MEMBER(CommandBuilderProjection, capture_revision),
            NT_MEMBER(CommandBuilderProjection, captured_subject_kind),
            NT_MEMBER(CommandBuilderProjection, captured_subject_id),
            NT_MEMBER(CommandBuilderProjection, verb_id),
            NT_MEMBER(CommandBuilderProjection, label),
            NT_MEMBER(CommandBuilderProjection, binding_order),
            NT_MEMBER(CommandBuilderProjection, bound_slots),
            NT_MEMBER(CommandBuilderProjection, focused_slot),
            NT_MEMBER(CommandBuilderProjection, complete),
            NT_MEMBER(CommandBuilderProjection, watched));
        ok &= register_struct<TextLogProjection>(c, recorder, "TextLogProjection",
                                                 NT_MEMBER(TextLogProjection, entries),
                                                 NT_MEMBER(TextLogProjection, can_rollback),
                                                 NT_MEMBER(TextLogProjection, can_rollforward));
        ok &= register_struct<DialogueInterruptProjection>(
            c, recorder, "DialogueInterruptProjection", NT_MEMBER(DialogueInterruptProjection, id),
            NT_MEMBER(DialogueInterruptProjection, label),
            NT_MEMBER(DialogueInterruptProjection, icon_url),
            NT_MEMBER(DialogueInterruptProjection, has_icon),
            NT_MEMBER(DialogueInterruptProjection, enabled),
            NT_MEMBER(DialogueInterruptProjection, binding_hint),
            NT_MEMBER(DialogueInterruptProjection, requires_payload),
            NT_MEMBER(DialogueInterruptProjection, hidden_from_built_in));
        ok &= c.RegisterArray<std::vector<DialogueInterruptProjection>>();
        ok &= register_struct<DialogueProjection>(
            c, recorder, "DialogueProjection", NT_MEMBER(DialogueProjection, available),
            NT_MEMBER(DialogueProjection, id), NT_MEMBER(DialogueProjection, foreground),
            NT_MEMBER(DialogueProjection, line_available),
            NT_MEMBER(DialogueProjection, presentation_mode),
            NT_MEMBER(DialogueProjection, window_entries),
            NT_MEMBER(DialogueProjection, previous_line), NT_MEMBER(DialogueProjection, choices),
            NT_MEMBER(DialogueProjection, stage_slots), NT_MEMBER(DialogueProjection, media_slots),
            NT_MEMBER(DialogueProjection, manual_advance),
            NT_MEMBER(DialogueProjection, can_previous), NT_MEMBER(DialogueProjection, can_next),
            NT_MEMBER(DialogueProjection, interrupts));
        ok &= register_struct<SceneProjection>(c, recorder, "SceneProjection",
                                               NT_MEMBER(SceneProjection, choices));
        ok &= register_struct<GameplayProjection>(
            c, recorder, "GameplayProjection", NT_MEMBER(GameplayProjection, available),
            NT_MEMBER(GameplayProjection, ui_hidden),
            NT_MEMBER(GameplayProjection, auto_advance_active),
            NT_MEMBER(GameplayProjection, skip_active),
            NT_MEMBER(GameplayProjection, current_line_seen),
            NT_MEMBER(GameplayProjection, can_rollback),
            NT_MEMBER(GameplayProjection, can_rollforward), NT_MEMBER(GameplayProjection, mode),
            NT_MEMBER(GameplayProjection, title), NT_MEMBER(GameplayProjection, notification),
            NT_MEMBER(GameplayProjection, can_continue),
            NT_MEMBER(GameplayProjection, active_text_available),
            NT_MEMBER(GameplayProjection, scene_text_available),
            NT_MEMBER(GameplayProjection, room_description_available),
            NT_MEMBER(GameplayProjection, actors), NT_MEMBER(GameplayProjection, scene),
            NT_MEMBER(GameplayProjection, dialogue), NT_MEMBER(GameplayProjection, room),
            NT_MEMBER(GameplayProjection, inventory), NT_MEMBER(GameplayProjection, interaction),
            NT_MEMBER(GameplayProjection, command_builder),
            NT_MEMBER(GameplayProjection, text_log));
        ok &= register_struct<ProjectProjection>(
            c, recorder, "ProjectProjection", NT_MEMBER(ProjectProjection, title),
            NT_MEMBER(ProjectProjection, subtitle), NT_MEMBER(ProjectProjection, start_label));
        ok &= register_struct<ScaleProjection>(
            c, recorder, "ScaleProjection", NT_MEMBER(ScaleProjection, enabled),
            NT_MEMBER(ScaleProjection, value), NT_MEMBER(ScaleProjection, minimum),
            NT_MEMBER(ScaleProjection, default_value), NT_MEMBER(ScaleProjection, maximum));
        ok &= register_struct<VolumeProjection>(
            c, recorder, "VolumeProjection", NT_MEMBER(VolumeProjection, master),
            NT_MEMBER(VolumeProjection, music), NT_MEMBER(VolumeProjection, ambience),
            NT_MEMBER(VolumeProjection, voice), NT_MEMBER(VolumeProjection, sfx));
        ok &= register_struct<InputActionProjection>(
            c, recorder, "InputActionProjection", NT_MEMBER(InputActionProjection, id),
            NT_MEMBER(InputActionProjection, keyboard_first),
            NT_MEMBER(InputActionProjection, keyboard_second),
            NT_MEMBER(InputActionProjection, gamepad_first),
            NT_MEMBER(InputActionProjection, gamepad_second));
        ok &= c.RegisterArray<std::vector<InputActionProjection>>();
        ok &= register_struct<SettingsProjection>(
            c, recorder, "SettingsProjection", NT_MEMBER(SettingsProjection, ui_scale),
            NT_MEMBER(SettingsProjection, text_scale), NT_MEMBER(SettingsProjection, volumes),
            NT_MEMBER(SettingsProjection, text_reveal_speed),
            NT_MEMBER(SettingsProjection, text_reveal_instant),
            NT_MEMBER(SettingsProjection, auto_advance_delay_ms),
            NT_MEMBER(SettingsProjection, auto_wait_for_voice),
            NT_MEMBER(SettingsProjection, sync_text_to_voice),
            NT_MEMBER(SettingsProjection, speech_blip_volume),
            NT_MEMBER(SettingsProjection, skip_unseen),
            NT_MEMBER(SettingsProjection, skip_after_choices),
            NT_MEMBER(SettingsProjection, touch_gestures_enabled),
            NT_MEMBER(SettingsProjection, subtitles_enabled),
            NT_MEMBER(SettingsProjection, subtitle_scale),
            NT_MEMBER(SettingsProjection, subtitle_background_opacity),
            NT_MEMBER(SettingsProjection, subtitle_outline),
            NT_MEMBER(SettingsProjection, voice_locale),
            NT_MEMBER(SettingsProjection, input_actions),
            NT_MEMBER(SettingsProjection, capturing_input),
            NT_MEMBER(SettingsProjection, capture_action),
            NT_MEMBER(SettingsProjection, capture_gamepad));
        ok &= register_struct<CheckpointProjection>(
            c, recorder, "CheckpointProjection", NT_MEMBER(CheckpointProjection, available),
            NT_MEMBER(CheckpointProjection, ready), NT_MEMBER(CheckpointProjection, retained),
            NT_MEMBER(CheckpointProjection, retained_revision),
            NT_MEMBER(CheckpointProjection, replay_structural_generations),
            NT_MEMBER(CheckpointProjection, replay_time_generations),
            NT_MEMBER(CheckpointProjection, replay_play_time_ms),
            NT_MEMBER(CheckpointProjection, thumbnail_available),
            NT_MEMBER(CheckpointProjection, thumbnail_capture_pending),
            NT_MEMBER(CheckpointProjection, summary));
        ok &= register_struct<SaveSlotProjection>(
            c, recorder, "SaveSlotProjection", NT_MEMBER(SaveSlotProjection, kind),
            NT_MEMBER(SaveSlotProjection, number), NT_MEMBER(SaveSlotProjection, label),
            NT_MEMBER(SaveSlotProjection, occupied), NT_MEMBER(SaveSlotProjection, has_metadata),
            NT_MEMBER(SaveSlotProjection, play_time_ms),
            NT_MEMBER(SaveSlotProjection, project_version), NT_MEMBER(SaveSlotProjection, detail),
            NT_MEMBER(SaveSlotProjection, thumbnail_available),
            NT_MEMBER(SaveSlotProjection, thumbnail_url));
        ok &= c.RegisterArray<std::vector<SaveSlotProjection>>();
        ok &= register_struct<LocaleOptionProjection>(
            c, recorder, "LocaleOptionProjection", NT_MEMBER(LocaleOptionProjection, locale),
            NT_MEMBER(LocaleOptionProjection, native_name),
            NT_MEMBER(LocaleOptionProjection, display_name),
            NT_MEMBER(LocaleOptionProjection, right_to_left),
            NT_MEMBER(LocaleOptionProjection, direction),
            NT_MEMBER(LocaleOptionProjection, font_family),
            NT_MEMBER(LocaleOptionProjection, active));
        ok &= c.RegisterArray<std::vector<LocaleOptionProjection>>();
        ok &= register_struct<LocaleChangeResultProjection>(
            c, recorder, "LocaleChangeResultProjection",
            NT_MEMBER(LocaleChangeResultProjection, available),
            NT_MEMBER(LocaleChangeResultProjection, succeeded),
            NT_MEMBER(LocaleChangeResultProjection, requested_locale),
            NT_MEMBER(LocaleChangeResultProjection, diagnostic_code),
            NT_MEMBER(LocaleChangeResultProjection, message));
        ok &= register_struct<ConfirmationProjection>(c, recorder, "ConfirmationProjection",
                                                      NT_MEMBER(ConfirmationProjection, active),
                                                      NT_MEMBER(ConfirmationProjection, prompt));
        ok &= register_struct<LicenseEntryProjection>(
            c, recorder, "LicenseEntryProjection", NT_MEMBER(LicenseEntryProjection, label),
            NT_MEMBER(LicenseEntryProjection, index), NT_MEMBER(LicenseEntryProjection, selected));
        ok &= c.RegisterArray<std::vector<LicenseEntryProjection>>();
        ok &= register_struct<LicensesProjection>(
            c, recorder, "LicensesProjection", NT_MEMBER(LicensesProjection, engine),
            NT_MEMBER(LicensesProjection, project), NT_MEMBER(LicensesProjection, selected_title),
            NT_MEMBER(LicensesProjection, selected_text), NT_MEMBER(LicensesProjection, empty),
            NT_MEMBER(LicensesProjection, engine_missing),
            NT_MEMBER(LicensesProjection, invalid_inventory));
        ok &= register_struct<ProfileEntryProjection>(
            c, recorder, "ProfileEntryProjection", NT_MEMBER(ProfileEntryProjection, id),
            NT_MEMBER(ProfileEntryProjection, label), NT_MEMBER(ProfileEntryProjection, active));
        ok &= c.RegisterArray<std::vector<ProfileEntryProjection>>();
        ok &= register_struct<ShellProjection>(
            c, recorder, "ShellProjection", NT_MEMBER(ShellProjection, available),
            NT_MEMBER(ShellProjection, screen), NT_MEMBER(ShellProjection, game_active),
            NT_MEMBER(ShellProjection, status), NT_MEMBER(ShellProjection, settings),
            NT_MEMBER(ShellProjection, active_locale), NT_MEMBER(ShellProjection, locales),
            NT_MEMBER(ShellProjection, voice_locales),
            NT_MEMBER(ShellProjection, locale_change_pending),
            NT_MEMBER(ShellProjection, locale_change_result),
            NT_MEMBER(ShellProjection, checkpoint), NT_MEMBER(ShellProjection, save_slots),
            NT_MEMBER(ShellProjection, confirmation), NT_MEMBER(ShellProjection, licenses),
            NT_MEMBER(ShellProjection, profiles_allow_multiple),
            NT_MEMBER(ShellProjection, profiles));
#undef NT_MEMBER
        return ok;
    }

    bool register_callbacks(Rml::DataModelConstructor& c, SchemaRecorder* recorder)
    {
        const auto callback = [](auto function) {
            return [function](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& args) {
                (void)function(args);
            };
        };
        const auto contextual_callback = [](auto function) {
            return [function](Rml::DataModelHandle, Rml::Event& event,
                              const Rml::VariantList& args) { (void)function(event, args); };
        };
        bool ok = true;
        ok &= bind_callback(c, recorder, "ui_continue",
                            callback([this](const auto&) { return gateway.action_continue(); }));
        ok &= bind_callback(c, recorder, "ui_vn_control", callback([this](const auto& args) {
                                return gateway.action_vn_control(event_arg<std::string>(args, 0));
                            }));
        ok &= bind_callback(c, recorder, "ui_choose", callback([this](const auto& args) {
                                return gateway.action_choose(event_arg<std::string>(args, 0),
                                                             event_arg<std::string>(args, 1));
                            }));
        ok &= bind_callback(
            c, recorder, "ui_dialogue_interrupt", callback([this](const auto& args) {
                if (projection.gameplay.ui_hidden)
                    return false;
                return gateway.action_dialogue_interrupt(event_arg<std::string>(args, 0));
            }));
        ok &= bind_callback(
            c, recorder, "ui_statement_navigate", callback([this](const auto& args) {
                if (projection.gameplay.ui_hidden)
                    return false;
                return gateway.action_statement_navigate(event_arg<std::string>(args, 0));
            }));
        ok &=
            bind_callback(c, recorder, "ui_navigate_room", callback([this](const auto& args) {
                              return gateway.action_navigate_room(event_arg<std::string>(args, 0));
                          }));
        ok &=
            bind_callback(c, recorder, "ui_toggle_subject", callback([this](const auto& args) {
                              return gateway.action_toggle_subject(event_arg<std::string>(args, 0),
                                                                   event_arg<std::string>(args, 1));
                          }));
        ok &=
            bind_callback(c, recorder, "ui_primary_activate",
                          contextual_callback([this](Rml::Event& event, const auto& args) {
                              return gateway.action_primary_activate(
                                  event_arg<std::string>(args, 0), event_arg<std::string>(args, 1),
                                  trigger_context_from_event(event),
                                  presentation_parent_resolver ? presentation_parent_resolver(event)
                                                               : std::nullopt);
                          }));
        ok &=
            bind_callback(c, recorder, "ui_open_verb_menu",
                          contextual_callback([this](Rml::Event& event, const auto& args) {
                              return gateway.action_open_verb_menu(
                                  event_arg<std::string>(args, 0), event_arg<std::string>(args, 1),
                                  trigger_context_from_event(event),
                                  presentation_parent_resolver ? presentation_parent_resolver(event)
                                                               : std::nullopt);
                          }));
        ok &=
            bind_callback(c, recorder, "ui_context_activate",
                          contextual_callback([this](Rml::Event& event, const auto& args) {
                              if (event.GetParameter<int>("button", -1) != 1)
                                  return false;
                              return gateway.action_open_verb_menu(
                                  event_arg<std::string>(args, 0), event_arg<std::string>(args, 1),
                                  trigger_context_from_event(event),
                                  presentation_parent_resolver ? presentation_parent_resolver(event)
                                                               : std::nullopt);
                          }));
        ok &= bind_callback(c, recorder, "ui_present_player_inventory",
                            contextual_callback([this](Rml::Event& event, const auto&) {
                                return gateway.action_present_player_inventory(
                                    trigger_context_from_event(event));
                            }));
        ok &= bind_callback(c, recorder, "ui_clear_selection", callback([this](const auto&) {
                                return gateway.action_clear_selection();
                            }));
        ok &= bind_callback(
            c, recorder, "ui_invoke_interaction", callback([this](const auto& args) {
                return gateway.action_invoke_interaction(event_arg<std::string>(args, 0));
            }));
        ok &= bind_callback(c, recorder, "ui_command_builder_submit", callback([this](const auto&) {
                                return gateway.action_submit_command_builder();
                            }));
        ok &= bind_callback(
            c, recorder, "ui_command_builder_rebind", callback([this](const auto& args) {
                return gateway.action_rebind_command_builder(event_arg<std::string>(args, 0));
            }));
        ok &= bind_callback(c, recorder, "ui_command_builder_cancel", callback([this](const auto&) {
                                return gateway.action_cancel_command_builder();
                            }));
        ok &= bind_callback(c, recorder, "shell_start", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::StartGameShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_pause", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::OpenPauseShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_resume", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::ResumeGameShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_open_settings", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::OpenSettingsShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_open_save", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::OpenSaveShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_open_load", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::OpenLoadShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_open_text_log", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::OpenTextLogShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_open_licenses", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::OpenLicensesShellCommand{}});
                            }));
        ok &= bind_callback(
            c, recorder, "shell_select_license",
            [this](Rml::DataModelHandle, Rml::Event& event, const Rml::VariantList& args) {
                const auto index = event_slot_number_arg(args, 0);
                if (index >= license_catalog.notices.size() || !licenses_open)
                    return;
                selected_license = static_cast<std::size_t>(index);
                update_licenses();
                if (auto* target = event.GetCurrentElement()) {
                    if (auto* document = target->GetOwnerDocument()) {
                        if (auto* scroller = document->GetElementById("nt-license-text-scroll"))
                            scroller->SetScrollTop(0);
                    }
                }
            });
        ok &= bind_callback(
            c, recorder, "shell_scroll_license",
            [this](Rml::DataModelHandle, Rml::Event& event, const Rml::VariantList& args) {
                if (!licenses_open || args.empty())
                    return;
                auto* target = event.GetCurrentElement();
                auto* document = target ? target->GetOwnerDocument() : nullptr;
                auto* scroller =
                    document ? document->GetElementById("nt-license-text-scroll") : nullptr;
                if (!scroller)
                    return;
                const auto direction = args[0].Get<int>();
                const auto amount = std::max(160.0f, scroller->GetClientHeight() * 0.8f);
                scroller->SetScrollTop(
                    std::max(0.0f, scroller->GetScrollTop() + (direction == 0 ? -amount : amount)));
            });
        ok &= bind_callback(c, recorder, "shell_open_debug", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::OpenDebugShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_close", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::CloseShellScreenCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_return_to_title", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(core::RuntimeShellCommand{
                                    core::RequestReturnToTitleShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_quit", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::RequestQuitShellCommand{}});
                            }));
        ok &= bind_callback(c, recorder, "shell_save_slot", callback([this](const auto& args) {
                                return gateway.action_save_slot(event_slot_number_arg(args, 0));
                            }));
        ok &= bind_callback(c, recorder, "shell_rollback",
                            callback([this](const auto&) { return gateway.action_rollback(); }));
        ok &=
            bind_callback(c, recorder, "shell_rollforward",
                          callback([this](const auto&) { return gateway.action_rollback(true); }));
        ok &=
            bind_callback(c, recorder, "shell_text_log_jump", callback([this](const auto& args) {
                              return gateway.action_text_log_jump(event_arg<std::string>(args, 0));
                          }));
        ok &= bind_callback(c, recorder, "shell_quicksave",
                            callback([this](const auto&) { return gateway.action_quicksave(); }));
        ok &= bind_callback(c, recorder, "shell_quickload",
                            callback([this](const auto&) { return gateway.action_quickload(); }));
        ok &= bind_callback(c, recorder, "shell_load_slot", callback([this](const auto& args) {
                                return gateway.action_load_slot(event_arg<std::string>(args, 0),
                                                                event_slot_number_arg(args, 1));
                            }));
        ok &=
            bind_callback(c, recorder, "shell_set_ui_scale", callback([this](const auto& args) {
                              return gateway.dispatch_shell_command(core::RuntimeShellCommand{
                                  core::SetRuntimeUiScaleShellCommand{event_arg<double>(args, 0)}});
                          }));
        ok &= bind_callback(
            c, recorder, "shell_set_text_scale", callback([this](const auto& args) {
                return gateway.dispatch_shell_command(core::RuntimeShellCommand{
                    core::SetRuntimeTextScaleShellCommand{event_arg<double>(args, 0)}});
            }));
        ok &= bind_callback(
            c, recorder, "shell_set_locale", callback([this](const auto& args) {
                return gateway.dispatch_shell_command(core::RuntimeShellCommand{
                    core::RequestRuntimeLocaleShellCommand{event_arg<std::string>(args, 0)}});
            }));
        const auto preference = [this](core::RuntimePlayerPreferenceChange change) {
            return gateway.dispatch_shell_command(core::RuntimeShellCommand{
                core::SetRuntimePlayerPreferenceShellCommand{std::move(change)}});
        };
        const auto binding_slot = [preference](const auto& args, core::InputBindingEditKind kind) {
            std::string action;
            bool gamepad;
            int slot;
            if (args.size() != 3 || !args[0].GetInto(action) || !args[1].GetInto(gamepad) ||
                !args[2].GetInto(slot) || slot < 0 || slot > 1)
                return false;
            return preference(core::RuntimeInputBindingEdit{kind, std::move(action), gamepad,
                                                            static_cast<std::uint32_t>(slot)});
        };
        ok &= bind_callback(c, recorder, "shell_capture_binding",
                            callback([binding_slot](const auto& args) {
                                return binding_slot(args, core::InputBindingEditKind::Capture);
                            }));
        ok &= bind_callback(c, recorder, "shell_clear_binding",
                            callback([binding_slot](const auto& args) {
                                return binding_slot(args, core::InputBindingEditKind::ClearSlot);
                            }));
        ok &= bind_callback(
            c, recorder, "shell_reset_action", callback([preference](const auto& args) {
                std::string action;
                return args.size() == 1 && args[0].GetInto(action) &&
                       preference(core::RuntimeInputBindingEdit{
                           core::InputBindingEditKind::ResetAction, std::move(action)});
            }));
        ok &= bind_callback(c, recorder, "shell_reset_bindings",
                            callback([preference](const auto& args) {
                                return args.empty() && preference(core::RuntimeInputBindingEdit{
                                                           core::InputBindingEditKind::ResetAll});
                            }));
        ok &= bind_callback(
            c, recorder, "shell_cancel_capture", callback([preference](const auto& args) {
                return args.empty() && preference(core::RuntimeInputBindingEdit{
                                           core::InputBindingEditKind::CancelCapture});
            }));
        ok &= bind_callback(
            c, recorder, "shell_set_volume", callback([preference](const auto& args) {
                using Bus = core::RuntimeAudioVolumeBus;
                if (args.size() != 2)
                    return false;
                const auto name = event_arg<std::string>(args, 0);
                const std::array buses{std::pair{"master", Bus::Master},
                                       std::pair{"music", Bus::Music},
                                       std::pair{"ambience", Bus::Ambience},
                                       std::pair{"voice", Bus::Voice}, std::pair{"sfx", Bus::Sfx}};
                const auto bus = std::ranges::find_if(
                    buses, [&](const auto& entry) { return name == entry.first; });
                double volume;
                if (bus == buses.end() || !args[1].GetInto(volume) || !std::isfinite(volume) ||
                    volume < 0 || volume > 1)
                    return false;
                return preference(core::RuntimeAudioVolumeChange{bus->second, volume});
            }));
        ok &= bind_callback(c, recorder, "shell_set_reveal_speed",
                            callback([preference](const auto& args) {
                                double speed;
                                if (args.size() != 1 || !args[0].GetInto(speed) ||
                                    !std::isfinite(speed) || speed < 0.25 || speed > 4)
                                    return false;
                                return preference(core::RuntimeTextRevealSpeedChange{speed});
                            }));
        ok &= bind_callback(
            c, recorder, "shell_set_reveal_instant", callback([preference](const auto& args) {
                return args.empty() &&
                       preference(core::RuntimeTextRevealSpeedChange{core::InstantTextReveal{}});
            }));
        ok &= bind_callback(
            c, recorder, "shell_set_auto_delay", callback([preference](const auto& args) {
                double delay;
                if (args.size() != 1 || !args[0].GetInto(delay) || !std::isfinite(delay) ||
                    delay < 0 || delay > 10000 || std::floor(delay) != delay)
                    return false;
                return preference(
                    core::RuntimeAutoAdvanceDelayChange{static_cast<std::uint32_t>(delay)});
            }));
        ok &= bind_callback(
            c, recorder, "shell_set_playback_flag", callback([preference](const auto& args) {
                using Flag = core::RuntimePlaybackFlag;
                if (args.size() != 2)
                    return false;
                const auto name = event_arg<std::string>(args, 0);
                const std::array flags{
                    std::pair{"auto_wait_for_voice", Flag::AutoWaitForVoice},
                    std::pair{"sync_text_to_voice", Flag::SyncTextToVoice},
                    std::pair{"skip_unseen", Flag::SkipUnseen},
                    std::pair{"skip_after_choices", Flag::SkipAfterChoices},
                    std::pair{"touch_gestures_enabled", Flag::TouchGesturesEnabled}};
                const auto flag = std::ranges::find_if(
                    flags, [&](const auto& entry) { return name == entry.first; });
                bool enabled;
                if (flag == flags.end() || !args[1].GetInto(enabled))
                    return false;
                return preference(core::RuntimePlaybackFlagChange{flag->second, enabled});
            }));
        ok &= bind_callback(c, recorder, "shell_set_speech_blip_volume",
                            callback([preference](const auto& args) {
                                double volume = 1.0;
                                if (args.size() != 1 || !args[0].GetInto(volume) ||
                                    !std::isfinite(volume) || volume < 0.0 || volume > 1.0)
                                    return false;
                                return preference(core::RuntimeSpeechBlipVolumeChange{volume});
                            }));
        ok &= bind_callback(c, recorder, "shell_set_subtitle_enabled",
                            callback([preference](const auto& args) {
                                bool enabled = true;
                                if (args.size() != 1 || !args[0].GetInto(enabled))
                                    return false;
                                return preference(core::RuntimeSubtitleEnabledChange{enabled});
                            }));
        ok &= bind_callback(c, recorder, "shell_set_subtitle_scale",
                            callback([preference](const auto& args) {
                                double scale = 1.0;
                                if (args.size() != 1 || !args[0].GetInto(scale) ||
                                    !std::isfinite(scale) || scale < 0.5 || scale > 2.5)
                                    return false;
                                return preference(core::RuntimeSubtitleScaleChange{scale});
                            }));
        ok &= bind_callback(
            c, recorder, "shell_set_subtitle_bg_opacity", callback([preference](const auto& args) {
                double opacity = 0.65;
                if (args.size() != 1 || !args[0].GetInto(opacity) || !std::isfinite(opacity) ||
                    opacity < 0.0 || opacity > 1.0)
                    return false;
                return preference(core::RuntimeSubtitleBackgroundOpacityChange{opacity});
            }));
        ok &= bind_callback(c, recorder, "shell_set_subtitle_outline",
                            callback([preference](const auto& args) {
                                bool outline = true;
                                if (args.size() != 1 || !args[0].GetInto(outline))
                                    return false;
                                return preference(core::RuntimeSubtitleOutlineChange{outline});
                            }));
        ok &= bind_callback(
            c, recorder, "shell_set_voice_locale", callback([this, preference](const auto& args) {
                std::string locale;
                if (args.size() != 1 || !args[0].GetInto(locale) ||
                    (!locale.empty() &&
                     !std::ranges::any_of(projection.shell.voice_locales, [&](const auto& entry) {
                         return entry.locale == locale;
                     })))
                    return false;
                return preference(core::RuntimeVoiceLocaleChange{
                    locale.empty() ? std::nullopt : std::optional<std::string>{std::move(locale)}});
            }));
        ok &= bind_callback(c, recorder, "shell_confirm", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::ConfirmShellCommand{}});
                            }));
        ok &= bind_callback(
            c, recorder, "shell_profile_create", callback([this](const auto& args) {
                auto id = core::PlayerProfileId::create(event_arg<std::string>(args, 0));
                const auto source = event_arg<std::string>(args, 2);
                std::optional<core::PlayerProfileId> copy;
                if (!source.empty()) {
                    auto parsed = core::PlayerProfileId::create(source);
                    if (!parsed)
                        return false;
                    copy = std::move(parsed).value();
                }
                return id &&
                       gateway.dispatch_shell_command(
                           core::RuntimeShellCommand{core::CreateProfileShellCommand{
                               std::move(id).value(), event_arg<std::string>(args, 1), copy}});
            }));
        ok &= bind_callback(
            c, recorder, "shell_profile_switch", callback([this](const auto& args) {
                auto id = core::PlayerProfileId::create(event_arg<std::string>(args, 0));
                return id && gateway.dispatch_shell_command(core::RuntimeShellCommand{
                                 core::SwitchProfileShellCommand{std::move(id).value()}});
            }));
        ok &= bind_callback(
            c, recorder, "shell_profile_rename", callback([this](const auto& args) {
                auto id = core::PlayerProfileId::create(event_arg<std::string>(args, 0));
                return id && gateway.dispatch_shell_command(
                                 core::RuntimeShellCommand{core::RenameProfileShellCommand{
                                     std::move(id).value(), event_arg<std::string>(args, 1)}});
            }));
        ok &= bind_callback(
            c, recorder, "shell_profile_delete", callback([this](const auto& args) {
                auto id = core::PlayerProfileId::create(event_arg<std::string>(args, 0));
                return id && gateway.dispatch_shell_command(core::RuntimeShellCommand{
                                 core::DeleteProfileShellCommand{std::move(id).value()}});
            }));
        ok &= bind_callback(c, recorder, "shell_cancel", callback([this](const auto&) {
                                return gateway.dispatch_shell_command(
                                    core::RuntimeShellCommand{core::CancelShellCommand{}});
                            }));
        return ok;
    }
};

RuntimeUiDataModel::RuntimeUiDataModel(RuntimeUiActionGateway& action_gateway,
                                       PresentationParentResolver presentation_parent_resolver)
    : m_impl(std::make_unique<Impl>(action_gateway, std::move(presentation_parent_resolver)))
{
}

RuntimeUiDataModel::~RuntimeUiDataModel() { detach_all(); }

bool RuntimeUiDataModel::attach_context(Rml::Context& context)
{
    if (std::any_of(m_impl->handles.begin(), m_impl->handles.end(),
                    [&](const auto& value) { return value.context == &context; }))
        return true;
    auto constructor = context.CreateDataModel("noveltea");
    if (!constructor)
        return false;
    auto hud_state = std::make_unique<Impl::HudMountState>();
    SchemaRecorder recorder;
    SchemaRecorder* recorder_ptr = m_impl->schema.roots.empty() ? &recorder : nullptr;
    if (!m_impl->register_types(constructor, recorder_ptr) ||
        !bind_root(constructor, recorder_ptr, "project", &m_impl->projection.project) ||
        !bind_root(constructor, recorder_ptr, "gameplay", &m_impl->projection.gameplay) ||
        !bind_root(constructor, recorder_ptr, "shell", &m_impl->projection.shell) ||
        !bind_root(constructor, recorder_ptr, "profile", &m_impl->projection.profile) ||
        !bind_root(constructor, recorder_ptr, "hud", &hud_state->values) ||
        !bind_root(constructor, recorder_ptr, "hud_connected", &hud_state->connected) ||
        !bind_root(constructor, recorder_ptr, "activity_bounds", &hud_state->activity_bounds) ||
        !m_impl->register_callbacks(constructor, recorder_ptr)) {
        context.RemoveDataModel("noveltea");
        return false;
    }
    if (recorder_ptr)
        m_impl->schema = recorder.finalize();
    m_impl->handles.push_back({&context, constructor.GetModelHandle(), std::move(hud_state)});
    return true;
}

void RuntimeUiDataModel::detach_context(Rml::Context& context)
{
    context.RemoveDataModel("noveltea");
    std::erase_if(m_impl->handles, [&](const auto& value) { return value.context == &context; });
}

void RuntimeUiDataModel::detach_all()
{
    for (auto& record : m_impl->handles)
        if (record.context)
            record.context->RemoveDataModel("noveltea");
    m_impl->handles.clear();
}

void RuntimeUiDataModel::set_project(std::string title, std::string subtitle,
                                     std::string start_label)
{
    m_impl->projection.project.title = title.empty() ? "NovelTea" : std::move(title);
    m_impl->projection.project.subtitle = std::move(subtitle);
    m_impl->projection.project.start_label = start_label.empty() ? "Start" : std::move(start_label);
    m_impl->dirty_all();
}

void RuntimeUiDataModel::set_asset_manager(const assets::AssetManager* assets)
{
    m_impl->asset_manager = assets;
    m_impl->licenses_open = false;
}

void RuntimeUiDataModel::update_history_icons(Rml::ElementDocument* log)
{
    std::set<std::string> visible;
    std::set<Rml::Context*> changed_contexts;
    if (!m_impl->log_icons.empty() || !m_impl->dialogue_icons.empty() ||
        !m_impl->history_rml_paths.empty()) {
        for (const auto& handle : m_impl->handles) {
            auto* context = handle.context;
            const auto viewport = Rml::Rectanglei::FromSize(context->GetDimensions());
            for (int index = 0; index < context->GetNumDocuments(); ++index) {
                auto* document = context->GetDocument(index);
                Rml::ElementList images;
                document->GetElementsByTagName(images, "img");
                for (auto* image : images) {
                    const auto path =
                        image->GetAttribute<Rml::String>("data-nt-history-source", "");
                    if (path.empty())
                        continue;
                    if (image->HasAttribute("data-nt-history-log")) {
                        Rml::Rectanglei region;
                        const bool intersects = m_impl->log_visible && document == log &&
                                                log->IsVisible() && image->IsVisible(true) &&
                                                Rml::ElementUtilities::GetClippingRegion(
                                                    image, region, nullptr, true) &&
                                                region.Intersect(viewport).Width() > 0 &&
                                                region.Intersect(viewport).Height() > 0;
                        // The fixed em dimensions reserve the inline box without
                        // making RmlUi load every offscreen image during layout.
                        const auto source = intersects ? path : Rml::String{};
                        if (intersects)
                            visible.insert(path);
                        if (image->GetAttribute<Rml::String>("src", "") != source) {
                            image->SetAttribute("src", source);
                            changed_contexts.insert(context);
                        }
                    }
                    if (image->HasAttribute("data-nt-history-current-color")) {
                        if (const auto* property = image->GetProperty(Rml::PropertyId::Color)) {
                            const auto color = property->Get<Rml::Colourb>();
                            const auto* previous = image->GetLocalProperty("image-color");
                            if (!previous || previous->Get<Rml::Colourb>() != color) {
                                image->SetProperty(
                                    "image-color",
                                    color_attr({color.red, color.green, color.blue, color.alpha}));
                                changed_contexts.insert(context);
                            }
                        }
                    }
                }
            }
        }
    }
    if (visible != m_impl->visible_log_paths) {
        m_impl->visible_log_paths = std::move(visible);
        m_impl->reconcile_history();
    }
    for (auto* context : changed_contexts)
        context->Update();
    m_impl->reconcile_history_rml_paths();
    for (auto& [key, binding] : m_impl->history) {
        if (binding.pending && binding.pending->state() != assets::AssetRequestState::Pending) {
            if (binding.pending->state() == assets::AssetRequestState::Ready)
                binding.lease = std::move(*binding.pending).take_ready();
            binding.pending.reset();
        }
        if (binding.lease)
            binding.lease->mark_used_on_owner();
    }
}

void RuntimeUiDataModel::refresh_gameplay(const std::string& typed_notification,
                                          const core::CompiledProject* project,
                                          std::string_view locale)
{
    const auto* current = m_impl->gateway.view();
    if (!current) {
        clear_gameplay();
        return;
    }
    m_impl->dialogue_icons.clear();
    m_impl->dialogue_interrupt_actions.clear();
    m_impl->log_icons.clear();
    auto& out = m_impl->projection.gameplay;
    const auto& view = *current;
    const bool ui_hidden = out.ui_hidden;
    const bool auto_active = out.auto_advance_active;
    const bool skip_active = out.skip_active;
    const bool line_seen = out.current_line_seen;
    out = {};
    out.ui_hidden = ui_hidden;
    out.auto_advance_active = auto_active;
    out.skip_active = skip_active;
    out.current_line_seen = line_seen;
    out.available = true;
    out.mode = view.mode;
    out.title.clear();
    out.notification =
        typed_notification.empty() && view.interaction && view.interaction->notification
            ? *view.interaction->notification
            : typed_notification;
    out.can_continue = view.can_continue;
    out.active_text_available =
        (view.dialogue && view.dialogue->line && !view.dialogue->line->text.empty()) ||
        (view.room && !view.room->description.empty());
    out.scene_text_available = view.scene && view.scene->text && !view.scene->text->text.empty();
    out.room_description_available =
        !view.scene && !view.dialogue && view.room && !view.room->description.empty();

    if (view.scene && view.scene->choice) {
        const auto& choice = *view.scene->choice;
        for (std::size_t index = 0; index < choice.options.size(); ++index) {
            const auto& option = choice.options[index];
            std::optional<core::SeenContentId> seen_identity =
                index < view.scene->choice_seen_identities.size()
                    ? view.scene->choice_seen_identities[index]
                    : std::optional<core::SeenContentId>{
                          core::SeenSceneChoice{choice.scene, choice.step, option.option}};
            const bool seen = seen_identity && m_impl->seen_content.contains(*seen_identity);
            out.scene.choices.push_back({option.option.text(), option.label, option.enabled, seen,
                                         std::move(seen_identity)});
        }
    }
    if (view.dialogue && view.dialogue->choice) {
        const auto& choice = *view.dialogue->choice;
        for (std::size_t index = 0; index < choice.options.size(); ++index) {
            const auto& option = choice.options[index];
            std::optional<core::SeenContentId> seen_identity =
                index < view.dialogue->choice_seen_identities.size()
                    ? view.dialogue->choice_seen_identities[index]
                    : std::optional<core::SeenContentId>{
                          core::SeenDialogueChoice{choice.dialogue, option.edge}};
            const bool seen = seen_identity && m_impl->seen_content.contains(*seen_identity);
            out.dialogue.choices.push_back(
                {option.edge.text(), option.label, option.enabled, seen, std::move(seen_identity)});
        }
    }
    out.dialogue.available = view.dialogue.has_value();
    out.dialogue.foreground = view.dialogue && !view.scene;
    out.dialogue.line_available =
        view.dialogue && view.dialogue->line && !view.dialogue->line->text.empty();
    if (view.dialogue) {
        out.dialogue.id = view.dialogue->dialogue.text();
        out.dialogue.presentation_mode = view.dialogue->presentation_mode;
        const auto newest = view.dialogue->window_entries.empty()
                                ? 0
                                : view.dialogue->window_entries.back().entry.sequence;
        const auto project_entry = [&](const core::DialogueView::WindowEntry& value) {
            const auto& entry = value.entry;
            DialogueWindowEntryProjection projected;
            projected.available = true;
            projected.sequence = entry.sequence;
            projected.kind = entry.kind == core::DialogueWindowEntryKind::Line ? "line" : "choice";
            projected.is_current = value.is_current;
            projected.age = newest >= entry.sequence ? newest - entry.sequence : 0;
            if (entry.seen_tracking) {
                if (entry.kind == core::DialogueWindowEntryKind::Line) {
                    if (auto id = core::DialogueSegmentId::create(entry.item_id))
                        projected.seen_identity = core::resolve_seen_content_id(
                            core::SeenDialogueLine{entry.record_id, id.value()}, false,
                            entry.seen_key);
                } else if (auto id = core::DialogueEdgeId::create(entry.item_id)) {
                    projected.seen_identity = core::resolve_seen_content_id(
                        core::SeenDialogueChoice{entry.record_id, id.value()}, false,
                        entry.seen_key);
                }
            }
            projected.seen =
                projected.seen_identity && m_impl->seen_content.contains(*projected.seen_identity);
            projected.presentation_mode = entry.presentation_mode;
            projected.has_speaker = entry.speaker.has_value();
            projected.speaker_id = entry.speaker ? entry.speaker->text() : std::string{};
            projected.meta = core::PersistableValue{entry.meta};
            if (!value.is_current)
                projected.body_rml =
                    static_text_body_rml(entry.markup, value.text, m_impl->asset_manager, project,
                                         locale, m_impl->dialogue_icons);
            return projected;
        };
        for (const auto& entry : view.dialogue->window_entries)
            out.dialogue.window_entries.push_back(project_entry(entry));
        if (view.dialogue->previous_line)
            out.dialogue.previous_line = project_entry(*view.dialogue->previous_line);
        for (const auto& slot : view.dialogue->stage_slots) {
            DialogueStageSlotProjection projected;
            projected.id = slot.slot.text();
            projected.speaker_sync = slot.speaker_sync;
            projected.speaking = slot.speaking;
            if (slot.presentation) {
                projected.populated = true;
                projected.character_id = slot.presentation->character.text();
                projected.profile_id = slot.presentation->profile_id.text();
                projected.pose_id = slot.presentation->pose_id.text();
                projected.expression_id = slot.presentation->expression_id.text();
                projected.appearance_id = slot.presentation->appearance_id
                                              ? slot.presentation->appearance_id->text()
                                              : std::string{};
                switch (slot.presentation->position) {
                case core::compiled::ActorPosition::Left:
                    projected.position = "left";
                    break;
                case core::compiled::ActorPosition::Center:
                    projected.position = "center";
                    break;
                case core::compiled::ActorPosition::Right:
                    projected.position = "right";
                    break;
                case core::compiled::ActorPosition::Custom:
                    projected.position = "custom";
                    break;
                }
                projected.offset_x = slot.presentation->offset.x;
                projected.offset_y = slot.presentation->offset.y;
                projected.scale = slot.presentation->scale;
                projected.visible = slot.presentation->visible;
            }
            out.dialogue.stage_slots.push_back(std::move(projected));
        }
        for (const auto& slot : view.dialogue->media_slots) {
            DialogueMediaSlotProjection projected;
            projected.id = slot.slot.text();
            projected.visible = slot.visible;
            projected.populated = slot.content.has_value();
            if (slot.content) {
                std::visit(
                    [&](const auto& content) {
                        using T = std::decay_t<decltype(content)>;
                        if constexpr (std::is_same_v<T, core::compiled::DialogueImageMedia>) {
                            projected.kind = "image";
                            projected.asset_id = content.asset.text();
                        } else {
                            projected.kind = "character";
                            projected.character_id = content.character.text();
                            projected.profile_id = content.profile_id.text();
                            projected.pose_id = content.pose_id.text();
                            projected.expression_id = content.expression_id.text();
                            projected.appearance_id = content.appearance_id
                                                          ? content.appearance_id->text()
                                                          : std::string{};
                        }
                    },
                    *slot.content);
            }
            out.dialogue.media_slots.push_back(std::move(projected));
        }
        out.dialogue.manual_advance = view.dialogue->manual_advance;
        out.dialogue.can_previous = out.dialogue.foreground && view.dialogue->can_navigate_previous;
        out.dialogue.can_next = out.dialogue.foreground && view.dialogue->can_navigate_next;
        for (const auto& interrupt : view.dialogue->interrupts) {
            DialogueInterruptProjection projected;
            projected.id = interrupt.id.text();
            projected.label = interrupt.label;
            if (interrupt.icon) {
                projected.icon_url = "project|/" + interrupt.icon->text();
                projected.has_icon = true;
            }
            projected.enabled = out.dialogue.foreground && interrupt.enabled;
            projected.binding_hint = m_impl->resolve_binding_hint(interrupt.input_actions);
            projected.requires_payload = interrupt.payload_required;
            projected.hidden_from_built_in = interrupt.hide_from_built_in;
            m_impl->dialogue_interrupt_actions.push_back(interrupt.input_actions);
            out.dialogue.interrupts.push_back(std::move(projected));
        }
    }
    if (view.scene) {
        for (const auto& actor : view.scene->actors) {
            if (!actor.visible)
                continue;
            out.actors.push_back({actor.character.text(), actor_instance_text(actor.key),
                                  actor.pose.text(), actor.expression.text(),
                                  actor.presentation_complete});
        }
    }
    out.room.available = view.room.has_value();
    if (view.room) {
        for (const auto& exit : view.room->exits) {
            const auto [direction, glyph] = direction_presentation(exit.direction);
            out.room.exits.push_back({exit.exit.text(), exit.target.text(), std::string(direction),
                                      exit.label, exit.enabled, std::string(glyph)});
            out.room.has_enabled_exits |= exit.enabled;
        }
        for (const auto& placement : view.room->placements) {
            for (const auto& occupant : placement.occupants) {
                if (!occupant.visible)
                    continue;
                std::visit(
                    [&](const auto& subject) {
                        using Subject = std::decay_t<decltype(subject)>;
                        if constexpr (std::is_same_v<Subject,
                                                     core::compiled::CharacterInteractionSubject>) {
                            const auto id = subject.character.text();
                            out.room.objects.push_back(
                                {"character", id, placement.label.value_or(id), occupant.enabled,
                                 id_matches_selected(view.selected_subjects, subject.character)});
                        } else if constexpr (std::is_same_v<
                                                 Subject,
                                                 core::compiled::InteractableInteractionSubject>) {
                            const auto id = subject.interactable.text();
                            out.room.objects.push_back(
                                {"interactable", id, placement.label.value_or(id), occupant.enabled,
                                 id_matches_selected(view.selected_subjects,
                                                     subject.interactable)});
                        }
                    },
                    occupant.subject);
            }
        }
    }
    out.inventory.presented_key = view.inventory.presented_inventory_key;
    out.inventory.player_available = view.inventory.player_inventory_available;
    for (const auto& item : view.inventory.items) {
        if (!item.visible)
            continue;
        const auto* image =
            item.presentation.visual
                ? std::get_if<core::compiled::ImageVisual>(&*item.presentation.visual)
                : nullptr;
        out.inventory.items.push_back({
            item.interactable.text(),
            item.definition ? item.definition->text() : std::string{},
            core::compiled::inventory_ref_key(item.inventory),
            item.display_name,
            item.quantity,
            item.stackable,
            item.stack_limit.has_value(),
            item.stack_limit.value_or(0),
            image != nullptr,
            image ? image->image.text() : std::string{},
            item.presentation.material.has_value(),
            item.presentation.material ? item.presentation.material->text() : std::string{},
            item.enabled,
            item.visible,
            id_matches_selected(view.selected_subjects, item.interactable),
        });
    }
    out.interaction.has_selection = !view.selected_subjects.empty();
    if (view.selected_subjects.size() == 1) {
        const auto [kind, id] = subject_identity(view.selected_subjects.front());
        out.interaction.selected_subject_kind = kind;
        out.interaction.selected_subject_id = id;
    }
    out.interaction.verb_menu_open = view.verb_menu_open;
    if (view.verb_menu_open) {
        const auto& controls = view.room ? view.room->controls : view.inventory.controls;
        for (const auto& offer : view.verb_offers) {
            const auto control =
                std::find_if(controls.begin(), controls.end(),
                             [&](const auto& value) { return value.verb == offer.verb; });
            std::vector<std::string> binding_order;
            binding_order.reserve(offer.binding_order.size());
            for (const auto& slot : offer.binding_order)
                binding_order.push_back(slot.text());
            out.interaction.actions.push_back({offer.verb.text(), offer.slot.text(), offer.label,
                                               std::move(binding_order), offer.rank, offer.primary,
                                               control != controls.end() && control->enabled});
        }
    }

    const auto draft = m_impl->gateway.command_builder_draft();
    out.command_builder.active = view.command_builder.active;
    out.command_builder.occurrence =
        view.command_builder.occurrence ? view.command_builder.occurrence->number() : 0;
    out.command_builder.capture_revision = view.command_builder.capture_revision;
    if (view.command_builder.captured_subject) {
        const auto [kind, id] = subject_identity(*view.command_builder.captured_subject);
        out.command_builder.captured_subject_kind = kind;
        out.command_builder.captured_subject_id = id;
    }
    out.command_builder.verb_id = draft.verb_id;
    out.command_builder.label = draft.label;
    out.command_builder.binding_order = draft.binding_order;
    out.command_builder.bound_slots = draft.bound_slots;
    out.command_builder.focused_slot = draft.focused_slot;
    out.command_builder.complete = draft.complete;
    for (const auto& watched : view.command_builder.watched) {
        CommandBuilderWatchedProjection projected;
        const auto [kind, id] = subject_identity(watched.subject);
        projected.subject_kind = kind;
        projected.subject_id = id;
        projected.live = watched.live;
        projected.available = watched.available;
        projected.enabled = watched.enabled;
        projected.visible = watched.visible;
        projected.room_id = watched.effective_room ? watched.effective_room->text() : std::string{};
        for (const auto& trait : watched.traits)
            projected.traits.push_back(trait.text());
        for (const auto& offer : watched.offers)
            projected.offers.push_back(offer.verb.text());
        out.command_builder.watched.push_back(std::move(projected));
    }
    out.text_log.can_rollback = view.text_log.can_rollback;
    out.text_log.can_rollforward = view.text_log.can_rollforward;
    for (std::size_t i = 0; i < view.text_log.entries.size(); ++i) {
        const auto& entry = view.text_log.entries[i];
        out.text_log.entries.push_back(
            {static_cast<std::uint64_t>(i), text_log_kind(entry.kind), entry.speaker.has_value(),
             entry.speaker ? entry.speaker->text() : std::string{}, entry.text,
             static_text_body_rml(entry.markup, entry.text, m_impl->asset_manager, project, locale,
                                  m_impl->log_icons, true),
             std::to_string(entry.occurrence_id),
             std::ranges::find(view.text_log.jumpable_occurrences, entry.occurrence_id) !=
                 view.text_log.jumpable_occurrences.end()});
    }
    m_impl->reconcile_history();
    m_impl->dirty_all();
}

void RuntimeUiDataModel::clear_gameplay()
{
    m_impl->dialogue_icons.clear();
    m_impl->dialogue_interrupt_actions.clear();
    m_impl->log_icons.clear();
    m_impl->visible_log_paths.clear();
    m_impl->history.clear();
    m_impl->projection.gameplay = {};
    m_impl->dirty_all();
}

void RuntimeUiDataModel::set_gameplay_ui_hidden(bool hidden)
{
    if (m_impl->projection.gameplay.ui_hidden == hidden)
        return;
    m_impl->projection.gameplay.ui_hidden = hidden;
    for (auto& record : m_impl->handles)
        record.handle.DirtyVariable("gameplay");
}

void RuntimeUiDataModel::set_vn_playback_state(bool auto_active, bool skip_active, bool seen)
{
    auto& gameplay = m_impl->projection.gameplay;
    if (gameplay.auto_advance_active == auto_active && gameplay.skip_active == skip_active &&
        gameplay.current_line_seen == seen)
        return;
    gameplay.auto_advance_active = auto_active;
    gameplay.skip_active = skip_active;
    gameplay.current_line_seen = seen;
    for (auto& record : m_impl->handles)
        record.handle.DirtyVariable("gameplay");
}

void RuntimeUiDataModel::set_profile(const std::optional<RuntimeUiProfileValues>& values)
{
    using Value = core::PersistableValue;
    m_impl->seen_content = values ? values->seen_content : std::set<core::SeenContentId>{};
    auto& dialogue = m_impl->projection.gameplay.dialogue;
    const auto update_seen = [&](DialogueWindowEntryProjection& entry) {
        entry.seen = entry.seen_identity && m_impl->seen_content.contains(*entry.seen_identity);
    };
    for (auto& entry : dialogue.window_entries)
        update_seen(entry);
    update_seen(dialogue.previous_line);
    const auto update_choice_seen = [&](std::vector<ChoiceProjection>& choices) {
        for (auto& choice : choices)
            choice.seen =
                choice.seen_identity && m_impl->seen_content.contains(*choice.seen_identity);
    };
    update_choice_seen(dialogue.choices);
    update_choice_seen(m_impl->projection.gameplay.scene.choices);
    Value::Object properties;
    Value::Object unlocked;
    Value::Array unlocks;
    const auto kind_name = [](core::UnlockKind kind) -> std::string {
        switch (kind) {
        case core::UnlockKind::Cg:
            return "cg";
        case core::UnlockKind::Music:
            return "music";
        case core::UnlockKind::Ending:
            return "ending";
        case core::UnlockKind::Achievement:
            return "achievement";
        case core::UnlockKind::Custom:
            return "custom";
        }
        return {};
    };
    if (values) {
        for (const auto& [id, value] : values->properties)
            properties.emplace_back(id.text(), value);
        for (const auto& entry : values->unlocks) {
            unlocked.emplace_back(entry.id.text(), Value{entry.unlocked});
            unlocks.emplace_back(Value::Object{
                {"id", Value{entry.id.text()}},
                {"kind", Value{kind_name(entry.kind)}},
                {"title", Value{entry.title}},
                {"description", Value{entry.description}},
                {"has_asset", Value{entry.asset.has_value()}},
                {"asset_id", Value{entry.asset ? entry.asset->text() : std::string{}}},
                {"asset_url", Value{entry.asset_url}},
                {"unlocked", Value{entry.unlocked}},
            });
        }
    }
    m_impl->projection.profile = Value{Value::Object{
        {"available", Value{values.has_value()}},
        {"properties", Value{std::move(properties)}},
        {"unlocked", Value{std::move(unlocked)}},
        {"unlocks", Value{std::move(unlocks)}},
        {"seen_count", Value{static_cast<std::int64_t>(values ? values->seen_count : 0)}},
        {"pending_durable_flush", Value{values && values->pending_durable_flush}},
    }};
    for (auto& record : m_impl->handles) {
        record.handle.DirtyVariable("profile");
        record.handle.DirtyVariable("gameplay");
    }
}

void RuntimeUiDataModel::set_hud(Rml::Context& context, const core::PersistableValue* values,
                                 bool connected)
{
    const auto found = std::find_if(m_impl->handles.begin(), m_impl->handles.end(),
                                    [&](const auto& record) { return record.context == &context; });
    if (found == m_impl->handles.end() || !found->hud)
        return;
    static const core::PersistableValue empty{core::PersistableValue::Object{}};
    const auto& next = values ? *values : empty;
    bool values_changed = false;
    auto* current_fields = std::get_if<core::PersistableValue::Object>(&found->hud->values.value);
    const auto* next_fields = std::get_if<core::PersistableValue::Object>(&next.value);
    if (current_fields && next_fields &&
        std::ranges::equal(*current_fields, *next_fields, {},
                           &core::PersistableValue::Object::value_type::first,
                           &core::PersistableValue::Object::value_type::first)) {
        for (std::size_t index = 0; index < next_fields->size(); ++index)
            if ((*current_fields)[index].second != (*next_fields)[index].second) {
                (*current_fields)[index].second = (*next_fields)[index].second;
                values_changed = true;
            }
    } else if (found->hud->values != next) {
        found->hud->values = next;
        values_changed = true;
    }
    const bool connected_changed = found->hud->connected != connected;
    // RmlUi dirties whole root variables only.
    if (values_changed)
        found->handle.DirtyVariable("hud");
    if (connected_changed) {
        found->hud->connected = connected;
        found->handle.DirtyVariable("hud_connected");
    }
}

void RuntimeUiDataModel::set_activity_bounds(
    Rml::Context& context, const std::optional<core::compiled::NormalizedRect>& bounds)
{
    const auto found = std::find_if(m_impl->handles.begin(), m_impl->handles.end(),
                                    [&](const auto& record) { return record.context == &context; });
    if (found == m_impl->handles.end() || !found->hud)
        return;
    const auto next =
        bounds ? ActivityBoundsProjection{true, bounds->x, bounds->y, bounds->width, bounds->height}
               : ActivityBoundsProjection{};
    if (found->hud->activity_bounds == next)
        return;
    found->hud->activity_bounds = next;
    found->handle.DirtyVariable("activity_bounds");
}

void RuntimeUiDataModel::clear_hud(Rml::Context& context) { set_hud(context, nullptr, false); }

void RuntimeUiDataModel::set_gameplay_notification(const std::string& typed_notification,
                                                   const core::TypedRuntimeUIViewState* view)
{
    auto& value = m_impl->projection.gameplay.notification;
    value.clear();
    if (m_impl->projection.gameplay.available && view) {
        value = typed_notification.empty() && view->interaction && view->interaction->notification
                    ? *view->interaction->notification
                    : typed_notification;
    }
    m_impl->dirty_all();
}

void RuntimeUiDataModel::set_shell(const core::RuntimeShellViewState& view,
                                   const std::vector<std::string>& thumbnail_urls)
{
    auto& out = m_impl->projection.shell;
    out = {};
    out.available = true;
    out.screen = shell_screen_name(view.screen);
    const bool log_visible = view.screen == core::RuntimeShellScreen::TextLog;
    if (log_visible != m_impl->log_visible) {
        m_impl->log_visible = log_visible;
        m_impl->visible_log_paths.clear();
        m_impl->reconcile_history();
    }
    const bool opening_licenses = view.screen == core::RuntimeShellScreen::Licenses;
    if (opening_licenses && !m_impl->licenses_open) {
        m_impl->license_catalog = m_impl->asset_manager
                                      ? RuntimeLicenseCatalog::load(*m_impl->asset_manager)
                                      : RuntimeLicenseCatalog{};
        m_impl->selected_license = 0;
    }
    m_impl->licenses_open = opening_licenses;
    out.game_active = view.game_active;
    out.profiles_allow_multiple = view.profiles_allow_multiple;
    if (view.profiles_allow_multiple)
        for (const auto& profile : view.profiles)
            out.profiles.push_back({profile.id.text(), profile.label, profile.active});
    out.status = view.status;
    out.settings.ui_scale = {view.accessibility.ui_scale.enabled, view.settings.ui_scale(),
                             view.accessibility.ui_scale.minimum,
                             core::RuntimeUserSettings::default_ui_scale,
                             view.accessibility.ui_scale.maximum};
    out.settings.text_scale = {view.accessibility.text_scale.enabled, view.settings.text_scale(),
                               view.accessibility.text_scale.minimum,
                               core::RuntimeUserSettings::default_text_scale,
                               view.accessibility.text_scale.maximum};
    const auto& preferences = view.settings.preferences();
    const auto& volumes = preferences.volumes;
    out.settings.volumes = {volumes.master, volumes.music, volumes.ambience, volumes.voice,
                            volumes.sfx};
    if (const auto* speed = std::get_if<double>(&preferences.text_reveal_speed))
        out.settings.text_reveal_speed = *speed;
    else
        out.settings.text_reveal_instant = true;
    out.settings.auto_advance_delay_ms = preferences.auto_advance_delay_ms;
    out.settings.auto_wait_for_voice = preferences.auto_wait_for_voice;
    out.settings.sync_text_to_voice = preferences.sync_text_to_voice;
    out.settings.speech_blip_volume = preferences.speech_blip_volume;
    out.settings.skip_unseen = preferences.skip_unseen;
    out.settings.skip_after_choices = preferences.skip_after_choices;
    out.settings.touch_gestures_enabled = preferences.touch_gestures_enabled;
    out.settings.subtitles_enabled = preferences.subtitles.enabled;
    out.settings.subtitle_scale = preferences.subtitles.scale;
    out.settings.subtitle_background_opacity = preferences.subtitles.background_opacity;
    out.settings.subtitle_outline = preferences.subtitles.outline;
    out.settings.voice_locale = preferences.voice_locale.value_or("");
    const auto keyboard_name = [](const core::DesktopInputBinding& token) -> std::string {
        if (const auto* key = std::get_if<core::StageControllerKey>(&token))
            return std::string(core::stage_controller_key_name(*key));
        return std::get<core::DesktopWheelBinding>(token) == core::DesktopWheelBinding::Up
                   ? "wheel_up"
                   : "wheel_down";
    };
    for (const auto& action : view.input_actions) {
        const auto binding =
            core::effective_input_binding(view.settings, view.input_actions, action.id);
        const auto keyboard = [&](std::size_t slot) -> std::string {
            return slot < binding.keyboard->size() ? keyboard_name((*binding.keyboard)[slot]) : "";
        };
        const auto gamepad = [&](std::size_t slot) -> std::string {
            return slot < binding.gamepad->size()
                       ? std::string(core::stage_controller_key_name((*binding.gamepad)[slot]))
                       : "";
        };
        out.settings.input_actions.push_back(
            {action.id, keyboard(0), keyboard(1), gamepad(0), gamepad(1)});
    }
    if (view.input_capture) {
        out.settings.capturing_input = true;
        out.settings.capture_action = view.input_capture->action;
        out.settings.capture_gamepad = view.input_capture->gamepad;
    }
    out.active_locale = view.locale.active_locale;
    out.locale_change_pending = view.locale_change_pending;
    if (view.locale_change_result) {
        out.locale_change_result = {
            .available = true,
            .succeeded = view.locale_change_result->succeeded,
            .requested_locale = view.locale_change_result->requested_locale,
            .diagnostic_code = view.locale_change_result->diagnostic_code,
            .message = view.locale_change_result->message,
        };
    }
    for (const auto& locale : view.locale.available_locales) {
        std::string font_family;
        for (const auto& family : locale.font_families) {
            if (!font_family.empty())
                font_family += ", ";
            font_family += family;
        }
        out.locales.push_back({.locale = locale.locale,
                               .native_name = locale.native_name,
                               .display_name = locale.display_name,
                               .right_to_left = locale.right_to_left,
                               .direction = locale.right_to_left ? "rtl" : "ltr",
                               .font_family = std::move(font_family),
                               .active = locale.locale == view.locale.active_locale});
    }
    for (const auto& locale : view.available_voice_locales)
        out.voice_locales.push_back({.locale = locale.locale,
                                     .native_name = locale.native_name,
                                     .display_name = locale.display_name,
                                     .right_to_left = locale.right_to_left,
                                     .direction = locale.right_to_left ? "rtl" : "ltr",
                                     .font_family = {},
                                     .active = preferences.voice_locale == locale.locale});
    if (view.checkpoint) {
        const auto& checkpoint = *view.checkpoint;
        auto& target = out.checkpoint;
        target.available = true;
        target.ready = checkpoint.readiness.can_capture();
        target.retained = checkpoint.retained_revision.has_value();
        target.retained_revision = checkpoint.retained_revision
                                       ? std::to_string(checkpoint.retained_revision->number())
                                       : std::string{};
        target.replay_structural_generations = checkpoint.replay_distance.structural_generations;
        target.replay_time_generations = checkpoint.replay_distance.time_generations;
        target.replay_play_time_ms =
            static_cast<std::uint64_t>(checkpoint.replay_distance.play_time.count());
        target.thumbnail_available = checkpoint.thumbnail_available;
        target.thumbnail_capture_pending = checkpoint.thumbnail_capture_pending;
        std::ostringstream summary;
        summary << (target.ready ? "Ready to capture" : "Capture blocked") << " · retained "
                << (target.retained ? target.retained_revision : "none") << " · replay distance "
                << target.replay_structural_generations << " structural / "
                << target.replay_time_generations << " time / " << target.replay_play_time_ms
                << " ms · thumbnail "
                << (target.thumbnail_capture_pending
                        ? "pending"
                        : (target.thumbnail_available ? "available" : "unavailable"));
        target.summary = summary.str();
    }
    for (std::size_t i = 0; i < view.slots.size(); ++i) {
        const auto& slot = view.slots[i];
        SaveSlotProjection target;
        target.kind = std::string(slot.slot.kind_name());
        target.number = slot.slot.number();
        target.label = slot.slot.display_label();
        target.occupied = slot.occupied;
        target.has_metadata = slot.metadata.has_value();
        target.detail = slot.occupied ? "Occupied" : "Empty";
        if (slot.metadata) {
            target.play_time_ms = static_cast<std::uint64_t>(slot.metadata->play_time.count());
            target.project_version = slot.metadata->project_version;
            target.detail = "Play time " + std::to_string(target.play_time_ms) + " ms · version " +
                            target.project_version;
        }
        target.thumbnail_available = slot.thumbnail.has_value();
        if (i < thumbnail_urls.size())
            target.thumbnail_url = thumbnail_urls[i];
        out.save_slots.push_back(std::move(target));
    }
    out.confirmation.active = view.confirmation.has_value();
    out.confirmation.prompt = view.confirmation ? view.confirmation->prompt : std::string{};
    if (opening_licenses)
        m_impl->update_licenses();
    m_impl->refresh_dialogue_interrupt_binding_hints();
    m_impl->dirty_all();
}

void RuntimeUiDataModel::clear_shell()
{
    m_impl->log_visible = false;
    m_impl->visible_log_paths.clear();
    m_impl->reconcile_history();
    m_impl->licenses_open = false;
    m_impl->projection.shell = {};
    m_impl->projection.shell.settings.ui_scale.value = core::RuntimeUserSettings::default_ui_scale;
    m_impl->projection.shell.settings.ui_scale.default_value =
        core::RuntimeUserSettings::default_ui_scale;
    m_impl->projection.shell.settings.text_scale.value =
        core::RuntimeUserSettings::default_text_scale;
    m_impl->projection.shell.settings.text_scale.default_value =
        core::RuntimeUserSettings::default_text_scale;
    m_impl->dirty_all();
}

const RuntimeUiDataModelSchema& RuntimeUiDataModel::registered_schema() const noexcept
{
    return m_impl->schema;
}

} // namespace noveltea::ui::rmlui
