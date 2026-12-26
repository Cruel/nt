#pragma once
#ifndef NOVELTEA_CORE_COMPILED_PROJECT_CODEC_HPP
#define NOVELTEA_CORE_COMPILED_PROJECT_CODEC_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/result.hpp"

#include <jsoncons/json_fwd.hpp>

#include <string>
#include <string_view>

namespace noveltea::core {

class CompiledProject;
namespace compiled {
struct LocalizationCatalog;
struct Typography;
} // namespace compiled

// Strictly decodes and semantically links noveltea.compiled.project format version 1. The input
// JSON is a boundary value only and is never retained by the returned project.
[[nodiscard]] Result<CompiledProject, Diagnostics>
decode_compiled_project(const jsoncons::basic_json<char>& document, std::string source_path = {});

// Owns JSON parsing as well as strict schema decoding. Runtime/host callers should prefer this
// serialized-data seam so the JSON DOM remains an implementation detail of the content codec.
[[nodiscard]] Result<CompiledProject, Diagnostics>
decode_compiled_project_json(std::string_view text, std::string source_path = {});

// Decodes one package-local locale catalog using the exact compiled-project catalog grammar.
// Semantic compatibility with the resident source catalog is validated separately by the package
// localization boundary before the catalog is activated.
[[nodiscard]] Result<compiled::LocalizationCatalog, Diagnostics>
decode_localization_catalog_json(std::string_view text, std::string source_path = {});

// Decode the canonical typography fragment for tools that do not need to
// instantiate an entire runtime Project.
[[nodiscard]] Result<compiled::Typography, Diagnostics>
decode_compiled_typography(const jsoncons::basic_json<char>& document,
                           std::string source_path = {});

} // namespace noveltea::core

#endif // NOVELTEA_CORE_COMPILED_PROJECT_CODEC_HPP
