#include "noveltea/core/data_asset_codec.hpp"

#include <jsoncons/json.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_set>

namespace noveltea::core {
namespace {

class DataDecoder final : public jsoncons::basic_json_visitor<char> {
public:
    std::optional<PersistableValue> result;
    std::string error = "Malformed JSON data Asset";

private:
    struct Frame {
        PersistableValue value;
        std::string key;
        std::unordered_set<std::string> keys;
    };
    std::vector<Frame> frames;
    std::size_t nodes = 0;

    [[nodiscard]] static JSONCONS_VISITOR_RETURN_TYPE return_status(const std::error_code& ec)
    {
#if !defined(JSONCONS_VISITOR_VOID_RETURN)
        return !ec;
#else
        (void)ec;
        return;
#endif
    }

    void fail(std::string message, std::error_code& ec)
    {
        error = std::move(message);
        ec = jsoncons::json_errc::invalid_value;
    }

    void start(PersistableValue::Value value, std::error_code& ec)
    {
        if (frames.size() >= 64) {
            fail("JSON data Asset exceeds 64 container levels", ec);
            return;
        }
        frames.push_back({PersistableValue{std::move(value)}, {}, {}});
    }

    void finish(std::error_code& ec)
    {
        auto value = std::move(frames.back().value);
        frames.pop_back();
        append(std::move(value), ec);
    }

    void append(PersistableValue value, std::error_code& ec)
    {
        if (++nodes > 100000) {
            fail("JSON data Asset exceeds 100000 values", ec);
            return;
        }
        if (frames.empty())
            result = std::move(value);
        else if (auto* array = std::get_if<PersistableValue::Array>(&frames.back().value.value))
            array->push_back(std::move(value));
        else
            std::get<PersistableValue::Object>(frames.back().value.value)
                .emplace_back(std::move(frames.back().key), std::move(value));
    }

    void visit_flush() final {}

    JSONCONS_VISITOR_RETURN_TYPE visit_begin_object(jsoncons::semantic_tag,
                                                    const jsoncons::ser_context&,
                                                    std::error_code& ec) final
    {
        start(PersistableValue::Object{}, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_end_object(const jsoncons::ser_context&,
                                                  std::error_code& ec) final
    {
        finish(ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_begin_array(jsoncons::semantic_tag,
                                                   const jsoncons::ser_context&,
                                                   std::error_code& ec) final
    {
        start(PersistableValue::Array{}, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_end_array(const jsoncons::ser_context&,
                                                 std::error_code& ec) final
    {
        finish(ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_key(const string_view_type& name,
                                           const jsoncons::ser_context&, std::error_code& ec) final
    {
        auto& frame = frames.back();
        std::string key(name.data(), name.size());
        if (!frame.keys.insert(key).second) {
            fail("JSON object contains a duplicate key", ec);
            return return_status(ec);
        }
        frame.key = std::move(key);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_null(jsoncons::semantic_tag, const jsoncons::ser_context&,
                                            std::error_code& ec) final
    {
        append(PersistableValue{std::monostate{}}, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_bool(bool value, jsoncons::semantic_tag,
                                            const jsoncons::ser_context&, std::error_code& ec) final
    {
        append(PersistableValue{value}, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_int64(std::int64_t value, jsoncons::semantic_tag,
                                             const jsoncons::ser_context&,
                                             std::error_code& ec) final
    {
        append(PersistableValue{value}, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_uint64(std::uint64_t value, jsoncons::semantic_tag,
                                              const jsoncons::ser_context&,
                                              std::error_code& ec) final
    {
        if (value > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            fail("JSON integer is outside the signed 64-bit range", ec);
            return return_status(ec);
        }
        append(PersistableValue{static_cast<std::int64_t>(value)}, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_double(double value, jsoncons::semantic_tag,
                                              const jsoncons::ser_context&,
                                              std::error_code& ec) final
    {
        if (!std::isfinite(value)) {
            fail("JSON number is non-finite or outside the signed 64-bit integer range", ec);
            return return_status(ec);
        }
        append(PersistableValue{value}, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_string(const string_view_type& value,
                                              jsoncons::semantic_tag tag,
                                              const jsoncons::ser_context&,
                                              std::error_code& ec) final
    {
        if (tag == jsoncons::semantic_tag::bigint || tag == jsoncons::semantic_tag::bigdec) {
            fail("JSON number is non-finite or outside the signed 64-bit integer range", ec);
            return return_status(ec);
        }
        append(PersistableValue{std::string(value.data(), value.size())}, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_byte_string(const jsoncons::byte_string_view&,
                                                   jsoncons::semantic_tag,
                                                   const jsoncons::ser_context&,
                                                   std::error_code& ec) final
    {
        fail("Binary JSON is not supported", ec);
        return return_status(ec);
    }
};

} // namespace

Result<PersistableValue, std::string> decode_data_asset(std::string_view source)
{
    using Result = core::Result<PersistableValue, std::string>;
    if (source.size() > 4 * 1024 * 1024)
        return Result::failure("JSON data Asset exceeds 4 MiB");

    jsoncons::json_options options;
    options.allow_comments(false).allow_trailing_comma(false).lossless_bignum(true);
    DataDecoder decoder;
    jsoncons::json_string_reader reader(source, decoder, options);
    std::error_code ec;
    reader.read(ec);
    if (ec || !decoder.result)
        return Result::failure(std::move(decoder.error));
    return Result::success(std::move(*decoder.result));
}

} // namespace noveltea::core
