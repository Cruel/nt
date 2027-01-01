#pragma once

#include "noveltea/active_text_layout.hpp"
#include "noveltea/active_text_playback.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/core/diagnostic.hpp"
#include "noveltea/core/feature_view.hpp"
#include "noveltea/core/line_voice_position.hpp"
#include "noveltea/presentation/presentation_coordinator.hpp"
#include "noveltea/core/presentation_keys.hpp"
#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/reactive_driver.hpp"
#include "noveltea/core/runtime_user_settings.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace noveltea::ui::rmlui {

using ActiveTextPresenterShaper = std::function<TextLayout(const StyledText&, float)>;

struct ActiveTextPresenterSurface {
    Rect bounds{};
    Color text_color = Color::from_rgba8(247, 244, 237);
    std::string language = "und";
    float text_scale_factor = 1.0f;
    float font_raster_scale = 1.0f;
};

struct ActiveTextPresenterActivation {
    bool consumed = false;
    bool local_state_changed = false;
    std::optional<core::RuntimeInputMessage> input;
};

struct ActiveTextSpeechBlipHost {
    std::function<bool(const std::optional<core::CharacterId>& speaker,
                       const std::optional<core::PresentationOwner>& owner)>
        line_voice_active;
    std::function<bool(const core::AssetId& asset, float gain, float pitch)> play_blip;
};

class ActiveTextPresenter {
public:
    explicit ActiveTextPresenter(core::Diagnostics& diagnostics);
    ~ActiveTextPresenter();

    ActiveTextPresenter(const ActiveTextPresenter&) = delete;
    ActiveTextPresenter& operator=(const ActiveTextPresenter&) = delete;

    void initialize(assets::AssetManager& assets, ActiveTextPresenterShaper shape_text,
                    const ShaderMaterialProject* shader_materials = nullptr);
    void set_speech_blip_host(ActiveTextSpeechBlipHost host) noexcept
    {
        m_speech_blip_host = std::move(host);
    }
    void set_voice_source(std::function<core::LineVoiceFrame()> source) noexcept
    {
        m_voice_source = std::move(source);
    }
    void set_speech_blip_preferences(double blip_volume, double sfx_volume) noexcept
    {
        m_speech_blip_volume = blip_volume;
        m_sfx_volume = sfx_volume;
    }
    [[nodiscard]] std::optional<core::RuntimeInputMessage>
    advance(const core::TypedRuntimeUIViewState* view, float delta_seconds,
            bool semantic_skip = false, bool line_seen = false,
            const core::CompiledProject* project = nullptr);
    void refresh_layout(const core::TypedRuntimeUIViewState* view,
                        const std::optional<ActiveTextPresenterSurface>& surface,
                        const core::CompiledProject* project = nullptr,
                        std::string_view locale = {});
    void reset_playback() noexcept;
    void set_reveal_speed(const core::TextRevealSpeed& speed) noexcept;

    [[nodiscard]] ActiveTextPresenterActivation activate(const core::TypedRuntimeUIViewState* view,
                                                         float x, float y);
    [[nodiscard]] ActiveTextPresenterActivation
    activate_continue(const core::TypedRuntimeUIViewState* view);
    [[nodiscard]] bool page_ready() const noexcept
    {
        return m_playback.pacing_complete && m_playback.can_continue &&
               !m_timed_page_expired_this_tick && !m_timed_page_click_pending;
    }

    [[nodiscard]] const ActiveTextLayout& render_snapshot() const noexcept { return m_layout; }
    [[nodiscard]] bool direct_render_enabled() const noexcept { return m_direct_render_enabled; }
    [[nodiscard]] bool has_font_lease() const noexcept;
    [[nodiscard]] core::ActiveTextPresentationPhase presentation_phase() const noexcept;
    [[nodiscard]] std::optional<core::InputFlowBlockerHandle> line_wait() const noexcept
    {
        return m_line_wait;
    }
    void append_speech_signal(core::SpeechSignalFrame& frame,
                              const core::TypedRuntimeUIViewState* view, bool gameplay_paused);

private:
    struct FontBinding {
        std::string alias;
        std::optional<assets::AssetRequestHandle<assets::FontAsset>> request;
        std::optional<assets::AssetLease<assets::FontAsset>> lease;
        bool failed = false;
    };

    // What the text last did with one Voice occurrence.
    struct VoiceFollow {
        core::LineVoicePosition position;
        double followed_ms = 0.0; // playhead when the text last kept up with it
        bool behind_stop = false; // a hard stop held the text since then
    };

    [[nodiscard]] std::optional<ActiveTextVoicePacing>
    follow_voice(const core::TypedRuntimeUIViewState& view, const core::RichTextDocument& document,
                 std::optional<core::LineVoicePosition> sample);
    void ensure_font_requests_current(const core::RichTextDocument& document);
    [[nodiscard]] bool poll_font_requests();

    core::Diagnostics& m_diagnostics;
    assets::AssetManager* m_assets = nullptr;
    const ShaderMaterialProject* m_shader_materials = nullptr;
    ActiveTextPlaybackState m_playback;
    std::optional<core::InputFlowBlockerHandle> m_line_wait;
    ActiveTextPlaybackConfig m_playback_config{};
    std::size_t m_page_index = 0;
    std::size_t m_page_count = 1;
    ActiveTextPresenterShaper m_shape_text;
    std::vector<FontBinding> m_fonts;
    std::map<core::AssetId, assets::AssetLease<assets::TextureAsset>> m_icon_leases;
    std::set<core::AssetId> m_reported_icons;
    assets::AssetSourceGeneration m_asset_generation;
    ActiveTextLayout m_layout;
    std::string m_content_key;
    std::string m_realization_key;
    double m_overall_reveal_progress = 0.0;
    double m_committed_reveal_progress = 0.0;
    std::size_t m_committed_reveal_page = 0;
    double m_time_seconds = 0.0;
    bool m_timed_page_click_pending = false;
    bool m_timed_page_expired_this_tick = false;
    bool m_no_wait_emitted = false;
    bool m_dialogue_cursor_owned = false;
    bool m_direct_render_enabled = true;
    std::optional<core::CharacterId> m_speech_speaker;
    bool m_speech_has_line = false;
    core::SpeechSignalFrame m_speech_resets;
    ActiveTextSpeechBlipHost m_speech_blip_host;
    std::function<core::LineVoiceFrame()> m_voice_source;
    std::optional<VoiceFollow> m_voice_follow;
    // Cues up to here were missed while the text was behind. They are crossed as if skipped.
    double m_voice_catch_up_progress = 0.0;
    bool m_line_start_sent = false;
    ActiveTextBlipState m_blip_state;
    double m_speech_blip_volume = 1.0;
    double m_sfx_volume = 1.0;
};

} // namespace noveltea::ui::rmlui
