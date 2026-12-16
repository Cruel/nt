#pragma once

#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace noveltea::cli {

// A single formatter for live and retained diagnostic envelopes. Build the
// output before writing so thousands of diagnostics do not individually flush
// the standard error stream for each field.
template<typename Json>
std::pair<std::string, std::string> human_diagnostic_output(const Json& envelope,
                                                            std::string_view message)
{
    std::ostringstream errors;
    for (const auto& item : envelope.at("diagnostics").array_range()) {
        errors << '[' << item.at("severity").template as<std::string>() << "] "
               << item.at("code").template as<std::string>() << ' '
               << item.at("path").template as<std::string>();
        if (item.contains("sourceUrl")) {
            errors << " (" << item.at("sourceUrl").template as<std::string>();
            if (item.contains("line")) {
                errors << ':' << item.at("line");
                if (item.contains("column"))
                    errors << ':' << item.at("column");
            }
            errors << ')';
        }
        errors << ": " << item.at("message").template as<std::string>() << '\n';
    }
    std::string output;
    if (!message.empty()) {
        if (envelope.at("success").template as<bool>()) {
            output = message;
            output.push_back('\n');
        } else
            errors << message << '\n';
    }
    return {std::move(output), std::move(errors).str()};
}

} // namespace noveltea::cli
