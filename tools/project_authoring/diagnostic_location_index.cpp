#include "diagnostic_location_index.hpp"
#include "yaml_codec.hpp"
#include "yaml_text_projection.hpp"

#include <jsoncons/json.hpp>
#include <jsoncons_ext/jsonpointer/jsonpointer.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <system_error>

namespace noveltea::authoring {
using Json = jsoncons::ojson;

std::string physical_text_pointer(const Json& source, std::string_view path)
{
    const auto split = path.rfind("/source/");
    if (split == std::string_view::npos)
        return std::string(path);
    const auto owner = path.substr(0, split);
    std::error_code error;
    const auto& value = jsoncons::jsonpointer::get(source, std::string(owner), error);
    if (error || (value.is_object() && value.contains("source")))
        return std::string(path);
    const auto suffix = path.substr(split);
    if (suffix == "/source/text" && !value.is_object())
        return std::string(owner);
    if (value.is_object()) {
        if (suffix == "/source/text" && value.contains("text"))
            return std::string(owner) + "/text";
        if (suffix == "/source/key" && value.contains("localized"))
            return std::string(owner) + "/localized";
        if (suffix == "/source/source" && value.contains("lua"))
            return std::string(owner) + "/lua";
        if (suffix.starts_with("/source/additionalDependencies") && value.contains("lua"))
            return std::string(owner) + std::string(suffix.substr(7));
    }
    return std::string(path);
}

namespace {

// Resolve stable array IDs against the sparse source, not the expanded
// semantic record. Walk by reference so large Dialogue subtrees are not copied.
std::string physical_pointer(const Json& source, std::string_view path)
{
    const Json* value = &source;
    std::string physical;
    for (std::size_t start = 0; start < path.size() && path[start] == '/';) {
        const auto end = path.find('/', start + 1);
        auto token = std::string(path.substr(start + 1, end - start - 1));
        if (value->is_array() && token.starts_with('@')) {
            const auto items = value->array_range();
            const auto found = std::find_if(items.begin(), items.end(), [&](const Json& item) {
                return item.is_object() && item.contains("id") && item.at("id").is_string() &&
                       item.at("id").as<std::string_view>() == std::string_view(token).substr(1);
            });
            if (found == items.end())
                break;
            token = std::to_string(std::distance(items.begin(), found));
        }
        if (token == "source" && !value->contains("source")) {
            const auto candidate = physical + std::string(path.substr(start));
            const auto mapped = physical_text_pointer(source, candidate);
            if (mapped != candidate)
                return mapped;
        }
        std::error_code error;
        const auto& child = jsoncons::jsonpointer::get(*value, "/" + token, error);
        if (error)
            break;
        value = &child;
        physical += "/" + token;
        if (end == std::string_view::npos)
            break;
        start = end;
    }
    return physical;
}
} // namespace

struct DiagnosticLocationIndex::Impl {
    DiagnosticLocationPolicy policy;
    bool accepted;
    Json value;
    std::map<std::string, DiagnosticCoordinates, std::less<>> locations;
    std::map<std::string, std::optional<DiagnosticCoordinates>, std::less<>> resolved;

    Impl(const YamlSourceResult& source, DiagnosticLocationPolicy policy)
        : policy(policy), accepted(source.accepted)
    {
        if (!accepted)
            return;
        value = Json::parse(source.source_json);
        for (const auto& location : source.locations)
            locations.try_emplace(location.path,
                                  DiagnosticCoordinates{location.line, location.column});
    }

    std::optional<DiagnosticCoordinates> locate(std::string_view local)
    {
        if (!accepted)
            return std::nullopt;
        // Preserve the saved CLI's direct physical-pointer lookup and root
        // fallback. Working diagnostics require a real authored field origin.
        auto nearest = policy == DiagnosticLocationPolicy::Working ||
                               local.find("/@") != std::string_view::npos
                           ? physical_pointer(value, local)
                           : physical_text_pointer(value, local);
        for (;;) {
            if (nearest.empty() && policy == DiagnosticLocationPolicy::Working)
                break;
            const auto found = locations.find(nearest);
            if (found != locations.end() && found->second.line)
                return found->second;
            if (nearest.empty())
                break;
            const auto slash = nearest.rfind('/');
            nearest = slash == std::string::npos ? "" : nearest.substr(0, slash);
        }
        return std::nullopt;
    }
};

DiagnosticLocationIndex::DiagnosticLocationIndex(const YamlSourceResult& source,
                                                 DiagnosticLocationPolicy policy)
    : impl_(std::make_unique<Impl>(source, policy))
{
}

DiagnosticLocationIndex::~DiagnosticLocationIndex() = default;

std::optional<DiagnosticCoordinates>
DiagnosticLocationIndex::resolve(std::string_view local_pointer)
{
    if (const auto found = impl_->resolved.find(local_pointer); found != impl_->resolved.end())
        return found->second;
    const auto result = impl_->locate(local_pointer);
    impl_->resolved.emplace(local_pointer, result);
    return result;
}

} // namespace noveltea::authoring
