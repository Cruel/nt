#pragma once

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

namespace noveltea::cli {

class NativeCompileDiagnostic : public std::runtime_error {
public:
    NativeCompileDiagnostic(std::string path, std::string code, std::string message);
    const std::string path;
};

// Compiles a single already-admitted native Project generation. This does not
// read a warmed runtime artifact, mutate authoring data, or publish a cache.
// Callers must pin and recheck source authority around the compilation.
[[nodiscard]] nlohmann::json compile_native_compiled_project(const nlohmann::json& project);

} // namespace noveltea::cli
