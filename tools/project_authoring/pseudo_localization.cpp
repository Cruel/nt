#include "pseudo_localization.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <regex>

namespace noveltea::authoring {
std::string pseudo_runtime_locale(std::string_view source_locale)
{
    std::string language(source_locale.substr(0, source_locale.find('-')));
    for (auto& ch : language)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    return (language.empty() ? "en" : language) + "-x-noveltea-pseudo";
}

namespace {
// Use explicit UTF-8 literals independent of the host execution character set.
constexpr std::array<std::u8string_view, 26> lower{
    u8"\u00e1\u00e1", u8"\u0180", u8"\u00e7",       u8"\u010f", u8"\u00eb\u00eb", u8"\u0192",
    u8"\u011f",       u8"\u0127", u8"\u00ef\u00ef", u8"\u0135", u8"\u0137",       u8"\u013e",
    u8"\u1e41",       u8"\u00f1", u8"\u00f6\u00f6", u8"\u00fe", u8"\u02a0",       u8"\u0159",
    u8"\u0161",       u8"\u0167", u8"\u00fc\u00fc", u8"\u1e7d", u8"\u0175",       u8"\u1e8b",
    u8"\u00ff\u00ff", u8"\u017e"};
constexpr std::array<std::u8string_view, 26> upper{
    u8"\u00c1\u00c1", u8"\u0243", u8"\u00c7",       u8"\u010e", u8"\u00cb\u00cb", u8"\u0191",
    u8"\u011e",       u8"\u0126", u8"\u00cf\u00cf", u8"\u0134", u8"\u0136",       u8"\u013d",
    u8"\u1e40",       u8"\u00d1", u8"\u00d6\u00d6", u8"\u00de", u8"\u024a",       u8"\u0158",
    u8"\u0160",       u8"\u0166", u8"\u00dc\u00dc", u8"\u1e7c", u8"\u0174",       u8"\u1e8a",
    u8"\u0178\u0178", u8"\u017d"};

std::string_view bytes(std::u8string_view value)
{
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

std::size_t codepoint_width(std::string_view text, std::size_t index)
{
    const auto first = static_cast<unsigned char>(text[index]);
    const std::size_t width = first < 0x80 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
    return std::min(width, text.size() - index);
}

std::vector<std::string_view> split_codepoints(std::string_view text)
{
    std::vector<std::string_view> result;
    for (std::size_t i = 0; i < text.size();) {
        const auto width = codepoint_width(text, i);
        result.push_back(text.substr(i, width));
        i += width;
    }
    return result;
}

bool whitespace(std::string_view point)
{
    if (point.size() == 1)
        return point[0] == ' ' || (point[0] >= '\t' && point[0] <= '\r');
    for (const auto value :
         {u8"\u00a0", u8"\u1680", u8"\u2000", u8"\u2001", u8"\u2002", u8"\u2003", u8"\u2004",
          u8"\u2005", u8"\u2006", u8"\u2007", u8"\u2008", u8"\u2009", u8"\u200a", u8"\u2028",
          u8"\u2029", u8"\u202f", u8"\u205f", u8"\u3000", u8"\ufeff"})
        if (point == bytes(value))
            return true;
    return false;
}

std::string_view trim(std::string_view text)
{
    const auto points = split_codepoints(text);
    std::size_t begin = 0, end = points.size();
    while (begin < end && whitespace(points[begin]))
        ++begin;
    while (end > begin && whitespace(points[end - 1]))
        --end;
    if (begin == end)
        return {};
    return {points[begin].data(),
            static_cast<std::size_t>(points[end - 1].data() + points[end - 1].size() -
                                     points[begin].data())};
}

bool ascii_letter(char value)
{
    return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z');
}

bool name_character(char value)
{
    return ascii_letter(value) || (value >= '0' && value <= '9') || value == '_' || value == '-';
}

bool placeholder(std::string_view value)
{
    return !value.empty() && (ascii_letter(value[0]) || value[0] == '_') &&
           std::ranges::all_of(value, name_character);
}

bool rich_token(std::string_view value)
{
    value = trim(value);
    if (value.empty())
        return false;
    if (value[0] == '/')
        value.remove_prefix(1);
    // The existing rich-text recognition is prefix-based (not end-anchored).
    return !value.empty() && ascii_letter(value[0]);
}

std::optional<std::size_t> protected_end(const std::vector<std::string_view>& points,
                                         std::size_t index)
{
    const auto current = points[index];
    const auto next = index + 1 < points.size() ? points[index + 1] : std::string_view{};
    if ((current == "{" && next == "{") || (current == "}" && next == "}"))
        return index + 2;
    if (current == "[" && next == "[") {
        for (std::size_t i = index + 2; i + 1 < points.size(); ++i)
            if (points[i] == "]" && points[i + 1] == "]")
                return i + 2;
        return std::nullopt;
    }
    const auto close = current == "{"   ? "}"
                       : current == "&" ? ";"
                       : current == "<" ? ">"
                       : current == "[" ? "]"
                                        : "";
    if (*close == '\0')
        return std::nullopt;
    for (std::size_t i = index + 1; i < points.size(); ++i) {
        if (points[i] != close)
            continue;
        const auto* start = points[index].data() + points[index].size();
        auto body = std::string_view(start, static_cast<std::size_t>(points[i].data() - start));
        bool valid = false;
        if (current == "{")
            valid = placeholder(body);
        else if (current == "&") {
            static const std::regex entity(R"(^(#[0-9]+|#[xX][0-9a-fA-F]+|[A-Za-z][A-Za-z0-9]+)$)");
            valid = std::regex_match(body.begin(), body.end(), entity);
        } else if (current == "<") {
            body = trim(body);
            valid = !body.empty() && (body[0] == '!' || body[0] == '?' || body[0] == '/' ||
                                      body[0] == '_' || ascii_letter(body[0]));
        } else
            valid = rich_token(body);
        return valid ? std::optional(i + 1) : std::nullopt;
    }
    return std::nullopt;
}

std::string ascii_lower(std::string_view text)
{
    std::string result(text);
    for (auto& c : result)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return result;
}

std::optional<std::size_t> next_tag(std::string_view source, std::string_view folded,
                                    std::string_view tag, std::size_t from)
{
    auto index = folded.find(tag, from);
    while (index != std::string_view::npos) {
        const auto after = index + tag.size();
        if (after == source.size() || source[after] == '/' || source[after] == '>' ||
            whitespace(source.substr(after, codepoint_width(source, after))))
            return index;
        index = folded.find(tag, after);
    }
    return std::nullopt;
}

std::optional<std::size_t> tag_end(std::string_view source, std::size_t start)
{
    char quote = 0;
    for (auto i = start; i < source.size(); ++i) {
        const auto c = source[i];
        if (quote) {
            if (c == quote)
                quote = 0;
        } else if (c == '\'' || c == '"')
            quote = c;
        else if (c == '>')
            return i + 1;
    }
    return std::nullopt;
}

std::optional<std::string> rml_key(std::string_view tag)
{
    // Attribute spelling and quoted values follow the editor's nt-tr scan.
    static const std::regex pattern(R"nt(\bkey\s*=\s*(["'])(.*?)\1)nt", std::regex::icase);
    std::match_results<std::string_view::const_iterator> match;
    if (!std::regex_search(tag.begin(), tag.end(), match, pattern))
        return std::nullopt;
    const auto key = trim(tag.substr(static_cast<std::size_t>(match.position(2)),
                                     static_cast<std::size_t>(match.length(2))));
    return key.empty() ? std::nullopt : std::optional(std::string(key));
}
} // namespace

PseudoLocalizedText pseudo_localize_text(std::string_view source)
{
    const auto points = split_codepoints(source);
    PseudoLocalizedText result{std::string(bytes(u8"\u27e6"))};
    for (std::size_t i = 0; i < points.size();) {
        if (const auto end = protected_end(points, i)) {
            for (; i < *end; ++i)
                result.text += points[i];
            continue;
        }
        const auto point = points[i++];
        if (point.size() == 1 && ascii_letter(point[0])) {
            const bool capital = point[0] >= 'A' && point[0] <= 'Z';
            const auto transformed =
                (capital ? upper
                         : lower)[static_cast<std::size_t>(point[0] - (capital ? 'A' : 'a'))];
            result.text += bytes(transformed);
        } else {
            result.text += point;
        }
    }
    result.text += bytes(u8"\u27e7");
    return result;
}

std::vector<std::size_t> pseudo_localized_boundaries(std::string_view source, bool has_arguments,
                                                     core::TextMarkup markup)
{
    const auto before = core::authored_message_units(source, has_arguments, markup);
    const auto after =
        core::authored_message_units(pseudo_localize_text(source).text, has_arguments, markup);
    // Protected text is copied unchanged; otherwise only ASCII vowels become two units.
    std::vector<std::size_t> boundaries{1};
    for (const auto& unit : before) {
        const auto cursor = boundaries.back();
        const bool copied = cursor < after.size() && after[cursor] == unit;
        const bool doubled = !copied && std::string_view("AEIOUYaeiouy").find(unit.front()) !=
                                            std::string_view::npos;
        boundaries.push_back(cursor + (doubled ? 2 : 1));
    }
    return boundaries;
}

std::string pseudo_localize_rml_messages(std::string_view source,
                                         const std::map<std::string, std::string>& named_sources)
{
    const auto folded = ascii_lower(source);
    std::string output;
    std::size_t cursor = 0;
    while (cursor < source.size()) {
        const auto start = next_tag(source, folded, "<nt-tr", cursor);
        if (!start)
            break;
        const auto open_end = tag_end(source, *start);
        if (!open_end)
            break;
        const auto open = source.substr(*start, *open_end - *start);
        output += source.substr(cursor, *start - cursor);
        const auto key = rml_key(open);
        const auto named = key ? named_sources.find(*key) : named_sources.end();
        const auto tag_body = trim(open.substr(0, open.size() - 1));
        if (tag_body.ends_with('/')) {
            if (named == named_sources.end())
                output += open;
            else {
                output += tag_body.substr(0, tag_body.size() - 1);
                output += ">" + pseudo_localize_text(named->second).text + "</nt-tr>";
            }
            cursor = *open_end;
            continue;
        }
        const auto close = next_tag(source, folded, "</nt-tr", *open_end);
        const auto close_end = close ? tag_end(source, *close) : std::nullopt;
        if (!close || !close_end) {
            output += source.substr(*start);
            cursor = source.size();
            break;
        }
        if (key && named == named_sources.end())
            output += source.substr(*start, *close_end - *start);
        else {
            const auto content = key ? std::string_view(named->second)
                                     : source.substr(*open_end, *close - *open_end);
            output += open;
            output += pseudo_localize_text(content).text;
            output += source.substr(*close, *close_end - *close);
        }
        cursor = *close_end;
    }
    output += source.substr(cursor);
    return output;
}
} // namespace noveltea::authoring
