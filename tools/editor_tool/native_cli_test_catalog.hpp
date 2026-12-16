#pragma once

#include <jsoncons/json.hpp>
#include <map>
#include <optional>
#include <string>

namespace noveltea::cli {

// Project and diagnostic values must originate from one native-admitted Project
// source generation. This does not compile gameplay or publish cache files.
[[nodiscard]] jsoncons::json lower_test_catalog(const jsoncons::json& project,
                                                const jsoncons::json& source_diagnostics);

// Independent from compiled gameplay. The admitting owner supplies identities
// for normalized Test fragments and diagnostics from the same generation.
class RetainedTestCatalog {
public:
    using Identity = std::map<std::string, std::string>;
    const jsoncons::json& get(const jsoncons::json& project, const Identity& identity,
                              const jsoncons::json& source_diagnostics, bool& reused);

private:
    Identity identity_;
    jsoncons::json errors_;
    std::optional<jsoncons::json> catalog_;
};

} // namespace noveltea::cli
