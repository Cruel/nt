#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>

namespace noveltea::authoring {

struct YamlSourceResult;

struct DiagnosticCoordinates {
    std::size_t line;
    std::size_t column;
};

enum class DiagnosticLocationPolicy {
    Saved,
    Working
};

// One immutable physical YAML source per validation publication. Cache both
// successful and absent origins; callers own source-generation admission.
class DiagnosticLocationIndex {
public:
    DiagnosticLocationIndex(const YamlSourceResult& source, DiagnosticLocationPolicy policy);
    ~DiagnosticLocationIndex();

    std::optional<DiagnosticCoordinates> resolve(std::string_view local_pointer);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace noveltea::authoring
