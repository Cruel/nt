#include "noveltea/core/json_access.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <sstream>

using Json = jsoncons::json;
namespace json_access = noveltea::core::json_access;
using noveltea::core::json_access::get;
using noveltea::core::json_access::member;
using noveltea::core::json_access::require_member;
using noveltea::core::json_access::value_or;

TEST_CASE("checked JSON extraction accepts compatible scalar values")
{
    const Json value = Json::object(
        {{"string", "tea"}, {"boolean", true}, {"integer", -4}, {"unsigned", 7u}, {"float", 1.5}});

    CHECK(get<std::string>(*member(value, "string")) == "tea");
    CHECK(get<bool>(*member(value, "boolean")) == true);
    CHECK(get<int>(*member(value, "integer")) == -4);
    CHECK(get<std::uint64_t>(*member(value, "unsigned")) == 7);
    CHECK(get<double>(*member(value, "float")) == 1.5);
    CHECK(get<double>(*member(value, "integer")) == -4.0);
}

TEST_CASE("checked JSON extraction rejects mismatches and range errors")
{
    const Json value = Json::object({
        {"wrong", "7"},
        {"negative", -1},
        {"large", static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) + 1},
        {"fraction", 7.0},
        {"boolean", true},
    });

    CHECK_FALSE(get<int>(*member(value, "wrong")));
    CHECK_FALSE(get<std::uint32_t>(*member(value, "negative")));
    CHECK_FALSE(get<std::uint32_t>(*member(value, "large")));
    CHECK_FALSE(get<int>(*member(value, "fraction")));
    CHECK_FALSE(get<int>(*member(value, "boolean")));
    CHECK(value_or(value, "wrong", 9) == 9);
    CHECK(value_or(value, "missing", std::string("fallback")) == "fallback");
}

TEST_CASE("required JSON members preserve source and pointer diagnostics")
{
    const Json value = Json::object({{"count", "wrong"}});
    const auto result = require_member<int>(value, "count", "json.type", "count must be integer",
                                            "project.json", "/count");

    REQUIRE_FALSE(result);
    CHECK(result.error().code == "json.type");
    CHECK(result.error().source_path == "project.json");
    CHECK(result.error().json_pointer == "/count");
}

TEST_CASE("JSON wire encoders preserve the exact current binary64 spelling")
{
    // These finite values distinguish the current artifact encoding from
    // other shortest-roundtrip algorithms and formatting cutoffs.
    const std::pair<double, std::string_view> examples[] = {
        {-0.0, "-0.0"},
        {0.0, "0.0"},
        {1.0, "1.0"},
        {1e15, "1e+15"},
        {1e-4, "0.0001"},
        {1e-5, "1e-05"},
        {-1.5760782079192062e16, "-1.5760782079192062e+16"},
        {1.0721384026082306e117, "1.0721384026082306e+117"},
        {-1.9361471509657808e-48, "-1.9361471509657808e-48"},
        {std::numeric_limits<double>::denorm_min(), "5e-324"},
        {std::numeric_limits<double>::max(), "1.7976931348623157e+308"},
    };
    for (const auto& [number, expected] : examples) {
        CAPTURE(number, expected);
        CHECK(json_access::dump(Json(number)) == expected);
        CHECK(json_access::dump_pretty(Json(number)) == expected);
        std::string strict;
        REQUIRE(json_access::dump_strict(Json(number), strict));
        CHECK(strict == expected);
    }
}

TEST_CASE("JSON wire encoders preserve object order and nested scalar types")
{
    const auto ordered = json_access::parse_ordered(R"({"z":1.0,"a":[null,{"x":true}]})");
    REQUIRE(ordered);
    CHECK(json_access::dump(*ordered) == R"({"z":1.0,"a":[null,{"x":true}]})");
    const auto sorted = json_access::to_sorted(*ordered);
    CHECK(json_access::dump(sorted) == R"({"a":[null,{"x":true}],"z":1.0})");
    CHECK(json_access::dump(json_access::to_ordered(sorted)) ==
          R"({"a":[null,{"x":true}],"z":1.0})");
    CHECK(json_access::dump(Json::object({{"a", Json::array({1, 2})}})) == R"({"a":[1,2]})");
    CHECK(json_access::dump(Json::array({1, Json::null()})) == "[1,null]");
    const auto* a = member(sorted, "a");
    REQUIRE(a);
    REQUIRE(json_access::element(*a, 0));
    CHECK(json_access::element(*a, 0)->is_null());
    CHECK_FALSE(json_access::element(*a, 2));
}

TEST_CASE("JSON rejects malformed input and strict encoding rejects invalid scalars")
{
    for (const auto* malformed : {"", "{", "[1,]", "/* comment */1", "true false", "1e999"}) {
        CAPTURE(malformed);
        CHECK_FALSE(json_access::parse(malformed));
        CHECK_FALSE(json_access::parse_ordered(malformed));
        CHECK_FALSE(json_access::accept(malformed));
    }
    std::string output;
    CHECK_FALSE(json_access::dump_strict(Json(std::numeric_limits<double>::infinity()), output));
    CHECK(output.empty());
    CHECK_FALSE(json_access::dump_strict(Json(std::string(1, static_cast<char>(0xff))), output));
    CHECK(output.empty());
}

TEST_CASE("JSON wire control escapes retain their canonical byte spelling")
{
    const auto parsed = json_access::parse(R"({"\u001F":"\u000B\u007F\\u007Fé"})");
    REQUIRE(parsed);
    const std::string expected = R"({"\u001f":"\u000b)" + std::string(1, '\x7f') + R"(\\u007Fé"})";
    CHECK(json_access::dump(*parsed) == expected);
    std::string strict;
    REQUIRE(json_access::dump_strict(*parsed, strict));
    CHECK(strict == expected);
    const auto roundtrip = json_access::parse(strict);
    REQUIRE(roundtrip);
    CHECK(*roundtrip == *parsed);
}

TEST_CASE("ASCII JSON wire encoding preserves transport chunk boundaries")
{
    const auto value = json_access::parse_ordered(R"({"text":"\u007Fé😀","literal":"\\u007F"})");
    REQUIRE(value);
    const auto encoded = json_access::dump_ascii(*value);
    CHECK(encoded == R"({"text":"\u007f\u00e9\ud83d\ude00","literal":"\\u007F"})");
    CHECK(json_access::parse_ordered(encoded) == value);
}

TEST_CASE("JSON ingestion retains the pinned jsoncons duplicate and underflow policy")
{
    const auto sorted = json_access::parse(R"({"z":1,"a":{"x":2,"x":3},"z":4})");
    const auto ordered = json_access::parse_ordered(R"({"z":1,"a":{"x":2,"x":3},"z":4})");
    REQUIRE(sorted);
    REQUIRE(ordered);
    CHECK(json_access::dump(*sorted) == R"({"a":{"x":2},"z":1})");
    CHECK(json_access::dump(*ordered) == R"({"z":1,"a":{"x":2}})");
    CHECK(json_access::accept(R"({"a":1,"a":2})"));
    for (const auto* underflow : {"1e-999", "-1e-999"}) {
        CAPTURE(underflow);
        CHECK_FALSE(json_access::parse(underflow));
        CHECK_FALSE(json_access::parse_ordered(underflow));
        CHECK_FALSE(json_access::accept(underflow));
    }
}

TEST_CASE("Streaming JSON admission retains checked text admission semantics")
{
    const std::string document = R"({"z":1,"a":{"x":2,"x":3},"z":4})";
    std::istringstream sorted(document), ordered(document);
    CHECK(json_access::parse(sorted) == json_access::parse(document));
    CHECK(json_access::parse<jsoncons::ojson>(ordered) == json_access::parse_ordered(document));
    for (const auto* malformed :
         {"", "{", "[1,]", "/* comment */1", "true false", "1e999", "1e-999"}) {
        CAPTURE(malformed);
        std::istringstream stream(malformed);
        CHECK_FALSE(json_access::parse(stream));
    }
}

TEST_CASE("Const-reference object merge preserves inserted and overwritten fields")
{
    Json target = Json::object({{"operation", "render-status"}, {"width", 16}});
    const Json source =
        Json::object({{"operation", "render-frame"}, {"sourceRevision", "rev"}, {"width", 17}});
    target.merge_or_update(source);
    CHECK(json_access::dump(target) ==
          R"({"operation":"render-frame","sourceRevision":"rev","width":17})");
}
