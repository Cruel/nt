#pragma once
#ifndef NOVELTEA_RUNTIME_SCRIPT_SOURCE_PORT_HPP
#define NOVELTEA_RUNTIME_SCRIPT_SOURCE_PORT_HPP

#include "noveltea/core/layout_contracts.hpp"
#include "noveltea/core/result.hpp"

#include <string>
#include <string_view>

namespace noveltea::runtime {

struct ScriptSourceError {
    std::string message;
    bool operator==(const ScriptSourceError&) const = default;
};

class ScriptSourcePort {
public:
    virtual ~ScriptSourcePort() = default;
    [[nodiscard]] virtual core::Result<std::string, ScriptSourceError>
    read_script_source(std::string_view logical_path) const = 0;
    [[nodiscard]] virtual core::Result<core::PersistableValue, std::string>
    read_data_asset(std::string_view logical_path) const = 0;
};

} // namespace noveltea::runtime

#endif // NOVELTEA_RUNTIME_SCRIPT_SOURCE_PORT_HPP
