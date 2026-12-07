#include "native_focused_preview_preparation.hpp"

#include "material_semantics.hpp"
#include "native_authoring_resources.hpp"
#include "native_authoring_messages.hpp"
#include "native_compiled_project.hpp"
#include "native_authoring_shared.hpp"
#include "native_runtime_materials.hpp"
#include "native_runtime_media.hpp"
#include "native_runtime_physical.hpp"
#include "source_authority.hpp"

#include <noveltea/core/editor_runtime_protocol.hpp>
#include <noveltea/core/feature_contract_graph.hpp>
#include <noveltea/core/player_bootstrap.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <span>
#include <stdexcept>

namespace noveltea::cli {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;
using Limits = core::editor::FocusedEditorDocumentLimits;

struct Failure : std::runtime_error {
    int code;
    Failure(int exit_code, std::string message)
        : std::runtime_error(std::move(message)), code(exit_code)
    {
    }
};

// A detached Room retains the initial world for queries, but only its
// possible visual occurrences require animation decoding. Compose may
// change visibility, not introduce new actors or change their visuals.
// Use compiled (effective) definitions, rather than reinterpreting authored
// Conditions, traits or archetypes. The worker still resolves the actual
// Room and checks every realized visual against the resulting catalog.
std::vector<core::FeatureDependency> room_visual_roots(const Json& project,
                                                       const std::string& room_id)
{
    const auto& definitions = project.at("definitions");
    const auto& rooms = definitions.at("rooms");
    const auto room =
        std::ranges::find_if(rooms, [&](const auto& value) { return value.at("id") == room_id; });
    if (room == rooms.end())
        throw Failure(4, "Static Room is absent from the compiled initial world.");
    std::vector<core::FeatureDependency> roots;
    const auto append_animation_refs = [&](const auto& self, const Json& value) -> void {
        if (value.is_object()) {
            if (value.value("kind", Json(nullptr)) == "animation" && value.contains("id")) {
                auto id = core::AnimationId::create(value.at("id").get<std::string>());
                if (!id)
                    throw Failure(4, "Invalid compiled Room Animation reference.");
                roots.emplace_back(id.value());
            }
            for (const auto& [_, child] : value.items())
                self(self, child);
        } else if (value.is_array()) {
            for (const auto& child : value)
                self(self, child);
        }
    };
    for (const auto& overlay : room->at("overlays")) {
        auto id = core::LayoutId::create(overlay.at("layout").at("id").get<std::string>());
        if (!id)
            throw Failure(4, "Invalid compiled Room overlay Layout reference.");
        roots.emplace_back(id.value());
    }
    const auto mounts = project.value("roomStageMounts", Json::object());
    if (mounts.contains(room_id)) {
        for (const auto& mount : mounts.at(room_id)) {
            auto id = core::StageId::create(mount.at("stage").at("id").get<std::string>());
            if (!id)
                throw Failure(4, "Invalid compiled Room Stage reference.");
            roots.emplace_back(id.value());
        }
        return roots;
    }
    append_animation_refs(append_animation_refs, room->value("environments", Json::array()));
    const auto located_in_room = [&](const Json& location) {
        return location.value("kind", "") == "room" && location.at("room").at("id") == room_id;
    };
    std::set<std::string> characters, instances, interactables;
    for (const auto& cast : room->at("cast"))
        characters.insert(cast.at("character").at("id").get<std::string>());
    for (const auto& entry : room->at("interactables"))
        instances.insert(entry.at("interactable").at("id").get<std::string>());
    for (const auto& character : definitions.at("characters"))
        if (characters.contains(character.at("id").get<std::string>()) ||
            located_in_room(character.at("initialWorldState").at("location")))
            append_animation_refs(append_animation_refs, character);
    for (const auto& instance : project.at("interactableInstances"))
        if (instances.contains(instance.at("id").get<std::string>()) ||
            located_in_room(instance.at("location")))
            interactables.insert(instance.at("definition").at("id").get<std::string>());
    for (const auto& definition : definitions.at("interactables"))
        if (interactables.contains(definition.at("id").get<std::string>()))
            append_animation_refs(append_animation_refs, definition.at("presentation"));
    return roots;
}

void check_cancelled(const std::function<bool()>& cancelled)
{
    if (cancelled && cancelled())
        throw Failure(6, "Focused preparation cancelled.");
}

fs::path checked_path(const fs::path& root, std::string_view relative)
{
    if (relative.empty() || relative.find_first_of("\\:") != relative.npos ||
        relative.find('\0') != relative.npos || fs::path(relative).is_absolute())
        throw Failure(4, "Invalid focused resource path: " + std::string(relative));
    auto path = root;
    for (const auto& component : fs::path(relative)) {
        if (component.empty() || component == "." || component == "..")
            throw Failure(4, "Invalid focused resource path: " + std::string(relative));
        path /= component;
        if (fs::is_symlink(fs::symlink_status(path)))
            throw Failure(5, "Focused resource has a symlink component: " + path.string());
    }
    return path;
}

std::string read_bounded(const fs::path& path, std::size_t limit, int code)
{
    if (!fs::is_regular_file(path))
        throw Failure(code, "Missing focused resource: " + path.string());
    const auto size = fs::file_size(path);
    if (size > limit)
        throw Failure(4, "Focused resource exceeds byte limit: " + path.string());
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input || !input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
        throw Failure(code, "Focused resource changed while reading: " + path.string());
    return bytes;
}

std::string digest(std::string_view bytes)
{
    return "sha256:" + core::sha256_hex(std::as_bytes(std::span(bytes.data(), bytes.size())));
}

std::string read_pinned(const fs::path& root, const std::string& path, const std::string& revision)
{
    const auto file = checked_path(root, path);
    if (revision == "absent") {
        if (fs::exists(file))
            throw Failure(5, "Previously absent source appeared: " + path);
        return {};
    }
    auto bytes = read_bounded(file, Limits{}.max_resource_bytes, 5);
    if (!authoring::source_revision_matches(bytes, revision))
        throw Failure(5, "Focused source revision changed: " + path);
    return bytes;
}

void write_bytes(const fs::path& root, const std::string& path, std::string_view bytes)
{
    const auto output = checked_path(root, path);
    if (fs::exists(output))
        throw Failure(4, "Conflicting focused resource path: " + path);
    fs::create_directories(output.parent_path());
    std::ofstream stream(output, std::ios::binary | std::ios::trunc);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    if (!stream)
        throw Failure(6, "Cannot write private focused resource: " + path);
}

std::pair<std::uint32_t, std::uint32_t> output_extent(const Json& reference,
                                                      const FocusedStageOptions& options)
{
    const auto rw = reference.at("width").get<std::uint64_t>();
    const auto rh = reference.at("height").get<std::uint64_t>();
    if (!rw || !rh || rw > 8192 || rh > 8192 ||
        (options.width && (!*options.width || *options.width > 8192)) ||
        (options.height && (!*options.height || *options.height > 8192)))
        throw Failure(4, "Invalid focused output extent.");
    const auto round_ratio = [](std::uint64_t numerator, std::uint64_t denominator) {
        return std::max<std::uint64_t>(1, (numerator + denominator / 2) / denominator);
    };
    std::uint64_t width = options.width.value_or(static_cast<std::uint32_t>(rw));
    std::uint64_t height = options.height.value_or(static_cast<std::uint32_t>(rh));
    if (options.width && (!options.height || width * rh <= height * rw))
        height = round_ratio(width * rh, rw);
    else if (options.height)
        width = round_ratio(height * rw, rh);
    if (width > 8192 || height > 8192 || width * height > 16'777'216)
        throw Failure(4, "Focused output exceeds extent or pixel limit.");
    return {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
}

template<typename Id> Id checked_id(const std::string& value)
{
    const auto id = Id::create(value);
    if (!id)
        throw Failure(4, "Invalid focused resource identity: " + value);
    return id.value();
}

std::string diagnostic_message(const core::Diagnostics& diagnostics)
{
    std::string result;
    for (const auto& diagnostic : diagnostics)
        result += diagnostic.code + " " + diagnostic.source_path + diagnostic.json_pointer + ": " +
                  diagnostic.message + "\n";
    return result;
}

struct Staging {
    fs::path sources;
    fs::path resources;
    Json revisions = Json::object();
    Json source_digests = Json::object();
    Json manifest = Json::array();
    std::size_t source_bytes = 0;
    std::size_t resource_bytes = 0;
    std::map<std::string, std::string> resource_paths;

    void stage_source(const std::string& path, std::string_view bytes)
    {
        if (bytes.size() > Limits{}.max_resource_bytes ||
            bytes.size() > Limits{}.max_total_resource_bytes - source_bytes)
            throw Failure(4, "Focused source snapshot exceeds byte limit.");
        write_bytes(sources, path, bytes);
        source_bytes += bytes.size();
        revisions[path] = authoring::exact_source_revision(bytes);
        source_digests[path] = digest(bytes);
    }

    void stage_resource(const std::string& path, std::string_view bytes, Json entry)
    {
        if (bytes.size() > Limits{}.max_resource_bytes ||
            bytes.size() > Limits{}.max_total_resource_bytes - resource_bytes ||
            manifest.size() >= Limits{}.max_resources)
            throw Failure(4, "Focused resource manifest exceeds size limit.");
        const auto hash = digest(bytes);
        const auto identity = entry.at("resourceId").get<std::string>();
        if (!resource_paths.emplace(path, identity).second)
            throw Failure(4, "Conflicting focused logical resource path: " + path);
        write_bytes(resources, path, bytes);
        resource_bytes += bytes.size();
        entry["logicalPath"] = "project:/" + path;
        entry["contentHash"] = hash;
        entry["byteSize"] = bytes.size();
        manifest.push_back(std::move(entry));
    }
};
} // namespace

bool verify_focused_source_revisions(
    const authoring::ProjectSession::FocusedWorkingPreparation& snapshot,
    const fs::path& project_root, const std::function<bool()>& cancelled)
{
    try {
        if (!snapshot.accepted || !snapshot.graph_generation)
            return false;
        const auto root = fs::canonical(project_root);
        for (const auto& [path, revision] : snapshot.source_revisions) {
            check_cancelled(cancelled);
            (void)read_pinned(root, path, revision);
        }
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

FocusedPreparationResult
prepare_focused_stage(const authoring::ProjectSession::FocusedWorkingPreparation& snapshot,
                      const fs::path& project_root, const fs::path& private_root,
                      const FocusedStageOptions& options, const std::function<bool()>& cancelled)
{
    FocusedPreparationResult result;
    bool owns_sources = false;
    bool owns_resources = false;
    Staging staging;
    try {
        if (!snapshot.accepted || !snapshot.graph_generation)
            throw Failure(4, "Focused source snapshot was not admitted.");
        if (options.id.empty() || options.request_id.empty() || options.time_ms > 86'400'000)
            throw Failure(4, "Invalid focused Stage options.");
        if (fs::is_symlink(fs::symlink_status(private_root)) || !fs::is_directory(private_root) ||
            !fs::is_empty(private_root))
            throw Failure(6, "Focused preparation requires an empty private directory.");
        const auto root = fs::canonical(project_root);
        const auto private_dir = fs::canonical(private_root);
        staging.sources = private_dir / "sources";
        staging.resources = private_dir / "resources";
        owns_sources = fs::create_directory(staging.sources);
        owns_resources = fs::create_directory(staging.resources);
        if (!owns_sources || !owns_resources)
            throw Failure(6, "Cannot establish private focused resource directories.");
        auto project = Json::parse(snapshot.project_json);
        const bool animation = options.subject == "animation";
        const bool composition = options.subject == "composition";
        const bool standalone_layout = options.subject == "layout";
        const bool room = options.subject == "room";
        const auto* collection = animation           ? "animations"
                                 : composition       ? "compositions"
                                 : standalone_layout ? "layouts"
                                 : room              ? "rooms"
                                                     : "stages";
        if ((!animation && !composition && !standalone_layout && !room &&
             options.subject != "stage") ||
            !project.contains(collection) ||
            (!composition && !standalone_layout && !room && project.at(collection).size() != 1) ||
            !project.at(collection).contains(options.id) ||
            (options.subject != "stage" && options.camera) || (!animation && options.motion))
            throw Failure(4, "Focused source snapshot does not match the requested subject.");
        const auto& localization = project.at("localization");
        const auto locale = options.locale.empty()
                                ? localization.at("defaultLocale").get<std::string>()
                                : options.locale;
        if (!localization.at("locales").contains(locale))
            throw Failure(4, "Unknown focused locale: " + locale);
        if (snapshot.locale != locale)
            throw Failure(4, "Focused source snapshot was admitted for another locale.");

        for (const auto& [path, revision] : snapshot.source_revisions) {
            check_cancelled(cancelled);
            const auto bytes = read_pinned(root, path, revision);
            if (const auto text = snapshot.text_overlays.find(path);
                text != snapshot.text_overlays.end())
                staging.stage_source(path, text->second);
            else if (const auto shader = snapshot.shader_overlays.find(path);
                     shader != snapshot.shader_overlays.end())
                staging.stage_source(path, shader->second);
            else if (revision != "absent")
                staging.stage_source(path, bytes);
            else
                staging.source_digests[path] = "absent";
        }
        for (const auto& [path, _] : snapshot.text_overlays)
            if (!staging.revisions.contains(path))
                throw Failure(4, "Unpinned focused text overlay: " + path);
        for (const auto& [path, _] : snapshot.shader_overlays)
            if (!staging.revisions.contains(path))
                throw Failure(4, "Unpinned focused shader overlay: " + path);

        const auto source_revision =
            digest(Json{{"project", project}, {"sources", staging.source_digests}}.dump());
        const auto& settings = project.at("settings");
        const auto& display = settings.at("display");
        const auto& reference =
            animation ? project.at("animations").at(options.id).at("data").at("canvas")
                      : display.at("referenceResolution");
        const auto [width, height] = output_extent(reference, options);
        auto presentation_project = project;
        if (room) {
            // The pinned manifest already resolves localized assets to the
            // selected locale's bytes at their original logical paths.
            // Do not introduce dependencies on unselected locale variants.
            presentation_project["localization"]["assets"] = Json::object();
            presentation_project["localization"]["defaultLocale"] = locale;
            for (auto& [id, definition] : presentation_project["localization"]["locales"].items())
                if (id != locale)
                    definition["fontStack"] = Json::array();
            // The synthetic entrypoint satisfies the compiled Project shape
            // but is never executed by the detached worker.
            presentation_project["entrypoint"] = {{"kind", "room"}, {"id", options.id}};
            presentation_project["settings"]["titleScreen"]["titleImage"] = nullptr;
            presentation_project["settings"]["inventory"]["defaultLayout"] = nullptr;
            presentation_project["settings"]["interaction"]["defaultVerbMenuLayout"] = nullptr;
            for (auto& [_, layout] :
                 presentation_project["settings"]["ui"]["systemLayouts"].items())
                layout = nullptr;
            presentation_project["prefetchHints"] = Json::object();
        }
        const auto resources = lower_static_authoring_resources(presentation_project);
        const auto messages = lower_authoring_messages(presentation_project, !room);
        const auto layouts = lower_focused_layout_resources(presentation_project, messages);
        auto compiled_localization = lower_compiled_localization(presentation_project, messages);
        // The worker is a detached one-shot locale, not a running game.
        // Keep all locale definitions for MessageRealizer fallback, but
        // retain only the admitted active font stack.
        compiled_localization["defaultLocale"] = locale;
        for (auto& definition : compiled_localization["locales"])
            if (definition.at("locale") != locale)
                definition["fontStack"] = Json::array();
        const auto typed_catalog = core::editor::decode_focused_resource_catalog_text(
            Json{{"assets", resources.at("assets")}, {"layouts", layouts}}.dump());
        if (!typed_catalog)
            throw Failure(4, diagnostic_message(typed_catalog.error()));
        auto spatial = lower_spatial_authoring_project(project);
        Json initial_room_project;
        if (room)
            initial_room_project = compile_native_compiled_project(presentation_project);
        if (animation) {
            const auto& authored = project.at("animations").at(options.id).at("data");
            const auto motion =
                options.motion.value_or(authored.at("defaultMotionId").get<std::string>());
            if (std::ranges::none_of(authored.at("motions"),
                                     [&](const auto& item) { return item.at("id") == motion; }))
                throw Failure(4, "Unknown Animation motion: " + motion);
            // A detached Animation is a single ordinary Sprite on its authored canvas.
            spatial["stages"] = Json::array(
                {{{"id", options.id},
                  {"space", "canvas-2d"},
                  {"nodes",
                   Json::array({{{"id", "preview-camera"},
                                 {"camera",
                                  {{"projection", "canvas-2d"},
                                   {"referenceSize",
                                    Json::array({reference.at("width"), reference.at("height")})},
                                   {"parallaxReferenceDistance", 1000}}}},
                                {{"id", "preview-sprite"},
                                 {"bounds",
                                  {{"x", 0},
                                   {"y", 0},
                                   {"width", reference.at("width")},
                                   {"height", reference.at("height")}}},
                                 {"visual",
                                  {{"kind", "animation"},
                                   {"animation", {{"kind", "animation"}, {"id", options.id}}},
                                   {"motionId", motion},
                                   {"playback", nullptr}}}}})}}});
        }
        Json effective_materials = Json::object();
        const authoring::AuthoringRecordResolver resolve =
            [&](std::string_view family, std::string_view id) -> std::optional<std::string> {
            const auto found = project.find(std::string(family));
            if (found == project.end() || !found->contains(std::string(id)))
                return std::nullopt;
            return found->at(std::string(id)).dump();
        };
        const auto authored_materials = project.value("materials", Json::object());
        for (const auto& [id, record] : authored_materials.items()) {
            const auto material =
                authoring::resolve_material(id, record.dump(), resolve, staging.sources);
            if (!material.accepted)
                throw Failure(4, "Cannot resolve focused Material: " + id);
            effective_materials[id] = Json::parse(material.effective_json);
        }
        auto materials = native_runtime_material_metadata(project, effective_materials);
        check_cancelled(cancelled);
        try {
            // Reuse the established content-addressed shader cache. Its
            // project:/ inputs are exclusively read from the pinned copy.
            const auto cache = checked_path(root, ".noveltea/cache");
            const auto output = checked_path(root, ".noveltea/build");
            prepare_native_shader_metadata(materials, project, effective_materials,
                                           staging.revisions, staging.sources, cache, output,
                                           {options.shader_variant}, cancelled);
        } catch (const std::exception& error) {
            throw Failure(6, error.what());
        }
        for (auto& [id, shader] : materials.at("shaders").items())
            for (auto& [stage, value] : shader.at("stages").items()) {
                auto& binary = value.at("compiled").at(options.shader_variant);
                const auto logical = binary.at("runtimePath").get<std::string>();
                if (logical.starts_with("system:/"))
                    continue;
                if (!logical.starts_with("project:/"))
                    throw Failure(4, "Unexpected focused Shader binary path.");
                const auto relative = logical.substr(9);
                const auto bytes = read_bounded(checked_path(root, ".noveltea/build/" + relative),
                                                Limits{}.max_resource_bytes, 6);
                if (Json(digest(bytes)) != binary.at("byteHash") ||
                    Json(bytes.size()) != binary.at("byteSize"))
                    throw Failure(6, "Focused Shader binary digest mismatch.");
                // Different authored Material interfaces may share identical
                // compiler binaries. The preview manifest requires distinct
                // logical paths for distinct shader identities.
                const auto staged_path = staging.resource_paths.contains(relative)
                                             ? "shaders/focused/" + digest(id).substr(7) + "/" +
                                                   fs::path(relative).filename().generic_string()
                                             : relative;
                binary["runtimePath"] = "project:/" + staged_path;
                staging.stage_resource(
                    staged_path, bytes,
                    {{"resourceId", "shader:" + id + ":" + stage + ":" + options.shader_variant},
                     {"sourceKind", "shader-compiled-output"},
                     {"kind", "shader-binary"},
                     {"shaderId", id},
                     {"shaderStage", stage},
                     {"shaderVariant", options.shader_variant}});
            }
        const Json environment{{"profile",
                                {{"name", "CLI static preview"},
                                 {"nativeResolution", {{"width", width}, {"height", height}}},
                                 {"scalePolicy", {{"ui", "inherit"}, {"text", "inherit"}}}}},
                               {"project",
                                {{"referenceResolution", reference},
                                 {"worldRasterPolicy", display.at("worldRasterPolicy")},
                                 {"barColor", display.at("barColor")},
                                 {"accessibility", settings.at("accessibility")}}}};
        std::map<std::string, std::string> asset_paths;
        std::map<std::string, core::AssetId> image_paths;
        core::CompositionAssetKinds kinds;
        for (const auto& asset : typed_catalog.value().assets) {
            const auto& id = asset.id;
            const auto& path = asset.path;
            asset_paths.emplace(id.text(), path);
            kinds.emplace(id, asset.kind);
            if (asset.kind == core::compiled::AssetKind::Image) {
                image_paths.emplace("project:/" + path, id);
                for (const auto& alias : asset.aliases)
                    image_paths.emplace("alias:" + alias, id);
            }
        }
        for (auto& [_, material] : materials.at("materials").items())
            for (auto& [texture_name, texture] : material.at("textures").items()) {
                (void)texture_name;
                if (!texture.contains("source"))
                    continue;
                const auto source = texture.at("source").get<std::string>();
                const auto image = image_paths.find(source);
                if (image == image_paths.end())
                    throw Failure(4, "Unadmitted focused Material texture: " + source);
                texture["source"] = "project:/" + asset_paths.at(image->second.text());
            }
        Json layout_documents = Json::array();
        const auto source_component = [&](const Json& source) -> Json {
            if (source.at("kind") == "inline")
                return source;
            const auto id = source.at("asset").at("id").get<std::string>();
            return {{"kind", "asset"}, {"logicalPath", "project:/" + asset_paths.at(id)}};
        };
        std::set<std::string> script_paths;
        for (const auto& layout : layouts) {
            const auto id = layout.at("id").get<std::string>();
            auto rml = source_component(layout.at("rml"));
            std::string inline_id = id;
            for (auto& character : inline_id)
                if (!((character >= 'a' && character <= 'z') ||
                      (character >= 'A' && character <= 'Z') ||
                      (character >= '0' && character <= '9') || character == '_' ||
                      character == '-'))
                    character = '_';
            auto source_url =
                rml.value("logicalPath", "project:/__noveltea_inline_layout_" + inline_id + ".rml");
            const auto companion_base = "records/layouts/" + id + "/layout.";
            if (!rml.contains("logicalPath") && staging.revisions.contains(companion_base + "rml"))
                source_url = "project:/" + companion_base + "rml";
            // The compiled Layout carries inline companion text, but authored RML
            // can also link to its admitted sibling stylesheet. Preserve the
            // canonical relative URL and pin that file in the private mount.
            const auto companion_rcss = companion_base + "rcss";
            if (staging.revisions.contains(companion_rcss) &&
                !staging.resource_paths.contains(companion_rcss)) {
                const auto bytes = read_bounded(checked_path(staging.sources, companion_rcss),
                                                Limits{}.max_source_bytes, 4);
                staging.stage_resource(companion_rcss, bytes,
                                       {{"resourceId", "source:" + companion_rcss},
                                        {"sourceKind", "project-source"},
                                        {"kind", "rcss"}});
            }
            auto layout_environment = environment;
            layout_environment["profile"]["scalePolicy"] = layout.at("scalePolicy");
            const auto& mount = layout.at("mount");
            const auto fragment = layout.at("kind") == "fragment";
            layout_documents.push_back(
                {{"schema", "noveltea.layout-preview"},
                 {"contentMode", "layout"},
                 {"layoutId", id},
                 {"layoutKind", layout.at("kind")},
                 {"templateId", fragment ? Json("layout-fragment-host-v1") : Json(nullptr)},
                 {"sourceUrl", source_url},
                 {"defaultParent", mount.at("defaultParent")},
                 {"scopedStyles", mount.at("scopedStyles")},
                 {"script", layout.at("script")},
                 {"rml", std::move(rml)},
                 {"rcss", source_component(layout.at("rcss"))},
                 {"lua", source_component(layout.at("lua"))},
                 {"scalePolicy", layout.at("scalePolicy")},
                 {"contract", layout.value("contract", Json{{"inputs", Json::array()},
                                                            {"signals", Json::array()},
                                                            {"state", nullptr}})},
                 {"sampleState", Json::object()},
                 {"environment", std::move(layout_environment)},
                 {"cursors",
                  {{"defaultCursor", "none"},
                   {"pointerCursor", "none"},
                   {"hotspotCursor", "none"},
                   {"named", Json::array()}}},
                 {"shaderMaterials", materials}});
            for (const auto& script : layout.at("dependencies").at("scripts")) {
                const auto logical = script.get<std::string>();
                if (!logical.starts_with("project:/"))
                    throw Failure(4, "Invalid focused Layout script path.");
                script_paths.insert(logical.substr(9));
            }
        }
        for (const auto& script : resources.at("scripts")) {
            const auto& source = script.at("source");
            if (source.at("kind") == "project-file") {
                const auto logical = source.at("path").get<std::string>();
                if (!logical.starts_with("project:/"))
                    throw Failure(4, "Invalid focused Script path.");
                script_paths.insert(logical.substr(9));
            }
        }
        for (const auto& path : script_paths) {
            if (!staging.revisions.contains(path))
                throw Failure(4, "Unpinned focused Layout script: " + path);
            const auto bytes =
                read_bounded(checked_path(staging.sources, path), Limits{}.max_source_bytes, 4);
            staging.stage_resource(path, bytes,
                                   {{"resourceId", "source:" + path},
                                    {"sourceKind", "project-source"},
                                    {"kind", "lua"}});
        }
        Json data{
            {"schema", "noveltea.stage-preview"},
            {"environment", environment},
            {"stages", spatial.value("stages", Json::array())},
            {"compositions", spatial.value("compositions", Json::array())},
            {"motionTracks", spatial.value("motionTracks", Json::array())},
            {"mounts", Json::array({{{"slotId", options.id}, {"stageId", options.id}}})},
            {"animations", resources.at("animations")},
            {"layouts", std::move(layout_documents)},
            {"shaderMaterials", materials},
            {"sampleTimeMs", options.time_ms},
            {"localization", std::move(compiled_localization)},
            {"defaultFont", settings.at("text").at("defaultFont").is_null()
                                ? Json(nullptr)
                                : Json(settings.at("text").at("defaultFont").at("$ref").at("id"))}};
        if (composition) {
            data["schema"] = "noveltea.composition-preview";
            data.erase("stages");
            data.erase("mounts");
            auto inputs = Json::object();
            for (const auto& [name, value] : options.inputs.items())
                inputs[name] = lower_spatial_composition_value(value);
            data["compositionContext"] = {{"compositionId", options.id},
                                          {"space", options.space},
                                          {"inputs", std::move(inputs)}};
        }
        if (standalone_layout || room)
            data["mounts"] = Json::array();
        if (room && spatial.contains("roomStageMounts") &&
            spatial.at("roomStageMounts").contains(options.id))
            for (const auto& mount : spatial.at("roomStageMounts").at(options.id))
                data["mounts"].push_back(
                    {{"slotId", mount.at("slotId")}, {"stageId", mount.at("stage").at("id")}});
        auto typed = core::editor::decode_editor_stage_preview_document_text(
            data.dump(), {}, composition, standalone_layout || room);
        if (!typed)
            throw Failure(4, diagnostic_message(typed.error()));
        if (options.camera) {
            const auto stage_id = checked_id<core::StageId>(options.id);
            const auto& stage = typed.value().definitions->stages.at(stage_id);
            const auto address_path = [](const core::StageNodeAddress& address) {
                std::string path;
                const auto append = [&](const core::StageNodePath& segment) {
                    for (const auto& node : segment)
                        path += "/" + node.text();
                };
                for (const auto& segment : address.composition_instances) {
                    append(segment);
                    path += "::";
                }
                append(address.terminal);
                return path;
            };
            const auto selected_path =
                options.camera->starts_with("/") ? *options.camera : "/" + *options.camera;
            std::optional<std::size_t> selected;
            for (std::size_t index = 0; index < stage.outputs.size(); ++index) {
                if (address_path(stage.outputs[index].camera) != selected_path)
                    continue;
                if (selected)
                    throw Failure(4, "Ambiguous authored Stage camera output: " + *options.camera);
                selected = index;
            }
            if (!selected ||
                !std::holds_alternative<core::ViewportOutput>(stage.outputs[*selected].target))
                throw Failure(4, "No unique authored viewport camera output: " + *options.camera);
            auto& stage_wire = data["stages"][0];
            if (stage_wire.contains("outputs")) {
                const auto output = stage_wire.at("outputs").at(*selected);
                stage_wire["outputs"] = Json::array({output});
            } else {
                // Canonical decoder supplied the single direct default Camera.
                const auto& camera = stage.outputs[*selected].camera;
                Json terminal = Json::array();
                for (const auto& node : camera.terminal)
                    terminal.push_back(node.text());
                stage_wire["outputs"] = Json::array(
                    {{{"camera", {{"compositionInstances", Json::array()}, {"terminal", terminal}}},
                      {"target", {{"kind", "viewport"}}}}});
            }
            typed = core::editor::decode_editor_stage_preview_document_text(data.dump());
            if (!typed)
                throw Failure(4, diagnostic_message(typed.error()));
        }
        auto catalog =
            core::compiled_feature_resources(typed_catalog.value().assets, typed.value().animations,
                                             typed_catalog.value().layouts, {});
        // Preserve the authored Asset identity and logical path (including
        // RML/CSS literal references), but read the selected locale's pinned
        // physical bytes and image sampling policy.
        auto media_project = project;
        for (const auto& asset : resources.at("assets")) {
            check_cancelled(cancelled);
            const auto id = checked_id<core::AssetId>(asset.at("id").get<std::string>());
            const auto kind = kinds.at(id);
            const auto path = asset.at("path").get<std::string>();
            const auto selected = snapshot.localized_assets.find(id.text());
            const auto selected_id =
                selected == snapshot.localized_assets.end() ? id.text() : selected->second;
            const auto& physical_asset = project.at("assets").at(selected_id).at("data");
            const auto physical_path = physical_asset.at("source").at("path").get<std::string>();
            if (physical_asset.at("kind") != asset.at("kind") ||
                !staging.revisions.contains(physical_path))
                throw Failure(4, "Unpinned focused Asset: " + id.text());
            if (kind == core::compiled::AssetKind::Video) {
                media_project["assets"][id.text()]["data"]["source"] = physical_asset.at("source");
                continue;
            }
            Json entry{{"resourceId", "asset:" + id.text()},
                       {"sourceKind", "authoring-asset"},
                       {"assetId", id.text()},
                       {"kind", asset.at("kind")}};
            if (kind == core::compiled::AssetKind::Image) {
                entry["sampling"] = physical_asset.value("sampling", "linear");
                entry["retainAlphaCoverage"] = true;
            }
            const auto bytes = read_bounded(checked_path(staging.sources, physical_path),
                                            Limits{}.max_resource_bytes, 4);
            staging.stage_resource(path, bytes, std::move(entry));
        }
        for (const auto& [id, material] : materials.at("materials").items()) {
            auto& dependencies = catalog[checked_id<core::MaterialId>(id)];
            for (const auto& [_, texture] : material.at("textures").items()) {
                if (!texture.contains("source"))
                    continue;
                const auto source = texture.at("source").get<std::string>();
                const auto image = image_paths.find(source);
                if (image == image_paths.end())
                    throw Failure(4, "Unadmitted focused Material texture: " + source);
                dependencies.emplace_back(image->second);
            }
        }
        std::vector<core::CompositionOverrideRoot> override_roots;
        if (composition) {
            const auto& context = *typed.value().composition_context;
            for (const auto& [name, value] : context.inputs)
                override_roots.push_back({context.composition, name, value});
        }
        const auto graph = core::FeatureContractGraph::compile(*typed.value().definitions, catalog,
                                                               {}, override_roots, &kinds);
        if (!graph)
            throw Failure(4, diagnostic_message(graph.error()));
        if (!standalone_layout && !room) {
            const std::array<core::FeatureDependency, 1> roots{
                composition ? core::FeatureDependency{checked_id<core::CompositionId>(options.id)}
                            : core::FeatureDependency{checked_id<core::StageId>(options.id)}};
            const auto closure = graph.value().runtime_demand(roots);
            if (!closure)
                throw Failure(4, diagnostic_message(closure.error()));
        }
        if (room) {
            const auto roots = room_visual_roots(initial_room_project, options.id);
            const auto closure = graph.value().runtime_demand(roots);
            if (!closure)
                throw Failure(4, diagnostic_message(closure.error()));
            std::set<std::string> animations;
            for (const auto& resource : closure.value().resources)
                if (const auto* id = std::get_if<core::AnimationId>(&resource))
                    animations.insert(id->text());
            auto& catalog_animations = data["animations"];
            for (auto it = catalog_animations.begin(); it != catalog_animations.end();)
                if (!animations.contains(it->at("id").get<std::string>()))
                    it = catalog_animations.erase(it);
                else
                    ++it;
            if (media_project.contains("animations")) {
                for (auto it = media_project["animations"].begin();
                     it != media_project["animations"].end();)
                    if (!animations.contains(it.key()))
                        it = media_project["animations"].erase(it);
                    else
                        ++it;
            }
        }

        // The authored graph is validated before its video motions are
        // projected onto the existing focused preview's private stream
        // transport. This is the same encoded VP9/alpha representation
        // consumed by package playback and the editor presenter.
        Json media{
            {"fileEntries", Json::array()},
            {"packageOptions", {{"fileEntries", Json::array()}, {"textEntries", Json::array()}}},
            {"manifestPreview", {{"entryCount", 0}, {"assetCount", 0}}},
            {"diagnostics", Json::array()}};
        try {
            prepare_native_runtime_media(media, media_project, staging.revisions, staging.sources,
                                         cancelled, root);
        } catch (const std::exception& error) {
            throw Failure(6, error.what());
        }
        for (const auto& item : media.at("diagnostics")) {
            core::Diagnostic warning{item.at("code").get<std::string>(),
                                     item.at("message").get<std::string>()};
            warning.severity = core::ErrorSeverity::Warning;
            result.diagnostics.push_back(std::move(warning));
        }
        for (const auto& manifest : media.at("packageOptions").at("textEntries")) {
            const auto prepared = Json::parse(manifest.at("text").get<std::string>());
            for (const auto& motion : prepared.at("motions")) {
                const auto animation_id = motion.at("animationId").get<std::string>();
                const auto motion_id = motion.at("motionId").get<std::string>();
                const auto key = motion.at("contentHash").get<std::string>();
                const auto prefix = "prepared-video-" + key.substr(0, 16);
                const auto stream_id = prefix + "-stream";
                const auto& video = motion.at("browserVideo");
                const auto stage_media = [&](const Json& entry, const std::string& id,
                                             const std::string& kind) {
                    const auto found =
                        std::ranges::find_if(media.at("fileEntries"), [&](const auto& file) {
                            return file.at("packagePath") == entry.at("path");
                        });
                    if (found == media.at("fileEntries").end())
                        throw Failure(6, "Prepared media file entry is missing.");
                    const auto path = fs::path(found->at("source").template get<std::string>());
                    const auto relative = path.lexically_relative(root);
                    if (relative.empty() || *relative.begin() == "..")
                        throw Failure(6, "Prepared media cache escaped the Project root.");
                    const auto bytes = read_bounded(checked_path(root, relative.generic_string()),
                                                    Limits{}.max_resource_bytes, 6);
                    if (Json(digest(bytes)) != found->at("expectedSha256"))
                        throw Failure(6, "Prepared media cache digest mismatch.");
                    staging.stage_resource(relative.generic_string(), bytes,
                                           {{"resourceId", "asset:" + id},
                                            {"sourceKind", "prepared-media"},
                                            {"assetId", id},
                                            {"kind", kind},
                                            {"sampling", "linear"},
                                            {"width", video.at("width")},
                                            {"height", video.at("height")}});
                };
                stage_media(video, stream_id, "video");
                if (motion.contains("alphaWebp"))
                    stage_media(motion.at("alphaWebp"), prefix + "-alpha", "video-alpha");
                auto animation = std::ranges::find_if(data.at("animations"), [&](const auto& item) {
                    return item.at("id") == Json(animation_id);
                });
                if (animation == data.at("animations").end())
                    throw Failure(70, "Prepared Animation is absent from the typed document.");
                auto& motions = animation->at("motions");
                auto target = std::ranges::find_if(
                    motions, [&](const auto& item) { return item.at("id") == Json(motion_id); });
                if (target == motions.end() || target->at("kind") != "video")
                    throw Failure(70, "Prepared video motion does not match authored motion.");
                Json frames = Json::array();
                for (const auto& frame : motion.at("frames"))
                    frames.push_back({{"image", {{"kind", "asset"}, {"id", stream_id}}},
                                      {"durationMs", frame.at("durationMs")}});
                target->erase("video");
                target->erase("sourceRange");
                (*target)["kind"] = "sprite-sequence";
                (*target)["frames"] = std::move(frames);
            }
        }
        auto projected = core::editor::decode_editor_stage_preview_document_text(
            data.dump(), {}, composition, standalone_layout || room);
        if (!projected)
            throw Failure(4, diagnostic_message(projected.error()));

        if (standalone_layout) {
            const auto& documents = data.at("layouts");
            const auto selected = std::ranges::find_if(
                documents, [&](const auto& item) { return item.at("layoutId") == options.id; });
            if (selected == documents.end())
                throw Failure(4, "Focused Layout is absent from the typed document.");
            auto layout = *selected;
            layout["localization"] = data.at("localization");
            layout["defaultFont"] = data.at("defaultFont");
            layout["sampleTimeMs"] = options.time_ms;
            auto decoded =
                core::editor::decode_editor_preview_document_text("layout-preview", layout.dump());
            if (!decoded)
                throw Failure(4, diagnostic_message(decoded.error()));
            data = std::move(layout);
        }
        if (room)
            data = Json{{"schema", "noveltea.room-preview"},
                        {"room", {{"id", options.id}}},
                        {"staticProject", std::move(initial_room_project)},
                        {"spatial", std::move(data)}};
        const auto resource_revision = digest(staging.manifest.dump());
        const auto document_revision = digest(Json{
            {"sourceRevision", source_revision},
            {"resourceRevision", resource_revision},
            {"data", data}}.dump());
        Json wire{{"protocol", "noveltea.focused-editor-document"},
                  {"protocolVersion", core::editor::editor_runtime_protocol_version},
                  {"requestId", options.request_id},
                  {"applySequence", 1},
                  {"projectInstanceId", source_revision},
                  {"resourceStageGeneration", 1},
                  {"kind", room                ? "room-preview"
                           : standalone_layout ? "layout-preview"
                           : composition       ? "composition-preview"
                                               : "stage-preview"},
                  {"recordId", options.id},
                  {"revision", document_revision},
                  {"resourceRevision", resource_revision},
                  {"resources", staging.manifest},
                  {"data", std::move(data)}};
        auto admitted = core::editor::decode_focused_editor_document_request_text(wire.dump());
        if (!admitted)
            throw Failure(4, diagnostic_message(admitted.error()));
        check_cancelled(cancelled);
        const auto current = verify_focused_source_revisions(snapshot, root, cancelled);
        check_cancelled(cancelled);
        if (!current)
            throw Failure(5, "Focused source revision changed during physical preparation.");
        check_cancelled(cancelled);
        fs::remove_all(staging.sources);
        owns_sources = false;
        result.prepared = PreparedFocusedStage{std::move(admitted).value(),
                                               std::move(wire),
                                               staging.resources,
                                               source_revision,
                                               locale,
                                               width,
                                               height};
        result.exit_code = 0;
        return result;
    } catch (const Failure& failure) {
        result.exit_code = failure.code;
        result.diagnostics.push_back({"focused.preparation.failed", failure.what()});
    } catch (const std::exception& error) {
        result.diagnostics.push_back({"focused.preparation.failed", error.what()});
    }
    std::error_code ignored;
    if (owns_sources)
        fs::remove_all(staging.sources, ignored);
    if (owns_resources)
        fs::remove_all(staging.resources, ignored);
    return result;
}
} // namespace noveltea::cli
