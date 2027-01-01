#pragma once

#include "contracts.hpp"

#include <noveltea/core/prepared_speech.hpp>
#include <noveltea/core/text_content.hpp>
#include <noveltea/core/rich_text.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace noveltea::authoring {

inline constexpr std::string_view speech_directory = "speech";
[[nodiscard]] std::string speech_sidecar_path(std::string_view audio_asset_id);
// The Audio Asset ID of `speech/<id>.json`, or empty for any other path.
[[nodiscard]] std::string speech_sidecar_asset(std::string_view relative_path);

// The words one Voice Cue covers in one language. Boundaries count from the start of the cue span.
struct SpeechRealization {
    struct Phrase {
        std::string spoken;
        std::uint32_t display_begin = 0;
        std::uint32_t display_end = 0;
        // A `[say]` phrase has no mapping between its letters and the displayed ones.
        bool pronunciation = false;
    };
    std::vector<std::string> units;
    std::uint64_t start = 0; // of the cue span in the displayed Line
    std::size_t line_length = 0;
    std::vector<Phrase> phrases;
    std::string display_fingerprint;
    std::string spoken_fingerprint;
    // A wait, locked pause or page inside the span holds the text while the recording plays on.
    bool hard_stop = false;
};

struct SpeechVoiceCue {
    std::string dialogue;
    std::string line;
    std::string cue;
    std::string path; // Project JSON Pointer
    std::string asset;
    std::string policy = "auto";
    std::vector<std::pair<std::string, std::string>> language_pairs; // voice, text
    std::string text_path;
    std::string text_kind;   // `inline`, `localized` or `lua-expression`
    std::string text_source; // the inline text or the Message key
    core::TextMarkup markup = core::TextMarkup::Plain;
    std::uint64_t start = 0;
    std::optional<std::uint64_t> end;
    std::uint64_t start_ms = 0;
    std::string unsupported; // why this cue can never drive text reveal
};

enum class SpeechTrackState : std::uint8_t {
    Current,
    RecordingChanged,
    TextChanged,
    PronunciationChanged,
    BrokenReference,
    Unsupported,
    OutOfRange
};

struct SpeechTrackStatus {
    SpeechTrackState state = SpeechTrackState::Current;
    std::string message;
    const SpeechVoiceCue* cue = nullptr;
    std::optional<SpeechRealization> realization;
};

struct SpeechTimingMarker {
    std::uint32_t time_ms = 0;
    std::uint32_t grapheme = 0;
    bool locked = false;
    bool operator==(const SpeechTimingMarker&) const = default;
};

// The recording that timed data was made for.
struct SpeechRecording {
    std::string fingerprint;
    std::uint32_t duration_ms = 0;
    bool operator==(const SpeechRecording&) const = default;
};

using SpeechVisemeWeights = std::array<double, core::viseme_count>; // zero when absent

struct SpeechVisemeKeyframe {
    std::uint32_t time_ms = 0;
    SpeechVisemeWeights weights{};
    bool locked = false;
    bool operator==(const SpeechVisemeKeyframe&) const = default;
};

struct SpeechVisemeTrack {
    std::string generator;
    // Set only when the track was made for another recording than the sidecar's, so it is stale.
    std::optional<SpeechRecording> recording;
    std::vector<SpeechVisemeKeyframe> keyframes;
    bool operator==(const SpeechVisemeTrack&) const = default;
};

struct SpeechTrack {
    core::RevealTimingKey key;
    std::string display_fingerprint;
    std::string spoken_fingerprint;
    std::vector<SpeechTimingMarker> markers;
    // Set only when the track was made for another recording than the sidecar's, so it is stale.
    std::optional<SpeechRecording> recording = std::nullopt;
    bool operator==(const SpeechTrack&) const = default;
};

// The document at `speech/<audio-asset-id>.json`.
struct SpeechSidecar {
    SpeechRecording recording;
    std::vector<SpeechTrack> tracks;
    std::optional<SpeechVisemeTrack> visemes = std::nullopt;
    bool operator==(const SpeechSidecar&) const = default;
};

struct ParsedSpeechSidecar {
    std::optional<SpeechSidecar> sidecar; // absent when the file is not valid
    std::vector<Diagnostic> diagnostics;
};
// Checks strict JSON and the sidecar contract.
[[nodiscard]] ParsedSpeechSidecar parse_speech_sidecar(std::string_view bytes);
// Points the sidecar at `recording` and keeps every track. Tracks of the former recording remember
// it and become stale, and tracks already made for the new one become current again. Fails when the
// same recording is given with a different length.
[[nodiscard]] bool rebase_speech_recording(SpeechSidecar& sidecar, SpeechRecording recording);
// Decoders disagree about the padding of compressed files by up to about one codec frame.
[[nodiscard]] bool same_speech_duration(std::uint64_t left_ms, std::uint64_t right_ms);
// Whether the Viseme Track belongs to this recording. An empty fingerprint is unknown.
[[nodiscard]] bool current_viseme_track(const SpeechSidecar& sidecar, std::string_view recording);
// Track order, key order and spacing shared by every writer.
[[nodiscard]] std::string canonical_speech_sidecar(const SpeechSidecar& sidecar);
// The same layout in the authored track order. An open Project edits tracks by position, so its
// Save must not reorder them.
[[nodiscard]] std::string speech_sidecar_text(const SpeechSidecar& sidecar);
// Moves the tracks of a renamed Dialogue. Fingerprints, markers and locks do not name it. Returns
// whether any track changed.
bool rename_speech_dialogue(SpeechSidecar& sidecar, std::string_view from, std::string_view to);

// Reads Voice Cues, effective text and recordings of one admitted Project. Both validation and
// host preparation use it, so they agree on which tracks are current.
class SpeechProject {
public:
    using Record =
        std::function<std::optional<std::string>(std::string_view family, std::string_view id)>;

    // `localization` is the normalized Project localization as JSON.
    SpeechProject(std::string_view localization, Record normalized_record);
    ~SpeechProject();

    // Cues of one Dialogue in authored order. The result stays valid for the object's lifetime.
    [[nodiscard]] const std::vector<SpeechVoiceCue>& voice_cues(const std::string& dialogue);

    // The locale that supplies this cue's text when `locale` is active.
    [[nodiscard]] std::string effective_text_locale(const SpeechVoiceCue& cue,
                                                    std::string locale) const;
    [[nodiscard]] std::string physical_asset(const SpeechVoiceCue& cue,
                                             const std::string& voice_locale) const;
    [[nodiscard]] std::optional<SpeechRealization>
    realize(const SpeechVoiceCue& cue, const std::string& text_locale, std::string& error) const;

    // `recording` is the fingerprint of the physical source file, or empty when it is unknown.
    [[nodiscard]] SpeechTrackStatus inspect(const std::string& audio_asset,
                                            const SpeechSidecar& sidecar, const SpeechTrack& track,
                                            std::string_view recording);

    // Text and voice locales that a `required` cue must have current timing for.
    [[nodiscard]] std::vector<std::pair<std::string, std::string>>
    required_pairs(const SpeechVoiceCue& cue) const;
    [[nodiscard]] bool known_voice_locale(const std::string& locale) const;
    [[nodiscard]] bool known_text_locale(const std::string& locale) const;

private:
    [[nodiscard]] std::string message_id(const SpeechVoiceCue& cue) const;
    [[nodiscard]] std::pair<std::string, std::string>
    realized_voice(const SpeechVoiceCue& cue, std::string locale) const; // locale, Asset

    struct State;
    std::unique_ptr<State> m_state;
};

struct SpeechSidecarSource {
    std::string asset;
    std::string bytes;
};

struct SpeechValidationInput {
    std::vector<SpeechSidecarSource> sidecars;
    std::set<std::string> declared_assets;
    // Dialogues that may contain a `required` cue.
    std::set<std::string> dialogues;
    std::function<std::string(const std::string& audio_asset)> recording_fingerprint;
};

ValidationResult validate_project_speech(SpeechProject& project,
                                         const SpeechValidationInput& input);

// The current tracks of a validated sidecar for the given text locales. A timing track is repeated
// for each selected locale that inherits its text, so the player looks up its own active locale.
// The Viseme Track depends on the recording alone.
struct SpeechPreparation {
    std::optional<core::PreparedSpeech> speech; // absent when no track is usable
    std::vector<Diagnostic> diagnostics;
};
[[nodiscard]] SpeechPreparation
prepare_speech(SpeechProject& project, const std::string& audio_asset, const SpeechSidecar& sidecar,
               std::string_view recording, const std::vector<std::string>& text_locales);

[[nodiscard]] std::optional<core::SpeechDigest> speech_digest(std::string_view fingerprint);

} // namespace noveltea::authoring
