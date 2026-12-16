#pragma once

#include <catch2/catch_tostring.hpp>
#include <noveltea/core/result.hpp>
#include <jsoncons/json.hpp>

namespace Catch {

// jsoncons' converting constructor makes unrelated ADL stream expressions
// appear valid to Catch2. Do not try to serialize an iterator or Result as JSON.
template<> struct StringMaker<jsoncons::json::array_iterator> {
    static std::string convert(const jsoncons::json::array_iterator&)
    {
        return "<JSON array iterator>";
    }
};
template<> struct StringMaker<jsoncons::json::const_array_iterator> {
    static std::string convert(const jsoncons::json::const_array_iterator&)
    {
        return "<JSON array iterator>";
    }
};
template<> struct StringMaker<jsoncons::json::object_iterator> {
    static std::string convert(const jsoncons::json::object_iterator&)
    {
        return "<JSON object iterator>";
    }
};
template<> struct StringMaker<jsoncons::json::const_object_iterator> {
    static std::string convert(const jsoncons::json::const_object_iterator&)
    {
        return "<JSON object iterator>";
    }
};
template<class E> struct StringMaker<noveltea::core::Result<jsoncons::json, E>> {
    static std::string convert(const noveltea::core::Result<jsoncons::json, E>& value)
    {
        return value.has_value() ? "successful JSON result" : "failed JSON result";
    }
};

} // namespace Catch
