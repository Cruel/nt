#include "diagnostic_location_index.hpp"
#include "yaml_codec.hpp"

#include <jsoncons/json.hpp>
#include <jsoncons_ext/jsonpointer/jsonpointer.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <system_error>

namespace noveltea::authoring {
namespace {
using Json = jsoncons::ojson;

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
                           : std::string(local);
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
