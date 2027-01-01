#include "source_analysis.hpp"
#include "validation_work_instrumentation.hpp"

#include "source_authority.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <locale>
#include <sstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace noveltea::authoring {
namespace {
struct Token {
    enum class Kind {
        Identifier,
        String,
        Punctuation
    } kind;
    std::string text;
    std::size_t begin;
    std::size_t end;
};

std::pair<std::size_t, std::size_t> location(std::string_view source, std::size_t offset)
{
    std::size_t line = 1, column = 1;
    for (std::size_t i = 0; i < offset && i < source.size(); ++i) {
        if (source[i] == '\r') {
            if (i + 1 < offset && source[i + 1] == '\n')
                ++i;
            ++line;
            column = 1;
        } else if (source[i] == '\n') {
            ++line;
            column = 1;
        } else {
            const auto byte = static_cast<unsigned char>(source[i]);
            // TypeScript source coordinates are UTF-16 code units, not UTF-8
            // bytes: a supplementary-plane scalar occupies two columns.
            if (byte < 0x80 || byte >= 0xc0)
                column += byte >= 0xf0 && byte < 0xf8 ? 2 : 1;
        }
    }
    return {line, column};
}

std::size_t utf16_offset(std::string_view source)
{
    std::size_t count = 0;
    for (const char c : source) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x80 || byte >= 0xc0)
            count += byte >= 0xf0 && byte < 0xf8 ? 2 : 1;
    }
    return count;
}

bool identifier_start(char value)
{
    return std::isalpha(static_cast<unsigned char>(value)) || value == '_';
}

bool identifier_part(char value)
{
    return std::isalnum(static_cast<unsigned char>(value)) || value == '_';
}

void diagnostic(SourceAnalysis& output, std::string code, std::string message, std::string severity,
                std::size_t line, std::size_t column)
{
    Diagnostic entry{"", std::move(code), std::move(message), std::move(severity)};
    entry.source_path = output.source_path;
    entry.line = line;
    entry.column = column;
    output.diagnostics.push_back(std::move(entry));
}

std::optional<std::pair<std::size_t, std::size_t>> long_bracket(std::string_view text,
                                                                std::size_t at)
{
    if (at >= text.size() || text[at] != '[')
        return std::nullopt;
    auto cursor = at + 1;
    while (cursor < text.size() && text[cursor] == '=')
        ++cursor;
    if (cursor >= text.size() || text[cursor] != '[')
        return std::nullopt;
    return {{cursor + 1, cursor - at - 1}};
}

void append_utf8(std::string& result, unsigned int codepoint)
{
    if (codepoint <= 0x7f)
        result += static_cast<char>(codepoint);
    else if (codepoint <= 0x7ff) {
        result += static_cast<char>(0xc0 | (codepoint >> 6));
        result += static_cast<char>(0x80 | (codepoint & 0x3f));
    } else if (codepoint <= 0xffff) {
        result += static_cast<char>(0xe0 | (codepoint >> 12));
        result += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
        result += static_cast<char>(0x80 | (codepoint & 0x3f));
    } else {
        result += static_cast<char>(0xf0 | (codepoint >> 18));
        result += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f));
        result += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
        result += static_cast<char>(0x80 | (codepoint & 0x3f));
    }
}

std::string decode_quote(std::string_view source, bool& complete)
{
    std::string decoded;
    if (source.size() < 2)
        return decoded;
    for (std::size_t i = 1; i + 1 < source.size(); ++i) {
        if (source[i] != '\\') {
            decoded += source[i];
            continue;
        }
        if (++i + 1 >= source.size()) {
            complete = false;
            break;
        }
        switch (source[i]) {
        case 'a':
            decoded += '\a';
            break;
        case 'b':
            decoded += '\b';
            break;
        case 'f':
            decoded += '\f';
            break;
        case 'n':
            decoded += '\n';
            break;
        case 'r':
            decoded += '\r';
            break;
        case 't':
            decoded += '\t';
            break;
        case 'v':
            decoded += '\v';
            break;
        case '\n':
            decoded += '\n';
            break;
        case '\r':
            if (i + 2 < source.size() && source[i + 1] == '\n')
                ++i;
            decoded += '\n';
            break;
        case 'z':
            while (i + 2 < source.size() && std::isspace(static_cast<unsigned char>(source[i + 1])))
                ++i;
            break;
        case 'x': {
            if (i + 3 >= source.size() ||
                !std::isxdigit(static_cast<unsigned char>(source[i + 1])) ||
                !std::isxdigit(static_cast<unsigned char>(source[i + 2]))) {
                complete = false;
                decoded += 'x';
                break;
            }
            const auto digit = [](char ch) {
                return static_cast<unsigned int>(
                    ch <= '9' ? ch - '0' : (ch <= 'F' ? ch - 'A' + 10 : ch - 'a' + 10));
            };
            append_utf8(decoded, (digit(source[i + 1]) << 4) | digit(source[i + 2]));
            i += 2;
            break;
        }
        case 'u': {
            if (i + 2 >= source.size() || source[i + 1] != '{') {
                complete = false;
                decoded += 'u';
                break;
            }
            const auto end = source.find('}', i + 2);
            if (end == std::string_view::npos || end == i + 2) {
                complete = false;
                decoded += 'u';
                break;
            }
            unsigned int value = 0;
            bool valid = true;
            for (auto at = i + 2; at < end; ++at) {
                const auto ch = static_cast<unsigned char>(source[at]);
                if (!std::isxdigit(ch) || value > 0x10ffffu / 16u) {
                    valid = false;
                    break;
                }
                value = value * 16 + (ch <= '9'   ? ch - '0'
                                      : ch <= 'F' ? ch - 'A' + 10
                                                  : ch - 'a' + 10);
            }
            if (!valid || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
                complete = false;
            else
                append_utf8(decoded, value);
            i = end;
            break;
        }
        default:
            if (std::isdigit(static_cast<unsigned char>(source[i]))) {
                unsigned int value = static_cast<unsigned int>(source[i] - '0');
                for (int digits = 1; digits < 3 && i + 2 < source.size() &&
                                     std::isdigit(static_cast<unsigned char>(source[i + 1]));
                     ++digits) {
                    value = value * 10 + static_cast<unsigned int>(source[++i] - '0');
                }
                if (value > 255)
                    complete = false;
                else
                    append_utf8(decoded, value);
            } else if (source[i] == '\\' || source[i] == '\'' || source[i] == '"')
                decoded += source[i];
            else {
                complete = false;
                decoded += source[i];
            }
            break;
        }
    }
    return decoded;
}

std::vector<Token> lua_tokens(std::string_view source, SourceAnalysis& output,
                              std::size_t base_line, std::size_t base_column)
{
    std::vector<Token> tokens;
    bool complete = true;
    for (std::size_t i = 0; i < source.size();) {
        if (source.substr(i, 2) == "--") {
            auto start = i + 2;
            if (const auto bracket = long_bracket(source, start)) {
                const auto marker = "]" + std::string(bracket->second, '=') + "]";
                const auto end = source.find(marker, bracket->first);
                if (end == std::string_view::npos) {
                    complete = false;
                    break;
                }
                i = end + marker.size();
            } else {
                i = source.find_first_of("\r\n", start);
                if (i == std::string_view::npos)
                    break;
            }
            continue;
        }
        const auto start = i;
        if (source[i] == '\'' || source[i] == '"') {
            const auto quote = source[i++];
            bool closed = false;
            while (i < source.size()) {
                if (source[i] == '\\') {
                    i += std::min<std::size_t>(2, source.size() - i);
                    continue;
                }
                if (source[i] == quote) {
                    ++i;
                    closed = true;
                    break;
                }
                if (source[i] == '\n' || source[i] == '\r')
                    break;
                ++i;
            }
            complete &= closed;
            tokens.push_back({Token::Kind::String,
                              closed ? decode_quote(source.substr(start, i - start), complete) : "",
                              start, i});
            continue;
        }
        if (const auto bracket = long_bracket(source, i)) {
            const auto marker = "]" + std::string(bracket->second, '=') + "]";
            const auto end = source.find(marker, bracket->first);
            if (end == std::string_view::npos) {
                complete = false;
                break;
            }
            auto decoded = std::string(source.substr(bracket->first, end - bracket->first));
            if (decoded.starts_with("\r\n"))
                decoded.erase(0, 2);
            else if (decoded.starts_with('\n') || decoded.starts_with('\r'))
                decoded.erase(0, 1);
            i = end + marker.size();
            tokens.push_back({Token::Kind::String, std::move(decoded), start, i});
            continue;
        }
        if (identifier_start(source[i])) {
            while (++i < source.size() && identifier_part(source[i])) {}
            tokens.push_back(
                {Token::Kind::Identifier, std::string(source.substr(start, i - start)), start, i});
            continue;
        }
        if (!std::isspace(static_cast<unsigned char>(source[i])))
            tokens.push_back({Token::Kind::Punctuation, std::string(1, source[i]), i, i + 1});
        ++i;
    }
    if (!complete) {
        output.complete = false;
        diagnostic(output, "authoring.lua.lexical_incomplete",
                   "Lua source contains an unterminated or unsupported lexical construct.",
                   "warning", base_line, base_column);
    }
    return tokens;
}

struct Argument {
    std::size_t first = 0;
    std::size_t last = 0; // exclusive
};

std::optional<std::pair<std::vector<Argument>, std::size_t>>
call_arguments(const std::vector<Token>& tokens, std::size_t opening)
{
    std::vector<Argument> args;
    std::vector<std::string> closers;
    auto start = opening + 1;
    for (auto i = start; i < tokens.size(); ++i) {
        const auto& value = tokens[i].text;
        if (tokens[i].kind != Token::Kind::Punctuation)
            continue;
        if (value == "(" || value == "{" || value == "[") {
            closers.push_back(value == "(" ? ")" : value == "{" ? "}" : "]");
            continue;
        }
        if (value == ")" && closers.empty()) {
            if (start != i || !args.empty())
                args.push_back({start, i});
            return {{std::move(args), i}};
        }
        if (!closers.empty() && value == closers.back()) {
            closers.pop_back();
            continue;
        }
        if (value == "," && closers.empty()) {
            args.push_back({start, i});
            start = i + 1;
        }
    }
    return std::nullopt;
}

// Delimiters inside strings, nested tables and calls are not fields.
std::map<std::string, Argument> controller_named_fields(const std::vector<Token>& tokens,
                                                        Argument arg)
{
    std::map<std::string, Argument> result;
    const auto symbol = [&](std::size_t i, std::string_view s) {
        return i < tokens.size() && tokens[i].kind == Token::Kind::Punctuation &&
               tokens[i].text == s;
    };
    if (arg.last < arg.first + 2 || !symbol(arg.first, "{") || !symbol(arg.last - 1, "}"))
        return result;
    std::vector<std::string> closers;
    std::size_t start = arg.first + 1;
    const auto field = [&](std::size_t end) {
        if (end > start + 2 && tokens[start].kind == Token::Kind::Identifier &&
            symbol(start + 1, "="))
            result.insert_or_assign(tokens[start].text, Argument{start + 2, end});
        else if (end > start + 4 && symbol(start, "[") &&
                 tokens[start + 1].kind == Token::Kind::String && symbol(start + 2, "]") &&
                 symbol(start + 3, "="))
            result.insert_or_assign(tokens[start + 1].text, Argument{start + 4, end});
    };
    for (std::size_t i = start; i < arg.last - 1; ++i) {
        const auto& token = tokens[i];
        if (token.kind == Token::Kind::Identifier && token.text == "function" && closers.empty())
            // A bare function expression can contain arbitrary statements
            // with commas; do not treat those as constructor fields.
            return {};
        if (token.kind != Token::Kind::Punctuation)
            continue;
        if (token.text == "(" || token.text == "{" || token.text == "[") {
            closers.push_back(token.text == "(" ? ")" : token.text == "{" ? "}" : "]");
        } else if (!closers.empty() && token.text == closers.back()) {
            closers.pop_back();
        } else if (closers.empty() && (token.text == "," || token.text == ";")) {
            field(i);
            start = i + 1;
        } else if (token.text == ")" || token.text == "}" || token.text == "]") {
            return {};
        }
    }
    if (!closers.empty())
        return {};
    field(arg.last - 1);
    return result;
}

std::optional<ProfileLuaLiteral> profile_literal(const std::vector<Token>& tokens, Argument arg,
                                                 std::string_view source, unsigned depth = 0)
{
    using Literal = ProfileLuaLiteral;
    using Kind = Literal::Kind;
    if (arg.first >= arg.last || depth > 128)
        return std::nullopt;
    const auto is = [&](std::size_t i, std::string_view s) {
        return i < arg.last && tokens[i].kind != Token::Kind::String && tokens[i].text == s;
    };
    if (arg.last == arg.first + 1) {
        const auto& t = tokens[arg.first];
        if (t.kind == Token::Kind::String)
            return Literal{Kind::String, {}};
        if (t.text == "true" || t.text == "false")
            return Literal{Kind::Boolean, {}};
        if (t.text == "nil" && depth == 0)
            return Literal{Kind::Null, {}};
    }
    if (arg.last == arg.first + 3 && is(arg.first, "Data") && is(arg.first + 1, ".") &&
        is(arg.first + 2, "null"))
        return Literal{Kind::Null, {}};
    if (is(arg.first, "{") && is(arg.last - 1, "}")) {
        Literal table{Kind::Table, {}};
        std::set<std::string> keys;
        std::size_t start = arg.first + 1;
        std::vector<std::string_view> closers;
        const auto add = [&](std::size_t end) -> bool {
            if (start == end)
                return false;
            std::optional<std::string> key;
            auto value_start = start;
            if (start + 2 < end && tokens[start].kind == Token::Kind::Identifier &&
                is(start + 1, "=")) {
                key = tokens[start].text;
                value_start += 2;
            } else if (start + 4 < end && is(start, "[") &&
                       tokens[start + 1].kind == Token::Kind::String && is(start + 2, "]") &&
                       is(start + 3, "=")) {
                key = tokens[start + 1].text;
                value_start += 4;
            }
            // Duplicate keys have Lua overwrite semantics; leave these to runtime.
            if (key && !keys.insert(*key).second)
                return false;
            auto value = profile_literal(tokens, {value_start, end}, source, depth + 1);
            if (!value)
                return false;
            table.fields.push_back(ProfileLuaLiteralField{std::move(key), std::move(*value)});
            return true;
        };
        for (auto i = start; i < arg.last - 1; ++i) {
            if (tokens[i].kind == Token::Kind::String)
                continue;
            const auto& s = tokens[i].text;
            if (s == "(" || s == "{" || s == "[") {
                closers.push_back(s == "(" ? ")" : s == "{" ? "}" : "]");
            } else if (!closers.empty() && s == closers.back()) {
                closers.pop_back();
            } else if (s == ")" || s == "}" || s == "]") {
                return std::nullopt;
            } else if (closers.empty() && (s == "," || s == ";")) {
                if (!add(i))
                    return std::nullopt;
                start = i + 1;
            }
        }
        if (!closers.empty() || (start < arg.last - 1 && !add(arg.last - 1)))
            return std::nullopt;
        return table;
    }
    // Parse complete decimal numerals only. Do not mistake a concatenation,
    // arithmetic expression, hexadecimal expression or identifier for a literal.
    auto raw =
        source.substr(tokens[arg.first].begin, tokens[arg.last - 1].end - tokens[arg.first].begin);
    if (raw.empty() || !(std::isdigit(static_cast<unsigned char>(raw.front())) ||
                         raw.front() == '-' || raw.front() == '.'))
        return std::nullopt;
    std::int64_t integer = 0;
    const auto parsed_integer = std::from_chars(raw.data(), raw.data() + raw.size(), integer);
    if (parsed_integer.ec == std::errc{} && parsed_integer.ptr == raw.data() + raw.size())
        return Literal{Kind::Integer, {}};
    double number = 0;
    std::istringstream stream{std::string(raw)};
    stream.imbue(std::locale::classic());
    if (!(stream >> number) || stream.peek() != std::char_traits<char>::eof() ||
        !std::isfinite(number))
        return std::nullopt;
    return Literal{std::trunc(number) == number && number >= -0x1p63 && number < 0x1p63
                       ? Kind::Integer
                       : Kind::Number,
                   {}};
}

void analyze_profile_calls(SourceAnalysis& output, const std::vector<Token>& tokens,
                           std::string_view source, std::size_t base_line, std::size_t base_column)
{
    const auto is = [&](std::size_t i, std::string_view s) {
        return i < tokens.size() && tokens[i].kind != Token::Kind::String && tokens[i].text == s;
    };
    for (std::size_t i = 0; i + 5 < tokens.size(); ++i) {
        if ((!is(i, "Game") && !is(i, "noveltea")) || (i && (is(i - 1, ".") || is(i - 1, ":"))) ||
            !is(i + 1, ".") || !is(i + 2, "profile") || !is(i + 3, ".") || !is(i + 5, "(") ||
            tokens[i + 4].kind != Token::Kind::Identifier)
            continue;
        const auto& method = tokens[i + 4].text;
        const bool unlock = method == "unlock" || method == "is_unlocked";
        if (!unlock && method != "get" && method != "set" && method != "clear")
            continue;
        const auto call = call_arguments(tokens, i + 5);
        if (!call || call->first.size() != (method == "set" ? 2u : 1u))
            continue;
        const auto id = call->first.front();
        if (id.last != id.first + 1 || tokens[id.first].kind != Token::Kind::String)
            continue;
        const auto& token = tokens[id.first];
        const auto [line, column] = location(source, token.begin);
        output.profile_references.push_back({
            unlock ? "unlocks" : "profileProperties",
            token.text,
            method == "set" ? profile_literal(tokens, call->first[1], source) : std::nullopt,
            base_line + line - 1,
            line == 1 ? base_column + column - 1 : column,
        });
    }
}

void analyze_controller_calls(SourceAnalysis& output, const std::vector<Token>& tokens,
                              std::string_view source, std::size_t base_line,
                              std::size_t base_column, std::size_t base_utf16_offset,
                              bool collect_lexical_literals)
{
    const auto matches = [&](std::size_t i, std::initializer_list<std::string_view> pattern) {
        if (i + pattern.size() > tokens.size() ||
            (i && tokens[i - 1].kind == Token::Kind::Punctuation &&
             (tokens[i - 1].text == "." || tokens[i - 1].text == ":")))
            return false;
        for (const auto expected : pattern)
            if (tokens[i].kind == Token::Kind::String || tokens[i++].text != expected)
                return false;
        return true;
    };
    const auto literal = [&](Argument argument) -> std::optional<std::size_t> {
        if (argument.last == argument.first + 1 &&
            tokens[argument.first].kind == Token::Kind::String)
            return argument.first;
        return std::nullopt;
    };
    const auto add = [&](std::string_view family, std::size_t index) {
        const auto& token = tokens[index];
        const auto [line, column] = location(source, token.begin);
        const auto physical_line = base_line + line - 1;
        const auto physical_column = line == 1 ? base_column + column - 1 : column;
        output.controller_references.push_back(
            {std::string(family), token.text, physical_line, physical_column});
        if (!collect_lexical_literals || family == "scripts" || family == "inputActions" ||
            family == "hudFields")
            return;
        const bool quoted = source[token.begin] == '\'' || source[token.begin] == '"';
        const auto inner = source.substr(token.begin + 1, token.end - token.begin - 2);
        const bool safe = quoted && inner == token.text;
        output.recognized_references.push_back({
            .collection = family == "images" || family == "audio" || family == "models"
                              ? "assets"
                              : std::string(family),
            .id = token.text,
            .recognized_by = "noveltea.stage-controller-resource",
            .start_utf16 =
                base_utf16_offset + utf16_offset(source.substr(0, token.begin)) + (safe ? 1 : 0),
            .end_utf16 =
                base_utf16_offset + utf16_offset(source.substr(0, token.end)) - (safe ? 1 : 0),
            .line = physical_line,
            .column = physical_column,
            .expected_text = safe ? std::optional<std::string>(token.text) : std::nullopt,
        });
    };
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].kind != Token::Kind::Identifier)
            continue;
        if (matches(i, {"ctx", ".", "input", ":", "is_action_down", "("})) {
            const auto call = call_arguments(tokens, i + 5);
            if (call && call->first.size() == 1)
                if (auto index = literal(call->first.front()))
                    add("inputActions", *index);
            continue;
        }
        if (matches(i, {"ctx", ":", "set_hud_value", "("})) {
            const auto call = call_arguments(tokens, i + 3);
            if (call && !call->first.empty())
                if (auto index = literal(call->first.front()))
                    add("hudFields", *index);
            continue;
        }
        if (matches(i, {"ctx", ":", "patch_hud", "("})) {
            const auto call = call_arguments(tokens, i + 3);
            if (call && call->first.size() == 1)
                for (const auto& [_, value] : controller_named_fields(tokens, call->first.front()))
                    // `name =` or `["name"] =` immediately precedes the value.
                    add("hudFields", value.first - (tokens[value.first - 2].text == "]" &&
                                                            tokens[value.first - 2].kind ==
                                                                Token::Kind::Punctuation
                                                        ? 3
                                                        : 2));
            continue;
        }
        if (matches(i, {"import", "("})) {
            const auto call = call_arguments(tokens, i + 1);
            if (call && call->first.size() == 1)
                if (auto index = literal(call->first.front()))
                    add("scripts", *index);
            continue;
        }
        if (matches(i, {"node", ":", "set_material", "("}) ||
            matches(i, {"ctx", ".", "cursor", ":", "set_image", "("})) {
            const bool material = tokens[i].text == "node";
            const auto call = call_arguments(tokens, i + (material ? 3 : 5));
            if (call && !call->first.empty())
                if (auto index = literal(call->first.front()))
                    add(material ? "materials" : "images", *index);
            continue;
        }
        if (i + 3 >= tokens.size() || tokens[i + 2].kind != Token::Kind::Identifier)
            continue;
        const auto& method = tokens[i + 2].text;
        if ((method != "spawn_sprite" && method != "spawn_mesh" && method != "spawn_text" &&
             method != "spawn_composition" && method != "spawn_model" && method != "play_sfx") ||
            !matches(i, {"ctx", ":", method, "("}))
            continue;
        const auto call = call_arguments(tokens, i + 3);
        if (!call || call->first.empty())
            continue;
        const auto argument = call->first.front();
        if (method == "play_sfx")
            if (auto index = literal(argument)) {
                add("audio", *index);
                continue;
            }
        const auto fields = controller_named_fields(tokens, argument);
        const auto extract = [&](std::string_view key, std::string_view family) {
            if (const auto found = fields.find(std::string(key)); found != fields.end())
                if (const auto index = literal(found->second))
                    add(family, *index);
        };
        if (method == "spawn_sprite") {
            extract("asset", "images");
            extract("animation", "animations");
            extract("material", "materials");
        } else if (method == "spawn_mesh") {
            if (const auto found = fields.find("primitive"); found != fields.end())
                if (const auto index = literal(found->second);
                    index && (tokens[*index].text == "box" || tokens[*index].text == "plane"))
                    output.controller_requires_spatial_3d = true;
            extract("texture", "images");
            extract("material", "materials");
        } else if (method == "spawn_text") {
            extract("style", "textStyles");
            extract("material", "materials");
        } else if (method == "spawn_composition") {
            extract("composition", "compositions");
        } else if (method == "spawn_model") {
            extract("asset", "models");
            output.controller_requires_spatial_3d = true;
            const auto channels = [&](Argument value) {
                for (const auto& [channel, image] : controller_named_fields(tokens, value))
                    if (channel == "baseColor" || channel == "metallicRoughness" ||
                        channel == "normal" || channel == "occlusion" || channel == "emissive")
                        if (const auto index = literal(image))
                            add("images", *index);
            };
            if (const auto found = fields.find("textureOverrides"); found != fields.end())
                for (const auto& [_, value] : controller_named_fields(tokens, found->second))
                    channels(value);
            if (const auto found = fields.find("materialOverrides"); found != fields.end())
                for (const auto& [_, value] : controller_named_fields(tokens, found->second)) {
                    const auto app = controller_named_fields(tokens, value);
                    if (const auto material = app.find("material"); material != app.end())
                        if (const auto index = literal(material->second))
                            add("materials", *index);
                    if (const auto textures = app.find("textureOverrides"); textures != app.end())
                        channels(textures->second);
                    if (const auto textures = app.find("textures"); textures != app.end())
                        for (const auto& [_, texture] :
                             controller_named_fields(tokens, textures->second)) {
                            const auto fields = controller_named_fields(tokens, texture);
                            if (const auto source = fields.find("source"); source != fields.end())
                                if (const auto index = literal(source->second))
                                    add("images", *index);
                        }
                }
        } else {
            extract("asset", "audio");
        }
    }
}

std::optional<std::map<std::string, std::string>>
static_message_cases(const std::vector<Token>& tokens, Argument arg)
{
    if (arg.first == arg.last || tokens[arg.first].text != "{" || tokens[arg.last - 1].text != "}")
        return std::nullopt;
    std::map<std::string, std::string> cases;
    auto cursor = arg.first + 1;
    while (cursor < arg.last - 1) {
        if (tokens[cursor].text == "," || tokens[cursor].text == ";") {
            ++cursor;
            continue;
        }
        std::string key;
        if (tokens[cursor].kind == Token::Kind::Identifier)
            key = tokens[cursor++].text;
        else if (tokens[cursor].text == "[" && cursor + 2 < arg.last &&
                 tokens[cursor + 1].kind == Token::Kind::String && tokens[cursor + 2].text == "]") {
            key = tokens[cursor + 1].text;
            cursor += 3;
        } else
            return std::nullopt;
        if (key.empty() || cursor + 1 >= arg.last || tokens[cursor++].text != "=" ||
            tokens[cursor].kind != Token::Kind::String || cases.contains(key))
            return std::nullopt;
        cases.emplace(std::move(key), tokens[cursor++].text);
        if (cursor < arg.last - 1 && tokens[cursor].text != "," && tokens[cursor].text != ";")
            return std::nullopt;
    }
    return cases;
}

bool static_metadata(const std::vector<Token>& tokens, Argument arg)
{
    if (arg.first == arg.last || (arg.first + 1 == arg.last && tokens[arg.first].text == "nil"))
        return true;
    if (tokens[arg.first].text != "{" || tokens[arg.last - 1].text != "}")
        return false;
    std::set<std::string> keys;
    auto cursor = arg.first + 1;
    while (cursor < arg.last - 1) {
        if (tokens[cursor].text == "," || tokens[cursor].text == ";") {
            ++cursor;
            continue;
        }
        if (cursor + 2 >= arg.last || tokens[cursor].kind != Token::Kind::Identifier ||
            (tokens[cursor].text != "context" && tokens[cursor].text != "note") ||
            tokens[cursor + 1].text != "=" || tokens[cursor + 2].kind != Token::Kind::String ||
            !keys.insert(tokens[cursor].text).second)
            return false;
        cursor += 3;
        if (cursor < arg.last - 1 && tokens[cursor].text != "," && tokens[cursor].text != ";")
            return false;
    }
    return true;
}

void capture_metadata(ManagedSourceOccurrence& occurrence, const std::vector<Token>& tokens,
                      Argument arg)
{
    for (auto at = arg.first; at + 2 < arg.last; ++at) {
        if (tokens[at + 1].text != "=" || tokens[at + 2].kind != Token::Kind::String)
            continue;
        if (tokens[at].text == "context")
            occurrence.context = tokens[at + 2].text;
        if (tokens[at].text == "note")
            occurrence.translator_note = tokens[at + 2].text;
    }
}

std::optional<std::vector<std::string>> runtime_names(const std::vector<Token>& tokens,
                                                      Argument arg)
{
    if (arg.first == arg.last || (arg.first + 1 == arg.last && tokens[arg.first].text == "nil"))
        return std::vector<std::string>{};
    if (tokens[arg.first].text != "{" || tokens[arg.last - 1].text != "}")
        return std::nullopt;
    std::vector<std::string> names;
    auto cursor = arg.first + 1;
    while (cursor < arg.last - 1) {
        if (tokens[cursor].text == "," || tokens[cursor].text == ";") {
            ++cursor;
            continue;
        }
        if (cursor + 2 >= arg.last || tokens[cursor].kind != Token::Kind::Identifier ||
            tokens[cursor + 1].text != "=")
            return std::nullopt;
        names.push_back(tokens[cursor].text);
        cursor += 2;
        std::vector<std::string> closers;
        while (cursor < arg.last - 1) {
            const auto& token = tokens[cursor].text;
            if (closers.empty() && (token == "," || token == ";"))
                break;
            if (token == "(" || token == "[" || token == "{")
                closers.push_back(token == "(" ? ")" : token == "[" ? "]" : "}");
            else if (!closers.empty() && token == closers.back())
                closers.pop_back();
            ++cursor;
        }
        if (cursor < arg.last - 1)
            ++cursor;
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::set<std::string> literal_placeholders(std::string_view source)
{
    std::set<std::string> result;
    for (std::size_t at = 0; at < source.size(); ++at) {
        if (source[at] != '{')
            continue;
        if (at + 1 < source.size() && source[at + 1] == '{') {
            ++at;
            continue;
        }
        const auto end = source.find('}', at + 1);
        if (end == std::string_view::npos)
            continue;
        const auto name = source.substr(at + 1, end - at - 1);
        if (!name.empty() &&
            (std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_') &&
            std::all_of(name.begin() + 1, name.end(), [](char ch) {
                return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-';
            }))
            result.insert(std::string(name));
        at = end;
    }
    return result;
}

std::pair<std::size_t, std::size_t> region_location(std::string_view text, std::size_t offset,
                                                    std::size_t base_line, std::size_t base_column)
{
    auto [line, column] = location(text, offset);
    return {base_line + line - 1, line == 1 ? base_column + column - 1 : column};
}

void analyze_lua(SourceAnalysis& output, std::string_view source, std::size_t base_line,
                 std::size_t base_column, std::size_t base_utf16_offset = 0,
                 bool collect_lexical_literals = false)
{
    if (source.size() > 4 * 1024 * 1024) {
        output.complete = false;
        diagnostic(output, "authoring.lua.source_limit",
                   "Source exceeds the fixed analysis byte limit.", "warning", base_line,
                   base_column);
        return;
    }
    const auto tokens = lua_tokens(source, output, base_line, base_column);
    analyze_profile_calls(output, tokens, source, base_line, base_column);
    analyze_controller_calls(output, tokens, source, base_line, base_column, base_utf16_offset,
                             collect_lexical_literals);
    if (collect_lexical_literals) {
        // Work with lexer tokens, not regex matches in comments or strings.
        const auto matches = [&](std::size_t at, std::initializer_list<std::string_view> pattern) {
            if (at + pattern.size() > tokens.size() ||
                (at && (tokens[at - 1].text == "." || tokens[at - 1].text == ":")))
                return false;
            for (const auto part : pattern) {
                const auto& token = tokens[at++];
                if (token.kind == Token::Kind::String || token.text != part)
                    return false;
            }
            return true;
        };
        const auto literal = [&](std::size_t at) {
            return at < tokens.size() && tokens[at].kind == Token::Kind::String;
        };
        const auto symbol = [&](std::size_t at, std::string_view value) {
            return at < tokens.size() && tokens[at].kind != Token::Kind::String &&
                   tokens[at].text == value;
        };
        // A simple literal identity assigned to a local supports the common
        // `local actor = noveltea.project.character("id"); actor:prop("p")`
        // idiom. This is scoped source evidence, not general Lua data-flow.
        // Ambiguous/reassigned names require explicit authored dependencies.
        struct IdentityAlias {
            std::string collection, id;
            std::size_t declaration;
        };
        std::map<std::string, IdentityAlias> aliases;
        std::set<std::string> ambiguous_aliases;
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            if (!symbol(i, "local") || i + 10 >= tokens.size() ||
                tokens[i + 1].kind != Token::Kind::Identifier || !symbol(i + 2, "="))
                continue;
            auto call = i + 3;
            const bool asserted = matches(call, {"assert", "("});
            if (asserted)
                call += 2;
            for (const auto& [kind, family] : {std::pair{"room", "rooms"},
                                               {"character", "characters"},
                                               {"interactable", "interactables"}}) {
                if (!matches(call, {"noveltea", ".", "project", ".", kind, "("}) ||
                    !literal(call + 6) || !symbol(call + 7, ")") ||
                    (asserted && !symbol(call + 8, ")")))
                    continue;
                const auto& name = tokens[i + 1].text;
                if (!aliases.emplace(name, IdentityAlias{family, tokens[call + 6].text, i + 1})
                         .second)
                    ambiguous_aliases.insert(name);
            }
        }
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            if (tokens[i].kind != Token::Kind::Identifier)
                continue;
            const auto alias = aliases.find(tokens[i].text);
            if (alias == aliases.end() || i == alias->second.declaration)
                continue;
            if (symbol(i + 1, "=") || symbol(i + 1, ",") || (i && symbol(i - 1, "local")))
                ambiguous_aliases.insert(alias->first);
        }
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            const auto query = [&](std::size_t arg, std::string kind, std::string collection) {
                if (literal(arg) && symbol(arg + 1, ")"))
                    output.focused_queries.push_back(
                        {std::move(kind), std::move(collection), tokens[arg].text, {}});
            };
            if (matches(i, {"Game", ".", "prop", "("}))
                query(i + 4, "variable", "variables");
            if (matches(i, {"noveltea", ".", "variables", ".", "get", "("}))
                query(i + 6, "variable", "variables");
            if (matches(i, {"noveltea", ".", "interactables", ".", "location", "("}))
                query(i + 6, "location", "interactableInstances");
            for (const auto& [kind, collection] : {std::pair{"room", "rooms"},
                                                   {"scene", "scenes"},
                                                   {"dialogue", "dialogues"},
                                                   {"character", "characters"},
                                                   {"interactable", "interactables"},
                                                   {"verb", "verbs"},
                                                   {"interaction", "interactions"},
                                                   {"map", "maps"}}) {
                if (!matches(i, {"noveltea", ".", "project", ".", kind, "("}))
                    continue;
                query(i + 6, "definition", collection);
                if (literal(i + 6) && symbol(i + 7, ")") && symbol(i + 8, ":")) {
                    if (symbol(i + 9, "prop") && symbol(i + 10, "(") && literal(i + 11) &&
                        symbol(i + 12, ")"))
                        output.focused_queries.push_back(
                            {"property", collection, tokens[i + 6].text, tokens[i + 11].text});
                    if (std::string_view(kind) == "interactable" && symbol(i + 9, "location") &&
                        symbol(i + 10, "(") && symbol(i + 11, ")"))
                        output.focused_queries.push_back(
                            {"location", "interactableInstances", tokens[i + 6].text, {}});
                }
            }
            if (matches(i, {"noveltea", ".", "properties", ".", "get", "("}) && literal(i + 6) &&
                symbol(i + 7, ",") && literal(i + 8) && symbol(i + 9, ",") && literal(i + 10) &&
                symbol(i + 11, ")"))
                output.focused_queries.push_back({"property", tokens[i + 6].text + "s",
                                                  tokens[i + 8].text, tokens[i + 10].text});
            if (tokens[i].kind == Token::Kind::Identifier) {
                const auto alias = aliases.find(tokens[i].text);
                if (alias != aliases.end() && !ambiguous_aliases.contains(alias->first) &&
                    i > alias->second.declaration && symbol(i + 1, ":")) {
                    const auto& identity = alias->second;
                    if (symbol(i + 2, "prop") && symbol(i + 3, "(") && literal(i + 4) &&
                        symbol(i + 5, ")"))
                        output.focused_queries.push_back(
                            {"property", identity.collection, identity.id, tokens[i + 4].text});
                    if (identity.collection == "interactables" && symbol(i + 2, "location") &&
                        symbol(i + 3, "(") && symbol(i + 4, ")"))
                        output.focused_queries.push_back(
                            {"location", "interactableInstances", identity.id, {}});
                }
            }
            for (const auto& [method, collection] :
                 {std::pair{"set_character_visible", "characters"},
                  {"set_interactable_visible", "interactables"}}) {
                // The compose handler receives its restricted presentation
                // capability as a parameter; its receiver need not be named
                // "presentation". Draft admission is separately limited to
                // the selected compose module and realized Room occurrences.
                if (i + 4 < tokens.size() && tokens[i].kind == Token::Kind::Identifier &&
                    symbol(i + 1, ".") && symbol(i + 2, method) && symbol(i + 3, "(") &&
                    literal(i + 4) && symbol(i + 5, ","))
                    output.focused_queries.push_back({"draft", collection, tokens[i + 4].text, {}});
                if (matches(i, {"noveltea", ".", "room_presentation", ".", method, "("}) &&
                    literal(i + 6) && symbol(i + 7, ","))
                    output.focused_queries.push_back({"draft", collection, tokens[i + 6].text, {}});
            }
            if (matches(i, {"hooks", ".", "register", "("}) && literal(i + 4) &&
                tokens[i + 4].text == "room" && symbol(i + 5, ",") && literal(i + 6) &&
                symbol(i + 7, ",") && literal(i + 8) && symbol(i + 9, ",") && literal(i + 10) &&
                symbol(i + 11, ",") && literal(i + 12) && symbol(i + 13, ")"))
                output.literal_room_hooks.push_back({tokens[i + 6].text, tokens[i + 8].text,
                                                     tokens[i + 10].text, tokens[i + 12].text});
        }
    }
    if (collect_lexical_literals)
        for (const auto& token : tokens) {
            if (token.kind != Token::Kind::String)
                continue;
            const auto [line, column] = location(source, token.begin);
            const auto [end_line, end_column] = location(source, token.end);
            output.lua_literals.push_back(
                {.value = token.text,
                 .kind = source[token.begin] == '[' ? "long-bracket" : "quoted",
                 .start_utf16 = base_utf16_offset + utf16_offset(source.substr(0, token.begin)),
                 .end_utf16 = base_utf16_offset + utf16_offset(source.substr(0, token.end)),
                 .line = base_line + line - 1,
                 .column = line == 1 ? base_column + column - 1 : column,
                 .end_line = base_line + end_line - 1,
                 .end_column = end_line == 1 ? base_column + end_column - 1 : end_column});
        }
    if (collect_lexical_literals) {
        const auto recognize = [&](std::size_t first, const std::vector<std::string>& prefix,
                                   std::string_view collection, std::string_view recognizer) {
            if (first < prefix.size() || first >= tokens.size() ||
                tokens[first].kind != Token::Kind::String)
                return;
            for (std::size_t j = 0; j < prefix.size(); ++j)
                if (tokens[first - prefix.size() + j].text != prefix[j])
                    return;
            const auto call_start = first - prefix.size();
            if (call_start > 0 &&
                (tokens[call_start - 1].text == "." || tokens[call_start - 1].text == ":"))
                return;
            const auto& literal = tokens[first];
            const auto [line, column] = location(source, literal.begin);
            const auto inner = source.substr(literal.begin + 1, literal.end - literal.begin - 2);
            const bool quoted = source[literal.begin] == '\'' || source[literal.begin] == '"';
            // Escaped and long-bracket literals remain exact-manual. Their
            // decoded values are still authoritative typed targets.
            const bool safe = quoted && inner == literal.text;
            output.recognized_references.push_back({
                .collection = std::string(collection),
                .id = literal.text,
                .recognized_by = std::string(recognizer),
                .start_utf16 = base_utf16_offset + utf16_offset(source.substr(0, literal.begin)) +
                               (safe ? 1 : 0),
                .end_utf16 = base_utf16_offset + utf16_offset(source.substr(0, literal.end)) -
                             (safe ? 1 : 0),
                .line = base_line + line - 1,
                .column = line == 1 ? base_column + column - 1 : column,
                .expected_text = safe ? std::optional<std::string>(literal.text) : std::nullopt,
            });
        };
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            if (tokens[i].kind != Token::Kind::String)
                continue;
            // Include the opening '(' in each signature to avoid matching
            // unrelated assignments, method-call receiver names or comments.
            recognize(i, {"import", "("}, "scripts", "noveltea.script-module-import");
            for (const auto& [kind, collection] : {std::pair{"room", "rooms"},
                                                   {"character", "characters"},
                                                   {"interactable", "interactables"}})
                recognize(i, {"noveltea", ".", "project", ".", kind, "("}, collection,
                          "noveltea.gameplay-identity");
            recognize(i, {"noveltea", ".", "presentation", ".", "cursor", ".", "set", "("},
                      "cursor", "noveltea.presentation.cursor.set");
            for (const auto* setter :
                 {"set_light", "set_audio_playing", "set_audio_loop_range", "trigger_audio",
                  "set_particle_emitting", "set_inputs", "set_inputs_and_wait"})
                recognize(i, {"noveltea", ".", "stages", ".", setter, "("}, "stages",
                          std::string("noveltea.stages.") + setter);
            // The Stage ID is the second argument; the slot may be a computed expression.
            // Walk backward across the first argument's balanced delimiters.
            if (i >= 8 && tokens[i - 1].text == "," &&
                (i + 1 == tokens.size() || tokens[i + 1].text == "," ||
                 tokens[i + 1].text == ")")) {
                int depth = 0;
                for (std::size_t j = i - 1; j-- > 0;) {
                    const auto& token = tokens[j];
                    if (token.kind == Token::Kind::String)
                        continue;
                    if (token.text == ")" || token.text == "}" || token.text == "]")
                        ++depth;
                    else if (token.text == "(" || token.text == "{" || token.text == "[") {
                        if (depth > 0) {
                            --depth;
                            continue;
                        }
                        if (token.text == "(" && j >= 5 && tokens[j - 5].text == "noveltea" &&
                            tokens[j - 4].text == "." && tokens[j - 3].text == "stages" &&
                            tokens[j - 2].text == "." && tokens[j - 1].text == "mount") {
                            std::vector<std::string> prefix;
                            for (auto k = j - 5; k < i; ++k)
                                prefix.push_back(tokens[k].text);
                            recognize(i, prefix, "stages", "noveltea.stages.mount");
                        }
                        break;
                    } else if (depth == 0 && (token.text == "," || token.text == ";"))
                        break;
                }
            }
            if (i >= 10 && tokens[i - 10].text == "hooks" && tokens[i - 9].text == "." &&
                tokens[i - 8].text == "register" && tokens[i - 7].text == "(" &&
                (tokens[i - 6].text == "room" ||
                 (tokens[i - 6].text == "stage" && tokens[i - 4].text == "resolve")) &&
                tokens[i - 6].kind == Token::Kind::String && tokens[i - 5].text == "," &&
                tokens[i - 4].kind == Token::Kind::String && tokens[i - 3].text == "," &&
                tokens[i - 2].kind == Token::Kind::String && tokens[i - 1].text == ",")
                recognize(i,
                          {"hooks", ".", "register", "(", tokens[i - 6].text, ",",
                           tokens[i - 4].text, ",", tokens[i - 2].text, ","},
                          "scripts",
                          tokens[i - 6].text == "stage" ? "noveltea.stage-hook-module"
                                                        : "noveltea.room-hook-module");
        }
    }
    const auto utf16_at = [&](std::size_t offset) {
        std::size_t length = base_utf16_offset;
        for (std::size_t j = 0; j < offset && j < source.size(); ++j) {
            const auto byte = static_cast<unsigned char>(source[j]);
            if (byte < 0x80 || byte >= 0xc0)
                length += byte >= 0xf0 && byte < 0xf8 ? 2 : 1;
        }
        return length;
    };
    for (std::size_t i = 0; i + 3 < tokens.size(); ++i) {
        if (tokens[i].kind != Token::Kind::Identifier || tokens[i].text != "Text" ||
            tokens[i + 1].text != "." || tokens[i + 2].kind != Token::Kind::Identifier ||
            tokens[i + 3].text != "(" ||
            (i && (tokens[i - 1].text == "." || tokens[i - 1].text == ":")))
            continue;
        const auto member = tokens[i + 2].text;
        if (member != "tr" && member != "msg" && member != "plural" && member != "select")
            continue;
        const auto parsed = call_arguments(tokens, i + 3);
        if (!parsed)
            continue;
        const auto& args = parsed->first;
        const auto [line, column] =
            region_location(source, tokens[i].begin, base_line, base_column);
        const auto fail = [&](std::string code, std::string message) {
            diagnostic(output, "authoring.localization.lua_" + code, std::move(message), "error",
                       line, column);
        };
        const auto span = [&](Argument arg) {
            return std::pair{utf16_at(tokens[arg.first].begin), utf16_at(tokens[arg.last - 1].end)};
        };
        const auto fill_offsets = [&](ManagedSourceOccurrence& occurrence) {
            occurrence.call_start_utf16 = utf16_at(tokens[i].begin);
            occurrence.call_end_utf16 = utf16_at(tokens[parsed->second].end);
            occurrence.member_start_utf16 = utf16_at(tokens[i + 2].begin);
            occurrence.member_end_utf16 = utf16_at(tokens[i + 2].end);
            if (args.size() >= 3 && args[2].first < args[2].last) {
                const auto [start, end] = span(args[2]);
                occurrence.metadata_start_utf16 = start;
                occurrence.metadata_end_utf16 = end;
            }
        };
        const bool selector = member == "plural" || member == "select";
        if (args.size() < (selector ? 2U : 1U) || args.size() > (member == "msg" ? 2U : 3U)) {
            fail("arity", "Text." + member + " has an unsupported argument count.");
            continue;
        }
        if (selector) {
            if (args[0].first == args[0].last) {
                fail("selector_missing", "Text." + member + " requires a selector value.");
                continue;
            }
            const auto cases = static_message_cases(tokens, args[1]);
            if (!cases) {
                fail("cases_static",
                     "Text." + member +
                         " cases must be a literal table with literal string branches.");
                continue;
            }
            if (!cases->contains("other")) {
                fail("cases_other_required", "Text." + member + " requires an 'other' case.");
                continue;
            }
            if (member == "plural" &&
                std::any_of(cases->begin(), cases->end(), [](const auto& case_entry) {
                    const auto& name = case_entry.first;
                    return name != "zero" && name != "one" && name != "two" && name != "few" &&
                           name != "many" && name != "other";
                })) {
                fail("plural_case_invalid",
                     "Text.plural cases may only use CLDR zero/one/two/few/many/other categories.");
                continue;
            }
            if (args.size() >= 3 && !static_metadata(tokens, args[2])) {
                fail("metadata_static", "Text." + member +
                                            " translator metadata must be a literal table "
                                            "containing only literal context/note values.");
                continue;
            }
            ManagedSourceOccurrence occurrence{
                member, cases->at("other"), output.source_path, output.source_revision, line,
                column};
            occurrence.lua_call = true;
            fill_offsets(occurrence);
            const auto [selector_start, selector_end] = span(args[0]);
            const auto [cases_start, cases_end] = span(args[1]);
            occurrence.selector_start_utf16 = selector_start;
            occurrence.selector_end_utf16 = selector_end;
            occurrence.cases_start_utf16 = cases_start;
            occurrence.cases_end_utf16 = cases_end;
            for (auto at = args[1].first; at + 2 < args[1].last; ++at) {
                if (tokens[at].text != "other")
                    continue;
                std::size_t literal = at + 2;
                if (tokens[at + 1].text != "=") {
                    // Lua table keys may be written as ['other'] as well
                    // as other = '...'.
                    if (at == args[1].first || tokens[at - 1].text != "[" ||
                        at + 3 >= args[1].last || tokens[at + 1].text != "]" ||
                        tokens[at + 2].text != "=")
                        continue;
                    literal = at + 3;
                }
                if (tokens[literal].kind == Token::Kind::String) {
                    occurrence.source_start_utf16 = utf16_at(tokens[literal].begin);
                    occurrence.source_end_utf16 = utf16_at(tokens[literal].end);
                    break;
                }
            }
            occurrence.cases = *cases;
            occurrence.runtime_argument_names = std::vector<std::string>{"value"};
            if (args.size() >= 3)
                capture_metadata(occurrence, tokens, args[2]);
            for (const auto& [branch, value] : *cases) {
                const auto names = literal_placeholders(value);
                if (std::any_of(names.begin(), names.end(),
                                [](const auto& name) { return name != "value"; })) {
                    fail("selector_placeholder_invalid",
                         "Text." + member + " branches may only interpolate '{value}'.");
                    occurrence.kind.clear();
                    break;
                }
            }
            if (!occurrence.kind.empty())
                output.messages.push_back(std::move(occurrence));
            continue;
        }
        const auto& first = args[0];
        if (first.last != first.first + 1 || tokens[first.first].kind != Token::Kind::String) {
            fail(member == "tr" ? "source_literal" : "named_key_literal",
                 member == "tr" ? "Text.tr requires a direct string literal as its source argument."
                                : "Text.msg requires a direct string literal named Message key.");
            continue;
        }
        if (member == "tr" && args.size() >= 3 && !static_metadata(tokens, args[2])) {
            fail("metadata_static", "Text.tr translator metadata must be a literal table "
                                    "containing only literal context/note values.");
            continue;
        }
        ManagedSourceOccurrence occurrence{member == "tr" ? "local" : "named",
                                           tokens[first.first].text,
                                           output.source_path,
                                           output.source_revision,
                                           line,
                                           column};
        occurrence.lua_call = true;
        fill_offsets(occurrence);
        occurrence.source_start_utf16 = utf16_at(tokens[first.first].begin);
        occurrence.source_end_utf16 = utf16_at(tokens[first.first].end);
        if (args.size() >= 2 && args[1].first < args[1].last) {
            const auto [start, end] = span(args[1]);
            occurrence.runtime_args_start_utf16 = start;
            occurrence.runtime_args_end_utf16 = end;
        }
        if (member == "tr" && args.size() >= 3)
            capture_metadata(occurrence, tokens, args[2]);
        occurrence.has_runtime_arguments =
            args.size() >= 2 && args[1].first != args[1].last &&
            !(args[1].first + 1 == args[1].last && tokens[args[1].first].text == "nil");
        occurrence.runtime_argument_names =
            occurrence.has_runtime_arguments
                ? runtime_names(tokens, args[1])
                : std::optional<std::vector<std::string>>{std::vector<std::string>{}};
        if (member == "tr") {
            const auto names = literal_placeholders(occurrence.source);
            if (!names.empty() && !occurrence.has_runtime_arguments) {
                fail("message_arguments_missing", "Text.tr source requires runtime arguments.");
                continue;
            }
            if (occurrence.runtime_argument_names &&
                std::vector<std::string>(names.begin(), names.end()) !=
                    *occurrence.runtime_argument_names) {
                fail("message_arguments_mismatch",
                     "Text.tr literal argument table must match the source placeholder names.");
                continue;
            }
        }
        output.messages.push_back(std::move(occurrence));
    }
}

bool name_char(char value)
{
    return identifier_part(value) || value == '-' || value == ':' || value == '.';
}

std::string lower(std::string_view value)
{
    std::string copy(value);
    std::transform(copy.begin(), copy.end(), copy.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return copy;
}

void analyze_cursor_css(SourceAnalysis& output, std::string_view source, std::size_t base_line,
                        std::size_t base_column)
{
    std::string masked(source);
    for (std::size_t pos = 0; pos < masked.size();) {
        const auto open = masked.find("/*", pos);
        if (open == std::string::npos)
            break;
        const auto close = masked.find("*/", open + 2);
        const auto end = close == std::string::npos ? masked.size() : close + 2;
        for (auto i = open; i < end; ++i)
            if (masked[i] != '\r' && masked[i] != '\n')
                masked[i] = ' ';
        pos = end;
    }
    const auto css = lower(masked);
    for (std::size_t i = 0; i + 6 <= css.size(); ++i) {
        if (css.substr(i, 6) != "cursor")
            continue;
        auto j = i;
        while (j && std::isspace(static_cast<unsigned char>(css[j - 1])))
            --j;
        if (j && css[j - 1] != ';' && css[j - 1] != '{')
            continue;
        j = i + 6;
        while (j < css.size() && std::isspace(static_cast<unsigned char>(css[j])))
            ++j;
        if (j >= css.size() || css[j++] != ':')
            continue;
        while (j < css.size() && std::isspace(static_cast<unsigned char>(css[j])))
            ++j;
        const auto begin = j;
        if (j >= css.size() || css[j] < 'a' || css[j] > 'z')
            continue;
        while (j < css.size() && ((css[j] >= 'a' && css[j] <= 'z') ||
                                  (css[j] >= '0' && css[j] <= '9') || css[j] == '-'))
            ++j;
        const auto name = css.substr(begin, j - begin);
        while (j < css.size() && std::isspace(static_cast<unsigned char>(css[j])))
            ++j;
        if (css.substr(j, 10) == "!important") {
            j += 10;
            while (j < css.size() && std::isspace(static_cast<unsigned char>(css[j])))
                ++j;
        }
        if (j < css.size() && css[j] != ';' && css[j] != '}')
            continue;
        const auto [line, column] = region_location(source, begin, base_line, base_column);
        output.cursors.push_back({name, line, column});
        i = j;
    }
}

void analyze_rml(SourceAnalysis& output, std::string_view source, bool collect_lexical_literals)
{
    struct TranslatedNode {
        std::size_t start;
        std::size_t content_start;
        std::string key;
    };
    std::vector<TranslatedNode> translated;
    std::size_t pos = 0;
    while (pos < source.size()) {
        const auto start = source.find('<', pos);
        if (start == std::string_view::npos)
            break;
        if (source.substr(start, 4) == "<!--") {
            const auto end = source.find("-->", start + 4);
            if (end == std::string_view::npos) {
                output.complete = false;
                const auto [line, col] = location(source, start);
                diagnostic(output, "authoring.lua.rml_parse", "Unterminated RML comment.",
                           "warning", line, col);
                return;
            }
            pos = end + 3;
            continue;
        }
        if (source.substr(start, 2) == "<!" || source.substr(start, 2) == "<?") {
            const auto end = source.find('>', start + 2);
            pos = end == std::string_view::npos ? source.size() : end + 1;
            continue;
        }
        auto cursor = start + 1;
        const bool closing = cursor < source.size() && source[cursor] == '/';
        if (closing)
            ++cursor;
        const auto name_start = cursor;
        while (cursor < source.size() && name_char(source[cursor]))
            ++cursor;
        if (cursor == name_start) {
            pos = start + 1;
            continue;
        }
        const auto tag = lower(source.substr(name_start, cursor - name_start));
        std::map<std::string, std::string> attributes;
        bool terminated = false;
        while (cursor < source.size()) {
            while (cursor < source.size() &&
                   std::isspace(static_cast<unsigned char>(source[cursor])))
                ++cursor;
            if (cursor < source.size() && source[cursor] == '>') {
                ++cursor;
                terminated = true;
                break;
            }
            if (source.substr(cursor, 2) == "/>") {
                cursor += 2;
                terminated = true;
                break;
            }
            if (cursor >= source.size())
                break;
            const auto key_start = cursor;
            while (cursor < source.size() && name_char(source[cursor]))
                ++cursor;
            if (key_start == cursor) {
                ++cursor;
                continue;
            }
            const auto key = lower(source.substr(key_start, cursor - key_start));
            while (cursor < source.size() &&
                   std::isspace(static_cast<unsigned char>(source[cursor])))
                ++cursor;
            if (cursor >= source.size() || source[cursor] != '=')
                continue;
            ++cursor;
            while (cursor < source.size() &&
                   std::isspace(static_cast<unsigned char>(source[cursor])))
                ++cursor;
            if (cursor >= source.size() || (source[cursor] != '"' && source[cursor] != '\'')) {
                const auto [line, col] = location(source, cursor);
                diagnostic(output, "authoring.lua.rml_parse", "Expected a quoted RML attribute.",
                           "warning", line, col);
                output.complete = false;
                return;
            }
            const auto quote = source[cursor++];
            const auto value_start = cursor;
            const auto end = source.find(quote, cursor);
            if (end == std::string_view::npos) {
                output.complete = false;
                const auto [line, col] = location(source, cursor);
                diagnostic(output, "authoring.lua.rml_parse", "Unterminated RML attribute.",
                           "warning", line, col);
                return;
            }
            attributes[key] = std::string(source.substr(cursor, end - cursor));
            if (!closing && key == "style") {
                const auto [line, col] = location(source, value_start);
                analyze_cursor_css(output, source.substr(value_start, end - value_start), line,
                                   col);
            }
            if (!closing && key.size() > 2 && key.starts_with("on")) {
                output.contains_rml_lua = true;
                const auto [line, col] = location(source, value_start);
                analyze_lua(output, source.substr(value_start, end - value_start), line, col,
                            utf16_offset(source.substr(0, value_start)), collect_lexical_literals);
            }
            cursor = end + 1;
        }
        if (!terminated) {
            output.complete = false;
            const auto [line, col] = location(source, start);
            diagnostic(output, "authoring.lua.rml_parse", "Unterminated RML tag.", "warning", line,
                       col);
            break;
        }
        const auto [line, col] = location(source, start);
        const bool self_closing = cursor >= 2 && source.substr(cursor - 2, 2) == "/>";
        if (tag == "nt-tr") {
            if (closing) {
                if (translated.empty()) {
                    output.complete = false;
                    diagnostic(output, "authoring.localization.rml_malformed",
                               "Unmatched closing nt-tr element.", "warning", line, col);
                } else {
                    auto node = std::move(translated.back());
                    translated.pop_back();
                    const auto [node_line, node_column] = location(source, node.start);
                    ManagedSourceOccurrence occurrence{
                        node.key.empty() ? "local" : "named",
                        node.key.empty() ? std::string(source.substr(node.content_start,
                                                                     start - node.content_start))
                                         : std::move(node.key),
                        output.source_path,
                        output.source_revision,
                        node_line,
                        node_column};
                    occurrence.call_start_utf16 = utf16_offset(source.substr(0, node.start));
                    occurrence.call_end_utf16 = utf16_offset(source.substr(0, cursor));
                    occurrence.rml_open_end_utf16 =
                        utf16_offset(source.substr(0, node.content_start));
                    occurrence.rml_content_end_utf16 = utf16_offset(source.substr(0, start));
                    output.messages.push_back(std::move(occurrence));
                }
            } else if (self_closing) {
                ManagedSourceOccurrence occurrence{attributes["key"].empty() ? "local" : "named",
                                                   attributes["key"],
                                                   output.source_path,
                                                   output.source_revision,
                                                   line,
                                                   col};
                occurrence.call_start_utf16 = utf16_offset(source.substr(0, start));
                occurrence.call_end_utf16 = utf16_offset(source.substr(0, cursor));
                occurrence.rml_open_end_utf16 = occurrence.call_end_utf16;
                occurrence.rml_content_end_utf16 = occurrence.call_end_utf16;
                output.messages.push_back(std::move(occurrence));
            } else
                translated.push_back({start, cursor, attributes["key"]});
        }
        if (!closing) {
            const auto reference = [&](std::string kind, std::string_view attribute) {
                if (const auto found = attributes.find(std::string(attribute));
                    found != attributes.end())
                    output.references.push_back({std::move(kind), found->second, line, col});
            };
            if (tag == "script")
                reference("script", "src");
            if (tag == "link" && lower(attributes["type"]) == "text/rcss")
                reference("stylesheet", "href");
            if (tag == "link" && lower(attributes["type"]) == "text/template")
                reference("template-link", "href");
            if (tag == "template")
                reference("template-use", "src");
            if (tag == "body")
                reference("template-use", "template");
        }
        pos = cursor;
        if (!closing && tag == "script" && !attributes.contains("src") &&
            source.substr(cursor - 2, 2) != "/>") {
            const auto folded = lower(source.substr(cursor));
            const auto closing_tag = folded.find("</script");
            if (closing_tag == std::string::npos) {
                output.complete = false;
                diagnostic(output, "authoring.lua.rml_raw_text",
                           "Malformed or unterminated RML raw-text element.", "warning", line, col);
                break;
            }
            const auto body = source.substr(cursor, closing_tag);
            const auto [body_line, body_col] = location(source, cursor);
            output.contains_rml_lua = true;
            analyze_lua(output, body, body_line, body_col, utf16_offset(source.substr(0, cursor)),
                        collect_lexical_literals);
            pos = cursor + closing_tag;
        }
        if (!closing && tag == "style" && !self_closing) {
            const auto closing_tag = lower(source.substr(cursor)).find("</style");
            if (closing_tag != std::string::npos) {
                const auto [body_line, body_column] = location(source, cursor);
                analyze_cursor_css(output, source.substr(cursor, closing_tag), body_line,
                                   body_column);
                pos = cursor + closing_tag;
            }
        }
    }
    if (!translated.empty()) {
        output.complete = false;
        const auto [line, column] = location(source, translated.back().start);
        diagnostic(output, "authoring.localization.rml_malformed", "Unterminated nt-tr element.",
                   "warning", line, column);
    }
}
} // namespace

SourceAnalysis analyze_project_text(std::string_view relative_path, std::string_view text,
                                    bool collect_lexical_literals)
{
    SourceAnalysis result;
    result.source_path = std::string(relative_path);
    result.source_revision = exact_source_revision(text);
    result.source_text = std::string(text);
    if (relative_path.ends_with(".lua")) {
        count_validation_work<WorkCounter::ParsedLua>();
        analyze_lua(result, text, 1, 1, 0, collect_lexical_literals);
    } else if (relative_path.ends_with(".rml")) {
        count_validation_work<WorkCounter::ParsedRml>();
        analyze_rml(result, text, collect_lexical_literals);
    } else if (relative_path.ends_with(".rcss")) {
        count_validation_work<WorkCounter::ParsedRcss>();
        analyze_cursor_css(result, text, 1, 1);
    }
    return result;
}
} // namespace noveltea::authoring
