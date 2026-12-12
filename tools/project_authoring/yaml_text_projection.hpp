#pragma once

#include <jsoncons/json.hpp>

#include <map>
#include <string>
#include <string_view>

namespace noveltea::authoring {
std::string physical_text_pointer(const jsoncons::ojson& source, std::string_view path);

const std::map<std::string, std::string>& record_contracts();

// Text indexing and editor mutations operate on normalized text inside otherwise
// sparse records. Never materialize unrelated defaults or change reference IDs.
void expand_yaml_text_fields(jsoncons::ojson& source, std::string_view family);
} // namespace noveltea::authoring
