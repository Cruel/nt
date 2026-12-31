#include "native_cli_speech.hpp"

#include "native_cli_paths.hpp"
#include "native_runtime_media.hpp"
#include "room_session.hpp"
#include "speech_semantics.hpp"
#include "speech_timing_generator.hpp"
#include "viseme_generator.hpp"
#include "yaml_transaction.hpp"

#include <noveltea/core/json_access.hpp>

#include <jsoncons/json.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>

namespace noveltea::cli {
namespace {

namespace fs = std::filesystem;
namespace json_access = noveltea::core::json_access;
using Json = jsoncons::ojson;
using authoring::SpeechSidecar;
using authoring::SpeechTrack;
using authoring::SpeechTrackState;

constexpr std::uint32_t analysis_sample_rate = 16'000;

struct SpeechFailure : std::runtime_error {
    SpeechFailure(int exit_code, std::string code_value, const std::string& message,
                  std::string path_value = "/speech")
        : std::runtime_error(message), exit_code(exit_code), code(std::move(code_value)),
          path(std::move(path_value))
    {
    }
    int exit_code;
    std::string code;
    std::string path;
};

[[noreturn]] void usage(const std::string& message)
{
    throw SpeechFailure(2, "cli.usage", message, "/arguments");
}

struct Options {
    std::string action;
    std::string asset;
    std::string file;
    std::string dialogue;
    std::string line;
    std::string cue;
    std::vector<std::string> locales;
    bool visemes = false;
    bool replace = false;
    bool dry_run = false;
};

Options parse_options(const std::vector<std::string>& command)
{
    Options options;
    options.action = command.size() > 1 ? command[1] : "";
    const bool generate = options.action == "generate";
    const bool visemes = options.action == "generate-visemes";
    const bool import = options.action == "import";
    const bool writes = generate || visemes || import;
    if (!writes && options.action != "export" && options.action != "validate")
        usage("Expected speech export, import, generate, generate-visemes or validate.");
    std::vector<std::string> positional;
    for (std::size_t index = 2; index < command.size(); ++index) {
        const auto& word = command[index];
        const auto value = [&]() -> const std::string& {
            if (++index == command.size())
                usage(word + " requires a value.");
            return command[index];
        };
        if (writes && word == "--replace")
            options.replace = true;
        else if (writes && word == "--dry-run")
            options.dry_run = true;
        else if (import && word == "--visemes")
            options.visemes = true;
        else if (generate && word == "--dialogue")
            options.dialogue = value();
        else if (generate && word == "--line")
            options.line = value();
        else if (generate && word == "--cue")
            options.cue = value();
        else if (generate && word == "--locale")
            options.locales.push_back(value());
        else if (word.size() > 1 && word.front() == '-')
            usage("Unknown speech " + options.action + " option '" + word + "'.");
        else
            positional.push_back(word);
    }
    const std::size_t required = import ? 2 : options.action == "validate" ? 0 : 1;
    const std::size_t maximum = import ? 2 : 1;
    if (positional.size() < required || positional.size() > maximum)
        usage(import
                  ? "speech import requires an Audio Asset ID and a file, or - for standard input."
                  : "speech " + options.action + " accepts one Audio Asset ID.");
    if (!positional.empty())
        options.asset = positional[0];
    if (import)
        options.file = positional[1];
    return options;
}

std::string read_stream(std::istream& stream, const std::string& label)
{
    std::string bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    if (stream.bad())
        throw SpeechFailure(3, "speech.read", "Cannot read " + label + ".");
    return bytes;
}

std::string read_file(const fs::path& path, const std::string& label)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        throw SpeechFailure(3, "speech.read", "Cannot read " + label + ".");
    return read_stream(stream, label);
}

Json diagnostic_json(const authoring::Diagnostic& diagnostic)
{
    Json result = Json::object();
    result["severity"] = diagnostic.severity;
    result["code"] = diagnostic.code;
    result["path"] = diagnostic.path;
    result["message"] = diagnostic.message;
    if (!diagnostic.source_path.empty())
        result["sourceUrl"] = diagnostic.source_path;
    return result;
}

const char* state_name(SpeechTrackState state)
{
    switch (state) {
    case SpeechTrackState::Current:
        return "current";
    case SpeechTrackState::RecordingChanged:
        return "recording-changed";
    case SpeechTrackState::TextChanged:
        return "text-changed";
    case SpeechTrackState::PronunciationChanged:
        return "pronunciation-changed";
    case SpeechTrackState::BrokenReference:
        return "broken-reference";
    case SpeechTrackState::Unsupported:
        return "unsupported";
    case SpeechTrackState::OutOfRange:
        return "out-of-range";
    }
    return "unsupported";
}

using TrackKey = noveltea::core::RevealTimingKey;

std::string describe(const TrackKey& key)
{
    return key.dialogue + "/" + key.line + "/" + key.voice_cue + " (" + key.text_locale + ")";
}

struct Recording {
    std::string source;
    std::string fingerprint;
};

class SpeechWorkspace {
public:
    explicit SpeechWorkspace(const fs::path& project_root) : m_root(project_root)
    {
        if (m_root.empty())
            throw SpeechFailure(3, "project.not-found",
                                "No project.yaml was found. Use --project <project-directory>.",
                                "/project");
        std::string error;
        m_session = authoring::ProjectSession::open(m_root, error);
        if (!m_session)
            throw SpeechFailure(4, "project.invalid", "Cannot open the Project: " + error,
                                "/project");
        // An invalid Project is still usable: missing required timing is what `generate` repairs.
        (void)m_session->validate_project();
        const auto* localization = m_session->validated_disk_localization();
        if (!localization || localization->effective_json.empty())
            throw SpeechFailure(4, "project.invalid",
                                "The Project localization is not valid. Run noveltea validate.",
                                "/localization");
        for (auto& [owner, snapshot] : m_session->reconciliation_disk_record_snapshots())
            if (!snapshot.normalized_json.empty())
                m_records.emplace(owner, std::move(snapshot.normalized_json));
        m_speech = std::make_unique<authoring::SpeechProject>(
            localization->effective_json,
            [this](std::string_view family, std::string_view id) -> std::optional<std::string> {
                const auto found = m_records.find(std::string(family) + "/" + std::string(id));
                return found == m_records.end() ? std::nullopt : std::optional(found->second);
            });
    }

    [[nodiscard]] const fs::path& root() const { return m_root; }
    [[nodiscard]] authoring::SpeechProject& speech() { return *m_speech; }

    [[nodiscard]] std::vector<std::string> ids(const std::string& family) const
    {
        std::vector<std::string> result;
        const auto prefix = family + "/";
        for (auto found = m_records.lower_bound(prefix);
             found != m_records.end() && found->first.starts_with(prefix); ++found)
            result.push_back(found->first.substr(prefix.size()));
        return result;
    }

    [[nodiscard]] bool declares_sidecar(const std::string& asset) const
    {
        return asset_data(asset).contains("speechSidecar");
    }

    const Recording& recording(const std::string& asset)
    {
        if (const auto cached = m_recordings.find(asset); cached != m_recordings.end())
            return cached->second;
        const auto data = asset_data(asset);
        if (data.at("kind") != "audio")
            throw SpeechFailure(4, "speech.asset", "Asset '" + asset + "' is not an Audio Asset.",
                                "/assets/" + asset);
        auto source = data.at("source").at("path").as<std::string>();
        const auto bytes =
            read_file(m_root / native_path_from_utf8(source), "the recording '" + source + "'");
        return m_recordings
            .emplace(asset, Recording{source, authoring::exact_source_revision(bytes)})
            .first->second;
    }

    authoring::SpeechAudio decode(const std::string& asset)
    {
        const auto& source = recording(asset).source;
        try {
            return {analysis_sample_rate, decode_mono_audio(m_root / native_path_from_utf8(source),
                                                            analysis_sample_rate)};
        } catch (const std::exception& error) {
            throw SpeechFailure(6, "speech.decode",
                                "Cannot decode '" + source + "': " + error.what(),
                                "/assets/" + asset);
        }
    }

    // Exact file bytes, or nothing when the file does not exist.
    [[nodiscard]] std::optional<std::string> sidecar_bytes(const std::string& asset) const
    {
        const auto path = m_root / native_path_from_utf8(authoring::speech_sidecar_path(asset));
        std::error_code error;
        if (!fs::exists(path, error))
            return std::nullopt;
        return read_file(path, authoring::speech_sidecar_path(asset));
    }

    [[nodiscard]] Json asset_data(const std::string& asset) const
    {
        const auto found = m_records.find("assets/" + asset);
        if (found == m_records.end())
            throw SpeechFailure(4, "speech.asset",
                                "Asset '" + asset + "' does not exist or is not valid.",
                                "/assets/" + asset);
        return Json::parse(found->second).at("data");
    }

private:
    fs::path m_root;
    std::unique_ptr<authoring::ProjectSession> m_session;
    std::map<std::string, std::string> m_records;
    std::unique_ptr<authoring::SpeechProject> m_speech;
    std::map<std::string, Recording> m_recordings;
};

SpeechSidecar parse_sidecar(const std::string& bytes, const std::string& label, Json& diagnostics)
{
    auto parsed = authoring::parse_speech_sidecar(bytes);
    if (parsed.sidecar)
        return std::move(*parsed.sidecar);
    for (const auto& issue : parsed.diagnostics)
        diagnostics.push_back(diagnostic_json(issue));
    throw SpeechFailure(4, "speech.sidecar.invalid", label + " is not a valid Speech Sidecar.");
}

std::optional<SpeechSidecar> current_sidecar(const std::string& asset,
                                             const std::optional<std::string>& bytes,
                                             Json& diagnostics)
{
    if (!bytes)
        return std::nullopt;
    return parse_sidecar(*bytes, authoring::speech_sidecar_path(asset), diagnostics);
}

// One Voice Cue text that uses this recording.
struct Target {
    const authoring::SpeechVoiceCue* cue = nullptr;
    std::string locale;
    [[nodiscard]] TrackKey key() const { return {cue->dialogue, cue->line, cue->cue, locale}; }
};

std::vector<Target> targets(SpeechWorkspace& workspace, const std::string& asset)
{
    std::vector<Target> result;
    auto& speech = workspace.speech();
    for (const auto& dialogue : workspace.ids("dialogues"))
        for (const auto& cue : speech.voice_cues(dialogue)) {
            if (cue.policy == "off")
                continue;
            std::set<std::string> locales;
            for (const auto& [voice, text] : speech.required_pairs(cue))
                if (speech.physical_asset(cue, voice) == asset)
                    locales.insert(speech.effective_text_locale(cue, text));
            for (const auto& locale : locales)
                result.push_back({&cue, locale});
        }
    return result;
}

// `current`, `recording-changed` or `missing`.
Json viseme_json(const SpeechSidecar& sidecar, const std::string& fingerprint)
{
    Json result = Json::object();
    if (!sidecar.visemes) {
        result["status"] = "missing";
        return result;
    }
    result["status"] = authoring::current_viseme_track(sidecar, fingerprint)
                           ? state_name(SpeechTrackState::Current)
                           : state_name(SpeechTrackState::RecordingChanged);
    result["generator"] = sidecar.visemes->generator;
    result["keyframes"] = sidecar.visemes->keyframes.size();
    return result;
}

Json track_json(const TrackKey& key, const char* state, const authoring::SpeechRealization* text)
{
    Json result = Json::object();
    result["dialogue"] = key.dialogue;
    result["line"] = key.line;
    result["voiceCue"] = key.voice_cue;
    result["textLocale"] = key.text_locale;
    result["status"] = state;
    if (text) {
        result["displayFingerprint"] = text->display_fingerprint;
        result["spokenFingerprint"] = text->spoken_fingerprint;
        result["graphemes"] =
            Json(jsoncons::json_array_arg, text->units.begin(), text->units.end());
    }
    return result;
}

// The status of every track, then every matching cue text that has no track.
Json describe_tracks(SpeechWorkspace& workspace, const std::string& asset,
                     const SpeechSidecar& sidecar)
{
    Json result = Json::array();
    std::set<TrackKey> present;
    auto& speech = workspace.speech();
    const auto& fingerprint = workspace.recording(asset).fingerprint;
    for (const auto& track : sidecar.tracks) {
        present.insert(track.key);
        const auto status = speech.inspect(asset, sidecar, track, fingerprint);
        result.push_back(track_json(track.key, state_name(status.state),
                                    status.realization ? &*status.realization : nullptr));
    }
    for (const auto& target : targets(workspace, asset)) {
        if (present.contains(target.key()))
            continue;
        std::string error;
        const auto text = speech.realize(*target.cue, target.locale, error);
        result.push_back(
            track_json(target.key(), text ? "missing" : "unsupported", text ? &*text : nullptr));
    }
    return result;
}

void validate_sidecars(SpeechWorkspace& workspace,
                       std::vector<authoring::SpeechSidecarSource> files,
                       const std::set<std::string>& declared, Json& diagnostics)
{
    const auto add = [&](const std::string& asset, const std::string& message) {
        authoring::Diagnostic issue{"/speech/" + asset + "/recording/durationMs",
                                    "speech.recording.duration", message, "error"};
        issue.source_path = authoring::speech_sidecar_path(asset);
        diagnostics.push_back(diagnostic_json(issue));
    };
    for (const auto& file : files) {
        const auto parsed = authoring::parse_speech_sidecar(file.bytes);
        if (!parsed.sidecar || !declared.contains(file.asset))
            continue;
        if (parsed.sidecar->recording.fingerprint != workspace.recording(file.asset).fingerprint)
            continue; // Reported as stale below.
        const auto actual = workspace.decode(file.asset).duration_ms();
        if (!authoring::same_speech_duration(parsed.sidecar->recording.duration_ms, actual))
            add(file.asset, "The recording is " + std::to_string(actual) +
                                " ms long, but the sidecar says " +
                                std::to_string(parsed.sidecar->recording.duration_ms) + " ms.");
    }
    authoring::SpeechValidationInput input;
    input.sidecars = std::move(files);
    input.declared_assets = declared;
    for (const auto& id : workspace.ids("dialogues"))
        input.dialogues.insert(id);
    input.recording_fingerprint = [&](const std::string& asset) {
        return workspace.recording(asset).fingerprint;
    };
    for (const auto& issue :
         authoring::validate_project_speech(workspace.speech(), input).diagnostics)
        diagnostics.push_back(diagnostic_json(issue));
}

// Writes the sidecar, and declares it on the Asset in the same transaction.
bool publish(SpeechWorkspace& workspace, const std::string& asset, const SpeechSidecar& sidecar,
             const std::optional<std::string>& baseline, bool dry_run, Json& envelope)
{
    const auto path = authoring::speech_sidecar_path(asset);
    const auto bytes = authoring::canonical_speech_sidecar(sidecar);
    std::vector<authoring::YamlTransactionTarget> writes;
    if (baseline != bytes) {
        authoring::YamlTransactionTarget target;
        target.path = path;
        if (baseline) {
            target.expected_revision = authoring::exact_source_revision(*baseline);
            target.baseline_source = *baseline;
            target.raw_text_source = bytes;
        } else {
            target.expected_revision = "absent";
            target.create_source = bytes;
        }
        writes.push_back(std::move(target));
    }
    if (!workspace.declares_sidecar(asset)) {
        authoring::YamlTransactionTarget target;
        target.path = "records/assets/" + asset + ".yaml";
        target.baseline_source =
            read_file(workspace.root() / native_path_from_utf8(target.path), target.path);
        target.expected_revision = authoring::exact_source_revision(target.baseline_source);
        authoring::YamlValueEdit edit;
        edit.path = "/data/speechSidecar";
        edit.value_json = "true";
        edit.operation = authoring::YamlEditOperation::Add;
        target.edits.push_back(std::move(edit));
        writes.push_back(std::move(target));
    }
    envelope["writes"] = Json::array();
    for (const auto& target : writes)
        envelope["writes"].push_back(target.path);
    if (writes.empty())
        return false;
    authoring::YamlTransactionService service(workspace.root());
    const auto decision = authoring::TransactionDecision::KeepComments;
    const auto prepared = service.prepare(writes, decision);
    if (!prepared.accepted)
        throw SpeechFailure(5, "speech.write", prepared.error);
    if (dry_run)
        return true;
    const auto committed = service.commit(prepared, decision);
    if (!committed.accepted)
        throw SpeechFailure(5, "speech.write", committed.error);
    return true;
}

// Import and generate must not silently discard work, above all corrected markers.
void refuse_loss(const SpeechSidecar& before, const SpeechSidecar& after)
{
    for (const auto& track : before.tracks) {
        const auto found = std::ranges::find(after.tracks, track.key, &SpeechTrack::key);
        if (found == after.tracks.end())
            throw SpeechFailure(5, "speech.loss",
                                "The result would remove the track " + describe(track.key) +
                                    ". Use --replace to allow this.");
        for (const auto& marker : track.markers)
            if (marker.locked && std::ranges::find(found->markers, marker) == found->markers.end())
                throw SpeechFailure(5, "speech.loss",
                                    "The result would change a locked marker of " +
                                        describe(track.key) + ". Use --replace to allow this.");
    }
    if (!before.visemes)
        return;
    if (!after.visemes)
        throw SpeechFailure(5, "speech.loss",
                            "The result would remove the Viseme Track. Use --replace to allow "
                            "this.");
    // Both lists are in time order.
    auto found = after.visemes->keyframes.begin();
    const auto end = after.visemes->keyframes.end();
    for (const auto& keyframe : before.visemes->keyframes) {
        if (!keyframe.locked)
            continue;
        while (found != end && found->time_ms < keyframe.time_ms)
            ++found;
        if (found == end || *found != keyframe)
            throw SpeechFailure(5, "speech.loss",
                                "The result would change the locked viseme keyframe at " +
                                    std::to_string(keyframe.time_ms) +
                                    " ms. Use --replace to allow this.");
    }
}

[[noreturn]] void wrong_duration(std::uint32_t actual, std::uint32_t stated)
{
    throw SpeechFailure(4, "speech.recording.duration",
                        "The recording is " + std::to_string(actual) + " ms long, not " +
                            std::to_string(stated) + " ms.");
}

// The stored sidecar with all its tracks, pointed at the present recording.
SpeechSidecar base_sidecar(const std::string& fingerprint, std::uint32_t actual,
                           const std::optional<SpeechSidecar>& before)
{
    if (!before)
        return {{fingerprint, actual}, {}};
    auto result = *before;
    if (!authoring::rebase_speech_recording(result, {fingerprint, actual}))
        wrong_duration(actual, before->recording.duration_ms);
    return result;
}

// With --replace, a damaged file is discarded.
std::optional<SpeechSidecar> sidecar_to_change(const Options& options,
                                               const std::optional<std::string>& baseline,
                                               Json& diagnostics)
{
    if (baseline && options.replace)
        return authoring::parse_speech_sidecar(*baseline).sidecar;
    return current_sidecar(options.asset, baseline, diagnostics);
}

std::string changed_message(const std::string& asset, bool changed, bool dry_run)
{
    const auto path = authoring::speech_sidecar_path(asset);
    return !changed ? path + " is already up to date."
                    : (dry_run ? "Would write " : "Wrote ") + path + ".";
}

std::string export_sidecar(SpeechWorkspace& workspace, const Options& options, Json& envelope)
{
    const auto& fingerprint = workspace.recording(options.asset).fingerprint;
    auto sidecar = current_sidecar(options.asset, workspace.sidecar_bytes(options.asset),
                                   envelope["diagnostics"]);
    if (!sidecar)
        sidecar = SpeechSidecar{{fingerprint, workspace.decode(options.asset).duration_ms()}, {}};
    auto text = authoring::canonical_speech_sidecar(*sidecar);
    envelope["recordingFingerprint"] = fingerprint;
    envelope["sidecar"] = Json::parse(text);
    envelope["tracks"] = describe_tracks(workspace, options.asset, *sidecar);
    envelope["visemes"] = viseme_json(*sidecar, fingerprint);
    text.pop_back(); // The caller prints the final newline.
    return text;
}

std::string import_sidecar(SpeechWorkspace& workspace, const Options& options, Json& envelope)
{
    auto& diagnostics = envelope["diagnostics"];
    const auto& fingerprint = workspace.recording(options.asset).fingerprint;
    const auto bytes = options.file == "-"
                           ? read_stream(std::cin, "standard input")
                           : read_file(native_path_from_utf8(options.file), options.file);
    auto sidecar =
        parse_sidecar(bytes, options.file == "-" ? "Standard input" : options.file, diagnostics);
    if (sidecar.recording.fingerprint != fingerprint)
        throw SpeechFailure(4, "speech.recording.changed",
                            "The file belongs to another recording. Asset '" + options.asset +
                                "' has " + fingerprint + ".");
    const auto actual = workspace.decode(options.asset).duration_ms();
    if (!authoring::same_speech_duration(sidecar.recording.duration_ms, actual))
        wrong_duration(actual, sidecar.recording.duration_ms);
    const auto baseline = workspace.sidecar_bytes(options.asset);
    if (options.visemes) {
        if (!sidecar.visemes)
            throw SpeechFailure(4, "speech.visemes.missing", "The file has no visemeTrack.");
        if (sidecar.visemes->recording)
            throw SpeechFailure(4, "speech.recording.changed",
                                "The Viseme Track belongs to another recording.");
        // A damaged file may hold timing, so even --replace does not discard it here.
        const auto before = current_sidecar(options.asset, baseline, diagnostics);
        auto merged = base_sidecar(fingerprint, sidecar.recording.duration_ms, before);
        merged.visemes = std::move(sidecar.visemes);
        if (before && !options.replace)
            refuse_loss(*before, merged);
        const bool changed =
            publish(workspace, options.asset, merged, baseline, options.dry_run, envelope);
        envelope["changed"] = changed;
        envelope["visemes"] = viseme_json(merged, fingerprint);
        return changed_message(options.asset, changed, options.dry_run);
    }
    bool usable = true;
    for (const auto& track : sidecar.tracks) {
        const auto status = workspace.speech().inspect(options.asset, sidecar, track, fingerprint);
        if (status.state == SpeechTrackState::Current)
            continue;
        const bool stale = status.state == SpeechTrackState::RecordingChanged ||
                           status.state == SpeechTrackState::TextChanged ||
                           status.state == SpeechTrackState::PronunciationChanged;
        usable &= stale;
        diagnostics.push_back(diagnostic_json(
            {"/speech/" + options.asset, stale ? "speech.track.stale" : "speech.track.reference",
             describe(track.key) + ": " + status.message, stale ? "warning" : "error"}));
    }
    if (sidecar.visemes && sidecar.visemes->recording)
        diagnostics.push_back(diagnostic_json(
            {"/speech/" + options.asset + "/visemeTrack", "speech.visemes.stale",
             "The Viseme Track belongs to another recording and is not used.", "warning"}));
    if (!usable)
        throw SpeechFailure(4, "speech.track.invalid",
                            "Some tracks cannot be used with this Project. Nothing was written.");
    // A damaged file can only be replaced deliberately.
    if (!options.replace)
        if (const auto before = current_sidecar(options.asset, baseline, diagnostics))
            refuse_loss(*before, sidecar);
    const bool changed =
        publish(workspace, options.asset, sidecar, baseline, options.dry_run, envelope);
    envelope["changed"] = changed;
    envelope["tracks"] = describe_tracks(workspace, options.asset, sidecar);
    envelope["visemes"] = viseme_json(sidecar, fingerprint);
    return changed_message(options.asset, changed, options.dry_run);
}

std::string generate_sidecar(SpeechWorkspace& workspace, const Options& options, Json& envelope)
{
    auto& diagnostics = envelope["diagnostics"];
    const auto& fingerprint = workspace.recording(options.asset).fingerprint;
    auto selected = targets(workspace, options.asset);
    std::erase_if(selected, [&](const Target& target) {
        const auto& cue = *target.cue;
        return (!options.dialogue.empty() && cue.dialogue != options.dialogue) ||
               (!options.line.empty() && cue.line != options.line) ||
               (!options.cue.empty() && cue.cue != options.cue) ||
               (!options.locales.empty() &&
                std::ranges::find(options.locales, target.locale) == options.locales.end());
    });
    if (selected.empty())
        throw SpeechFailure(4, "speech.target",
                            "No matching Voice Cue uses this recording with text in the same "
                            "language or in a declared language pair.");

    const auto audio = workspace.decode(options.asset);
    const auto baseline = workspace.sidecar_bytes(options.asset);
    const auto before = sidecar_to_change(options, baseline, diagnostics);
    auto sidecar = base_sidecar(fingerprint, audio.duration_ms(), before);
    std::map<TrackKey, SpeechTrack> tracks;
    for (const auto& track : sidecar.tracks)
        tracks.emplace(track.key, track);
    const auto generator = authoring::make_energy_speech_timing_generator();
    Json generated = Json::array();
    for (const auto& target : selected) {
        const auto key = target.key();
        std::string error;
        const auto text = workspace.speech().realize(*target.cue, target.locale, error);
        std::vector<authoring::SpeechTimingMarker> locked;
        // Locked positions only have a meaning in the text they were corrected for.
        if (const auto existing = tracks.find(key); text && existing != tracks.end()) {
            const auto status =
                workspace.speech().inspect(options.asset, sidecar, existing->second, fingerprint);
            if (status.state == SpeechTrackState::Current)
                std::ranges::copy_if(existing->second.markers, std::back_inserter(locked),
                                     &authoring::SpeechTimingMarker::locked);
        }
        std::vector<authoring::SpeechTimingMarker> markers;
        if (text) {
            markers = generator->generate(
                {audio, *text, static_cast<std::uint32_t>(target.cue->start_ms), locked});
            if (markers.empty())
                error = "No speech was found for this text.";
        }
        if (markers.empty()) {
            diagnostics.push_back(
                diagnostic_json({"/speech/" + options.asset, "speech.generate.unsupported",
                                 describe(key) + ": " + error, "warning"}));
            continue;
        }
        generated.push_back(track_json(key, "current", nullptr));
        tracks.insert_or_assign(key, SpeechTrack{key, text->display_fingerprint,
                                                 text->spoken_fingerprint, std::move(markers)});
    }
    if (generated.empty())
        throw SpeechFailure(4, "speech.generate.unsupported",
                            "No timing could be generated. Nothing was written.");
    sidecar.tracks.clear();
    for (auto& [key, track] : tracks)
        sidecar.tracks.push_back(std::move(track));
    if (before && !options.replace)
        refuse_loss(*before, sidecar);
    const bool changed =
        publish(workspace, options.asset, sidecar, baseline, options.dry_run, envelope);
    envelope["changed"] = changed;
    envelope["generated"] = std::move(generated);
    envelope["sidecar"] = Json::parse(authoring::canonical_speech_sidecar(sidecar));
    return changed_message(options.asset, changed, options.dry_run);
}

std::string generate_visemes(SpeechWorkspace& workspace, const Options& options, Json& envelope)
{
    const auto& fingerprint = workspace.recording(options.asset).fingerprint;
    const auto audio = workspace.decode(options.asset);
    const auto baseline = workspace.sidecar_bytes(options.asset);
    // A damaged file may hold timing, so even --replace does not discard it here.
    const auto before = current_sidecar(options.asset, baseline, envelope["diagnostics"]);
    auto sidecar = base_sidecar(fingerprint, audio.duration_ms(), before);
    const auto generator = authoring::make_acoustic_viseme_generator();
    std::vector<authoring::SpeechVisemeKeyframe> existing;
    // Locked times only have a meaning in the recording they were corrected for.
    if (authoring::current_viseme_track(sidecar, fingerprint))
        existing = sidecar.visemes->keyframes;
    auto keyframes = generator->generate({audio, existing});
    if (keyframes.empty())
        throw SpeechFailure(4, "speech.generate.unsupported",
                            "No visemes could be generated. Nothing was written.");
    sidecar.visemes = authoring::SpeechVisemeTrack{std::string(generator->name()), std::nullopt,
                                                   std::move(keyframes)};
    if (before && !options.replace)
        refuse_loss(*before, sidecar);
    const bool changed =
        publish(workspace, options.asset, sidecar, baseline, options.dry_run, envelope);
    envelope["changed"] = changed;
    envelope["visemes"] = viseme_json(sidecar, fingerprint);
    envelope["sidecar"] = Json::parse(authoring::canonical_speech_sidecar(sidecar));
    return changed_message(options.asset, changed, options.dry_run);
}

std::string validate_speech(SpeechWorkspace& workspace, const Options& options, Json& envelope)
{
    std::set<std::string> declared;
    for (const auto& id : workspace.ids("assets"))
        if (workspace.declares_sidecar(id))
            declared.insert(id);
    std::vector<authoring::SpeechSidecarSource> files;
    std::error_code error;
    const auto directory = workspace.root() / fs::path(authoring::speech_directory);
    if (fs::is_directory(directory, error))
        for (const auto& entry : fs::directory_iterator(directory)) {
            const auto name = entry.path().filename().u8string();
            const auto asset =
                authoring::speech_sidecar_asset(std::string(authoring::speech_directory) + "/" +
                                                std::string(name.begin(), name.end()));
            if (asset.empty())
                continue;
            files.push_back({asset, *workspace.sidecar_bytes(asset)});
        }
    std::ranges::sort(files, {}, &authoring::SpeechSidecarSource::asset);
    Json found = Json::array();
    validate_sidecars(workspace, files, declared, found);
    if (!options.asset.empty()) {
        (void)workspace.recording(options.asset);
        const auto path = authoring::speech_sidecar_path(options.asset);
        const auto owner = "/speech/" + options.asset;
        const auto missing = "/assets/" + options.asset + "/data/speechSidecar";
        std::erase_if(files, [&](const auto& file) { return file.asset != options.asset; });
        for (const auto& issue : found.array_range()) {
            const auto where = issue.at("path").as<std::string>();
            if (where == owner || where.starts_with(owner + "/") || where == missing ||
                issue.at("message").as<std::string>().find(path + ".") != std::string::npos)
                envelope["diagnostics"].push_back(issue);
        }
    } else
        envelope["diagnostics"] = std::move(found);
    envelope["checked"] = Json::array();
    for (const auto& file : files)
        envelope["checked"].push_back(file.asset);
    if (std::ranges::any_of(envelope["diagnostics"].array_range(),
                            [](const Json& issue) { return issue.at("severity") == "error"; })) {
        envelope["success"] = false;
        envelope["exitCode"] = 4;
        return "Speech data is not valid.";
    }
    return "Checked " + std::to_string(files.size()) +
           (files.size() == 1 ? " Speech Sidecar." : " Speech Sidecars.");
}

} // namespace

NativeRenderResult run_native_speech(const std::vector<std::string>& command,
                                     const fs::path& project_root)
{
    Json envelope = Json::object();
    envelope["success"] = true;
    envelope["exitCode"] = 0;
    envelope["diagnostics"] = Json::array();
    std::string message;
    const auto fail = [&](int exit_code, const std::string& code, const std::string& path,
                          const std::string& text) {
        envelope["success"] = false;
        envelope["exitCode"] = exit_code;
        envelope["diagnostics"].push_back(diagnostic_json({path, code, text, "error"}));
    };
    try {
        const auto options = parse_options(command);
        SpeechWorkspace workspace(project_root);
        if (!options.asset.empty()) {
            envelope["asset"] = options.asset;
            envelope["path"] = authoring::speech_sidecar_path(options.asset);
        }
        if (options.action == "export")
            message = export_sidecar(workspace, options, envelope);
        else if (options.action == "import")
            message = import_sidecar(workspace, options, envelope);
        else if (options.action == "generate")
            message = generate_sidecar(workspace, options, envelope);
        else if (options.action == "generate-visemes")
            message = generate_visemes(workspace, options, envelope);
        else
            message = validate_speech(workspace, options, envelope);
        if (options.dry_run)
            envelope["dryRun"] = true;
    } catch (const SpeechFailure& failure) {
        fail(failure.exit_code, failure.code, failure.path, failure.what());
    } catch (const std::exception& error) {
        fail(70, "speech.internal", "/speech", error.what());
    }
    return {json_access::dump(envelope), std::move(message)};
}

std::string generate_editor_visemes(std::string_view request)
{
    const auto input = json_access::parse(request).value();
    const auto path = native_path_from_utf8(input.at("recordingPath").as<std::string>());
    const auto fingerprint = authoring::exact_source_revision(read_file(path, "the recording"));
    const auto format = input.at("format").as<std::string>();
    constexpr std::array<std::string_view, 6> audio_formats{"wav", "flac", "mp3",
                                                            "ogg", "mov",  "matroska"};
    if (std::ranges::find(audio_formats, format) == audio_formats.end())
        throw std::runtime_error("Unsupported Audio Asset format.");
    const authoring::SpeechAudio audio{analysis_sample_rate,
                                       decode_mono_audio(path, analysis_sample_rate, {}, format)};
    std::vector<authoring::SpeechVisemeKeyframe> locked;
    if (!input.at("workingSidecar").is_null()) {
        auto working =
            authoring::parse_speech_sidecar(json_access::dump(input.at("workingSidecar")));
        if (!working.sidecar)
            throw std::runtime_error("Invalid working Speech Sidecar.");
        if (working.sidecar->visemes)
            for (const auto& frame : working.sidecar->visemes->keyframes)
                if (frame.locked) {
                    if (frame.time_ms > audio.duration_ms())
                        throw std::runtime_error(
                            "A locked keyframe is past the end of the recording.");
                    locked.push_back(frame);
                }
    }
    const auto generator = authoring::make_acoustic_viseme_generator();
    auto keyframes = generator->generate({audio, locked});
    if (keyframes.empty())
        throw std::runtime_error("No visemes could be generated.");
    SpeechSidecar result{{fingerprint, audio.duration_ms()}, {}};
    result.visemes = authoring::SpeechVisemeTrack{std::string(generator->name()), std::nullopt,
                                                  std::move(keyframes)};
    return authoring::canonical_speech_sidecar(result);
}

} // namespace noveltea::cli
