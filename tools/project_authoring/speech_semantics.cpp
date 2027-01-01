#include "speech_semantics.hpp"

#include "dialogue_cue_placement.hpp"
#include "localization_semantics.hpp"
#include "source_authority.hpp"

#include <noveltea/core/displayed_text.hpp>

#include <jsoncons/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <utility>

namespace noveltea::authoring {
namespace {

using Json = jsoncons::ojson;

constexpr std::string_view stale_visemes = "The recording changed after these visemes were made.";

const Json* member(const Json& value, std::string_view name)
{
    if (!value.is_object())
        return nullptr;
    const auto found = value.find(name);
    return found == value.object_range().end() ? nullptr : &found->value();
}

std::string text_member(const Json& value, std::string_view name)
{
    const auto* found = member(value, name);
    return found && found->is_string() ? found->as<std::string>() : std::string{};
}

// `localization[family][locale][id]`
const Json* locale_entry(const Json& localization, std::string_view family, std::string_view locale,
                         std::string_view id)
{
    const auto* entries = member(localization, family);
    const auto* target = entries ? member(*entries, locale) : nullptr;
    return target ? member(*target, id) : nullptr;
}

std::string parent_locale(const Json& localization, std::string_view locale)
{
    const auto* locales = member(localization, "locales");
    const auto* definition = locales ? member(*locales, locale) : nullptr;
    return definition ? text_member(*definition, "parentLocale") : std::string{};
}

std::string pointer_token(std::string_view value)
{
    std::string result;
    for (const char ch : value)
        result += ch == '~' ? std::string("~0") : ch == '/' ? std::string("~1") : std::string{ch};
    return result;
}

std::string language(std::string_view locale)
{
    return std::string(locale.substr(0, locale.find('-')));
}

std::string reference_id(const Json& value)
{
    const auto* reference = member(value, "$ref");
    return text_member(reference ? *reference : value, "id");
}

std::string fingerprint(std::string_view domain, const std::vector<std::string>& parts)
{
    std::string bytes(domain);
    for (const auto& part : parts) {
        bytes += '\n';
        bytes += std::to_string(part.size());
        bytes += ':';
        bytes += part;
    }
    return exact_source_revision(bytes);
}

std::vector<std::string> graphemes(std::string_view text)
{
    const auto starts = core::rich_text_grapheme_starts(text);
    std::vector<std::string> result;
    for (std::size_t index = 0; index < starts.size(); ++index) {
        const auto end = index + 1 < starts.size() ? starts[index + 1] : text.size();
        result.emplace_back(text.substr(starts[index], end - starts[index]));
    }
    return result;
}

bool has_hard_stop(const core::RichTextDocument& document, std::size_t begin, std::size_t end)
{
    std::size_t position = 0;
    const auto inside = [&] { return begin < position && position < end; };
    for (std::size_t index = 0; index < document.runs.size(); ++index) {
        const auto& run = document.runs[index];
        if (inside() &&
            (run.beat == core::RichTextBeat::Wait || run.beat == core::RichTextBeat::LockedPause ||
             std::ranges::find(document.page_breaks, index, &core::RichTextPageBreak::run_index) !=
                 document.page_breaks.end()))
            return true;
        if (run.beat == core::RichTextBeat::None)
            position += core::rich_text_grapheme_starts(run.text).size();
    }
    return false;
}

SpeechRealization realize_span(const core::RichTextDocument& document,
                               std::vector<std::string> units, std::size_t begin, std::size_t end)
{
    SpeechRealization result;
    result.start = begin;
    result.line_length = units.size();
    const auto projection = core::extract_spoken_text(document);
    const bool at_text_end = end == units.size();
    std::string spoken;
    for (const auto& span : projection.spans) {
        const auto display = span.display_graphemes;
        const auto first = std::max(display.begin, begin);
        const auto last = std::min(display.end, end);
        const bool empty = display.begin == display.end;
        if (empty ? display.begin < begin || display.begin > end ||
                        (display.begin == end && !at_text_end)
                  : first >= last)
            continue;
        std::string phrase = projection.spoken_text.substr(
            span.spoken_bytes.begin, span.spoken_bytes.end - span.spoken_bytes.begin);
        if (!span.is_override && (first != display.begin || last != display.end)) {
            const auto letters = graphemes(phrase);
            phrase.clear();
            for (auto at = first; at < last; ++at)
                phrase += letters.at(at - display.begin);
        }
        spoken += phrase;
        result.phrases.push_back(
            {std::move(phrase), static_cast<std::uint32_t>((empty ? display.begin : first) - begin),
             static_cast<std::uint32_t>((empty ? display.begin : last) - begin), span.is_override});
    }
    result.units.assign(std::make_move_iterator(units.begin() + static_cast<std::ptrdiff_t>(begin)),
                        std::make_move_iterator(units.begin() + static_cast<std::ptrdiff_t>(end)));
    result.hard_stop = has_hard_stop(document, begin, end);
    result.display_fingerprint = fingerprint("noveltea.speech.display", result.units);
    result.spoken_fingerprint = fingerprint("noveltea.speech.spoken", {std::move(spoken)});
    return result;
}

void read_dialogue(const Json& record, const std::string& id, std::vector<SpeechVoiceCue>& result)
{
    const auto* data = member(record, "data");
    const auto* blocks = data ? member(*data, "blocks") : nullptr;
    if (!blocks || !blocks->is_array())
        return;
    for (const auto& block : blocks->array_range()) {
        const auto* segments = member(block, "segments");
        if (!segments || !segments->is_array())
            continue;
        const auto block_path = "/dialogues/" + pointer_token(id) + "/data/blocks/@" +
                                pointer_token(text_member(block, "id"));
        for (const auto& segment : segments->array_range()) {
            const auto* cues = member(segment, "cues");
            const auto* text = member(segment, "text");
            if (text_member(segment, "type") != "line" || !cues || !cues->is_array() || !text)
                continue;
            const auto path =
                block_path + "/segments/@" + pointer_token(text_member(segment, "id"));
            const auto synchronized = [](const Json& cue) {
                const auto* sync = member(cue, "speechSync");
                return text_member(cue, "kind") == "voice" && (!sync || sync->as<bool>());
            };
            const auto voices = std::ranges::count_if(cues->array_range().begin(),
                                                      cues->array_range().end(), synchronized);
            for (const auto& cue : cues->array_range()) {
                if (text_member(cue, "kind") != "voice")
                    continue;
                SpeechVoiceCue voice;
                voice.dialogue = id;
                voice.line = text_member(segment, "id");
                voice.cue = text_member(cue, "id");
                voice.path = path + "/cues/@" + pointer_token(voice.cue);
                voice.asset = reference_id(cue.at("asset"));
                const auto& source = text->at("source");
                voice.text_path = path + "/text";
                voice.text_kind = text_member(source, "kind");
                voice.text_source =
                    text_member(source, voice.text_kind == "inline" ? "text" : "key");
                if (text_member(*text, "markup") == "active-text")
                    voice.markup = core::TextMarkup::ActiveText;
                const auto& position = cue.at("position");
                voice.start = position.at("start").as<std::uint64_t>();
                if (const auto* end = member(position, "end"))
                    voice.end = end->as<std::uint64_t>();
                if (const auto* start_ms = member(cue, "startMs"))
                    voice.start_ms = start_ms->as<std::uint64_t>();
                if (const auto* sync = member(cue, "revealSync")) {
                    voice.policy = text_member(*sync, "policy");
                    if (const auto* pairs = member(*sync, "languagePairs"))
                        for (const auto& pair : pairs->array_range())
                            voice.language_pairs.emplace_back(text_member(pair, "voiceLocale"),
                                                              text_member(pair, "textLocale"));
                }
                if (!synchronized(cue))
                    voice.unsupported = "The Voice Cue sets speechSync to false.";
                else if (!voice.end && voices != 1)
                    voice.unsupported = "A Line with several Voice Cues needs a span on each one.";
                else if (voice.text_kind == "lua-expression")
                    voice.unsupported = "Text calculated by Lua has no fixed letters to time.";
                result.push_back(std::move(voice));
            }
        }
    }
}

} // namespace

std::string speech_sidecar_path(std::string_view audio_asset_id)
{
    return std::string(speech_directory) + "/" + std::string(audio_asset_id) + ".json";
}

std::string speech_sidecar_asset(std::string_view path)
{
    constexpr std::string_view prefix = "speech/";
    constexpr std::string_view suffix = ".json";
    if (!path.starts_with(prefix) || !path.ends_with(suffix) ||
        path.size() <= prefix.size() + suffix.size())
        return {};
    path = path.substr(prefix.size(), path.size() - prefix.size() - suffix.size());
    return path.find('/') == std::string_view::npos ? std::string(path) : std::string{};
}

struct SpeechProject::State {
    Json localization;
    std::string source_locale;
    Record record;
    std::map<std::string, std::vector<SpeechVoiceCue>> dialogues;
};

SpeechProject::SpeechProject(std::string_view localization, Record normalized_record)
    : m_state(std::make_unique<State>())
{
    m_state->localization = Json::parse(localization);
    m_state->source_locale = text_member(m_state->localization, "sourceLocale");
    m_state->record = std::move(normalized_record);
}

SpeechProject::~SpeechProject() = default;

const std::vector<SpeechVoiceCue>& SpeechProject::voice_cues(const std::string& dialogue)
{
    const auto [entry, inserted] = m_state->dialogues.try_emplace(dialogue);
    if (inserted)
        if (const auto record = m_state->record("dialogues", dialogue))
            read_dialogue(Json::parse(*record), dialogue, entry->second);
    return entry->second;
}

std::string SpeechProject::message_id(const SpeechVoiceCue& cue) const
{
    if (cue.text_kind == "inline") {
        const auto* ids = member(m_state->localization, "structuredMessageIds");
        const auto known = ids ? text_member(*ids, cue.text_path) : std::string{};
        return known.empty() ? native_localization_structured_message_id(cue.text_path) : known;
    }
    if (const auto* messages = member(m_state->localization, "messages"))
        for (const auto& entry : messages->object_range())
            if (text_member(entry.value(), "kind") == "named" &&
                text_member(entry.value(), "key") == cue.text_source)
                return std::string(entry.key());
    return {};
}

std::string SpeechProject::effective_text_locale(const SpeechVoiceCue& cue,
                                                 std::string locale) const
{
    const auto id = message_id(cue);
    std::set<std::string> visited;
    while (!locale.empty() && locale != m_state->source_locale && visited.insert(locale).second) {
        if (const auto* entry = locale_entry(m_state->localization, "translations", locale, id)) {
            const auto* source = member(*entry, "useSource");
            if (source && source->as<bool>())
                break;
            return locale;
        }
        locale = parent_locale(m_state->localization, locale);
    }
    return m_state->source_locale;
}

std::pair<std::string, std::string> SpeechProject::realized_voice(const SpeechVoiceCue& cue,
                                                                  std::string locale) const
{
    std::set<std::string> visited;
    while (!locale.empty() && locale != m_state->source_locale && visited.insert(locale).second) {
        if (const auto* entry = locale_entry(m_state->localization, "assets", locale, cue.asset)) {
            const auto* asset = member(*entry, "asset");
            if (!asset)
                break;
            return {locale, reference_id(*asset)};
        }
        locale = parent_locale(m_state->localization, locale);
    }
    return {m_state->source_locale, cue.asset};
}

std::string SpeechProject::physical_asset(const SpeechVoiceCue& cue,
                                          const std::string& voice_locale) const
{
    return realized_voice(cue, voice_locale).second;
}

bool SpeechProject::known_text_locale(const std::string& locale) const
{
    const auto* locales = member(m_state->localization, "locales");
    return locale == m_state->source_locale || (locales && member(*locales, locale));
}

bool SpeechProject::known_voice_locale(const std::string& locale) const
{
    if (known_text_locale(locale))
        return true;
    const auto* audio = member(m_state->localization, "audioLocales");
    return audio && std::ranges::any_of(audio->array_range(), [&](const Json& value) {
               return value.as<std::string>() == locale;
           });
}

std::optional<SpeechRealization> SpeechProject::realize(const SpeechVoiceCue& cue,
                                                        const std::string& text_locale,
                                                        std::string& error) const
{
    if (!cue.unsupported.empty()) {
        error = cue.unsupported;
        return std::nullopt;
    }
    const auto id = message_id(cue);
    std::string text;
    auto start = cue.start;
    auto end = cue.end;
    if (text_locale == m_state->source_locale) {
        const auto* messages = member(m_state->localization, "messages");
        const auto* message = messages ? member(*messages, id) : nullptr;
        if (cue.text_kind == "inline") {
            text = cue.text_source;
        } else if (message && member(*message, "source")) {
            text = text_member(*message, "source");
        } else {
            error = message ? "A Message with plural or select forms has no single text to time."
                            : "The Message of this Line does not exist.";
            return std::nullopt;
        }
    } else {
        const auto* entry = locale_entry(m_state->localization, "translations", text_locale, id);
        if (!entry || effective_text_locale(cue, text_locale) != text_locale) {
            error = "Locale '" + text_locale + "' has no translation of its own for this Line.";
            return std::nullopt;
        }
        if (!member(*entry, "text")) {
            error = "A Message with plural or select forms has no single text to time.";
            return std::nullopt;
        }
        text = text_member(*entry, "text");
        bool placed = false;
        if (const auto* cues = member(*entry, "dialogueCues"))
            for (const auto& localized : cues->array_range())
                if (text_member(localized, "id") == cue.cue) {
                    const auto& position = localized.at("position");
                    start = position.at("start").as<std::uint64_t>();
                    const auto* localized_end = member(position, "end");
                    end = localized_end ? std::optional(localized_end->as<std::uint64_t>())
                                        : std::nullopt;
                    placed = true;
                }
        if (!placed) {
            error = "The translation does not place this Voice Cue.";
            return std::nullopt;
        }
    }
    const bool arguments = core::message_has_arguments(text);
    auto units = core::authored_message_units(text, arguments, cue.markup);
    if (!end) {
        if (start != 0) {
            error = "A Voice Cue inside a Line needs an end position to have timing.";
            return std::nullopt;
        }
        end = units.size();
    }
    if (*end > units.size() || start >= *end) {
        error = "The Voice Cue covers no text.";
        return std::nullopt;
    }
    return realize_span(core::authored_message_document(text, arguments, cue.markup),
                        std::move(units), start, *end);
}

SpeechTrackStatus SpeechProject::inspect(const std::string& audio_asset,
                                         const SpeechSidecar& sidecar, const SpeechTrack& track,
                                         std::string_view recording)
{
    SpeechTrackStatus result;
    const auto fail = [&](SpeechTrackState state, std::string message) {
        result.state = state;
        result.message = std::move(message);
        return result;
    };
    const auto& locale = track.key.text_locale;
    for (const auto& cue : voice_cues(track.key.dialogue))
        if (cue.line == track.key.line && cue.cue == track.key.voice_cue)
            result.cue = &cue;
    if (!result.cue)
        return fail(SpeechTrackState::BrokenReference,
                    "The Dialogue, Line or Voice Cue of this track does not exist.");
    if (!known_text_locale(locale))
        return fail(SpeechTrackState::BrokenReference,
                    "Locale '" + locale + "' does not exist in this Project.");
    bool used = result.cue->asset == audio_asset;
    if (const auto* assets = member(m_state->localization, "assets"))
        for (const auto& entry : assets->object_range())
            used = used || physical_asset(*result.cue, std::string(entry.key())) == audio_asset;
    if (!used)
        return fail(SpeechTrackState::BrokenReference,
                    "The Voice Cue does not play this Audio Asset in any language.");
    std::string error;
    result.realization = realize(*result.cue, locale, error);
    if (!result.realization)
        return fail(SpeechTrackState::Unsupported, std::move(error));
    if (track.recording || (!recording.empty() && recording != sidecar.recording.fingerprint))
        return fail(SpeechTrackState::RecordingChanged,
                    "The recording changed after this timing was made.");
    if (track.display_fingerprint != result.realization->display_fingerprint)
        return fail(SpeechTrackState::TextChanged,
                    "The displayed text changed after this timing was made.");
    if (track.spoken_fingerprint != result.realization->spoken_fingerprint)
        return fail(SpeechTrackState::PronunciationChanged,
                    "The pronunciation changed after this timing was made.");
    if (!track.markers.empty() && track.markers.back().grapheme > result.realization->units.size())
        return fail(SpeechTrackState::OutOfRange,
                    "A marker is past the end of the displayed text.");
    return result;
}

std::vector<std::pair<std::string, std::string>>
SpeechProject::required_pairs(const SpeechVoiceCue& cue) const
{
    std::set<std::pair<std::string, std::string>> pairs; // effective voice and text locales
    std::vector<std::pair<std::string, std::string>> result;
    const auto add = [&](const std::string& voice, const std::string& text) {
        const std::pair effective{realized_voice(cue, voice).first,
                                  effective_text_locale(cue, text)};
        if (pairs.insert(effective).second)
            result.push_back(effective);
    };
    // A language counts when both its recording and its text are really in that language.
    // Falling back to another language for either one is not an intended pair.
    std::set<std::string> locales{m_state->source_locale};
    if (const auto* defined = member(m_state->localization, "locales"))
        for (const auto& entry : defined->object_range())
            locales.insert(std::string(entry.key()));
    for (const auto& locale : locales)
        if (language(realized_voice(cue, locale).first) == language(locale) &&
            language(effective_text_locale(cue, locale)) == language(locale))
            add(locale, locale);
    for (const auto& [voice, text] : cue.language_pairs)
        if (known_voice_locale(voice) && known_text_locale(text))
            add(voice, text);
    return result;
}

namespace {

std::optional<SpeechRecording> read_recording(const Json& owner)
{
    const auto* recording = member(owner, "recording");
    if (!recording)
        return std::nullopt;
    return SpeechRecording{text_member(*recording, "fingerprint"),
                           recording->at("durationMs").as<std::uint32_t>()};
}

Json write_recording(const SpeechRecording& recording)
{
    Json result = Json::object();
    result["fingerprint"] = recording.fingerprint;
    result["durationMs"] = recording.duration_ms;
    return result;
}

// Spells a weight in (0, 1] the way JavaScript does.
Json write_weight(double value)
{
    if (value >= 1)
        return Json(1);
    std::array<char, 400> buffer;
    const auto format = value < 1e-6 ? std::chars_format::scientific : std::chars_format::fixed;
    const auto end = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, format).ptr;
    std::string text(buffer.data(), end);
    // JavaScript writes `1e-7` where C++ writes `1e-07`.
    if (const auto exponent = text.find("e-0"); exponent != std::string::npos)
        text.erase(exponent + 2, 1);
    return Json(text, jsoncons::semantic_tag::bigdec);
}

} // namespace

bool same_speech_duration(std::uint64_t left_ms, std::uint64_t right_ms)
{
    return (left_ms > right_ms ? left_ms - right_ms : right_ms - left_ms) <= 50;
}

bool rebase_speech_recording(SpeechSidecar& sidecar, SpeechRecording recording)
{
    const auto former = sidecar.recording;
    std::vector<std::optional<SpeechRecording>*> owners;
    for (auto& track : sidecar.tracks)
        owners.push_back(&track.recording);
    if (sidecar.visemes)
        owners.push_back(&sidecar.visemes->recording);
    // Another tool may have measured the same recording slightly longer and used all of it.
    const auto fingerprint = recording.fingerprint;
    const auto actual = recording.duration_ms;
    const auto include = [&](const SpeechRecording& known) {
        if (known.fingerprint != fingerprint)
            return true;
        recording.duration_ms = std::max(recording.duration_ms, known.duration_ms);
        return same_speech_duration(known.duration_ms, actual);
    };
    if (!include(former))
        return false;
    for (const auto* owner : owners)
        if (*owner && !include(**owner))
            return false;
    for (auto* owner : owners) {
        if (!*owner)
            *owner = former;
        if ((*owner)->fingerprint == fingerprint)
            owner->reset();
    }
    sidecar.recording = std::move(recording);
    return true;
}

bool current_viseme_track(const SpeechSidecar& sidecar, std::string_view recording)
{
    return sidecar.visemes && !sidecar.visemes->recording &&
           (recording.empty() || recording == sidecar.recording.fingerprint);
}

ParsedSpeechSidecar parse_speech_sidecar(std::string_view bytes)
{
    const auto invalid = [](std::string message) {
        ParsedSpeechSidecar result;
        result.diagnostics.push_back({"", "speech.sidecar.invalid", std::move(message), "error"});
        return result;
    };
    // The source codec also reads YAML, which this file must not contain.
    std::error_code error;
    jsoncons::json_decoder<Json> decoder;
    const auto strict = jsoncons::json_options{}.allow_comments(false);
    jsoncons::json_string_reader reader(bytes, decoder, strict);
    reader.read(error);
    if (error)
        return invalid("The file is not valid JSON: " + error.message() + " at line " +
                       std::to_string(reader.line()) + ".");
    auto validated = validate_yaml_source("WorkspaceSpeechSidecar", bytes);
    if (!validated.accepted)
        return validated.diagnostics.empty()
                   ? invalid("The file is not a valid Speech Sidecar.")
                   : ParsedSpeechSidecar{{}, std::move(validated.diagnostics)};
    const auto document = Json::parse(validated.effective_json);
    SpeechSidecar sidecar;
    sidecar.recording = *read_recording(document);
    for (const auto& source : document.at("revealTimingTracks").array_range()) {
        SpeechTrack track;
        track.key = {text_member(source, "dialogue"), text_member(source, "line"),
                     text_member(source, "voiceCue"), text_member(source, "textLocale")};
        track.display_fingerprint = text_member(source, "displayFingerprint");
        track.spoken_fingerprint = text_member(source, "spokenFingerprint");
        for (const auto& marker : source.at("markers").array_range())
            track.markers.push_back({marker.at("timeMs").as<std::uint32_t>(),
                                     marker.at("grapheme").as<std::uint32_t>(),
                                     marker.contains("locked")});
        track.recording = read_recording(source);
        sidecar.tracks.push_back(std::move(track));
    }
    if (const auto* source = member(document, "visemeTrack")) {
        auto& track = sidecar.visemes.emplace();
        track.generator = text_member(*source, "generator");
        track.recording = read_recording(*source);
        for (const auto& entry : source->at("keyframes").array_range()) {
            auto& keyframe = track.keyframes.emplace_back();
            keyframe.time_ms = entry.at("timeMs").as<std::uint32_t>();
            keyframe.locked = entry.contains("locked");
            for (const auto& weight : entry.at("weights").object_range())
                keyframe.weights[static_cast<std::size_t>(*core::viseme_from_name(weight.key()))] =
                    weight.value().as<double>();
        }
    }
    return {std::move(sidecar), {}};
}

ValidationResult validate_project_speech(SpeechProject& project, const SpeechValidationInput& input)
{
    ValidationResult result{true, {}, {}};
    const auto add = [&](std::string path, std::string code, std::string message, bool error,
                         std::string source) {
        result.accepted &= !error;
        Diagnostic diagnostic{std::move(path), std::move(code), std::move(message),
                              error ? "error" : "warning"};
        diagnostic.source_path = std::move(source);
        result.diagnostics.push_back(std::move(diagnostic));
    };
    std::map<std::string, SpeechSidecar> sidecars;
    std::map<std::string, std::string> recordings;
    std::set<std::string> present;
    for (const auto& source : input.sidecars) {
        const auto path = speech_sidecar_path(source.asset);
        present.insert(source.asset);
        if (!input.declared_assets.contains(source.asset)) {
            add("/speech/" + pointer_token(source.asset), "speech.sidecar.undeclared",
                "No Audio Asset with this ID sets speechSidecar, so the file is not used.", false,
                path);
            continue;
        }
        auto parsed = parse_speech_sidecar(source.bytes);
        if (!parsed.sidecar) {
            for (const auto& issue : parsed.diagnostics)
                add("/speech/" + pointer_token(source.asset) + issue.path, issue.code,
                    issue.message, true, path);
            continue;
        }
        sidecars.emplace(source.asset, std::move(*parsed.sidecar));
        recordings.emplace(source.asset, input.recording_fingerprint(source.asset));
    }
    for (const auto& asset : input.declared_assets)
        if (!present.contains(asset))
            add("/assets/" + pointer_token(asset) + "/data/speechSidecar", "speech.sidecar.missing",
                "The Asset declares a Speech Sidecar, but " + speech_sidecar_path(asset) +
                    " does not exist.",
                true, "records/assets/" + asset + ".yaml");

    // Physical Asset, Dialogue, Line, Voice Cue and text locale of every usable track.
    using Identity = std::vector<std::string>;
    std::set<Identity> current;
    std::map<Identity, std::string> stale;
    for (const auto& [asset, sidecar] : sidecars) {
        const auto& tracks = sidecar.tracks;
        for (std::size_t index = 0; index < tracks.size(); ++index) {
            const auto& track = tracks[index];
            const auto status = project.inspect(asset, sidecar, track, recordings.at(asset));
            Identity identity{asset, track.key.dialogue, track.key.line, track.key.voice_cue,
                              track.key.text_locale};
            if (status.state == SpeechTrackState::Current) {
                current.insert(std::move(identity));
                if (status.cue->policy != "off" && status.realization->hard_stop)
                    add(status.cue->path + "/position", "speech.voice.hard_stop",
                        "The text for '" + track.key.text_locale +
                            "' has a [wait], [pause lock] or [page] inside this Voice. The text "
                            "stops there while the recording plays on. Use a separate recording "
                            "for each part.",
                        false, "records/dialogues/" + track.key.dialogue + ".yaml");
                continue;
            }
            stale.emplace(std::move(identity), status.message);
            const char* code = "speech.track.stale";
            if (status.state == SpeechTrackState::BrokenReference)
                code = "speech.track.reference";
            else if (status.state == SpeechTrackState::Unsupported)
                code = "speech.track.unsupported";
            else if (status.state == SpeechTrackState::OutOfRange)
                code = "speech.track.range";
            const bool error = status.state == SpeechTrackState::OutOfRange;
            add("/speech/" + pointer_token(asset) + "/revealTimingTracks/" + std::to_string(index),
                code, status.message + (error ? "" : " The track is not used."), error,
                speech_sidecar_path(asset));
        }
        if (sidecar.visemes && !current_viseme_track(sidecar, recordings.at(asset)))
            add("/speech/" + pointer_token(asset) + "/visemeTrack", "speech.visemes.stale",
                std::string(stale_visemes) + " The track is not used.", false,
                speech_sidecar_path(asset));
    }

    for (const auto& dialogue : input.dialogues)
        for (const auto& cue : project.voice_cues(dialogue)) {
            const auto source = "records/dialogues/" + dialogue + ".yaml";
            for (std::size_t index = 0; index < cue.language_pairs.size(); ++index) {
                const auto& [voice, text] = cue.language_pairs[index];
                if (!project.known_voice_locale(voice) || !project.known_text_locale(text))
                    add(cue.path + "/revealSync/languagePairs/" + std::to_string(index),
                        "speech.required.locale",
                        "The language pair names a locale that does not exist in this Project.",
                        true, source);
            }
            if (cue.policy != "required")
                continue;
            for (const auto& [voice, text] : project.required_pairs(cue)) {
                const auto asset = project.physical_asset(cue, voice);
                const Identity identity{asset, cue.dialogue, cue.line, cue.cue, text};
                if (current.contains(identity))
                    continue;
                const auto found = stale.find(identity);
                std::string reason = found == stale.end() ? std::string{} : found->second;
                if (reason.empty())
                    (void)project.realize(cue, text, reason);
                if (!reason.empty())
                    reason.insert(0, " ");
                add(cue.path + "/revealSync/policy",
                    found == stale.end() ? "speech.required.missing" : "speech.required.stale",
                    "Voice '" + voice + "' with text '" + text +
                        "' requires current reveal timing in " + speech_sidecar_path(asset) + "." +
                        reason,
                    true, source);
            }
        }
    return result;
}

std::optional<core::SpeechDigest> speech_digest(std::string_view fingerprint)
{
    constexpr std::string_view prefix = "xxh3-128:";
    core::SpeechDigest result;
    if (!fingerprint.starts_with(prefix) || fingerprint.size() != prefix.size() + result.size() * 2)
        return std::nullopt;
    fingerprint.remove_prefix(prefix.size());
    const auto digit = [](char ch) {
        return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
    };
    for (std::size_t index = 0; index < result.size(); ++index) {
        const auto high = digit(fingerprint[index * 2]);
        const auto low = digit(fingerprint[index * 2 + 1]);
        if (high < 0 || low < 0)
            return std::nullopt;
        result[index] = static_cast<std::uint8_t>(high * 16 + low);
    }
    return result;
}

SpeechPreparation prepare_speech(SpeechProject& project, const std::string& audio_asset,
                                 const SpeechSidecar& sidecar, std::string_view recording,
                                 const std::vector<std::string>& text_locales)
{
    SpeechPreparation result;
    std::vector<core::RevealTimingTrack> tracks;
    const auto fail = [&](std::string path, std::string code, std::string message,
                          std::string severity) {
        Diagnostic diagnostic{"/speech/" + pointer_token(audio_asset) + path, std::move(code),
                              std::move(message), std::move(severity)};
        diagnostic.source_path = speech_sidecar_path(audio_asset);
        result.diagnostics.push_back(std::move(diagnostic));
    };
    for (std::size_t index = 0; index < sidecar.tracks.size(); ++index) {
        const auto& track = sidecar.tracks[index];
        const auto status = project.inspect(audio_asset, sidecar, track, recording);
        if (status.state != SpeechTrackState::Current) {
            fail("/revealTimingTracks/" + std::to_string(index),
                 status.state == SpeechTrackState::OutOfRange ? "speech.track.range"
                                                              : "speech.track.stale",
                 status.message,
                 status.state == SpeechTrackState::OutOfRange ? "error" : "warning");
            continue;
        }
        // Without a prepared track the player paces the text itself, which is what `off` means.
        if (status.cue->policy == "off")
            continue;
        core::RevealTimingTrack prepared;
        prepared.key = track.key;
        prepared.display_fingerprint = *speech_digest(status.realization->display_fingerprint);
        prepared.spoken_fingerprint = *speech_digest(status.realization->spoken_fingerprint);
        prepared.display_length = static_cast<std::uint32_t>(status.realization->units.size());
        for (const auto& marker : track.markers)
            prepared.markers.push_back({marker.time_ms, marker.grapheme});
        for (const auto& locale : text_locales)
            if (project.effective_text_locale(*status.cue, locale) == track.key.text_locale) {
                prepared.key.text_locale = locale;
                tracks.push_back(prepared);
            }
    }
    std::optional<core::VisemeTrack> visemes;
    if (current_viseme_track(sidecar, recording)) {
        visemes.emplace();
        for (const auto& keyframe : sidecar.visemes->keyframes) {
            std::vector<core::VisemeWeight> weights;
            for (std::size_t index = 0; index < keyframe.weights.size(); ++index)
                // A weight too small for the player is the same as an absent one.
                if (const auto weight = core::quantize_viseme_weight(keyframe.weights[index]))
                    weights.push_back({static_cast<core::Viseme>(index), weight});
            visemes->append(keyframe.time_ms, weights);
        }
    } else if (sidecar.visemes)
        fail("/visemeTrack", "speech.visemes.stale", std::string(stale_visemes), "warning");
    const auto digest = speech_digest(sidecar.recording.fingerprint);
    if ((tracks.empty() && !visemes) || !digest)
        return result;
    auto speech = core::PreparedSpeech::create(*digest, sidecar.recording.duration_ms,
                                               std::move(tracks), std::move(visemes));
    if (speech)
        result.speech = std::move(*speech.value_if());
    else
        fail("", speech.error().code, speech.error().message, "error");
    return result;
}

bool rename_speech_dialogue(SpeechSidecar& sidecar, std::string_view from, std::string_view to)
{
    bool changed = false;
    for (auto& track : sidecar.tracks)
        if (track.key.dialogue == from) {
            track.key.dialogue = to;
            changed = true;
        }
    return changed;
}

std::string canonical_speech_sidecar(const SpeechSidecar& sidecar)
{
    auto sorted = sidecar;
    std::ranges::sort(sorted.tracks, {}, &SpeechTrack::key);
    return speech_sidecar_text(sorted);
}

std::string speech_sidecar_text(const SpeechSidecar& sidecar)
{
    Json result = Json::object();
    result["recording"] = write_recording(sidecar.recording);
    auto authored = Json::array();
    for (const auto& track : sidecar.tracks) {
        Json entry = Json::object();
        entry["dialogue"] = track.key.dialogue;
        entry["line"] = track.key.line;
        entry["voiceCue"] = track.key.voice_cue;
        entry["textLocale"] = track.key.text_locale;
        entry["displayFingerprint"] = track.display_fingerprint;
        entry["spokenFingerprint"] = track.spoken_fingerprint;
        if (track.recording)
            entry["recording"] = write_recording(*track.recording);
        Json markers = Json::array();
        for (const auto& marker : track.markers) {
            Json value = Json::object();
            value["timeMs"] = marker.time_ms;
            value["grapheme"] = marker.grapheme;
            if (marker.locked)
                value["locked"] = true;
            markers.push_back(std::move(value));
        }
        entry["markers"] = std::move(markers);
        authored.push_back(std::move(entry));
    }
    result["revealTimingTracks"] = std::move(authored);
    if (sidecar.visemes) {
        Json track = Json::object();
        track["generator"] = sidecar.visemes->generator;
        if (sidecar.visemes->recording)
            track["recording"] = write_recording(*sidecar.visemes->recording);
        Json keyframes = Json::array();
        for (const auto& keyframe : sidecar.visemes->keyframes) {
            Json value = Json::object();
            value["timeMs"] = keyframe.time_ms;
            value["weights"] = Json::object();
            for (std::size_t index = 0; index < keyframe.weights.size(); ++index)
                if (keyframe.weights[index] > 0)
                    value["weights"][std::string(core::viseme_names[index])] =
                        write_weight(keyframe.weights[index]);
            if (keyframe.locked)
                value["locked"] = true;
            keyframes.push_back(std::move(value));
        }
        track["keyframes"] = std::move(keyframes);
        result["visemeTrack"] = std::move(track);
    }
    // The bytes of `JSON.stringify(value, null, 2)`, so the Editor and the CLI write the same file.
    const auto options = jsoncons::json_options{}
                             .indent_size(2)
                             .bignum_format(jsoncons::bignum_format_kind::raw)
                             .spaces_around_comma(jsoncons::spaces_option::no_spaces)
                             .spaces_around_colon(jsoncons::spaces_option::space_after);
    std::string output;
    result.dump_pretty(output, options);
    output += '\n';
    return output;
}

} // namespace noveltea::authoring
