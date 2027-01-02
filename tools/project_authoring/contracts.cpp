#include "contracts.hpp"
#include "../../engine/src/core/material_parameter_lut_json.hpp"
#include "noveltea/core/layout_contracts.hpp"
#include "noveltea/core/spatial_stage.hpp"
#include "noveltea/core/stage_node_attachment_registry.generated.hpp"
#include "yaml_text_projection.hpp"
#include "embedded_contracts.hpp"
#include <generated/operations.hpp>
#include "localization_operations.hpp"
#include "color_matrix.hpp"
#include "source_analysis.hpp"

#include <jsoncons/json.hpp>
#include <jsoncons_ext/jsonschema/jsonschema.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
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

// Mirrors validateAcousticSettings in authoring-audio.ts.
template<class Issue> void validate_acoustic_settings(const Json& binding, const Issue& issue)
{
    const auto number = [&](const char* record, const char* field, double fallback) {
        return binding.contains(record) && binding.at(record).contains(field)
                   ? binding.at(record).at(field).as<double>()
                   : fallback;
    };
    const auto farthest = number("attenuation", "maxDistance", 100);
    if (number("attenuation", "minDistance", 1) >= farthest)
        issue("/attenuation/maxDistance", "maxDistance must be greater than minDistance.");
    if (binding.contains("attenuation") && binding.at("attenuation").contains("silenceDistance") &&
        number("attenuation", "silenceDistance", 0) <= farthest)
        issue("/attenuation/silenceDistance", "silenceDistance must be greater than maxDistance.");
    if (number("cone", "innerDegrees", 360) > number("cone", "outerDegrees", 360))
        issue("/cone/innerDegrees", "innerDegrees cannot exceed outerDegrees.");
}

float json_float(const Json& value) { return value.is_number() ? value.as<float>() : 0.f; }

Vec3 json_vec3(const Json& value)
{
    if (!value.is_array() || value.size() < 2)
        return {};
    return {json_float(value.at(0)), json_float(value.at(1)),
            value.size() > 2 ? json_float(value.at(2)) : 0.f};
}

// Returns nullopt for a shape that the structural schema rejects. colliderProblem in
// stage-colliders.ts mirrors core::collider_problem, which then checks the values.
std::optional<core::Collider> authored_collider(const Json& value)
{
    using Kind = core::ColliderShapeKind;
    if (!value.is_object() || !value.contains("id") || !value.at("id").is_string() ||
        !value.contains("shape") || !value.at("shape").is_object())
        return std::nullopt;
    const auto& shape = value.at("shape");
    auto id = core::ColliderId::create(value.at("id").as<std::string>());
    if (!id || !shape.contains("kind") || !shape.at("kind").is_string())
        return std::nullopt;
    core::Collider result{std::move(id).value(), {}};
    constexpr std::array kinds{std::pair{"rectangle", Kind::Rectangle},
                               std::pair{"circle", Kind::Circle},
                               std::pair{"capsule", Kind::Capsule},
                               std::pair{"polygon", Kind::Polygon},
                               std::pair{"box", Kind::Box},
                               std::pair{"sphere", Kind::Sphere},
                               std::pair{"cylinder", Kind::Cylinder}};
    const auto kind = shape.at("kind").as<std::string>();
    const auto found = std::ranges::find_if(kinds, [&](const auto& k) { return k.first == kind; });
    if (found == kinds.end())
        return std::nullopt;
    auto& out = result.shape;
    out.kind = found->second;
    if (shape.contains("center"))
        out.center = json_vec3(shape.at("center"));
    if (shape.contains("size"))
        out.size = json_vec3(shape.at("size"));
    if (shape.contains("radius"))
        out.radius = json_float(shape.at("radius"));
    if (shape.contains("height"))
        out.height = json_float(shape.at("height"));
    if (shape.contains("yMin"))
        out.y_min = json_float(shape.at("yMin"));
    if (shape.contains("yMax"))
        out.y_max = json_float(shape.at("yMax"));
    if (shape.contains("points") && shape.at("points").is_array())
        for (const auto& point : shape.at("points").array_range()) {
            const auto planar = json_vec3(point);
            out.points.push_back({planar.x, planar.y});
        }
    if (value.contains("role"))
        result.role = value.at("role") == "containment" ? core::ColliderRole::Containment
                      : value.at("role") == "trigger"   ? core::ColliderRole::Trigger
                                                        : core::ColliderRole::Solid;
    return result; // The schema alone checks layers, enabled and tag.
}

// Mirrors audioSpatialBindingSchema and validateAudioCueBinding in authoring-audio.ts.
template<class Issue> void validate_spatial_binding(const Json& binding, const Issue& issue)
{
    if (binding.at("kind") == "stage-node" &&
        (binding.contains("owner") && binding.at("owner") == "room") != binding.contains("room"))
        issue("/room", "A Stage Node binding names a Room exactly when owner is room.");
    validate_acoustic_settings(binding, issue);
}

template<class Issue>
void validate_cue_binding(const Json& cue, const std::string& purpose, const Issue& issue)
{
    if (!cue.contains("spatialBinding") || !cue.at("spatialBinding").is_object())
        return;
    const auto& binding = cue.at("spatialBinding");
    if (purpose == "ui-sound")
        issue("/spatialBinding", "UI Sound cannot carry a Spatial Binding.");
    const bool spatial = binding.contains("mode")
                             ? binding.at("mode") == "spatial"
                             : purpose == "sound-effect" || purpose == "ambience";
    if (binding.contains("mode") && spatial && cue.at("pan").as<double>() != 0)
        issue("/pan", "Spatial mode cannot use a manual pan. Set pan to 0 or mode to pan.");
    if (!spatial) {
        if (binding.contains("attenuation"))
            issue("/spatialBinding/attenuation",
                  "Pan mode cannot use attenuation. Set mode to spatial.");
        if (binding.contains("cone"))
            issue("/spatialBinding/cone", "Pan mode cannot use cone. Set mode to spatial.");
    }
}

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
                                                   "audio.dialogue-binding",
                                                   "audio.spatial-binding",
                                                   "audio.stage-source",
                                                   "audio.stage-video",
                                                   "asset.attachment-path",
                                                   "asset.validate",
                                                   "speech.sidecar",
                                                   "character.blink-range",
                                                   "character.blink-target",
                                                   "character.viseme-binding",
                                                   "character.viseme-bindings-nonempty",
                                                   "hotspot.bounds",
                                                   "hotspot.motion-track",
                                                   "material.application-parameter",
                                                   "material.shader-override",
                                                   "material.parameter-override",
                                                   "material.texture-override",
                                                   "scene.material-value",
                                                   "scene.stage-transform-change",
                                                   "scene.camera-lens-change",
                                                   "scene.stage-camera-selection",
                                                   "spatial.camera-id",
                                                   "spatial.model-node-visibility-count",
                                                   "spatial.model-playback-command",
                                                   "spatial.controller",
                                                   "spatial.activity-scope",
                                                   "spatial.light-bounds",
                                                   "spatial.light-patch",
                                                   "spatial.parameter-patch",
                                                   "spatial.surface-output",
                                                   "spatial.layout-surface-size",
                                                   "layout.contract-input",
                                                   "layout.feed-contract",
                                                   "layout.hud-contract",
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
    if (type == "curve")
        return core::material_curve_from_json(value).has_value();
    if (type == "gradient")
        return core::material_gradient_from_json(value).has_value();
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
    std::size_t total = 0;
    for (const auto chunk : contract_chunks)
        total += chunk.size();
    std::string bytes;
    bytes.reserve(total);
    for (const auto chunk : contract_chunks)
        bytes.append(chunk);
    return Json::parse(bytes);
}

constexpr std::size_t invalid_node_index = std::numeric_limits<std::size_t>::max();
constexpr std::array<std::string_view, 6> union_discriminator_tags{
    "kind", "mode", "type", "waitKind", "ownerKind", "projection"};

enum class NodeKind : std::uint8_t {
    Default,
    Optional,
    Nullable,
    Lazy,
    Pipe,
    Transform,
    Union,
    Object,
    Array,
    Tuple,
    Record,
    Literal,
    Other
};

NodeKind classify_node_kind(std::string_view type) noexcept
{
    if (type == "default")
        return NodeKind::Default;
    if (type == "optional")
        return NodeKind::Optional;
    if (type == "nullable")
        return NodeKind::Nullable;
    if (type == "lazy")
        return NodeKind::Lazy;
    if (type == "pipe")
        return NodeKind::Pipe;
    if (type == "transform")
        return NodeKind::Transform;
    if (type == "union")
        return NodeKind::Union;
    if (type == "object")
        return NodeKind::Object;
    if (type == "array")
        return NodeKind::Array;
    if (type == "tuple")
        return NodeKind::Tuple;
    if (type == "record")
        return NodeKind::Record;
    if (type == "literal")
        return NodeKind::Literal;
    return NodeKind::Other;
}

struct LazySchema {
    const Json* schema_json = nullptr;
    mutable std::unique_ptr<std::once_flag> once;
    mutable std::optional<CompiledSchema> compiled;

    LazySchema() = default;
    explicit LazySchema(const Json* json)
        : schema_json(json), once(json ? std::make_unique<std::once_flag>() : nullptr)
    {
    }

    const CompiledSchema* get() const
    {
        if (!schema_json)
            return nullptr;
        std::call_once(*once, [&] {
            auto options =
                jsoncons::jsonschema::evaluation_options{}.require_format_validation(true);
            compiled.emplace(jsoncons::jsonschema::make_json_schema(*schema_json, options));
        });
        return &*compiled;
    }
};

struct ObjectChild {
    std::string_view key;
    std::size_t node_index = invalid_node_index;
};

struct StepEntry {
    const Json* operation = nullptr;
    LazySchema validation;
};

struct UnionTagInfo {
    bool is_literal = false;
    bool allows_absent = false;
    const Json* values = nullptr;
};

struct FlattenedUnionBranch {
    std::size_t branch_index = invalid_node_index;
    std::array<UnionTagInfo, union_discriminator_tags.size()> tags{};
    bool has_inline = false;
    bool has_stage = false;
};

struct UnionMeta {
    std::vector<FlattenedUnionBranch> flattened;
    std::array<bool, union_discriminator_tags.size()> all_flattened_have_tag{};
};

struct NodeEntry {
    std::string id;
    const Json* json = nullptr;
    const Json* children_json = nullptr;
    const Json* operations_json = nullptr;
    NodeKind kind = NodeKind::Other;
    std::size_t unwrapped_index = invalid_node_index;
    std::size_t inner_index = invalid_node_index;
    std::size_t in_index = invalid_node_index;
    std::size_t out_index = invalid_node_index;
    std::size_t element_index = invalid_node_index;
    std::size_t key_index = invalid_node_index;
    std::size_t value_index = invalid_node_index;
    std::size_t catchall_index = invalid_node_index;
    std::size_t rest_index = invalid_node_index;
    std::string_view ref_key;
    std::string_view ref_target;
    bool in_text_content_nodes = false;
    std::vector<std::size_t> child_indices;
    std::vector<ObjectChild> object_children;
    std::vector<std::size_t> tuple_elements;
    LazySchema validation;
    std::vector<StepEntry> steps;
    mutable std::unique_ptr<std::once_flag> union_meta_once;
    mutable std::unique_ptr<UnionMeta> union_meta_cache;
};

struct Contracts {
    struct StringHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view value) const noexcept
        {
            return std::hash<std::string_view>{}(value);
        }
    };

    Json document = embedded_document();
    // Pointers and string_views into document remain stable: document is never mutated.
    std::vector<NodeEntry> entries;
    std::unordered_map<std::string, std::size_t, StringHash, std::equal_to<>> node_index;
    std::unordered_map<std::string, std::size_t, StringHash, std::equal_to<>> roots;
    std::unordered_map<std::size_t, std::vector<Diagnostic>> root_support_diagnostics;

    std::size_t node_index_of(std::string_view id) const
    {
        const auto found = node_index.find(id);
        if (found == node_index.end())
            throw std::runtime_error("Unknown native schema node: " + std::string(id));
        return found->second;
    }

    std::size_t root_index(std::string_view name) const
    {
        const auto found = roots.find(name);
        if (found == roots.end())
            throw std::runtime_error("Unknown generated contract: " + std::string(name));
        return found->second;
    }

    std::size_t unwrapped_index_of(std::size_t idx) const
    {
        const auto result = entries[idx].unwrapped_index;
        if (result == invalid_node_index)
            throw std::runtime_error("Union branch wrapper depth exceeded.");
        return result;
    }

    const UnionMeta& union_meta(std::size_t union_idx) const
    {
        const auto& entry = entries[union_idx];
        std::call_once(*entry.union_meta_once, [&] {
            auto meta = std::make_unique<UnionMeta>();
            const auto append = [&](auto&& self, std::size_t idx, unsigned depth) -> void {
                if (depth > 64 || meta->flattened.size() > 256)
                    throw std::runtime_error("Nested tagged union exceeds native branch limit.");
                const auto unwrapped_idx = unwrapped_index_of(idx);
                const auto& option = entries[unwrapped_idx];
                if (option.kind == NodeKind::Union) {
                    for (const auto child_idx : option.child_indices)
                        self(self, child_idx, depth + 1);
                } else {
                    FlattenedUnionBranch fb;
                    fb.branch_index = idx;
                    if (option.kind == NodeKind::Object) {
                        for (std::size_t t = 0; t < union_discriminator_tags.size(); ++t) {
                            const auto tag = union_discriminator_tags[t];
                            const auto found = option.children_json->find(tag);
                            if (found != option.children_json->object_range().end()) {
                                const auto tag_idx = node_index_of(found->value().as_string_view());
                                const auto& field = entries[tag_idx];
                                const auto lit_idx = unwrapped_index_of(tag_idx);
                                const auto& lit = entries[lit_idx];
                                if (lit.kind == NodeKind::Literal) {
                                    fb.tags[t].is_literal = true;
                                    fb.tags[t].allows_absent = (field.kind == NodeKind::Optional ||
                                                                field.kind == NodeKind::Default);
                                    fb.tags[t].values = &lit.json->at("values");
                                }
                            }
                        }
                        fb.has_inline = option.children_json->contains("inline");
                        fb.has_stage = option.children_json->contains("stage");
                    }
                    meta->flattened.push_back(fb);
                }
            };
            for (const auto child_idx : entry.child_indices)
                append(append, child_idx, 0);
            for (std::size_t t = 0; t < union_discriminator_tags.size(); ++t) {
                bool all_tagged = true;
                for (const auto& fb : meta->flattened) {
                    if (!fb.tags[t].is_literal) {
                        all_tagged = false;
                        break;
                    }
                }
                meta->all_flattened_have_tag[t] = all_tagged;
            }
            entry.union_meta_cache = std::move(meta);
        });
        return *entry.union_meta_cache;
    }

    void check_support_node(std::size_t idx, std::vector<bool>& seen,
                            std::vector<Diagnostic>& errors) const
    {
        if (seen[idx])
            return;
        seen[idx] = true;
        const auto& current = entries[idx];
        for (const auto& op : current.operations_json->array_range()) {
            const auto name = op.at("id").as<std::string>();
            if (!implemented_operations.contains(name))
                errors.push_back({"", "contract.unsupported_operation",
                                  "Native operation is registered but not implemented: " + name});
        }
        for (const auto child_idx : current.child_indices)
            check_support_node(child_idx, seen, errors);
    }

    Contracts()
    {
        if (document.at("schema") != "noveltea.native-authoring-contracts")
            throw std::runtime_error("Invalid embedded contract identity");
        const auto& nodes_obj = document.at("nodes");
        entries.reserve(nodes_obj.size());
        node_index.reserve(nodes_obj.size());
        for (const auto& item : nodes_obj.object_range()) {
            const std::size_t idx = entries.size();
            const auto& node_val = item.value();
            NodeEntry entry;
            entry.id = std::string(item.key());
            entry.json = &node_val;
            entry.children_json = &node_val.at("children");
            entry.operations_json = &node_val.at("operations");
            entry.kind = classify_node_kind(node_val.at("type").as_string_view());
            if (node_val.contains("validation"))
                entry.validation = LazySchema(&node_val.at("validation"));
            const auto& steps_arr = node_val.at("steps");
            entry.steps.reserve(steps_arr.size());
            for (const auto& step : steps_arr.array_range()) {
                StepEntry se;
                if (step.contains("operation"))
                    se.operation = &step.at("operation");
                else if (step.contains("validation"))
                    se.validation = LazySchema(&step.at("validation"));
                entry.steps.push_back(std::move(se));
            }
            if (entry.kind == NodeKind::Union)
                entry.union_meta_once = std::make_unique<std::once_flag>();
            node_index.emplace(entry.id, idx);
            entries.push_back(std::move(entry));
        }
        for (auto& entry : entries) {
            const auto& children = *entry.children_json;
            entry.child_indices.reserve(children.size());
            if (entry.kind == NodeKind::Object)
                entry.object_children.reserve(children.size());
            for (const auto& child : children.object_range()) {
                const auto child_idx = node_index_of(child.value().as_string_view());
                entry.child_indices.push_back(child_idx);
                const auto& key = child.key();
                if (entry.kind == NodeKind::Lazy || entry.kind == NodeKind::Optional ||
                    entry.kind == NodeKind::Nullable || entry.kind == NodeKind::Default) {
                    if (key == "inner")
                        entry.inner_index = child_idx;
                } else if (entry.kind == NodeKind::Pipe) {
                    if (key == "in")
                        entry.in_index = child_idx;
                    else if (key == "out")
                        entry.out_index = child_idx;
                } else if (entry.kind == NodeKind::Object) {
                    if (key == "$catchall")
                        entry.catchall_index = child_idx;
                    else
                        entry.object_children.push_back({key, child_idx});
                } else if (entry.kind == NodeKind::Array) {
                    if (key == "element")
                        entry.element_index = child_idx;
                } else if (entry.kind == NodeKind::Record) {
                    if (key == "key")
                        entry.key_index = child_idx;
                    else if (key == "value")
                        entry.value_index = child_idx;
                } else if (entry.kind == NodeKind::Tuple) {
                    if (key == "rest")
                        entry.rest_index = child_idx;
                }
            }
            if (entry.kind == NodeKind::Tuple) {
                const std::size_t fixed =
                    children.size() - (entry.rest_index != invalid_node_index ? 1 : 0);
                entry.tuple_elements.resize(fixed, invalid_node_index);
                for (std::size_t i = 0; i < fixed; ++i) {
                    const auto key = std::to_string(i);
                    const auto found = children.find(key);
                    if (found != children.object_range().end())
                        entry.tuple_elements[i] = node_index_of(found->value().as_string_view());
                }
            }
        }
        for (std::size_t i = 0; i < entries.size(); ++i) {
            std::size_t cur = i;
            std::size_t resolved = invalid_node_index;
            for (unsigned int depth = 0; depth < 64; ++depth) {
                const auto& e = entries[cur];
                if (e.kind == NodeKind::Lazy || e.kind == NodeKind::Optional ||
                    e.kind == NodeKind::Nullable || e.kind == NodeKind::Default) {
                    if (e.inner_index == invalid_node_index)
                        break;
                    cur = e.inner_index;
                } else if (e.kind == NodeKind::Pipe) {
                    if (e.in_index == invalid_node_index)
                        break;
                    cur = e.in_index;
                } else {
                    resolved = cur;
                    break;
                }
            }
            entries[i].unwrapped_index = resolved;
        }
        if (document.contains("singleTargetReferences")) {
            for (const auto& item : document.at("singleTargetReferences").object_range()) {
                const auto found = node_index.find(item.key());
                if (found != node_index.end()) {
                    entries[found->second].ref_key = item.value().at("key").as_string_view();
                    entries[found->second].ref_target = item.value().at("target").as_string_view();
                }
            }
        }
        if (document.contains("textContentNodes")) {
            for (const auto& item : document.at("textContentNodes").object_range()) {
                const auto found = node_index.find(item.key());
                if (found != node_index.end())
                    entries[found->second].in_text_content_nodes = true;
            }
        }
        for (const auto& id : implemented_operations) {
            if (std::none_of(generated::operations.begin(), generated::operations.end(),
                             [&](const auto& registration) { return registration.id == id; }))
                throw std::runtime_error("Native implementation has no generated registration: " +
                                         id);
        }
        const auto& roots_obj = document.at("roots");
        roots.reserve(roots_obj.size());
        for (const auto& root : roots_obj.object_range()) {
            const auto idx = node_index_of(root.value().as_string_view());
            roots.emplace(std::string(root.key()), idx);
            if (root_support_diagnostics.contains(idx))
                continue;
            std::vector<bool> seen(entries.size(), false);
            auto& errors = root_support_diagnostics[idx];
            check_support_node(idx, seen, errors);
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
struct UnionBranches {
    std::vector<std::size_t> indices;
    std::string invalid_tag;
};

UnionBranches tagged_union_branches(const Contracts& contracts, std::size_t union_idx,
                                    const Json* value)
{
    const auto& entry = contracts.entries[union_idx];
    if (!value || !value->is_object())
        return {entry.child_indices, {}};
    const auto& meta = contracts.union_meta(union_idx);
    std::vector<std::size_t> active;
    active.reserve(meta.flattened.size());
    for (std::size_t i = 0; i < meta.flattened.size(); ++i)
        active.push_back(i);
    bool discriminated = false;
    for (std::size_t t = 0; t < union_discriminator_tags.size(); ++t) {
        // Discriminators vary by authored union: Flow nodes use `type`, while
        // Gameplay Commands and Locations generally use `kind`. A tag only
        // selects a branch when every remaining alternative declares it.
        if (active.empty())
            return {{}, {}};
        if (!discriminated) {
            if (!meta.all_flattened_have_tag[t])
                continue;
        } else {
            bool all_tagged = true;
            for (const auto idx : active) {
                if (!meta.flattened[idx].tags[t].is_literal) {
                    all_tagged = false;
                    break;
                }
            }
            if (!all_tagged)
                continue;
        }
        discriminated = true;
        const auto tag = union_discriminator_tags[t];
        const auto found = value->find(tag);
        const bool has_tag = (found != value->object_range().end());
        std::vector<std::size_t> matched;
        for (const auto idx : active) {
            const auto& ti = meta.flattened[idx].tags[t];
            // A sparse tagged union can deliberately omit its default
            // discriminator (e.g. layered-2d Profile or interval blink).
            // Only branches whose tag schema admits absence are candidates;
            // an explicit unknown tag must still fail closed.
            if (!has_tag && ti.allows_absent) {
                matched.push_back(idx);
                continue;
            }
            if (has_tag) {
                const auto& field_val = found->value();
                for (const auto& option : ti.values->array_range()) {
                    if (option == field_val) {
                        matched.push_back(idx);
                        break;
                    }
                }
            }
        }
        if (matched.empty())
            return {{}, std::string(tag)};
        active = std::move(matched);
    }
    // Do not drop a nested union's wrapper (and its possible transforms) for
    // a non-discriminated union. Flatten only to select actual tagged variants.
    // Room mounts use mutually exclusive structural discriminants instead
    // of a literal kind. Select the declared owner branch even when its
    // nested camera or node has an invalid field.
    if (!discriminated && active.size() == 2) {
        const bool has_inline = value->contains("inline");
        const bool has_stage = value->contains("stage");
        if (has_inline != has_stage) {
            std::vector<std::size_t> matching;
            for (const auto idx : active) {
                const auto& fb = meta.flattened[idx];
                if (has_inline ? fb.has_inline : fb.has_stage)
                    matching.push_back(fb.branch_index);
            }
            if (matching.size() == 1)
                return {std::move(matching), {}};
        }
    }
    if (!discriminated)
        return {entry.child_indices, {}};
    std::vector<std::size_t> selected;
    selected.reserve(active.size());
    for (const auto idx : active)
        selected.push_back(meta.flattened[idx].branch_index);
    return {std::move(selected), {}};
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

bool layout_state_matches(const Json& shape, const Json& value, unsigned int depth = 0,
                          bool allow_any = false, unsigned int max_depth = 128)
{
    if (depth > max_depth)
        return false;
    if (value.is_null())
        return shape.at("nullable") == true;
    const auto type = shape.at("type").as<std::string>();
    if (type == "any") {
        if (!allow_any)
            return false;
        if (value.is_bool() || value.is_string())
            return true;
        if (value.is_number())
            return std::isfinite(value.as<double>());
        if (value.is_array()) {
            for (const auto& item : value.array_range())
                if (!layout_state_matches(shape, item, depth + 1, true, max_depth))
                    return false;
            return true;
        }
        if (value.is_object()) {
            for (const auto& item : value.object_range())
                if (item.key().empty() ||
                    !layout_state_matches(shape, item.value(), depth + 1, true, max_depth))
                    return false;
            return true;
        }
        return false;
    }
    if (type == "array") {
        if (!value.is_array())
            return false;
        for (const auto& item : value.array_range())
            if (!layout_state_matches(shape.at("items"), item, depth + 1, allow_any, max_depth))
                return false;
        return true;
    }
    if (type == "object") {
        if (!value.is_object())
            return false;
        const auto& fields = shape.at("fields");
        for (const auto& item : value.object_range())
            if (!fields.contains(item.key()) ||
                !layout_state_matches(fields.at(item.key()).at("shape"), item.value(), depth + 1,
                                      allow_any, max_depth))
                return false;
        for (const auto& field : fields.object_range())
            if (field.value().at("required") == true && !value.contains(field.key()))
                return false;
        return true;
    }
    return layout_scalar_matches(type, value);
}

std::optional<std::size_t> json_logical_bytes(const Json& value) noexcept
{
    auto add = [](std::size_t& total, std::size_t amount) noexcept {
        if (total > std::numeric_limits<std::size_t>::max() - amount)
            return false;
        total += amount;
        return true;
    };
    if (value.is_null() || value.is_bool())
        return std::size_t{1};
    if (value.is_number())
        return std::size_t{8};
    if (value.is_string()) {
        std::size_t total = 4;
        if (!add(total, value.as<std::string_view>().size()))
            return std::nullopt;
        return total;
    }
    if (value.is_array()) {
        std::size_t total = 4;
        for (const auto& item : value.array_range()) {
            auto bytes = json_logical_bytes(item);
            if (!bytes || !add(total, *bytes))
                return std::nullopt;
        }
        return total;
    }
    if (value.is_object()) {
        std::size_t total = 4;
        for (const auto& item : value.object_range()) {
            if (!add(total, 4) || !add(total, item.key().size()))
                return std::nullopt;
            auto bytes = json_logical_bytes(item.value());
            if (!bytes || !add(total, *bytes))
                return std::nullopt;
        }
        return total;
    }
    return std::nullopt;
}

void validate_hud_shape_json(const Json& shape, unsigned int depth, const std::string& path,
                             std::vector<Diagnostic>& errors)
{
    if (depth > static_cast<unsigned int>(core::max_hud_shape_depth)) {
        errors.push_back({path, "semantic.layout.hud-contract",
                          "HUD shape nesting exceeds the maximum depth of 16."});
        return;
    }
    if (!shape.is_object() || !shape.contains("type"))
        return;
    const auto type = shape.at("type").as<std::string>();
    if (type == "array" && shape.contains("items")) {
        validate_hud_shape_json(shape.at("items"), depth + 1, path + "/items", errors);
    } else if (type == "object" && shape.contains("fields") && shape.at("fields").is_object()) {
        for (const auto& entry : shape.at("fields").object_range()) {
            if (entry.value().is_object() && entry.value().contains("shape"))
                validate_hud_shape_json(entry.value().at("shape"), depth + 1,
                                        path + "/fields/" + entry.key() + "/shape", errors);
        }
    }
    if (shape.contains("defaultValue") &&
        !layout_state_matches(shape, shape.at("defaultValue"), depth, true,
                              static_cast<unsigned int>(core::max_hud_shape_depth))) {
        errors.push_back({path + "/defaultValue", "semantic.layout.hud-contract",
                          "HUD defaultValue must match its declared shape, nullability, required "
                          "fields, and depth limit of 16."});
    }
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

    void issue(std::vector<Diagnostic>& errors, const std::string& path, std::string code,
               std::string message) const
    {
        errors.push_back({path, std::move(code), std::move(message)});
    }

    void structural(const LazySchema& schema, const Json& value, const std::string& path,
                    std::vector<Diagnostic>& errors) const
    {
        const auto* compiled = schema.get();
        if (!compiled)
            return;
        compiled->validate(value, [&](const jsoncons::jsonschema::validation_message& message) {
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
            if (value && value->is_object() && !value->at("endMs").is_null() &&
                value->at("endMs").as<std::int64_t>() <= value->at("startMs").as<std::int64_t>())
                issue(errors, path + "/endMs", "semantic." + id,
                      "Video source range end must be after its start.");
        } else if (id == "audio.loop-range") {
            if (value && value->is_object() &&
                value->at("endMs").as<double>() <= value->at("startMs").as<double>())
                issue(errors, path + "/endMs", "semantic." + id,
                      "Audio loop end must be after its start.");
        } else if (id == "audio.spatial-binding") {
            if (value && value->is_object())
                validate_spatial_binding(*value, [&](const char* member, const char* text) {
                    issue(errors, path + member, "semantic." + id, text);
                });
        } else if (id == "audio.stage-video") {
            if (value && value->is_object() && errors.empty()) {
                const auto report = [&](const std::string& member, const std::string& text) {
                    issue(errors, path + member, "semantic." + id, text);
                };
                validate_acoustic_settings(*value, report);
                if (!value->contains("mode") || value->at("mode") != "spatial")
                    for (const std::string field : {"attenuation", "cone"})
                        if (value->contains(field))
                            report("/" + field,
                                   "Only spatial mode can use " + field + ". Set mode to spatial.");
            }
        } else if (id == "audio.stage-source") {
            if (errors.empty()) {
                const auto report = [&](const std::string& member, const std::string& text) {
                    issue(errors, path + member, "semantic." + id, text);
                };
                validate_acoustic_settings(*value, report);
                if (value->contains("mode") && value->at("mode") == "pan")
                    for (const std::string field : {"attenuation", "cone"})
                        if (value->contains(field))
                            report("/" + field,
                                   "Pan mode cannot use " + field + ". Set mode to spatial.");
                const auto playback = value->at("playback").as<std::string>();
                const bool interval = playback == "interval";
                for (const auto& [field, allowed] :
                     {std::pair<std::string, bool>{"playing", playback != "one-shot"},
                      {"loopRange", playback == "loop"},
                      {"pitchJitter", playback != "loop"},
                      {"minIntervalMs", interval},
                      {"maxIntervalMs", interval}})
                    if (!allowed && value->contains(field))
                        report("/" + field, "Playback " + playback + " cannot use " + field + ".");
                if (interval) {
                    for (const std::string field : {"minIntervalMs", "maxIntervalMs"})
                        if (!value->contains(field))
                            report("/" + field, "Playback interval requires " + field + ".");
                    if (value->contains("minIntervalMs") && value->contains("maxIntervalMs") &&
                        value->at("maxIntervalMs").as<double>() <
                            value->at("minIntervalMs").as<double>())
                        report("/maxIntervalMs",
                               "The longest interval cannot be below the shortest.");
                }
            }
        } else if (id == "audio.dialogue-binding") {
            if (value && value->is_object())
                validate_cue_binding(*value, value->at("kind").as<std::string>(),
                                     [&](const char* member, const char* text) {
                                         issue(errors, path + member, "semantic." + id, text);
                                     });
        } else if (id == "audio.cue-timing") {
            if (value && value->is_object()) {
                validate_cue_binding(*value, value->at("purpose").as<std::string>(),
                                     [&](const char* member, const char* text) {
                                         issue(errors, path + member, "semantic." + id, text);
                                     });
                if (value->contains("spatialBinding") && value->at("spatialBinding").is_object() &&
                    value->at("action") != "play" && value->at("action") != "fade-in")
                    issue(errors, path + "/spatialBinding", "semantic." + id,
                          "Stopping audio cannot carry a Spatial Binding.");
                if (value->contains("loopRange") && value->at("lifetime") != "desired-loop")
                    issue(errors, path + "/loopRange", "semantic." + id,
                          "Only desired looping audio accepts loopRange.");
                if (value->at("lifetime") == "desired-loop" && value->contains("spatialBinding") &&
                    value->at("spatialBinding").is_object() &&
                    value->at("spatialBinding").contains("sampling") &&
                    value->at("spatialBinding").at("sampling") == "snapshot")
                    issue(errors, path + "/spatialBinding/sampling", "semantic." + id,
                          "Desired looping audio can only track its Spatial Binding.");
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
        } else if (id == "speech.sidecar") {
            if (!value || !value->is_object())
                return;
            const auto& sidecar_recording = value->at("recording");
            // A track made for another recording is measured against that one.
            const auto recording_duration = [&](const auto& track, const std::string& track_path) {
                if (!track.contains("recording"))
                    return sidecar_recording.at("durationMs").template as<double>();
                const auto& own = track.at("recording");
                if (own.at("fingerprint") == sidecar_recording.at("fingerprint"))
                    issue(errors, track_path + "/recording", "semantic." + id,
                          "Name a recording only when it differs from the sidecar's.");
                return own.at("durationMs").template as<double>();
            };
            if (value->contains("visemeTrack")) {
                const auto& track = value->at("visemeTrack");
                const auto duration = recording_duration(track, path + "/visemeTrack");
                const auto& keyframes = track.at("keyframes");
                for (std::size_t at = 0; at < keyframes.size(); ++at) {
                    const auto time_path =
                        path + "/visemeTrack/keyframes/" + std::to_string(at) + "/timeMs";
                    const auto time = keyframes.at(at).at("timeMs").template as<double>();
                    if (time > duration)
                        issue(errors, time_path, "semantic." + id,
                              "A keyframe is after the end of the recording.");
                    if (at > 0 && time <= keyframes.at(at - 1).at("timeMs").template as<double>())
                        issue(errors, time_path, "semantic." + id, "Keyframe times must increase.");
                }
            }
            const auto& tracks = value->at("revealTimingTracks");
            std::set<std::vector<std::string>> identities;
            for (std::size_t i = 0; i < tracks.size(); ++i) {
                const auto& track = tracks.at(i);
                const auto track_path = path + "/revealTimingTracks/" + std::to_string(i);
                const auto duration = recording_duration(track, track_path);
                std::vector<std::string> identity;
                for (const auto* field : {"dialogue", "line", "voiceCue", "textLocale"})
                    identity.push_back(track.at(field).as<std::string>());
                if (!identities.insert(std::move(identity)).second)
                    issue(errors, track_path, "semantic." + id,
                          "Two timing tracks have the same Dialogue, Line, Voice Cue and locale.");
                const auto& markers = track.at("markers");
                for (std::size_t at = 0; at < markers.size(); ++at) {
                    const auto marker_path = track_path + "/markers/" + std::to_string(at);
                    const auto time = markers.at(at).at("timeMs").as<double>();
                    const auto grapheme = markers.at(at).at("grapheme").as<double>();
                    if (time > duration)
                        issue(errors, marker_path + "/timeMs", "semantic." + id,
                              "A marker is after the end of the recording.");
                    if (at == 0)
                        continue;
                    const auto previous_time = markers.at(at - 1).at("timeMs").as<double>();
                    const auto previous_grapheme = markers.at(at - 1).at("grapheme").as<double>();
                    if (time < previous_time || grapheme < previous_grapheme ||
                        (time == previous_time && grapheme == previous_grapheme))
                        issue(errors, marker_path, "semantic." + id,
                              "Marker times and graphemes cannot decrease, and one of them must "
                              "advance.");
                }
            }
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
                if (!source.ends_with(".glb") && !source.ends_with(".gltf") &&
                    !source.ends_with(".vrm") && !source.ends_with(".vrma"))
                    issue(errors, path + "/source/path", "semantic." + id,
                          "Model Assets require a .glb, .gltf, .vrm or .vrma source.");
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
            if (data.contains("speechSidecar") && data.at("kind") != "audio")
                issue(errors, path + "/speechSidecar", "semantic." + id,
                      "Only audio Assets may own a Speech Sidecar.");
            if (data.contains("videoEncoding") && data.at("kind") != "video")
                issue(errors, path + "/videoEncoding", "semantic." + id,
                      "Only video Assets may have video encoding settings.");
            if (data.contains("videoSubtitles")) {
                if (data.at("kind") != "video") {
                    issue(errors, path + "/videoSubtitles", "semantic." + id,
                          "Only video Assets may declare subtitle tracks.");
                } else {
                    std::set<std::string> seen_locales;
                    const auto& subs = data.at("videoSubtitles");
                    for (std::size_t i = 0; i < subs.size(); ++i) {
                        const auto& track = subs.at(i);
                        const auto locale = track.at("locale").as<std::string>();
                        if (!seen_locales.insert(locale).second)
                            issue(errors, path + "/videoSubtitles/" + std::to_string(i) + "/locale",
                                  "semantic." + id,
                                  "Duplicate subtitle track locale '" + locale + "'.");
                    }
                }
            }
            if (data.contains("videoMarkers")) {
                if (data.at("kind") != "video") {
                    issue(errors, path + "/videoMarkers", "semantic." + id,
                          "Only video Assets may declare Playback Markers.");
                } else {
                    std::set<std::string> seen_ids{"start", "end"};
                    const auto& markers = data.at("videoMarkers");
                    for (std::size_t i = 0; i < markers.size(); ++i) {
                        const auto marker_id = markers.at(i).at("id").as<std::string>();
                        if (!seen_ids.insert(marker_id).second)
                            issue(errors, path + "/videoMarkers/" + std::to_string(i) + "/id",
                                  "semantic." + id,
                                  "Playback Marker ID '" + marker_id +
                                      "' must be unique and non-reserved.");
                    }
                }
            }
            if (data.contains("videoMarkerOverrides")) {
                if (data.at("kind") != "video") {
                    issue(errors, path + "/videoMarkerOverrides", "semantic." + id,
                          "Only video Assets may declare Playback Marker overrides.");
                } else {
                    std::set<std::string> seen_locales;
                    const auto& overrides = data.at("videoMarkerOverrides");
                    for (std::size_t i = 0; i < overrides.size(); ++i) {
                        const auto& entry = overrides.at(i);
                        const auto locale = entry.at("locale").as<std::string>();
                        if (!seen_locales.insert(locale).second)
                            issue(errors,
                                  path + "/videoMarkerOverrides/" + std::to_string(i) + "/locale",
                                  "semantic." + id,
                                  "Duplicate Playback Marker override locale '" + locale + "'.");
                        std::set<std::string> seen_ids{"start", "end"};
                        const auto& markers = entry.at("markers");
                        for (std::size_t j = 0; j < markers.size(); ++j) {
                            const auto marker_id = markers.at(j).at("id").as<std::string>();
                            if (!seen_ids.insert(marker_id).second)
                                issue(errors,
                                      path + "/videoMarkerOverrides/" + std::to_string(i) +
                                          "/markers/" + std::to_string(j) + "/id",
                                      "semantic." + id,
                                      "Playback Marker override ID '" + marker_id +
                                          "' must be unique and non-reserved.");
                        }
                    }
                }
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
        } else if (id == "scene.stage-transform-change") {
            if (!value || !value->is_object())
                return;
            const auto member = [&](const char* name) -> const Json* {
                return value->contains(name) ? &value->at(name) : nullptr;
            };
            const auto* set = member("set");
            const auto* clear = member("clear");
            const auto* reset = member("resetAll");
            const bool sets = set && set->is_object() && !set->empty();
            const bool clears = clear && clear->is_array() && !clear->empty();
            if (!sets && !clears && !(reset && reset->is_bool() && reset->as<bool>()))
                issue(errors, path + "/set", "semantic." + id,
                      "Set, clear or reset at least one transform channel.");
            if (sets && set->contains("lens") && set->at("lens").is_object() &&
                set->at("lens").size() != 1)
                issue(errors, path + "/set/lens", "semantic." + id,
                      "Set exactly one of zoom, fovDeg or verticalSize.");
            const auto* aim = sets && set->contains("lookAt") && set->at("lookAt").is_object()
                                  ? &set->at("lookAt")
                                  : nullptr;
            if (aim) {
                const auto aim_path = path + "/set/lookAt";
                if (set->contains("rotationDeg"))
                    issue(errors, aim_path, "semantic." + id,
                          "Set either rotationDeg or lookAt, not both.");
                if (aim->contains("worldPoint") == aim->contains("node"))
                    issue(errors, aim_path, "semantic." + id,
                          "Set exactly one of worldPoint or node.");
                if (aim->contains("offset") && !aim->contains("node"))
                    issue(errors, aim_path + "/offset", "semantic." + id,
                          "Only a lookAt node accepts an offset.");
                if (aim->contains("up") && aim->at("up").is_array() &&
                    std::ranges::all_of(aim->at("up").array_range(), [](const Json& axis) {
                        return axis.is_number() && axis.as<double>() == 0;
                    }))
                    issue(errors, aim_path + "/up", "semantic." + id,
                          "Up must be a nonzero direction.");
            }
            if (!clears)
                return;
            std::set<std::string> cleared;
            for (std::size_t i = 0; i < clear->size(); ++i) {
                if (!clear->at(i).is_string())
                    continue;
                const auto channel = clear->at(i).as<std::string>();
                const auto at = path + "/clear/" + std::to_string(i);
                if (!cleared.insert(channel).second)
                    issue(errors, at, "semantic." + id,
                          "Transform channel " + channel + " is cleared twice.");
                if (sets && (set->contains(channel == "rotation" ? "rotationDeg" : channel) ||
                             (aim && channel == "rotation")))
                    issue(errors, at, "semantic." + id,
                          "Transform channel " + channel + " cannot be both set and cleared.");
            }
        } else if (id == "scene.camera-lens-change") {
            if (!value || !value->is_object())
                return;
            const bool sets = value->contains("set");
            if (sets == value->contains("clear"))
                issue(errors, path + (sets ? "/clear" : "/set"), "semantic." + id,
                      "Set one lens value or clear the lens.");
            if (sets && value->at("set").is_object() && value->at("set").size() != 1)
                issue(errors, path + "/set", "semantic." + id,
                      "Set exactly one of zoom, fovDeg or verticalSize.");
        } else if (id == "scene.stage-camera-selection") {
            if (!value || !value->is_object())
                return;
            const bool camera = value->contains("camera");
            if (camera == value->contains("clear"))
                issue(errors, path + (camera ? "/clear" : "/camera"), "semantic." + id,
                      "Name a Camera or clear the selection.");
            const auto text = [&](const char* name, const char* fallback) {
                return value->contains(name) && value->at(name).is_string()
                           ? value->at(name).as<std::string>()
                           : std::string(fallback);
            };
            const auto selection = text("selectionOwner", "invocation");
            const bool session = text("owner", "") == "runtime-session";
            if (selection != "invocation" && (selection == "runtime-session") != session)
                issue(errors, path + "/selectionOwner", "semantic." + id,
                      session ? "A Session mount accepts only an invocation or Session selection."
                              : "A Session selection requires a Session mount.");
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
            if (command.contains("clipAsset") &&
                (!command.contains("clip") || (!clip_action && action != "stop")))
                report("clipAsset", "clipAsset requires a clip playback action and selector.");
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
            for (const auto& [field, expected] : {std::pair{"gaze", action == "set-gaze"},
                                                  {"ik", action == "set-ik"},
                                                  {"expression", action == "set-expression"},
                                                  {"expressionWeight", action == "set-expression"}})
                if (command.contains(field) != expected)
                    report(field, "Unexpected or missing humanoid command field.");
            if (action == "set-gaze" || action == "clear-gaze" || action == "set-ik" ||
                action == "clear-ik" || action == "set-expression")
                for (const auto* field : {"clip", "node", "transform", "seconds"})
                    if (command.contains(field))
                        report(field, "Unexpected humanoid command field.");
            if (command.contains("visible") != (action == "set-node-visibility"))
                report("visible", "Only set-node-visibility requires a visibility value.");
        } else if (id == "character.blink-target") {
            if (value && value->is_object() &&
                int(value->contains("morphWeights")) + int(value->contains("clip")) +
                        int(value->contains("vrm")) !=
                    1)
                issue(errors, path, "semantic." + id,
                      "Blink requires exactly one morph, clip, or VRM target.");
        } else if (id == "character.blink-range") {
            if (value && value->is_object() && value->contains("minIntervalMs") &&
                value->contains("maxIntervalMs") &&
                value->at("minIntervalMs").as<double>() > value->at("maxIntervalMs").as<double>())
                issue(errors, path + "/minIntervalMs", "semantic." + id,
                      "Minimum blink interval must not exceed maximum blink interval.");
        } else if (id == "character.viseme-binding") {
            const bool has_morph = value && value->is_object() && value->contains("morphWeights") &&
                                   value->at("morphWeights").is_object() &&
                                   !value->at("morphWeights").empty();
            const bool has_expr = value && value->is_object() &&
                                  value->contains("expressionWeights") &&
                                  value->at("expressionWeights").is_object() &&
                                  !value->at("expressionWeights").empty();
            if (!has_morph && !has_expr)
                issue(errors, path, "semantic." + id,
                      "Viseme binding requires at least one morph or expression weight.");
        } else if (id == "character.viseme-bindings-nonempty") {
            if (!value || !value->is_object() || value->empty())
                issue(errors, path, "semantic." + id,
                      "Standalone viseme speaking requires at least one viseme binding.");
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
        } else if (id == "spatial.parameter-patch") {
            namespace registry = noveltea::stage_node_registry;
            if (!value || !value->is_object())
                return;
            for (const auto& item : value->object_range()) {
                std::vector<double> components;
                if (item.value().is_array())
                    for (const auto& number : item.value().array_range())
                        components.push_back(number.is_number()
                                                 ? number.as<double>()
                                                 : std::numeric_limits<double>::quiet_NaN());
                else if (item.value().is_number())
                    components.push_back(item.value().as<double>());
                const auto found = registry::resolve_parameter_path(
                    std::string(item.key()), registry::ParameterWriter::scene);
                if (!found.descriptor ||
                    !registry::parameter_accepts(*found.descriptor, components))
                    issue(errors, path + "/" + pointer_token(std::string(item.key())),
                          "semantic." + id, "Unknown Stage parameter or value outside its domain.");
            }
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
            bool has_hdr_output = false;
            if (value->contains("outputs") && value->at("outputs").is_array())
                for (const auto& item : value->at("outputs").array_range())
                    if (item.is_object() && item.contains("colorPipeline") &&
                        item.at("colorPipeline") == "hdr")
                        has_hdr_output = true;
            std::set<std::string> output_names;
            if (value->contains("outputs") && value->at("outputs").is_array())
                for (std::size_t i = 0; i < value->at("outputs").size(); ++i) {
                    const auto& item = value->at("outputs").at(i);
                    if (item.is_object() && item.contains("target") &&
                        item.at("target").is_object() && item.at("target").contains("kind")) {
                        const auto& target = item.at("target");
                        const auto output_path = path + "/outputs/" + std::to_string(i);
                        const bool surface = target.at("kind") == "surface";
                        if (surface && item.contains("id"))
                            issue(errors, output_path + "/id", "semantic." + id,
                                  "A surface output is named by its surface.");
                        const auto& owner = surface ? target : item;
                        const auto* key = surface ? "surface" : "id";
                        if (owner.contains(key) && owner.at(key).is_string() &&
                            !output_names.insert(owner.at(key).as<std::string>()).second)
                            issue(errors, output_path + (surface ? "/target/surface" : "/id"),
                                  "semantic." + id,
                                  "Viewport IDs and surface names must be unique within a Stage.");
                    }
                    if (item.is_object() && item.contains("bloom") &&
                        (!item.contains("colorPipeline") || item.at("colorPipeline") != "hdr"))
                        issue(errors, path + "/outputs/" + std::to_string(i) + "/bloom",
                              "semantic." + id, "Bloom requires an HDR output.");
                }
            if (canvas && !has_hdr_output && value->contains("toneMapping") &&
                value->at("toneMapping") != "none")
                issue(errors, path + "/toneMapping", "semantic." + id,
                      "Canvas2D requires tone mapping to be none unless an output uses HDR.");
            if (canvas && value->contains("springWind"))
                issue(errors, path + "/springWind", "semantic." + id,
                      "Spring wind requires World3D.");
            if (value->contains("audioListener")) {
                const auto& listener = value->at("audioListener");
                const Json* siblings = &value->at("nodes");
                bool owned = listener.is_object() && listener.contains("compositionInstances") &&
                             listener.contains("terminal") && siblings->is_array() &&
                             listener.at("compositionInstances").empty() &&
                             !listener.at("terminal").empty();
                if (owned)
                    for (const auto& segment : listener.at("terminal").array_range()) {
                        const Json* next = nullptr;
                        if (siblings)
                            for (const auto& node : siblings->array_range())
                                if (node.contains("id") && node.at("id") == segment)
                                    next = &node;
                        if (!next) {
                            owned = false;
                            break;
                        }
                        siblings = next->contains("children") ? &next->at("children") : nullptr;
                    }
                if (!owned)
                    issue(errors, path + "/audioListener", "semantic." + id,
                          "The Audio Listener must be a Node owned by this Stage.");
            }
            const auto visit = [&](const auto& self, const Json& nodes, const std::string& base,
                                   const bool parent_tilted = false, const Json* parent = nullptr,
                                   const std::vector<std::string>& parent_path = {}) -> void {
                if (!nodes.is_array())
                    return;
                const bool world = value->contains("space") && value->at("space") == "world-3d";
                for (std::size_t i = 0; i < nodes.size(); ++i) {
                    const auto& node = nodes.at(i);
                    if (!node.is_object())
                        continue;
                    const auto location = base + "/" + std::to_string(i);
                    if (node.contains("modelSocket")) {
                        const auto& socket = node.at("modelSocket");
                        const bool has_cast = socket.is_object() && socket.contains("cast");
                        if (has_cast) {
                            const auto cast_id = socket.at("cast").is_string()
                                                     ? socket.at("cast").as<std::string>()
                                                     : std::string{};
                            bool matched = false;
                            if (value->contains("cast") && value->at("cast").is_array())
                                for (const auto& entry : value->at("cast").array_range())
                                    if (entry.is_object() && entry.contains("id") &&
                                        entry.at("id").is_string() &&
                                        entry.at("id").as<std::string>() == cast_id &&
                                        entry.contains("node") && entry.at("node").is_array()) {
                                        std::vector<std::string> entry_path;
                                        for (const auto& seg : entry.at("node").array_range())
                                            if (seg.is_string())
                                                entry_path.push_back(seg.as<std::string>());
                                        if (entry_path == parent_path) {
                                            matched = true;
                                            break;
                                        }
                                    }
                            if (canvas || parent_path.empty() || !world || !matched)
                                issue(errors, location + "/modelSocket/cast", "semantic." + id,
                                      "A cast Model Socket requires its Stage Cast entry on the "
                                      "immediate parent anchor of a World3D Stage.");
                        } else if (canvas || !parent || !parent->contains("model")) {
                            issue(errors, location + "/modelSocket", "semantic." + id,
                                  "A Model Socket requires a World Model on the immediate parent.");
                        }
                    }
                    namespace registry = stage_node_registry;
                    registry::Counts counts{};
                    for (unsigned j = 0; j < registry::rules.size(); ++j) {
                        const auto name = std::string(registry::rules[j].id);
                        if (node.contains(name)) {
                            const auto& field = node.at(name);
                            counts[j] = field.is_array() ? static_cast<unsigned>(field.size()) : 1u;
                        }
                    }
                    using A = registry::Attachment;
                    if (node.contains("inputRegion"))
                        ++counts[static_cast<unsigned>(A::inputRegions)];
                    counts[static_cast<unsigned>(A::visual)] =
                        node.contains("visual") || node.contains("visualOutput") ||
                        node.contains("visualColor") || node.contains("materialApplication");
                    counts[static_cast<unsigned>(A::flatten)] = node.contains("flatten") &&
                                                                node.at("flatten").is_bool() &&
                                                                node.at("flatten").as<bool>();
                    const auto field = [](const Json& object, std::string_view key) -> const Json* {
                        return object.is_object() && object.contains(key) ? &object.at(key)
                                                                          : nullptr;
                    };
                    const auto* mesh = field(node, "mesh");
                    const auto* primitive = mesh ? field(*mesh, "primitive") : nullptr;
                    const auto* bindings = field(node, "bindings");
                    const bool canvas_pointer_bounds =
                        counts[static_cast<unsigned>(A::visual)] || node.contains("sourceUv") ||
                        (bindings && (bindings->contains("visual.source") ||
                                      bindings->contains("visual.tint"))) ||
                        (counts[static_cast<unsigned>(A::flatten)] &&
                         node.contains("flattenBounds"));
                    const bool derived_pointer_bounds =
                        (!canvas && primitive && *primitive == "plane") ||
                        (!world && canvas_pointer_bounds);
                    const auto check_brush = [&](const Json& attachment, const std::string& at) {
                        const auto* brush = field(attachment, "pointerBrush");
                        if (brush && brush->is_object() && !brush->contains("interactionBounds") &&
                            !derived_pointer_bounds)
                            issue(errors, at + "/pointerBrush/interactionBounds", "semantic." + id,
                                  "Pointer brush requires interactionBounds on a Node without "
                                  "bounded geometry.");
                    };
                    if (const auto* simulation = field(node, "simulationSurface"))
                        check_brush(*simulation, location + "/simulationSurface");
                    if (const auto* emitter = field(node, "particleEmitter");
                        emitter && emitter->is_object()) {
                        if (const auto* burst = field(*emitter, "burstCount");
                            burst && burst->is_number()) {
                            const auto* capacity = field(*emitter, "maxParticles");
                            if (burst->template as<double>() >
                                (capacity && capacity->is_number() ? capacity->template as<double>()
                                                                   : 1024.0))
                                issue(errors, location + "/particleEmitter/burstCount",
                                      "semantic." + id, "burstCount must not exceed maxParticles.");
                        }
                        if (const auto* compositing = field(node, "compositing");
                            compositing && !counts[static_cast<unsigned>(A::flatten)])
                            for (const auto* key : {"emission", "colorMatrix"})
                                if (field(*compositing, key))
                                    issue(errors, location + "/compositing/" + key,
                                          "semantic." + id,
                                          "A Particle Emitter supports only Blend Mode and Visual "
                                          "Mask.");
                        if (const auto* brush = field(*emitter, "pointerBrush");
                            brush && brush->is_object() && !brush->contains("interactionBounds"))
                            issue(errors,
                                  location + "/particleEmitter/pointerBrush/interactionBounds",
                                  "semantic." + id,
                                  "Particle Emitter pointer brush requires interactionBounds.");
                    }
                    bool tilted = parent_tilted;
                    if (const auto* transform = field(node, "transform"))
                        if (const auto* rotation = field(*transform, "rotationDeg"))
                            tilted |= core::has_pitch_or_roll(
                                core::euler_yxz_degrees(json_vec3(*rotation)));
                    if (const auto* colliders = field(node, "colliders");
                        colliders && colliders->is_array()) {
                        const auto space = canvas  ? std::optional{core::ColliderSpace::Canvas}
                                           : world ? std::optional{core::ColliderSpace::World}
                                                   : std::nullopt;
                        std::set<std::string> names;
                        for (std::size_t j = 0; j < colliders->size(); ++j) {
                            const auto& item = colliders->at(j);
                            const auto at = location + "/colliders/" + std::to_string(j);
                            const auto collider = authored_collider(item);
                            if (!collider)
                                continue; // The schema already reported its shape.
                            if (!names.insert(collider->id.text()).second)
                                issue(errors, at + "/id", "semantic." + id,
                                      "Duplicate Collider ID '" + collider->id.text() + "'.");
                            if (const auto problem = core::collider_problem(*collider, space))
                                issue(errors, at, "semantic." + id, *problem);
                            else if (!canvas && tilted &&
                                     collider->role == core::ColliderRole::Containment)
                                issue(errors, at + "/role", "semantic." + id,
                                      "A containment Collider must stay upright. Remove pitch and "
                                      "roll from this Node and its parents.");
                        }
                    }
                    std::set<std::string> motion_entries;
                    if (const auto* motion = field(node, "motion"); motion && motion->is_array())
                        for (std::size_t j = 0; j < motion->size(); ++j) {
                            const auto& entry = motion->at(j);
                            const auto* entry_id = field(entry, "id");
                            if (!entry_id || !entry_id->is_string())
                                continue;
                            const auto name = entry_id->template as<std::string>();
                            const auto at = location + "/motion/" + std::to_string(j);
                            if (!motion_entries.insert(name).second)
                                issue(errors, at + "/id", "semantic." + id,
                                      "Duplicate Ambient Motion Entry ID '" + name + "'.");
                            if (!entry.contains("track") &&
                                !(bindings && field(*bindings, "motion." + name + ".track")))
                                issue(errors, at + "/track", "semantic." + id,
                                      "An Ambient Motion Entry needs a track or a binding that "
                                      "supplies one.");
                        }
                    if (bindings && bindings->is_object())
                        for (const auto& binding : bindings->object_range()) {
                            const std::string target(binding.key());
                            const auto& value = binding.value();
                            if (value.is_object()) {
                                if (const auto* from = field(value, "from");
                                    from && from->is_array() && from->size() == 2 &&
                                    from->at(0).is_number() && from->at(1).is_number() &&
                                    !(from->at(0).template as<double>() <
                                      from->at(1).template as<double>())) {
                                    issue(errors,
                                          location + "/bindings/" + pointer_token(target) + "/from",
                                          "semantic." + id,
                                          "Response Mapping requires from[0] < from[1].");
                                }
                            }
                            if (!target.starts_with("motion."))
                                continue;
                            const auto separator = target.rfind('.');
                            const auto name = separator > 7 ? target.substr(7, separator - 7) : "";
                            const auto suffix = target.substr(separator + 1);
                            if (!motion_entries.contains(name) ||
                                (suffix != "track" && suffix != "enabled" &&
                                 suffix != "playbackRate"))
                                issue(errors, location + "/bindings/" + pointer_token(target),
                                      "semantic." + id,
                                      "A motion binding must be motion.<entry>.track, .enabled or "
                                      ".playbackRate for an entry of this Node.");
                        }
                    if (const auto* drivers = field(node, "reactiveDrivers");
                        drivers && drivers->is_array())
                        for (std::size_t j = 0; j < drivers->size(); ++j)
                            check_brush(drivers->at(j),
                                        location + "/reactiveDrivers/" + std::to_string(j));
                    const auto local_bounds = [&](const Json& owner, const char* name,
                                                  const std::string& pointer) {
                        const auto edge = [&](const Json& rect, const char* key) {
                            return rect.contains(key) && rect.at(key).is_number()
                                       ? rect.at(key).as<double>()
                                       : 0.0;
                        };
                        const auto& rect = owner.at(name);
                        if (!rect.is_object())
                            return;
                        const double x = edge(rect, "x"), y = edge(rect, "y");
                        constexpr double limit = registry::maximum_local_edge;
                        if (x < -limit || y < -limit || x + edge(rect, "width") > limit ||
                            y + edge(rect, "height") > limit)
                            issue(errors, pointer, "semantic." + id,
                                  "Local bounds must stay within ±1048576.");
                    };
                    if (node.contains("flattenBounds")) {
                        if (!counts[static_cast<unsigned>(A::flatten)])
                            issue(errors, location + "/flattenBounds", "semantic." + id,
                                  "Flatten bounds require a flattened group.");
                        local_bounds(node, "flattenBounds", location + "/flattenBounds");
                    }
                    const auto blurred = [](const Json& compositing) {
                        return compositing.contains("blurRadius") &&
                               compositing.at("blurRadius").is_number() &&
                               compositing.at("blurRadius").as<double>() > 0;
                    };
                    if (node.contains("compositing") && node.at("compositing").is_object() &&
                        blurred(node.at("compositing")) &&
                        !counts[static_cast<unsigned>(A::flatten)])
                        issue(errors, location + "/compositing/blurRadius", "semantic." + id,
                              "Blur requires a flattened group.");
                    if (node.contains("compositing") && node.at("compositing").is_object() &&
                        node.at("compositing").contains("clip")) {
                        const auto& compositing = node.at("compositing");
                        if (world)
                            issue(errors, location + "/compositing/clip", "semantic." + id,
                                  "A child clip requires a Canvas Stage.");
                        local_bounds(compositing, "clip", location + "/compositing/clip");
                        // A clip alone needs no drawable. Output effects always do.
                        if (!compositing.contains("emission") && !compositing.contains("mask") &&
                            !blurred(compositing) &&
                            (!compositing.contains("blendMode") ||
                             compositing.at("blendMode") == "normal") &&
                            (!compositing.contains("colorMatrix") ||
                             is_identity_color_matrix(compositing.at("colorMatrix"))))
                            counts[static_cast<unsigned>(A::compositing)] = 0;
                    }
                    if (node.contains("compositing") && node.at("compositing").is_object() &&
                        registry::emission_requires_unmaterialed_mesh &&
                        node.at("compositing").contains("emission") && node.contains("mesh") &&
                        node.at("mesh").contains("materialApplication"))
                        issue(errors, location + "/compositing/emission", "semantic." + id,
                              "Emission requires a Mesh without a Material.");
                    if (node.contains("compositing") && node.at("compositing").is_object() &&
                        node.at("compositing").contains("mask") &&
                        node.at("compositing").at("mask").is_object()) {
                        const auto& mask = node.at("compositing").at("mask");
                        if (mask.contains("image") == mask.contains("output"))
                            issue(errors, location + "/compositing/mask", "semantic." + id,
                                  "A Visual Mask uses either an image or a Stage Output.");
                        if (counts[static_cast<unsigned>(A::flatten)] &&
                            !node.contains("flattenBounds") && mask.contains("coordinates") &&
                            mask.at("coordinates") == "local")
                            issue(errors, location + "/compositing/mask/coordinates",
                                  "semantic." + id,
                                  "A local-space Visual Mask on a flattened group requires "
                                  "flattenBounds.");
                        const Json none = Json::object();
                        const auto& mesh = node.contains("mesh") && node.at("mesh").is_object()
                                               ? node.at("mesh")
                                               : none;
                        if (registry::visual_mask_requires_transparent_mesh &&
                            node.contains("mesh") && !mesh.contains("materialApplication") &&
                            !(mesh.contains("transparent") && mesh.at("transparent").is_bool() &&
                              mesh.at("transparent").as<bool>()))
                            issue(errors, location + "/compositing/mask", "semantic." + id,
                                  "A Visual Mask on a Mesh requires a transparent Mesh.");
                    }
                    for (const auto& item : registry::parameters) {
                        // Authored as a hex string, which the record schema checks.
                        if (item.type == registry::ParameterType::rgb)
                            continue;
                        const auto attachment = std::string(item.attachment);
                        if (!node.contains(attachment) || !node.at(attachment).is_object())
                            continue;
                        const Json* owner = &node.at(attachment);
                        if (!item.behavior.empty() &&
                            !(owner->contains("kind") && owner->at("kind") == item.behavior))
                            continue;
                        const auto check = [&](std::string_view influence) {
                            auto pointer = location + "/" + attachment;
                            const Json* value = owner;
                            const auto enter = [&](std::string_view key) {
                                pointer += "/" + std::string(key);
                                value = value->is_object() && value->contains(key) ? &value->at(key)
                                                                                   : nullptr;
                            };
                            if (!influence.empty())
                                enter(influence);
                            for (std::string_view path = item.parameter; value && !path.empty();) {
                                const auto dot = path.find('.');
                                const auto key = path.substr(0, dot);
                                path = dot == path.npos ? std::string_view{} : path.substr(dot + 1);
                                enter(key);
                            }
                            if (!value)
                                return;
                            std::vector<double> components;
                            const auto add = [&](const Json& number) {
                                components.push_back(
                                    number.is_number() ? number.as<double>()
                                                       : std::numeric_limits<double>::quiet_NaN());
                            };
                            if (value->is_array())
                                for (const auto& number : value->array_range())
                                    add(number);
                            else
                                add(*value);
                            if (!registry::parameter_accepts(item, components))
                                issue(errors, pointer, "semantic." + id,
                                      "Stage parameter " + std::string(item.parameter) +
                                          " is outside its domain.");
                        };
                        if (!item.influences)
                            check({});
                        else
                            for (const auto influence : registry::parameter_influences)
                                check(influence);
                    }
                    if (node.contains("deformation")) {
                        if (!node.contains("gridMesh"))
                            issue(errors, location + "/deformation", "semantic." + id,
                                  "Deformation requires gridMesh.");
                        if (counts[static_cast<unsigned>(A::flatten)] &&
                            !node.contains("flattenBounds"))
                            issue(errors, location + "/deformation", "semantic." + id,
                                  "Deformation of a flattened group requires flattenBounds.");
                    }
                    bool billboard = false;
                    if (node.contains("transform") && node.at("transform").is_object()) {
                        const auto& transform = node.at("transform");
                        if (transform.contains("billboard") &&
                            transform.at("billboard").is_string() &&
                            transform.at("billboard").as<std::string>() != "none")
                            billboard = true;
                    }
                    if (!registry::valid_billboard(canvas, world, billboard))
                        issue(errors, location + "/transform/billboard", "semantic." + id,
                              "Billboard requires World3D.");
                    if (const auto invalid = registry::validate(counts, canvas, world, billboard);
                        !invalid.empty()) {
                        const auto authored_field = [&](std::string_view attachment) {
                            if (attachment == "visual" && !node.contains("visual"))
                                return node.contains("visualOutput")
                                           ? std::string_view("visualOutput")
                                       : node.contains("visualColor")
                                           ? std::string_view("visualColor")
                                           : std::string_view("materialApplication");
                            if (attachment == "inputRegions" && !node.contains("inputRegions"))
                                return std::string_view("inputRegion");
                            return attachment;
                        };
                        const auto field = std::string(authored_field(invalid.id));
                        const auto message =
                            invalid.conflicts_with.empty()
                                ? "Invalid Stage Node attachment: " + field
                                : "Conflicting Stage Node attachments: " + field + " and " +
                                      std::string(authored_field(invalid.conflicts_with)) + ".";
                        issue(errors, location + "/" + field,
                              "semantic.spatial.attachment_conflict", message);
                    }
                    if (node.contains("gridMesh")) {
                        const auto& grid = node.at("gridMesh");
                        const auto axis = [&](const char* name) -> std::uint64_t {
                            return grid.is_object() && grid.contains(name) &&
                                           grid.at(name).is<std::uint64_t>()
                                       ? grid.at(name).as<std::uint64_t>()
                                       : 0;
                        };
                        std::string primitive;
                        if (node.contains("mesh") && node.at("mesh").is_object() &&
                            node.at("mesh").contains("primitive") &&
                            node.at("mesh").at("primitive").is_string())
                            primitive = node.at("mesh").at("primitive").as<std::string>();
                        if (!registry::grid_mesh_eligible(counts, canvas, world, primitive))
                            issue(errors, location + "/gridMesh", "semantic." + id,
                                  "Grid mesh requires a Visual, a flattened group, or a "
                                  "World plane.");
                        else if (!registry::valid_grid_mesh(axis("columns"), axis("rows")))
                            issue(errors, location + "/gridMesh", "semantic." + id,
                                  "Grid mesh allows at most " +
                                      std::to_string(registry::grid_mesh_max_vertices) +
                                      " vertices.");
                    }
                    if (node.contains("layoutSurface") && node.contains("mesh") &&
                        node.at("mesh").is_object()) {
                        const auto& mesh = node.at("mesh");
                        unsigned region_count = 0;
                        bool rectangular = true;
                        const auto region = [&](const Json& item) {
                            ++region_count;
                            if (!item.is_object() || !item.contains("shape") ||
                                !item.at("shape").is_string()) {
                                rectangular = false;
                                return;
                            }
                            const auto shape = item.at("shape").as<std::string>();
                            const bool has_nonzero_tolerance =
                                item.contains("hitTolerance") &&
                                (!item.at("hitTolerance").is_number() ||
                                 item.at("hitTolerance").as<double>() != 0.0);
                            rectangular &= (shape == "bounds" || shape == "rect" ||
                                            shape == "normalized-rect") &&
                                           !item.contains("polygon") && !has_nonzero_tolerance;
                        };
                        if (node.contains("inputRegion"))
                            region(node.at("inputRegion"));
                        if (node.contains("inputRegions") && node.at("inputRegions").is_array())
                            for (const auto& item : node.at("inputRegions").array_range())
                                region(item);
                        const std::string primitive =
                            mesh.contains("primitive") && mesh.at("primitive").is_string()
                                ? mesh.at("primitive").as<std::string>()
                                : std::string{};
                        if (!registry::valid_layout_panel_pairing(
                                primitive, mesh.contains("materialApplication"), region_count,
                                rectangular))
                            issue(errors, location + "/layoutSurface", "semantic." + id,
                                  "Layout Surface requires an un-materialed plane and at most one "
                                  "rectangular Input Region.");
                    }
                    if (node.contains("compositing") && node.at("compositing").is_object() &&
                        node.contains("mesh") && node.at("mesh").is_object()) {
                        const auto& compositing = node.at("compositing");
                        const auto& mesh = node.at("mesh");
                        const auto mode = compositing.contains("blendMode") &&
                                                  compositing.at("blendMode").is_string()
                                              ? compositing.at("blendMode").as<std::string>()
                                              : std::string{};
                        const bool transparent = mesh.contains("transparent") &&
                                                 mesh.at("transparent").is_bool() &&
                                                 mesh.at("transparent").as<bool>();
                        if (!transparent && !mesh.contains("materialApplication") &&
                            std::ranges::any_of(registry::blend_modes, [&](const auto& rule) {
                                return rule.id == mode && rule.requires_transparent_mesh;
                            }))
                            issue(errors, location + "/compositing/blendMode", "semantic." + id,
                                  "Blend Mode on a Mesh requires a transparent Mesh.");
                    }
                    if (node.contains("visualOutput") && node.contains("visual"))
                        issue(errors, location + "/visualOutput", "semantic." + id,
                              "A Visual shows either a source or a Stage Output.");
                    if (node.contains("mesh") && node.at("mesh").is_object()) {
                        const auto& mesh = node.at("mesh");
                        if (mesh.contains("output") &&
                            (mesh.contains("texture") || mesh.contains("materialApplication") ||
                             node.contains("layoutSurface")))
                            issue(errors, location + "/mesh/output", "semantic." + id,
                                  "A Mesh that shows a Stage Output cannot have a texture, a "
                                  "Material or a Layout Surface.");
                        if (mesh.contains("materialApplication") && mesh.contains("transparent"))
                            issue(errors, location + "/mesh/transparent", "semantic." + id,
                                  "Mesh transparency is controlled by its Material alpha mode.");
                        if (mesh.contains("transparent") && mesh.at("transparent").is_bool() &&
                            mesh.at("transparent").as<bool>() && mesh.contains("castShadows") &&
                            mesh.at("castShadows").is_bool() && mesh.at("castShadows").as<bool>())
                            issue(errors, location + "/mesh/castShadows", "semantic." + id,
                                  "Blend-only Mesh cannot cast shadows.");
                    }
                    if (node.contains("controller") && node.at("controller").is_object() &&
                        node.at("controller").contains("activityContract")) {
                        if (seen || !value->contains("space"))
                            issue(errors, location + "/controller/activityContract",
                                  "semantic." + id,
                                  "Only one Stage-owned node may declare an activity contract.");
                        seen = true;
                    }
                    if (node.contains("children") && node.at("children").is_array()) {
                        auto next_path = parent_path;
                        if (node.contains("id") && node.at("id").is_string())
                            next_path.push_back(node.at("id").as<std::string>());
                        self(self, node.at("children"), location + "/children", tilted, &node,
                             next_path);
                    }
                }
            };
            visit(visit, value->at("nodes"), path + "/nodes");
        } else if (id == "spatial.layout-surface-size") {
            if (!value || !value->is_object())
                return;
            if (value->contains("width") && value->contains("height") &&
                value->at("width").is_number() && value->at("height").is_number() &&
                value->at("width").as<double>() * value->at("height").as<double>() >
                    static_cast<double>(core::max_stage_surface_pixels))
                issue(errors, path, "semantic." + id,
                      "A surface can have at most 16777216 pixels.");
        } else if (id == "spatial.surface-output") {
            if (!value || !value->is_object())
                return;
            const bool width = value->contains("width"), height = value->contains("height");
            if (width != height)
                issue(errors, path, "semantic." + id,
                      "A fixed surface size needs both width and height.");
            else if (width && value->contains("scale"))
                issue(errors, path, "semantic." + id,
                      "Use either a scale or a fixed surface size.");
            else if (width && value->at("width").is_number() && value->at("height").is_number() &&
                     value->at("width").as<double>() * value->at("height").as<double>() >
                         static_cast<double>(core::max_stage_surface_pixels))
                issue(errors, path, "semantic." + id,
                      "A surface can have at most 16777216 pixels.");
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
        } else if (id == "layout.feed-contract") {
            if (!value || !value->is_object())
                return;
            if (value->size() > core::max_feed_contract_ports)
                issue(errors, path, "semantic." + id,
                      "Layout contract may declare at most 32 feed ports.");
        } else if (id == "layout.hud-contract") {
            if (!value || !value->is_object())
                return;
            const Json empty = Json::object();
            const auto& fields = value->contains("fields") && value->at("fields").is_object()
                                     ? value->at("fields")
                                     : empty;
            const auto& events = value->contains("events") && value->at("events").is_object()
                                     ? value->at("events")
                                     : empty;
            if (fields.size() > core::max_hud_contract_fields)
                issue(errors, path + "/fields", "semantic." + id,
                      "HUD contract may declare at most 64 fields.");
            if (events.size() > core::max_hud_contract_events)
                issue(errors, path + "/events", "semantic." + id,
                      "HUD contract may declare at most 64 events.");
            Json snapshot = Json::object();
            for (const auto& entry : fields.object_range()) {
                const auto field_path = path + "/fields/" + entry.key();
                if (!entry.value().is_object() || !entry.value().contains("defaultValue"))
                    issue(errors, field_path + "/defaultValue", "semantic." + id,
                          "HUD field '" + entry.key() + "' requires a defaultValue.");
                else
                    snapshot[entry.key()] = entry.value().at("defaultValue");
                validate_hud_shape_json(entry.value(), 1, field_path, errors);
            }
            if (const auto bytes = json_logical_bytes(snapshot);
                !bytes || *bytes > core::max_hud_snapshot_bytes)
                issue(errors, path + "/fields", "semantic." + id,
                      "HUD contract defaults exceed the 64 KiB logical byte limit.");
            for (const auto& event_entry : events.object_range()) {
                const auto event_path = path + "/events/" + event_entry.key();
                if (!event_entry.value().is_object() || !event_entry.value().contains("fields") ||
                    !event_entry.value().at("fields").is_object())
                    continue;
                for (const auto& field_entry : event_entry.value().at("fields").object_range()) {
                    if (field_entry.value().is_object() && field_entry.value().contains("shape"))
                        validate_hud_shape_json(
                            field_entry.value().at("shape"), 1,
                            event_path + "/fields/" + field_entry.key() + "/shape", errors);
                }
            }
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

    void parse(std::size_t idx, Value& value, const std::string& path,
               std::vector<Diagnostic>& errors, std::size_t depth = 0)
    {
        if (++visits_ > 200000 || depth > 256) {
            issue(errors, path, "contract.limit", "Native certification traversal limit exceeded.");
            return;
        }
        const auto& entry = contracts_.entries[idx];
        const auto kind = entry.kind;
        const auto before = errors.size();
        if (kind == NodeKind::Default && !value) {
            value = entry.operations_json->at(0).at("value");
        } else if (kind == NodeKind::Optional && !value) {
            // Inner defaults/overwrites may materialize an omitted optional value.
            Value candidate;
            std::vector<Diagnostic> inner_errors;
            parse(entry.inner_index, candidate, path, inner_errors, depth + 1);
            if (inner_errors.empty())
                value = std::move(candidate);
            for (const auto& error : inner_errors)
                if (error.code.starts_with("contract."))
                    errors.push_back(error);
        } else if (kind == NodeKind::Nullable && value && value->is_null()) {
        } else if (kind == NodeKind::Lazy || kind == NodeKind::Default ||
                   kind == NodeKind::Optional || kind == NodeKind::Nullable) {
            parse(entry.inner_index, value, path, errors, depth + 1);
        } else if (kind == NodeKind::Pipe) {
            parse(entry.in_index, value, path, errors, depth + 1);
            if (errors.size() == before)
                parse(entry.out_index, value, path, errors, depth + 1);
        } else if (kind == NodeKind::Transform) {
            for (const auto& op : entry.operations_json->array_range())
                operation(op, value, path, errors);
        } else if (kind == NodeKind::Union) {
            const auto branches = tagged_union_branches(contracts_, idx, value ? &*value : nullptr);
            if (!branches.invalid_tag.empty()) {
                issue(errors, path + "/" + pointer_token(branches.invalid_tag),
                      "schema.discriminator", "Unknown or missing union discriminator.");
            } else if (value && branches.indices.size() == 1) {
                parse(branches.indices.front(), value, path, errors, depth + 1);
            } else {
                std::vector<Diagnostic> best;
                bool accepted = false;
                for (const auto branch_idx : branches.indices) {
                    auto candidate = value;
                    std::vector<Diagnostic> branch_errors;
                    parse(branch_idx, candidate, path, branch_errors, depth + 1);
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
            if (kind != NodeKind::Record)
                structural(entry.validation, *value, path, errors);
            // A strict object's unknown-key issue must not hide a missing or
            // invalid *known* field. Zod reports both in one parse, and the
            // actionable nested field is important for Gameplay Commands.
            if (errors.size() != before && kind != NodeKind::Object)
                return;
            // A wrong-type object has no children to traverse. `contains()` on
            // a scalar throws in jsoncons and obscures the offending pointer.
            if (kind == NodeKind::Object && !value->is_object())
                return;
            if (kind == NodeKind::Object) {
                for (const auto& child : entry.object_children) {
                    Value nested;
                    auto found = value->find(child.key);
                    const bool existed = (found != value->object_range().end());
                    if (existed)
                        nested = std::move(found->value());
                    parse(child.node_index, nested, path + "/" + pointer_token(child.key), errors,
                          depth + 1);
                    if (nested) {
                        if (existed)
                            found->value() = std::move(*nested);
                        else
                            value->insert_or_assign(child.key, std::move(*nested));
                    }
                }
                const auto& children = *entry.children_json;
                if (entry.catchall_index != invalid_node_index) {
                    for (auto& item : value->object_range()) {
                        if (children.contains(item.key()))
                            continue;
                        Value nested = std::move(item.value());
                        parse(entry.catchall_index, nested, path + "/" + pointer_token(item.key()),
                              errors, depth + 1);
                        if (nested)
                            item.value() = std::move(*nested);
                    }
                } else {
                    std::vector<std::string> unknown;
                    for (const auto& item : value->object_range())
                        if (!children.contains(item.key()))
                            unknown.emplace_back(item.key());
                    for (const auto& key : unknown)
                        value->erase(key);
                }
            } else if (kind == NodeKind::Array) {
                if (!value->is_array()) {
                    issue(errors, path, "schema.type", "Expected array.");
                    return;
                }
                if (entry.element_index != invalid_node_index) {
                    const auto count = value->size();
                    for (std::size_t index = 0; index < count; ++index) {
                        Value nested = std::move(value->at(index));
                        parse(entry.element_index, nested, path + "/" + std::to_string(index),
                              errors, depth + 1);
                        if (nested)
                            value->at(index) = std::move(*nested);
                    }
                }
            } else if (kind == NodeKind::Tuple) {
                if (!value->is_array()) {
                    issue(errors, path, "schema.type", "Expected array.");
                    return;
                }
                const std::size_t fixed = entry.tuple_elements.size();
                if (entry.rest_index == invalid_node_index && value->size() > fixed)
                    issue(errors, path, "schema.maxItems", "Too many tuple elements.");
                const auto count = std::max(fixed, value->size());
                for (std::size_t index = 0; index < count; ++index) {
                    const std::size_t child_idx =
                        index < fixed ? entry.tuple_elements[index] : entry.rest_index;
                    if (child_idx == invalid_node_index)
                        continue;
                    Value nested;
                    const bool in_bounds = index < value->size();
                    if (in_bounds)
                        nested = std::move(value->at(index));
                    parse(child_idx, nested, path + "/" + std::to_string(index), errors, depth + 1);
                    if (nested && in_bounds)
                        value->at(index) = std::move(*nested);
                    else if (nested)
                        value->push_back(std::move(*nested));
                }
            } else if (kind == NodeKind::Record) {
                if (!value->is_object()) {
                    issue(errors, path, "schema.type", "Expected object.");
                    return;
                }
                struct RecordItem {
                    std::string key;
                    std::string normalized_key;
                    Json* value;
                    bool has_value = false;
                };
                std::vector<RecordItem> items;
                items.reserve(value->size());
                for (auto& member : value->object_range())
                    items.push_back({std::string(member.key()), {}, &member.value(), false});
                if (items.size() > 1) {
                    std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
                        const auto left = javascript_array_index(a.key);
                        const auto right = javascript_array_index(b.key);
                        return left ? (!right || *left < *right) : false;
                    });
                }
                for (auto& item : items) {
                    const auto item_path = path + "/" + pointer_token(item.key);
                    Value parsed_key = item.key;
                    parse(entry.key_index, parsed_key, item_path, errors, depth + 1);
                    Value nested = std::move(*item.value);
                    parse(entry.value_index, nested, item_path, errors, depth + 1);
                    if (nested) {
                        *item.value = std::move(*nested);
                        item.has_value = true;
                    }
                    if (!parsed_key || !parsed_key->is_string()) {
                        issue(errors, item_path, "schema.key",
                              "Record key must normalize to a string.");
                    } else if (item.has_value) {
                        item.normalized_key = parsed_key->as<std::string>();
                    }
                }
                if (errors.size() == before) {
                    Json normalized = Json::object();
                    for (auto& item : items) {
                        if (item.has_value) {
                            // Like Zod, the last input key to normalize to a name wins.
                            normalized.insert_or_assign(item.normalized_key,
                                                        std::move(*item.value));
                        }
                    }
                    value = std::move(normalized);
                }
            }
        }
        if (errors.size() != before)
            return;
        for (const auto& step : entry.steps) {
            if (step.operation)
                operation(*step.operation, value, path, errors);
            else if (value)
                structural(step.validation, *value, path, errors);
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
    const std::size_t root_idx_;
    const std::string family_kind_;
    const std::size_t condition_idx_;
    const std::size_t text_idx_;
    const std::size_t stage_text_idx_;
    const bool accept_normalized_;

    static const Json& source_defaults(const Contracts& contracts, std::string_view family)
    {
        static const Json empty = Json::object();
        const auto& defaults = contracts.document.at("sourceDefaults");
        return defaults.contains(family) ? defaults.at(family) : empty;
    }

    Value fallback(const std::vector<std::string>& path) const
    {
        for (std::size_t prefix = path.size(); prefix > 0; --prefix) {
            std::string key;
            for (std::size_t i = 0; i < prefix; ++i) {
                if (i)
                    key += '.';
                key += path[i];
            }
            const auto found_default = defaults_.find(key);
            if (found_default == defaults_.object_range().end())
                continue;
            const Json* current = &found_default->value();
            for (std::size_t i = prefix; i < path.size(); ++i) {
                if (!current->is_object()) {
                    current = nullptr;
                    break;
                }
                const auto nested = current->find(path[i]);
                if (nested == current->object_range().end()) {
                    current = nullptr;
                    break;
                }
                current = &nested->value();
            }
            if (current)
                return *current;
        }
        return std::nullopt;
    }

    std::optional<std::size_t> union_choice(std::size_t union_idx, const Json& value,
                                            const std::vector<std::string>& path,
                                            unsigned int depth, const std::string& location) const
    {
        const auto branches = tagged_union_branches(contracts_, union_idx, &value);
        if (!branches.invalid_tag.empty())
            return std::nullopt;
        if (branches.indices.size() == 1)
            return branches.indices.front();
        // Sparse source unions can contain a bare reference where the effective
        // branch expects a $ref object. Validate the *projected* candidates,
        // not the bare source, just as the workspace's sparse YAML reader does.
        std::optional<std::size_t> selected;
        std::optional<SourceProjectionError> projection_error;
        for (const auto branch_idx : branches.indices) {
            Value candidate = value;
            auto candidate_path = path;
            try {
                project(candidate, branch_idx, candidate_path, depth + 1, location);
            } catch (const SourceProjectionError& error) {
                if (!projection_error)
                    projection_error = error;
                continue;
            }
            Validator validator(contracts_);
            std::vector<Diagnostic> errors;
            validator.parse(branch_idx, candidate, "", errors);
            if (!errors.empty())
                continue;
            if (selected)
                throw std::runtime_error("Ambiguous sparse YAML union variant.");
            selected = branch_idx;
        }
        if (!selected && projection_error)
            throw *projection_error;
        return selected;
    }

    void project(Value& value, std::size_t idx, std::vector<std::string>& path, unsigned int depth,
                 const std::string& location) const
    {
        if (depth > 128)
            throw std::runtime_error("Sparse source projection depth exceeded.");
        const auto& entry = contracts_.entries[idx];
        if (!value) {
            // An explicitly authored parent must not supply its optional
            // children's values from the parent's whole-object default.
            // Exact source overrides still apply to optional fields.
            if (entry.kind == NodeKind::Optional) {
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
        if (idx == text_idx_ || idx == stage_text_idx_) {
            if (!accept_normalized_ || !value->is_object() || !value->contains("source"))
                value = expand_text(*value, idx == stage_text_idx_, location);
            return;
        }
        if (idx == condition_idx_ && value->is_string() && *value == "always") {
            value = Json::parse(R"({"kind":"always"})");
            return;
        }
        const auto kind = entry.kind;
        if (kind == NodeKind::Lazy || kind == NodeKind::Optional || kind == NodeKind::Nullable ||
            kind == NodeKind::Default) {
            if (!value->is_null())
                project(value, entry.inner_index, path, depth + 1, location);
            return;
        }
        if (kind == NodeKind::Pipe) {
            project(value, entry.in_index, path, depth + 1, location);
            return;
        }
        if (!entry.ref_key.empty()) {
            if (!value->is_string()) {
                if (accept_normalized_)
                    return;
                throw SourceProjectionError(location, "authoring.yaml.single_target_ref_wrapper",
                                            "Expected a bare " + std::string(entry.ref_target) +
                                                " reference");
            }
            Json reference = Json::object();
            reference[entry.ref_key] = entry.ref_target;
            reference["id"] = std::move(*value);
            Json expanded = Json::object();
            expanded["$ref"] = std::move(reference);
            value = std::move(expanded);
            return;
        }
        if (kind == NodeKind::Union) {
            if (const auto branch = union_choice(idx, *value, path, depth, location))
                project(value, *branch, path, depth + 1, location);
            return;
        }
        if (kind == NodeKind::Object && value->is_object()) {
            for (const auto& child : entry.object_children) {
                Value member;
                auto found = value->find(child.key);
                const bool existed = (found != value->object_range().end());
                if (existed)
                    member = std::move(found->value());
                path.emplace_back(child.key);
                if (!member) {
                    const auto declared = fallback(path);
                    if (declared && declared->is_object()) {
                        if (declared->contains("$sibling")) {
                            const auto sibling = declared->at("$sibling").as_string_view();
                            if (const auto sib = value->find(sibling);
                                sib != value->object_range().end()) {
                                auto copy = sib->value();
                                value->insert_or_assign(child.key, std::move(copy));
                            }
                            path.pop_back();
                            continue;
                        }
                        if (declared->contains("$variant")) {
                            const auto tag = declared->at("$variant").as_string_view();
                            const auto& cases = declared->at("values");
                            if (const auto tag_it = value->find(tag);
                                tag_it != value->object_range().end() &&
                                tag_it->value().is_string()) {
                                const auto selected = tag_it->value().as_string_view();
                                if (cases.contains(selected))
                                    value->insert_or_assign(child.key, cases.at(selected));
                            }
                            path.pop_back();
                            continue;
                        }
                    }
                }
                project(member, child.node_index, path, depth + 1,
                        location + "/" + pointer_token(child.key));
                path.pop_back();
                if (member) {
                    if (existed)
                        found->value() = std::move(*member);
                    else
                        value->insert_or_assign(child.key, std::move(*member));
                }
            }
        } else if (kind == NodeKind::Array && value->is_array()) {
            path.emplace_back("*");
            std::size_t index = 0;
            for (auto& entry_item : value->array_range()) {
                Value member = std::move(entry_item);
                project(member, entry.element_index, path, depth + 1,
                        location + "/" + std::to_string(index++));
                if (member)
                    entry_item = std::move(*member);
            }
            path.pop_back();
        } else if (kind == NodeKind::Record && value->is_object()) {
            path.emplace_back("*");
            for (auto& entry_item : value->object_range()) {
                Value member = std::move(entry_item.value());
                project(member, entry.value_index, path, depth + 1,
                        location + "/" + pointer_token(entry_item.key()));
                if (member)
                    entry_item.value() = std::move(*member);
            }
            path.pop_back();
        }
    }

    // Patch candidates mix sparse fields and normalized subtrees. Text-only
    // expansion also serves indexing without filling defaults on other fields.
    void rewrite(Json& value, std::size_t idx, std::vector<std::string>& path, unsigned int depth,
                 bool expand_text_only) const
    {
        if (depth > 128)
            throw std::runtime_error("Sparse source compaction depth exceeded.");
        const auto& entry = contracts_.entries[idx];
        if (value.is_null() || (expand_text_only && !entry.in_text_content_nodes))
            return;
        if (idx == text_idx_ || idx == stage_text_idx_) {
            if (expand_text_only) {
                try {
                    value = expand_text(value, idx == stage_text_idx_, "");
                } catch (const SourceProjectionError&) {
                    // Invalid working sources remain available for structural diagnostics.
                }
            } else {
                compact_text(value);
            }
            return;
        }
        const auto kind = entry.kind;
        if (kind == NodeKind::Lazy || kind == NodeKind::Optional || kind == NodeKind::Nullable ||
            kind == NodeKind::Default) {
            rewrite(value, entry.inner_index, path, depth + 1, expand_text_only);
        } else if (kind == NodeKind::Pipe) {
            rewrite(value, entry.in_index, path, depth + 1, expand_text_only);
        } else if (!entry.ref_key.empty()) {
            if (value.is_object() && value.size() == 1 && value.contains("$ref")) {
                const auto& ref = value.at("$ref");
                if (ref.is_object() && ref.size() == 2 && ref.contains(entry.ref_key) &&
                    ref.at(entry.ref_key) == entry.ref_target && ref.contains("id") &&
                    ref.at("id").is_string()) {
                    const auto identity = ref.at("id").as<std::string>();
                    value = identity;
                }
            }
        } else if (kind == NodeKind::Union) {
            if (const auto branch = union_choice(idx, value, path, depth, ""))
                rewrite(value, *branch, path, depth + 1, expand_text_only);
        } else if (kind == NodeKind::Object && value.is_object()) {
            for (const auto& child : entry.object_children) {
                auto found = value.find(child.key);
                if (found == value.object_range().end())
                    continue;
                path.emplace_back(child.key);
                rewrite(found->value(), child.node_index, path, depth + 1, expand_text_only);
                path.pop_back();
            }
        } else if (kind == NodeKind::Array && value.is_array()) {
            path.emplace_back("*");
            for (auto& member : value.array_range())
                rewrite(member, entry.element_index, path, depth + 1, expand_text_only);
            path.pop_back();
        } else if (kind == NodeKind::Record && value.is_object()) {
            path.emplace_back("*");
            for (auto& member : value.object_range())
                rewrite(member.value(), entry.value_index, path, depth + 1, expand_text_only);
            path.pop_back();
        }
    }

public:
    SparseSourceProjection(const Contracts& contracts, std::string_view family,
                           std::string_view contract, std::string_view kind,
                           bool accept_normalized = false)
        : contracts_(contracts), defaults_(source_defaults(contracts, family)),
          root_idx_(contracts.root_index(contract)), family_kind_(kind),
          condition_idx_(contracts.root_index("Condition")),
          text_idx_(contracts.root_index("TextContent")),
          stage_text_idx_(contracts.root_index("StageTextContent")),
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
        project(value, root_idx_, path, 0, "");
        return std::move(*value);
    }

    void expand_text_fields(Json& source) const
    {
        std::vector<std::string> path;
        rewrite(source, root_idx_, path, 0, true);
    }

    Json compact(Json source) const
    {
        std::vector<std::string> path;
        rewrite(source, root_idx_, path, 0, false);
        return source;
    }

    // Only new physical mapping members are eligible. An already authored
    // member may carry a comment or deliberately spell out its default.
    void omit_new_defaults(Json& value, const Json* previous, std::size_t idx,
                           std::vector<std::string>& path, unsigned int depth) const
    {
        if (depth > 128 || value.is_null())
            return;
        const auto& entry = contracts_.entries[idx];
        const auto kind = entry.kind;
        if (kind == NodeKind::Lazy || kind == NodeKind::Optional || kind == NodeKind::Nullable ||
            kind == NodeKind::Default) {
            omit_new_defaults(value, previous, entry.inner_index, path, depth + 1);
        } else if (kind == NodeKind::Pipe) {
            omit_new_defaults(value, previous, entry.in_index, path, depth + 1);
        } else if (kind == NodeKind::Union) {
            if (const auto branch = union_choice(idx, value, path, depth, ""))
                omit_new_defaults(value, previous, *branch, path, depth + 1);
        } else if (kind == NodeKind::Object && value.is_object() && idx != text_idx_ &&
                   idx != stage_text_idx_ && entry.ref_key.empty()) {
            for (const auto& child : entry.object_children) {
                auto found = value.find(child.key);
                if (found == value.object_range().end())
                    continue;
                const auto* prior =
                    previous && previous->is_object() && previous->contains(child.key)
                        ? &previous->at(child.key)
                        : nullptr;
                const auto child_idx = child.node_index;
                path.emplace_back(child.key);
                auto declared = fallback(path);
                if (declared && declared->is_object() && declared->contains("$sibling")) {
                    const auto sibling = declared->at("$sibling").as_string_view();
                    Value resolved =
                        value.contains(sibling) ? Value{value.at(sibling)} : std::nullopt;
                    declared = std::move(resolved);
                } else if (declared && declared->is_object() && declared->contains("$variant")) {
                    const auto tag = declared->at("$variant").as_string_view();
                    const auto& cases = declared->at("values");
                    Value resolved;
                    if (value.contains(tag) && value.at(tag).is_string()) {
                        const auto selected = value.at(tag).as_string_view();
                        if (cases.contains(selected))
                            resolved = cases.at(selected);
                    }
                    declared = std::move(resolved);
                }
                if (!prior && declared && child.key != "id" && child.key != "type" &&
                    child.key != "kind") {
                    rewrite(*declared, child_idx, path, depth + 1, false);
                    if (jsoncons::json::parse(declared->to_string()) ==
                        jsoncons::json::parse(found->value().to_string())) {
                        value.erase(child.key);
                        path.pop_back();
                        continue;
                    }
                }
                omit_new_defaults(found->value(), prior, child_idx, path, depth + 1);
                path.pop_back();
            }
        } else if (kind == NodeKind::Array && value.is_array()) {
            path.emplace_back("*");
            std::size_t index = 0;
            for (auto& member : value.array_range()) {
                const Json* prior = nullptr;
                if (previous && previous->is_array()) {
                    if (member.is_object() && member.contains("id")) {
                        for (const auto& prev_entry : previous->array_range()) {
                            if (prev_entry.is_object() && prev_entry.contains("id") &&
                                prev_entry.at("id") == member.at("id")) {
                                prior = &prev_entry;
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
                omit_new_defaults(member, prior, entry.element_index, path, depth + 1);
                ++index;
            }
            path.pop_back();
        } else if (kind == NodeKind::Record && value.is_object()) {
            path.emplace_back("*");
            for (auto& member : value.object_range()) {
                const auto* prior =
                    previous && previous->is_object() && previous->contains(member.key())
                        ? &previous->at(member.key())
                        : nullptr;
                omit_new_defaults(member.value(), prior, entry.value_index, path, depth + 1);
            }
            path.pop_back();
        }
    }

    Json compact_defaults(Json source, const Json* previous) const
    {
        std::vector<std::string> path;
        omit_new_defaults(source, previous, root_idx_, path, 0);
        return source;
    }
};

ValidationResult validate_record_value(std::string_view contract, Value&& value)
{
    ValidationResult result;
    try {
        const auto& contracts = shared_contracts();
        const auto root_it = contracts.roots.find(contract);
        if (root_it == contracts.roots.end()) {
            result.diagnostics.push_back({"", "contract.unknown", "Unknown generated contract."});
            return result;
        }
        const auto root_idx = root_it->second;
        result.diagnostics = contracts.root_support_diagnostics.at(root_idx);
        if (!result.diagnostics.empty())
            return result;
        Validator validator(contracts);
        validator.parse(root_idx, value, "", result.diagnostics);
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
        return validate_record_value(contract,
                                     Value(SparseSourceProjection(contracts, family, contract, "")
                                               .project(Json::parse(source_json))));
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
    try {
        const auto& contracts = shared_contracts();
        if (!contracts.roots.contains(contract))
            return {false, {}, {{"", "contract.unknown", "Unknown generated contract."}}};
        return validate_record_value(contract, Value(Json::parse(source_json)));
    } catch (const std::exception& error) {
        return {false, {}, {{"", "contract.failure", error.what()}}};
    }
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
        const auto root = contracts.root_index("WorkspaceManifest");
        const auto id = contracts.node_index_of(
            contracts.entries[root].children_json->at(domain).as_string_view());
        Validator validator(contracts);
        std::vector<bool> visited(contracts.entries.size(), false);
        contracts.check_support_node(id, visited, result.diagnostics);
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
    const auto root = contracts.root_index("WorkspaceManifest");
    return contracts.entries[root].children_json->contains(field);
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
        auto result = validate_record_value(
            "RoomsRecord", Value(SparseSourceProjection(contracts, "rooms", "RoomsRecord", "room")
                                     .project(std::move(source))));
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
        return validate_record_value(
            "MapsRecord", Value(SparseSourceProjection(contracts, "maps", "MapsRecord", "map")
                                    .project(std::move(source))));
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
        return validate_record_value(contract,
                                     Value(SparseSourceProjection(contracts, family, contract, kind)
                                               .project(std::move(source))));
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
        auto effective = SparseSourceProjection(contracts, "layouts", "LayoutsRecord", "layout")
                             .project(std::move(source));
        result = validate_record_value("LayoutsRecord", Value(std::move(effective)));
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
            std::vector<core::LayoutFeedPortDefinition> declared_feeds;
            if (normalized.contains("contract") && normalized.at("contract").is_object() &&
                normalized.at("contract").contains("feeds") &&
                normalized.at("contract").at("feeds").is_object()) {
                for (const auto& entry : normalized.at("contract").at("feeds").object_range())
                    declared_feeds.push_back(core::LayoutFeedPortDefinition{entry.key()});
            }
            const auto target = normalized.contains("target") && normalized.at("target").is_string()
                                    ? normalized.at("target").as<std::string>()
                                    : std::string{};
            const bool is_world_overlay =
                target == "scene-overlay" || target == "room-overlay" || target == "custom-overlay";
            const bool has_feed_tag = core::rml_has_camera_feed_element(text);
            if (is_world_overlay && (!declared_feeds.empty() || has_feed_tag))
                result.diagnostics.push_back(
                    {"/data/target", "layout.camera_feed_unsupported_context",
                     "Camera feed ports and <nt-camera-feed> elements are not supported in "
                     "WorldOverlay targets.",
                     "error", "records/layouts/" + id + "/layout.yaml"});
            if (has_feed_tag) {
                core::Diagnostics feed_diagnostics;
                (void)core::validate_layout_camera_feed_rml(text, declared_feeds, &feed_diagnostics,
                                                            "/data/rml/sourceText");
                for (const auto& issue : feed_diagnostics)
                    result.diagnostics.push_back(
                        {issue.source_path, issue.code, issue.message, "error", physical});
            }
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
