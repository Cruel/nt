#include "noveltea/core/json_access.hpp"

#if defined(jsoncons) || !defined(JSONCONS_NO_EXCEPTIONS)
#error "Runtime probe must use the public nonthrowing namespace"
#endif

bool noveltea_jsoncons_runtime_mode_probe()
{
    namespace access = noveltea::core::json_access;
    const auto valid = access::parse(R"({"value":"text"})");
    if (!valid || access::member_as<std::string>(*valid, "value") != "text")
        return false;
    // Instantiate the exact conversion function whose conflicting weak
    // definitions triggered this issue, without calling it on invalid input.
    if (jsoncons::json("text").as_string_view() != "text")
        return false;
    if (access::parse("{") || access::get<std::string>(jsoncons::json(42)))
        return false;
    return true;
}
