#include "noveltea/core/subtitles.hpp"

#include "noveltea/core/rich_text.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <set>
#include <utility>

namespace noveltea::core {
namespace {

Diagnostic subtitle_error(std::string code, std::string message, const std::string& source_path,
                          std::string pointer = {})
{
    return Diagnostic{.code = std::move(code),
                      .message = std::move(message),
                      .severity = ErrorSeverity::Error,
                      .source_path = source_path,
                      .json_pointer = std::move(pointer)};
}

Diagnostic subtitle_warning(std::string code, std::string message, const std::string& source_path,
                            std::string pointer = {})
{
    return Diagnostic{.code = std::move(code),
                      .message = std::move(message),
                      .severity = ErrorSeverity::Warning,
                      .source_path = source_path,
                      .json_pointer = std::move(pointer)};
}

char ascii_lower(char ch) noexcept
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

std::string to_ascii_lower(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
        out.push_back(ascii_lower(ch));
    return out;
}

bool is_ascii_digit(char ch) noexcept { return ch >= '0' && ch <= '9'; }

bool is_ascii_space(char ch) noexcept { return ch == ' ' || ch == '\t'; }

std::string_view trim_horizontal(std::string_view text) noexcept
{
    while (!text.empty() && is_ascii_space(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && is_ascii_space(text.back()))
        text.remove_suffix(1);
    return text;
}

bool all_digits(std::string_view text) noexcept
{
    return !text.empty() &&
           std::all_of(text.begin(), text.end(), [](char ch) { return is_ascii_digit(ch); });
}

std::optional<std::uint64_t> parse_uint(std::string_view text) noexcept
{
    if (!all_digits(text))
        return std::nullopt;
    std::uint64_t value = 0;
    for (const char ch : text) {
        const auto digit = static_cast<std::uint64_t>(ch - '0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
            return std::nullopt;
        value = value * 10 + digit;
    }
    return value;
}

bool validate_utf8_and_strip_bom(std::string_view raw, std::string_view& out,
                                 const std::string& source_path, Diagnostics& diagnostics)
{
    if (raw.size() >= 4 && static_cast<unsigned char>(raw[0]) == 0xFF &&
        static_cast<unsigned char>(raw[1]) == 0xFE && static_cast<unsigned char>(raw[2]) == 0x00 &&
        static_cast<unsigned char>(raw[3]) == 0x00) {
        diagnostics.push_back(subtitle_error(
            "subtitle.unsupported_encoding",
            "Subtitle files must be UTF-8 encoded (found UTF-32 LE BOM).", source_path, "/0"));
        return false;
    }
    if (raw.size() >= 4 && static_cast<unsigned char>(raw[0]) == 0x00 &&
        static_cast<unsigned char>(raw[1]) == 0x00 && static_cast<unsigned char>(raw[2]) == 0xFE &&
        static_cast<unsigned char>(raw[3]) == 0xFF) {
        diagnostics.push_back(subtitle_error(
            "subtitle.unsupported_encoding",
            "Subtitle files must be UTF-8 encoded (found UTF-32 BE BOM).", source_path, "/0"));
        return false;
    }
    if (raw.size() >= 2 && ((static_cast<unsigned char>(raw[0]) == 0xFF &&
                             static_cast<unsigned char>(raw[1]) == 0xFE) ||
                            (static_cast<unsigned char>(raw[0]) == 0xFE &&
                             static_cast<unsigned char>(raw[1]) == 0xFF))) {
        diagnostics.push_back(subtitle_error(
            "subtitle.unsupported_encoding",
            "Subtitle files must be UTF-8 encoded (found UTF-16 BOM).", source_path, "/0"));
        return false;
    }
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.remove_prefix(3);
    }

    for (std::size_t i = 0; i < raw.size();) {
        const auto b0 = static_cast<unsigned char>(raw[i]);
        if (b0 == 0x00) {
            diagnostics.push_back(subtitle_error("subtitle.invalid_utf8",
                                                 "Subtitle input contains a NUL byte.", source_path,
                                                 "/" + std::to_string(i)));
            return false;
        }
        if (b0 < 0x80) {
            ++i;
            continue;
        }
        if ((b0 & 0xE0) == 0xC0) {
            if (i + 1 >= raw.size()) {
                diagnostics.push_back(subtitle_error("subtitle.invalid_utf8",
                                                     "Truncated UTF-8 sequence.", source_path,
                                                     "/" + std::to_string(i)));
                return false;
            }
            const auto b1 = static_cast<unsigned char>(raw[i + 1]);
            if ((b1 & 0xC0) != 0x80 || b0 < 0xC2) {
                diagnostics.push_back(subtitle_error("subtitle.invalid_utf8",
                                                     "Invalid UTF-8 byte sequence.", source_path,
                                                     "/" + std::to_string(i)));
                return false;
            }
            i += 2;
            continue;
        }
        if ((b0 & 0xF0) == 0xE0) {
            if (i + 2 >= raw.size()) {
                diagnostics.push_back(subtitle_error("subtitle.invalid_utf8",
                                                     "Truncated UTF-8 sequence.", source_path,
                                                     "/" + std::to_string(i)));
                return false;
            }
            const auto b1 = static_cast<unsigned char>(raw[i + 1]);
            const auto b2 = static_cast<unsigned char>(raw[i + 2]);
            const bool valid_cont = (b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80;
            const bool overlong = b0 == 0xE0 && b1 < 0xA0;
            const bool surrogate = b0 == 0xED && b1 >= 0xA0;
            if (!valid_cont || overlong || surrogate) {
                diagnostics.push_back(subtitle_error("subtitle.invalid_utf8",
                                                     "Invalid UTF-8 byte sequence.", source_path,
                                                     "/" + std::to_string(i)));
                return false;
            }
            i += 3;
            continue;
        }
        if ((b0 & 0xF8) == 0xF0) {
            if (i + 3 >= raw.size()) {
                diagnostics.push_back(subtitle_error("subtitle.invalid_utf8",
                                                     "Truncated UTF-8 sequence.", source_path,
                                                     "/" + std::to_string(i)));
                return false;
            }
            const auto b1 = static_cast<unsigned char>(raw[i + 1]);
            const auto b2 = static_cast<unsigned char>(raw[i + 2]);
            const auto b3 = static_cast<unsigned char>(raw[i + 3]);
            const bool valid_cont =
                (b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80;
            const bool overlong = b0 == 0xF0 && b1 < 0x90;
            const bool above_max = b0 > 0xF4 || (b0 == 0xF4 && b1 >= 0x90);
            if (!valid_cont || overlong || above_max) {
                diagnostics.push_back(subtitle_error("subtitle.invalid_utf8",
                                                     "Invalid UTF-8 byte sequence.", source_path,
                                                     "/" + std::to_string(i)));
                return false;
            }
            i += 4;
            continue;
        }
        diagnostics.push_back(subtitle_error("subtitle.invalid_utf8", "Invalid UTF-8 leading byte.",
                                             source_path, "/" + std::to_string(i)));
        return false;
    }

    out = raw;
    return true;
}

std::vector<std::string> split_lines_normalized(std::string_view text)
{
    std::vector<std::string> lines;
    std::string current;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n')
                ++i;
            lines.push_back(std::move(current));
            current.clear();
        } else if (ch == '\n') {
            lines.push_back(std::move(current));
            current.clear();
        } else {
            current.push_back(ch);
        }
    }
    lines.push_back(std::move(current));
    return lines;
}

std::optional<std::uint64_t> parse_timestamp(std::string_view token, SubtitleFormat format) noexcept
{
    const char sep = format == SubtitleFormat::Srt ? ',' : '.';
    const auto frac_pos = token.rfind(sep);
    if (frac_pos == std::string_view::npos)
        return std::nullopt;
    const auto frac_part = token.substr(frac_pos + 1);
    if (frac_part.size() != 3)
        return std::nullopt;
    const auto ms = parse_uint(frac_part);
    if (!ms || *ms >= 1000)
        return std::nullopt;

    const auto hms = token.substr(0, frac_pos);
    const auto last_colon = hms.rfind(':');
    if (last_colon == std::string_view::npos)
        return std::nullopt;
    const auto sec_part = hms.substr(last_colon + 1);
    if (sec_part.size() != 2)
        return std::nullopt;
    const auto seconds = parse_uint(sec_part);
    if (!seconds || *seconds >= 60)
        return std::nullopt;

    const auto hm = hms.substr(0, last_colon);
    const auto first_colon = hm.rfind(':');
    std::uint64_t hours = 0;
    std::uint64_t minutes = 0;
    if (first_colon == std::string_view::npos) {
        // SRT requires HH:MM:SS,mmm; WebVTT allows optional hours (MM:SS.mmm).
        if (format == SubtitleFormat::Srt || hm.size() != 2)
            return std::nullopt;
        const auto parsed_min = parse_uint(hm);
        if (!parsed_min || *parsed_min >= 60)
            return std::nullopt;
        minutes = *parsed_min;
    } else {
        const auto hour_part = hm.substr(0, first_colon);
        const auto min_part = hm.substr(first_colon + 1);
        if (hour_part.size() < 2 || min_part.size() != 2 ||
            hour_part.find(':') != std::string_view::npos)
            return std::nullopt;
        const auto parsed_hour = parse_uint(hour_part);
        const auto parsed_min = parse_uint(min_part);
        if (!parsed_hour || !parsed_min || *parsed_min >= 60)
            return std::nullopt;
        hours = *parsed_hour;
        minutes = *parsed_min;
    }

    constexpr std::uint64_t kMaxHours =
        (std::numeric_limits<std::uint64_t>::max() - 60ull * 60ull * 1000ull) /
        (60ull * 60ull * 1000ull);
    if (hours > kMaxHours)
        return std::nullopt;
    return ((hours * 60ull + minutes) * 60ull + *seconds) * 1000ull + *ms;
}

bool parse_timing_line(std::string_view line, SubtitleFormat format, std::uint64_t& start_ms,
                       std::uint64_t& end_ms, std::string& error_message)
{
    const auto arrow = line.find("-->");
    if (arrow == std::string_view::npos) {
        error_message = "Expected timing separator '-->'.";
        return false;
    }
    const auto left = trim_horizontal(line.substr(0, arrow));
    const auto after_arrow = trim_horizontal(line.substr(arrow + 3));
    if (left.empty() || after_arrow.empty()) {
        error_message = "Timing line is missing a start or end timestamp.";
        return false;
    }
    std::string_view right = after_arrow;
    std::string_view settings;
    if (const auto ws = after_arrow.find_first_of(" \t"); ws != std::string_view::npos) {
        right = after_arrow.substr(0, ws);
        settings = trim_horizontal(after_arrow.substr(ws + 1));
    }
    if (format == SubtitleFormat::Srt && !settings.empty()) {
        error_message = "Unexpected trailing content on SRT timing line.";
        return false;
    }
    const auto parsed_start = parse_timestamp(left, format);
    const auto parsed_end = parse_timestamp(right, format);
    if (!parsed_start || !parsed_end) {
        error_message = format == SubtitleFormat::Srt
                            ? "Invalid SRT timestamp (expected HH:MM:SS,mmm)."
                            : "Invalid WebVTT timestamp (expected [HH:]MM:SS.mmm).";
        return false;
    }
    if (*parsed_end <= *parsed_start) {
        error_message = "Subtitle cue end time must be after start time.";
        return false;
    }
    start_ms = *parsed_start;
    end_ms = *parsed_end;
    return true;
}

std::string decode_entity(std::string_view entity, bool& decoded) noexcept
{
    decoded = true;
    if (entity == "amp")
        return "&";
    if (entity == "lt")
        return "<";
    if (entity == "gt")
        return ">";
    if (entity == "quot")
        return "\"";
    if (entity == "apos" || entity == "#39")
        return "'";
    if (entity == "nbsp")
        return " ";
    decoded = false;
    return {};
}

bool is_safe_inline_tag(std::string_view tag_name) noexcept
{
    return tag_name == "b" || tag_name == "i" || tag_name == "u" || tag_name == "s";
}

bool is_dropped_block_tag(std::string_view tag_name) noexcept
{
    return tag_name == "script" || tag_name == "style";
}

void append_literal_text(std::string_view piece, std::string& rich, std::string& plain)
{
    rich += escape_rich_text_literal(piece);
    plain += piece;
}

struct SanitizedCue {
    std::string rich_text;
    std::string plain_text;
};

SanitizedCue sanitize_cue_markup(std::string_view raw, std::size_t line_number,
                                 const std::string& source_path, Diagnostics& warnings)
{
    SanitizedCue out;
    std::vector<std::string> open_tags;
    std::string dropped_block;
    std::set<std::string> warned_tags;
    bool warned_markup = false;

    const auto warn_tag_once = [&](const std::string& tag_name) {
        if (warned_tags.insert(tag_name).second) {
            warnings.push_back(
                subtitle_warning("subtitle.unsupported_tag",
                                 "Stripped unsupported subtitle tag '<" + tag_name + ">'.",
                                 source_path, "/line/" + std::to_string(line_number)));
        }
    };
    const auto warn_markup_once = [&](const std::string& message) {
        if (!warned_markup) {
            warned_markup = true;
            warnings.push_back(subtitle_warning("subtitle.invalid_markup", message, source_path,
                                                "/line/" + std::to_string(line_number)));
        }
    };

    for (std::size_t i = 0; i < raw.size();) {
        const char ch = raw[i];
        if (ch == '<') {
            const auto close = raw.find('>', i + 1);
            if (close == std::string_view::npos) {
                if (dropped_block.empty())
                    append_literal_text(raw.substr(i, 1), out.rich_text, out.plain_text);
                ++i;
                continue;
            }
            const auto inside = trim_horizontal(raw.substr(i + 1, close - i - 1));
            if (inside.empty()) {
                if (dropped_block.empty())
                    append_literal_text(raw.substr(i, close - i + 1), out.rich_text,
                                        out.plain_text);
                i = close + 1;
                continue;
            }
            const bool is_closing = inside.front() == '/';
            auto body = is_closing ? trim_horizontal(inside.substr(1)) : inside;
            if (!body.empty() && body.back() == '/')
                body = trim_horizontal(body.substr(0, body.size() - 1));
            // Extract tag name up to first whitespace, '.', or attribute boundary.
            std::size_t name_end = 0;
            while (name_end < body.size()) {
                const char tc = body[name_end];
                if (is_ascii_space(tc) || tc == '.' || tc == '/' || tc == '=')
                    break;
                ++name_end;
            }
            const auto tag_name = to_ascii_lower(body.substr(0, name_end));
            const bool looks_like_tag =
                !tag_name.empty() && ((tag_name.front() >= 'a' && tag_name.front() <= 'z') ||
                                      is_ascii_digit(tag_name.front()));
            if (!looks_like_tag) {
                if (dropped_block.empty())
                    append_literal_text(raw.substr(i, 1), out.rich_text, out.plain_text);
                ++i;
                continue;
            }

            i = close + 1;
            if (!dropped_block.empty()) {
                if (is_closing && tag_name == dropped_block)
                    dropped_block.clear();
                continue;
            }

            if (is_dropped_block_tag(tag_name)) {
                warn_tag_once(tag_name);
                if (!is_closing)
                    dropped_block = tag_name;
                continue;
            }
            if (tag_name == "br") {
                out.rich_text.push_back('\n');
                out.plain_text.push_back('\n');
                continue;
            }
            if (is_safe_inline_tag(tag_name)) {
                if (!is_closing) {
                    open_tags.push_back(tag_name);
                    out.rich_text += "[" + tag_name + "]";
                } else if (!open_tags.empty() && open_tags.back() == tag_name) {
                    open_tags.pop_back();
                    out.rich_text += "[/" + tag_name + "]";
                } else {
                    warn_markup_once("Ignored unmatched or misnested subtitle closing tag '</" +
                                     tag_name + ">'.");
                }
                continue;
            }
            warn_tag_once(tag_name);
            continue;
        }

        if (!dropped_block.empty()) {
            ++i;
            continue;
        }

        if (ch == '&') {
            const auto semi = raw.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 8) {
                bool decoded = false;
                const auto value = decode_entity(raw.substr(i + 1, semi - i - 1), decoded);
                if (decoded) {
                    append_literal_text(value, out.rich_text, out.plain_text);
                    i = semi + 1;
                    continue;
                }
            }
        }

        append_literal_text(raw.substr(i, 1), out.rich_text, out.plain_text);
        ++i;
    }

    for (auto it = open_tags.rbegin(); it != open_tags.rend(); ++it)
        out.rich_text += "[/" + *it + "]";
    return out;
}

bool append_cue(SubtitleTrack& track, std::uint64_t start_ms, std::uint64_t end_ms,
                std::string_view raw_text, std::size_t cue_line, const std::string& source_path,
                Diagnostics& errors, Diagnostics& warnings)
{
    if (track.cues.size() >= kMaxSubtitleCues) {
        errors.push_back(subtitle_error("subtitle.too_many_cues",
                                        "Subtitle file exceeds the maximum cue count of " +
                                            std::to_string(kMaxSubtitleCues) + ".",
                                        source_path, "/line/" + std::to_string(cue_line)));
        return false;
    }
    auto sanitized = sanitize_cue_markup(raw_text, cue_line, source_path, warnings);
    if (trim_horizontal(sanitized.plain_text).empty()) {
        errors.push_back(subtitle_error("subtitle.empty_cue",
                                        "Subtitle cue text must not be empty.", source_path,
                                        "/line/" + std::to_string(cue_line)));
        return false;
    }
    track.cues.push_back(SubtitleCue{
        .start_ms = start_ms,
        .end_ms = end_ms,
        .text = std::move(sanitized.rich_text),
        .plain_text = std::move(sanitized.plain_text),
    });
    return true;
}

void parse_srt(const std::vector<std::string>& lines, const std::string& source_path,
               SubtitleTrack& track, Diagnostics& errors, Diagnostics& warnings)
{
    std::size_t index = 0;
    while (index < lines.size()) {
        while (index < lines.size() && trim_horizontal(lines[index]).empty())
            ++index;
        if (index >= lines.size())
            break;

        const std::size_t block_line = index + 1;
        std::string_view line = trim_horizontal(lines[index]);
        if (all_digits(line)) {
            ++index;
            if (index >= lines.size() || trim_horizontal(lines[index]).empty()) {
                errors.push_back(
                    subtitle_error("subtitle.missing_timing",
                                   "Expected SRT timing line after cue sequence number.",
                                   source_path, "/line/" + std::to_string(block_line)));
                while (index < lines.size() && !trim_horizontal(lines[index]).empty())
                    ++index;
                continue;
            }
            line = trim_horizontal(lines[index]);
        }

        const std::size_t timing_line = index + 1;
        std::uint64_t start_ms = 0;
        std::uint64_t end_ms = 0;
        std::string timing_error;
        if (!parse_timing_line(line, SubtitleFormat::Srt, start_ms, end_ms, timing_error)) {
            errors.push_back(subtitle_error("subtitle.invalid_timing", std::move(timing_error),
                                            source_path, "/line/" + std::to_string(timing_line)));
            while (index < lines.size() && !trim_horizontal(lines[index]).empty())
                ++index;
            continue;
        }
        ++index;

        std::string payload;
        while (index < lines.size() && !trim_horizontal(lines[index]).empty()) {
            if (!payload.empty())
                payload.push_back('\n');
            payload += lines[index];
            ++index;
        }
        if (payload.empty()) {
            errors.push_back(subtitle_error("subtitle.empty_cue",
                                            "Subtitle cue text must not be empty.", source_path,
                                            "/line/" + std::to_string(timing_line)));
            continue;
        }
        append_cue(track, start_ms, end_ms, payload, timing_line, source_path, errors, warnings);
    }
}

void parse_webvtt(const std::vector<std::string>& lines, const std::string& source_path,
                  SubtitleTrack& track, Diagnostics& errors, Diagnostics& warnings)
{
    if (lines.empty()) {
        errors.push_back(subtitle_error("subtitle.invalid_header",
                                        "WebVTT file must start with 'WEBVTT'.", source_path,
                                        "/line/1"));
        return;
    }
    const std::string_view first = lines[0];
    const bool valid_sig = first == "WEBVTT" || (first.starts_with("WEBVTT") && first.size() > 6 &&
                                                 is_ascii_space(first[6]));
    if (!valid_sig) {
        errors.push_back(subtitle_error("subtitle.invalid_header",
                                        "WebVTT file must start with 'WEBVTT'.", source_path,
                                        "/line/1"));
        return;
    }

    std::size_t index = 1;
    // Consume optional header metadata lines up to the first blank line.
    while (index < lines.size() && !trim_horizontal(lines[index]).empty()) {
        if (lines[index].find("-->") != std::string::npos) {
            errors.push_back(
                subtitle_error("subtitle.invalid_header",
                               "Missing blank line between WEBVTT header and first cue.",
                               source_path, "/line/" + std::to_string(index + 1)));
            return;
        }
        ++index;
    }

    while (index < lines.size()) {
        while (index < lines.size() && trim_horizontal(lines[index]).empty())
            ++index;
        if (index >= lines.size())
            break;

        const std::size_t block_line = index + 1;
        std::string_view line = trim_horizontal(lines[index]);
        if (line == "NOTE" || line.starts_with("NOTE ") || line.starts_with("NOTE\t")) {
            while (index < lines.size() && !trim_horizontal(lines[index]).empty())
                ++index;
            continue;
        }
        if (line == "STYLE" || line == "REGION") {
            warnings.push_back(
                subtitle_warning(line == "STYLE" ? "subtitle.unsupported_style_block"
                                                 : "subtitle.unsupported_region_block",
                                 "Ignored unsupported WebVTT " + std::string(line) + " block.",
                                 source_path, "/line/" + std::to_string(block_line)));
            while (index < lines.size() && !trim_horizontal(lines[index]).empty())
                ++index;
            continue;
        }

        if (line.find("-->") == std::string_view::npos) {
            // Optional WebVTT cue identifier line.
            ++index;
            if (index >= lines.size() || trim_horizontal(lines[index]).empty()) {
                errors.push_back(subtitle_error(
                    "subtitle.missing_timing", "Expected WebVTT timing line after cue identifier.",
                    source_path, "/line/" + std::to_string(block_line)));
                while (index < lines.size() && !trim_horizontal(lines[index]).empty())
                    ++index;
                continue;
            }
            line = trim_horizontal(lines[index]);
        }

        const std::size_t timing_line = index + 1;
        std::uint64_t start_ms = 0;
        std::uint64_t end_ms = 0;
        std::string timing_error;
        if (!parse_timing_line(line, SubtitleFormat::WebVtt, start_ms, end_ms, timing_error)) {
            errors.push_back(subtitle_error("subtitle.invalid_timing", std::move(timing_error),
                                            source_path, "/line/" + std::to_string(timing_line)));
            while (index < lines.size() && !trim_horizontal(lines[index]).empty())
                ++index;
            continue;
        }
        ++index;

        std::string payload;
        while (index < lines.size() && !trim_horizontal(lines[index]).empty()) {
            if (!payload.empty())
                payload.push_back('\n');
            payload += lines[index];
            ++index;
        }
        if (payload.empty()) {
            errors.push_back(subtitle_error("subtitle.empty_cue",
                                            "Subtitle cue text must not be empty.", source_path,
                                            "/line/" + std::to_string(timing_line)));
            continue;
        }
        append_cue(track, start_ms, end_ms, payload, timing_line, source_path, errors, warnings);
    }
}

} // namespace

std::string_view subtitle_format_name(SubtitleFormat format) noexcept
{
    switch (format) {
    case SubtitleFormat::Srt:
        return "srt";
    case SubtitleFormat::WebVtt:
        return "webvtt";
    }
    return "srt";
}

std::optional<SubtitleFormat> subtitle_format_from_name(std::string_view name) noexcept
{
    if (name == "srt")
        return SubtitleFormat::Srt;
    if (name == "webvtt" || name == "vtt")
        return SubtitleFormat::WebVtt;
    return std::nullopt;
}

std::optional<SubtitleFormat> detect_subtitle_format(std::string_view path,
                                                     std::string_view content) noexcept
{
    const auto lower_path = to_ascii_lower(path);
    if (lower_path.ends_with(".srt"))
        return SubtitleFormat::Srt;
    if (lower_path.ends_with(".vtt"))
        return SubtitleFormat::WebVtt;
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
        content.remove_prefix(3);
    }
    if (content.starts_with("WEBVTT") &&
        (content.size() == 6 || content[6] == '\n' || content[6] == '\r' || content[6] == ' ' ||
         content[6] == '\t')) {
        return SubtitleFormat::WebVtt;
    }
    return std::nullopt;
}

Result<SubtitleParseResult, Diagnostics>
parse_subtitle_track(std::string_view raw_bytes, SubtitleFormat format, std::string source_path)
{
    Diagnostics errors;
    if (raw_bytes.size() > kMaxSubtitleFileBytes) {
        errors.push_back(subtitle_error("subtitle.file_too_large",
                                        "Subtitle file exceeds the maximum allowed size of " +
                                            std::to_string(kMaxSubtitleFileBytes) + " bytes.",
                                        source_path));
        return Result<SubtitleParseResult, Diagnostics>::failure(std::move(errors));
    }

    std::string_view utf8;
    if (!validate_utf8_and_strip_bom(raw_bytes, utf8, source_path, errors))
        return Result<SubtitleParseResult, Diagnostics>::failure(std::move(errors));

    const auto lines = split_lines_normalized(utf8);
    SubtitleParseResult result;
    result.track.format = format;
    if (format == SubtitleFormat::Srt)
        parse_srt(lines, source_path, result.track, errors, result.warnings);
    else
        parse_webvtt(lines, source_path, result.track, errors, result.warnings);

    if (!errors.empty())
        return Result<SubtitleParseResult, Diagnostics>::failure(std::move(errors));

    std::stable_sort(result.track.cues.begin(), result.track.cues.end(),
                     [](const SubtitleCue& left, const SubtitleCue& right) {
                         if (left.start_ms != right.start_ms)
                             return left.start_ms < right.start_ms;
                         return left.end_ms < right.end_ms;
                     });
    return Result<SubtitleParseResult, Diagnostics>::success(std::move(result));
}

std::vector<const SubtitleCue*> active_subtitle_cues_at(const SubtitleTrack& track,
                                                        std::uint64_t time_ms)
{
    std::vector<const SubtitleCue*> active;
    for (const auto& cue : track.cues) {
        if (cue.start_ms <= time_ms && time_ms < cue.end_ms)
            active.push_back(&cue);
    }
    return active;
}

ActiveSubtitleText active_subtitle_text_at(const SubtitleTrack& track, std::uint64_t time_ms)
{
    ActiveSubtitleText out;
    const auto active = active_subtitle_cues_at(track, time_ms);
    for (const auto* cue : active) {
        if (!out.rich_text.empty()) {
            out.rich_text.push_back('\n');
            out.plain_text.push_back('\n');
        }
        out.rich_text += cue->text;
        out.plain_text += cue->plain_text;
    }
    return out;
}

} // namespace noveltea::core
