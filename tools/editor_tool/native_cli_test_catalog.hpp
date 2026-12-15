#pragma once

#include <nlohmann/json.hpp>
#include <map>
#include <optional>
#include <string>

namespace noveltea::cli {

// Project and diagnostic values must originate from one native-admitted Project
// source generation. This does not compile gameplay or publish cache files.
[[nodiscard]] nlohmann::json lower_test_catalog(const nlohmann::json& project,
                                                const nlohmann::json& source_diagnostics);

// Independent from compiled gameplay. The admitting owner supplies identities
// for normalized Test fragments and diagnostics from the same generation.
class RetainedTestCatalog {
public:
    using Identity = std::map<std::string, std::string>;
    const nlohmann::json& get(const nlohmann::json& project, const Identity& identity,
                              const nlohmann::json& source_diagnostics, bool& reused);

private:
    Identity identity_;
    nlohmann::json errors_;
    std::optional<nlohmann::json> catalog_;
};

} // namespace noveltea::cli
