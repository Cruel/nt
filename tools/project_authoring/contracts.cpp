#include "contracts.hpp"
#include "yaml_text_projection.hpp"
#include "embedded_contracts.hpp"
#include <generated/operations.hpp>
#include "localization_operations.hpp"
#include "source_analysis.hpp"

#include <jsoncons/json.hpp>
#include <jsoncons_ext/jsonschema/jsonschema.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace noveltea::authoring {
namespace {
// Preserve source key order so overwrites after record-key normalization match Zod.
using Json = jsoncons::ojson;
using Value = std::optional<Json>;
using CompiledSchema = jsoncons::jsonschema::json_schema<Json>;

std::string pointer_token(std::string_view token)
{
    std::string result;
    for (char c : token) {
        if (c == '~')
            result += "~0";
        else if (c == '/')
            result += "~1";
        else
            result += c;
    }
    return result;
}

std::optional<std::uint32_t> javascript_array_index(std::string_view key)
{
    // Object.keys() enumerates canonical array-index names first, in numeric order.
    if (key.empty() || (key.size() > 1 && key.front() == '0'))
        return std::nullopt;
    std::uint64_t number = 0;
    for (const auto digit : key) {
        if (digit < '0' || digit > '9')
            return std::nullopt;
        number = number * 10 + static_cast<unsigned>(digit - '0');
        if (number >= std::numeric_limits<std::uint32_t>::max())
            return std::nullopt;
    }
    return static_cast<std::uint32_t>(number);
}

std::string lua_dependency_key(const Json& target)
{
    // Match serializeLuaExplicitDependencyTarget: semantic fields, not JSON object ordering.
    const auto kind = target.at("kind").as<std::string>();
    Json fields = Json::array();
    fields.push_back(kind);
    if (kind == "record") {
        fields.push_back(target.at("collection"));
        fields.push_back(target.at("id"));
    } else if (kind == "property-value") {
        const auto& owner = target.at("owner");
        fields.push_back(owner.at("kind"));
        fields.push_back(owner.at("id"));
        fields.push_back(target.at("propertyId"));
    } else if (kind == "room-placement") {
        fields.push_back(target.at("roomId"));
        fields.push_back(target.at("placementId"));
    } else if (kind == "room-exit") {
        fields.push_back(target.at("roomId"));
        fields.push_back(target.at("exitId"));
    } else {
        throw std::runtime_error("Unknown explicit Lua dependency target kind: " + kind);
    }
    return fields.to_string();
}

const std::set<std::string> implemented_operations{"value.default",
                                                   "string.trim",
                                                   "string.utf16-length",
                                                   "lua.dependencies.unique",
                                                   "lua.dependencies.empty",
                                                   "animation.loop-range",
                                                   "animation.source-range",
                                                   "audio.loop-range",
                                                   "audio.cue-timing",
                                                   "asset.attachment-path",
                                                   "asset.validate",
                                                   "character.blink-range",
                                                   "character.blink-target",
                                                   "hotspot.bounds",
                                                   "hotspot.motion-track",
                                                   "material.application-parameter",
                                                   "material.shader-override",
                                                   "material.parameter-override",
                                                   "material.texture-override",
                                                   "scene.material-value",
                                                   "spatial.camera-id",
                                                   "spatial.model-node-visibility-count",
                                                   "spatial.model-playback-command",
                                                   "spatial.controller",
                                                   "spatial.activity-scope",
                                                   "spatial.light-bounds",
                                                   "spatial.light-patch",
                                                   "layout.contract-input",
                                                   "layout.state-shape",
                                                   "profile.property-default",
                                                   "property.default-unique",
                                                   "property.default-value",
                                                   "property.local-unique",
                                                   "property.local-value",
                                                   "trait.property",
                                                   "trait.definition",
                                                   "verb.qualified-pattern",
                                                   "verb.validate",
                                                   "workspace.trait-key",
                                                   "project.canonical-inventory",
                                                   "project.notice-path",
                                                   "project.notice-extension",
                                                   "export.localization-policy",
                                                   "export.android-profile",
                                                   "localization.locale-id",
                                                   "localization.lock-source",
                                                   "localization.pattern.plural",
                                                   "localization.pattern.select",
                                                   "localization.validate"};

bool safe_notice_path(std::string_view path)
{
    if (path.empty() || path.size() > 2048 || path.front() == '/' || path.front() == '\\' ||
        path.find_first_of(":\\") != std::string_view::npos)
        return false;
    static const std::set<std::string> blocked{".git",  ".hg",  ".svn", ".noveltea", "node_modules",
                                               "build", "dist", "out",  ".cache"};
    static const std::set<std::string> reserved_root{"project.yaml", ".gitignore", ".gitattributes",
                                                     ".gitmodules", "ntproject.json"};
    auto lower_path = std::string(path);
    std::transform(lower_path.begin(), lower_path.end(), lower_path.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (reserved_root.contains(lower_path))
        return false;
    std::size_t start = 0;
    while (start < path.size()) {
        const auto end = path.find('/', start);
        auto segment =
            std::string(path.substr(start, end == std::string_view::npos ? end : end - start));
        std::transform(segment.begin(), segment.end(), segment.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (segment.empty() || segment == "." || segment == ".." || blocked.contains(segment))
            return false;
        if (end == std::string_view::npos)
            return true;
        start = end + 1;
    }
    return false;
}

bool property_value_compatible(const Json& property, const Json& value)
{
    if (value.is_null())
        return property.at("nullable").as<bool>();
    const auto type = property.at("type").as<std::string>();
    if (type == "boolean")
        return value.is_bool();
    if (type == "integer")
        return value.is_number() && std::isfinite(value.as<double>()) &&
               std::trunc(value.as<double>()) == value.as<double>();
    if (type == "number")
        return value.is_number() && std::isfinite(value.as<double>());
    if (type == "string")
        return value.is_string();
    if (type == "message")
        return value.is_object() && value.size() == 1 && value.contains("$message") &&
               value.at("$message").is_string();
    if (type == "enum") {
        if (!value.is_string() || !property.contains("enumValues"))
            return false;
        for (const auto& option : property.at("enumValues").array_range())
            if (option == value)
                return true;
    }
    return false;
}

bool uniform_value_compatible(std::string_view type, const Json& value)
{
    if (value.is_null())
        return true;
    if (type == "bool")
        return value.is_bool();
    if (type == "float")
        return value.is_number() && std::isfinite(value.as<double>());
    if (type == "int")
        return value.is_number() && std::isfinite(value.as<double>()) &&
               std::trunc(value.as<double>()) == value.as<double>() &&
               std::abs(value.as<double>()) <= 16777216;
    const auto expected = type == "vec2" ? 2U : type == "vec3" ? 3U : 4U;
    if ((type == "vec2" || type == "vec3" || type == "vec4" || type == "color") &&
        value.is_array() && value.size() == expected) {
        for (const auto& member : value.array_range())
            if (!member.is_number() || !std::isfinite(member.as<double>()))
                return false;
        return true;
    }
    if (type == "color" && value.is_object() && value.size() == 4) {
        for (const auto* component : {"r", "g", "b", "a"})
            if (!value.contains(component) || !value.at(component).is_number() ||
                !std::isfinite(value.at(component).as<double>()))
                return false;
        return true;
    }
    return false;
}

} // namespace

std::string trim_ecmascript(std::string value)
{
    // ECMAScript WhiteSpace + LineTerminator, not locale-dependent C isspace.
    static const std::vector<std::string> whitespace{"\x09",         "\x0a",         "\x0b",
                                                     "\x0c",         "\x0d",         " ",
                                                     "\xc2\xa0",     "\xe1\x9a\x80", "\xe2\x80\x80",
                                                     "\xe2\x80\x81", "\xe2\x80\x82", "\xe2\x80\x83",
                                                     "\xe2\x80\x84", "\xe2\x80\x85", "\xe2\x80\x86",
                                                     "\xe2\x80\x87", "\xe2\x80\x88", "\xe2\x80\x89",
                                                     "\xe2\x80\x8a", "\xe2\x80\xa8", "\xe2\x80\xa9",
                                                     "\xe2\x80\xaf", "\xe2\x81\x9f", "\xe3\x80\x80",
                                                     "\xef\xbb\xbf"};
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& space : whitespace) {
            if (value.starts_with(space)) {
                value.erase(0, space.size());
                changed = true;
            }
            if (value.ends_with(space)) {
                value.resize(value.size() - space.size());
                changed = true;
            }
        }
    }
    return value;
}

namespace {

Json embedded_document()
{
    std::string bytes;
    for (const auto chunk : contract_chunks)
        bytes.append(chunk);
    return Json::parse(bytes);
}

struct Contracts {
    struct StringHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view value) const noexcept
        {
            return std::hash<std::string_view>{}(value);
        }
    };

    Json document = embedded_document();
    std::map<std::string, CompiledSchema> validators;
    // These pointers remain stable: the embedded document is never mutated after construction.
    std::unordered_map<std::string, const Json*, StringHash, std::equal_to<>> nodes;
    std::map<std::string, std::vector<Diagnostic>> root_support_diagnostics;

    const Json& node(std::string_view id) const
    {
        const auto found = nodes.find(id);
        if (found == nodes.end())
            throw std::runtime_error("Unknown native schema node: " + std::string(id));
        return *found->second;
    }

    void check_support(const std::string& id, std::set<std::string>& seen,
                       std::vector<Diagnostic>& errors) const
    {
        if (!seen.insert(id).second)
            return;
        const auto& current = node(id);
        for (const auto& op : current.at("operations").array_range()) {
            const auto name = op.at("id").as<std::string>();
            if (!implemented_operations.contains(name))
                errors.push_back({"", "contract.unsupported_operation",
                                  "Native operation is registered but not implemented: " + name});
        }
        for (const auto& child : current.at("children").object_range())
            check_support(child.value().as<std::string>(), seen, errors);
    }

    Contracts()
    {
        if (document.at("schema") != "noveltea.native-authoring-contracts")
            throw std::runtime_error("Invalid embedded contract identity");
        auto options = jsoncons::jsonschema::evaluation_options{}.require_format_validation(true);
        nodes.reserve(document.at("nodes").size());
        for (const auto& item : document.at("nodes").object_range()) {
            const auto id = std::string(item.key());
            const auto& node = item.value();
            nodes.emplace(id, &node);
            if (node.contains("validation"))
                validators.emplace(
                    id, jsoncons::jsonschema::make_json_schema(node.at("validation"), options));
            std::size_t index = 0;
            for (const auto& step : node.at("steps").array_range()) {
                if (step.contains("validation"))
                    validators.emplace(
                        id + ":" + std::to_string(index),
                        jsoncons::jsonschema::make_json_schema(step.at("validation"), options));
                ++index;
            }
        }
        for (const auto& id : implemented_operations) {
            if (std::none_of(generated::operations.begin(), generated::operations.end(),
                             [&](const auto& registration) { return registration.id == id; }))
                throw std::runtime_error("Native implementation has no generated registration: " +
                                         id);
        }
        for (const auto& root : document.at("roots").object_range()) {
            const auto id = root.value().as<std::string>();
            if (root_support_diagnostics.contains(id))
                continue;
            std::set<std::string> seen;
            auto& errors = root_support_diagnostics[id];
            check_support(id, seen, errors);
        }
    }
};

const Contracts& shared_contracts()
{
    // All source adapters and the validator consume the same immutable generated schema.
    static const Contracts contracts;
    return contracts;
}

// Select only tagged branches of an otherwise ordinary union. Gameplay Commands
// use z.union (rather than z.discriminatedUnion), and transfer/consume have an
// additional `mode` literal. Selecting by both tags is necessary to report an
// error at the offending nested field instead of at an unrelated alternative.
const Json& unwrapped_node(const Contracts& contracts, std::string id)
{
    for (unsigned int depth = 0; depth < 64; ++depth) {
        const auto& current = contracts.node(id);
        const auto type = current.at("type").as<std::string>();
        if (type == "lazy" || type == "optional" || type == "nullable" || type == "default")
            id = current.at("children").at("inner").as<std::string>();
        else if (type == "pipe")
            id = current.at("children").at("in").as<std::string>();
        else
            return current;
    }
    throw std::runtime_error("Union branch wrapper depth exceeded.");
}

struct UnionBranches {
    std::vector<std::string> ids;
    std::string invalid_tag;
};

UnionBranches tagged_union_branches(const Contracts& contracts, const Json& union_node,
                                    const Json& value)
{
    UnionBranches result;
    for (const auto& item : union_node.at("children").object_range())
        result.ids.push_back(item.value().as<std::string>());
    if (!value.is_object())
        return result;
    const auto original = result.ids;
    result.ids.clear();
    const auto append = [&](auto&& self, const std::string& id, unsigned depth) -> void {
        if (depth > 64 || result.ids.size() > 256)
            throw std::runtime_error("Nested tagged union exceeds native branch limit.");
        const auto& option = unwrapped_node(contracts, id);
        if (option.at("type") == "union") {
            for (const auto& child : option.at("children").object_range())
                self(self, child.value().as<std::string>(), depth + 1);
        } else {
            result.ids.push_back(id);
        }
    };
    for (const auto& id : original)
        append(append, id, 0);
    bool discriminated = false;
    for (const auto* tag : {"kind", "mode", "type", "waitKind", "ownerKind", "projection"}) {
        // Discriminators vary by authored union: Flow nodes use `type`, while
        // Gameplay Commands and Locations generally use `kind`. A tag only
        // selects a branch when every remaining alternative declares it.
        if (result.ids.empty())
            return result;
        bool all_tagged = true;
        for (const auto& id : result.ids) {
            const auto& branch = unwrapped_node(contracts, id);
            if (branch.at("type") != "object" || !branch.at("children").contains(tag) ||
                unwrapped_node(contracts, branch.at("children").at(tag).as<std::string>())
                        .at("type") != "literal") {
                all_tagged = false;
                break;
            }
        }
        if (!all_tagged)
            continue;
        discriminated = true;
        std::vector<std::string> matched;
        for (const auto& id : result.ids) {
            const auto& branch = unwrapped_node(contracts, id);
            const auto tag_id = branch.at("children").at(tag).as<std::string>();
            const auto& field = contracts.node(tag_id);
            const auto& literal = unwrapped_node(contracts, tag_id);
            // A sparse tagged union can deliberately omit its default
            // discriminator (e.g. layered-2d Profile or interval blink).
            // Only branches whose tag schema admits absence are candidates;
            // an explicit unknown tag must still fail closed.
            if (!value.contains(tag) &&
                (field.at("type") == "optional" || field.at("type") == "default")) {
                matched.push_back(id);
                continue;
            }
            for (const auto& option : literal.at("values").array_range())
                if (value.contains(tag) && option == value.at(tag)) {
                    matched.push_back(id);
                    break;
                }
        }
        if (matched.empty()) {
            result.ids.clear();
            result.invalid_tag = tag;
            return result;
        }
        result.ids = std::move(matched);
    }
    // Do not drop a nested union's wrapper (and its possible transforms) for
    // a non-discriminated union. Flatten only to select actual tagged variants.
    // Room mounts use mutually exclusive structural discriminants instead
    // of a literal kind. Select the declared owner branch even when its
    // nested camera or node has an invalid field.
    if (!discriminated && result.ids.size() == 2 &&
        value.contains("inline") != value.contains("stage")) {
        const char* key = value.contains("inline") ? "inline" : "stage";
        std::vector<std::string> matching;
        for (const auto& id : result.ids) {
            const auto& branch = unwrapped_node(contracts, id);
            if (branch.at("type") == "object" && branch.at("children").contains(key))
                matching.push_back(id);
        }
        if (matching.size() == 1)
            return {std::move(matching), {}};
    }
    if (!discriminated)
        result.ids = original;
    return result;
}

bool layout_scalar_matches(std::string_view type, const Json& value)
{
    if (type == "boolean")
        return value.is_bool();
    if (type == "string")
        return value.is_string();
    if (type == "integer")
        return value.is_number() && std::isfinite(value.as<double>()) &&
               std::trunc(value.as<double>()) == value.as<double>();
    return type == "number" && value.is_number() && std::isfinite(value.as<double>());
}

bool layout_state_matches(const Json& shape, const Json& value, unsigned int depth = 0)
{
    if (depth > 128)
        return false;
    if (value.is_null())
        return shape.at("nullable") == true;
    const auto type = shape.at("type").as<std::string>();
    if (type == "array") {
        if (!value.is_array())
            return false;
        for (const auto& item : value.array_range())
            if (!layout_state_matches(shape.at("items"), item, depth + 1))
                return false;
        return true;
    }
    if (type == "object") {
        if (!value.is_object())
            return false;
        const auto& fields = shape.at("fields");
        for (const auto& item : value.object_range())
            if (!fields.contains(item.key()) ||
                !layout_state_matches(fields.at(item.key()).at("shape"), item.value(), depth + 1))
                return false;
        for (const auto& field : fields.object_range())
            if (field.value().at("required") == true && !value.contains(field.key()))
                return false;
        return true;
    }
    return layout_scalar_matches(type, value);
}

bool profile_lua_literal_matches(const Json& shape, const ProfileLuaLiteral& literal)
{
    using Kind = ProfileLuaLiteral::Kind;
    if (literal.kind == Kind::Null)
        return shape.contains("nullable") && shape.at("nullable") == true;
    const auto type = shape.at("type").as<std::string>();
    if (literal.kind == Kind::Boolean)
        return type == "boolean";
    if (literal.kind == Kind::String)
        return type == "string";
    if (literal.kind == Kind::Integer)
        return type == "number" || type == "integer";
    if (literal.kind == Kind::Number)
        return type == "number";
    if (type == "array") {
        for (const auto& [key, value] : literal.fields)
            if (key || !profile_lua_literal_matches(shape.at("items"), value))
                return false;
        return true;
    }
    if (type != "object")
        return false;
    const auto& fields = shape.at("fields");
    std::set<std::string> present;
    for (const auto& [key, value] : literal.fields) {
        if (!key || !fields.contains(*key) ||
            !profile_lua_literal_matches(fields.at(*key).at("shape"), value))
            return false;
        present.insert(*key);
    }
    for (const auto& field : fields.object_range())
        if (field.value().at("required") == true && !present.contains(std::string(field.key())))
            return false;
    return true;
}

class Validator {
    const Contracts& contracts_;
    std::size_t visits_ = 0;

    const Json& node(const std::string& id) const { return contracts_.node(id); }

    void issue(std::vector<Diagnostic>& errors, const std::string& path, std::string code,
               std::string message) const
    {
        errors.push_back({path, std::move(code), std::move(message)});
    }

    void structural(const std::string& key, const Json& value, const std::string& path,
                    std::vector<Diagnostic>& errors) const
    {
        auto found = contracts_.validators.find(key);
        if (found == contracts_.validators.end())
            return;
        found->second.validate(value, [&](const jsoncons::jsonschema::validation_message& message) {
            issue(errors, path + message.instance_location().string(),
                  "schema." + message.keyword(), message.message());
            return jsoncons::jsonschema::walk_result::advance;
        });
    }

    void operation(const Json& registration, Value& value, const std::string& path,
                   std::vector<Diagnostic>& errors) const
    {
        const auto id = registration.at("id").as<std::string>();
        if (id == "string.utf16-length") {
            if (!value || !value->is_string())
                return;
            std::size_t length = 0;
            for (unsigned char c : value->as<std::string>()) {
                if ((c & 0xc0) != 0x80)
                    length += c >= 0xf0 ? 2 : 1;
            }
            const auto& limits = registration.at("value");
            if (length < limits.at("minimum").as<std::size_t>() ||
                (!limits.at("maximum").is_null() &&
                 length > limits.at("maximum").as<std::size_t>()))
                issue(errors, path, "semantic.string.utf16-length",
                      "String length is outside the authored UTF-16 bounds.");
        } else if (id == "string.trim") {
            if (value && value->is_string())
                value = trim_ecmascript(value->as<std::string>());
        } else if (id.starts_with("localization.")) {
            if (value)
                apply_localization_operation(id, *value, path, errors);
        } else if (id == "lua.dependencies.empty") {
            if (!value)
                value = Json::parse(R"({"targets":[]})");
        } else if (id == "lua.dependencies.unique") {
            if (!value || !value->is_object() || !value->contains("targets") ||
                !value->at("targets").is_array())
                return;
            std::set<std::string> seen;
            std::size_t index = 0;
            for (const auto& target : value->at("targets").array_range()) {
                if (!seen.insert(lua_dependency_key(target)).second)
                    issue(errors, path + "/targets/" + std::to_string(index), "semantic." + id,
                          "Duplicate explicit Lua dependency target.");
                ++index;
            }
        } else if (id == "animation.loop-range") {
            if (value && value->is_object() && value->contains("loopRange") &&
                value->at("repeat") != "loop")
                issue(errors, path + "/loopRange", "semantic." + id,
                      "A loop range requires loop playback.");
        } else if (id == "animation.source-range") {
            if (value && value->is_object() &&
                value->at("endMs").as<std::int64_t>() <= value->at("startMs").as<std::int64_t>())
                issue(errors, path + "/endMs", "semantic." + id,
                      "Video source range end must be after its start.");
        } else if (id == "audio.loop-range") {
            if (value && value->is_object() &&
                value->at("endMs").as<double>() <= value->at("startMs").as<double>())
                issue(errors, path + "/endMs", "semantic." + id,
                      "Audio loop end must be after its start.");
        } else if (id == "audio.cue-timing") {
            if (value && value->is_object()) {
                if (value->contains("loopRange") && value->at("lifetime") != "desired-loop")
                    issue(errors, path + "/loopRange", "semantic." + id,
                          "Only desired looping audio accepts loopRange.");
                if (value->contains("startMs") && value->at("action") != "play" &&
                    value->at("action") != "fade-in")
                    issue(errors, path + "/startMs", "semantic." + id,
                          "Audio startMs requires playback.");
            }
        } else if (id == "asset.attachment-path") {
            if (value && value->is_string() && !safe_notice_path(value->as<std::string>()))
                issue(errors, path, "semantic." + id,
                      "Attachment must be a portable Project-contained path.");
        } else if (id == "verb.qualified-pattern") {
            if (value && value->is_string()) {
                const auto pattern = value->as<std::string>();
                if (pattern.size() < 2 || pattern.back() != '*' ||
                    pattern.find('*') != pattern.size() - 1)
                    issue(errors, path, "semantic." + id,
                          "Qualified subject patterns must contain exactly one trailing wildcard.");
            }
        } else if (id == "verb.validate") {
            if (!value || !value->is_object())
                return;
            const auto& data = *value;
            std::set<std::string> slot_ids;
            const auto& slots = data.at("slots");
            for (const auto& slot : slots.array_range())
                if (!slot_ids.insert(slot.at("id").as<std::string>()).second) {
                    issue(errors, path + "/slots", "semantic." + id,
                          "Verb slot IDs must be unique.");
                    break;
                }
            std::set<std::string> ordered;
            const auto& order = data.at("bindingOrder");
            bool valid_order = order.size() == slots.size();
            for (const auto& entry : order.array_range()) {
                const auto slot_id = entry.as<std::string>();
                if (!ordered.insert(slot_id).second || !slot_ids.contains(slot_id))
                    valid_order = false;
            }
            if (!valid_order)
                issue(errors, path + "/bindingOrder", "semantic." + id,
                      "Binding order must contain every Verb slot exactly once.");
            std::set<std::string> offer_ids;
            const auto& offers = data.at("offers");
            for (std::size_t i = 0; i < offers.size(); ++i) {
                const auto& offer = offers.at(i);
                if (!offer_ids.insert(offer.at("id").as<std::string>()).second)
                    issue(errors, path + "/offers", "semantic." + id,
                          "Verb Offer IDs must be unique.");
                if (!slot_ids.contains(offer.at("slotId").as<std::string>()))
                    issue(errors, path + "/offers/" + std::to_string(i) + "/slotId",
                          "semantic." + id, "Verb Offer slot must name a Verb slot.");
            }
            const auto validate_template = [&](const Json& text, const std::string& location,
                                               std::string_view name) {
                const auto& source = text.at("source");
                if (source.at("kind") != "inline")
                    return;
                const auto contents = source.at("text").as<std::string>();
                static const std::regex placeholder(R"(\{([^{}]*)\})");
                static const std::regex slot_pattern(R"(^[a-z][a-z0-9]*(?:-[a-z0-9]+)*$)");
                std::string remainder;
                std::size_t end = 0;
                for (std::sregex_iterator it(contents.begin(), contents.end(), placeholder), last;
                     it != last; ++it) {
                    const auto& match = *it;
                    remainder += contents.substr(end, match.position() - end);
                    const auto name_id = match.str(1);
                    if (!std::regex_match(name_id, slot_pattern) || !slot_ids.contains(name_id)) {
                        issue(errors, location, "semantic." + id,
                              std::string(name) + " placeholder '{" + name_id +
                                  "}' must name a valid Verb slot ID.");
                        return;
                    }
                    end = match.position() + match.length();
                }
                remainder += contents.substr(end);
                if (remainder.find_first_of("{}") != std::string::npos)
                    issue(errors, location, "semantic." + id,
                          std::string(name) + " placeholders must use the form {slot-id}.");
            };
            validate_template(data.at("completedCommandText"),
                              path + "/completedCommandText/source/text", "Completed-command");
            for (std::size_t i = 0; i < slots.size(); ++i)
                for (const auto* field : {"label", "prompt"})
                    validate_template(slots.at(i).at(field),
                                      path + "/slots/" + std::to_string(i) + "/" + field +
                                          "/source/text",
                                      "Slot text");
        } else if (id == "asset.validate") {
            if (!value || !value->is_object())
                return;
            const auto& data = *value;
            if (data.contains("attachments") && data.at("attachments").is_array()) {
                std::set<std::string> seen;
                for (std::size_t i = 0; i < data.at("attachments").size(); ++i) {
                    const auto& attachment = data.at("attachments").at(i);
                    if (!seen.insert(attachment.at("path").as<std::string>()).second)
                        issue(errors, path + "/attachments/" + std::to_string(i) + "/path",
                              "semantic." + id,
                              "Attachment file is already associated with this Asset.");
                }
            }
            const auto image = data.at("kind") == "image";
            const auto model = data.at("kind") == "model";
            if (model) {
                auto source = data.at("source").at("path").as<std::string>();
                std::transform(source.begin(), source.end(), source.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (!source.ends_with(".glb") && !source.ends_with(".gltf"))
                    issue(errors, path + "/source/path", "semantic." + id,
                          "Model Assets require a .glb or .gltf source.");
            }
            if (data.contains("modelBindings")) {
                if (!model)
                    issue(errors, path + "/modelBindings", "semantic." + id,
                          "Only Model Assets may declare Model Bindings.");
                std::set<std::string> keys;
                const auto& bindings = data.at("modelBindings");
                for (std::size_t i = 0; i < bindings.size(); ++i) {
                    const auto& binding = bindings.at(i);
                    const auto prefix = path + "/modelBindings/" + std::to_string(i);
                    if (!keys.insert(binding.at("bindingKey").as<std::string>()).second)
                        issue(errors, prefix + "/bindingKey", "semantic." + id,
                              "Model Binding key must be unique.");
                    bool ordinal = false;
                    if (binding.at("kind") == "node") {
                        ordinal = binding.at("scene").contains("occurrence");
                        for (const auto& part : binding.at("path").array_range())
                            ordinal |= part.contains("occurrence");
                    } else if (binding.at("kind") == "clip") {
                        ordinal = binding.at("clip").contains("occurrence");
                    } else if (binding.at("kind") == "morph") {
                        ordinal = binding.at("target").contains("ordinal");
                    } else {
                        ordinal = binding.at("sourceMaterial").contains("occurrence");
                    }
                    if (ordinal && !binding.contains("sourceRevision"))
                        issue(errors, prefix + "/sourceRevision", "semantic." + id,
                              "Ordinal Model Bindings require a pinned source revision.");
                }
            }
            if (data.contains("modelDependencies")) {
                if (!model)
                    issue(errors, path + "/modelDependencies", "semantic." + id,
                          "Only Model Assets may declare Model dependencies.");
                std::set<std::string> paths{data.at("source").at("path").as<std::string>()};
                const auto& dependencies = data.at("modelDependencies");
                for (std::size_t i = 0; i < dependencies.size(); ++i)
                    if (!paths.insert(dependencies.at(i).as<std::string>()).second)
                        issue(errors, path + "/modelDependencies/" + std::to_string(i),
                              "semantic." + id,
                              "Model dependency must be distinct from the source and other "
                              "dependencies.");
            }
            const auto has_metadata = !data.at("imageMetadata").is_null();
            if (image != has_metadata)
                issue(errors, path + "/imageMetadata", "semantic." + id,
                      image ? "Image metadata is required."
                            : "Only image assets may have image metadata.");
            if (data.contains("audioLoop")) {
                const auto& range = data.at("audioLoop");
                if (data.at("kind") != "audio")
                    issue(errors, path + "/audioLoop", "semantic." + id,
                          "Only audio Assets may have loop markers.");
                if (range.at("startMs").as<double>() >= range.at("endMs").as<double>())
                    issue(errors, path + "/audioLoop/endMs", "semantic." + id,
                          "Audio loop end must be after its start.");
                if (data.contains("preview") && data.at("preview").contains("durationSeconds") &&
                    range.at("endMs").as<double>() >
                        data.at("preview").at("durationSeconds").as<double>() * 1000.0)
                    issue(errors, path + "/audioLoop/endMs", "semantic." + id,
                          "Audio loop end exceeds cached duration.");
            }
        } else if (id == "hotspot.bounds") {
            if (!value || !value->is_object())
                return;
            const auto& bounds = *value;
            if (bounds.at("x").as<double>() + bounds.at("width").as<double>() > 1)
                issue(errors, path + "/width", "semantic." + id, "Rectangle exceeds image width.");
            if (bounds.at("y").as<double>() + bounds.at("height").as<double>() > 1)
                issue(errors, path + "/height", "semantic." + id,
                      "Rectangle exceeds image height.");
        } else if (id == "hotspot.motion-track") {
            if (!value || !value->is_object() || !value->contains("keyframes"))
                return;
            const auto& frames = value->at("keyframes");
            for (std::size_t i = 1; i < frames.size(); ++i)
                if (frames.at(i).at("timeMs").as<std::int64_t>() <=
                    frames.at(i - 1).at("timeMs").as<std::int64_t>())
                    issue(errors, path + "/keyframes/" + std::to_string(i) + "/timeMs",
                          "semantic." + id,
                          "Hotspot motion keyframe times must be strictly increasing.");
        } else if (id == "spatial.model-playback-command") {
            if (!value || !value->is_object() || !value->contains("action"))
                return;
            const auto& command = *value;
            const auto action = command.at("action").as<std::string>();
            const auto report = [&](std::string_view field, std::string_view message) {
                issue(errors, path + "/" + std::string(field), "semantic." + id,
                      std::string(message));
            };
            const bool clip_action =
                action == "play" || action == "pause" || action == "resume" || action == "seek";
            if (clip_action && !command.contains("clip"))
                report("clip", "Model action requires a clip.");
            if (action == "seek" && !command.contains("seconds"))
                report("seconds", "Model seek requires seconds.");
            const bool node_action = action == "override-node" || action == "clear-node-override" ||
                                     action == "set-node-visibility" ||
                                     action == "clear-node-visibility";
            if (node_action && !command.contains("node"))
                report("node", "Model action requires a node.");
            if (action == "override-node" && !command.contains("transform"))
                report("transform", "Model node override requires a transform.");
            if (action == "set-layer" && !command.contains("layer"))
                report("layer", "Model set-layer requires a layer.");
            if (command.contains("layer") && !clip_action && action != "stop" &&
                action != "set-layer")
                report("layer", "Unexpected Model layer field.");
            if (action != "play" && action != "set-layer")
                for (const auto* field : {"mode", "weight", "mask"})
                    if (command.contains(field))
                        report(field, "Layer policy requires play or set-layer.");
            if (command.contains("fadeMs") && command.at("fadeMs").as<double>() != 0 &&
                action != "play")
                report("fadeMs", "Model fade requires play.");
            const bool morph_action =
                action == "set-morph-weight" || action == "clear-morph-weight";
            if (morph_action && !command.contains("morphTarget"))
                report("morphTarget", "Model morph action requires a morph selector.");
            if (!morph_action && command.contains("morphTarget"))
                report("morphTarget", "Unexpected Model morph selector.");
            if (command.contains("morphWeight") != (action == "set-morph-weight"))
                report("morphWeight", "Only set-morph-weight requires a morph weight.");
            if (command.contains("visible") != (action == "set-node-visibility"))
                report("visible", "Only set-node-visibility requires a visibility value.");
        } else if (id == "character.blink-target") {
            if (value && value->is_object() &&
                value->contains("morphWeights") == value->contains("clip"))
                issue(errors, path, "semantic." + id,
                      "Blink requires exactly one morph or clip target.");
        } else if (id == "character.blink-range") {
            if (value && value->is_object() && value->contains("minIntervalMs") &&
                value->contains("maxIntervalMs") &&
                value->at("minIntervalMs").as<double>() > value->at("maxIntervalMs").as<double>())
                issue(errors, path + "/minIntervalMs", "semantic." + id,
                      "Minimum blink interval must not exceed maximum blink interval.");
        } else if (id == "spatial.model-node-visibility-count") {
            if (value && value->is_object() && value->size() > 512)
                issue(errors, path, "semantic." + id,
                      "Model node visibility supports at most 512 nodes.");
        } else if (id == "spatial.camera-id") {
            if (value && value->is_object() && value->contains("camera") && value->contains("id") &&
                value->at("id") == "inherit")
                issue(errors, path + "/id", "semantic." + id,
                      "Camera node ID 'inherit' is reserved for Room mount policy");
        } else if (id == "spatial.controller") {
            if (!value || !value->is_object())
                return;
            const auto check_type = [&](const Json& type, const std::string& location) {
                for (const auto& [kind, field] : {std::pair{"enum", "values"},
                                                  {"asset", "allowedKinds"},
                                                  {"text-style", "allowedStyles"}}) {
                    const auto applicable = type.at("type") == kind;
                    bool valid = !type.contains(field) && !applicable;
                    if (applicable && type.contains(field)) {
                        std::set<std::string> unique;
                        for (const auto& entry : type.at(field).array_range())
                            unique.insert(entry.as<std::string>());
                        valid = !unique.empty() && unique.size() == type.at(field).size();
                    }
                    if (!valid)
                        issue(errors, location + "/" + field, "semantic." + id,
                              "Type domain must be nonempty, unique and applicable.");
                }
            };
            if (value->contains("escapeBehavior") &&
                value->at("escapeBehavior") == "cancel-activity" &&
                (!value->contains("activityContract") ||
                 !value->at("activityContract").contains("allowCancel") ||
                 value->at("activityContract").at("allowCancel") != true))
                issue(errors, path + "/escapeBehavior", "semantic." + id,
                      "Cancel-activity requires a cancellable Activity Contract.");
            if (value->contains("activityContract")) {
                const auto& activity = value->at("activityContract");
                const auto base = path + "/activityContract";
                if (activity.at("outcomes").empty())
                    issue(errors, base + "/outcomes", "semantic." + id,
                          "Activity requires at least one named outcome.");
                if (activity.contains("inputs"))
                    for (const auto& field : activity.at("inputs").object_range())
                        check_type(field.value(), base + "/inputs/" + pointer_token(field.key()));
                for (const auto& field : activity.at("outcomes").object_range())
                    if (field.value().contains("payload"))
                        check_type(field.value().at("payload"),
                                   base + "/outcomes/" + pointer_token(field.key()) + "/payload");
            }
            for (const auto* key : {"dependencies", "inferredDependencies"})
                if (value->contains(key))
                    for (const auto& family : value->at(key).object_range()) {
                        std::set<std::string> unique;
                        for (const auto& entry : family.value().array_range()) {
                            const auto identity = entry.is_string() ? entry.as<std::string>()
                                                  : entry.contains("$ref")
                                                      ? entry.at("$ref").at("id").as<std::string>()
                                                      : entry.at("id").as<std::string>();
                            if (!unique.insert(identity).second) {
                                issue(errors, path + "/" + key + "/" + pointer_token(family.key()),
                                      "semantic." + id, "Duplicate Controller dependency.");
                                break;
                            }
                        }
                    }
        } else if (id == "spatial.light-patch") {
            if (value && value->is_object() && value->contains("innerConeAngleDeg") &&
                value->contains("outerConeAngleDeg") &&
                value->at("innerConeAngleDeg").as<double>() >
                    value->at("outerConeAngleDeg").as<double>())
                issue(errors, path + "/innerConeAngleDeg", "semantic." + id,
                      "Inner cone must not exceed outer cone.");
        } else if (id == "spatial.light-bounds") {
            if (!value || !value->is_object())
                return;
            const auto kind = value->at("kind").as<std::string>();
            const auto number = [&](const char* key, double fallback) {
                return value->contains(key) ? value->at(key).as<double>() : fallback;
            };
            if (kind == "directional" && number("shadowFar", 40) <= number("shadowNear", .1))
                issue(errors, path + "/shadowFar", "semantic." + id,
                      "Shadow far must exceed shadow near.");
            if (kind == "spot") {
                const auto outer = number("outerConeAngleDeg", 45);
                if (number("innerConeAngleDeg", 0) > outer)
                    issue(errors, path + "/innerConeAngleDeg", "semantic." + id,
                          "Inner cone must not exceed outer cone.");
                if (value->contains("castShadows") && value->at("castShadows") == true &&
                    (outer <= 0 || number("range", 10) <= number("shadowNear", .1)))
                    issue(errors, path + "/castShadows", "semantic." + id,
                          "Shadow-casting spot requires a positive outer cone and range beyond "
                          "shadow near.");
            }
        } else if (id == "spatial.activity-scope") {
            if (!value || !value->is_object() || !value->contains("nodes"))
                return;
            bool seen = false;
            const bool canvas = value->contains("space") && value->at("space") == "canvas-2d";
            if (canvas && value->contains("toneMapping"))
                issue(errors, path + "/toneMapping", "semantic." + id,
                      "Tone mapping requires World3D.");
            const auto visit = [&](const auto& self, const Json& nodes,
                                   const std::string& base) -> void {
                for (std::size_t i = 0; i < nodes.size(); ++i) {
                    const auto& node = nodes.at(i);
                    const auto location = base + "/" + std::to_string(i);
                    if (canvas && node.contains("light"))
                        issue(errors, location + "/light", "semantic." + id,
                              "Light requires World3D.");
                    if (node.contains("mesh")) {
                        const auto& mesh = node.at("mesh");
                        if (mesh.contains("transparent") && mesh.at("transparent") == true &&
                            mesh.contains("castShadows") && mesh.at("castShadows") == true)
                            issue(errors, location + "/mesh/castShadows", "semantic." + id,
                                  "Blend-only Mesh cannot cast shadows.");
                    }
                    if (node.contains("controller") &&
                        node.at("controller").contains("activityContract")) {
                        if (seen || !value->contains("space"))
                            issue(errors, location + "/controller/activityContract",
                                  "semantic." + id,
                                  "Only one Stage-owned node may declare an activity contract.");
                        seen = true;
                    }
                    if (node.contains("children"))
                        self(self, node.at("children"), location + "/children");
                }
            };
            visit(visit, value->at("nodes"), path + "/nodes");
        } else if (id == "material.application-parameter") {
            if (!value || !value->is_object())
                return;
            const auto& source = value->at("source");
            if (source.at("kind") == "literal" &&
                !uniform_value_compatible(value->at("type").as<std::string>(), source.at("value")))
                issue(errors, path + "/source/value", "semantic." + id,
                      "Literal value is incompatible with the Material parameter type.");
        } else if (id == "material.shader-override" || id == "material.parameter-override" ||
                   id == "material.texture-override") {
            if (value && value->is_object() && value->empty())
                issue(errors, path, "semantic." + id,
                      id == "material.shader-override"
                          ? "Custom shader override must select at least one source."
                      : id == "material.parameter-override"
                          ? "Material parameter override cannot be empty."
                          : "Material texture override cannot be empty.");
        } else if (id == "scene.material-value") {
            if (value && value->is_null())
                issue(errors, path, "semantic.scene.material-value",
                      "Occurrence Material Parameters require a concrete value.");
        } else if (id == "layout.contract-input") {
            if (!value || !value->is_object() || !value->contains("defaultValue"))
                return;
            const auto& input = *value;
            const auto& proposed = input.at("defaultValue");
            if (!(proposed.is_null()
                      ? input.at("nullable") == true
                      : layout_scalar_matches(input.at("type").as<std::string>(), proposed)))
                issue(errors, path + "/defaultValue", "semantic." + id,
                      "Layout input default must match its declared type and nullability.");
        } else if (id == "layout.state-shape") {
            if (value && value->is_object() && value->contains("defaultValue") &&
                !layout_state_matches(*value, value->at("defaultValue")))
                issue(errors, path + "/defaultValue", "semantic." + id,
                      "Layout state default must match its recursive State Shape.");
        } else if (id == "profile.property-default") {
            if (value && value->is_object() && !value->contains("defaultValue"))
                issue(errors, path + "/defaultValue", "semantic." + id,
                      "Profile Property requires a defaultValue.");
        } else if (id == "property.default-unique" || id == "property.local-unique") {
            if (!value || !value->is_array())
                return;
            std::set<std::string> seen;
            std::size_t index = 0;
            for (const auto& property : value->array_range()) {
                const auto property_id = property.at("id").as<std::string>();
                if (!seen.insert(property_id).second)
                    issue(errors, path + "/" + std::to_string(index) + "/id", "semantic." + id,
                          "Property is declared more than once on this owner.");
                ++index;
            }
        } else if (id == "property.default-value" || id == "property.local-value" ||
                   id == "trait.property") {
            if (!value || !value->is_object())
                return;
            const auto& property = *value;
            const auto type = property.at("type").as<std::string>();
            if (type == "enum") {
                if (!property.contains("enumValues") || property.at("enumValues").empty())
                    issue(errors, path + "/enumValues", "semantic." + id,
                          "Enum properties require at least one enum value.");
                else {
                    std::set<std::string> seen;
                    for (const auto& entry : property.at("enumValues").array_range())
                        if (!seen.insert(entry.as<std::string>()).second) {
                            issue(errors, path + "/enumValues", "semantic." + id,
                                  "Enum property values must be unique.");
                            break;
                        }
                }
            } else if (property.contains("enumValues")) {
                issue(errors, path + "/enumValues", "semantic." + id,
                      "enumValues is valid only for enum properties.");
            }
            const auto key = id == "property.local-value" ? "value" : "defaultValue";
            if (property.contains(key) && !property_value_compatible(property, property.at(key)))
                issue(errors, path + "/" + key, "semantic." + id,
                      "Property value does not match its declaration.");
        } else if (id == "trait.definition") {
            if (!value || !value->is_object())
                return;
            for (const auto* key : {"ownerKinds", "properties"}) {
                std::set<std::string> seen;
                for (const auto& entry : value->at(key).array_range()) {
                    const auto member = std::string(key) == "ownerKinds"
                                            ? entry.as<std::string>()
                                            : entry.at("id").as<std::string>();
                    if (!seen.insert(member).second) {
                        issue(errors, path + "/" + key, "semantic." + id,
                              std::string(key) == "ownerKinds"
                                  ? "Trait owner kinds must be unique."
                                  : "Trait properties must be unique.");
                        break;
                    }
                }
            }
        } else if (id == "workspace.trait-key") {
            if (!value || !value->is_object())
                return;
            for (const auto& trait : value->object_range()) {
                if (trait.value().at("id") != trait.key())
                    issue(errors, path + "/" + pointer_token(trait.key()) + "/id", "semantic." + id,
                          "Trait ID must match its map key.");
            }
        } else if (id == "project.canonical-inventory") {
            if (value && value->is_array() && value->size() == 1 &&
                (value->at(0).at("id") != "inventory" || value->at(0).at("label") != "Inventory"))
                issue(errors, path, "semantic." + id,
                      "Project Inventory must use the canonical inventory/Inventory identity.");
        } else if (id == "project.notice-path") {
            if (value && value->is_string() && !safe_notice_path(value->as<std::string>()))
                issue(errors, path, "semantic." + id, "Notice must have a safe Project path.");
        } else if (id == "project.notice-extension") {
            if (value && value->is_string()) {
                auto suffix = value->as<std::string>();
                std::transform(suffix.begin(), suffix.end(), suffix.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (!suffix.ends_with(".txt") && !suffix.ends_with(".md"))
                    issue(errors, path, "semantic." + id, "Notice must be .txt or .md.");
            }
        } else if (id == "export.localization-policy") {
            if (value && value->is_object()) {
                const auto& locales = value->at("locales");
                const auto& default_locale = value->at("defaultLocale");
                bool found = false;
                for (const auto& locale : locales.array_range())
                    found |= locale == default_locale;
                if (!found)
                    issue(errors, path + "/defaultLocale", "semantic." + id,
                          "Export default locale must be included in the export locale set.");
            }
        } else if (id == "export.android-profile") {
            if (value && value->is_object()) {
                const auto& profile = *value;
                const auto expected =
                    profile.at("architecture") == "arm64" ? "arm64-v8a" : "x86_64";
                if (profile.at("android").at("abi") != expected)
                    issue(errors, path + "/android/abi", "semantic." + id,
                          "Android architecture requires the matching ABI.");
                if ((profile.at("android").at("artifact") == "aab" ||
                     profile.at("android").at("artifact") == "both") &&
                    profile.at("buildFlavor") == "release" &&
                    profile.at("android").at("abi") != "arm64-v8a")
                    issue(errors, path + "/android/abi", "semantic." + id,
                          "Release AAB exports require the arm64-v8a ABI.");
            }
        } else {
            throw std::runtime_error("Native operation is not implemented: " + id);
        }
    }

public:
    explicit Validator(const Contracts& contracts) : contracts_(contracts) {}

    void parse(const std::string& id, Value& value, const std::string& path,
               std::vector<Diagnostic>& errors, std::size_t depth = 0)
    {
        if (++visits_ > 200000 || depth > 256) {
            issue(errors, path, "contract.limit", "Native certification traversal limit exceeded.");
            return;
        }
        const auto& current = node(id);
        const auto type = current.at("type").as<std::string>();
        const auto& children = current.at("children");
        auto descend = [&](const std::string& key, Value& nested, const std::string& nested_path) {
            parse(children.at(key).as<std::string>(), nested, nested_path, errors, depth + 1);
        };
        const auto before = errors.size();
        if (type == "default" && !value) {
            value = current.at("operations").at(0).at("value");
        } else if (type == "optional" && !value) {
            // Inner defaults/overwrites may materialize an omitted optional value.
            Value candidate;
            std::vector<Diagnostic> inner_errors;
            parse(children.at("inner").as<std::string>(), candidate, path, inner_errors, depth + 1);
            if (inner_errors.empty())
                value = std::move(candidate);
            for (const auto& error : inner_errors)
                if (error.code.starts_with("contract."))
                    errors.push_back(error);
        } else if (type == "nullable" && value && value->is_null()) {
        } else if (type == "lazy" || type == "default" || type == "optional" ||
                   type == "nullable") {
            descend("inner", value, path);
        } else if (type == "pipe") {
            descend("in", value, path);
            if (errors.size() == before)
                descend("out", value, path);
        } else if (type == "transform") {
            for (const auto& op : current.at("operations").array_range())
                operation(op, value, path, errors);
        } else if (type == "union") {
            const auto branches =
                tagged_union_branches(contracts_, current, value ? *value : Json::null());
            if (!branches.invalid_tag.empty()) {
                issue(errors, path + "/" + pointer_token(branches.invalid_tag),
                      "schema.discriminator", "Unknown or missing union discriminator.");
            } else if (value && branches.ids.size() == 1) {
                parse(branches.ids.front(), value, path, errors, depth + 1);
            } else {
                std::vector<Diagnostic> best;
                bool accepted = false;
                for (const auto& branch_id : branches.ids) {
                    auto candidate = value;
                    std::vector<Diagnostic> branch_errors;
                    parse(branch_id, candidate, path, branch_errors, depth + 1);
                    if (branch_errors.empty()) {
                        value = std::move(candidate);
                        accepted = true;
                        break;
                    }
                    if (best.empty() || branch_errors.size() < best.size())
                        best = std::move(branch_errors);
                }
                if (!accepted)
                    errors.insert(errors.end(), best.begin(), best.end());
            }
        } else if (!value) {
            issue(errors, path, "schema.required", "Required value is missing.");
        } else {
            // Record key and value nodes are validated below, with their own
            // source pointers. jsoncons reports patternProperties failures
            // against the parent mapping instead of the offending key.
            if (type != "record")
                structural(id, *value, path, errors);
            // A strict object's unknown-key issue must not hide a missing or
            // invalid *known* field. Zod reports both in one parse, and the
            // actionable nested field is important for Gameplay Commands.
            if (errors.size() != before && type != "object")
                return;
            // A wrong-type object has no children to traverse. `contains()` on
            // a scalar throws in jsoncons and obscures the offending pointer.
            if (type == "object" && !value->is_object())
                return;
            if (type == "object") {
                for (const auto& child : children.object_range()) {
                    const std::string key(child.key());
                    if (key == "$catchall")
                        continue;
                    Value nested;
                    if (value->contains(key))
                        nested = value->at(key);
                    descend(key, nested, path + "/" + pointer_token(key));
                    if (nested)
                        value->insert_or_assign(key, std::move(*nested));
                }
                std::vector<std::string> unknown;
                for (const auto& entry : value->object_range())
                    if (!children.contains(entry.key()))
                        unknown.emplace_back(entry.key());
                for (const auto& key : unknown) {
                    if (children.contains("$catchall")) {
                        Value nested = value->at(key);
                        descend("$catchall", nested, path + "/" + pointer_token(key));
                        if (nested)
                            value->insert_or_assign(key, std::move(*nested));
                    } else
                        value->erase(key);
                }
            } else if (type == "array" || type == "tuple") {
                if (!value->is_array()) {
                    issue(errors, path, "schema.type", "Expected array.");
                    return;
                }
                std::size_t fixed = children.size() - (children.contains("rest") ? 1 : 0);
                if (type == "tuple" && !children.contains("rest") && value->size() > fixed)
                    issue(errors, path, "schema.maxItems", "Too many tuple elements.");
                const auto count = type == "tuple" ? std::max(fixed, value->size()) : value->size();
                for (std::size_t index = 0; index < count; ++index) {
                    const auto key = type == "array" ? "element"
                                     : index < fixed ? std::to_string(index)
                                                     : "rest";
                    if (!children.contains(key))
                        continue;
                    Value nested;
                    if (index < value->size())
                        nested = value->at(index);
                    descend(key, nested, path + "/" + std::to_string(index));
                    if (nested && index < value->size())
                        value->at(index) = std::move(*nested);
                    else if (nested)
                        value->push_back(std::move(*nested));
                }
            } else if (type == "record") {
                if (!value->is_object()) {
                    issue(errors, path, "schema.type", "Expected object.");
                    return;
                }
                Json normalized = Json::object();
                std::vector<std::string> keys;
                keys.reserve(value->size());
                for (const auto& entry : value->object_range())
                    keys.emplace_back(entry.key());
                std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) {
                    const auto left = javascript_array_index(a);
                    const auto right = javascript_array_index(b);
                    return left ? (!right || *left < *right) : false;
                });
                for (const auto& key : keys) {
                    Value parsed_key = key;
                    descend("key", parsed_key, path + "/" + pointer_token(key));
                    Value nested = value->at(key);
                    descend("value", nested, path + "/" + pointer_token(key));
                    if (!parsed_key || !parsed_key->is_string()) {
                        issue(errors, path + "/" + pointer_token(key), "schema.key",
                              "Record key must normalize to a string.");
                    } else if (nested) {
                        // Like Zod, the last input key to normalize to a name wins.
                        normalized.insert_or_assign(parsed_key->as<std::string>(),
                                                    std::move(*nested));
                    }
                }
                if (errors.size() == before)
                    value = std::move(normalized);
            }
        }
        if (errors.size() != before)
            return;
        std::size_t index = 0;
        for (const auto& step : current.at("steps").array_range()) {
            if (step.contains("operation"))
                operation(step.at("operation"), value, path, errors);
            else if (value)
                structural(id + ":" + std::to_string(index), *value, path, errors);
            ++index;
        }
    }
};

struct SourceProjectionError : std::runtime_error {
    Diagnostic diagnostic;

    SourceProjectionError(std::string path, std::string code, std::string message)
        : std::runtime_error(message + " at " + path),
          diagnostic{std::move(path), std::move(code), what()}
    {
    }
};

// Leave leaf constraints to the normalized validator so diagnostics retain
// their semantic paths, including while an invalid working value is repaired.
Json expand_text(const Json& value, bool stage, const std::string& location)
{
    const auto invalid = [&] {
        throw SourceProjectionError(location, "authoring.yaml.text_content",
                                    "Expected literal text or a flat text mapping");
    };
    Json source = Json::object();
    const bool active = value.is_object() && value.contains("markup");
    if (active && value.at("markup") != "active-text")
        invalid();
    if (!value.is_object()) {
        source["kind"] = "inline";
        source["text"] = value;
    } else {
        const bool dependencies = value.contains("additionalDependencies");
        if (value.size() != 1u + active + dependencies)
            invalid();
        if (value.contains("text") && active && !dependencies) {
            source["kind"] = "inline";
            source["text"] = value.at("text");
        } else if (value.contains("localized") && !dependencies) {
            source["kind"] = "localized";
            source["key"] = value.at("localized");
        } else if (value.contains("lua") && !stage) {
            source["kind"] = "lua-expression";
            source["source"] = value.at("lua");
            if (dependencies) {
                const auto& extra = value.at("additionalDependencies");
                if (!extra.is_object() || !extra.contains("targets") || extra.at("targets").empty())
                    invalid();
                source["additionalDependencies"] = extra;
            }
        } else {
            invalid();
        }
    }
    Json result = Json::object();
    result["source"] = std::move(source);
    result["markup"] = active ? "active-text" : "plain";
    return result;
}

void compact_text(Json& value)
{
    if (!value.is_object() || !value.contains("source") || !value.contains("markup") ||
        value.size() != 2 || (value.at("markup") != "plain" && value.at("markup") != "active-text"))
        return;
    const auto& source = value.at("source");
    if (!source.is_object() || !source.contains("kind"))
        return;
    const bool active = value.at("markup") == "active-text";
    Json flat = Json::object();
    if (source.at("kind") == "inline" && source.size() == 2 && source.contains("text")) {
        if (!active) {
            auto literal = source.at("text");
            value = std::move(literal);
            return;
        }
        flat["text"] = source.at("text");
    } else if (source.at("kind") == "localized" && source.size() == 2 && source.contains("key")) {
        flat["localized"] = source.at("key");
    } else if (source.at("kind") == "lua-expression" && source.contains("source") &&
               source.size() == 2u + source.contains("additionalDependencies")) {
        flat["lua"] = source.at("source");
        if (source.contains("additionalDependencies")) {
            const auto& extra = source.at("additionalDependencies");
            const bool empty =
                extra.is_object() &&
                (extra.empty() || (extra.size() == 1 && extra.contains("targets") &&
                                   extra.at("targets").is_array() && extra.at("targets").empty()));
            if (!empty)
                flat["additionalDependencies"] = extra;
        }
    } else {
        return;
    }
    if (active)
        flat["markup"] = "active-text";
    value = std::move(flat);
}

class SparseSourceProjection {
    const Contracts& contracts_;
    const Json& defaults_;
    const std::string root_id_;
    const std::string family_kind_;
    const std::string condition_id_;
    const std::string text_id_;
    const std::string stage_text_id_;
    const bool accept_normalized_;

    static const Json& source_defaults(const Contracts& contracts, std::string_view family)
    {
        static const Json empty = Json::object();
        const auto& defaults = contracts.document.at("sourceDefaults");
        return defaults.contains(family) ? defaults.at(family) : empty;
    }

    const Json& node(std::string_view id) const { return contracts_.node(id); }

    Value fallback(const std::vector<std::string>& path) const
    {
        for (std::size_t prefix = path.size(); prefix > 0; --prefix) {
            std::string key;
            for (std::size_t i = 0; i < prefix; ++i) {
                if (i)
                    key += '.';
                key += path[i];
            }
            if (!defaults_.contains(key))
                continue;
            const Json* current = &defaults_.at(key);
            for (std::size_t i = prefix; i < path.size(); ++i) {
                if (!current->is_object() || !current->contains(path[i])) {
                    current = nullptr;
                    break;
                }
                current = &current->at(path[i]);
            }
            if (current)
                return *current;
        }
        return std::nullopt;
    }

    std::optional<std::pair<std::string, std::string>> reference_target(std::string_view id) const
    {
        const auto& references = contracts_.document.at("singleTargetReferences");
        if (!references.contains(id))
            return std::nullopt;
        const auto& reference = references.at(id);
        return std::pair{reference.at("key").as<std::string>(),
                         reference.at("target").as<std::string>()};
    }

    std::optional<std::string> union_choice(const Json& definition, const Json& value,
                                            const std::vector<std::string>& path,
                                            unsigned int depth, const std::string& location) const
    {
        const auto branches = tagged_union_branches(contracts_, definition, value);
        if (!branches.invalid_tag.empty())
            return std::nullopt;
        if (branches.ids.size() == 1)
            return branches.ids.front();
        // Sparse source unions can contain a bare reference where the effective
        // branch expects a $ref object. Validate the *projected* candidates,
        // not the bare source, just as the workspace's sparse YAML reader does.
        std::optional<std::string> selected;
        std::optional<SourceProjectionError> projection_error;
        for (const auto& id : branches.ids) {
            Value candidate = value;
            auto candidate_path = path;
            try {
                project(candidate, id, candidate_path, depth + 1, location);
            } catch (const SourceProjectionError& error) {
                if (!projection_error)
                    projection_error = error;
                continue;
            }
            Validator validator(contracts_);
            std::vector<Diagnostic> errors;
            validator.parse(id, candidate, "", errors);
            if (!errors.empty())
                continue;
            if (selected)
                throw std::runtime_error("Ambiguous sparse YAML union variant.");
            selected = id;
        }
        if (!selected && projection_error)
            throw *projection_error;
        return selected;
    }

    void project(Value& value, const std::string& id, std::vector<std::string>& path,
                 unsigned int depth, const std::string& location) const
    {
        if (depth > 128)
            throw std::runtime_error("Sparse source projection depth exceeded.");
        if (!value) {
            // An explicitly authored parent must not supply its optional
            // children's values from the parent's whole-object default.
            // Exact source overrides still apply to optional fields.
            if (node(id).at("type") == "optional") {
                std::string key;
                for (const auto& segment : path) {
                    if (!key.empty())
                        key += '.';
                    key += segment;
                }
                if (!defaults_.contains(key))
                    return;
            }
            value = fallback(path);
            // Generated omission defaults already describe normalized values,
            // not physical YAML authored by a user.
            if (value)
                return;
        }
        if (!value || value->is_null())
            return;
        if (id == text_id_ || id == stage_text_id_) {
            if (!accept_normalized_ || !value->is_object() || !value->contains("source"))
                value = expand_text(*value, id == stage_text_id_, location);
            return;
        }
        if (id == condition_id_ && value->is_string() && *value == "always") {
            value = Json::parse(R"({"kind":"always"})");
            return;
        }
        const auto& current = node(id);
        const auto kind = current.at("type").as<std::string>();
        const auto& children = current.at("children");
        if (kind == "lazy" || kind == "optional" || kind == "nullable" || kind == "default") {
            if (!value->is_null())
                project(value, children.at("inner").as<std::string>(), path, depth + 1, location);
            return;
        }
        if (kind == "pipe") {
            project(value, children.at("in").as<std::string>(), path, depth + 1, location);
            return;
        }
        if (const auto target = reference_target(id)) {
            if (!value->is_string()) {
                if (accept_normalized_)
                    return;
                throw SourceProjectionError(location, "authoring.yaml.single_target_ref_wrapper",
                                            "Expected a bare " + target->second + " reference");
            }
            Json reference = Json::object();
            reference[target->first] = target->second;
            reference["id"] = *value;
            Json expanded = Json::object();
            expanded["$ref"] = std::move(reference);
            value = std::move(expanded);
            return;
        }
        if (kind == "union") {
            if (const auto branch = union_choice(current, *value, path, depth, location))
                project(value, *branch, path, depth + 1, location);
            return;
        }
        if (kind == "object" && value->is_object()) {
            for (const auto& child : children.object_range()) {
                if (child.key() == "$catchall")
                    continue;
                Value member;
                if (value->contains(child.key()))
                    member = value->at(child.key());
                path.emplace_back(child.key());
                if (!member) {
                    const auto declared = fallback(path);
                    if (declared && declared->is_object()) {
                        if (declared->contains("$sibling")) {
                            const auto sibling = declared->at("$sibling").as<std::string>();
                            if (value->contains(sibling))
                                value->insert_or_assign(child.key(), value->at(sibling));
                            path.pop_back();
                            continue;
                        }
                        if (declared->contains("$variant")) {
                            const auto tag = declared->at("$variant").as<std::string>();
                            const auto& cases = declared->at("values");
                            if (value->contains(tag) && value->at(tag).is_string()) {
                                const auto selected = value->at(tag).as<std::string>();
                                if (cases.contains(selected))
                                    value->insert_or_assign(child.key(), cases.at(selected));
                            }
                            path.pop_back();
                            continue;
                        }
                    }
                }
                project(member, child.value().as<std::string>(), path, depth + 1,
                        location + "/" + pointer_token(child.key()));
                path.pop_back();
                if (member)
                    value->insert_or_assign(child.key(), *member);
            }
        } else if (kind == "array" && value->is_array()) {
            path.emplace_back("*");
            std::size_t index = 0;
            for (auto& entry : value->array_range()) {
                Value member = entry;
                project(member, children.at("element").as<std::string>(), path, depth + 1,
                        location + "/" + std::to_string(index++));
                if (member)
                    entry = *member;
            }
            path.pop_back();
        } else if (kind == "record" && value->is_object()) {
            path.emplace_back("*");
            for (auto& entry : value->object_range()) {
                Value member = entry.value();
                project(member, children.at("value").as<std::string>(), path, depth + 1,
                        location + "/" + pointer_token(entry.key()));
                if (member)
                    entry.value() = *member;
            }
            path.pop_back();
        }
    }

    // Patch candidates mix sparse fields and normalized subtrees. Text-only
    // expansion also serves indexing without filling defaults on other fields.
    void rewrite(Json& value, const std::string& id, std::vector<std::string>& path,
                 unsigned int depth, bool expand_text_only) const
    {
        if (depth > 128)
            throw std::runtime_error("Sparse source compaction depth exceeded.");
        if (value.is_null() ||
            (expand_text_only && !contracts_.document.at("textContentNodes").contains(id)))
            return;
        if (id == text_id_ || id == stage_text_id_) {
            if (expand_text_only) {
                try {
                    value = expand_text(value, id == stage_text_id_, "");
                } catch (const SourceProjectionError&) {
                    // Invalid working sources remain available for structural diagnostics.
                }
            } else {
                compact_text(value);
            }
            return;
        }
        const auto& current = node(id);
        const auto kind = current.at("type").as<std::string>();
        const auto& children = current.at("children");
        if (kind == "lazy" || kind == "optional" || kind == "nullable" || kind == "default") {
            rewrite(value, children.at("inner").as<std::string>(), path, depth + 1,
                    expand_text_only);
        } else if (kind == "pipe") {
            rewrite(value, children.at("in").as<std::string>(), path, depth + 1, expand_text_only);
        } else if (const auto target = reference_target(id)) {
            if (value.is_object() && value.size() == 1 && value.contains("$ref")) {
                const auto& ref = value.at("$ref");
                if (ref.is_object() && ref.size() == 2 && ref.contains(target->first) &&
                    ref.at(target->first) == target->second && ref.contains("id") &&
                    ref.at("id").is_string()) {
                    const auto identity = ref.at("id").as<std::string>();
                    value = identity;
                }
            }
        } else if (kind == "union") {
            if (const auto branch = union_choice(current, value, path, depth, ""))
                rewrite(value, *branch, path, depth + 1, expand_text_only);
        } else if (kind == "object" && value.is_object()) {
            for (const auto& child : children.object_range()) {
                if (child.key() == "$catchall" || !value.contains(child.key()))
                    continue;
                path.emplace_back(child.key());
                rewrite(value.at(child.key()), child.value().as<std::string>(), path, depth + 1,
                        expand_text_only);
                path.pop_back();
            }
        } else if (kind == "array" && value.is_array()) {
            path.emplace_back("*");
            for (auto& member : value.array_range())
                rewrite(member, children.at("element").as<std::string>(), path, depth + 1,
                        expand_text_only);
            path.pop_back();
        } else if (kind == "record" && value.is_object()) {
            path.emplace_back("*");
            for (auto& member : value.object_range())
                rewrite(member.value(), children.at("value").as<std::string>(), path, depth + 1,
                        expand_text_only);
            path.pop_back();
        }
    }

public:
    SparseSourceProjection(const Contracts& contracts, std::string_view family,
                           std::string_view contract, std::string_view kind,
                           bool accept_normalized = false)
        : contracts_(contracts), defaults_(source_defaults(contracts, family)),
          root_id_(contracts.document.at("roots").at(contract).as<std::string>()),
          family_kind_(kind),
          condition_id_(contracts.document.at("roots").at("Condition").as<std::string>()),
          text_id_(contracts.document.at("roots").at("TextContent").as<std::string>()),
          stage_text_id_(contracts.document.at("roots").at("StageTextContent").as<std::string>()),
          accept_normalized_(accept_normalized)
    {
    }

    Json project(Json source) const
    {
        if (!family_kind_.empty() && source.is_object() && source.contains("data") &&
            source.at("data").is_object() && !source.at("data").contains("kind"))
            source["data"].insert_or_assign("kind", family_kind_);
        Value value = std::move(source);
        std::vector<std::string> path;
        project(value, root_id_, path, 0, "");
        return std::move(*value);
    }

    void expand_text_fields(Json& source) const
    {
        std::vector<std::string> path;
        rewrite(source, root_id_, path, 0, true);
    }

    Json compact(Json source) const
    {
        std::vector<std::string> path;
        rewrite(source, root_id_, path, 0, false);
        return source;
    }

    // Only new physical mapping members are eligible. An already authored
    // member may carry a comment or deliberately spell out its default.
    void omit_new_defaults(Json& value, const Json* previous, const std::string& id,
                           std::vector<std::string>& path, unsigned int depth) const
    {
        if (depth > 128 || value.is_null())
            return;
        const auto& current = node(id);
        const auto kind = current.at("type").as<std::string>();
        const auto& children = current.at("children");
        if (kind == "lazy" || kind == "optional" || kind == "nullable" || kind == "default") {
            omit_new_defaults(value, previous, children.at("inner").as<std::string>(), path,
                              depth + 1);
        } else if (kind == "pipe") {
            omit_new_defaults(value, previous, children.at("in").as<std::string>(), path,
                              depth + 1);
        } else if (kind == "union") {
            if (const auto branch = union_choice(current, value, path, depth, ""))
                omit_new_defaults(value, previous, *branch, path, depth + 1);
        } else if (kind == "object" && value.is_object() && id != text_id_ &&
                   id != stage_text_id_ && !reference_target(id)) {
            for (const auto& child : children.object_range()) {
                if (child.key() == "$catchall" || !value.contains(child.key()))
                    continue;
                const auto* prior =
                    previous && previous->is_object() && previous->contains(child.key())
                        ? &previous->at(child.key())
                        : nullptr;
                const auto child_id = child.value().as<std::string>();
                path.emplace_back(child.key());
                auto declared = fallback(path);
                if (declared && declared->is_object() && declared->contains("$sibling")) {
                    const auto sibling = declared->at("$sibling").as<std::string>();
                    declared = value.contains(sibling) ? Value{value.at(sibling)} : std::nullopt;
                } else if (declared && declared->is_object() && declared->contains("$variant")) {
                    const auto tag = declared->at("$variant").as<std::string>();
                    const auto cases = declared->at("values");
                    declared = value.contains(tag) && value.at(tag).is_string() &&
                                       cases.contains(value.at(tag).as<std::string>())
                                   ? Value{cases.at(value.at(tag).as<std::string>())}
                                   : std::nullopt;
                }
                if (!prior && declared && child.key() != "id" && child.key() != "type" &&
                    child.key() != "kind") {
                    rewrite(*declared, child_id, path, depth + 1, false);
                    if (jsoncons::json::parse(declared->to_string()) ==
                        jsoncons::json::parse(value.at(child.key()).to_string())) {
                        value.erase(child.key());
                        path.pop_back();
                        continue;
                    }
                }
                omit_new_defaults(value.at(child.key()), prior, child_id, path, depth + 1);
                path.pop_back();
            }
        } else if (kind == "array" && value.is_array()) {
            path.emplace_back("*");
            std::size_t index = 0;
            for (auto& member : value.array_range()) {
                const Json* prior = nullptr;
                if (previous && previous->is_array()) {
                    if (member.is_object() && member.contains("id")) {
                        for (const auto& entry : previous->array_range()) {
                            if (entry.is_object() && entry.contains("id") &&
                                entry.at("id") == member.at("id")) {
                                prior = &entry;
                                break;
                            }
                        }
                        // A positional identity edit is indistinguishable from
                        // a replacement here. Prefer preserving authored fields
                        // (including possible comments) in that ambiguous case.
                        if (!prior && previous->size() == value.size())
                            prior = &previous->at(index);
                    } else if (index < previous->size()) {
                        prior = &previous->at(index);
                    }
                }
                omit_new_defaults(member, prior, children.at("element").as<std::string>(), path,
                                  depth + 1);
                ++index;
            }
            path.pop_back();
        } else if (kind == "record" && value.is_object()) {
            path.emplace_back("*");
            for (auto& member : value.object_range()) {
                const auto* prior =
                    previous && previous->is_object() && previous->contains(member.key())
                        ? &previous->at(member.key())
                        : nullptr;
                omit_new_defaults(member.value(), prior, children.at("value").as<std::string>(),
                                  path, depth + 1);
            }
            path.pop_back();
        }
    }

    Json compact_defaults(Json source, const Json* previous) const
    {
        std::vector<std::string> path;
        omit_new_defaults(source, previous, root_id_, path, 0);
        return source;
    }
};
} // namespace

const std::map<std::string, std::string>& record_contracts()
{
    static const std::map<std::string, std::string> contracts{
        {"animations", "AnimationsRecord"},
        {"archetypes", "ArchetypesRecord"},
        {"assets", "AssetsRecord"},
        {"characters", "CharactersRecord"},
        {"dialogues", "DialoguesRecord"},
        {"interactables", "InteractablesRecord"},
        {"interactions", "InteractionsRecord"},
        {"layouts", "LayoutsRecord"},
        {"maps", "MapsRecord"},
        {"materials", "MaterialsRecord"},
        {"rooms", "RoomsRecord"},
        {"stages", "StagesRecord"},
        {"compositions", "CompositionsRecord"},
        {"motion-tracks", "MotionTracksRecord"},
        {"scenes", "ScenesRecord"},
        {"scripts", "ScriptsRecord"},
        {"tests", "TestsRecord"},
        {"variables", "VariablesRecord"},
        {"verbs", "VerbsRecord"}};
    return contracts;
}

void expand_yaml_text_fields(Json& source, std::string_view family)
{
    const auto contract = family == "project.yaml" ? std::string("WorkspaceManifest")
                                                   : record_contracts().at(std::string(family));
    SparseSourceProjection(shared_contracts(), family, contract, "", true)
        .expand_text_fields(source);
}

std::vector<Diagnostic> validate_profile_lua_references(std::string_view manifest_json,
                                                        const SourceAnalysis& source)
{
    if (source.profile_references.empty() || manifest_json.empty())
        return {};
    const auto manifest = Json::parse(manifest_json);
    std::vector<Diagnostic> diagnostics;
    for (const auto& reference : source.profile_references) {
        std::string code, message;
        if (!manifest.contains(reference.collection) ||
            !manifest.at(reference.collection).contains(reference.id)) {
            code = "authoring.profile.lua_unknown_id";
            message =
                "Lua references undeclared " +
                std::string(reference.collection == "unlocks" ? "Unlock" : "Profile Property") +
                " '" + reference.id + "'.";
        } else if (reference.assigned_value &&
                   !profile_lua_literal_matches(manifest.at(reference.collection).at(reference.id),
                                                *reference.assigned_value)) {
            code = "authoring.profile.lua_literal_type";
            message = "Literal assignment does not match Profile Property '" + reference.id +
                      "' State Shape.";
        }
        if (!code.empty()) {
            Diagnostic issue{"", std::move(code), std::move(message)};
            issue.source_path = source.source_path;
            issue.line = reference.line;
            issue.column = reference.column;
            diagnostics.push_back(std::move(issue));
        }
    }
    return diagnostics;
}

ValidationResult validate_yaml_source(std::string_view contract, std::string_view source_json,
                                      std::string_view family)
{
    try {
        if (family.empty() && contract == "WorkspaceTypography")
            family = "typography.yaml";
        if (family.empty() && contract == "WorkspaceManifest")
            family = "project.yaml";
        const auto& contracts = shared_contracts();
        return validate_record(contract, SparseSourceProjection(contracts, family, contract, "")
                                             .project(Json::parse(source_json))
                                             .to_string());
    } catch (const SourceProjectionError& error) {
        return {false, {}, {error.diagnostic}};
    } catch (const std::exception& error) {
        return {false, {}, {{"", "source.projection", error.what()}}};
    }
}

std::string compact_yaml_references(std::string_view contract, std::string_view source_json,
                                    std::string_view family)
{
    const auto& contracts = shared_contracts();
    return SparseSourceProjection(contracts, family, contract, "", true)
        .compact(Json::parse(source_json))
        .to_string();
}

std::string normalize_effective_source_defaults(std::string_view contract, std::string_view family,
                                                std::string_view effective_json)
{
    return SparseSourceProjection(shared_contracts(), family, contract, "", true)
        .project(Json::parse(effective_json))
        .to_string();
}

std::string compact_new_yaml_defaults(std::string_view contract, std::string_view family,
                                      std::string_view source_json,
                                      std::string_view previous_source_json)
{
    const auto before = normalize_compaction_source(family, source_json);
    if (!before.accepted)
        return std::string(source_json);
    const auto previous = Json::parse(previous_source_json);
    auto candidate = SparseSourceProjection(shared_contracts(), family, contract, "", true)
                         .compact_defaults(Json::parse(source_json), &previous)
                         .to_string();
    const auto after = normalize_compaction_source(family, candidate);
    if (after.accepted &&
        jsoncons::json::parse(before.effective_json) == jsoncons::json::parse(after.effective_json))
        return candidate;
    return std::string(source_json);
}

ValidationResult validate_record(std::string_view contract, std::string_view source_json)
{
    ValidationResult result;
    try {
        const auto& contracts = shared_contracts();
        if (!contracts.document.at("roots").contains(contract)) {
            result.diagnostics.push_back({"", "contract.unknown", "Unknown generated contract."});
            return result;
        }
        Validator validator(contracts);
        const auto id = contracts.document.at("roots").at(contract).as<std::string>();
        result.diagnostics = contracts.root_support_diagnostics.at(id);
        if (!result.diagnostics.empty())
            return result;
        Value value = Json::parse(source_json);
        validator.parse(id, value, "", result.diagnostics);
        if (contract == "WorkspaceManifest" && result.diagnostics.empty() && value &&
            value->contains("settings") &&
            value->at("settings").contains("dialogueLineMetaShape")) {
            const auto& shape = value->at("settings").at("dialogueLineMetaShape");
            if (shape.at("type") != "object" || shape.at("nullable") == true)
                result.diagnostics.push_back(
                    {"/settings/dialogueLineMetaShape", "dialogue.meta.shape",
                     "Dialogue Line Meta Shape must be a non-nullable object shape."});
        }
        if (contract == "WorkspaceTrackedEditor" && value && value->is_object() &&
            value->contains("recordMetadata") && value->at("recordMetadata").is_object()) {
            for (const auto& collection : value->at("recordMetadata").object_range()) {
                const auto prefix = "/recordMetadata/" + pointer_token(collection.key());
                if (collection.key() == "__proto__")
                    result.diagnostics.push_back(
                        {prefix, "schema.record_key", "Prototype record metadata key is invalid."});
                if (collection.value().is_object())
                    for (const auto& record : collection.value().object_range())
                        if (record.key() == "__proto__")
                            result.diagnostics.push_back(
                                {prefix + "/__proto__", "schema.record_key",
                                 "Prototype record metadata key is invalid."});
            }
        }
        result.accepted = result.diagnostics.empty();
        if (result.accepted && value)
            result.effective_json = value->to_string();
    } catch (const std::exception& error) {
        result.diagnostics.push_back({"", "contract.failure", error.what()});
    }
    return result;
}

ValidationResult validate_dialogue_window_metadata(std::string_view normalized_record,
                                                   std::string_view normalized_manifest)
{
    ValidationResult result{true};
    try {
        const auto manifest = Json::parse(normalized_manifest);
        if (!manifest.contains("settings") ||
            !manifest.at("settings").contains("dialogueLineMetaShape"))
            return result;
        const auto& shape = manifest.at("settings").at("dialogueLineMetaShape");
        const auto record = Json::parse(normalized_record);
        const auto& data = record.at("data");
        const auto merge = [](Json target, const Json& scope) {
            if (scope.contains("meta"))
                for (const auto& item : scope.at("meta").object_range())
                    target[item.key()] = item.value();
            return target;
        };
        const auto dialogue = merge(Json(jsoncons::json_object_arg), data);
        const auto validate = [&](const Json& meta, std::string path) {
            if (!layout_state_matches(shape, meta)) {
                result.accepted = false;
                result.diagnostics.push_back(
                    {std::move(path), "dialogue.meta.shape",
                     "Inherited Dialogue Window metadata does not match dialogueLineMetaShape."});
            }
        };
        const auto& blocks = data.at("blocks");
        for (std::size_t index = 0; index < blocks.size(); ++index) {
            const auto& block = blocks.at(index);
            const auto path = "/data/blocks/" + std::to_string(index);
            const auto inherited = merge(dialogue, block);
            if (block.at("type") == "sequence") {
                const auto& segments = block.at("segments");
                for (std::size_t segment = 0; segment < segments.size(); ++segment) {
                    const auto& line = segments.at(segment);
                    if (line.at("type") == "line")
                        validate(merge(inherited, line),
                                 path + "/segments/" + std::to_string(segment) + "/meta");
                }
            } else if (block.at("type") == "choice" && data.contains("includeChoicesInWindow") &&
                       data.at("includeChoicesInWindow") == true) {
                validate(inherited, path + "/meta");
            }
        }
    } catch (const std::exception& error) {
        result.accepted = false;
        result.diagnostics.push_back({"/data", "dialogue.meta.validation", error.what()});
    }
    return result;
}

static ValidationResult validate_workspace_domain(std::string_view domain,
                                                  std::string_view source_json)
{
    ValidationResult result;
    try {
        const auto& contracts = shared_contracts();
        const auto root = contracts.document.at("roots").at("WorkspaceManifest").as<std::string>();
        const auto id = contracts.node(root).at("children").at(domain).as<std::string>();
        Validator validator(contracts);
        std::set<std::string> visited;
        contracts.check_support(id, visited, result.diagnostics);
        if (!result.diagnostics.empty())
            return result;
        Value value = Json::parse(source_json);
        validator.parse(id, value, "/" + std::string(domain), result.diagnostics);
        result.accepted = result.diagnostics.empty();
        if (result.accepted && value)
            result.effective_json = value->to_string();
    } catch (const std::exception& error) {
        result.diagnostics.push_back({"/" + std::string(domain), "contract.failure", error.what()});
    }
    return result;
}

ValidationResult validate_workspace_project_identity(std::string_view source_json)
{
    return validate_workspace_domain("project", source_json);
}

bool workspace_manifest_has_field(std::string_view field)
{
    const auto& contracts = shared_contracts();
    const auto root = contracts.document.at("roots").at("WorkspaceManifest").as<std::string>();
    return contracts.node(root).at("children").contains(field);
}

std::string structural_reference_rules_json()
{
    const auto& contracts = shared_contracts();
    return contracts.document.at("structuralReferenceRules").to_string();
}

ValidationResult validate_workspace_export_settings(std::string_view source_json)
{
    auto result = validate_workspace_domain("export", source_json);
    if (!result.accepted)
        return result;
    const auto& contracts = shared_contracts();
    const auto& metadata = contracts.document.at("scopedExportValidation");
    const auto lower_label = [&](std::string text) {
        text = trim_ecmascript(std::move(text));
        struct Point {
            unsigned int value;
            std::string bytes;
        };
        std::vector<Point> points;
        for (std::size_t offset = 0; offset < text.size();) {
            const auto first = static_cast<unsigned char>(text[offset]);
            const auto width = first < 0x80 ? 1u : first < 0xe0 ? 2u : first < 0xf0 ? 3u : 4u;
            unsigned int point = first & (width == 1   ? 0x7f
                                          : width == 2 ? 0x1f
                                          : width == 3 ? 0x0f
                                                       : 0x07);
            for (unsigned int n = 1; n < width; ++n)
                point = (point << 6) | (static_cast<unsigned char>(text.at(offset + n)) & 0x3f);
            points.push_back({point, text.substr(offset, width)});
            offset += width;
        }
        const auto in_ranges = [&](unsigned int point, const char* key) {
            for (const auto& range : metadata.at(key).array_range()) {
                if (point < range[0].as<unsigned int>())
                    return false;
                if (point <= range[1].as<unsigned int>())
                    return true;
            }
            return false;
        };
        std::string lower;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto point = points[i].value;
            // ECMAScript's default casing has one context-sensitive en-US rule: final sigma.
            if (point == 0x03a3) {
                bool before = false, after = false;
                for (auto j = i; j > 0;) {
                    const auto prior = points[--j].value;
                    if (in_ranges(prior, "caseIgnorableRanges"))
                        continue;
                    before = in_ranges(prior, "casedRanges");
                    break;
                }
                for (auto j = i + 1; j < points.size(); ++j) {
                    const auto next = points[j].value;
                    if (in_ranges(next, "caseIgnorableRanges"))
                        continue;
                    after = in_ranges(next, "casedRanges");
                    break;
                }
                lower += before && !after ? "ς" : "σ";
                continue;
            }
            const auto key = std::to_string(point);
            lower += metadata.at("unicodeLowercase").contains(key)
                         ? metadata.at("unicodeLowercase").at(key).as<std::string>()
                         : points[i].bytes;
        }
        return lower;
    };
    const auto settings = Json::parse(result.effective_json);
    std::map<std::string, std::size_t> ids, labels;
    const auto add = [&](std::string path, std::string code, std::string message) {
        result.diagnostics.push_back({std::move(path), std::move(code), std::move(message)});
    };
    std::size_t index = 0;
    for (const auto& policy : settings.at("assetMemoryPolicies").array_range()) {
        const auto base = "/export/assetMemoryPolicies/" + std::to_string(index);
        const auto id = policy.at("id").as<std::string>();
        const auto label = policy.at("label").as<std::string>();
        const auto [prior_id, unique_id] = ids.emplace(id, index);
        if (!unique_id)
            add(base + "/id", "authoring.asset-memory-policy.id.duplicate",
                "Asset memory policy ID '" + id + "' is already used by policy " +
                    std::to_string(prior_id->second + 1) + ".");
        const auto [prior_label, unique_label] = labels.emplace(lower_label(label), index);
        if (!unique_label)
            add(base + "/label", "authoring.asset-memory-policy.label.duplicate",
                "Asset memory policy name '" + label + "' duplicates policy " +
                    std::to_string(prior_label->second + 1) + ".");
        for (const auto& [warm, total, name] :
             {std::tuple{"warmPreparedCpuBytes", "preparedCpuBytes", "prepared CPU"},
              std::tuple{"warmGpuBytes", "gpuBytes", "GPU"},
              std::tuple{"warmAudioBytes", "audioBytes", "audio"}}) {
            const auto& overrides = policy.at("overrides");
            if (!overrides.contains(warm))
                continue;
            for (const auto& [target, title] :
                 {std::pair{"linux", "Desktop"}, {"android", "Android"}, {"web", "Web"}}) {
                const auto& baseline = metadata.at("memoryDefaults")
                                           .at(target)
                                           .at(policy.at("basePreset").as<std::string>());
                const auto ceiling = overrides.contains(total) ? overrides.at(total).as<double>()
                                                               : baseline.at(total).as<double>();
                if (overrides.at(warm).as<double>() <= ceiling)
                    continue;
                add(base + "/overrides/" + warm, "authoring.asset-memory-policy.warm.exceeds-total",
                    std::string(title) + " Warm " + name +
                        " ceiling must not exceed its total residency ceiling.");
                break;
            }
        }
        ++index;
    }
    index = 0;
    for (const auto& profile : settings.at("profiles").array_range()) {
        const auto& memory = profile.at("assetMemory");
        if (memory.at("kind").as<std::string>() == "policy" &&
            !ids.contains(memory.at("policyId").as<std::string>()))
            add("/export/profiles/" + std::to_string(index) + "/assetMemory/policyId",
                "authoring.asset-memory-policy.reference.missing",
                "Export profile '" + profile.at("label").as<std::string>() +
                    "' references missing asset memory policy '" +
                    memory.at("policyId").as<std::string>() + "'.");
        ++index;
    }
    std::sort(result.diagnostics.begin(), result.diagnostics.end(),
              [](const auto& a, const auto& b) {
                  return std::tie(a.code, a.path, a.severity, a.message) <
                         std::tie(b.code, b.path, b.severity, b.message);
              });
    return result;
}

ValidationResult normalize_inline_stage_data(std::string_view inline_json)
{
    ValidationResult result;
    try {
        auto stage = Json::parse(inline_json);
        stage.erase("id");
        stage.insert_or_assign("kind", "stage");
        stage.insert_or_assign("continuity", "room-local");
        const auto& nodes = stage.at("nodes");
        const auto has_camera = [&](const auto& self, const Json& list) -> bool {
            for (const auto& node : list.array_range())
                if (node.contains("camera") ||
                    (node.contains("children") && self(self, node.at("children"))))
                    return true;
            return false;
        };
        const auto has_root = [&](std::string_view id) {
            for (const auto& node : nodes.array_range())
                if (node.at("id") == id)
                    return true;
            return false;
        };
        const auto fail = [&](std::string path, std::string message) {
            result.diagnostics.push_back(
                {std::move(path), "spatial.inline_stage_shorthand", std::move(message)});
        };
        const bool canvas = stage.at("space") == "canvas-2d";
        const bool default_camera = !has_camera(has_camera, nodes) && !stage.contains("outputs");
        if (default_camera && has_root("camera"))
            fail("/nodes", "Inline Stage shorthand reserves the root Camera ID camera.");
        if (stage.contains("background") && (!canvas || has_root("background")))
            fail("/background",
                 "Inline Stage background requires Canvas2D and a free background ID.");
        if (!result.diagnostics.empty())
            return result;
        auto expanded = Json::array();
        if (stage.contains("background")) {
            auto background = stage.at("background");
            background.insert_or_assign("id", "background");
            if (!background.contains("plane"))
                background.insert_or_assign("plane", "world-background");
            if (!background.contains("bounds")) {
                auto size = Json::parse("[1920,1080]");
                for (const auto& node : nodes.array_range())
                    if (node.contains("camera") &&
                        node.at("camera").at("projection") == "canvas-2d") {
                        if (node.at("camera").contains("referenceSize"))
                            size = node.at("camera").at("referenceSize");
                        break;
                    }
                auto bounds = Json::parse(R"({"x":0,"y":0})");
                bounds.insert_or_assign("width", size.at(0));
                bounds.insert_or_assign("height", size.at(1));
                background.insert_or_assign("bounds", std::move(bounds));
            }
            expanded.push_back(std::move(background));
        }
        if (default_camera)
            expanded.push_back(Json::parse(
                canvas
                    ? R"({"id":"camera","camera":{"projection":"canvas-2d","referenceSize":[1920,1080]}})"
                    : R"({"id":"camera","transform":{"position":[0,0,4]},"camera":{"projection":"perspective-3d","fovDeg":50,"near":0.1,"far":100}})"));
        for (const auto& node : nodes.array_range())
            expanded.push_back(node);
        stage.erase("background");
        stage.insert_or_assign("nodes", std::move(expanded));
        result.effective_json = stage.to_string();
        result.accepted = true;
    } catch (const std::exception& error) {
        result.diagnostics.push_back({"", "spatial.inline_stage_shorthand", error.what()});
    }
    return result;
}

ValidationResult validate_room_source(std::string_view source_json)
{
    try {
        const auto& contracts = shared_contracts();
        Json source = Json::parse(source_json);
        if (source.is_object() && source.contains("data") && source.at("data").is_object()) {
            const auto& data = source.at("data");
            ValidationResult invalid;
            for (const auto* field :
                 {"background", "presentationSpace", "anchors", "overlays", "cast", "interactables",
                  "fallbackInteractablePlacementId", "fallbackInteractablePlacement", "props",
                  "environments", "placements", "hotspots"})
                if (data.contains(field))
                    invalid.diagnostics.push_back({"/data/" + std::string(field),
                                                   "room.retired_spatial_field",
                                                   "Retired Room spatial field. Declare Stage "
                                                   "nodes and Room claims instead."});
            if (!data.contains("stages") || !data.at("stages").is_array())
                invalid.diagnostics.push_back({"/data/stages", "room.stage_stack_required",
                                               "Room YAML requires an ordered Stage stack."});
            if (!invalid.diagnostics.empty())
                return invalid;
        }
        if (source.is_object() && source.contains("data") && source.at("data").is_object() &&
            source.at("data").contains("kind")) {
            ValidationResult invalid;
            invalid.diagnostics.push_back({"/data/kind", "source.redundant_kind",
                                           "Room YAML must omit the inferred data.kind field."});
            return invalid;
        }
        auto result = validate_record(
            "RoomsRecord", SparseSourceProjection(contracts, "rooms", "RoomsRecord", "room")
                               .project(source)
                               .to_string());
        if (!result.accepted)
            return result;
        const auto record = Json::parse(result.effective_json);
        const auto& data = record.at("data");
        std::set<std::string> slots;
        if (data.contains("stages")) {
            std::size_t index = 0;
            for (const auto& mount : data.at("stages").array_range()) {
                const auto path = "/data/stages/" + std::to_string(index++);
                const bool local = mount.contains("inline");
                const auto slot =
                    (local ? mount.at("inline").at("id") : mount.at("slotId")).as<std::string>();
                if (!slots.insert(slot).second)
                    result.diagnostics.push_back({path + (local ? "/inline/id" : "/slotId"),
                                                  "spatial.duplicate_mount",
                                                  "Duplicate Room mount slot: " + slot});
                if (local) {
                    auto normalized = normalize_inline_stage_data(mount.at("inline").to_string());
                    for (auto& diagnostic : normalized.diagnostics) {
                        diagnostic.path = path + "/inline" + diagnostic.path;
                        result.diagnostics.push_back(std::move(diagnostic));
                    }
                }
            }
        }
        if (data.contains("regionBindings")) {
            std::set<std::tuple<std::string, std::string, std::string>> seen;
            std::size_t index = 0;
            for (const auto& binding : data.at("regionBindings").array_range()) {
                const auto path = "/data/regionBindings/" + std::to_string(index++);
                const auto slot = binding.at("slotId").as<std::string>();
                if (!slots.contains(slot) || !seen.emplace(slot, binding.at("node").to_string(),
                                                           binding.at("regionId").as<std::string>())
                                                  .second)
                    result.diagnostics.push_back(
                        {path, "spatial.invalid_region_binding",
                         "Unknown mount or duplicate Input Region binding."});
            }
        }
        if (!result.diagnostics.empty()) {
            result.accepted = false;
            result.effective_json.clear();
        }
        return result;
    } catch (const SourceProjectionError& error) {
        return {false, {}, {error.diagnostic}};
    } catch (const std::exception& error) {
        ValidationResult invalid;
        invalid.diagnostics.push_back({"", "source.projection", error.what()});
        return invalid;
    }
}

ValidationResult validate_map_source(std::string_view source_json)
{
    try {
        const auto& contracts = shared_contracts();
        Json source = Json::parse(source_json);
        if (source.is_object() && source.contains("data") && source.at("data").is_object() &&
            source.at("data").contains("kind")) {
            ValidationResult invalid;
            invalid.diagnostics.push_back({"/data/kind", "source.redundant_kind",
                                           "Map YAML must omit the inferred data.kind field."});
            return invalid;
        }
        return validate_record("MapsRecord",
                               SparseSourceProjection(contracts, "maps", "MapsRecord", "map")
                                   .project(source)
                                   .to_string());
    } catch (const SourceProjectionError& error) {
        return {false, {}, {error.diagnostic}};
    } catch (const std::exception& error) {
        ValidationResult invalid;
        invalid.diagnostics.push_back({"", "source.projection", error.what()});
        return invalid;
    }
}

namespace {
ValidationResult validate_sparse_record_source(std::string_view source_json,
                                               std::string_view family, std::string_view contract,
                                               std::string_view kind)
{
    try {
        const auto& contracts = shared_contracts();
        Json source = Json::parse(source_json);
        if (source.is_object() && source.contains("data") && source.at("data").is_object() &&
            source.at("data").contains("kind")) {
            ValidationResult invalid;
            invalid.diagnostics.push_back({"/data/kind", "source.redundant_kind",
                                           "Record YAML must omit the inferred data.kind field."});
            return invalid;
        }
        return validate_record(contract, SparseSourceProjection(contracts, family, contract, kind)
                                             .project(std::move(source))
                                             .to_string());
    } catch (const SourceProjectionError& error) {
        return {false, {}, {error.diagnostic}};
    } catch (const std::exception& error) {
        ValidationResult invalid;
        invalid.diagnostics.push_back({"", "source.projection", error.what()});
        return invalid;
    }
}
} // namespace

ValidationResult validate_character_source(std::string_view source_json)
{
    return validate_sparse_record_source(source_json, "characters", "CharactersRecord",
                                         "character");
}

ValidationResult validate_spatial_source(std::string_view family, std::string_view source_json)
{
    if (family == "stages")
        return validate_sparse_record_source(source_json, family, "StagesRecord", "stage");
    if (family == "compositions")
        return validate_sparse_record_source(source_json, family, "CompositionsRecord",
                                             "composition");
    if (family == "motion-tracks")
        return validate_sparse_record_source(source_json, family, "MotionTracksRecord",
                                             "motion-track");
    return {};
}

ValidationResult validate_archetype_source(std::string_view source_json)
{
    return validate_sparse_record_source(source_json, "archetypes", "ArchetypesRecord",
                                         "archetype");
}

ValidationResult validate_animation_source(std::string_view source_json)
{
    return validate_sparse_record_source(source_json, "animations", "AnimationsRecord",
                                         "animation");
}

ValidationResult validate_asset_source(std::string_view source_json)
{
    // Unlike Animations, Asset kind is explicit physical metadata, not an inferred record kind.
    return validate_yaml_source("AssetsRecord", source_json, "assets");
}

ValidationResult validate_material_source(std::string_view source_json)
{
    return validate_sparse_record_source(source_json, "materials", "MaterialsRecord", "material");
}

ValidationResult validate_interactable_sparse_source(std::string_view source_json)
{
    return validate_sparse_record_source(source_json, "interactables", "InteractablesRecord",
                                         "interactable");
}

ValidationResult validate_dialogue_source(std::string_view source_json)
{
    return validate_sparse_record_source(source_json, "dialogues", "DialoguesRecord", "dialogue");
}

ValidationResult validate_scene_source(std::string_view source_json)
{
    return validate_sparse_record_source(source_json, "scenes", "ScenesRecord", "scene");
}

ValidationResult validate_verb_source(std::string_view source_json)
{
    return validate_sparse_record_source(source_json, "verbs", "VerbsRecord", "verb");
}

ValidationResult validate_interaction_source(std::string_view source_json)
{
    return validate_sparse_record_source(source_json, "interactions", "InteractionsRecord",
                                         "interaction");
}

namespace {
// These requirements are generated from test-source-intent.ts, not the Zod
// editor-form defaults. An omitted selected payload cannot become an authored
// command simply because its normalized schema supplies a placeholder.
struct TestSourceIntent {
    const Json& rules;
    ValidationResult& result;

    const Json* field(const Json* value, std::string_view key) const
    {
        return value && value->is_object() && value->contains(key) ? &value->at(key) : nullptr;
    }

    std::string str(const Json* value, std::string_view key) const
    {
        const auto* item = field(value, key);
        return item && item->is_string() ? item->as<std::string>() : std::string{};
    }

    void require(const Json* value, std::string_view key, const std::string& path)
    {
        if (field(value, key))
            return;
        result.accepted = false;
        const auto location = path + "/" + pointer_token(key);
        result.diagnostics.push_back(
            {location, "source.test.required",
             "Required Test YAML field " + location + " must be authored explicitly."});
    }

    void require_fields(const Json* value, const Json& fields, const std::string& path)
    {
        if (!value || !value->is_object())
            return; // Normalized contract handles malformed payload shapes.
        for (const auto& key : fields.array_range())
            require(value, key.as<std::string>(), path);
    }

    void address(const Json* value, const std::string& path)
    {
        if (!value || !value->is_object() || field(value, "documentId") ||
            field(value, "mountInstanceId"))
            return;
        result.accepted = false;
        result.diagnostics.push_back(
            {path, "source.test.address",
             "Required Test YAML field " + path +
                 "/documentId or mountInstanceId must be authored explicitly."});
    }

    void expectations(const Json* values, const std::string& path)
    {
        if (!values || !values->is_array())
            return;
        for (std::size_t index = 0; index < values->size(); ++index) {
            const auto* expectation = &values->at(index);
            if (!expectation->is_object())
                continue;
            const auto base = path + "/" + std::to_string(index);
            require(expectation, "type", base);
            require(expectation, "operator", base);
            const auto type = str(expectation, "type");
            const auto& specs = rules.at("expectations");
            if (!specs.contains(type))
                continue;
            const auto& spec = specs.at(type);
            const auto payload = spec.at("key").as<std::string>();
            require(expectation, payload, base);
            const auto* detail = field(expectation, payload);
            if (!detail || !detail->is_object())
                continue;
            const auto nested = base + "/" + payload;
            require_fields(detail, spec.at("fields"), nested);
            const auto op = str(expectation, "operator");
            const bool comparison = op != "present" && op != "absent";
            if (comparison)
                for (const auto& entry : rules.at("valueTypes").array_range())
                    if (entry == type)
                        require(detail, "value", nested);
            if (type == "property" && str(detail, "scope") != "global")
                require(detail, "ownerId", nested);
            if (type == "location") {
                if (str(detail, "locationKind") == "room")
                    require(detail, "roomId", nested);
                if (str(detail, "locationKind") == "inventory") {
                    require(detail, "inventoryOwnerKind", nested);
                    require(detail, "inventoryId", nested);
                    if (str(detail, "inventoryOwnerKind") != "project")
                        require(detail, "inventoryOwnerId", nested);
                }
            }
            if (type == "layout" && str(detail, "field") == "state" && comparison)
                require(detail, "value", nested);
            if (type == "ui-element") {
                address(detail, nested);
                if (str(detail, "field") == "visible" && comparison)
                    require(detail, "value", nested);
            }
        }
    }

    void check(const Json& source)
    {
        const auto* data = field(&source, "data");
        if (!data || !data->is_object())
            return;
        const auto* steps = field(data, "steps");
        if (steps && steps->is_array())
            for (std::size_t index = 0; index < steps->size(); ++index) {
                const auto* step = &steps->at(index);
                if (!step->is_object())
                    continue;
                const auto location = "/data/steps/" + std::to_string(index);
                require(step, "input", location);
                const auto input = str(step, "input");
                const auto& specs = rules.at("steps");
                if (specs.contains(input)) {
                    const auto& spec = specs.at(input);
                    const auto payload = spec.at("key").as<std::string>();
                    require(step, payload, location);
                    const auto* detail = field(step, payload);
                    require_fields(detail, spec.at("fields"), location + "/" + payload);
                    if (input == "ui-click")
                        address(detail, location + "/uiClick");
                }
                expectations(field(step, "expectations"), location + "/expectations");
            }
        expectations(field(data, "finalExpectations"), "/data/finalExpectations");
    }
};
} // namespace

ValidationResult validate_test_source(std::string_view source_json)
{
    ValidationResult intent{true};
    try {
        const auto& contracts = shared_contracts();
        TestSourceIntent{contracts.document.at("testSourceIntent"), intent}.check(
            Json::parse(source_json));
    } catch (const std::exception& error) {
        intent.accepted = false;
        intent.diagnostics.push_back({"", "source.test.failure", error.what()});
    }
    if (!intent.accepted)
        return intent;
    return validate_sparse_record_source(source_json, "tests", "TestsRecord", "test");
}

ValidationResult validate_layout_source(std::string_view source_json,
                                        const std::map<std::string, std::string>& companions)
{
    ValidationResult result;
    const auto add = [&](std::string path, std::string message, std::string source_path = {}) {
        result.diagnostics.push_back({std::move(path), "layout.source", std::move(message), "error",
                                      std::move(source_path)});
    };
    try {
        const auto& contracts = shared_contracts();
        Json source = Json::parse(source_json);
        if (!source.is_object() || !source.contains("data") || !source.at("data").is_object()) {
            add("/data", "Layout metadata must contain a data mapping.");
            return result;
        }
        const auto id = source.contains("id") && source.at("id").is_string()
                            ? source.at("id").as<std::string>()
                            : std::string{};
        if (id == "builtin-inventory")
            add("/id", "The builtin-inventory Layout ID is reserved.");
        auto& data = source.at("data");
        for (const auto* channel : {"rml", "rcss", "lua"}) {
            const std::string path = std::string("/data/") + channel;
            if (!data.contains(channel) || !data.at(channel).is_object() ||
                !data.at(channel).contains("sourceMode") ||
                !data.at(channel).at("sourceMode").is_string()) {
                add(path, "Layout source selector must declare sourceMode.");
                continue;
            }
            const auto selector = data.at(channel);
            const auto mode = selector.at("sourceMode").as<std::string>();
            const auto companion = companions.find(channel);
            const auto physical = "records/layouts/" + id + "/layout." + channel;
            const bool file = mode == "file";
            const bool asset = mode == "asset" && std::string_view(channel) != "lua";
            const bool none = mode == "none" && std::string_view(channel) == "lua";
            if ((!file && !asset && !none) || selector.size() != (asset ? 2u : 1u) ||
                (asset && !selector.contains("sourceAsset"))) {
                add(path, "Unsupported Layout selector or unexpected metadata fields.");
                continue;
            }
            if (file != (companion != companions.end())) {
                add(path + "/sourceMode", "Layout selector and companion source disagree.",
                    physical);
                continue;
            }
            if (asset) {
                if (selector.at("sourceAsset").is_null()) {
                    add(path + "/sourceAsset", "Asset-backed Layout source requires an Asset.");
                    continue;
                }
                // The generated sparse reference projection expands its compact ID.
                data.insert_or_assign(channel, selector);
                continue;
            }
            Json projected = Json::object();
            projected["sourceMode"] = "inline";
            projected["sourceText"] = file ? companion->second : std::string{};
            if (std::string_view(channel) != "lua")
                projected["sourceAsset"] = Json::null();
            data.insert_or_assign(channel, std::move(projected));
        }
        if (!result.diagnostics.empty())
            return result;
        const auto effective =
            SparseSourceProjection(contracts, "layouts", "LayoutsRecord", "layout")
                .project(std::move(source));
        result = validate_record("LayoutsRecord", effective.to_string());
        if (!result.accepted)
            return result;
        const auto normalized_record = Json::parse(result.effective_json);
        const auto& normalized = normalized_record.at("data");
        const auto& rml = normalized.at("rml");
        if (rml.at("sourceMode") == "inline") {
            const auto text = rml.at("sourceText").as<std::string>();
            const auto has_tag = [&](std::string_view tag) {
                return std::regex_search(
                    text, std::regex(R"(<\s*)" + std::string(tag) + R"([\s>])", std::regex::icase));
            };
            const auto physical = "records/layouts/" + id + "/layout.rml";
            if (text.find_first_not_of(" \t\r\n") == std::string::npos)
                add("/data/rml/sourceText", "Inline RML source cannot be empty.", physical);
            else if (normalized.at("layoutKind") == "fragment" &&
                     (has_tag("rml") || has_tag("head") || has_tag("body")))
                result.diagnostics.push_back(
                    {"/data/rml/sourceText", "layout.source",
                     "Fragment layout RML should not include <rml>, <head>, or <body> tags.",
                     "warning", physical});
            else if (normalized.at("layoutKind") == "document" &&
                     (!has_tag("rml") || !has_tag("body")))
                result.diagnostics.push_back(
                    {"/data/rml/sourceText", "layout.source",
                     "Document layout RML should include an <rml> root and <body> tag.", "warning",
                     physical});
        }
        const auto& rcss = normalized.at("rcss");
        if (rcss.at("sourceMode") == "inline" &&
            trim_ecmascript(rcss.at("sourceText").as<std::string>()).empty())
            result.diagnostics.push_back({"/data/rcss/sourceText", "layout.empty_stylesheet",
                                          "Inline RCSS source is empty.", "warning",
                                          "records/layouts/" + id + "/layout.rcss"});
        result.accepted = std::none_of(result.diagnostics.begin(), result.diagnostics.end(),
                                       [](const auto& issue) { return issue.severity == "error"; });
        if (!result.accepted)
            result.effective_json.clear();
    } catch (const SourceProjectionError& error) {
        result.diagnostics.push_back(error.diagnostic);
        result.accepted = false;
        result.effective_json.clear();
    } catch (const std::exception& error) {
        add("/data", error.what());
        result.accepted = false;
        result.effective_json.clear();
    }
    return result;
}

std::optional<std::string> archetype_template_json(std::string_view instance_kind)
{
    const auto& contracts = shared_contracts();
    const auto& templates = contracts.document.at("archetypeTemplates");
    if (!templates.contains(instance_kind))
        return std::nullopt;
    return templates.at(instance_kind).to_string();
}

std::optional<std::string> source_omission_defaults_json(std::string_view family)
{
    const auto& contracts = shared_contracts();
    const auto& families = contracts.document.at("sourceDefaults");
    if (family.starts_with("i18n/assets/") && family.ends_with(".yaml"))
        family = "i18n/assets/*.yaml";
    if (!families.contains(family))
        return std::nullopt;
    // The formatter compares defaults against physical YAML values.
    auto values = families.at(family);
    for (auto& field : values.object_range())
        compact_text(field.value());
    return values.to_string();
}

ValidationResult normalize_compaction_source(std::string_view family, std::string_view source_json)
{
    if (family == "variables") {
        const auto physical =
            validate_yaml_source("WorkspaceRecordsVariables", source_json, family);
        if (!physical.accepted)
            return physical;
        return validate_record("VariablesRecord", physical.effective_json);
    }
    if (family == "project.yaml")
        return validate_yaml_source("WorkspaceManifest", source_json, family);
    if (family == "typography.yaml")
        return validate_yaml_source("WorkspaceTypography", source_json, family);
    if (family.starts_with("i18n/assets/") && family.ends_with(".yaml"))
        return validate_yaml_source("WorkspaceLocalizationAssets", source_json,
                                    "i18n/assets/*.yaml");
    if (family == "editor.yaml")
        return validate_record("WorkspaceTrackedEditor", source_json);
    if (family == "i18n/project.yaml")
        return validate_yaml_source("WorkspaceLocalizationPolicy", source_json, family);
    if (family == "layouts") {
        // File-backed companion sources are unchanged by metadata compaction;
        // normalize their physical selectors independently of companion bytes.
        return validate_yaml_source("WorkspaceRecordsLayouts", source_json, family);
    }
    if (family == "rooms")
        return validate_room_source(source_json);
    if (family == "stages" || family == "compositions" || family == "motion-tracks")
        return validate_spatial_source(family, source_json);
    if (family == "maps")
        return validate_map_source(source_json);
    if (family == "characters")
        return validate_character_source(source_json);
    if (family == "archetypes")
        return validate_archetype_source(source_json);
    if (family == "animations")
        return validate_animation_source(source_json);
    if (family == "assets")
        return validate_asset_source(source_json);
    if (family == "scripts") {
        auto source = Json::parse(source_json);
        if (source.is_object() && source.contains("data") && source.at("data").is_object() &&
            !source.at("data").contains("kind"))
            source["data"].insert_or_assign("kind", "script-module");
        return validate_yaml_source(record_contracts().at("scripts"), source.to_string(), family);
    }
    if (family == "materials")
        return validate_material_source(source_json);
    if (family == "interactables")
        return validate_interactable_sparse_source(source_json);
    if (family == "dialogues")
        return validate_dialogue_source(source_json);
    if (family == "scenes")
        return validate_scene_source(source_json);
    if (family == "verbs")
        return validate_verb_source(source_json);
    if (family == "interactions")
        return validate_interaction_source(source_json);
    if (family == "tests")
        return validate_test_source(source_json);
    return {};
}

std::optional<std::string> default_entity_source_json(std::string_view family)
{
    const auto& contracts = shared_contracts();
    const auto& families = contracts.document.at("entityRecordSources");
    if (!families.contains(family))
        return std::nullopt;
    // The formatter compares defaults against physical YAML values.
    auto values = families.at(family);
    for (auto& field : values.object_range())
        compact_text(field.value());
    return values.to_string();
}

std::string project_creation_files_json()
{
    const auto& contracts = shared_contracts();
    return contracts.document.at("projectCreationFiles").to_string();
}

std::optional<MaterialPresetContract> material_preset_contract(std::string_view preset_id)
{
    const auto& contracts = shared_contracts();
    const auto& presets = contracts.document.at("materialPresets");
    if (!presets.contains(preset_id))
        return std::nullopt;
    const auto& value = presets.at(preset_id);
    const auto sampler = [&](std::string_view name) {
        return value.at(name).is_string() ? value.at(name).as<std::string>() : "";
    };
    return MaterialPresetContract{value.at("role").as<std::string>(), sampler("hotspotImage"),
                                  sampler("hotspotMask")};
}

std::string validation_result_json(const ValidationResult& result)
{
    Json output;
    output["accepted"] = result.accepted;
    output["diagnostics"] = Json::array();
    for (const auto& error : result.diagnostics) {
        Json entry;
        entry["path"] = error.path;
        entry["code"] = error.code;
        entry["message"] = error.message;
        entry["severity"] = error.severity;
        if (!error.source_path.empty())
            entry["sourcePath"] = error.source_path;
        if (error.line)
            entry["line"] = *error.line;
        if (error.column)
            entry["column"] = *error.column;
        output["diagnostics"].push_back(std::move(entry));
    }
    if (result.accepted && !result.effective_json.empty())
        output["value"] = Json::parse(result.effective_json);
    return output.to_string();
}
} // namespace noveltea::authoring
