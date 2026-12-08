#pragma once

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

namespace noveltea::cli {

struct NativeMessageProjection;
[[nodiscard]] nlohmann::json lower_compiled_localization(const nlohmann::json& project,
                                                         const NativeMessageProjection& messages);

class NativeCompileDiagnostic : public std::runtime_error {
public:
    NativeCompileDiagnostic(std::string path, std::string code, std::string message);
    const std::string path;
    const std::string code;
};

// Compiles a single already-admitted native Project generation. This does not
// read a warmed runtime artifact, mutate authoring data, or publish a cache.
// Callers must pin and recheck source authority around the compilation.
[[nodiscard]] nlohmann::json
compile_native_compiled_project(const nlohmann::json& project,
                                const nlohmann::json* source_revisions = nullptr);

} // namespace noveltea::cli
