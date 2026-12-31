#include "native_runtime_artifact.hpp"
#include <noveltea/core/json_access.hpp>
#include "native_runtime_paths.hpp"
#include "native_runtime_preparation_profile.hpp"

#include "native_authoring_messages.hpp"
#include "native_flow_prediction.hpp"
#include "native_runtime_materials.hpp"
#include "tooling_native_project_localization.hpp"
#include "localization_semantics.hpp"
#include "pseudo_localization.hpp"

#include <noveltea/core/compiled_project_codec.hpp>
#include <noveltea/core/feature_contract_graph.hpp>
#include <noveltea/core/message_realization.hpp>
#include <noveltea/core/rich_text.hpp>
#include <noveltea/core/spatial_stage.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace noveltea::cli {
namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;

const Json& object(const Json& value, std::string_view key)
{
    static const Json empty = Json::object();
    if (!value.is_object())
        return empty;
    const auto* it = json_access::member(value, key);
    return it != nullptr && it->is_object() ? *it : empty;
}

const Json& array(const Json& value, std::string_view key)
{
    static const Json empty = Json::array();
    if (!value.is_object())
        return empty;
    const auto* it = json_access::member(value, key);
    return it != nullptr && it->is_array() ? *it : empty;
}

std::string string(const Json& value, std::string_view key, std::string fallback = {})
{
    if (!value.is_object())
        return fallback;
    const auto* it = json_access::member(value, key);
    return it != nullptr && it->is_string() ? it->as<std::string>() : fallback;
}

std::string ref_id(const Json& reference) { return string(object(reference, "$ref"), "id"); }

// Only remove dependencies owned exclusively by discarded Typography or
// Text Style Materials. Keep the established native admission set for all
// other assets (including the conservative dynamic audio closure).
void collect_asset_refs(const Json& value, std::set<std::string>& assets)
{
    if (value.is_object()) {
        const auto& ref = object(value, "$ref");
        if (string(ref, "collection") == "assets")
            assets.insert(string(ref, "id"));
        if ((string(value, "kind") == "record" && string(value, "collection") == "assets") ||
            string(value, "kind") == "asset")
            assets.insert(string(value, "id"));
    }
    if (value.is_array()) {
        for (const auto& child : value.array_range())
            collect_asset_refs(child, assets);
    } else if (value.is_object()) {
        for (const auto& entry : value.object_range())
            collect_asset_refs(entry.value(), assets);
    }
}

namespace core = noveltea::core;

// Retain explicit references outside catalog declarations, including rich
// text tags in authored/compiled messages (even shadowed spans). The graph
// supplies the typed Stage/Composition roots and transitive dependencies.
struct TypographyRootIndex {
    std::map<std::string_view, core::TextStyleId> styles;
    std::map<std::string_view, core::FontFamilyId> families;
    std::map<std::string_view, core::MaterialId> materials;
};

void collect_typography_roots(const Json& value, const TypographyRootIndex& index,
                              std::set<core::FeatureDependency>& roots)
{
    const auto add = [&](std::string_view tag, std::string_view id) {
        if (tag == "style") {
            if (const auto found = index.styles.find(id); found != index.styles.end())
                roots.emplace(found->second);
        } else if (tag == "font") {
            if (const auto found = index.families.find(id); found != index.families.end())
                roots.emplace(found->second);
        } else if (tag == "fx") {
            if (const auto found = index.materials.find(id); found != index.materials.end())
                roots.emplace(found->second);
        }
    };
    if (value.is_string()) {
        const auto& s = value.as_string_view();
        // Explicit IDs may occur in non-spatial runtime contracts. Retain
        // exact matching literals conservatively instead of guessing which
        // consumer owns them.
        add("style", s);
        add("font", s);
        add("fx", s);
        if (s.find('[') != std::string::npos) {
            core::RichTextParseOptions options;
            options.validate_reference = [&](std::string_view tag, std::string_view id,
                                             const std::vector<core::RichTextMaterialAttribute>&)
                -> std::optional<std::string> {
                add(tag, id);
                return std::nullopt;
            };
            (void)core::parse_rich_text(s, options);
        }
    } else if (value.is_array()) {
        for (const auto& child : value.array_range())
            collect_typography_roots(child, index, roots);
    } else if (value.is_object()) {
        for (const auto& entry : value.object_range())
            collect_typography_roots(entry.value(), index, roots);
    }
}

struct TypographyExportProjection {
    std::set<std::string> discarded_assets;
    std::set<std::string> retained_assets;
    std::set<std::string> discarded_materials;
};

TypographyExportProjection project_typography_for_export(const core::CompiledProject& compiled,
                                                         const Json& project, Json& wire,
                                                         const Json& selected_catalogs,
                                                         const Json& selected_locales,
                                                         const Json& effective_materials)
{
    TypographyExportProjection result;
    const auto& typography = compiled.typography();
    const auto* graph = compiled.feature_contract();
    if (!graph || !wire.contains("typography"))
        return result;
    std::set<core::MaterialId> style_materials, materials;
    for (const auto& material : compiled.material_interfaces())
        materials.insert(material.id);
    for (const auto& [_, style] : typography.styles)
        if (style.fields.material)
            style_materials.insert(style.fields.material->material);
    std::set<core::FeatureDependency> roots;
    for (const auto& [id, unlock] : compiled.profile_declarations().unlocks) {
        (void)id;
        if (unlock.asset)
            roots.emplace(*unlock.asset);
    }
    if (typography.default_font_family)
        roots.emplace(*typography.default_font_family);
    if (typography.default_style)
        roots.emplace(*typography.default_style);
    roots.insert(typography.fallback_font_stack.begin(), typography.fallback_font_stack.end());
    for (const auto& locale : compiled.localization().locales)
        if (std::ranges::find(selected_locales.array_range().begin(),
                              selected_locales.array_range().end(),
                              Json(locale.locale)) != selected_locales.array_range().end())
            roots.insert(locale.font_stack.begin(), locale.font_stack.end());
    // Only style-owned Materials are candidates for removal in this slice.
    // Existing independent Material library retention remains unchanged.
    for (const auto& material : materials)
        if (!style_materials.contains(material))
            roots.emplace(material);
    // Only admitted IDs can match: do not construct failed StrongId
    // diagnostics for every arbitrary string in the text-heavy Project.
    TypographyRootIndex index;
    for (const auto& [id, _] : typography.styles)
        index.styles.emplace(id.text(), id);
    for (const auto& [id, _] : typography.font_families)
        index.families.emplace(id.text(), id);
    for (const auto& id : materials)
        index.materials.emplace(id.text(), id);
    for (const auto& [key, value] : wire.object_range())
        if (key != "typography" && key != "resources" && key != "localization")
            collect_typography_roots(value, index, roots);
    collect_typography_roots(selected_catalogs, index, roots);
    // Authored inline script/text references can have been lowered out of
    // gameplay JSON; keep those literal roots as well.
    for (const auto* key : {"scripts", "layouts", "scenes", "dialogues", "rooms", "interactions"})
        if (project.contains(key))
            collect_typography_roots(project.at(key), index, roots);
    const std::vector<core::FeatureDependency> selected(roots.begin(), roots.end());
    const auto closure = graph->projected_package_inclusion(selected, false);
    if (!closure)
        throw std::runtime_error(closure.error().front().message);
    const auto& retained = closure.value().resources;
    for (const auto& resource : retained)
        if (const auto* asset = std::get_if<core::AssetId>(&resource))
            result.retained_assets.insert(asset->text());
    auto& projected = wire["typography"];
    for (const auto& [id, family] : typography.font_families) {
        if (retained.contains(id))
            continue;
        projected["fontFamilies"].erase(id.text());
        result.discarded_assets.insert(family.regular.text());
        for (const auto* face : {&family.bold, &family.italic, &family.bold_italic})
            if (*face)
                result.discarded_assets.insert((*face)->text());
    }
    for (const auto& [id, style] : typography.styles) {
        if (retained.contains(id))
            continue;
        projected["styles"].erase(id.text());
        if (style.fields.material)
            for (const auto& texture : style.fields.material->textures)
                result.discarded_assets.insert(texture.source.text());
        if (style.fields.speech_blip)
            result.discarded_assets.insert(style.fields.speech_blip->asset.text());
    }
    for (const auto& id : style_materials) {
        if (retained.contains(id))
            continue;
        result.discarded_materials.insert(id.text());
        if (effective_materials.contains(id.text()))
            collect_asset_refs(effective_materials.at(id.text()), result.discarded_assets);
        if (object(project, "materials").contains(id.text()))
            collect_asset_refs(project.at("materials").at(id.text()), result.discarded_assets);
    }
    // A removed family/Material may share a face or texture with a retained
    // non-Typography consumer. Preserve all such independent references.
    for (const auto& [key, value] : project.object_range()) {
        if (key == "typography" || key == "materials" || key == "localization" || key == "tests" ||
            key == "editor")
            continue;
        collect_asset_refs(value, result.retained_assets);
    }
    for (const auto& [id, material] : effective_materials.object_range())
        if (!result.discarded_materials.contains(id))
            collect_asset_refs(material, result.retained_assets);
    for (const auto& [id, material] : object(project, "materials").object_range())
        if (!result.discarded_materials.contains(id))
            collect_asset_refs(material, result.retained_assets);
    return result;
}

std::string physical_source_path(std::string_view root, const std::string& relative)
{
    if (relative.empty() || relative.front() == '\\' ||
        (relative.size() > 1 && std::isalpha(static_cast<unsigned char>(relative.front())) &&
         relative[1] == ':'))
        throw std::runtime_error("Runtime package source path is empty or external: '" + relative +
                                 "'.");
    const auto path = std::filesystem::path(std::u8string(relative.begin(), relative.end()));
    if (path.is_absolute() || path.has_root_name())
        throw std::runtime_error("Runtime package source must be Project-relative: '" + relative +
                                 "'.");
    for (const auto& component : path)
        if (component == ".." || component == ".")
            throw std::runtime_error("Runtime package source contains traversal: '" + relative +
                                     "'.");
    return root.empty() ? relative : runtime_path_to_utf8(runtime_path_from_utf8(root) / path);
}

// TypeScript's hashString operates on UTF-16 code units, not UTF-8 bytes.
std::string js_fingerprint(std::string_view utf8)
{
    std::uint32_t hash = 2166136261u;
    for (std::size_t i = 0; i < utf8.size();) {
        const auto lead = static_cast<unsigned char>(utf8[i++]);
        std::uint32_t codepoint = lead;
        unsigned continuation = 0;
        if ((lead & 0xe0) == 0xc0) {
            codepoint = lead & 0x1f;
            continuation = 1;
        } else if ((lead & 0xf0) == 0xe0) {
            codepoint = lead & 0x0f;
            continuation = 2;
        } else if ((lead & 0xf8) == 0xf0) {
            codepoint = lead & 0x07;
            continuation = 3;
        }
        for (unsigned j = 0; j < continuation && i < utf8.size(); ++j)
            codepoint = (codepoint << 6) | (static_cast<unsigned char>(utf8[i++]) & 0x3f);
        const auto consume = [&](std::uint32_t codeunit) {
            hash ^= codeunit;
            hash *= 16777619u;
        };
        if (codepoint >= 0x10000) {
            codepoint -= 0x10000;
            consume(0xd800 + (codepoint >> 10));
            consume(0xdc00 + (codepoint & 0x3ff));
        } else {
            consume(codepoint);
        }
    }
    std::ostringstream result;
    result << "fnv1a:" << std::hex << std::setfill('0') << std::setw(8) << hash;
    return result.str();
}

Json diagnostic(std::string code, std::string severity, std::string path, std::string message,
                std::string category = "Localization export")
{
    return Json::object({{"code", std::move(code)},
                         {"severity", std::move(severity)},
                         {"path", path},
                         {"message", std::move(message)},
                         {"category", std::move(category)},
                         {"boundaries", Json::array({"runtime-package", "platform-export"})},
                         {"ownerPaths", Json::array({path})}});
}

Json effective_target(const Json& project, std::string locale, const std::string& id,
                      std::string_view family)
{
    const auto& localization = object(project, "localization");
    const auto& targets = object(localization, family);
    const auto& locales = object(localization, "locales");
    const auto source = string(localization, "sourceLocale");
    std::set<std::string> visited;
    while (!locale.empty() && locale != source && visited.insert(locale).second) {
        const auto& translations = object(targets, locale);
        if (translations.contains(id))
            return translations.at(id);
        locale = string(object(locales, locale), "parentLocale");
    }
    return nullptr;
}

std::string fingerprint(const Json& project, const Json& profile, const Json& recovery)
{
    Json content = project;
    content.erase("editor");
    content["tests"] = Json::object();
    for (const auto* collection :
         {"assets", "animations", "variables", "materials", "layouts", "archetypes", "characters",
          "rooms", "interactables", "verbs", "interactions", "dialogues", "scenes", "maps",
          "scripts", "tests", "stages", "compositions", "motion-tracks"})
        if (!content.contains(collection))
            content[collection] = Json::object();
    return js_fingerprint(json_access::dump(Json::object(
        {{"content", json_access::dump(content)}, {"profile", profile}, {"recovery", recovery}})));
}

Json presentation(const Json& compiled)
{
    const auto& display = compiled.at("settings").at("display");
    return Json::object({{"reference_resolution", display.at("referenceResolution")},
                         {"world_raster_policy", display.at("worldRasterPolicy")},
                         {"bar_color", display.at("barColor")}});
}

Json accessibility(const Json& compiled)
{
    const auto& source = compiled.at("settings").at("accessibility");
    return Json::object(
        {{"ui_scale", source.at("uiScale")}, {"text_scale", source.at("textScale")}});
}

Json platform(const Json& display)
{
    const auto& resolution = display.at("reference_resolution");
    const bool portrait =
        resolution.at("height").as<double>() > resolution.at("width").as<double>();
    const std::string orientation = portrait ? "portrait" : "landscape";
    return Json::object(
        {{"orientation", orientation},
         {"desktop",
          Json::object({{"initialWidth", portrait ? 720 : 1280},
                        {"initialHeight", portrait ? 1280 : 720},
                        {"arguments", Json::array({"--display-orientation", orientation})}})},
         {"web",
          Json::object({{"orientation", orientation}, {"query", "orientation=" + orientation}})},
         {"android",
          Json::object({{"orientation", orientation},
                        {"gradleProperty", "novelteaOrientation=" + orientation},
                        {"screenOrientation", portrait ? "sensorPortrait" : "sensorLandscape"}})}});
}

void append_entry(Json& entries, Json& files, std::string source, std::string path,
                  std::string storage, std::string id, std::string kind)
{
    entries.push_back(Json::object({{"source", source},
                                    {"packagePath", path},
                                    {"storage", storage},
                                    {"assetId", std::move(id)},
                                    {"kind", std::move(kind)}}));
    files.push_back(Json::object({{"source", std::move(source)},
                                  {"packagePath", std::move(path)},
                                  {"storage", std::move(storage)}}));
}

bool has_errors(const Json& diagnostics)
{
    return std::any_of(diagnostics.array_range().begin(), diagnostics.array_range().end(),
                       [](const Json& d) {
                           return json_access::value_or(d, "severity", std::string{}) == "error";
                       });
}

void normalize_diagnostics(Json& diagnostics)
{
    // The diagnostics are internally produced and all sort fields are
    // strings. Resolve each JSON key once, not during every comparison.
    using Key = std::tuple<std::string_view, std::string_view, std::string_view, std::string_view>;
    std::vector<std::pair<Key, Json*>> order;
    order.reserve(diagnostics.size());
    for (auto& value : diagnostics.array_range())
        order.emplace_back(Key{value.at("code").as_string_view(), value.at("path").as_string_view(),
                               value.at("severity").as_string_view(),
                               value.at("message").as_string_view()},
                           &value);
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    Json sorted = Json::array();
    sorted.reserve(order.size());
    for (const auto& [_, value] : order)
        sorted.push_back(std::move(*value));
    diagnostics = std::move(sorted);
    diagnostics.erase(
        std::unique(diagnostics.array_range().begin(), diagnostics.array_range().end(),
                    [&](const Json& a, const Json& b) {
                        return a.at("code") == b.at("code") && a.at("path") == b.at("path") &&
                               a.at("severity") == b.at("severity") &&
                               a.at("ownerPaths") == b.at("ownerPaths") &&
                               a.at("boundaries") == b.at("boundaries");
                    }),
        diagnostics.array_range().end());
}

} // namespace

Json prepare_native_runtime_artifact(const Json& project, const Json& compiled_project,
                                     const Json& referenced_asset_ids, const Json& profile,
                                     const Json& effective_materials,
                                     const std::string& project_root, const Json& recovery,
                                     const std::string& retained_identity,
                                     const std::string& preview_locale,
                                     const NativeMessageWorkflowEvidence* message_workflow)
{
    Json diagnostics = Json::array();
    const auto blocked = [&]() {
        normalize_diagnostics(diagnostics);
        return Json::object({{"status", "blocked"}, {"diagnostics", diagnostics}});
    };
    try {
        if (!project.is_object() || !compiled_project.is_object() || !profile.is_object() ||
            !referenced_asset_ids.is_array()) {
            diagnostics.push_back(
                diagnostic("runtime-artifact.admission.required", "error", "/",
                           "A complete native Project, compiled wire, profile and admitted Asset "
                           "reference closure are required."));
            return blocked();
        }
        RuntimePreparationTimer timer(RuntimePreparationMetric::runtimeAssemblyDecodeMicros);
        auto decoded =
            noveltea::core::decode_compiled_project(compiled_project, "native-runtime-preparation");
        if (!decoded) {
            diagnostics.push_back(diagnostic("runtime-artifact.compiled.invalid", "error",
                                             "/compiledProject",
                                             "The compiled gameplay wire is invalid."));
            return blocked();
        }
        timer.next(RuntimePreparationMetric::runtimeAssemblyCatalogMicros);
        const auto& localization = project.at("localization");
        const auto& policy = object(profile, "localization");
        const auto& selected = array(policy, "locales");
        const auto source_locale = string(localization, "sourceLocale");
        const auto default_locale = string(policy, "defaultLocale");
        const auto quality = string(policy, "quality");
        const auto& defined_locales = object(localization, "locales");
        std::set<std::string> unique;
        for (const auto& locale_value : selected.array_range()) {
            if (!locale_value.is_string()) {
                diagnostics.push_back(diagnostic("localization.export.locale_not_supported",
                                                 "error", "/export/localization/locales",
                                                 "Export locale is not a string."));
                continue;
            }
            const auto locale = locale_value.as<std::string>();
            if (!unique.insert(locale).second)
                diagnostics.push_back(diagnostic(
                    "localization.export.duplicate_locale", "error", "/export/localization/locales",
                    "Export locale selections must not contain duplicates."));
            if (!json_access::value_or(object(defined_locales, locale), "supported", false) &&
                !(locale == preview_locale && defined_locales.contains(locale)))
                diagnostics.push_back(diagnostic("localization.export.locale_not_supported",
                                                 "error", "/export/localization/locales",
                                                 "Export locale '" + locale +
                                                     "' must be a declared Supported locale."));
        }
        if (!unique.contains(default_locale))
            diagnostics.push_back(diagnostic("localization.export.default_not_included", "error",
                                             "/export/localization/defaultLocale",
                                             "Export default locale '" + default_locale +
                                                 "' must be included in the export locale set."));
        if (unique.empty() ||
            (quality != "development" && quality != "release" && quality != "reviewed-release") ||
            (string(profile, "kind") != "runtime" && string(profile, "kind") != "editable"))
            diagnostics.push_back(diagnostic("runtime-artifact.profile.invalid", "error", "/export",
                                             "Native runtime export profile is malformed."));
        if (has_errors(diagnostics))
            return blocked();
        if (!project.contains("entrypoint") || project.at("entrypoint").is_null()) {
            auto missing =
                diagnostic("runtime-package.entrypoint.required", "error", "/entrypoint",
                           "Choose a gameplay entrypoint before running or packaging the project.",
                           "Runtime package readiness");
            missing["boundaries"] = Json::array({"runtime-package"});
            diagnostics.push_back(std::move(missing));
            return blocked();
        }

        Json wire = compiled_project;
        const auto& compiled_localization = wire.at("localization");
        std::map<std::string, Json> by_locale;
        for (const auto& catalog : compiled_localization.at("catalogs").array_range())
            by_locale[catalog.at("locale").as<std::string>()] = catalog.at("entries");
        std::map<std::uint64_t, Json> source_entries;
        if (const auto found = by_locale.find(source_locale); found != by_locale.end())
            for (const auto& entry : found->second.array_range())
                source_entries[entry.at("messageId").as<std::uint64_t>()] = entry;
        std::set<std::uint64_t> fallback_messages;
        Json catalogs = Json::array();
        for (const auto& locale_value : selected.array_range()) {
            const auto locale = locale_value.as<std::string>();
            std::map<std::uint64_t, Json> translated;
            // A previously projected wire may omit a selected locale's catalog.
            // Preserve source-message fallback without inserting a non-array DOM.
            if (const auto found = by_locale.find(locale); found != by_locale.end())
                for (const auto& entry : found->second.array_range())
                    translated[entry.at("messageId").as<std::uint64_t>()] = entry;
            Json entries = Json::array();
            for (const auto& [numeric, entry] : source_entries) {
                if (translated.contains(numeric))
                    entries.push_back(translated.at(numeric));
                else {
                    entries.push_back(entry);
                    fallback_messages.insert(numeric);
                }
            }
            catalogs.push_back(Json::object({{"locale", locale}, {"entries", std::move(entries)}}));
        }

        // The raw authoring workflow's message number space excludes Lua-local
        // messages; compilation includes those messages in its catalog IDs.
        timer.next(RuntimePreparationMetric::runtimeAssemblyMessageLoweringMicros);
        NativeMessageWorkflowEvidence local_workflow;
        if (!message_workflow) {
            auto lowered = lower_authoring_messages(project);
            local_workflow = {std::move(lowered.ids), std::move(lowered.managed_lua_local_ids),
                              std::move(lowered.rml_workflow_fingerprints)};
            message_workflow = &local_workflow;
        }
        const auto& messages = *message_workflow;
        timer.next(RuntimePreparationMetric::runtimeAssemblyLocalizationDiagnosticsMicros);
        const auto& message_ids = messages.ids;
        const auto& authored_messages = object(localization, "messages");
        std::set<std::string> non_workflow_ids;
        for (const auto& [source, tracking] :
             object(localization, "sourceMessageTracking").object_range()) {
            if (!source.starts_with("lua:record:scenes:"))
                continue;
            for (const auto& occurrence : array(tracking, "occurrences").array_range())
                if (occurrence.is_object() && occurrence.contains("messageId") &&
                    occurrence.at("messageId").is_string())
                    non_workflow_ids.insert(occurrence.at("messageId").as<std::string>());
        }
        std::set<std::string> lua_local_ids;
        for (const auto& id : messages.managed_lua_local_ids.array_range()) {
            lua_local_ids.insert(id.as<std::string>());
            non_workflow_ids.insert(id.as<std::string>());
        }
        for (const auto& [id, value] : message_ids.object_range()) {
            if (!value.is_int64() && !value.is_uint64())
                continue;
            const auto numeric = value.as<std::uint64_t>();
            for (const auto& locale_value : selected.array_range()) {
                const auto locale = locale_value.as<std::string>();
                if (locale == source_locale ||
                    (preview_locale == authoring::pseudo_preview_locale &&
                     locale == default_locale))
                    continue;
                const auto target = effective_target(project, locale, id, "translations");
                const auto path = "/localization/translations/" + locale + "/" + id;
                if (target.is_object() && json_access::value_or(target, "useSource", false)) {
                    fallback_messages.insert(numeric);
                    continue;
                }
                if (target.is_null()) {
                    fallback_messages.insert(numeric);
                    if (!non_workflow_ids.contains(id))
                        diagnostics.push_back(diagnostic(
                            "localization.export.message_missing", "warning", path,
                            "Locale '" + locale + "' is missing Message '" + id +
                                "'; the source realization will be packaged as fallback."));
                    continue;
                }
                if (non_workflow_ids.contains(id))
                    continue;
                const auto source_fingerprint =
                    authored_messages.contains(id)
                        ? native_authoring_message_semantic_fingerprint(authored_messages.at(id))
                        : string(messages.rml_workflow_fingerprints, id);
                if (quality != "development" && !source_fingerprint.empty() &&
                    json_access::value_or(target, "sourceFingerprint", std::string{}) !=
                        source_fingerprint)
                    diagnostics.push_back(
                        diagnostic("localization.export.message_outdated", "warning", path,
                                   "Locale '" + locale +
                                       "' has an outdated translation for Message '" + id + "'."));
                if (quality == "reviewed-release" &&
                    json_access::value_or(target, "review", std::string{}) == "needs-review")
                    diagnostics.push_back(diagnostic(
                        "localization.export.message_needs_review", "warning", path,
                        "Locale '" + locale + "' has a translation needing review for Message '" +
                            id + "'."));
            }
        }

        std::vector<std::pair<std::uint64_t, std::string>> raw_order;
        for (const auto& [id, numeric] : message_ids.object_range()) {
            if (lua_local_ids.contains(id))
                continue;
            const auto& authored = object(authored_messages, id);
            if (string(authored, "kind") == "named" &&
                core::system_message_id(string(authored, "key")))
                continue;
            raw_order.emplace_back(numeric.as<std::uint64_t>(), id);
        }
        std::sort(raw_order.begin(), raw_order.end());
        std::uint64_t raw_numeric = 0;
        for (const auto& [compiled_numeric, id] : raw_order) {
            (void)compiled_numeric;
            for (const auto& locale_value : selected.array_range()) {
                const auto locale = locale_value.as<std::string>();
                if (locale == source_locale ||
                    (preview_locale == authoring::pseudo_preview_locale &&
                     locale == default_locale))
                    continue;
                const auto target = effective_target(project, locale, id, "translations");
                if (target.is_null() ||
                    (target.is_object() && json_access::value_or(target, "useSource", false)))
                    fallback_messages.insert(raw_numeric);
            }
            ++raw_numeric;
        }

        timer.next(RuntimePreparationMetric::runtimeAssemblyTypographyMicros);
        // Resolve localization variants and source fallback against the
        // admitted base-Asset reference closure, independent of export pruning.
        const auto& authored_assets = object(project, "assets");
        const auto& translated_assets = object(localization, "assets");
        std::set<std::string> all_variants;
        for (const auto& [locale, targets] : translated_assets.object_range())
            for (const auto& [base, target] : targets.object_range()) {
                (void)base;
                if (target.is_object() && !target.contains("useSource"))
                    all_variants.insert(ref_id(object(target, "asset")));
            }
        std::set<std::string> referenced;
        for (const auto& asset : referenced_asset_ids.array_range())
            if (asset.is_string())
                referenced.insert(asset.as<std::string>());
        const auto& compiled = *decoded.value_if();
        // A motion may be selected dynamically even when it is not the default.
        std::set<std::string> animation_only_videos;
        std::set<std::string> embedded_cinematic_videos;
        std::set<std::string> external_audio_only_videos;
        std::set<std::string> cinematic_videos;
        std::set<std::string> direct_videos;
        std::set<std::string> stage_audio_videos;
        const auto collect_direct_videos = [&](const auto& self,
                                               const std::vector<core::StageNode>& nodes) -> void {
            for (const auto& node : nodes) {
                for (const auto& attachment : node.attachments) {
                    const auto* visual = std::get_if<core::Visual>(&attachment);
                    if (!visual || !visual->source)
                        continue;
                    if (const auto* video =
                            std::get_if<core::compiled::VideoVisual>(&*visual->source)) {
                        direct_videos.insert(video->video.text());
                        if (visual->video_audio)
                            stage_audio_videos.insert(video->video.text());
                        referenced.insert(video->video.text());
                        if (video->transparency.mode ==
                                core::compiled::VideoTransparencyMode::ExternalMask &&
                            video->transparency.mask) {
                            const auto mask_id = video->transparency.mask->text();
                            referenced.insert(mask_id);
                            if (authored_assets.contains(mask_id) &&
                                string(object(authored_assets.at(mask_id), "data"), "kind") ==
                                    "video")
                                direct_videos.insert(mask_id);
                        }
                    }
                }
                self(self, node.children);
            }
        };
        if (const auto* spatial = compiled.spatial()) {
            for (const auto& [_, stage] : spatial->stages)
                collect_direct_videos(collect_direct_videos, stage.nodes);
            for (const auto& [_, composition] : spatial->compositions)
                collect_direct_videos(collect_direct_videos, composition.nodes);
        }
        for (const auto& animation : compiled.animations())
            for (const auto& motion : animation.motions)
                if (motion.video) {
                    referenced.insert(motion.video->text());
                    animation_only_videos.insert(motion.video->text());
                }
        for (const auto& scene : compiled.scenes())
            for (const auto& instruction : scene.program.instructions)
                if (const auto* play_video =
                        std::get_if<core::compiled::PlayVideoInstruction>(&instruction)) {
                    referenced.insert(play_video->video.text());
                    if (play_video->audio_source ==
                        core::compiled::CinematicAudioSource::Embedded) {
                        embedded_cinematic_videos.insert(play_video->video.text());
                        cinematic_videos.insert(play_video->video.text());
                        external_audio_only_videos.erase(play_video->video.text());
                    } else if (!embedded_cinematic_videos.contains(play_video->video.text())) {
                        external_audio_only_videos.insert(play_video->video.text());
                    }
                    if (play_video->audio_asset)
                        referenced.insert(play_video->audio_asset->text());
                }
        // Any Video Asset referenced via Lua or additionalDependencies outside
        // Animation-only or external-audio-only usage may be played with embedded
        // cinematic audio at runtime.
        for (const auto& asset_id : referenced) {
            if (!authored_assets.contains(asset_id))
                continue;
            const auto& asset_data = object(authored_assets.at(asset_id), "data");
            if (string(asset_data, "kind") == "video" &&
                !animation_only_videos.contains(asset_id) && !direct_videos.contains(asset_id) &&
                !external_audio_only_videos.contains(asset_id))
                cinematic_videos.insert(asset_id);
        }
        // Also honor explicit Lua additionalDependencies targeting a Video Asset
        // even when that same asset is reused silently by an Animation motion.
        const auto collect_lua_video_deps = [&](const auto& self, const Json& node) -> void {
            if (node.is_object()) {
                if (node.contains("additionalDependencies") &&
                    node.at("additionalDependencies").is_object() &&
                    node.at("additionalDependencies").contains("targets") &&
                    node.at("additionalDependencies").at("targets").is_array()) {
                    for (const auto& target :
                         node.at("additionalDependencies").at("targets").array_range()) {
                        if (string(target, "kind") == "record" &&
                            string(target, "collection") == "assets") {
                            const auto target_id = string(target, "id");
                            if (authored_assets.contains(target_id) &&
                                string(object(authored_assets.at(target_id), "data"), "kind") ==
                                    "video") {
                                referenced.insert(target_id);
                                cinematic_videos.insert(target_id);
                            }
                        }
                    }
                }
                for (const auto& [_, child] : node.object_range())
                    self(self, child);
            } else if (node.is_array()) {
                for (const auto& child : node.array_range())
                    self(self, child);
            }
        };
        collect_lua_video_deps(collect_lua_video_deps, project);
        // Retain editable subtitle text Assets associated with referenced Video Assets.
        for (const auto& asset_id :
             std::vector<std::string>(referenced.begin(), referenced.end())) {
            if (!authored_assets.contains(asset_id))
                continue;
            const auto& asset_data = object(authored_assets.at(asset_id), "data");
            if (string(asset_data, "kind") != "video" || !asset_data.contains("videoSubtitles") ||
                !asset_data.at("videoSubtitles").is_array())
                continue;
            for (const auto& track : asset_data.at("videoSubtitles").array_range()) {
                if (!track.is_object() || !track.contains("asset"))
                    continue;
                const auto sub_id = ref_id(track.at("asset"));
                if (!authored_assets.contains(sub_id)) {
                    diagnostics.push_back(diagnostic("video.subtitle.missing_asset", "error",
                                                     "/assets/" + asset_id + "/data/videoSubtitles",
                                                     "Video Asset '" + asset_id +
                                                         "' references missing subtitle Asset '" +
                                                         sub_id + "'."));
                    continue;
                }
                const auto& sub_data = object(authored_assets.at(sub_id), "data");
                if (string(sub_data, "kind") != "text") {
                    diagnostics.push_back(diagnostic("video.subtitle.invalid_kind", "error",
                                                     "/assets/" + asset_id + "/data/videoSubtitles",
                                                     "Video Asset '" + asset_id +
                                                         "' subtitle Asset '" + sub_id +
                                                         "' must have kind 'text'."));
                    continue;
                }
                const auto sub_path = string(object(sub_data, "source"), "path");
                const auto lower_sub = [&]() {
                    std::string out = sub_path;
                    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });
                    return out;
                }();
                if (!lower_sub.ends_with(".srt") && !lower_sub.ends_with(".vtt")) {
                    diagnostics.push_back(diagnostic("video.subtitle.unsupported_format", "error",
                                                     "/assets/" + asset_id + "/data/videoSubtitles",
                                                     "Video Asset '" + asset_id +
                                                         "' subtitle Asset '" + sub_id +
                                                         "' must be an .srt or .vtt file."));
                    continue;
                }
                referenced.insert(sub_id);
            }
        }
        const auto authored_icons = compiled.active_text_icon_assets();
        if (const auto* graph = compiled.feature_contract()) {
            const auto append_resources = [&](const core::FeatureClosure& closure) {
                for (const auto& resource : closure.resources)
                    if (const auto* asset = std::get_if<core::AssetId>(&resource))
                        referenced.insert(asset->text());
            };
            if (authored_icons.empty()) {
                append_resources(graph->package_inclusion());
            } else {
                const auto closure = graph->package_inclusion_without_message_icons();
                if (!closure)
                    throw std::runtime_error(closure.error().front().message);
                append_resources(closure.value());
            }
        }
        TypographyExportProjection typography_projection;
        if (json_access::value_or(profile, "excludeUnusedAssets", true) &&
            string(profile, "kind") == "runtime") {
            typography_projection = project_typography_for_export(
                *decoded.value_if(), project, wire, catalogs, selected, effective_materials);
            for (const auto& id : typography_projection.discarded_assets)
                if (!typography_projection.retained_assets.contains(id))
                    referenced.erase(id);
            referenced.insert(typography_projection.retained_assets.begin(),
                              typography_projection.retained_assets.end());
        }
        // The selected catalogs have already been flattened, including source
        // fallback. Retain only their active-text Message icon roots, plus
        // literal occurrences and ordinary resource dependencies.
        auto selected_icons = compiled.literal_text_icon_assets();
        for (const auto& catalog : catalogs.array_range())
            for (const auto& entry : catalog.at("entries").array_range()) {
                if (!compiled.is_active_text_message(entry.at("messageId").as<core::MessageId>()))
                    continue;
                core::append_rich_text_icon_assets(selected_icons, string(entry, "value"));
                for (const auto& node : array(object(entry, "pattern"), "nodes").array_range())
                    if (string(node, "kind") == "text")
                        core::append_rich_text_icon_assets(selected_icons, string(node, "text"));
            }
        for (const auto& id : selected_icons)
            referenced.insert(id.text());
        // Prediction groups contain concrete base IDs. Reproject from the same
        // flattened catalogs before splitting them into lazy package entries.
        // Do not touch the prediction wire of pre-icon projects.
        if (!authored_icons.empty()) {
            wire["localization"]["catalogs"] = catalogs;
            if (const auto flow =
                    compile_native_flow_prediction(wire, object(project, "prefetchHints")))
                wire["flowPrediction"] = *flow;
        }
        timer.next(RuntimePreparationMetric::runtimeAssemblyResourceProjectionMicros);
        std::set<std::string> selected_variants;
        std::set<std::string> fallback_assets;
        std::set<std::string> payload_assets;
        std::set<std::string> retained_audio_locales;
        const auto audio_locales = array(localization, "audioLocales");
        Json projected_assets = Json::array();
        for (const auto& asset : wire.at("resources").at("assets").array_range()) {
            const auto id = asset.at("id").as<std::string>();
            Json entry = asset;
            const auto& data = object(object(authored_assets, id), "data");
            const auto kind = string(data, "kind");
            if (kind == "audio" && requires_prepared_audio(string(entry, "path")))
                entry["path"] = std::string(prepared_audio_package_prefix) + id + ".flac";
            Json mappings = Json::array();
            bool has_mappings = false;
            bool all_variant = true;
            if ((!all_variants.contains(id) || referenced.contains(id)) &&
                referenced.contains(id) &&
                (kind == "image" || kind == "audio" || kind == "video")) {
                auto asset_locales = selected;
                if (kind == "audio")
                    for (const auto& locale : audio_locales.array_range())
                        asset_locales.push_back(locale);
                for (const auto& locale_value : asset_locales.array_range()) {
                    const auto locale = locale_value.as<std::string>();
                    const bool voice_only =
                        std::ranges::find(audio_locales.array_range().begin(),
                                          audio_locales.array_range().end(),
                                          locale_value) != audio_locales.array_range().end();
                    if (locale == source_locale) {
                        if (kind != "audio")
                            mappings.push_back(
                                Json::object({{"locale", locale}, {"state", "source"}}));
                        all_variant = false;
                        continue;
                    }
                    const auto target = effective_target(project, locale, id, "assets");
                    if (target.is_object() && !target.contains("useSource")) {
                        const auto variant = ref_id(target.at("asset"));
                        selected_variants.insert(variant);
                        if (voice_only)
                            retained_audio_locales.insert(locale);
                        mappings.push_back(Json::object(
                            {{"locale", locale},
                             {"state", "variant"},
                             {"asset", Json::object({{"kind", "asset"}, {"id", variant}})}}));
                        const auto hash =
                            string(data, "contentHash", string(object(data, "source"), "path"));
                        const auto source_fingerprint =
                            authoring::native_localization_tracking_fingerprint(
                                json_access::dump(Json::array({kind, hash})));
                        const auto path = "/localization/assets/" + locale + "/" + id;
                        if (quality != "development" &&
                            json_access::value_or(target, "sourceFingerprint", std::string{}) !=
                                source_fingerprint)
                            diagnostics.push_back(diagnostic(
                                "localization.export.asset_outdated", "warning", path,
                                "Locale '" + locale +
                                    "' has an outdated localized Asset variant for '" + id + "'."));
                        if (quality == "reviewed-release" &&
                            json_access::value_or(target, "review", std::string{}) ==
                                "needs-review")
                            diagnostics.push_back(diagnostic(
                                "localization.export.asset_needs_review", "warning", path,
                                "Locale '" + locale +
                                    "' has a localized Asset variant needing review for '" + id +
                                    "'."));
                    } else {
                        // Absence is not an authored Source decision for Voice. A missing
                        // voice-only realization falls through to the selected text locale.
                        if (kind != "audio" || !target.is_null())
                            mappings.push_back(
                                Json::object({{"locale", locale}, {"state", "source"}}));
                        if (!voice_only || !target.is_null()) {
                            all_variant = false;
                            fallback_assets.insert(id);
                        }
                        if (target.is_null() && !voice_only)
                            diagnostics.push_back(diagnostic(
                                "localization.export.asset_missing", "warning",
                                "/localization/assets/" + locale + "/" + id,
                                "Locale '" + locale +
                                    "' is missing a localized realization for Asset '" + id +
                                    "'; the source Asset will be packaged as fallback."));
                    }
                }
                has_mappings = !mappings.empty();
            }
            if (kind == "video") {
                if (direct_videos.contains(id))
                    entry["directVideo"] = true;
                else
                    entry.erase("directVideo");
                if (stage_audio_videos.contains(id))
                    entry["stageVideoAudio"] = true;
                else
                    entry.erase("stageVideoAudio");
                if (cinematic_videos.contains(id))
                    entry["cinematic"] = true;
                else
                    entry.erase("cinematic");
                if (data.contains("videoSubtitles") && data.at("videoSubtitles").is_array() &&
                    !data.at("videoSubtitles").empty()) {
                    Json compiled_subs = Json::array();
                    for (const auto& track : data.at("videoSubtitles").array_range()) {
                        compiled_subs.push_back(Json::object({
                            {"locale", track.at("locale")},
                            {"asset",
                             Json::object({{"kind", "asset"}, {"id", ref_id(track.at("asset"))}})},
                        }));
                    }
                    entry["subtitles"] = std::move(compiled_subs);
                } else {
                    entry.erase("subtitles");
                }
                // Export drops parent locales and promotes its default locale to source.
                // Resolve before that projection, including parents omitted from the package.
                if (entry.contains("markers")) {
                    const auto video_id = core::AssetId::create(id).value();
                    const auto base = compiled.resolve_video_markers(video_id, default_locale);
                    auto& markers = entry["markers"];
                    for (std::size_t i = 0; i < base.size(); ++i)
                        markers[i]["timeMs"] = base[i].time_ms;
                    Json overrides = Json::array();
                    for (const auto& locale : selected.array_range()) {
                        if (locale == default_locale)
                            continue;
                        const auto resolved =
                            compiled.resolve_video_markers(video_id, locale.as<std::string>());
                        Json changed = Json::array();
                        for (std::size_t i = 0; i < resolved.size(); ++i)
                            if (resolved[i].time_ms != base[i].time_ms)
                                changed.push_back(Json::object(
                                    {{"id", resolved[i].id}, {"timeMs", resolved[i].time_ms}}));
                        if (!changed.empty())
                            overrides.push_back(Json::object(
                                {{"locale", locale}, {"markers", std::move(changed)}}));
                    }
                    if (overrides.empty())
                        entry.erase("markerOverrides");
                    else
                        entry["markerOverrides"] = std::move(overrides);
                }
            }
            if (has_mappings)
                entry["localized"] = std::move(mappings);
            else
                entry.erase("localized");
            if (!has_mappings || !all_variant)
                payload_assets.insert(id);
            projected_assets.push_back(std::move(entry));
        }

        for (const auto& id : selected_variants)
            payload_assets.insert(id);
        // Typography projection retains the selected locale fallback families,
        // default style and every declared Composition style alternative.
        referenced.insert(selected_variants.begin(), selected_variants.end());
        referenced.insert(fallback_assets.begin(), fallback_assets.end());

        std::size_t excluded = 0;
        Json selected_assets = Json::array();
        for (const auto& asset : projected_assets.array_range()) {
            const auto id = asset.at("id").as<std::string>();
            if (json_access::value_or(profile, "excludeUnusedAssets", true) &&
                !referenced.contains(id)) {
                ++excluded;
                continue;
            }
            selected_assets.push_back(asset);
        }
        wire["resources"]["assets"] = selected_assets;
        if (wire["localization"].contains("audioLocales")) {
            auto& locales = wire["localization"]["audioLocales"];
            locales = Json::array();
            for (const auto& locale : audio_locales.array_range())
                if (retained_audio_locales.contains(locale.as<std::string>()))
                    locales.push_back(locale);
            // An explicit Source mapping alone does not make a voice-only locale selectable.
            for (auto& asset : wire["resources"]["assets"].array_range())
                if (asset.contains("localized")) {
                    auto& mappings = asset["localized"];
                    mappings.erase(
                        std::remove_if(
                            mappings.array_range().begin(), mappings.array_range().end(),
                            [&](const auto& mapping) {
                                const auto locale = mapping.at("locale").template as<std::string>();
                                return std::ranges::find(audio_locales.array_range().begin(),
                                                         audio_locales.array_range().end(),
                                                         Json(locale)) !=
                                           audio_locales.array_range().end() &&
                                       !retained_audio_locales.contains(locale);
                            }),
                        mappings.array_range().end());
                    if (mappings.empty())
                        asset.erase("localized");
                }
        }
        Json prepared_locales = Json::array();
        for (const auto& locale : selected.array_range())
            for (const auto& definition :
                 compiled_project.at("localization").at("locales").array_range())
                if (definition.at("locale") == locale) {
                    Json item = definition;
                    item["parentLocale"] = nullptr;
                    item["supported"] = true;
                    prepared_locales.push_back(std::move(item));
                }
        wire["localization"]["sourceLocale"] = default_locale;
        wire["localization"]["defaultLocale"] = default_locale;
        wire["localization"]["locales"] = std::move(prepared_locales);
        // Catalogs are flattened for export and unselected locale definitions
        // are removed. Preserve the effective typography inheritance before
        // severing the parent chain. Per-style inheritance remains intact.
        if (wire.contains("typography")) {
            const auto& definitions = compiled_project.at("localization").at("locales");
            const auto original_styles = wire.at("typography").at("styles");
            for (auto& entry : wire["typography"]["styles"].object_range()) {
                const auto& id = entry.key();
                auto& style = entry.value();
                std::vector<const Json*> ancestors;
                std::set<std::string> seen;
                auto ancestor = id;
                while (!ancestor.empty() && seen.insert(ancestor).second &&
                       original_styles.contains(ancestor)) {
                    const auto& definition = original_styles.at(ancestor);
                    ancestors.push_back(&definition);
                    ancestor = json_access::value_or(definition, "extends", std::string{});
                }
                Json overrides = Json::object();
                for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it)
                    if ((*it)->contains("localeOverrides"))
                        for (const auto& [key, fields] :
                             (*it)->at("localeOverrides").object_range()) {
                            if (!overrides.contains(key))
                                overrides[key] = Json::object();
                            overrides[key].merge_or_update(fields);
                        }
                Json flattened = Json::object();
                for (const auto& locale : selected.array_range()) {
                    std::vector<std::string> chain;
                    std::set<std::string> visited;
                    auto current = locale.as<std::string>();
                    while (!current.empty() && visited.insert(current).second) {
                        chain.push_back(current);
                        const auto found = std::find_if(
                            definitions.array_range().begin(), definitions.array_range().end(),
                            [&](const Json& item) { return item.at("locale") == current; });
                        if (found == definitions.array_range().end())
                            break;
                        const auto parent = found->contains("parentLocale")
                                                ? found->at("parentLocale")
                                                : Json::null();
                        current = parent.is_string() ? parent.as<std::string>() : std::string{};
                    }
                    Json effective = Json::object();
                    for (auto it = chain.rbegin(); it != chain.rend(); ++it)
                        if (overrides.contains(*it))
                            effective.merge_or_update(overrides.at(*it));
                    if (!effective.empty())
                        flattened[locale.as<std::string>()] = std::move(effective);
                }
                style["localeOverrides"] = std::move(flattened);
            }
        }
        wire["localization"]["catalogs"] = Json::array();
        Json text_entries = Json::array();
        for (const auto& catalog : catalogs.array_range()) {
            const auto locale = catalog.at("locale").as<std::string>();
            if (locale == default_locale) {
                wire["localization"]["catalogs"].push_back(catalog);
            } else {
                const auto path = "localization/" + locale + ".json";
                for (auto& definition : wire["localization"]["locales"].array_range())
                    if (definition.at("locale") == locale)
                        definition["catalogPath"] = path;
                text_entries.push_back(Json::object({{"text", json_access::dump(catalog) + "\n"},
                                                     {"packagePath", path},
                                                     {"storage", "compressed"}}));
            }
        }
        // Distribution license/notice contents and physical shader/media
        // obligations are attached by #559, not fabricated at this seam.
        text_entries.push_back(
            Json::object({{"text", "{\"schema\":\"noveltea.project-notices\",\"notices\":[]}"},
                          {"packagePath", "licenses/index.json"},
                          {"storage", "compressed"}}));

        Json entries = Json::array();
        Json files = Json::array();
        Json seekable = Json::array();
        for (const auto& asset : selected_assets.array_range()) {
            const auto id = asset.at("id").as<std::string>();
            if (!payload_assets.contains(id))
                continue;
            const auto& data = object(object(authored_assets, id), "data");
            const auto path = string(object(data, "source"), "path");
            if (path.empty())
                continue;
            const auto kind = string(data, "kind");
            // Source Videos are preparation inputs. Only the silent picture and mask ship.
            if (kind == "video")
                continue;
            const auto storage = kind == "audio" ? "stored" : "auto";
            const auto package_path = string(asset, "path");
            append_entry(entries, files, physical_source_path(project_root, path), package_path,
                         storage, id, kind);
            if (kind == "audio")
                seekable.push_back(package_path);
        }
        std::set<std::string> packaged_source_paths;
        for (const auto& [id, record] : object(project, "scripts").object_range()) {
            const auto& source = object(object(record, "data"), "source");
            if (string(source, "kind") != "project-file")
                continue;
            const auto path = string(source, "path");
            packaged_source_paths.insert(path);
            append_entry(entries, files, physical_source_path(project_root, path), path, "auto", id,
                         "script-source");
        }
        for (const auto& [id, record] : object(project, "layouts").object_range()) {
            (void)id;
            for (const auto& source :
                 array(object(object(record, "data"), "dependencies"), "scripts").array_range()) {
                const auto path = source.as<std::string>();
                if (!packaged_source_paths.insert(path).second)
                    continue;
                append_entry(entries, files, physical_source_path(project_root, path), path, "auto",
                             "source:" + path, "script-source");
            }
        }

        auto material_project = project;
        auto retained_materials = effective_materials;
        for (const auto& id : typography_projection.discarded_materials) {
            material_project["materials"].erase(id);
            retained_materials.erase(id);
        }
        const auto metadata =
            native_runtime_material_metadata(material_project, retained_materials);
        const bool has_materials = !metadata.at("materials").empty();
        if (has_materials || !typography_projection.discarded_materials.empty()) {
            Json interfaces = Json::array();
            // Logical assembly has no shader reflection yet. Keep the
            // compiler-admitted declarations (including custom ActiveText
            // parameters and transition texture dependencies) until physical
            // preparation can replace the parameter list with reflection.
            for (const auto& interface :
                 wire.at("resources").at("materialInterfaces").array_range())
                if (metadata.at("materials").contains(interface.at("id").as<std::string>()))
                    interfaces.push_back(interface);
            wire["resources"]["materialInterfaces"] = std::move(interfaces);
        }
        if (!json_access::value_or(profile, "stripShaderSources", true)) {
            std::set<std::string> shader_paths;
            for (const auto& [id, material] : retained_materials.object_range()) {
                (void)id;
                for (const auto* key : {"vertexSource", "fragmentSource", "varyingDefinition"}) {
                    const auto identity = material.at("shader").at(key).as<std::string>();
                    if (identity.starts_with("project:/shaders/"))
                        shader_paths.insert(identity.substr(9));
                }
            }
            for (const auto& path : shader_paths)
                if (packaged_source_paths.insert(path).second)
                    append_entry(entries, files, physical_source_path(project_root, path), path,
                                 "auto", "source:" + path, "shader-source");
        }

        // Package metadata must identify exactly the same project as the
        // compiled gameplay. Revalidating or normalizing the authoring version
        // here can silently turn a valid version into "0.0.0" and produce a
        // runtime package that the player rejects at startup.
        const auto name = wire.at("project").at("name").as<std::string>();
        const auto version = wire.at("project").at("version").as<std::string>();
        const auto display = presentation(wire);
        const auto access = accessibility(wire);
        const auto targets = platform(display);
        const Json shader_variants =
            has_materials ? profile.at("shaderVariants") : Json(Json::array());
        const Json required_shader_binaries = Json::array();
        const Json preview = Json::object(
            {{"projectName", name},
             {"projectVersion", version},
             {"entryCount", 1 + entries.size() + text_entries.size() + (has_materials ? 1 : 0)},
             {"assetCount", entries.size()},
             {"shaderVariants", shader_variants},
             {"requiredShaderBinaryPaths", required_shader_binaries},
             {"display", display},
             {"accessibility", access},
             {"platform", targets}});
        Json options = Json::object({{"kind", profile.at("kind")},
                                     {"projectName", name},
                                     {"projectVersion", version},
                                     {"createdBy", "noveltea-editor"},
                                     {"includeChecksums", profile.at("includeChecksums")},
                                     {"stripShaderSources", profile.at("stripShaderSources")},
                                     {"shaderVariants", shader_variants},
                                     {"requiredShaderBinaryPaths", required_shader_binaries},
                                     {"fileEntries", files},
                                     {"textEntries", text_entries},
                                     {"requiredSeekablePaths", seekable},
                                     {"display", display},
                                     {"accessibility", access},
                                     {"platform", targets}});
        if (has_materials)
            options["shaderMaterialMetadata"] = metadata;
        if (has_errors(diagnostics))
            return blocked();
        timer.next(RuntimePreparationMetric::runtimeAssemblyNormalizeMicros);
        normalize_diagnostics(diagnostics);
        timer.next(RuntimePreparationMetric::runtimeAssemblyOutputMicros);
        auto gameplay = json_access::dump(wire);
        Json artifact = Json::object(
            {{"schema", "noveltea.prepared-runtime-artifact"},
             {"sourceFingerprint", retained_identity.empty()
                                       ? fingerprint(project, profile, recovery)
                                       : retained_identity},
             {"profile", profile},
             {"compiledProject", std::move(wire)},
             {"gameplayJson", std::move(gameplay)},
             {"requiredShaderBinaryPaths", required_shader_binaries},
             {"fileEntries", entries},
             {"manifestPreview", preview},
             {"packageOptions", std::move(options)},
             {"localization",
              Json::object(
                  {{"includedLocales", selected},
                   {"defaultLocale", default_locale},
                   {"quality", quality},
                   {"sourceFallback", Json::object({{"messageCount", fallback_messages.size()},
                                                    {"assetCount", fallback_assets.size()}})}})},
             {"diagnostics", std::move(diagnostics)}});
        if (has_materials)
            artifact["shaderMaterialMetadata"] = metadata;
        if (!recovery.is_null())
            artifact["recoveryFingerprint"] = recovery;
        return Json::object({{"status", "prepared"},
                             {"artifact", std::move(artifact)},
                             {"excludedUnusedAssetCount", excluded}});
    } catch (const std::exception& error) {
        diagnostics.push_back(diagnostic("runtime-artifact.preparation.invalid", "error",
                                         "/artifact", error.what(), "Runtime package readiness"));
        return blocked();
    }
}

} // namespace noveltea::cli
