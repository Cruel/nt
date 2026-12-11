#pragma once

#include "catalog_internal.hpp"

#include <algorithm>

namespace noveltea::narrative {
using EventLayers = std::map<std::string, std::size_t>;
inline EventLayers event_layers(const Json& coverage)
{
    EventLayers result;
    for (const auto& event : coverage["eventProgress"]) {
        const auto id = event.find("id");
        if (id != event.end())
            if (const auto* value = id->get_ptr<const Json::string_t*>())
                result.emplace(*value, chronology_layer(event));
    }
    return result;
}
inline std::size_t earliest_position(const EventLayers& layers, const Json& events)
{
    auto earliest = kUnplacedChronology;
    for (const auto& event : events)
        if (const auto it = layers.find(event.get_ref<const std::string&>()); it != layers.end())
            earliest = std::min(earliest, it->second);
    return earliest;
}

// Route accounting consumes canonical progression evidence, not a second interpreter.
Json route_metrics(const Catalog& catalog, const Json& coverage, const EventLayers& layers);
} // namespace noveltea::narrative
