#include "yaml_codec.hpp"
#include "validation_work_instrumentation.hpp"

#include <jsoncons/json.hpp>
#include <jsoncons_ext/jsonpointer/jsonpointer.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <set>
#include <stdexcept>
#include <utility>

#include <libfyaml.h>

namespace noveltea::authoring {
namespace {
using Json = jsoncons::ojson;

struct SourceFailure : std::runtime_error {
    std::optional<std::size_t> offset;
    SourceFailure(std::string message, std::optional<std::size_t> at = std::nullopt)
        : std::runtime_error(std::move(message)), offset(at)
    {
    }
};

void validate_utf8(std::string_view bytes)
{
    for (std::size_t i = 0; i < bytes.size();) {
        const auto start = i;
        const auto lead = static_cast<unsigned char>(bytes[i++]);
        if (!lead)
            throw SourceFailure("NUL bytes are not permitted in YAML source.", start);
        if (lead < 0x80)
            continue;
        const int width = lead >= 0xc2 && lead <= 0xdf   ? 2
                          : lead >= 0xe0 && lead <= 0xef ? 3
                          : lead >= 0xf0 && lead <= 0xf4 ? 4
                                                         : 0;
        if (!width || start + static_cast<std::size_t>(width) > bytes.size())
            throw SourceFailure("Invalid UTF-8 in YAML source.", start);
        const auto second = static_cast<unsigned char>(bytes[i]);
        if (second < 0x80 || second > 0xbf || (lead == 0xe0 && second < 0xa0) ||
            (lead == 0xed && second > 0x9f) || (lead == 0xf0 && second < 0x90) ||
            (lead == 0xf4 && second > 0x8f))
            throw SourceFailure("Invalid UTF-8 in YAML source.", start);
        for (int consumed = 1; consumed < width; ++consumed) {
            const auto continuation = static_cast<unsigned char>(bytes[i++]);
            if (continuation < 0x80 || continuation > 0xbf)
                throw SourceFailure("Invalid UTF-8 in YAML source.", start);
        }
    }
}

std::string pointer_token(std::string_view value)
{
    std::string result;
    for (char c : value) {
        if (c == '~')
            result += "~0";
        else if (c == '/')
            result += "~1";
        else
            result += c;
    }
    return result;
}

std::vector<std::string> split_pointer(std::string_view pointer)
{
    if (pointer.empty())
        return {};
    if (pointer.front() != '/')
        throw SourceFailure("Expected an RFC 6901 source pointer.");
    std::vector<std::string> result;
    for (std::size_t i = 1; i <= pointer.size();) {
        const auto next = pointer.find('/', i);
        const auto end = next == std::string_view::npos ? pointer.size() : next;
        std::string part;
        for (std::size_t j = i; j < end; ++j) {
            if (pointer[j] != '~') {
                part += pointer[j];
            } else {
                if (++j == end || (pointer[j] != '0' && pointer[j] != '1'))
                    throw SourceFailure("Malformed RFC 6901 escape.");
                part += pointer[j] == '0' ? '~' : '/';
            }
        }
        result.push_back(std::move(part));
        if (end == pointer.size())
            break;
        i = end + 1;
    }
    return result;
}

std::optional<std::size_t> mark_offset(fy_token* token, bool end = false)
{
    const fy_mark* mark = end ? fy_token_end_mark(token) : fy_token_start_mark(token);
    if (!mark)
        return std::nullopt;
    return mark->input_pos;
}

std::size_t location(fy_node* node)
{
    return mark_offset(fy_node_get_start_token(node)).value_or(0);
}

bool has_wrong_yaml_version(std::string_view source) noexcept
{
    std::size_t pos = 0;
    while ((pos = source.find("%YAML", pos)) != std::string_view::npos) {
        if (pos == 0 || source[pos - 1] == '\n') {
            std::size_t i = pos + 5;
            const std::size_t ws_start = i;
            while (i < source.size() && (source[i] == ' ' || source[i] == '\t'))
                ++i;
            if (i > ws_start) {
                const bool is_1_2 =
                    source.substr(i).starts_with("1.2") &&
                    (i + 3 == source.size() || source[i + 3] == ' ' || source[i + 3] == '\t' ||
                     source[i + 3] == '\r' || source[i + 3] == '\n');
                if (!is_1_2)
                    return true;
            }
        }
        pos += 5;
    }
    return false;
}

bool ambiguous(std::string_view s) noexcept
{
    if (s.empty())
        return false;
    {
        const std::size_t start = (s[0] == '-' || s[0] == '+') ? 1 : 0;
        if (start + 1 < s.size() && s[start] == '0') {
            bool all_digits = true;
            for (std::size_t j = start + 1; j < s.size(); ++j) {
                if (s[j] < '0' || s[j] > '9') {
                    all_digits = false;
                    break;
                }
            }
            if (all_digits)
                return true;
        }
    }
    if (s.size() > 5)
        return false;
    char lower[5];
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        lower[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
    }
    const std::string_view v(lower, s.size());
    switch (v.size()) {
    case 1:
        return v == "y" || v == "n" || v == "~";
    case 2:
        return v == "no" || v == "on";
    case 3:
        return v == "yes" || v == "off";
    case 4:
        return v == "true" || v == "null" || v == ".inf" || v == ".nan";
    case 5:
        return v == "false";
    default:
        return false;
    }
}

bool json_number(std::string_view s) noexcept
{
    const auto is_digit = [](char c) noexcept { return c >= '0' && c <= '9'; };
    std::size_t i = 0;
    if (i < s.size() && s[i] == '-')
        ++i;
    if (i >= s.size())
        return false;
    if (s[i] == '0') {
        ++i;
    } else if (s[i] >= '1' && s[i] <= '9') {
        ++i;
        while (i < s.size() && is_digit(s[i]))
            ++i;
    } else {
        return false;
    }
    if (i < s.size() && s[i] == '.') {
        ++i;
        if (i >= s.size() || !is_digit(s[i]))
            return false;
        while (i < s.size() && is_digit(s[i]))
            ++i;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-'))
            ++i;
        if (i >= s.size() || !is_digit(s[i]))
            return false;
        while (i < s.size() && is_digit(s[i]))
            ++i;
    }
    return i == s.size();
}

bool other_number(std::string_view s) noexcept
{
    const auto is_digit = [](char c) noexcept { return c >= '0' && c <= '9'; };
    const auto is_hex = [](char c) noexcept {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    };
    std::size_t i = 0;
    if (i < s.size() && (s[i] == '-' || s[i] == '+'))
        ++i;
    if (i >= s.size())
        return false;
    if (s[i] == '.') {
        ++i;
        if (i >= s.size() || !is_digit(s[i]))
            return false;
        while (i < s.size() && is_digit(s[i]))
            ++i;
        return i == s.size();
    }
    if (s[i] == '0' && i + 2 < s.size() &&
        (s[i + 1] == 'x' || s[i + 1] == 'X' || s[i + 1] == 'o' || s[i + 1] == 'O' ||
         s[i + 1] == 'b' || s[i + 1] == 'B')) {
        std::size_t j = i + 2;
        while (j < s.size() && is_hex(s[j]))
            ++j;
        if (j == s.size())
            return true;
    }
    if (!is_digit(s[i]))
        return false;
    while (i < s.size() && is_digit(s[i]))
        ++i;
    if (i < s.size() && s[i] == '.') {
        ++i;
        while (i < s.size() && is_digit(s[i]))
            ++i;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-'))
            ++i;
        if (i >= s.size() || !is_digit(s[i]))
            return false;
        while (i < s.size() && is_digit(s[i]))
            ++i;
    }
    return i == s.size();
}

class Parsed {
public:
    explicit Parsed(std::string_view text) : source(text)
    {
        validate_utf8(source);
        // libfyaml tokens/documents can reference the parser's input storage. Both the input
        // and parser outlive the document until all token marks/comments have been consumed.
        fy_parse_cfg cfg{};
        cfg.flags = static_cast<fy_parse_cfg_flags>(FYPCF_QUIET | FYPCF_PARSE_COMMENTS |
                                                    FYPCF_DEFAULT_VERSION_1_2);
        parser = fy_parser_create(&cfg);
        if (!parser)
            throw SourceFailure("Could not create YAML parser.");
        // Errors are returned through the authoring diagnostics, not written to process stderr.
        // CLI --json requires stderr to remain empty even for malformed YAML.
        if (auto* diag = fy_parser_get_diag(parser)) {
            fy_diag_set_collect_errors(diag, true);
            fy_diag_unref(diag);
        } else {
            fy_parser_destroy(parser);
            parser = nullptr;
            throw SourceFailure("Could not configure YAML diagnostics.");
        }
        try {
            if (fy_parser_set_string(parser, source.data(), source.size()) != 0)
                throw SourceFailure("Could not read YAML input.");
            doc = fy_parse_load_document(parser);
            if (!doc || fy_parser_get_stream_error(parser))
                throw SourceFailure("Invalid YAML document.");
            if (auto* extra = fy_parse_load_document(parser)) {
                fy_parse_document_destroy(parser, extra);
                throw SourceFailure("Expected exactly one YAML document.");
            }
            if (fy_parser_get_stream_error(parser))
                throw SourceFailure("Invalid YAML stream.");
            // A 1.1 directive changes implicit type resolution and is never canonical.
            if (has_wrong_yaml_version(source))
                throw SourceFailure("Only YAML 1.2 documents are supported.", 0);
            if (!fy_document_root(doc))
                throw SourceFailure("Expected a YAML document root.");
        } catch (...) {
            if (doc) {
                fy_parse_document_destroy(parser, doc);
                doc = nullptr;
            }
            clear_collected_diagnostics();
            fy_parser_destroy(parser);
            parser = nullptr;
            throw;
        }
    }

    ~Parsed()
    {
        if (doc)
            fy_parse_document_destroy(parser, doc);
        if (parser) {
            clear_collected_diagnostics();
            fy_parser_destroy(parser);
        }
    }
    Parsed(const Parsed&) = delete;
    Parsed& operator=(const Parsed&) = delete;

    fy_node* root() const { return fy_document_root(doc); }
    fy_document* document() const { return doc; }
    std::string source;

private:
    void clear_collected_diagnostics()
    {
        // libfyaml's parser cleanup unrefs its diagnostic object but does not
        // drain collected errors before the final unref. Every malformed YAML
        // input can therefore leak error nodes and token references. Explicit
        // cleanup is required on both normal and constructor-failure paths.
        if (auto* diag = fy_parser_get_diag(parser)) {
            fy_diag_reset_error(diag);
            fy_diag_unref(diag);
        }
    }
    fy_parser* parser = nullptr;
    fy_document* doc = nullptr;
};

bool has_comment(fy_node* node)
{
    return node && (fy_node_get_comment(node, fycp_top) || fy_node_get_comment(node, fycp_right) ||
                    fy_node_get_comment(node, fycp_bottom));
}

bool contains_comment(fy_node* node)
{
    if (!node)
        return false;
    if (has_comment(node))
        return true;
    if (fy_node_is_mapping(node)) {
        void* previous = nullptr;
        while (auto* pair = fy_node_mapping_iterate(node, &previous))
            if (contains_comment(fy_node_pair_key(pair)) ||
                contains_comment(fy_node_pair_value(pair)))
                return true;
    } else if (fy_node_is_sequence(node)) {
        void* previous = nullptr;
        while (auto* child = fy_node_sequence_iterate(node, &previous))
            if (contains_comment(child))
                return true;
    }
    return false;
}

void validate_node_tag(fy_node* node)
{
    if (fy_node_is_alias(node) || fy_node_get_anchor(node))
        throw SourceFailure("YAML aliases and anchors are not supported.", location(node));
    if (auto* tag = fy_node_get_tag_token(node)) {
        const auto* value = fy_token_get_text0(tag);
        if (!value || (std::string_view(value) != "!!str" &&
                       std::string_view(value) != "tag:yaml.org,2002:str"))
            throw SourceFailure("Explicit YAML tags are not supported.", location(node));
    }
}

Json visit(fy_node* node, std::string_view path, std::vector<YamlSourceLocation>& locations,
           std::size_t depth = 0)
{
    if (depth > 128)
        throw SourceFailure("YAML nesting exceeds the native authoring limit.");
    if (!node)
        return Json::null();
    validate_node_tag(node);
    auto* first = fy_node_get_start_token(node);
    auto* last = fy_node_get_end_token(node);
    auto* start = fy_token_start_mark(first);
    auto* finish = fy_token_end_mark(last);
    locations.push_back(
        {std::string(path), start ? start->input_pos : 0, finish ? finish->input_pos : 0,
         start ? static_cast<std::size_t>(start->line + 1) : 0,
         start ? static_cast<std::size_t>(start->column + 1) : 0, has_comment(node)});
    if (fy_node_is_mapping(node)) {
        Json result = Json::object();
        std::set<std::string> keys;
        void* previous = nullptr;
        while (auto* pair = fy_node_mapping_iterate(node, &previous)) {
            auto* key = fy_node_pair_key(pair);
            if (!key || !fy_node_is_scalar(key))
                throw SourceFailure("YAML mapping keys must be strings.", location(key));
            validate_node_tag(key);
            const auto style = fy_node_get_style(key);
            std::size_t length = 0;
            const auto* text = fy_node_get_scalar(key, &length);
            const std::string name(text ? text : "", text ? length : 0);
            if (style == FYNS_PLAIN && !fy_node_get_tag_token(key) &&
                (json_number(name) || ambiguous(name)))
                throw SourceFailure("Quote numeric or ambiguous YAML mapping keys.", location(key));
            if (name == "<<" || name == "__proto__")
                throw SourceFailure("YAML merge and prototype keys are not supported.",
                                    location(key));
            if (!keys.insert(name).second)
                throw SourceFailure("Duplicate YAML mapping key: " + name, location(key));
            auto child_path = std::string(path) + "/" + pointer_token(name);
            result.insert_or_assign(
                name, visit(fy_node_pair_value(pair), child_path, locations, depth + 1));
            // The editor's comment ownership includes comments attached to mapping keys.
            if (has_comment(key)) {
                for (auto& value : locations)
                    if (value.path == child_path) {
                        value.has_comment = true;
                        break;
                    }
            }
        }
        return result;
    }
    if (fy_node_is_sequence(node)) {
        Json result = Json::array();
        void* previous = nullptr;
        std::size_t index = 0;
        while (auto* child = fy_node_sequence_iterate(node, &previous))
            result.push_back(visit(child, std::string(path) + "/" + std::to_string(index++),
                                   locations, depth + 1));
        return result;
    }
    std::size_t length = 0;
    const auto* raw = fy_node_get_scalar(node, &length);
    const std::string value(raw ? raw : "", raw ? length : 0);
    // The restricted profile admits !!str. It overrides implicit typing even for
    // plain scalars (e.g. !!str 123, !!str false, and !!str null).
    if (fy_node_get_tag_token(node))
        return Json(value);
    if (fy_node_get_style(node) != FYNS_PLAIN)
        return Json(value);
    if (value == "true")
        return Json(true);
    if (value == "false")
        return Json(false);
    if (value == "null" || value.empty())
        return Json::null();
    if (ambiguous(value))
        throw SourceFailure("Ambiguous plain YAML scalar must be quoted: " + value, location(node));
    if (json_number(value)) {
        try {
            Json number = Json::parse(value);
            if (number.is_double() && !std::isfinite(number.as<double>()))
                throw SourceFailure("YAML numbers must be finite.", location(node));
            return number;
        } catch (const SourceFailure&) {
            throw;
        } catch (const std::exception&) {
            throw SourceFailure("Invalid YAML numeric scalar.", location(node));
        }
    }
    if (other_number(value))
        throw SourceFailure("YAML numeric scalar is not a JSON number: " + value, location(node));
    return Json(value);
}

fy_node* find_node(fy_node* root, const std::vector<std::string>& parts)
{
    auto* node = root;
    for (const auto& part : parts) {
        if (!node)
            return nullptr;
        if (fy_node_is_mapping(node)) {
            node = fy_node_mapping_lookup_by_string(node, part.data(), part.size());
        } else if (fy_node_is_sequence(node)) {
            if (part.empty() || (part.size() > 1 && part.front() == '0') ||
                !std::all_of(part.begin(), part.end(),
                             [](unsigned char c) { return std::isdigit(c); }))
                throw SourceFailure("Invalid YAML sequence index.");
            auto index = static_cast<std::size_t>(std::stoull(part));
            void* previous = nullptr;
            fy_node* found = nullptr;
            for (std::size_t i = 0; i <= index; ++i) {
                found = fy_node_sequence_iterate(node, &previous);
                if (!found)
                    break;
            }
            node = found;
        } else {
            return nullptr;
        }
    }
    return node;
}

std::size_t start_of_line(std::string_view source, std::size_t position)
{
    auto previous = source.rfind('\n', position == 0 ? 0 : position - 1);
    return previous == std::string_view::npos ? 0 : previous + 1;
}

std::size_t after_line(std::string_view source, std::size_t position)
{
    const auto end = source.find('\n', position);
    return end == std::string_view::npos ? source.size() : end + 1;
}

fy_node_pair* mapping_pair(fy_node* parent, const std::string& key)
{
    return parent && fy_node_is_mapping(parent)
               ? fy_node_mapping_lookup_pair_by_string(parent, key.data(), key.size())
               : nullptr;
}

bool has_physical_comment(std::string_view source, fy_node* node, fy_node* key)
{
    if (contains_comment(node) || has_comment(key))
        return true;
    if (!node)
        return false;
    const auto last = mark_offset(fy_node_get_end_token(node), true);
    if (last) {
        auto end = after_line(source, *last);
        auto hash = source.find('#', *last);
        if (hash != std::string_view::npos && hash < end &&
            std::all_of(source.begin() + static_cast<std::ptrdiff_t>(*last),
                        source.begin() + static_cast<std::ptrdiff_t>(hash),
                        [](char c) { return c == ' ' || c == '\t'; }))
            return true;
    }
    // Root-leading prose is document metadata. Never mistake it for the first field's note.
    if (!key)
        return false;
    const auto at = mark_offset(fy_node_get_start_token(key));
    if (!at)
        return false;
    auto line = start_of_line(source, *at);
    const auto indent = *at - line;
    while (line > 0) {
        const auto previous = start_of_line(source, line - 1);
        if (line == previous)
            break;
        const auto content = source.find_first_not_of(' ', previous);
        if (content != previous + indent || content >= line || source[content] != '#')
            break;
        // A header before the very first root-level key does not belong to the key.
        if (indent == 0 && previous == 0)
            return false;
        return true;
    }
    return false;
}

std::string emit_source_value(const Json& value, fy_node* old)
{
    if (!value.is_string())
        return value.to_string(); // JSON flow syntax is a strict YAML 1.2 subset.
    const std::string plain = value.as<std::string>();
    if (old && fy_node_get_style(old) == FYNS_PLAIN && !plain.empty() && !ambiguous(plain) &&
        !json_number(plain) &&
        plain.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-@") ==
            std::string::npos)
        return plain;
    return value.to_string(); // Quote YAML-like strings, retaining their exact JSON meaning.
}

// A contiguous comment block belongs to the following field only at the field's
// indentation. The leading comment block of the first root key is document metadata.
std::size_t annotation_start(std::string_view source, std::size_t start, bool remove_leading)
{
    auto line_start = start_of_line(source, start);
    if (!remove_leading)
        return line_start;
    const auto column = start - line_start;
    while (line_start > 0) {
        const auto last_end = line_start - 1;
        const auto prev = last_end ? source.rfind('\n', last_end - 1) : std::string::npos;
        const auto prev_start = prev == std::string::npos ? 0 : prev + 1;
        const auto content = source.find_first_not_of(" \t", prev_start);
        if (content == std::string_view::npos || content >= line_start ||
            content != prev_start + column || source[content] != '#')
            break;
        line_start = prev_start;
    }
    return line_start;
}

void erase_comments(std::string& source, std::size_t start, std::size_t end, bool remove_leading)
{
    auto line_end = source.find('\n', end);
    if (line_end == std::string::npos)
        line_end = source.size();
    auto hash = source.find('#', end);
    if (hash != std::string::npos && hash < line_end &&
        std::all_of(source.begin() + static_cast<std::ptrdiff_t>(end),
                    source.begin() + static_cast<std::ptrdiff_t>(hash),
                    [](char c) { return c == ' ' || c == '\t'; })) {
        source.erase(end, line_end - end);
    }
    const auto leading = annotation_start(source, start, remove_leading);
    source.erase(leading, start_of_line(source, start) - leading);
}

bool is_first_root_key(fy_node* root, fy_node* parent, fy_node* key)
{
    if (!key || root != parent || !fy_node_is_mapping(root))
        return false;
    void* previous = nullptr;
    auto* first = fy_node_mapping_iterate(root, &previous);
    return first && fy_node_pair_key(first) == key;
}

// Reject edits that change any other field, container type, or array length.
// This protects against valid YAML that accidentally reparses with different structure.
bool same_outside_path(const Json& before, const Json& after, const std::vector<std::string>& parts,
                       YamlEditOperation operation, std::size_t depth = 0)
{
    if (depth == parts.size())
        return true;
    const auto& selected = parts[depth];
    if (before.is_object() && after.is_object()) {
        for (const auto& member : before.object_range()) {
            if (member.key() != selected &&
                (!after.contains(member.key()) || after.at(member.key()) != member.value()))
                return false;
        }
        for (const auto& member : after.object_range())
            if (member.key() != selected && !before.contains(member.key()))
                return false;
        if (depth + 1 == parts.size())
            return true;
        return before.contains(selected) && after.contains(selected) &&
               same_outside_path(before.at(selected), after.at(selected), parts, operation,
                                 depth + 1);
    }
    if (before.is_array() && after.is_array()) {
        if (selected.empty() || (selected.size() > 1 && selected.front() == '0') ||
            !std::all_of(selected.begin(), selected.end(),
                         [](unsigned char c) { return std::isdigit(c); }))
            return false;
        const auto index = std::stoull(selected);
        if (operation == YamlEditOperation::Add && depth + 1 == parts.size() &&
            index <= before.size() && after.size() == before.size() + 1) {
            for (std::size_t i = 0; i < before.size(); ++i)
                if (before.at(i) != after.at(i < index ? i : i + 1))
                    return false;
            return true;
        }
        if (index >= before.size())
            return false;
        if (operation == YamlEditOperation::Remove && depth + 1 == parts.size() &&
            before.size() == after.size() + 1) {
            for (std::size_t i = 0; i < after.size(); ++i)
                if (after.at(i) != before.at(i < index ? i : i + 1))
                    return false;
            return true;
        }
        if (before.size() != after.size())
            return false;
        for (std::size_t i = 0; i < before.size(); ++i)
            if (i != index && before.at(i) != after.at(i))
                return false;
        return depth + 1 == parts.size() ||
               same_outside_path(before.at(index), after.at(index), parts, operation, depth + 1);
    }
    return false;
}

const Json* json_at_path(const Json& root, const std::vector<std::string>& parts)
{
    const Json* current = &root;
    for (const auto& part : parts) {
        if (current->is_object() && current->contains(part)) {
            current = &current->at(part);
        } else if (current->is_array() && !part.empty() &&
                   std::all_of(part.begin(), part.end(),
                               [](unsigned char c) { return std::isdigit(c); })) {
            const auto index = std::stoull(part);
            if (index >= current->size())
                return nullptr;
            current = &current->at(index);
        } else {
            return nullptr;
        }
    }
    return current;
}

// Permit surgical edits to single-line flow mappings without changing the
// spelling of any other entry. More complex or commented flow mappings stay
// protected by the comment-aware preflight boundary.
std::string edit_plain_flow_mapping(std::string_view source, fy_node* parent, fy_node_pair* pair,
                                    std::string_view name, const std::optional<Json>& replacement)
{
    if (!parent || fy_node_get_style(parent) != FYNS_FLOW || contains_comment(parent) ||
        has_physical_comment(source, parent, nullptr))
        throw SourceFailure("Cannot safely edit an annotated YAML flow mapping.");
    const auto start = mark_offset(fy_node_get_start_token(parent));
    const auto end = mark_offset(fy_node_get_end_token(parent), true);
    if (!start || !end || *end > source.size() || *end <= *start + 1 || source[*start] != '{' ||
        source[*end - 1] != '}' ||
        source.substr(*start, *end - *start).find_first_of("\r\n") != std::string_view::npos)
        throw SourceFailure("Cannot safely edit a multiline YAML flow mapping.");

    std::string result(source);
    if (replacement) {
        if (pair)
            throw SourceFailure("YAML flow insertion target already exists.");
        const auto inner = source.substr(*start + 1, *end - *start - 2);
        const bool empty = inner.find_first_not_of(" \t") == std::string_view::npos;
        result.insert(*end - 1, std::string(empty ? "" : ", ") + Json(name).to_string() + ": " +
                                    emit_source_value(*replacement, nullptr));
        return result;
    }
    if (!pair)
        throw SourceFailure("YAML flow removal target does not exist.");

    const auto key_begin = [&](fy_node_pair* entry) {
        auto* key = fy_node_pair_key(entry);
        auto pos = mark_offset(fy_node_get_start_token(key));
        if (!pos)
            throw SourceFailure("Cannot locate YAML flow mapping key.");
        const auto style = fy_node_get_style(key);
        const char quote = style == FYNS_DOUBLE_QUOTED   ? '"'
                           : style == FYNS_SINGLE_QUOTED ? '\''
                                                         : '\0';
        if (quote && *pos > 0 && source[*pos - 1] == quote)
            --*pos;
        return *pos;
    };
    const auto value_end = [&](fy_node_pair* entry) {
        auto* value = fy_node_pair_value(entry);
        auto pos = mark_offset(fy_node_get_end_token(value), true);
        if (!pos)
            throw SourceFailure("Cannot locate YAML flow mapping value.");
        const auto style = fy_node_get_style(value);
        const char quote = style == FYNS_DOUBLE_QUOTED   ? '"'
                           : style == FYNS_SINGLE_QUOTED ? '\''
                                                         : '\0';
        if (fy_node_is_scalar(value) && quote && *pos < source.size() && source[*pos] == quote)
            ++*pos;
        return *pos;
    };
    const auto separator = [&](std::size_t from, std::size_t to) {
        if (from >= to || to > source.size())
            throw SourceFailure("Cannot locate YAML flow entry separator.");
        const auto comma = source.find(',', from);
        if (comma == std::string_view::npos || comma >= to)
            throw SourceFailure("Cannot locate YAML flow entry separator.");
        for (auto i = from; i < to; ++i)
            if (i != comma && source[i] != ' ' && source[i] != '\t')
                throw SourceFailure("Cannot safely edit a complex YAML flow mapping.");
        return comma;
    };
    void* cursor = nullptr;
    fy_node_pair* previous = nullptr;
    fy_node_pair* next = nullptr;
    bool found = false;
    while (auto* current = fy_node_mapping_iterate(parent, &cursor)) {
        if (found) {
            next = current;
            break;
        }
        if (current == pair)
            found = true;
        else
            previous = current;
    }
    if (!found)
        throw SourceFailure("Cannot locate YAML flow entry.");
    const auto from_key = key_begin(pair);
    const auto through_value = value_end(pair);
    if (from_key <= *start || through_value >= *end || from_key >= through_value)
        throw SourceFailure("Invalid YAML flow entry span.");
    if (previous) {
        const auto comma = separator(value_end(previous), from_key);
        result.erase(comma, through_value - comma);
    } else if (next) {
        const auto comma = separator(through_value, key_begin(next));
        result.erase(from_key, comma + 1 - from_key);
    } else {
        result.erase(from_key, through_value - from_key);
    }
    return result;
}

std::string apply_one(std::string_view source, const YamlValueEdit& edit)
{
    Parsed parsed(source);
    std::vector<YamlSourceLocation> locations;
    auto before = visit(parsed.root(), "", locations);
    const auto parts = split_pointer(edit.path);
    if (parts.empty())
        throw SourceFailure("Replace a selected YAML field rather than the document root.");
    const std::vector<std::string> parent_path(parts.begin(), parts.end() - 1);
    auto* parent = find_node(parsed.root(), parent_path);
    auto* pair = mapping_pair(parent, parts.back());
    auto* key = pair ? fy_node_pair_key(pair) : nullptr;
    auto* node = find_node(parsed.root(), parts);
    const bool remove_leading = key && !is_first_root_key(parsed.root(), parent, key);
    const auto replacement =
        edit.operation == YamlEditOperation::Remove ? Json::null() : Json::parse(edit.value_json);
    const auto default_value = edit.omission_default_json
                                   ? std::optional<Json>(Json::parse(*edit.omission_default_json))
                                   : std::nullopt;
    if (edit.operation == YamlEditOperation::Add && parent && fy_node_is_sequence(parent)) {
        const auto raw_index = std::stoull(parts.back());
        const auto count = static_cast<std::size_t>(fy_node_sequence_item_count(parent));
        if (raw_index > count)
            throw SourceFailure("YAML sequence insertion index is out of range.");
        const auto index = static_cast<std::size_t>(raw_index);
        if (fy_node_get_style(parent) == FYNS_FLOW) {
            if (contains_comment(parent))
                throw SourceFailure("Cannot insert into a commented flow sequence.");
            auto* array = find_node(parsed.root(), parent_path);
            const auto start = mark_offset(fy_node_get_start_token(array));
            const auto end = mark_offset(fy_node_get_end_token(array), true);
            if (!start || !end || *end > source.size() || *start >= *end)
                throw SourceFailure("Cannot locate YAML flow sequence.");
            Json values = Json::array();
            void* cursor = nullptr;
            std::size_t i = 0;
            while (auto* item = fy_node_sequence_iterate(parent, &cursor)) {
                if (i++ == index)
                    values.push_back(replacement);
                std::vector<YamlSourceLocation> ignored;
                values.push_back(visit(item, "", ignored));
            }
            if (index == count)
                values.push_back(replacement);
            std::string result(source);
            result.replace(*start, *end - *start, values.to_string());
            return result;
        }
        if (count == 0)
            throw SourceFailure("Cannot locate an empty block sequence.");
        void* cursor = nullptr;
        fy_node* anchor = nullptr;
        for (std::size_t i = 0; i <= std::min(index, count - 1); ++i)
            anchor = fy_node_sequence_iterate(parent, &cursor);
        const auto head = mark_offset(fy_node_get_start_token(anchor));
        if (!head)
            throw SourceFailure("Cannot locate YAML sequence insertion anchor.");
        const auto line = start_of_line(source, *head);
        const auto dash = source.find_first_not_of(' ', line);
        if (dash == std::string_view::npos || dash >= source.size() || source[dash] != '-' ||
            dash > *head ||
            (dash + 1 < source.size() && source[dash + 1] != ' ' && source[dash + 1] != '\n'))
            throw SourceFailure("Cannot locate YAML sequence item marker.");
        const auto indent = dash - line;
        auto at = annotation_start(source, dash, true);
        if (index == count) {
            at = after_line(source, *head);
            while (at < source.size()) {
                const auto next = source.find_first_not_of(' ', at);
                if (next == std::string_view::npos || next - at <= indent)
                    break;
                at = after_line(source, at);
            }
        }
        std::string inserted(indent, ' ');
        inserted += "- " + emit_source_value(replacement, nullptr) + "\n";
        if (at == source.size() && !source.empty() && source.back() != '\n')
            inserted.insert(0, "\n");
        std::string result(source);
        result.insert(at, inserted);
        return result;
    }
    if (!node) {
        if (edit.operation == YamlEditOperation::Remove ||
            edit.operation == YamlEditOperation::Replace)
            throw SourceFailure("YAML edit target does not exist: " + edit.path);
        // This is an explicit sparse omission, not an implicit JSON null.
        if (default_value && replacement == *default_value)
            return std::string(source);
        if (!parent || !fy_node_is_mapping(parent))
            throw SourceFailure("YAML edit path has no mapping owner: " + edit.path);
        if (fy_node_get_style(parent) == FYNS_FLOW)
            return edit_plain_flow_mapping(source, parent, nullptr, parts.back(), replacement);
        void* previous = nullptr;
        fy_node_pair* first = fy_node_mapping_iterate(parent, &previous);
        if (!first)
            throw SourceFailure("Insertion into an empty block mapping requires an explicit map.");
        fy_node_pair* last = first;
        while (auto* next = fy_node_mapping_iterate(parent, &previous))
            last = next;
        auto* last_value = fy_node_pair_value(last);
        auto end = mark_offset(fy_node_get_end_token(last_value), true);
        auto* first_key = fy_node_pair_key(first);
        auto first_at = mark_offset(fy_node_get_start_token(first_key));
        if (!end || !first_at || *end > source.size())
            throw SourceFailure("Cannot locate block mapping insertion boundary.");
        // Only block containers end at the following sibling's token.
        // Scalars and compact flow containers end on their own physical line.
        // Appending before a final flow value changes ordered source identity.
        const bool block_container =
            !fy_node_is_scalar(last_value) && (fy_node_get_style(last_value) == FYNS_BLOCK ||
                                               fy_node_get_style(last_value) == FYNS_ANY);
        auto at = block_container ? (*end == source.size() ? *end : start_of_line(source, *end))
                                  : after_line(source, *end);
        const auto indent = *first_at - start_of_line(source, *first_at);
        std::string added(indent, ' ');
        const auto& name = parts.back();
        if (name.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.") !=
                std::string::npos ||
            name.empty() || ambiguous(name) || json_number(name))
            added += Json(name).to_string();
        else
            added += name;
        added += ": " + emit_source_value(replacement, nullptr) + "\n";
        std::string result(source);
        if (at == source.size() && !source.empty() && source.back() != '\n')
            added.insert(0, "\n");
        result.insert(at, added);
        return result;
    }
    Json previous = before;
    for (const auto& part : parts) {
        if (previous.is_object() && previous.contains(part)) {
            Json child = previous.at(part);
            previous = std::move(child);
        } else if (previous.is_array()) {
            Json child = previous.at(static_cast<std::size_t>(std::stoull(part)));
            previous = std::move(child);
        } else
            throw SourceFailure("YAML edit path has no source value.");
    }
    // A default-valued field still needs to pass through the omission branch.
    // Otherwise an Upsert(default, omission_default=default) silently does nothing.
    if (previous == replacement && edit.operation != YamlEditOperation::Remove &&
        !edit.omission_default_json)
        return std::string(source);
    const bool commented = has_physical_comment(source, node, key);
    if (edit.operation == YamlEditOperation::Remove) {
        if (!pair && parent && fy_node_is_sequence(parent)) {
            const auto head = mark_offset(fy_node_get_start_token(node));
            if (!head)
                throw SourceFailure("Cannot locate the source-backed sequence item.");
            const auto first_line = start_of_line(source, *head);
            const auto dash = source.find_first_not_of(' ', first_line);
            if (dash == std::string_view::npos || dash >= source.size() || source[dash] != '-' ||
                dash > *head ||
                (dash + 1 < source.size() && source[dash + 1] != ' ' && source[dash + 1] != '\n'))
                throw SourceFailure("Cannot safely identify a YAML sequence item marker.");
            const auto indent = dash - first_line;
            auto end = after_line(source, *head);
            while (end < source.size()) {
                const auto nonspace = source.find_first_not_of(' ', end);
                if (nonspace == std::string_view::npos)
                    break;
                if (nonspace == end || source[nonspace] == '\n' || source[nonspace] == '\r') {
                    end = after_line(source, end);
                    continue;
                }
                if (nonspace - end <= indent)
                    break;
                end = after_line(source, end);
            }
            if (commented && edit.comments == YamlCommentDisposition::Keep)
                throw SourceFailure("Removing an annotated YAML sequence item requires review.");
            if (edit.comments == YamlCommentDisposition::Keep &&
                source.substr(first_line, end - first_line).find('#') != std::string_view::npos)
                throw SourceFailure("Removing a commented YAML sequence item requires review.");
            std::string result(source);
            if (fy_node_sequence_item_count(parent) == 1) {
                const std::vector<std::string> grandparent_path(parts.begin(), parts.end() - 2);
                auto* grandparent = find_node(parsed.root(), grandparent_path);
                auto* owner_pair = mapping_pair(grandparent, parts[parts.size() - 2]);
                if (!owner_pair ||
                    has_physical_comment(source, parent, fy_node_pair_key(owner_pair)))
                    throw SourceFailure("Cannot replace a commented YAML sequence owner.");
                const auto owner_key =
                    mark_offset(fy_node_get_start_token(fy_node_pair_key(owner_pair)));
                if (!owner_key)
                    throw SourceFailure("Cannot locate the emptying sequence owner.");
                const auto owner_line = start_of_line(source, *owner_key);
                std::string prefix(source.substr(owner_line, *owner_key - owner_line));
                prefix += parts[parts.size() - 2] + ": []\n";
                result.replace(owner_line, end - owner_line, prefix);
            } else {
                result.erase(first_line, end - first_line);
            }
            return result;
        }
        if (pair && parent && fy_node_get_style(parent) == FYNS_FLOW)
            return edit_plain_flow_mapping(source, parent, pair, parts.back(), std::nullopt);
        if (!pair || !parent)
            throw SourceFailure("Cannot safely remove a non-mapping YAML entry.");
        if (commented && edit.comments == YamlCommentDisposition::Keep)
            throw SourceFailure("Removing an annotated field requires Remove disposition.");
        const auto key_at = mark_offset(fy_node_get_start_token(key));
        const auto finish = mark_offset(fy_node_get_end_token(node), true);
        if (!key_at || !finish || *finish > source.size())
            throw SourceFailure("Cannot locate the mapping field's source span.");
        auto end = after_line(source, *finish);
        if (start_of_line(source, *key_at) != start_of_line(source, *finish)) {
            // Block container end marks identify the next sibling (or EOF).
            // Do not consume that sibling's physical line or indentation.
            if (fy_node_is_scalar(node) ||
                (fy_node_get_style(node) != FYNS_BLOCK && fy_node_get_style(node) != FYNS_ANY))
                throw SourceFailure("Removing a multi-line YAML mapping field is unsupported.");
            if (*finish == source.size()) {
                end = *finish;
            } else {
                end = start_of_line(source, *finish);
                const auto indent = source.substr(end, *finish - end);
                if (indent.find_first_not_of(" \t") != std::string_view::npos)
                    throw SourceFailure("Cannot safely identify the following YAML sibling.");
            }
        }
        const auto leading = annotation_start(
            source, *key_at, edit.comments == YamlCommentDisposition::Remove && remove_leading);
        const auto line_start = start_of_line(source, *key_at);
        const auto prefix = source.substr(line_start, *key_at - line_start);
        const auto dash = prefix.find_first_not_of(" \t");
        const bool sequence_entry =
            dash != std::string_view::npos && prefix[dash] == '-' &&
            prefix.find_first_not_of(" \t", dash + 1) == std::string_view::npos;
        std::string result(source);
        if (sequence_entry) {
            if (leading != line_start)
                throw SourceFailure("Cannot remove annotations preceding a sequence marker.");
            void* cursor = nullptr;
            std::size_t members = 0;
            while (fy_node_mapping_iterate(parent, &cursor))
                ++members;
            std::string retained = std::string(prefix.substr(0, dash + 1));
            if (members == 1)
                retained += " {}";
            if (end > line_start && source[end - 1] == '\n')
                retained += '\n';
            result.replace(line_start, end - line_start, retained);
        } else {
            result.erase(leading, end - leading);
        }
        return result;
    }
    if (default_value && replacement == *default_value && pair &&
        (edit.comments == YamlCommentDisposition::Remove || !commented)) {
        if (parent && fy_node_get_style(parent) == FYNS_FLOW)
            return edit_plain_flow_mapping(source, parent, pair, parts.back(), std::nullopt);
        const auto key_at = mark_offset(fy_node_get_start_token(key));
        const auto last = mark_offset(fy_node_get_end_token(node), true);
        if (!key_at || !last || start_of_line(source, *key_at) != start_of_line(source, *last))
            throw SourceFailure(
                "Cannot omit a multi-line YAML default without source reconciliation.");
        const auto line_start = start_of_line(source, *key_at);
        const auto leading = annotation_start(
            source, *key_at, edit.comments == YamlCommentDisposition::Remove && remove_leading);
        // If the key starts a sequence mapping entry, the dash belongs to the
        // sequence, not the field. Preserve it so the item stays a mapping.
        const auto prefix = source.substr(line_start, *key_at - line_start);
        const auto dash = prefix.find_first_not_of(" \t");
        const bool sequence_entry =
            dash != std::string_view::npos && prefix[dash] == '-' &&
            prefix.find_first_not_of(" \t", dash + 1) == std::string_view::npos;
        std::string result(source);
        if (sequence_entry) {
            if (leading != line_start)
                throw SourceFailure("Cannot remove annotations preceding a sequence marker.");
            void* previous_pair = nullptr;
            std::size_t members = 0;
            while (fy_node_mapping_iterate(parent, &previous_pair))
                ++members;
            auto kept = std::string(prefix.substr(0, dash + 1));
            if (members == 1)
                kept += " {}";
            const auto line_end = after_line(source, *last);
            if (line_end > *last && source[line_end - 1] == '\n')
                kept += '\n';
            result.replace(line_start, after_line(source, *last) - line_start, kept);
        } else {
            // When the field was the sole entry of a block mapping, simply
            // erasing its line changes `owner: { field: default }` into
            // `owner: null` (the remaining bare `owner:`). Keep the source
            // container as an explicit empty mapping; the schema may still
            // normalize its omitted child to the same declared default.
            void* cursor = nullptr;
            std::size_t siblings = 0;
            while (parent && fy_node_mapping_iterate(parent, &cursor))
                ++siblings;
            if (siblings == 1 && parts.size() >= 2) {
                const std::vector<std::string> grandparent_path(parts.begin(), parts.end() - 2);
                auto* grandparent = find_node(parsed.root(), grandparent_path);
                auto* owner_pair = mapping_pair(grandparent, parts[parts.size() - 2]);
                auto* owner_key = owner_pair ? fy_node_pair_key(owner_pair) : nullptr;
                const auto owner_mark =
                    owner_key ? mark_offset(fy_node_get_start_token(owner_key)) : std::nullopt;
                if (!owner_mark || has_physical_comment(source, parent, owner_key) ||
                    contains_comment(parent))
                    throw SourceFailure("Cannot collapse a commented YAML mapping owner.");
                const auto owner_line = start_of_line(source, *owner_mark);
                const auto owner_prefix = source.substr(owner_line, *owner_mark - owner_line);
                std::string empty_owner(owner_prefix);
                empty_owner += parts[parts.size() - 2] + ": {}";
                const auto end = after_line(source, *last);
                if (end > *last && source[end - 1] == '\n')
                    empty_owner += '\n';
                result.replace(owner_line, end - owner_line, empty_owner);
            } else {
                result.erase(leading, after_line(source, *last) - leading);
            }
        }
        return result;
    }
    auto start = mark_offset(fy_node_get_start_token(node));
    auto finish = mark_offset(fy_node_get_end_token(node), true);
    if (!start || !finish || *finish < *start || *finish > source.size())
        throw SourceFailure("YAML edit has no safe physical source span.");
    // libfyaml scalar marks exclude surrounding quote delimiters. Replacing only
    // the inner content would emit JSON quotes *inside* the existing YAML quotes.
    if (fy_node_is_scalar(node)) {
        const auto style = fy_node_get_style(node);
        const char quote = style == FYNS_DOUBLE_QUOTED   ? '"'
                           : style == FYNS_SINGLE_QUOTED ? '\''
                                                         : '\0';
        if (quote && *start > 0 && *finish < source.size() && source[*start - 1] == quote &&
            source[*finish] == quote) {
            --*start;
            ++*finish;
        }
    }
    // Replacing an annotated subtree would silently discard its nested comments. Require
    // fine-grained child edits instead (or an explicit future structural reconciliation).
    if (!fy_node_is_scalar(node) && contains_comment(node))
        throw SourceFailure("Cannot replace a commented YAML subtree as one value.", *start);
    std::string result(source);
    auto encoded = emit_source_value(replacement, node);
    if (edit.canonical_root_flow) {
        if (parts.size() != 1 || !replacement.is_object() || fy_node_get_style(node) != FYNS_FLOW)
            throw SourceFailure("Canonical flow replacement requires a root flow mapping value.");
        // Format a standalone value at the same indentation as the actual
        // root mapping. The surrounding source and annotations stay intact.
        const std::string prefix = "value: ";
        const auto formatted = format_yaml_source(prefix + encoded + "\n");
        if (!formatted.accepted || !formatted.source.starts_with(prefix) ||
            !formatted.source.ends_with('\n'))
            throw SourceFailure("Cannot format canonical flow mapping replacement.");
        encoded =
            formatted.source.substr(prefix.size(), formatted.source.size() - prefix.size() - 1);
    }
    // The end mark of a block mapping/sequence can point to the following
    // sibling's token. When replacing its entire multi-line value with a
    // compact JSON-flow value, preserve the consumed line boundary rather
    // than joining the flow value to that sibling's key.
    if (!fy_node_is_scalar(node) &&
        (fy_node_get_style(node) == FYNS_BLOCK || fy_node_get_style(node) == FYNS_ANY) &&
        source.substr(*start, *finish - *start).find('\n') != std::string_view::npos &&
        !encoded.ends_with('\n')) {
        const auto next_line_start = start_of_line(source, *finish);
        const auto indent = source.substr(next_line_start, *finish - next_line_start);
        if (!std::all_of(indent.begin(), indent.end(),
                         [](char c) { return c == ' ' || c == '\t'; }))
            throw SourceFailure("Cannot safely retain the following YAML sibling's indent.");
        encoded += source.substr(*start, *finish - *start).find("\r\n") != std::string_view::npos
                       ? "\r\n"
                       : "\n";
        encoded += indent;
    }
    result.replace(*start, *finish - *start, encoded);
    if (edit.comments == YamlCommentDisposition::Remove) {
        const auto key_start = key ? mark_offset(fy_node_get_start_token(key)) : start;
        erase_comments(result, key_start.value_or(*start), *start + encoded.size(), remove_leading);
    }
    return result;
}

YamlSourceResult failure(std::string_view input, std::string message,
                         std::optional<std::size_t> offset = std::nullopt)
{
    YamlSourceResult result;
    result.source = input;
    result.error = std::move(message);
    result.error_offset = offset;
    return result;
}
} // namespace

namespace {
thread_local YamlDecodeCache* active_decode_cache = nullptr;
constexpr std::size_t max_cached_yaml_bytes = 16 * 1024 * 1024;
} // namespace

ScopedYamlDecodeCache::ScopedYamlDecodeCache(YamlDecodeCache& cache) noexcept
    : previous_(std::exchange(active_decode_cache, &cache))
{
}

ScopedYamlDecodeCache::~ScopedYamlDecodeCache() { active_decode_cache = previous_; }

YamlSourceResult open_yaml_source(std::string_view source)
{
    if (active_decode_cache) {
        const auto found = active_decode_cache->results.find(source);
        if (found != active_decode_cache->results.end())
            return found->second;
    }
    count_validation_work<WorkCounter::ParsedYaml>();
    YamlSourceResult result;
    try {
        Parsed parsed(source);
        result.source = source;
        result.source_json = visit(parsed.root(), "", result.locations).to_string();
        result.accepted = true;
    } catch (const SourceFailure& e) {
        result = failure(source, e.what(), e.offset);
    } catch (const std::exception& e) {
        result = failure(source, e.what());
    }
    if (active_decode_cache && source.size() <= max_cached_yaml_bytes) {
        auto& cache = *active_decode_cache;
        if (cache.input_bytes + source.size() > max_cached_yaml_bytes) {
            cache.results.clear();
            cache.input_bytes = 0;
        }
        auto [it, inserted] = cache.results.try_emplace(std::string(source), result);
        if (inserted)
            cache.input_bytes += source.size();
    }
    return result;
}

YamlSourceResult edit_yaml_source(std::string_view source, const std::vector<YamlValueEdit>& edits)
{
    auto current = open_yaml_source(source);
    if (!current.accepted)
        return current;
    try {
        // Atomic batch: no partial result is published if any edit or reopen fails.
        std::string text(source);
        for (const auto& edit : edits) {
            const auto before = open_yaml_source(text);
            text = apply_one(text, edit);
            auto checked = open_yaml_source(text);
            if (!checked.accepted)
                throw SourceFailure("Edited YAML cannot be reopened: " + checked.error,
                                    checked.error_offset);
            const auto parts = split_pointer(edit.path);
            const auto old_json = Json::parse(before.source_json);
            const auto new_json = Json::parse(checked.source_json);
            if (!same_outside_path(old_json, new_json, parts, edit.operation))
                throw SourceFailure("YAML edit changed an unrelated value or container type.");
            const auto replacement = edit.operation == YamlEditOperation::Remove
                                         ? Json::null()
                                         : Json::parse(edit.value_json);
            const auto* final_value = json_at_path(new_json, parts);
            if (edit.operation == YamlEditOperation::Remove) {
                if (parts.size() > 1) {
                    const auto parent_parts =
                        std::vector<std::string>(parts.begin(), parts.end() - 1);
                    const auto* array_before = json_at_path(old_json, parent_parts);
                    const auto* array_after = json_at_path(new_json, parent_parts);
                    if (array_before && array_after && array_before->is_array() &&
                        array_after->is_array() && array_before->size() == array_after->size() + 1)
                        continue;
                }
                if (final_value)
                    throw SourceFailure("YAML removal still contains the selected field.");
                continue;
            }
            if (final_value) {
                if (*final_value != replacement)
                    throw SourceFailure("YAML edit did not produce the requested value.");
            } else if (!edit.omission_default_json ||
                       replacement != Json::parse(*edit.omission_default_json)) {
                throw SourceFailure("YAML edit unexpectedly removed the selected value.");
            }
        }
        return open_yaml_source(text);
    } catch (const SourceFailure& e) {
        return failure(source, e.what(), e.offset);
    } catch (const std::exception& e) {
        return failure(source, e.what());
    }
}

YamlSourceResult format_yaml_source(std::string_view source)
{
    const auto initial = open_yaml_source(source);
    if (!initial.accepted)
        return initial;
    try {
        Parsed parsed(source);
        auto* buffer = fy_emit_document_to_string(
            parsed.document(), static_cast<fy_emitter_cfg_flags>(
                                   FYECF_MODE_ORIGINAL | FYECF_INDENT_2 | FYECF_WIDTH_INF |
                                   FYECF_OUTPUT_COMMENTS | FYECF_STRIP_DOC));
        if (!buffer)
            throw SourceFailure("Native YAML formatter could not emit its source document.");
        std::string formatted(buffer);
        free(buffer);
        // The authoritative JS YAML writer emits indented block sequences
        // under mapping values ("key:\n  - value"). libfyaml emits valid
        // but indentless sequences ("key:\n- value"). Normalize that one
        // syntactic choice without touching scalar content or comment text.
        std::vector<std::string> lines;
        for (std::size_t at = 0; at < formatted.size();) {
            const auto end = formatted.find('\n', at);
            lines.push_back(
                formatted.substr(at, (end == formatted.npos ? formatted.size() : end) - at));
            at = end == formatted.npos ? formatted.size() : end + 1;
        }
        const auto indent = [](const std::string& line) {
            return static_cast<std::size_t>(
                std::distance(line.begin(), std::find_if(line.begin(), line.end(),
                                                         [](char ch) { return ch != ' '; })));
        };
        std::vector<std::size_t> shift(lines.size(), 0);
        for (std::size_t i = 0; i + 1 < lines.size(); ++i) {
            const auto& line = lines[i];
            const auto pos = line.find_last_not_of(" \t\r");
            if (pos == std::string::npos || line[pos] != ':')
                continue;
            const auto parent_indent = indent(line);
            std::size_t next = i + 1;
            while (next < lines.size() &&
                   (lines[next].empty() ||
                    lines[next].find_first_not_of(" \t\r") == std::string::npos))
                ++next;
            if (next == lines.size() || indent(lines[next]) != parent_indent ||
                !lines[next].substr(parent_indent).starts_with("- "))
                continue;
            for (std::size_t j = next; j < lines.size(); ++j) {
                if (!lines[j].empty() && lines[j].find_first_not_of(" \t\r") != std::string::npos) {
                    const auto level = indent(lines[j]);
                    if (level < parent_indent ||
                        (level == parent_indent && !lines[j].substr(level).starts_with("- ") &&
                         !lines[j].substr(level).starts_with("#")))
                        break;
                }
                shift[j] += 2;
            }
        }
        formatted.clear();
        for (std::size_t i = 0; i < lines.size(); ++i) {
            formatted.append(shift[i], ' ');
            formatted += lines[i];
            formatted += '\n';
        }
        // The existing YAML writer attaches a mapping-key comment immediately
        // before the nested value when it formats a block mapping. libfyaml
        // instead keeps that same comment to the right of the parent colon.
        // Both have identical parsed data but only the former is CLI parity.
        lines.clear();
        for (std::size_t at = 0; at < formatted.size();) {
            const auto end = formatted.find('\n', at);
            lines.push_back(
                formatted.substr(at, (end == formatted.npos ? formatted.size() : end) - at));
            at = end == formatted.npos ? formatted.size() : end + 1;
        }
        for (std::size_t i = 0; i + 1 < lines.size(); ++i) {
            const auto marker = lines[i].find('#');
            if (marker == std::string::npos)
                continue;
            auto prefix = lines[i].substr(0, marker);
            while (!prefix.empty() && prefix.back() == ' ')
                prefix.pop_back();
            if (prefix.empty() || prefix.back() != ':')
                continue;
            const auto parent_indent = indent(lines[i]);
            const auto child_indent = indent(lines[i + 1]);
            if (child_indent <= parent_indent || lines[i + 1].empty())
                continue;
            auto comment = lines[i].substr(marker);
            lines[i] = std::move(prefix);
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(i + 1),
                         std::string(child_indent, ' ') + comment);
            ++i;
        }
        formatted.clear();
        for (const auto& line : lines)
            formatted += line + '\n';
        const auto checked = open_yaml_source(formatted);
        if (!checked.accepted ||
            Json::parse(checked.source_json) != Json::parse(initial.source_json))
            throw SourceFailure("Native YAML emitter altered the source semantic value.");
        const auto count_comments = [](const YamlSourceResult& source) {
            return std::count_if(source.locations.begin(), source.locations.end(),
                                 [](const auto& location) { return location.has_comment; });
        };
        if (count_comments(checked) != count_comments(initial))
            throw SourceFailure("Native YAML emission changed the annotated comment inventory.");
        return checked;
    } catch (const SourceFailure& error) {
        return failure(source, error.what(), error.offset);
    } catch (const std::exception& error) {
        return failure(source, error.what());
    }
}

} // namespace noveltea::authoring
