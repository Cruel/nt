#include "native_compiled_project.hpp"
#include "noveltea/core/json_access.hpp"

#include "native_authoring_messages.hpp"
#include "native_authoring_programs.hpp"
#include "native_authoring_resources.hpp"
#include "native_authoring_shared.hpp"
#include "native_compiled_project_save_contract.hpp"
#include "native_compiled_locale_tables.hpp"
#include "native_flow_prediction.hpp"
#include "source_analysis.hpp"
#include "source_authority.hpp"

#include <noveltea/core/compiled_project_codec.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace noveltea::cli {
NativeCompileDiagnostic::NativeCompileDiagnostic(std::string path, std::string code,
                                                 std::string message)
    : std::runtime_error("at " + path + ": Engine rejected native Compiled Project (" + code +
                         "): " + message),
      path(std::move(path)), code(std::move(code))
{
}

namespace {
using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;

const Json& object(const Json& value, std::string_view key)
{
    static const Json empty = Json::object();
    if (!value.is_object())
        return empty;
    const auto* found = json_access::member(value, key);
    return found != nullptr && found->is_object() ? *found : empty;
}

// Compiled spatial records are arrays; authoring diagnostics identify records by ID.
std::string authoring_diagnostic_path(const Json& wire, const Json& project,
                                      const NativeMessageProjection& messages,
                                      const std::string& path, const std::string& code)
{
    static const std::regex catalog_entry(
        R"(^/localization/catalogs/([0-9]+)/entries/([0-9]+)/(value|pattern)(/.*)?$)");
    std::smatch entry_match;
    if (code.starts_with("rich_text.") && std::regex_match(path, entry_match, catalog_entry)) {
        const auto& catalog =
            wire.at("localization").at("catalogs").at(std::stoull(entry_match[1].str()));
        const auto& entry = catalog.at("entries").at(std::stoull(entry_match[2].str()));
        const auto numeric = entry.at("messageId");
        const auto& localization = project.at("localization");
        const auto source_locale = localization.at("sourceLocale").as<std::string>();
        auto locale = catalog.at("locale").as<std::string>();
        for (const auto& [stable_id, id] : messages.ids.object_range()) {
            if (id != numeric)
                continue;
            // A catalog may contain an inherited translation. Identify the
            // authored locale that supplied it, not its compiled consumer.
            if (locale != source_locale) {
                std::set<std::string> visited;
                while (locale != source_locale && visited.insert(locale).second) {
                    if (object(object(localization, "translations"), locale).contains(stable_id))
                        return "/localization/translations/" + locale + "/" + stable_id + "/text";
                    const auto& parent = object(object(localization, "locales"), locale);
                    if (!parent.contains("parentLocale") || parent.at("parentLocale").is_null())
                        break;
                    locale = parent.at("parentLocale").as<std::string>();
                }
                return path;
            }
            if (messages.source_text_paths.contains(stable_id))
                return messages.source_text_paths.at(stable_id).as<std::string>();
            if (object(localization, "messages").contains(stable_id))
                return "/localization/messages/" + stable_id +
                       (entry_match[3].str() == "pattern" ? "/pattern" : "/source");
            break;
        }
        return path;
    }
    static const std::regex spatial_record(
        R"(^/(stages|compositions|motionTracks)/([0-9]+)(/.*)?$)");
    std::smatch match;
    if (!std::regex_match(path, match, spatial_record))
        return path.empty() ? "/compiler" : path;
    const auto family = match[1].str();
    const auto& records = wire.at(family);
    const auto index = std::stoull(match[2].str());
    if (index >= records.size())
        return path;
    const auto id = records.at(index).at("id").as<std::string>();
    return "/" + (family == "motionTracks" ? std::string("motion-tracks") : family) + "/" + id +
           "/data" + match[3].str();
}

std::string language(std::string locale)
{
    for (char& c : locale)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return locale.substr(0, locale.find('-'));
}

// The compiled metadata is a runtime contract, not a host-locale lookup.
// Use the same pinned autonyms as the authoring compiler.
std::string autonym(const std::string& locale)
{
    static const std::map<std::string, std::string> names{
        {"ar", "العربية"},    {"de", "Deutsch"},    {"en", "English"},    {"es", "español"},
        {"fr", "français"},   {"he", "עברית"},      {"hi", "हिन्दी"},      {"it", "italiano"},
        {"ja", "日本語"},     {"ko", "한국어"},     {"nl", "Nederlands"}, {"pl", "polski"},
        {"pt", "português"},  {"ru", "русский"},    {"sv", "svenska"},    {"tr", "Türkçe"},
        {"uk", "українська"}, {"vi", "Tiếng Việt"}, {"zh", "中文"}};
    const auto found = names.find(language(locale));
    return found == names.end() ? locale : found->second;
}

std::string lowercase(std::string value)
{
    for (auto& c : value) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
        if (c == '_')
            c = '-';
    }
    return value;
}

std::vector<std::string> split(std::string_view source, std::string_view delimiter)
{
    std::vector<std::string> result;
    for (std::size_t begin = 0; begin <= source.size();) {
        const auto end = source.find(delimiter, begin);
        result.emplace_back(source.substr(begin, end == source.npos ? end : end - begin));
        if (end == source.npos)
            break;
        begin = end + delimiter.size();
    }
    return result;
}

std::vector<std::string> locale_candidates(const std::string& locale)
{
    const auto canonical = lowercase(locale);
    const auto components = split(canonical, "-");
    const auto& lang = components.front();
    std::vector<std::string> result{canonical};
    std::string script;
    std::string region;
    for (std::size_t i = 1; i < components.size(); ++i) {
        const auto& part = components[i];
        if (script.empty() && part.size() == 4)
            script = part;
        if (region.empty() &&
            (part.size() == 2 ||
             (part.size() == 3 &&
              std::all_of(part.begin(), part.end(), [](char c) { return c >= '0' && c <= '9'; }))))
            region = part;
    }
    if (!script.empty())
        result.push_back(lang + "-" + script);
    if (!region.empty())
        result.push_back(lang + "-" + region);
    result.push_back(lang);
    return result;
}

using RuleSource = std::pair<std::string, std::string>;
using RuleSources = std::vector<RuleSource>;

const std::map<std::string, RuleSources>& cardinal_sources()
{
    static const auto sources = [] {
        std::map<std::string, RuleSources> result;
        std::istringstream input{std::string(locale_data::cardinal_sources)};
        for (std::string line; std::getline(input, line);) {
            const auto fields = split(line, "|");
            if (fields.size() < 2)
                continue;
            RuleSources rules;
            for (std::size_t i = 1; i < fields.size(); ++i) {
                const auto marker = fields[i].find("=>");
                if (marker != std::string::npos)
                    rules.emplace_back(fields[i].substr(0, marker), fields[i].substr(marker + 2));
            }
            for (const auto& locale : split(fields.front(), " "))
                if (!locale.empty())
                    result[lowercase(locale)] = rules;
        }
        return result;
    }();
    return sources;
}

Json plural_relation(std::string_view text)
{
    static const std::regex grammar(R"(^([nivwfte])(?:\s*%\s*(\d+))?\s*(!=|=)\s*(.+)$)");
    std::smatch match;
    const std::string input(text);
    if (!std::regex_match(input, match, grammar))
        throw std::logic_error("Pinned CLDR cardinal relation is malformed: " + input);
    Json ranges = Json::array();
    for (const auto& source : split(match[4].str(), ",")) {
        const auto parts = split(source, "..");
        const auto minimum = std::stoi(parts.front());
        const auto maximum = parts.size() == 1 ? minimum : std::stoi(parts.back());
        ranges.push_back(Json::object({{"minimum", minimum}, {"maximum", maximum}}));
    }
    return Json::object(
        {{"operand", match[1].str()},
         {"modulo", match[2].matched ? Json(std::stoi(match[2].str())) : Json(nullptr)},
         {"negated", match[3].str() == "!="},
         {"ranges", std::move(ranges)}});
}

Json plural_rules(const std::string& locale)
{
    const auto& sources = cardinal_sources();
    for (const auto& candidate : locale_candidates(locale)) {
        const auto it = sources.find(candidate);
        if (it == sources.end())
            continue;
        Json result = Json::array();
        for (const auto& [category, expression] : it->second) {
            Json alternatives = Json::array();
            for (const auto& alternative : split(expression, " or ")) {
                Json relations = Json::array();
                for (const auto& relation : split(alternative, " and "))
                    relations.push_back(plural_relation(relation));
                alternatives.push_back(std::move(relations));
            }
            result.push_back(
                Json::object({{"category", category}, {"alternatives", alternatives}}));
        }
        return result;
    }
    // CLDR's default cardinal grammar is a single 'other' category.
    return Json::array();
}

const std::map<std::string, Json>& pinned_number_formats()
{
    static const auto formats = [] {
        std::map<std::string, Json> result;
        std::istringstream input{std::string(locale_data::number_format_sources)};
        for (std::string line; std::getline(input, line);) {
            const auto sep = line.find('|');
            if (sep == std::string::npos)
                continue;
            const auto format = json_access::parse(line.substr(sep + 1)).value();
            for (const auto& locale : split(std::string_view(line).substr(0, sep), " "))
                if (!locale.empty())
                    result[locale] = format;
        }
        return result;
    }();
    return formats;
}

Json number_format(const std::string& locale)
{
    const auto& formats = pinned_number_formats();
    for (const auto& candidate : locale_candidates(locale))
        if (const auto it = formats.find(candidate); it != formats.end())
            return it->second;
    return Json::object(
        {{"decimalSeparator", "."},
         {"groupSeparator", ","},
         {"primaryGroupSize", 3},
         {"secondaryGroupSize", 3},
         {"digits", Json::array({"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"})}});
}

bool right_to_left(const std::string& locale)
{
    static const auto rtl = [] {
        std::set<std::string> result;
        for (const auto& name : split(locale_data::rtl_locales, " "))
            if (!name.empty())
                result.insert(name);
        return result;
    }();
    const auto candidates = locale_candidates(locale);
    // An explicitly requested script takes precedence over the language's
    // likely script; otherwise use the pinned Intl.Locale maximized scripts.
    const auto components = split(lowercase(locale), "-");
    for (const auto& component : components)
        if (component.size() == 4)
            return component == "adlm" || component == "arab" || component == "hebr" ||
                   component == "nkoo" || component == "rohg" || component == "syrc" ||
                   component == "thaa";
    for (const auto& candidate : candidates)
        if (rtl.contains(candidate))
            return true;
    return false;
}
Json localization(const Json& project, const NativeMessageProjection& messages)
{
    const auto& authored = object(project, "localization");
    const auto& all_locales = object(authored, "locales");
    Json result = Json::object({{"sourceLocale", authored.at("sourceLocale")},
                                {"defaultLocale", authored.at("defaultLocale")},
                                {"locales", Json::array()},
                                {"catalogs", Json::array()}});
    if (authored.contains("audioLocales"))
        result["audioLocales"] = authored.at("audioLocales");
    for (const auto& [locale, definition] : all_locales.object_range()) {
        const auto name = autonym(locale);
        Json font_stack = definition.contains("fontStack") && !definition.at("fontStack").is_null()
                              ? definition.at("fontStack")
                              : (object(project, "typography").contains("fallbackFontStack")
                                     ? object(project, "typography").at("fallbackFontStack")
                                     : Json(Json::array()));
        const Json rules = plural_rules(locale);
        Json categories = Json::array();
        for (const auto& rule : rules.array_range())
            categories.push_back(rule.at("category"));
        categories.push_back("other");
        const bool rtl = right_to_left(locale);
        result["locales"].push_back(Json::object(
            {{"locale", locale},
             {"parentLocale",
              definition.contains("parentLocale") ? definition.at("parentLocale") : Json::null()},
             {"supported", definition.at("supported")},
             {"nativeName", name},
             {"displayName",
              definition.contains("displayName") ? definition.at("displayName") : Json(name)},
             {"rightToLeft", rtl},
             {"pluralCategories", std::move(categories)},
             {"pluralRules", rules},
             {"numberFormat", number_format(locale)},
             {"fontStack", std::move(font_stack)}}));
        result["catalogs"].push_back(Json::object(
            {{"locale", locale}, {"entries", messages.translated_entries.at(locale)}}));
    }
    return result;
}

void validate_closure(const Json& wire)
{
    const auto& resources = wire.at("resources");
    std::map<std::string, std::set<std::string>> available;
    for (const auto* kind : {"asset", "animation", "layout", "script"}) {
        const std::string table = std::string(kind) + "s";
        for (const auto& item : resources.at(table).array_range())
            available[kind].insert(item.at("id").as<std::string>());
    }
    std::map<std::string, std::set<std::string>> missing;
    const auto visit = [&](const auto& self, const Json& value) -> void {
        if (value.is_array()) {
            for (const auto& item : value.array_range())
                self(self, item);
        } else if (value.is_object()) {
            if (value.contains("id") && value.at("id").is_string() && value.contains("kind") &&
                value.at("kind").is_string()) {
                const auto kind = value.at("kind").as<std::string>();
                if (available.contains(kind) &&
                    !available.at(kind).contains(value.at("id").as<std::string>()))
                    missing[kind].insert(value.at("id").as<std::string>());
            }
            for (const auto& [_, item] : value.object_range())
                self(self, item);
        }
    };
    visit(visit, wire);
    if (!missing.empty()) {
        const auto& [kind, ids] = *missing.begin();
        throw std::runtime_error("at /resources/" + kind + "s: Referenced " + kind + " '" +
                                 *ids.begin() + "' is absent from the gameplay resource table.");
    }
}
} // namespace

Json lower_compiled_localization(const Json& project, const NativeMessageProjection& messages)
{
    return localization(project, messages);
}

std::string read_pinned_controller_source(const std::filesystem::path& root,
                                          const std::string& relative, const std::string& revision)
{
    namespace fs = std::filesystem;
    const auto path = fs::path(std::u8string(relative.begin(), relative.end()));
    if (path.empty() || path.is_absolute() || path.has_root_name())
        throw std::runtime_error("Invalid Controller source path: " + relative);
    for (const auto& component : path)
        if (component == ".." || component == ".")
            throw std::runtime_error("Invalid Controller source path: " + relative);
    const auto canonical_root = fs::canonical(root);
    const auto canonical_path = fs::canonical(canonical_root / path);
    const auto [root_end, file_part] = std::mismatch(canonical_root.begin(), canonical_root.end(),
                                                     canonical_path.begin(), canonical_path.end());
    if (root_end != canonical_root.end() || file_part == canonical_path.end() ||
        !fs::is_regular_file(canonical_path))
        throw std::runtime_error("Controller source escapes the Project: " + relative);
    constexpr std::size_t limit = 4 * 1024 * 1024;
    const auto size = fs::file_size(canonical_path);
    if (size > limit)
        throw std::runtime_error("Controller source exceeds the byte limit: " + relative);
    std::ifstream file(canonical_path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        file.peek() != std::char_traits<char>::eof() || file.bad() ||
        !authoring::source_revision_matches(bytes, revision))
        throw std::runtime_error("Controller source revision changed: " + relative);
    return bytes;
}

ControllerSourceReader pinned_controller_source_reader(const std::filesystem::path& root,
                                                       const Json& revisions)
{
    return [root, &revisions](const std::string& relative) {
        if (!revisions.contains(relative))
            throw std::runtime_error("Unpinned Controller source: " + relative);
        return read_pinned_controller_source(root, relative,
                                             revisions.at(relative).as<std::string>());
    };
}

void infer_stage_controller_resources(Json& spatial, const Json& scripts,
                                      const ControllerSourceReader& read_source,
                                      const Json& input_actions, const Json& layouts)
{
    const auto builtins = core::builtin_input_actions();
    std::map<std::string, const Json*> catalogue;
    for (const auto& script : scripts.array_range())
        catalogue.emplace(script.at("id").as<std::string>(), &script.at("source"));
    std::map<std::string, authoring::SourceAnalysis> analyses;
    const auto analyze = [&](const std::string& id) -> const authoring::SourceAnalysis& {
        if (const auto found = analyses.find(id); found != analyses.end())
            return found->second;
        const auto found = catalogue.find(id);
        if (found == catalogue.end())
            throw std::runtime_error("Unknown Controller Script module: " + id);
        const auto& source = *found->second;
        std::string bytes;
        if (source.at("kind") == "inline-lua")
            bytes = source.at("source").as<std::string>();
        else {
            const auto path = source.at("path").as<std::string>();
            if (!read_source || !path.starts_with("project:/"))
                throw std::runtime_error("Controller requires a certified Lua source: " + path);
            bytes = read_source(path.substr(9));
        }
        auto analysis = authoring::analyze_project_text(id + ".lua", bytes);
        if (!analysis.complete)
            throw std::runtime_error("Incomplete Controller Lua source analysis: " + id);
        return analyses.emplace(id, std::move(analysis)).first->second;
    };
    const auto hud_fields = [&](const Json& controller) -> std::optional<std::set<std::string>> {
        if (!controller.contains("hudLayout"))
            return std::nullopt;
        const auto& id = controller.at("hudLayout").at("id");
        for (const auto& layout : layouts.array_range()) {
            if (layout.at("id") != id)
                continue;
            if (!layout.contains("contract") || layout.at("contract").at("hud").is_null())
                break;
            const auto& hud = layout.at("contract").at("hud");
            std::set<std::string> fields;
            for (const auto& field : hud.at("fields").array_range())
                fields.insert(field.at("id").as<std::string>());
            return fields;
        }
        return std::nullopt;
    };
    const auto infer = [&](Json& controller) {
        const auto fields = hud_fields(controller);
        std::set<std::string> seen;
        std::vector<std::string> pending{controller.at("script").at("id").as<std::string>()};
        std::map<std::string, std::set<std::string>> dependencies;
        bool mesh = false;
        while (!pending.empty()) {
            auto id = std::move(pending.back());
            pending.pop_back();
            if (!seen.insert(id).second)
                continue;
            const auto& analysis = analyze(id);
            mesh |= analysis.controller_requires_spatial_3d;
            for (const auto& ref : analysis.controller_references) {
                if (ref.family == "scripts")
                    pending.push_back(ref.id);
                else if (ref.family == "inputActions") {
                    if (!input_actions.contains(ref.id) &&
                        std::ranges::find(builtins, ref.id, &core::InputActionDefinition::id) ==
                            builtins.end())
                        throw std::runtime_error("Unknown Input Action '" + ref.id +
                                                 "' in Controller Script '" + id + "' (line " +
                                                 std::to_string(ref.line) + ").");
                } else if (ref.family == "hudFields") {
                    if (!fields || !fields->contains(ref.id))
                        throw std::runtime_error(
                            (controller.contains("hudLayout")
                                 ? "HUD field '" + ref.id +
                                       "' is not declared by the Controller's hudLayout"
                                 : "HUD field '" + ref.id +
                                       "' requires a hudLayout on the Controller") +
                            " in Controller Script '" + id + "' (line " + std::to_string(ref.line) +
                            ").");
                } else
                    dependencies[ref.family].insert(ref.id);
            }
        }
        Json inferred = Json::object();
        for (const auto& [family, ids] : dependencies) {
            const auto key = family == "images" ? "assets" : family;
            auto& entries = inferred[key] = Json::array();
            for (const auto& id : ids) {
                if (family == "textStyles") {
                    entries.push_back(id);
                    continue;
                }
                const auto kind = family == "images" || family == "audio" || family == "models"
                                      ? "asset"
                                  : family == "animations" ? "animation"
                                  : family == "materials"  ? "material"
                                                           : "composition";
                entries.push_back(Json::object({{"kind", kind}, {"id", id}}));
            }
        }
        // Repeated projections must not retain evidence from an older source.
        if (inferred.empty())
            controller.erase("inferredDependencies");
        else
            controller["inferredDependencies"] = std::move(inferred);
        if (mesh)
            controller["requiresSpatial3D"] = true;
        else
            controller.erase("requiresSpatial3D");
    };
    const auto visit = [&](const auto& self, Json& nodes, const std::string& path) -> void {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            auto& node = nodes.at(i);
            const auto node_path = path + "/" + std::to_string(i);
            if (node.contains("controller")) {
                try {
                    infer(node["controller"]);
                } catch (const std::exception& error) {
                    throw NativeCompileDiagnostic(node_path + "/controller/script",
                                                  "stage.controller_source", error.what());
                }
            }
            if (node.contains("children"))
                self(self, node["children"], node_path + "/children");
        }
    };
    for (const auto* family : {"stages", "compositions"})
        if (spatial.contains(family))
            for (auto& record : spatial[family].array_range()) {
                std::string path = "/";
                path += family;
                path += "/";
                path += record.at("id").as<std::string>();
                path += "/data/nodes";
                visit(visit, record["nodes"], path);
            }
}

void lower_controller_model_catalogs(Json& assets, const Json& spatial,
                                     const ModelAttachmentLowerer& lower_model)
{
    std::set<std::string> models;
    std::set<std::string> referenced_assets;
    std::set<std::string> compositions;
    const auto visit = [&](const auto& self, const Json& value) -> void {
        if (value.is_object()) {
            if (value.contains("kind") && value.at("kind") == "asset" && value.contains("id") &&
                value.at("id").is_string())
                referenced_assets.insert(value.at("id").as<std::string>());
            if (const auto* controller = json_access::member(value, "controller"); controller)
                for (const auto* family : {"dependencies", "inferredDependencies"})
                    if (const auto* deps = json_access::member(*controller, family); deps) {
                        for (const auto* kind : {"models", "assets"})
                            if (const auto* ids = json_access::member(*deps, kind); ids)
                                for (const Json& ref : ids->array_range())
                                    models.insert(ref.at("id").as<std::string>());
                        if (const auto* ids = json_access::member(*deps, "compositions"); ids)
                            for (const Json& ref : ids->array_range())
                                compositions.insert(ref.at("id").as<std::string>());
                    }
            for (const auto& [key, child] : value.object_range()) {
                (void)key;
                self(self, child);
            }
        } else if (value.is_array())
            for (const auto& child : value.array_range())
                self(self, child);
    };
    for (const auto* field : {"stages", "compositions", "definitions", "archetypes", "scenes"})
        if (spatial.contains(field))
            visit(visit, spatial.at(field));
    const auto collect_character = [&](const Json& character) {
        if (!character.contains("profiles"))
            return;
        for (const auto& profile : character.at("profiles").array_range())
            if (json_access::value_or(profile, "kind", std::string("layered-2d")) == "model-3d")
                models.insert(profile.at("asset").at("id").as<std::string>());
    };
    if (spatial.contains("definitions") && spatial.at("definitions").contains("characters"))
        for (const auto& character : spatial.at("definitions").at("characters").array_range())
            collect_character(character);
    if (spatial.contains("archetypes"))
        for (const auto& archetype : spatial.at("archetypes").array_range())
            if (json_access::value_or(archetype, "instanceKind", std::string{}) == "character")
                collect_character(archetype.at("configuration"));
    // A transient Composition can itself carry Models. Prepare those
    // resource closures without granting the caller direct spawn permission.
    if (spatial.contains("compositions")) {
        std::set<std::string> visited;
        const auto collect = [&](const auto& self, const Json& nodes) -> void {
            for (const auto& node : nodes.array_range()) {
                if (node.contains("model"))
                    models.insert(node.at("model").at("asset").at("id").as<std::string>());
                if (node.contains("composition"))
                    compositions.insert(node.at("composition").at("id").as<std::string>());
                if (node.contains("children"))
                    self(self, node.at("children"));
            }
        };
        while (visited.size() < compositions.size()) {
            for (const auto& definition : spatial.at("compositions").array_range()) {
                const auto id = definition.at("id").as<std::string>();
                if (compositions.contains(id) && visited.insert(id).second)
                    collect(collect, definition.at("nodes"));
            }
            // Missing dependencies are diagnosed by the compiled graph.
            const auto previous = visited.size();
            for (const auto& id : compositions)
                if (std::ranges::none_of(spatial.at("compositions").array_range(),
                                         [&](const auto& record) { return record.at("id") == id; }))
                    visited.insert(id);
            if (visited.size() == previous && visited.size() == compositions.size())
                break;
        }
    }
    for (auto& asset : assets.array_range()) {
        const auto id = asset.at("id").as<std::string>();
        if (asset.at("kind") != "model" ||
            (!models.contains(id) && !referenced_assets.contains(id)))
            continue;
        const Json reference = Json::object(
            {{"asset",
              Json::object({{"$ref", Json::object({{"collection", "assets"}, {"id", id}})}})}});
        const auto path = "/assets/" + id + "/data";
        if (lower_model) {
            auto request = reference;
            request["_modelCapabilities"] = true;
            auto capabilities = lower_model(request, path);
            if (!capabilities.is_null()) {
                asset["modelVrm"] = std::move(capabilities);
                if (asset["modelVrm"].at("animationOnly") == true)
                    continue;
            }
        }
        if (!models.contains(id))
            continue;
        if (!lower_model)
            throw NativeCompileDiagnostic(
                "/assets/" + id, "model.preparation_required",
                "Controller or Character Model requires pinned physical preparation.");
        asset["modelSpawn"] = lower_model(
            Json::object(
                {{"asset",
                  Json::object({{"$ref", Json::object({{"collection", "assets"}, {"id", id}})}})},
                 {"_controllerSpawnCatalog", true}}),
            "/assets/" + id + "/data");
    }
}

std::set<core::MaterialId> custom_shadow_vertex_materials(const Json& effective_materials)
{
    std::set<core::MaterialId> result;
    for (const auto& [id, material] : effective_materials.object_range()) {
        if (material.at("role") != "engine-3d" ||
            material.at("shader").at("vertexSource") == "engine:/world/vs_engine_3d.sc" ||
            !json_access::value_or(material, "custom", false))
            continue;
        if (const auto parsed = core::MaterialId::create(id))
            result.insert(parsed.value());
    }
    return result;
}

Json compile_native_compiled_project(const Json& project, const Json* source_revisions,
                                     const ControllerSourceReader& read_source,
                                     const ModelAttachmentLowerer& lower_model,
                                     const Json* effective_materials, core::Diagnostics* warnings,
                                     const Json* shader_compiler_result,
                                     const std::function<void()>& checkpoint,
                                     NativeMessageWorkflowEvidence* message_workflow)
{
    const auto check = [&] {
        if (checkpoint)
            checkpoint();
    };
    check();
    if (!project.contains("entrypoint") || project.at("entrypoint").is_null())
        throw std::runtime_error("at /entrypoint: A Room, Scene, or Dialogue entrypoint is "
                                 "required for compiled gameplay.");
    const auto messages = lower_authoring_messages(project);
    check();
    auto shared = lower_shared_authoring_project(project, messages);
    check();
    auto rooms = lower_room_scene_programs(project, messages, std::move(shared));
    check();
    Json wire = lower_dialogue_interaction_programs(project, messages, std::move(rooms));
    check();
    const Json identity = lower_static_authoring_identity(project);
    const Json static_resources = lower_static_authoring_resources(messages.lowered_project);
    for (const auto* field : {"bootstrapModule", "entrypoint"})
        wire[field] = identity.at(field);
    for (const auto* field : {"assets", "animations", "scripts"})
        wire["resources"][field] = static_resources.at(field);
    wire["localization"] = localization(project, messages);
    if (project.contains("typography"))
        wire["typography"] = lower_typography(project.at("typography"));
    wire["schema"] = "noveltea.compiled.project";
    wire["schemaVersion"] = 1;
    check();
    wire.merge_or_update(static_cast<const Json&>(
        lower_spatial_authoring_project(project, messages, true, lower_model, warnings)));
    check();
    if (shader_compiler_result && json_access::value_or(*shader_compiler_result, "ok", false) &&
        json_access::value_or(*shader_compiler_result, "success", false)) {
        for (auto& interface : wire["resources"]["materialInterfaces"].array_range()) {
            const auto id = interface.at("id").as<std::string>();
            // Preset capabilities are the canonical semantic declaration.
            // Only custom programs need physical reflection to establish
            // their optional Model texture channels.
            if (interface.at("role") != "engine-3d" ||
                (effective_materials && effective_materials->contains(id) &&
                 !json_access::value_or(effective_materials->at(id), "custom", false)))
                continue;
            std::set<std::string> reflected;
            bool observed = false;
            for (const auto& output : shader_compiler_result->at("outputs").array_range()) {
                if (output.at("program") != interface.at("id"))
                    continue;
                observed = true;
                for (const auto& input : output.at("reflectedInputs").array_range())
                    if (input.at("kind") == "sampled-image")
                        reflected.insert(input.at("name").as<std::string>());
            }
            if (!observed)
                continue;
            Json channels = Json::array();
            for (const auto channel : core::model_texture_channels) {
                const std::string name(core::model_texture_channel_name(channel));
                if (reflected.contains("s_" + name))
                    channels.push_back(name);
            }
            interface["modelTextureChannels"] = std::move(channels);
        }
    }
    infer_stage_controller_resources(wire, wire["resources"]["scripts"], read_source,
                                     object(project, "inputActions"), wire["resources"]["layouts"]);
    lower_controller_model_catalogs(wire["resources"]["assets"], wire, lower_model);
    check();
    validate_closure(wire);
    check();
    if (const auto flow = compile_native_flow_prediction(wire, object(project, "prefetchHints")))
        wire["flowPrediction"] = *flow;
    wire["saveContract"] = compiled_project_save_contract(wire, source_revisions);
    check();
    const auto decoded = noveltea::core::decode_compiled_project(wire, "native-cold-compiler");
    check();
    if (!decoded) {
        // Preserve actionable, deterministic engine diagnostics instead of
        // returning a generic decoder rejection to the source owner.
        std::vector<std::tuple<std::string, std::string, std::string>> problems;
        for (const auto& item : decoded.error())
            problems.emplace_back(item.json_pointer, item.code, item.message);
        std::sort(problems.begin(), problems.end());
        if (problems.empty())
            throw std::runtime_error("at /compiler: Engine rejected native Compiled Project wire.");
        const auto& [path, code, message] = problems.front();
        throw NativeCompileDiagnostic(
            authoring_diagnostic_path(wire, project, messages, path, code), code, message);
    }
    if (warnings && decoded.value().spatial()) {
        const auto& spatial = *decoded.value().spatial();
        core::append_diagnostics(*warnings, core::hidden_binding_diagnostics(spatial));
        core::append_diagnostics(*warnings,
                                 core::eased_change_diagnostics(spatial, decoded.value().scenes(),
                                                                decoded.value().dialogues()));
    }
    if (effective_materials && warnings && decoded.value().feature_contract())
        core::append_diagnostics(*warnings,
                                 decoded.value().feature_contract()->shadow_caster_diagnostics(
                                     custom_shadow_vertex_materials(*effective_materials)));
    if (message_workflow)
        *message_workflow = {messages.ids, messages.managed_lua_local_ids,
                             messages.rml_workflow_fingerprints};
    return wire;
}
} // namespace noveltea::cli
