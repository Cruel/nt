#pragma once
#ifndef NOVELTEA_CORE_JSON_ACCESS_HPP
#define NOVELTEA_CORE_JSON_ACCESS_HPP

#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/result.hpp"

#include <jsoncons/json.hpp>

// Runtime-facing codecs must never instantiate the private, exception-enabled
// schema/YAML authoring variant or the default exception-enabled namespace.
#if defined(jsoncons) || !defined(JSONCONS_NO_EXCEPTIONS)
#error "NovelTea shared JSON codecs require the nonthrowing jsoncons configuration"
#endif

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

namespace noveltea::core::json_access {

namespace detail {

// The current wire uses Grisu2's inward-rounded decimal interval and the
// original fixed/scientific cutoffs. jsoncons's default Grisu3 writer can
// choose a different, equally round-trippable decimal, changing artifact hashes.
// Reuse the pinned jsoncons (Loitsch) binary64 primitives and power table.
[[nodiscard]] inline std::string wire_double(double input)
{
    using namespace jsoncons::detail;
    const double value = std::abs(input);
    std::string result;
    if (std::signbit(input))
        result.push_back('-');
    if (value == 0)
        return result + "0.0";

    const auto v = double2diy_fp(value);
    auto upper = normalize_boundary({v.f * 2 + 1, v.e - 1});
    const bool closer_lower = v.f == dp_hidden_bit && v.e > -1074;
    diy_fp_t lower = closer_lower ? diy_fp_t{v.f * 4 - 1, v.e - 2} : diy_fp_t{v.f * 2 - 1, v.e - 1};
    lower.f <<= lower.e - upper.e;
    lower.e = upper.e;
    auto center = normalize_diy_fp(v);

    // Choose the next power of ten from the eight-decade grid starting at -300.
    // This constrains the scaled binary exponent to [-60, -32].
    const int f = -61 - upper.e;
    const int k = (f * 78913) / (1 << 18) + static_cast<int>(f > 0);
    const int power = -300 + 8 * ((k + 307) / 8);
    const auto scale = cached_power(power);
    upper = multiply(upper, scale);
    lower = multiply(lower, scale);
    center = multiply(center, scale);

    // The one-ULP inset accounts for uncertainty in the rounded multiplication.
    const auto hi = upper.f - 1;
    const auto lo = lower.f + 1;
    auto width = hi - lo;
    auto distance = hi - center.f;
    const int shift = -upper.e;
    const std::uint64_t unit = std::uint64_t{1} << shift;
    auto whole = static_cast<std::uint32_t>(hi >> shift);
    auto fractional = hi & (unit - 1);
    char digits[32];
    int length = 0;
    int exponent = -power;
    const auto finish = [&](std::uint64_t remainder, std::uint64_t step) {
        // Select the nearest decimal within the safe interval.
        while (
            remainder < distance && width - remainder >= step &&
            (remainder + step < distance || distance - remainder > remainder + step - distance)) {
            --digits[length - 1];
            remainder += step;
        }
        jsoncons::prettify_string(digits, length, exponent, -4,
                                  std::numeric_limits<double>::digits10, result);
        return result;
    };

    std::uint32_t divisor = 1;
    while (whole / divisor >= 10) {
        divisor *= 10;
        ++exponent;
    }
    for (;;) {
        digits[length++] = static_cast<char>('0' + whole / divisor);
        whole %= divisor;
        const auto remainder = (std::uint64_t{whole} << shift) + fractional;
        if (remainder <= width)
            return finish(remainder, std::uint64_t{divisor} << shift);
        if (divisor == 1)
            break;
        divisor /= 10;
        --exponent;
    }
    for (;;) {
        fractional *= 10;
        digits[length++] = static_cast<char>('0' + (fractional >> shift));
        fractional &= unit - 1;
        width *= 10;
        distance *= 10;
        --exponent;
        if (fractional <= width)
            return finish(fractional, unit);
    }
}

class StrictFiniteVisitor final : public jsoncons::basic_json_visitor<char> {
public:
    explicit StrictFiniteVisitor(jsoncons::basic_json_visitor<char>& downstream) noexcept
        : m_downstream(downstream)
    {
    }

private:
    jsoncons::basic_json_visitor<char>& m_downstream;

    [[nodiscard]] static JSONCONS_VISITOR_RETURN_TYPE return_status(const std::error_code& ec)
    {
#if !defined(JSONCONS_VISITOR_VOID_RETURN)
        return !ec;
#else
        (void)ec;
        return;
#endif
    }

    void visit_flush() final { m_downstream.flush(); }

    JSONCONS_VISITOR_RETURN_TYPE visit_begin_object(jsoncons::semantic_tag tag,
                                                    const jsoncons::ser_context& context,
                                                    std::error_code& ec) final
    {
        m_downstream.begin_object(tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_end_object(const jsoncons::ser_context& context,
                                                  std::error_code& ec) final
    {
        m_downstream.end_object(context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_begin_array(jsoncons::semantic_tag tag,
                                                   const jsoncons::ser_context& context,
                                                   std::error_code& ec) final
    {
        m_downstream.begin_array(tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_end_array(const jsoncons::ser_context& context,
                                                 std::error_code& ec) final
    {
        m_downstream.end_array(context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_key(const string_view_type& name,
                                           const jsoncons::ser_context& context,
                                           std::error_code& ec) final
    {
        m_downstream.key(name, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_null(jsoncons::semantic_tag tag,
                                            const jsoncons::ser_context& context,
                                            std::error_code& ec) final
    {
        m_downstream.null_value(tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_bool(bool value, jsoncons::semantic_tag tag,
                                            const jsoncons::ser_context& context,
                                            std::error_code& ec) final
    {
        m_downstream.bool_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_string(const string_view_type& value,
                                              jsoncons::semantic_tag tag,
                                              const jsoncons::ser_context& context,
                                              std::error_code& ec) final
    {
        m_downstream.string_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_byte_string(const jsoncons::byte_string_view& value,
                                                   jsoncons::semantic_tag tag,
                                                   const jsoncons::ser_context& context,
                                                   std::error_code& ec) final
    {
        m_downstream.byte_string_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_uint64(std::uint64_t value, jsoncons::semantic_tag tag,
                                              const jsoncons::ser_context& context,
                                              std::error_code& ec) final
    {
        m_downstream.uint64_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_int64(std::int64_t value, jsoncons::semantic_tag tag,
                                             const jsoncons::ser_context& context,
                                             std::error_code& ec) final
    {
        m_downstream.int64_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_double(double value, jsoncons::semantic_tag tag,
                                              const jsoncons::ser_context& context,
                                              std::error_code& ec) final
    {
        if (!std::isfinite(value)) {
            ec = jsoncons::json_errc::invalid_number;
            return return_status(ec);
        }
        m_downstream.double_value(value, tag, context, ec);
        return return_status(ec);
    }
};

class WireEncoderVisitor final : public jsoncons::basic_json_visitor<char> {
public:
    explicit WireEncoderVisitor(jsoncons::basic_json_visitor<char>& downstream,
                                bool require_finite = true) noexcept
        : m_downstream(downstream), m_require_finite(require_finite)
    {
    }

private:
    jsoncons::basic_json_visitor<char>& m_downstream;
    bool m_require_finite;

    [[nodiscard]] static JSONCONS_VISITOR_RETURN_TYPE return_status(const std::error_code& ec)
    {
#if !defined(JSONCONS_VISITOR_VOID_RETURN)
        return !ec;
#else
        (void)ec;
        return;
#endif
    }

    [[nodiscard]] static bool validate_utf8(std::string_view text, std::error_code& ec) noexcept
    {
        const auto result = jsoncons::unicode_traits::validate(text.data(), text.size());
        if (result.ec != jsoncons::unicode_traits::unicode_errc()) {
            ec = jsoncons::json_errc::illegal_unicode_character;
            return false;
        }
        return true;
    }

    void visit_flush() final { m_downstream.flush(); }

    JSONCONS_VISITOR_RETURN_TYPE visit_begin_object(jsoncons::semantic_tag tag,
                                                    const jsoncons::ser_context& context,
                                                    std::error_code& ec) final
    {
        m_downstream.begin_object(tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_end_object(const jsoncons::ser_context& context,
                                                  std::error_code& ec) final
    {
        m_downstream.end_object(context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_begin_array(jsoncons::semantic_tag tag,
                                                   const jsoncons::ser_context& context,
                                                   std::error_code& ec) final
    {
        m_downstream.begin_array(tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_end_array(const jsoncons::ser_context& context,
                                                 std::error_code& ec) final
    {
        m_downstream.end_array(context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_key(const string_view_type& name,
                                           const jsoncons::ser_context& context,
                                           std::error_code& ec) final
    {
        if (!validate_utf8(std::string_view(name.data(), name.size()), ec))
            return return_status(ec);
        m_downstream.key(name, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_null(jsoncons::semantic_tag tag,
                                            const jsoncons::ser_context& context,
                                            std::error_code& ec) final
    {
        m_downstream.null_value(tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_bool(bool value, jsoncons::semantic_tag tag,
                                            const jsoncons::ser_context& context,
                                            std::error_code& ec) final
    {
        m_downstream.bool_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_string(const string_view_type& value,
                                              jsoncons::semantic_tag tag,
                                              const jsoncons::ser_context& context,
                                              std::error_code& ec) final
    {
        if (!validate_utf8(std::string_view(value.data(), value.size()), ec))
            return return_status(ec);
        m_downstream.string_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_byte_string(const jsoncons::byte_string_view& value,
                                                   jsoncons::semantic_tag tag,
                                                   const jsoncons::ser_context& context,
                                                   std::error_code& ec) final
    {
        m_downstream.byte_string_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_uint64(std::uint64_t value, jsoncons::semantic_tag tag,
                                              const jsoncons::ser_context& context,
                                              std::error_code& ec) final
    {
        m_downstream.uint64_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_int64(std::int64_t value, jsoncons::semantic_tag tag,
                                             const jsoncons::ser_context& context,
                                             std::error_code& ec) final
    {
        m_downstream.int64_value(value, tag, context, ec);
        return return_status(ec);
    }

    JSONCONS_VISITOR_RETURN_TYPE visit_double(double value, jsoncons::semantic_tag tag,
                                              const jsoncons::ser_context& context,
                                              std::error_code& ec) final
    {
        if (!std::isfinite(value)) {
            if (m_require_finite)
                ec = jsoncons::json_errc::invalid_number;
            else
                m_downstream.double_value(value, tag, context, ec);
        } else {
            const auto number = wire_double(value);
            m_downstream.string_value(number, jsoncons::semantic_tag::bigdec, context, ec);
        }
        return return_status(ec);
    }
};

template<class Json>
[[nodiscard]] inline std::optional<Json> parse_impl(std::string_view text, std::string* error)
{
    jsoncons::json_options options;
    options.allow_comments(false).allow_trailing_comma(false).lossless_bignum(false);
    jsoncons::json_decoder<Json> decoder;
    StrictFiniteVisitor filter(decoder);
    jsoncons::json_string_reader reader(text, filter, options);
    std::error_code ec;
    reader.read(ec);
    if (ec || !decoder.is_valid()) {
        if (error) {
            *error = ec ? ec.message() : "Invalid JSON document.";
        }
        return std::nullopt;
    }
    return decoder.get_result();
}

template<class T> struct canonical_json_type {
    using type = std::decay_t<T>;
};

template<class KeyT, class Json, template<class, class> class SequenceContainer>
struct canonical_json_type<jsoncons::sorted_json_object<KeyT, Json, SequenceContainer>> {
    using type = Json;
};

template<class KeyT, class Json, template<class, class> class SequenceContainer>
struct canonical_json_type<jsoncons::ordered_json_object<KeyT, Json, SequenceContainer>> {
    using type = Json;
};

template<class Json, template<class, class> class SequenceContainer>
struct canonical_json_type<jsoncons::json_array<Json, SequenceContainer>> {
    using type = Json;
};

template<class T> using canonical_json_t = typename canonical_json_type<std::decay_t<T>>::type;

// The wire emits lowercase control escapes and leaves DEL (U+007F) literal.
// jsoncons escapes DEL and uses uppercase hex. Normalize only actual escapes,
// never a backslash-u sequence which is itself part of the string value.
inline void normalize_wire_escapes(std::string& output, bool ascii_only = false)
{
    if (output.find("\\u") == std::string::npos)
        return;
    std::size_t write = 0;
    for (std::size_t read = 0; read < output.size();) {
        if (output[read] == '\\' && read + 1 < output.size()) {
            if (output[read + 1] == 'u' && read + 5 < output.size()) {
                auto digits = std::string_view(output).substr(read + 2, 4);
                if (!ascii_only && (digits == "007F" || digits == "007f")) {
                    output[write++] = '\x7f';
                } else {
                    output[write++] = '\\';
                    output[write++] = 'u';
                    for (char digit : digits)
                        output[write++] = digit >= 'A' && digit <= 'F'
                                              ? static_cast<char>(digit - 'A' + 'a')
                                              : digit;
                }
                read += 6;
            } else {
                output[write++] = output[read++];
                output[write++] = output[read++];
            }
        } else {
            output[write++] = output[read++];
        }
    }
    output.resize(write);
}

template<class Json>
[[nodiscard]] inline std::string dump_impl(const Json& value, bool ascii_only = false)
{
    std::string output;
    jsoncons::json_options options;
    options.escape_all_non_ascii(ascii_only);
    jsoncons::compact_json_string_encoder encoder{jsoncons::string_sink<std::string>(output),
                                                  options};
    WireEncoderVisitor filter(encoder, false);
    std::error_code ec;
    value.dump(filter, ec);
    if (ec)
        output.clear();
    else
        normalize_wire_escapes(output, ascii_only);
    return output;
}

template<class Json>
[[nodiscard]] inline bool dump_strict_impl(const Json& value, std::string& output,
                                           std::string* error)
{
    output.clear();
    jsoncons::compact_json_string_encoder encoder{jsoncons::string_sink<std::string>(output)};
    WireEncoderVisitor filter(encoder);
    std::error_code ec;
    value.dump(filter, ec);
    if (ec) {
        output.clear();
        if (error)
            *error = ec.message();
        return false;
    }
    normalize_wire_escapes(output);
    return true;
}

template<class Json>
[[nodiscard]] inline std::string dump_pretty_impl(const Json& value,
                                                  const jsoncons::json_options& options)
{
    std::string output;
    jsoncons::json_string_encoder encoder{jsoncons::string_sink<std::string>(output), options};
    WireEncoderVisitor filter(encoder, false);
    std::error_code ec;
    value.dump(filter, ec);
    if (ec)
        output.clear();
    else
        normalize_wire_escapes(output);
    return output;
}

} // namespace detail

[[nodiscard]] inline jsoncons::json_options strict_decode_options()
{
    jsoncons::json_options options;
    options.allow_comments(false).allow_trailing_comma(false).lossless_bignum(false);
    return options;
}

[[nodiscard]] inline jsoncons::json_options pretty_encode_options(int indent = 2)
{
    const auto clamped = indent < 0 ? 0 : (indent > 255 ? 255 : indent);
    jsoncons::json_options options;
    options.indent_size(static_cast<std::uint8_t>(clamped))
        .spaces_around_colon(jsoncons::spaces_option::space_after)
        .spaces_around_comma(jsoncons::spaces_option::no_spaces)
        .root_line_splits(jsoncons::line_split_kind::multi_line)
        .object_object_line_splits(jsoncons::line_split_kind::multi_line)
        .array_object_line_splits(jsoncons::line_split_kind::multi_line)
        .object_array_line_splits(jsoncons::line_split_kind::multi_line)
        .array_array_line_splits(jsoncons::line_split_kind::multi_line)
        .pad_inside_object_braces(false)
        .pad_inside_array_brackets(false);
    return options;
}

template<class Json = jsoncons::json>
[[nodiscard]] inline std::optional<Json> parse(std::string_view text, std::string* error = nullptr)
{
    return detail::parse_impl<Json>(text, error);
}

template<class Json = jsoncons::json>
[[nodiscard]] inline std::optional<Json> parse(std::istream& stream, std::string* error = nullptr)
{
    jsoncons::json_decoder<Json> decoder;
    detail::StrictFiniteVisitor filter(decoder);
    jsoncons::json_stream_reader reader(stream, filter, strict_decode_options());
    std::error_code ec;
    reader.read(ec);
    if (ec || !decoder.is_valid() || stream.bad()) {
        if (error)
            *error = ec ? ec.message() : "Invalid JSON document.";
        return std::nullopt;
    }
    return decoder.get_result();
}

[[nodiscard]] inline std::optional<jsoncons::ojson> parse_ordered(std::string_view text,
                                                                  std::string* error = nullptr)
{
    return detail::parse_impl<jsoncons::ojson>(text, error);
}

[[nodiscard]] inline bool accept(std::string_view text)
{
    jsoncons::default_json_visitor sink;
    detail::StrictFiniteVisitor filter(sink);
    jsoncons::json_string_reader reader(text, filter, strict_decode_options());
    std::error_code ec;
    reader.read(ec);
    return !ec;
}

template<class Value> [[nodiscard]] inline std::string dump(Value&& value)
{
    using Canonical = detail::canonical_json_t<Value>;
    static_assert(std::is_same_v<Canonical, jsoncons::json> ||
                      std::is_same_v<Canonical, jsoncons::ojson>,
                  "Expected a jsoncons JSON value.");
    if constexpr (std::is_same_v<std::decay_t<Value>, Canonical>)
        return detail::dump_impl(value);
    else
        return detail::dump_impl(Canonical(std::forward<Value>(value)));
}

// Snapshot transport chunks are byte-bounded. Escape Unicode before slicing
// so that no chunk contains a partial UTF-8 code point.
template<class Json> [[nodiscard]] inline std::string dump_ascii(const Json& value)
{
    static_assert(std::is_same_v<Json, jsoncons::json> || std::is_same_v<Json, jsoncons::ojson>);
    return detail::dump_impl(value, true);
}

template<class Value>
[[nodiscard]] inline bool dump_strict(Value&& value, std::string& output,
                                      std::string* error = nullptr)
{
    using Canonical = detail::canonical_json_t<Value>;
    static_assert(std::is_same_v<Canonical, jsoncons::json> ||
                      std::is_same_v<Canonical, jsoncons::ojson>,
                  "Expected a jsoncons JSON value.");
    if constexpr (std::is_same_v<std::decay_t<Value>, Canonical>)
        return detail::dump_strict_impl(value, output, error);
    else
        return detail::dump_strict_impl(Canonical(std::forward<Value>(value)), output, error);
}

template<class Value> [[nodiscard]] inline std::string dump_pretty(Value&& value, int indent = 2)
{
    using Canonical = detail::canonical_json_t<Value>;
    static_assert(std::is_same_v<Canonical, jsoncons::json> ||
                      std::is_same_v<Canonical, jsoncons::ojson>,
                  "Expected a jsoncons JSON value.");
    if (indent < 0)
        return dump(std::forward<Value>(value));
    if constexpr (std::is_same_v<std::decay_t<Value>, Canonical>)
        return detail::dump_pretty_impl(value, pretty_encode_options(indent));
    else
        return detail::dump_pretty_impl(Canonical(std::forward<Value>(value)),
                                        pretty_encode_options(indent));
}

[[nodiscard]] inline jsoncons::json to_sorted(const jsoncons::ojson& value)
{
    jsoncons::json_decoder<jsoncons::json> decoder;
    std::error_code ec;
    value.dump(decoder, ec);
    if (ec || !decoder.is_valid())
        return jsoncons::json::null();
    return decoder.get_result();
}

[[nodiscard]] inline jsoncons::ojson to_ordered(const jsoncons::json& value)
{
    jsoncons::json_decoder<jsoncons::ojson> decoder;
    std::error_code ec;
    value.dump(decoder, ec);
    if (ec || !decoder.is_valid())
        return jsoncons::ojson::null();
    return decoder.get_result();
}

template<class Json>
[[nodiscard]] inline const Json* member(const Json& object, std::string_view key) noexcept
{
    if (!object.is_object())
        return nullptr;
    const auto iterator = object.find(key);
    return iterator == object.object_range().end() ? nullptr : &iterator->value();
}

template<class Json> [[nodiscard]] inline Json* member(Json& object, std::string_view key) noexcept
{
    if (!object.is_object())
        return nullptr;
    const auto iterator = object.find(key);
    return iterator == object.object_range().end() ? nullptr : &iterator->value();
}

template<class Json>
[[nodiscard]] inline const Json* element(const Json& array, std::size_t index) noexcept
{
    if (!array.is_array() || index >= array.size())
        return nullptr;
    return &*(array.array_range().begin() + static_cast<std::ptrdiff_t>(index));
}

template<class Json> [[nodiscard]] inline Json* element(Json& array, std::size_t index) noexcept
{
    if (!array.is_array() || index >= array.size())
        return nullptr;
    return &*(array.array_range().begin() + static_cast<std::ptrdiff_t>(index));
}

template<class T, class Json> [[nodiscard]] std::optional<T> get(const Json& value) noexcept
{
    using Value = std::remove_cv_t<std::remove_reference_t<T>>;

    if constexpr (std::is_same_v<Value, Json>) {
        return std::optional<Value>(value);
    } else if constexpr (std::is_same_v<Value, jsoncons::json> &&
                         std::is_same_v<Json, jsoncons::ojson>) {
        return to_sorted(value);
    } else if constexpr (std::is_same_v<Value, jsoncons::ojson> &&
                         std::is_same_v<Json, jsoncons::json>) {
        return to_ordered(value);
    } else if constexpr (std::is_same_v<Value, std::string>) {
        if (value.is_string() && value.tag() != jsoncons::semantic_tag::bigint &&
            value.tag() != jsoncons::semantic_tag::bigdec) {
            if (const auto result = value.try_as_string_view())
                return std::string(result->data(), result->size());
        }
    } else if constexpr (std::is_same_v<Value, std::string_view>) {
        if (value.is_string() && value.tag() != jsoncons::semantic_tag::bigint &&
            value.tag() != jsoncons::semantic_tag::bigdec) {
            if (const auto result = value.try_as_string_view())
                return std::string_view(result->data(), result->size());
        }
    } else if constexpr (std::is_same_v<Value, bool>) {
        if (value.is_bool())
            return value.as_bool();
    } else if constexpr (std::is_integral_v<Value> && std::is_signed_v<Value> &&
                         !std::is_same_v<Value, bool>) {
        if (value.is_int64()) {
            if (const auto result = value.template try_as_integer<std::int64_t>()) {
                if (*result >= static_cast<std::int64_t>(std::numeric_limits<Value>::min()) &&
                    *result <= static_cast<std::int64_t>(std::numeric_limits<Value>::max())) {
                    return static_cast<Value>(*result);
                }
            }
        }
        if (value.is_uint64()) {
            if (const auto result = value.template try_as_integer<std::uint64_t>()) {
                if (*result <= static_cast<std::uint64_t>(std::numeric_limits<Value>::max()))
                    return static_cast<Value>(*result);
            }
        }
    } else if constexpr (std::is_integral_v<Value> && std::is_unsigned_v<Value>) {
        if (value.is_uint64()) {
            if (const auto result = value.template try_as_integer<std::uint64_t>()) {
                if (*result <= static_cast<std::uint64_t>(std::numeric_limits<Value>::max()))
                    return static_cast<Value>(*result);
            }
        }
        if (value.is_int64()) {
            if (const auto result = value.template try_as_integer<std::int64_t>()) {
                if (*result >= 0 &&
                    static_cast<std::uint64_t>(*result) <=
                        static_cast<std::uint64_t>(std::numeric_limits<Value>::max())) {
                    return static_cast<Value>(*result);
                }
            }
        }
    } else if constexpr (std::is_floating_point_v<Value>) {
        if (value.is_double()) {
            if (const auto result = value.try_as_double())
                return static_cast<Value>(*result);
        } else if (value.is_int64()) {
            if (const auto result = value.template try_as_integer<std::int64_t>())
                return static_cast<Value>(*result);
        } else if (value.is_uint64()) {
            if (const auto result = value.template try_as_integer<std::uint64_t>())
                return static_cast<Value>(*result);
        }
    } else {
        static_assert(!sizeof(Value), "json_access::get does not support this type");
    }

    return std::nullopt;
}

template<class T, class Json> [[nodiscard]] T get_or(const Json& value, T fallback) noexcept
{
    auto result = get<T>(value);
    return result ? std::move(*result) : std::move(fallback);
}

template<class T, class Json>
[[nodiscard]] std::optional<T> member_as(const Json& object, std::string_view key) noexcept
{
    const auto* value = member(object, key);
    return value ? get<T>(*value) : std::nullopt;
}

template<class T, class Json>
[[nodiscard]] T value_or(const Json& object, std::string_view key, T fallback) noexcept
{
    auto result = member_as<T>(object, key);
    return result ? std::move(*result) : std::move(fallback);
}

template<class T, class Json>
[[nodiscard]] DiagnosticResult<T> require(const Json& value, std::string code, std::string message,
                                          std::string source_path = {},
                                          std::string json_pointer = {})
{
    if (auto result = get<T>(value))
        return DiagnosticResult<T>::success(std::move(*result));
    return DiagnosticResult<T>::failure(Diagnostic{std::move(code),
                                                   std::move(message),
                                                   ErrorSeverity::Error,
                                                   std::move(source_path),
                                                   std::move(json_pointer),
                                                   {}});
}

template<class T, class Json>
[[nodiscard]] DiagnosticResult<T>
require_member(const Json& object, std::string_view key, std::string code, std::string message,
               std::string source_path = {}, std::string json_pointer = {})
{
    const auto* value = member(object, key);
    if (!value) {
        return DiagnosticResult<T>::failure(Diagnostic{std::move(code),
                                                       std::move(message),
                                                       ErrorSeverity::Error,
                                                       std::move(source_path),
                                                       std::move(json_pointer),
                                                       {}});
    }
    return require<T>(*value, std::move(code), std::move(message), std::move(source_path),
                      std::move(json_pointer));
}

} // namespace noveltea::core::json_access

#endif // NOVELTEA_CORE_JSON_ACCESS_HPP
