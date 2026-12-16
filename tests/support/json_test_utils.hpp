#pragma once

#include <noveltea/core/json_access.hpp>

#include <string>
#include <string_view>

namespace noveltea::test_support {

inline jsoncons::json* json_object_by_id(jsoncons::json& values, std::string_view id)
{
    if (!values.is_array())
        return nullptr;
    for (auto& value : values.array_range()) {
        const auto* id_member = core::json_access::member(value, "id");
        if (id_member && id_member->is_string() && id_member->as_string_view() == id)
            return &value;
    }
    return nullptr;
}

} // namespace noveltea::test_support
