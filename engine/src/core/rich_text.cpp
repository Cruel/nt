#include <noveltea/core/rich_text.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cctype>
#include <map>
#include <type_traits>

#include <fast_float/fast_float.h>
#include <graphemebreak.h>

namespace noveltea::core {
namespace {

struct Span {
    std::string name;
    std::string value;
    std::vector<RichTextMaterialAttribute> attributes;
    float number = 1.0f;
    bool absolute_speed = false;
    std::uint32_t say_span_id = 0;
    bool emitted_in_say = false;
};

std::size_t grapheme_count(std::string_view value, std::string_view language)
{
    return rich_text_grapheme_starts(value, language).size();
}

bool parse_say_operand(std::string_view input, std::size_t open_bracket, std::size_t& close_bracket,
                       std::string& operand, std::string& error)
{
    operand.clear();
    std::size_t pos = open_bracket + 5; // right after "[say="
    if (pos >= input.size() || input[pos] != '"') {
        error = "[say] operand must be double-quoted";
        close_bracket = input.find(']', pos);
        return false;
    }
    ++pos;
    bool has_error = false;
    while (pos < input.size()) {
        const char ch = input[pos];
        if (ch == '\\') {
            if (pos + 1 >= input.size()) {
                error = "unclosed quote in [say] tag";
                close_bracket = std::string_view::npos;
                return false;
            }
            const char next = input[pos + 1];
            if (next == '"' || next == '\\') {
                operand.push_back(next);
            } else {
                if (!has_error)
                    error = "unknown escape in [say] operand";
                has_error = true;
            }
            pos += 2;
        } else if (ch == '"') {
            ++pos;
            if (pos >= input.size()) {
                error = "unterminated [say] tag";
                close_bracket = std::string_view::npos;
                return false;
            }
            if (input[pos] != ']') {
                if (!has_error)
                    error = "unexpected characters after [say] operand";
                close_bracket = input.find(']', pos);
                return false;
            }
            close_bracket = pos;
            if (has_error)
                return false;
            if (operand.empty()) {
                error = "[say] operand must not be empty";
                return false;
            }
            return true;
        } else {
            operand.push_back(ch);
            ++pos;
        }
    }
    error = "unclosed quote in [say] tag";
    close_bracket = std::string_view::npos;
    return false;
}

bool valid_id(std::string_view value)
{
    return !value.empty() && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == '/';
    });
}

template<class T> std::optional<T> number(std::string_view value)
{
    T result{};
    const auto parsed = [&] {
        if constexpr (std::is_floating_point_v<T>)
            return fast_float::from_chars(value.data(), value.data() + value.size(), result);
        else
            return std::from_chars(value.data(), value.data() + value.size(), result);
    }();
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
        return std::nullopt;
    return result;
}

std::optional<RichTextColor> color(std::string_view value)
{
    if (value.empty() || value.front() != '#')
        return std::nullopt;
    value.remove_prefix(1);
    if (value.size() != 3 && value.size() != 6 && value.size() != 8)
        return std::nullopt;
    unsigned parsed = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed, 16);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size())
        return std::nullopt;
    if (value.size() == 3)
        return RichTextColor{static_cast<uint8_t>(((parsed >> 8) & 15) * 17),
                             static_cast<uint8_t>(((parsed >> 4) & 15) * 17),
                             static_cast<uint8_t>((parsed & 15) * 17), 255};
    if (value.size() == 6)
        parsed = (parsed << 8) | 255;
    return RichTextColor{static_cast<uint8_t>(parsed >> 24), static_cast<uint8_t>(parsed >> 16),
                         static_cast<uint8_t>(parsed >> 8), static_cast<uint8_t>(parsed)};
}

std::optional<int> duration(std::string_view value)
{
    float multiplier = 1.0f;
    if (value.ends_with("ms"))
        value.remove_suffix(2);
    else if (value.ends_with("s")) {
        value.remove_suffix(1);
        multiplier = 1000.0f;
    } else
        return std::nullopt;
    const auto parsed = number<float>(value);
    if (!parsed || !std::isfinite(*parsed) || *parsed <= 0.0f || *parsed * multiplier > 60000.0f)
        return std::nullopt;
    return std::max(1, static_cast<int>(std::round(*parsed * multiplier)));
}

std::string_view take_word(std::string_view& input)
{
    const auto start = input.find_first_not_of(" \t");
    if (start == std::string_view::npos) {
        input = {};
        return {};
    }
    input.remove_prefix(start);
    const auto end = input.find_first_of(" \t");
    const auto word = input.substr(0, end);
    input.remove_prefix(word.size());
    return word;
}

std::optional<RichTextIcon> parse_icon(std::string_view operand)
{
    const auto id = AssetId::create(std::string(take_word(operand)));
    if (!id)
        return std::nullopt;
    RichTextIcon icon{.asset_id = id.value()};
    bool scale_seen = false;
    bool align_seen = false;
    bool tint_seen = false;
    while (true) {
        const auto attribute = take_word(operand);
        if (attribute.empty())
            return icon;
        const auto eq = attribute.find('=');
        if (eq == std::string_view::npos)
            return std::nullopt;
        const auto name = attribute.substr(0, eq);
        const auto value = attribute.substr(eq + 1);
        if (name == "scale" && !scale_seen) {
            const auto scale = number<float>(value);
            if (!scale || !std::isfinite(*scale) || *scale < 0.25f || *scale > 4.0f)
                return std::nullopt;
            icon.scale = *scale;
            scale_seen = true;
        } else if (name == "align" && !align_seen) {
            if (value != "center" && value != "baseline" && value != "bottom")
                return std::nullopt;
            icon.align = value;
            align_seen = true;
        } else if (name == "tint" && !tint_seen) {
            if (value != "none" && value != "current" && !color(value))
                return std::nullopt;
            icon.tint = value;
            tint_seen = true;
        } else {
            return std::nullopt;
        }
    }
}

std::optional<Span> parse_span(std::string_view tag, std::string& error)
{
    Span span;
    const auto sep = tag.find_first_of("= ");
    span.name = tag.substr(0, sep);
    auto operand = sep == std::string_view::npos ? std::string_view{} : tag.substr(sep + 1);
    if (span.name == "b" || span.name == "i" || span.name == "u" || span.name == "s") {
        if (sep == std::string_view::npos)
            return span;
    } else if (span.name == "font" || span.name == "style" || span.name == "obj") {
        if (sep != std::string_view::npos && tag[sep] == '=' && valid_id(operand)) {
            span.value = operand;
            return span;
        }
    } else if (span.name == "size") {
        const auto size = number<unsigned>(operand);
        if (sep != std::string_view::npos && tag[sep] == '=' && size && *size >= 4 &&
            *size <= 512) {
            span.number = static_cast<float>(*size);
            return span;
        }
    } else if (span.name == "color") {
        if (sep != std::string_view::npos && tag[sep] == '=' && color(operand)) {
            span.value = operand;
            return span;
        }
    } else if (span.name == "speed") {
        if (sep != std::string_view::npos && tag[sep] == ' ') {
            operand = take_word(operand);
            span.absolute_speed = !operand.starts_with('*');
            if (!span.absolute_speed)
                operand.remove_prefix(1);
            const auto speed = number<float>(operand);
            if (speed && std::isfinite(*speed) && *speed >= (span.absolute_speed ? 1.0f : 0.1f) &&
                *speed <= (span.absolute_speed ? 1000.0f : 10.0f) &&
                tag.find_first_of(" \t", sep + 1) == std::string_view::npos) {
                span.number = *speed;
                return span;
            }
        }
    } else if (span.name == "fx") {
        if (sep != std::string_view::npos && tag[sep] == '=') {
            const auto id = take_word(operand);
            if (valid_id(id)) {
                span.value = id;
                while (true) {
                    const auto attr = take_word(operand);
                    if (attr.empty())
                        return span;
                    const auto eq = attr.find('=');
                    if (eq == std::string_view::npos || !valid_id(attr.substr(0, eq)) ||
                        eq + 1 == attr.size() || attr.find('=', eq + 1) != std::string_view::npos ||
                        attr.find_first_of("{}[]", eq + 1) != std::string_view::npos)
                        break;
                    const auto name = attr.substr(0, eq);
                    if (std::any_of(span.attributes.begin(), span.attributes.end(),
                                    [&](const auto& existing) { return existing.name == name; })) {
                        error = "duplicate material attribute";
                        return std::nullopt;
                    }
                    span.attributes.push_back(
                        {std::string(name), std::string(attr.substr(eq + 1))});
                }
            }
        }
    }
    error = "unknown tag or invalid operand: " + std::string(tag);
    return std::nullopt;
}

RichTextRun make_run(std::string text, const std::vector<Span>& stack,
                     const RichTextParseOptions& options)
{
    RichTextRun run;
    run.text = std::move(text);
    run.style = options.default_style;
    for (const auto& span : stack) {
        if (span.name == "b")
            run.style.font_style |= FontBold;
        else if (span.name == "i")
            run.style.font_style |= FontItalic;
        else if (span.name == "u")
            run.style.font_style |= FontUnderlined;
        else if (span.name == "s")
            run.style.font_style |= FontStrikeThrough;
        else if (span.name == "font")
            run.style.font_alias = span.value;
        else if (span.name == "style") {
            run.style.style_id = span.value;
            run.style.font_alias.clear();
            run.style.explicit_size = false;
            run.style.explicit_color = false;
        } else if (span.name == "obj")
            run.style.object_id = span.value;
        else if (span.name == "size") {
            run.style.font_size = static_cast<unsigned>(span.number);
            run.style.explicit_size = true;
        } else if (span.name == "color") {
            run.style.color = *color(span.value);
            run.style.explicit_color = true;
        } else if (span.name == "fx") {
            run.style.material_id = span.value;
            run.style.material_attributes = span.attributes;
            run.style.material_overrides.clear();
        } else if (span.name == "speed") {
            run.speed = span.number;
            run.absolute_speed = span.absolute_speed;
        } else if (span.name == "say") {
            run.pronunciation = RichTextPronunciation{
                .span_id = span.say_span_id,
                .text = span.value,
            };
        }
    }
    return run;
}

} // namespace

RichTextColor icon_tint(const RichTextIcon& icon, RichTextColor current)
{
    if (icon.tint == "current")
        return current;
    return color(icon.tint).value_or(RichTextColor{255, 255, 255, 255});
}

RichTextDocument parse_rich_text(std::string_view input, const RichTextParseOptions& options)
{
    RichTextDocument document;
    document.source = input;
    std::vector<Span> stack;
    std::string buffer;
    bool new_group = true;
    bool no_wait = false;
    std::uint32_t next_say_span_id = 1;

    const auto in_say_span = [&]() {
        return std::any_of(stack.begin(), stack.end(),
                           [](const auto& active) { return active.name == "say"; });
    };
    const auto mark_say_emitted = [&]() {
        for (auto& active : stack)
            if (active.name == "say")
                active.emitted_in_say = true;
    };
    const auto flush = [&](bool force = false) {
        if (buffer.empty() && !force)
            return;
        auto run = make_run(std::move(buffer), stack, options);
        run.new_group = new_group;
        document.plain_text += run.text;
        document.runs.push_back(std::move(run));
        mark_say_emitted();
        buffer.clear();
        new_group = false;
    };
    const auto invalid = [&](std::size_t at, std::string message, bool material = false) {
        document.diagnostics.push_back(
            Diagnostic{material ? "rich_text.invalid_material_tag" : "rich_text.invalid_tag",
                       std::move(message),
                       ErrorSeverity::Error,
                       {},
                       "/" + std::to_string(at),
                       {}});
    };
    const auto beat = [&](RichTextBeat kind, int milliseconds = 0) {
        auto run = make_run({}, stack, options);
        run.beat = kind;
        run.duration_ms = milliseconds;
        document.runs.push_back(std::move(run));
    };

    for (std::size_t i = 0; i < input.size();) {
        const char ch = input[i];
        if ((ch == '[' || ch == ']') && i + 1 < input.size() && input[i + 1] == ch) {
            if (no_wait)
                invalid(i, "text after [nw]");
            buffer.push_back(ch);
            i += 2;
            continue;
        }
        if (ch != '[') {
            if (ch == ']')
                invalid(i, "unescaped closing bracket");
            if (no_wait)
                invalid(i, "text after [nw]");
            buffer.push_back(ch);
            ++i;
            continue;
        }

        if (input.substr(i + 1).starts_with("say=")) {
            std::size_t end = std::string_view::npos;
            std::string operand;
            std::string error;
            const bool valid = parse_say_operand(input, i, end, operand, error);
            if (options.static_text) {
                invalid(i, "Pronunciation tags are not permitted in static text");
            } else if (no_wait) {
                invalid(i, "tag after [nw]");
            } else if (in_say_span()) {
                invalid(i, "nested [say] span");
            } else if (!valid) {
                invalid(i, std::move(error));
            } else {
                flush();
                Span say_span;
                say_span.name = "say";
                say_span.value = std::move(operand);
                say_span.say_span_id = next_say_span_id++;
                stack.push_back(std::move(say_span));
            }
            if (end == std::string_view::npos)
                break;
            i = end + 1;
            continue;
        }

        const auto end = input.find(']', i + 1);
        if (end == std::string_view::npos) {
            invalid(i, "unterminated tag");
            break;
        }
        const auto tag = input.substr(i + 1, end - i - 1);
        if (options.static_text &&
            (tag == "wait" || tag == "fast" || tag == "nw" || tag == "page" ||
             tag.starts_with("page ") || tag.starts_with("pause "))) {
            invalid(i, "Dialogue-flow tags are not permitted in static text");
            i = end + 1;
            continue;
        }
        if (tag.starts_with('/')) {
            if (stack.empty() || stack.back().name != tag.substr(1)) {
                invalid(i, "unmatched or misnested closing tag");
            } else {
                const bool empty_say = stack.back().name == "say" && !stack.back().emitted_in_say;
                flush(empty_say);
                stack.pop_back();
            }
        } else if (no_wait) {
            invalid(i, "tag after [nw]");
        } else if (tag.starts_with("icon=")) {
            if (in_say_span()) {
                invalid(i, "[icon] is not permitted inside [say]");
            } else {
                auto icon = parse_icon(tag.substr(5));
                if (!icon) {
                    invalid(i, "invalid icon asset or attributes");
                } else {
                    if (options.validate_reference)
                        if (auto reason =
                                options.validate_reference("icon", icon->asset_id.text(), {}))
                            invalid(i, std::move(*reason));
                    flush();
                    auto run = make_run(std::string(kRichTextIconPlaceholder), stack, options);
                    run.icon = std::move(icon);
                    run.new_group = new_group;
                    document.plain_text += run.text;
                    document.runs.push_back(std::move(run));
                    mark_say_emitted();
                    new_group = false;
                }
            }
        } else if (tag == "wait" || tag == "fast" || tag == "nw") {
            if (in_say_span()) {
                invalid(i, "pacing tags are not permitted inside [say]");
            } else {
                flush();
                beat(tag == "wait"   ? RichTextBeat::Wait
                     : tag == "fast" ? RichTextBeat::Fast
                                     : RichTextBeat::NoWait);
                no_wait = tag == "nw";
            }
        } else if (tag == "page" || tag.starts_with("page ") || tag.starts_with("pause ")) {
            const bool page = tag.starts_with("page");
            if (in_say_span()) {
                invalid(i, page ? "[page] breaks are not permitted inside [say]"
                                : "pacing tags are not permitted inside [say]");
            } else {
                auto operands = tag.substr(page ? 4 : 6);
                const auto time = take_word(operands);
                const auto lock = take_word(operands);
                const auto extra = take_word(operands);
                const auto ms =
                    time.empty() && tag == "page" ? std::optional<int>{0} : duration(time);
                if (!ms || !extra.empty() || (!lock.empty() && (page || lock != "lock"))) {
                    invalid(i, "invalid page/pause duration or lock");
                } else if (page) {
                    flush(document.runs.empty() ||
                          (!document.page_breaks.empty() &&
                           document.page_breaks.back().run_index == document.runs.size()));
                    document.page_breaks.push_back({document.runs.size(), *ms});
                    new_group = true;
                } else {
                    flush();
                    beat(lock.empty() ? RichTextBeat::Pause : RichTextBeat::LockedPause, *ms);
                }
            }
        } else {
            std::string error;
            const auto span = parse_span(tag, error);
            if (!span) {
                invalid(i, std::move(error),
                        tag == "fx" || tag.starts_with("fx=") || tag.starts_with("fx "));
            } else if (options.static_text && (span->name == "obj" || span->name == "speed")) {
                invalid(i, "Interactive or pacing spans are not permitted in static text");
            } else if (span->name == "obj" &&
                       std::any_of(stack.begin(), stack.end(),
                                   [](const auto& active) { return active.name == "obj"; })) {
                invalid(i, "nested object link");
            } else {
                if (options.validate_reference && !span->value.empty() &&
                    (span->name == "obj" || span->name == "font" || span->name == "style" ||
                     span->name == "fx")) {
                    if (auto reason =
                            options.validate_reference(span->name, span->value, span->attributes))
                        invalid(i, std::move(*reason), span->name == "fx");
                }
                flush();
                stack.push_back(*span);
            }
        }
        i = end + 1;
    }

    if (!stack.empty())
        invalid(input.size(), "unclosed span");
    flush(document.runs.empty() || (!document.page_breaks.empty() &&
                                    document.page_breaks.back().run_index == document.runs.size()));
    if (!document.diagnostics.empty()) {
        // Malformed authoring is never allowed to expose a partial active object or Material.
        document.plain_text = input;
        document.runs = {make_run(std::string(input), {}, options)};
        document.page_breaks.clear();
    }
    return document;
}

std::string strip_rich_text_tags(std::string_view text) { return parse_rich_text(text).plain_text; }

std::vector<std::size_t> rich_text_grapheme_starts(std::string_view value,
                                                   std::string_view language)
{
    if (value.empty())
        return {};
    static const bool initialized = [] {
        init_graphemebreak();
        return true;
    }();
    (void)initialized;
    std::vector<char> breaks(value.size(), GRAPHEMEBREAK_NOBREAK);
    const std::string lang = language.empty() ? std::string("und") : std::string(language);
    set_graphemebreaks_utf8(reinterpret_cast<const utf8_t*>(value.data()), value.size(),
                            lang.c_str(), breaks.data());
    std::vector<std::size_t> starts{0};
    for (std::size_t offset = 1; offset < value.size(); ++offset) {
        if ((static_cast<unsigned char>(value[offset]) & 0xc0u) == 0x80u)
            continue;
        if (breaks[offset - 1] == GRAPHEMEBREAK_BREAK)
            starts.push_back(offset);
    }
    return starts;
}

SpokenTextProjection extract_spoken_text(const RichTextDocument& document,
                                         std::string_view language)
{
    SpokenTextProjection result;
    std::size_t display_cursor = 0;
    std::size_t spoken_grapheme_cursor = 0;

    for (std::size_t i = 0; i < document.runs.size();) {
        const auto& run = document.runs[i];
        if (run.beat != RichTextBeat::None) {
            ++i;
            continue;
        }
        if (run.pronunciation) {
            const auto span_id = run.pronunciation->span_id;
            const std::string& spoken = run.pronunciation->text;
            const std::size_t display_begin = display_cursor;
            while (i < document.runs.size() && document.runs[i].pronunciation &&
                   document.runs[i].pronunciation->span_id == span_id) {
                if (document.runs[i].beat == RichTextBeat::None) {
                    display_cursor +=
                        document.runs[i].icon ? 1 : grapheme_count(document.runs[i].text, language);
                }
                ++i;
            }
            const std::size_t spoken_byte_begin = result.spoken_text.size();
            result.spoken_text += spoken;
            const std::size_t spoken_byte_end = result.spoken_text.size();
            const std::size_t spoken_grapheme_begin = spoken_grapheme_cursor;
            spoken_grapheme_cursor += grapheme_count(spoken, language);
            result.spans.push_back(SpokenTextSpan{
                .spoken_bytes = {spoken_byte_begin, spoken_byte_end},
                .spoken_graphemes = {spoken_grapheme_begin, spoken_grapheme_cursor},
                .display_graphemes = {display_begin, display_cursor},
                .is_override = true,
            });
            continue;
        }
        if (run.icon) {
            display_cursor += 1;
            ++i;
            continue;
        }
        if (run.text.empty()) {
            ++i;
            continue;
        }
        const std::size_t display_begin = display_cursor;
        const std::size_t display_len = grapheme_count(run.text, language);
        display_cursor += display_len;
        const std::size_t spoken_byte_begin = result.spoken_text.size();
        result.spoken_text += run.text;
        const std::size_t spoken_byte_end = result.spoken_text.size();
        const std::size_t spoken_grapheme_begin = spoken_grapheme_cursor;
        spoken_grapheme_cursor += display_len;

        if (!result.spans.empty() && !result.spans.back().is_override &&
            result.spans.back().spoken_bytes.end == spoken_byte_begin &&
            result.spans.back().display_graphemes.end == display_begin) {
            result.spans.back().spoken_bytes.end = spoken_byte_end;
            result.spans.back().spoken_graphemes.end = spoken_grapheme_cursor;
            result.spans.back().display_graphemes.end = display_cursor;
        } else {
            result.spans.push_back(SpokenTextSpan{
                .spoken_bytes = {spoken_byte_begin, spoken_byte_end},
                .spoken_graphemes = {spoken_grapheme_begin, spoken_grapheme_cursor},
                .display_graphemes = {display_begin, display_cursor},
                .is_override = false,
            });
        }
        ++i;
    }
    result.spoken_grapheme_count = spoken_grapheme_cursor;
    result.display_grapheme_count = display_cursor;
    return result;
}

SpokenTextProjection extract_spoken_text(std::string_view text, std::string_view language)
{
    return extract_spoken_text(parse_rich_text(text), language);
}

void append_rich_text_icon_assets(std::set<AssetId>& assets, std::string_view text)
{
    if (text.find("[icon=") == std::string_view::npos)
        return;
    const auto document = parse_rich_text(text);
    for (const auto& run : document.runs)
        if (run.icon)
            assets.insert(run.icon->asset_id);
}

std::string escape_rich_text_literal(std::string_view text)
{
    std::string escaped;
    escaped.reserve(text.size());
    for (const char ch : text) {
        escaped.push_back(ch);
        if (ch == '[' || ch == ']')
            escaped.push_back(ch);
    }
    return escaped;
}

RichTextDocument diff_room_description(std::string_view previous, std::string_view current,
                                       const RichTextParseOptions& options)
{
    const std::string prev_plain = strip_rich_text_tags(previous);
    auto document = parse_rich_text(current, options);
    const auto& curr_plain = document.plain_text;
    // The legacy description diff reconstructs plain runs and cannot represent
    // object identity. Keep the original structured runs when icons are present.
    if (prev_plain.empty() || curr_plain == prev_plain || !document.diagnostics.empty() ||
        std::ranges::any_of(document.runs, [](const auto& run) {
            return run.icon.has_value() || run.pronunciation.has_value();
        }))
        return document;

    std::size_t prefix = 0;
    while (prefix < prev_plain.size() && prefix < curr_plain.size() &&
           prev_plain[prefix] == curr_plain[prefix])
        ++prefix;
    std::size_t suffix = 0;
    while (suffix + prefix < prev_plain.size() && suffix + prefix < curr_plain.size() &&
           prev_plain[prev_plain.size() - suffix - 1] == curr_plain[curr_plain.size() - suffix - 1])
        ++suffix;
    while (prefix > 0 && prefix < curr_plain.size() &&
           (static_cast<unsigned char>(curr_plain[prefix]) & 0xc0) == 0x80)
        --prefix;
    while (suffix > 0 && suffix < curr_plain.size() &&
           (static_cast<unsigned char>(curr_plain[curr_plain.size() - suffix]) & 0xc0) == 0x80)
        --suffix;

    document.runs.clear();
    document.page_breaks.clear();
    const auto append = [&](std::string text, bool diff) {
        if (text.empty())
            return;
        auto run = make_run(std::move(text), {}, options);
        run.style.diff = diff;
        if (diff) {
            run.style.color = {150, 0, 0, 255};
            run.style.explicit_color = true;
        }
        document.runs.push_back(std::move(run));
    };
    append(curr_plain.substr(0, prefix), false);
    append(curr_plain.substr(prefix, curr_plain.size() - prefix - suffix), true);
    append(curr_plain.substr(curr_plain.size() - suffix), false);
    return document;
}

std::vector<RichTextPage> paginate_rich_text(const RichTextDocument& document,
                                             std::size_t max_plain_chars)
{
    if (max_plain_chars == 0)
        max_plain_chars = document.plain_text.empty() ? 1 : document.plain_text.size();

    std::vector<RichTextPage> pages;
    RichTextPage page;
    std::size_t count = 0;

    auto flush = [&]() {
        if (!page.runs.empty() || !page.plain_text.empty()) {
            pages.push_back(std::move(page));
            page = {};
            count = 0;
        }
    };

    std::size_t next_break = 0;
    for (std::size_t i = 0; i < document.runs.size(); ++i) {
        while (next_break < document.page_breaks.size() &&
               document.page_breaks[next_break].run_index == i) {
            flush();
            ++next_break;
        }

        const auto& run = document.runs[i];
        if (run.text.empty())
            continue;
        if (run.icon) {
            if (count == max_plain_chars)
                flush();
            page.plain_text += run.text;
            page.runs.push_back(run);
            ++count;
            continue;
        }
        std::size_t offset = 0;
        while (offset < run.text.size()) {
            const std::size_t remaining = max_plain_chars - count;
            if (remaining == 0) {
                flush();
                continue;
            }
            RichTextRun part = run;
            const std::size_t take = std::min(remaining, run.text.size() - offset);
            part.text = run.text.substr(offset, take);
            offset += take;
            count += take;
            if (part.start_on_new_line && !page.plain_text.empty())
                page.plain_text.push_back('\n');
            page.plain_text += part.text;
            page.runs.push_back(std::move(part));
        }
    }
    flush();
    if (pages.empty())
        pages.push_back({});
    return pages;
}

std::vector<RichTextTimelineItem> make_rich_text_timeline(const RichTextDocument& document,
                                                          std::size_t max_plain_chars)
{
    std::vector<RichTextTimelineItem> result;
    auto pages = paginate_rich_text(document, max_plain_chars);
    for (std::size_t i = 0; i < pages.size(); ++i) {
        RichTextTimelineItem item;
        item.type = RichTextTimelineItem::Type::Text;
        item.page = std::move(pages[i]);
        result.push_back(std::move(item));
        if (i < document.page_breaks.size()) {
            RichTextTimelineItem br;
            br.type = RichTextTimelineItem::Type::PageBreak;
            br.delay_ms = document.page_breaks[i].delay_ms;
            result.push_back(std::move(br));
        }
    }
    return result;
}

} // namespace noveltea::core
