#pragma once

#include <stdexcept>

namespace noveltea::authoring {

// Internal cooperative cancellation; never published as an authoring finding.
struct WorkingValidationSuperseded : std::exception {};

struct WorkingValidationSourceConflict : std::runtime_error {
    using std::runtime_error::runtime_error;
    static constexpr const char* code = "editor.native-validation.source-conflict";
};

// The detached worker cannot establish whether an unavailable physical
// generation is actual drift; the native session must prove that first.
struct WorkingValidationSourceGenerationUnproved : std::runtime_error {
    using std::runtime_error::runtime_error;
    static constexpr const char* code = "editor.native-validation.source-generation-unproved";
};

} // namespace noveltea::authoring
