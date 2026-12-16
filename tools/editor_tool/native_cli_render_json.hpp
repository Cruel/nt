#pragma once

// Shared render IPC admission: independent of graphics and process supervision.
#include <jsoncons/json.hpp>
#include <jsoncons/json_filter.hpp>

#include <cmath>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace noveltea::cli::render_transport {
using Json = jsoncons::json;

// This security-sensitive transport rejects duplicate keys during decoding,
// unlike the general host DOM admission policy. Keep the codec standalone.
class UniqueObjectFilter final : public jsoncons::basic_json_filter<char> {
public:
    explicit UniqueObjectFilter(jsoncons::json_decoder<Json>& decoder)
        : jsoncons::basic_json_filter<char>(decoder)
    {
    }

private:
    std::vector<std::set<std::string>> objects_;

    static JSONCONS_VISITOR_RETURN_TYPE status(const std::error_code& ec)
    {
#if !defined(JSONCONS_VISITOR_VOID_RETURN)
        return !ec;
#else
        (void)ec;
        return;
#endif
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_begin_object(jsoncons::semantic_tag tag,
                                                    const jsoncons::ser_context& context,
                                                    std::error_code& ec) final
    {
        objects_.emplace_back();
        destination().begin_object(tag, context, ec);
        return status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_end_object(const jsoncons::ser_context& context,
                                                  std::error_code& ec) final
    {
        objects_.pop_back();
        destination().end_object(context, ec);
        return status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_key(const string_view_type& name,
                                           const jsoncons::ser_context& context,
                                           std::error_code& ec) final
    {
        if (!objects_.back().emplace(name.data(), name.size()).second)
            ec = jsoncons::json_errc::invalid_value;
        else
            destination().key(name, context, ec);
        return status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_double(double value, jsoncons::semantic_tag tag,
                                              const jsoncons::ser_context& context,
                                              std::error_code& ec) final
    {
        if (!std::isfinite(value))
            ec = jsoncons::json_errc::invalid_number;
        else
            destination().double_value(value, tag, context, ec);
        return status(ec);
    }
};

[[nodiscard]] inline std::optional<Json> decode_unique_object(std::string_view bytes)
{
    jsoncons::json_decoder<Json> decoder;
    UniqueObjectFilter filter(decoder);
    jsoncons::json_options options;
    options.allow_comments(false).allow_trailing_comma(false).lossless_bignum(false);
    jsoncons::json_string_reader reader(bytes, filter, options);
    std::error_code error;
    reader.read(error);
    if (error || !decoder.is_valid())
        return std::nullopt;
    auto result = decoder.get_result();
    if (!result.is_object())
        return std::nullopt;
    return result;
}

} // namespace noveltea::cli::render_transport
