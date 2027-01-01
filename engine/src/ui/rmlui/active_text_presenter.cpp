#include "ui/rmlui/active_text_presenter.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/active_text.hpp"
#include "noveltea/core/displayed_text.hpp"
#include "text/text_breaks.hpp"
#include "ui/rmlui/rmlui_custom_components.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>
#include <variant>

namespace noveltea::ui::rmlui {
namespace {

// Longer playhead jumps than this come from a seek or a held text, not from audio buffering.
constexpr double voice_time_tolerance_ms = 250.0;

constexpr float kActiveTextBaseSize = 17.0f;

core::RichTextDocument active_text_document(const core::TypedRuntimeUIViewState& state,
                                            const ShaderMaterialProject* shader_materials)
{
    return make_active_text_snapshot(state, shader_materials).rich_text;
}

std::string active_text_content_key(const core::TypedRuntimeUIViewState& state)
{
    if (state.scene) {
        if (state.scene->text && state.scene->text_step)
            return state.mode + ":scene:" + state.scene->scene.text() + ":" +
                   state.scene->text_step->text();
        return {};
    }
    if (state.dialogue) {
        if (state.dialogue->line && state.dialogue->segment)
            return state.mode + ":dialogue:" + std::to_string(state.dialogue->frame.number()) +
                   ":" + state.dialogue->segment->text();
        return {};
    }
    if (state.room)
        return state.mode + ":room:" + state.room->room.text() + ":" +
               std::to_string(state.room->visits);
    return {};
}

const core::PresentedTextState* speech_line(const core::TypedRuntimeUIViewState* view)
{
    if (!view)
        return nullptr;
    if (view->scene)
        return view->scene->text ? &*view->scene->text : nullptr;
    return view->dialogue && view->dialogue->line ? &*view->dialogue->line : nullptr;
}

std::optional<core::PresentationOwner> speech_owner(const core::TypedRuntimeUIViewState* view)
{
    if (!view || view->scene || !view->dialogue || !view->dialogue->line)
        return std::nullopt;
    return core::DialoguePresentationOwner{view->dialogue->frame, view->dialogue->dialogue};
}

std::optional<core::compiled::SpeechBlipConfig>
resolve_line_speech_blip(const core::TypedRuntimeUIViewState* view,
                         const assets::AssetManager* assets, const core::CompiledProject* project)
{
    const auto* line = speech_line(view);
    if (!line)
        return std::nullopt;
    std::optional<core::compiled::SpeechBlipOverride> character_override;
    if (line->speaker && project) {
        if (const auto* character = project->find_character(*line->speaker))
            character_override = character->dialogue.speech_blip;
    }
    std::optional<core::compiled::SpeechBlipConfig> style_blip;
    if (assets) {
        const auto& config = assets->font_config();
        if (const auto found = config.locale_styles.find(config.active_locale);
            found != config.locale_styles.end())
            style_blip = found->second.speech_blip;
    }
    return core::compiled::resolve_speech_blip(style_blip, character_override);
}

std::size_t page_grapheme_count(const core::RichTextDocument& page)
{
    std::size_t count = 0;
    for (const auto& run : page.runs) {
        if (run.beat != core::RichTextBeat::None)
            continue;
        count += text::split_utf8_graphemes(run.text).size();
    }
    return count;
}

ActiveTextPlaybackInput playback_input(const core::TypedRuntimeUIViewState& state,
                                       std::size_t page_index, float delta_seconds,
                                       const ShaderMaterialProject* shader_materials,
                                       const ActiveTextPlaybackConfig& config)
{
    const auto document = active_text_document(state, shader_materials);
    const auto page = active_text_document_page(document, page_index);
    auto pacing = make_active_text_pacing_plan(page, config);
    const auto glyph_count = pacing.rates.size();
    return ActiveTextPlaybackInput{
        .body_key = active_text_content_key(state),
        .glyph_count = glyph_count,
        .delta_seconds = delta_seconds,
        .awaiting_continue = state.can_continue,
        .page_break = page_index + 1u < active_text_page_count(document),
        .page_delay_seconds = page.page_breaks.empty()
                                  ? 0.0f
                                  : static_cast<float>(page.page_breaks.front().delay_ms) / 1000.0f,
        .pacing = std::move(pacing)};
}

double active_text_overall_progress(const core::RichTextDocument& document, std::size_t page_index,
                                    float page_progress)
{
    const auto page_count = active_text_page_count(document);
    page_index = std::min(page_index, page_count - 1u);
    std::uint64_t revealed = 0;
    std::uint64_t total = 0;
    for (std::size_t page = 0; page < page_count; ++page) {
        const auto page_length =
            core::displayed_grapheme_count(active_text_document_page(document, page));
        total += page_length;
        if (page < page_index)
            revealed += page_length;
    }
    revealed += build_active_text_frame(active_text_document_page(document, page_index),
                                        ActiveTextOptions{.reveal_progress = page_progress})
                    .visible_glyphs;
    return total == 0
               ? 1.0
               : std::clamp(static_cast<double>(revealed) / static_cast<double>(total), 0.0, 1.0);
}

struct PageExtent {
    std::uint64_t first = 0;
    std::uint64_t total = 0;
};

PageExtent active_text_page_extent(const core::RichTextDocument& document, std::size_t page_index)
{
    PageExtent result;
    for (std::size_t page = 0; page < active_text_page_count(document); ++page) {
        const auto length =
            core::displayed_grapheme_count(active_text_document_page(document, page));
        if (page < page_index)
            result.first += length;
        result.total += length;
    }
    return result;
}

void remap_active_text_progress(const core::RichTextDocument& document, double overall_progress,
                                std::size_t& page_index, float& page_progress,
                                std::size_t preferred_page = 0)
{
    const auto page_count = active_text_page_count(document);
    std::uint64_t total = 0;
    for (std::size_t page = 0; page < page_count; ++page)
        total += core::displayed_grapheme_count(active_text_document_page(document, page));
    const double target = std::clamp(overall_progress, 0.0, 1.0) * static_cast<double>(total);
    std::uint64_t prefix = 0;
    page_index = 0;
    for (std::size_t page = 0; page < page_count; ++page) {
        const auto length =
            core::displayed_grapheme_count(active_text_document_page(document, page));
        const double end = static_cast<double>(prefix + length);
        if (page + 1u == page_count || target < end - 1e-8 ||
            (std::abs(target - end) <= 1e-8 && page >= preferred_page)) {
            page_index = page;
            // Count whole revealed graphemes, so a saved cursor never lands past a lock.
            const auto revealed =
                std::clamp(std::floor(target - static_cast<double>(prefix) + 1e-8), 0.0,
                           static_cast<double>(length));
            page_progress =
                length == 0 ? 1.0f : static_cast<float>(revealed / static_cast<double>(length));
            return;
        }
        prefix += length;
    }
}

std::optional<core::RuntimeInputMessage>
dialogue_reveal_input(const core::TypedRuntimeUIViewState* view, std::size_t page_index,
                      float reveal_progress, bool skipping, bool keeps_voice,
                      const ShaderMaterialProject* shader_materials)
{
    if (view == nullptr || view->scene || !view->dialogue || !view->dialogue->line ||
        !view->dialogue->segment)
        return std::nullopt;
    const auto document = active_text_document(*view, shader_materials);
    const double progress = active_text_overall_progress(document, page_index, reveal_progress);
    if (progress < view->dialogue->reveal_progress ||
        (progress == view->dialogue->reveal_progress && page_index == view->dialogue->reveal_page))
        return std::nullopt;
    return core::RuntimeInputMessage{core::AdvanceDialogueRevealInput{
        view->dialogue->frame, view->dialogue->dialogue, *view->dialogue->segment, progress,
        skipping, page_index, keeps_voice}};
}

bool interactable_available(const core::TypedRuntimeUIViewState& view,
                            const core::InteractableInstanceId& interactable)
{
    const bool available_in_room =
        view.room &&
        std::any_of(
            view.room->placements.begin(), view.room->placements.end(), [&](const auto& placement) {
                return std::any_of(
                    placement.occupants.begin(), placement.occupants.end(),
                    [&](const auto& occupant) {
                        const auto* subject =
                            std::get_if<core::compiled::InteractableInteractionSubject>(
                                &occupant.subject);
                        return subject != nullptr && subject->interactable == interactable &&
                               occupant.visible && occupant.enabled;
                    });
            });
    const bool available_in_inventory = std::any_of(
        view.inventory.items.begin(), view.inventory.items.end(), [&](const auto& item) {
            return item.interactable == interactable && item.visible && item.enabled;
        });
    return available_in_room || available_in_inventory;
}

} // namespace

ActiveTextPresenter::ActiveTextPresenter(core::Diagnostics& diagnostics)
    : m_diagnostics(diagnostics)
{
}

ActiveTextPresenter::~ActiveTextPresenter() = default;

void ActiveTextPresenter::set_reveal_speed(const core::TextRevealSpeed& speed) noexcept
{
    m_playback_config.instant_reveal = std::holds_alternative<core::InstantTextReveal>(speed);
    const auto* multiplier = std::get_if<double>(&speed);
    m_playback_config.reveal_glyphs_per_second =
        ActiveTextPlaybackConfig{}.reveal_glyphs_per_second *
        static_cast<float>(multiplier ? *multiplier : 1.0);
}

void ActiveTextPresenter::reset_playback() noexcept
{
    m_voice_follow.reset();
    m_voice_catch_up_progress = 0.0;
    m_line_start_sent = false;
    if (m_speech_has_line)
        m_speech_resets.reset_speaker(m_speech_speaker);
    m_speech_has_line = false;
    m_speech_speaker.reset();
    m_playback = {};
    m_line_wait.reset();
    m_blip_state.reset(0, 0, 0);
    m_page_index = 0;
    m_page_count = 1;
    m_layout = {};
    m_icon_leases.clear();
    m_content_key.clear();
    m_realization_key.clear();
    m_overall_reveal_progress = 0.0;
    m_committed_reveal_progress = 0.0;
    m_committed_reveal_page = 0;
    m_time_seconds = 0.0;
    m_timed_page_click_pending = false;
    m_timed_page_expired_this_tick = false;
    m_no_wait_emitted = false;
    m_dialogue_cursor_owned = false;
}

void ActiveTextPresenter::initialize(assets::AssetManager& assets,
                                     ActiveTextPresenterShaper shape_text,
                                     const ShaderMaterialProject* shader_materials)
{
    m_assets = &assets;
    m_shader_materials = shader_materials;
    m_shape_text = std::move(shape_text);
    ensure_font_requests_current({});
}

void ActiveTextPresenter::ensure_font_requests_current(const core::RichTextDocument& document)
{
    if (m_assets == nullptr)
        return;

    const std::uint64_t current_generation = m_assets->source_generation_on_owner().value;
    if (m_asset_generation.value != current_generation) {
        m_fonts.clear();
        m_reported_icons.clear();
        m_asset_generation.value = current_generation;
    }

    std::vector<std::string> aliases;
    aliases.push_back(m_assets->default_font_alias());
    aliases.insert(aliases.end(), m_assets->font_fallback_aliases().begin(),
                   m_assets->font_fallback_aliases().end());
    aliases.push_back(std::string(kSystemFontAlias));
    for (const auto& run : document.runs) {
        if (!run.style.font_alias.empty())
            aliases.push_back(run.style.font_alias);
        else if (const auto* style = m_assets->font_config().named_style(run.style.style_id))
            aliases.push_back(style->font_family.text());
    }
    std::sort(aliases.begin(), aliases.end());
    aliases.erase(std::unique(aliases.begin(), aliases.end()), aliases.end());

    for (const auto& alias : aliases) {
        const auto existing =
            std::find_if(m_fonts.begin(), m_fonts.end(),
                         [&](const auto& binding) { return binding.alias == alias; });
        if (existing != m_fonts.end())
            continue;

        FontBinding binding;
        binding.alias = alias;
        auto requested = m_assets->request_font(
            assets::FontAssetRequest{
                .alias = alias, .source_path = std::nullopt, .style = TextFontRegular},
            assets::AssetRequestReason::Demand);
        if (requested)
            binding.request = std::move(*requested.value_if());
        else {
            m_diagnostics.push_back(std::move(requested).error());
            binding.failed = true;
        }
        m_fonts.push_back(std::move(binding));
    }
}

bool ActiveTextPresenter::poll_font_requests()
{
    bool pending = false;
    for (auto& binding : m_fonts) {
        if (binding.lease) {
            binding.lease->mark_used_on_owner();
            continue;
        }
        if (!binding.request)
            continue;
        if (binding.request->state() == assets::AssetRequestState::Ready) {
            binding.lease = std::move(*binding.request).take_ready();
            binding.request.reset();
            if (binding.lease)
                binding.lease->mark_used_on_owner();
            continue;
        }
        if (binding.request->state() == assets::AssetRequestState::Pending) {
            pending = true;
            continue;
        }
        core::append_diagnostics(m_diagnostics, binding.request->diagnostics());
        binding.request.reset();
        binding.failed = true;
    }
    return !pending;
}

std::optional<ActiveTextVoicePacing>
ActiveTextPresenter::follow_voice(const core::TypedRuntimeUIViewState& view,
                                  const core::RichTextDocument& document,
                                  std::optional<core::LineVoicePosition> sample)
{
    const auto* dialogue = !view.scene && view.dialogue ? &*view.dialogue : nullptr;
    // A retained view can be older than the session the sample came from.
    if (sample &&
        (!dialogue || sample->frame != dialogue->frame || sample->dialogue != dialogue->dialogue ||
         dialogue->segment != sample->segment || sample->text_locale != view.locale.active_locale))
        sample.reset();
    if (sample) {
        if (!m_voice_follow || m_voice_follow->position.operation != sample->operation)
            m_voice_follow = VoiceFollow{*sample, sample->time_ms};
        else
            m_voice_follow->position = std::move(*sample);
    } else {
        if (!m_voice_follow || m_voice_follow->position.text_locale != view.locale.active_locale ||
            m_voice_follow->position.end_ms - m_voice_follow->position.time_ms >
                voice_time_tolerance_ms)
            return std::nullopt;
        // The recording ran out, so all of its text is due once no hard stop holds it.
        m_voice_follow->position.position = m_voice_follow->position.end;
        m_voice_follow->position.next_begin.reset();
    }

    const auto extent = active_text_page_extent(document, m_page_index);
    const auto to_page = [&](double progress) {
        const double grapheme = progress * static_cast<double>(extent.total);
        const double whole = std::round(grapheme);
        return static_cast<float>((std::abs(grapheme - whole) < 1e-6 ? whole : grapheme) -
                                  static_cast<double>(extent.first));
    };
    const auto& position = m_voice_follow->position;
    return ActiveTextVoicePacing{.begin = to_page(position.begin),
                                 .end = to_page(position.end),
                                 .target = to_page(position.position),
                                 .hold_from = position.next_begin
                                                  ? std::optional{to_page(*position.next_begin)}
                                                  : std::nullopt};
}

std::optional<core::RuntimeInputMessage>
ActiveTextPresenter::advance(const core::TypedRuntimeUIViewState* view, float delta_seconds,
                             bool semantic_skip, bool line_seen,
                             const core::CompiledProject* project)
{
    const std::string content_key = view ? active_text_content_key(*view) : std::string{};
    const auto document =
        view ? active_text_document(*view, m_shader_materials) : core::RichTextDocument{};
    const std::string realization_key =
        (view ? view->locale.active_locale : std::string{}) + "\x1f" + document.source;
    const auto* dialogue = view && !view->scene && view->dialogue ? &*view->dialogue : nullptr;
    const bool same_occurrence = !content_key.empty() && content_key == m_content_key;
    const bool realization_changed =
        view && same_occurrence && realization_key != m_realization_key;
    const bool cursor_rolled_back = same_occurrence && dialogue &&
                                    (dialogue->reveal_progress < m_committed_reveal_progress ||
                                     (dialogue->reveal_progress == m_committed_reveal_progress &&
                                      dialogue->reveal_page < m_committed_reveal_page));
    // A semantic replay can advance the committed cursor independently of
    // this presenter's clock. Ordinary acknowledgements of locally emitted
    // reveal inputs must not reset the disposable pacing state.
    const bool cursor_advanced_externally =
        same_occurrence && dialogue &&
        (dialogue->reveal_progress > m_overall_reveal_progress + 1e-8 ||
         (std::abs(dialogue->reveal_progress - m_overall_reveal_progress) <= 1e-8 &&
          dialogue->reveal_page > m_page_index));
    const auto* line = speech_line(view);
    if (m_speech_has_line && (!same_occurrence || !line || line->speaker != m_speech_speaker ||
                              realization_changed || cursor_rolled_back)) {
        m_speech_resets.reset_speaker(m_speech_speaker);
        if (line)
            m_speech_resets.reset_speaker(line->speaker);
    }
    if (line && m_speech_resets.any.hard_reset)
        m_speech_resets.reset_speaker(line->speaker);
    m_speech_has_line = line != nullptr;
    m_speech_speaker = line ? line->speaker : std::nullopt;
    const double preserved_progress =
        (realization_changed || cursor_rolled_back || cursor_advanced_externally)
            ? (dialogue ? std::clamp(dialogue->reveal_progress, 0.0, 1.0)
                        : m_overall_reveal_progress)
            : 0.0;
    float initial_progress = 0.0f;
    if (!same_occurrence || cursor_rolled_back) {
        m_voice_follow.reset();
        m_voice_catch_up_progress = 0.0;
        m_line_start_sent = false;
    }
    if (!content_key.empty() && content_key != m_content_key) {
        m_page_index = 0;
        m_overall_reveal_progress = 0.0;
        m_timed_page_click_pending = false;
        m_no_wait_emitted = false;
        if (dialogue && (dialogue->reveal_progress > 0.0 || dialogue->reveal_page > 0))
            remap_active_text_progress(document, dialogue->reveal_progress, m_page_index,
                                       initial_progress, dialogue->reveal_page);
    } else if (realization_changed || cursor_rolled_back || cursor_advanced_externally) {
        remap_active_text_progress(document, preserved_progress, m_page_index, initial_progress,
                                   dialogue ? dialogue->reveal_page : m_page_index);
        m_playback.body_key.clear();
        m_timed_page_click_pending = false;
        if (cursor_rolled_back)
            m_no_wait_emitted = false;
    }
    m_content_key = content_key;
    m_realization_key = realization_key;
    m_committed_reveal_progress = dialogue ? dialogue->reveal_progress : 0.0;
    m_committed_reveal_page = dialogue ? dialogue->reveal_page : 0;
    m_dialogue_cursor_owned = dialogue && dialogue->segment && dialogue->line.has_value();
    m_page_count = active_text_page_count(document);
    m_timed_page_expired_this_tick = false;

    const auto previous_instance = m_playback.instance_id;
    ActiveTextPlaybackInput input;
    if (view)
        input = playback_input(*view, m_page_index, delta_seconds, m_shader_materials,
                               m_playback_config);
    else
        input.delta_seconds = delta_seconds;
    if (std::exchange(m_timed_page_click_pending, false))
        input.delta_seconds = 0.0f;
    input.initial_progress = initial_progress;
    input.semantic_skip = semantic_skip;
    input.line_seen = line_seen;
    auto voice_frame = m_voice_source ? m_voice_source() : core::LineVoiceFrame{};
    input.reveal_held = voice_frame.replay;
    bool catching_up = false;
    // A paused frame has no time to spend. Voice can run on and the text catches up later.
    if (view && !voice_frame.replay && input.delta_seconds > 0.0f &&
        !view->effective_gameplay_pause.paused)
        input.voice = follow_voice(*view, document, std::move(voice_frame.position));
    if (input.voice) {
        const double elapsed_ms = m_voice_follow->position.time_ms - m_voice_follow->followed_ms;
        catching_up = !m_playback_config.instant_reveal &&
                      (m_voice_follow->behind_stop ||
                       elapsed_ms > static_cast<double>(input.delta_seconds) * 1000.0 +
                                        voice_time_tolerance_ms);
    }
    m_playback = update_active_text_playback(m_playback, input, m_playback_config);
    // A fade still belongs to the body the presenter is removing.
    if (m_playback.phase != ActiveTextPlaybackPhase::Disappearing)
        m_line_wait = dialogue ? dialogue->line_wait : std::nullopt;
    if (input.voice) {
        m_voice_follow->behind_stop = m_playback.locked || m_playback.inline_wait ||
                                      (m_playback.pacing_complete && input.page_break);
        if (!m_voice_follow->behind_stop)
            m_voice_follow->followed_ms = m_voice_follow->position.time_ms;
    }
    if (m_playback.page_timer_expired && m_page_index + 1u < m_page_count) {
        ++m_page_index;
        m_playback = update_active_text_playback(
            {}, playback_input(*view, m_page_index, 0.0f, m_shader_materials, m_playback_config),
            m_playback_config);
        m_blip_state.reset(0, 0, 0);
        m_time_seconds = 0.0;
        m_timed_page_expired_this_tick = true;
    } else if (m_playback.instance_id != previous_instance) {
        m_time_seconds = 0.0;
    } else if (input.delta_seconds > 0.0f) {
        m_time_seconds += static_cast<double>(input.delta_seconds);
    }
    if (view) {
        if (const auto blip_config = resolve_line_speech_blip(view, m_assets, project)) {
            const auto page = active_text_document_page(document, m_page_index);
            if (m_playback.instance_id != previous_instance ||
                m_playback.instance_id != m_blip_state.instance_id) {
                const auto total = page_grapheme_count(page);
                const auto restored = static_cast<std::size_t>(std::clamp(
                    std::round(static_cast<double>(initial_progress) * static_cast<double>(total)),
                    0.0, static_cast<double>(total)));
                m_blip_state.reset(m_playback.instance_id, restored, blip_config->min_interval_ms);
            }
            const bool gameplay_paused = view->effective_gameplay_pause.paused;
            const auto* line = speech_line(view);
            const bool voice_active = m_speech_blip_host.line_voice_active &&
                                      m_speech_blip_host.line_voice_active(
                                          line ? line->speaker : std::nullopt, speech_owner(view));
            const ActiveTextBlipInput blip_input{
                .config = &*blip_config,
                .page = &page,
                .delta_seconds = input.delta_seconds,
                .player_blip_volume = m_speech_blip_volume,
                .sfx_volume = m_sfx_volume,
                .gameplay_paused = gameplay_paused,
                .semantic_skip = semantic_skip,
                .instant_reveal = m_playback_config.instant_reveal,
                .click_reveal = false,
                .line_voice_active = voice_active,
            };
            if (const auto request =
                    step_active_text_speech_blip(m_blip_state, m_playback, blip_input)) {
                if (m_speech_blip_host.play_blip)
                    (void)m_speech_blip_host.play_blip(request->asset, request->gain,
                                                       request->pitch);
            }
        }
    }
    if (view) {
        const double previous_progress = m_overall_reveal_progress;
        m_overall_reveal_progress =
            active_text_overall_progress(document, m_page_index, m_playback.reveal_progress);
        if (catching_up && m_overall_reveal_progress > previous_progress)
            m_voice_catch_up_progress = m_overall_reveal_progress;
    }
    if (input.reveal_held)
        return std::nullopt;
    // The mark stays until the session accepts it, because a waiting cue drops proposals.
    const bool missed_cues = dialogue && dialogue->reveal_progress < m_voice_catch_up_progress;
    if (auto reveal = dialogue_reveal_input(view, m_page_index, m_playback.reveal_progress,
                                            semantic_skip || missed_cues,
                                            missed_cues && !semantic_skip, m_shader_materials))
        return reveal;
    // Cues at the very start run before the first grapheme shows, so a Voice there can pace it.
    if (dialogue && dialogue->segment && dialogue->line && !m_line_start_sent &&
        dialogue->reveal_progress == 0.0 && dialogue->reveal_page == 0 &&
        input.delta_seconds > 0.0f && !view->effective_gameplay_pause.paused) {
        m_line_start_sent = true;
        return core::RuntimeInputMessage{core::AdvanceDialogueRevealInput{
            dialogue->frame, dialogue->dialogue, *dialogue->segment, 0.0, false, m_page_index}};
    }
    if (view && view->can_continue && !view->effective_gameplay_pause.paused &&
        m_playback.pacing_complete && m_playback.no_wait && !m_no_wait_emitted &&
        m_page_index + 1u == m_page_count) {
        m_no_wait_emitted = true;
        return semantic_skip ? core::RuntimeInputMessage{core::FastForwardInput{}}
                             : core::RuntimeInputMessage{core::ContinueInput{}};
    }
    return std::nullopt;
}

void ActiveTextPresenter::append_speech_signal(core::SpeechSignalFrame& frame,
                                               const core::TypedRuntimeUIViewState* view,
                                               bool gameplay_paused)
{
    const auto resets = std::exchange(m_speech_resets, {});
    if (resets.any.hard_reset)
        frame.reset_speaker({});
    for (const auto& [speaker, signal] : resets.speakers)
        if (signal.hard_reset)
            frame.reset_speaker(speaker);
    const auto* line = speech_line(view);
    // The UI can publish a new line during its own frame, after playback was
    // sampled. Do not attribute the previous line's activity to that line.
    if (!line || !m_speech_has_line || active_text_content_key(*view) != m_content_key ||
        line->speaker != m_speech_speaker) {
        if (m_speech_has_line) {
            frame.reset_speaker(m_speech_speaker);
            if (line)
                frame.reset_speaker(line->speaker);
        }
        return;
    }
    frame.include_text(line->speaker,
                       active_text_speech_activity(
                           m_playback, gameplay_paused || view->effective_gameplay_pause.paused));
}

void ActiveTextPresenter::refresh_layout(const core::TypedRuntimeUIViewState* view,
                                         const std::optional<ActiveTextPresenterSurface>& surface,
                                         const core::CompiledProject* project,
                                         std::string_view locale)
{
    if (!surface) {
        m_icon_leases.clear();
        m_layout = {};
        return;
    }

    const auto document =
        view ? active_text_document(*view, m_shader_materials) : core::RichTextDocument{};
    ensure_font_requests_current(document);
    m_page_count = active_text_page_count(document);
    m_page_index = std::min(m_page_index, m_page_count - 1u);

    ActiveTextLayoutOptions options;
    // Shape the full page even before the first icon is revealed. Retain its published
    // texture across unrelated changes to the mandatory asset set.
    std::map<core::AssetId, Vec2> dimensions;
    decltype(m_icon_leases) next_leases;
    options.icon_dimensions = [&](const core::AssetId& id) {
        auto [it, inserted] = dimensions.try_emplace(id);
        if (!inserted)
            return it->second;
        const auto source = resolve_text_icon(project, locale, id);
        if (!source)
            return Vec2{};
        it->second = source->dimensions;
        if (m_assets) {
            const auto key = assets::make_texture_cache_key(source->request, m_asset_generation);
            const auto held = m_icon_leases.find(id);
            if (held != m_icon_leases.end() && held->second.cache_key() == key)
                next_leases.insert(m_icon_leases.extract(held));
            else if (const auto* lease = m_assets->leased_texture_on_owner(source->request))
                next_leases.emplace(id, *lease);
        }
        return it->second;
    };
    options.bounds = surface->bounds;
    options.default_font_alias =
        m_assets ? m_assets->default_font_alias() : std::string(kSystemFontAlias);
    if (m_assets)
        options.fallback_font_aliases = m_assets->font_fallback_aliases();
    options.default_text_size = kActiveTextBaseSize * surface->text_scale_factor;
    options.language = surface->language;
    options.default_color = surface->text_color;
    options.line_spacing = 1.35f;
    if (m_assets) {
        const auto& config = m_assets->font_config();
        for (const auto& run : document.runs) {
            if (!options.named_styles.contains(run.style.style_id))
                if (const auto* style = config.named_style(run.style.style_id))
                    options.named_styles.emplace(
                        run.style.style_id,
                        project_span_style(*style, config.active_text_texture_sources(),
                                           surface->text_scale_factor));
        }
        if (const auto found = config.locale_styles.find(config.active_locale);
            found != config.locale_styles.end()) {
            const auto style = project_span_style(
                found->second, config.active_text_texture_sources(), surface->text_scale_factor);
            options.default_text_size = style.size;
            options.line_spacing = style.line_spacing;
            options.letter_spacing = style.letter_spacing;
            options.open_type_features = style.open_type_features;
            options.default_color = style.color;
            options.text_style = style.text_style;
            options.material_id = style.material_id;
            options.material_overrides = style.material_overrides;
            options.material_texture_overrides = style.material_texture_overrides;
        }
    }
    options.reveal_progress = m_playback.reveal_progress;
    options.source_range_reveal = true;
    options.alpha = m_playback.alpha;
    options.page_index = m_page_index;
    options.time_seconds = m_time_seconds;

    if (m_shape_text && poll_font_requests()) {
        m_layout = build_active_text_layout(
            document, options,
            [this, raster_scale = surface->font_raster_scale](const StyledText& text) {
                return m_shape_text(text, raster_scale);
            });
    } else {
        m_layout = build_active_text_layout(document, options);
    }
    m_icon_leases = std::move(next_leases);
    for (const auto& [id, lease] : m_icon_leases)
        lease.mark_used_on_owner();
    for (auto& glyph : m_layout.glyphs) {
        if (!glyph.icon)
            continue;
        const auto& id = glyph.icon->asset_id;
        if (const auto lease = m_icon_leases.find(id); lease != m_icon_leases.end()) {
            glyph.icon->texture.handle = lease->second->handle;
            glyph.icon->sampler = lease->second->sampler;
        } else if (m_reported_icons.size() < 256 && m_reported_icons.insert(id).second) {
            m_diagnostics.push_back(
                {.code = "ui.active_text_icon_unavailable",
                 .message = "No resident texture for inline icon '" + id.text() + "'.",
                 .severity = core::ErrorSeverity::Warning});
        }
    }
    m_layout.awaiting_continue = (view && view->can_continue) || m_layout.awaiting_continue;
    m_page_count = m_layout.page_count;
    m_page_index = m_layout.page_index;
    m_layout.prompt.visible = m_playback.prompt_visible;
    m_layout.prompt.alpha = m_playback.prompt_alpha * m_playback.alpha;
    m_layout.prompt.page_break = m_playback.page_break;
    if (m_layout.prompt.visible) {
        constexpr float prompt_size = 10.0f;
        m_layout.prompt.bounds = {
            options.bounds.x + std::max(options.bounds.width - prompt_size, 0.0f),
            options.bounds.y + std::max(options.bounds.height - prompt_size, 0.0f), prompt_size,
            prompt_size};
    }
}

bool ActiveTextPresenter::has_font_lease() const noexcept
{
    if (m_assets == nullptr)
        return false;
    const auto& default_alias = m_assets->default_font_alias();
    const auto found = std::find_if(m_fonts.begin(), m_fonts.end(), [&](const auto& binding) {
        return binding.alias == default_alias;
    });
    return found != m_fonts.end() && found->lease.has_value();
}

ActiveTextPresenterActivation
ActiveTextPresenter::activate(const core::TypedRuntimeUIViewState* view, float x, float y)
{
    ActiveTextPresenterActivation activation;
    activation.consumed = true;
    // A click in the expiry update belongs to the page that just completed.
    if (m_timed_page_expired_this_tick || m_timed_page_click_pending)
        return activation;
    if (m_playback.locked || (view && view->effective_gameplay_pause.paused))
        return activation;
    if (const auto object_id = m_layout.object_at({x, y})) {
        auto interactable = core::InteractableInstanceId::create(*object_id);
        if (!interactable) {
            core::append_diagnostics(m_diagnostics, std::move(interactable).error());
            return activation;
        }
        if (!view || !interactable_available(*view, *interactable.value_if())) {
            m_diagnostics.push_back(core::Diagnostic{
                .code = "runtime_ui.invalid_active_text_interactable",
                .message = "ActiveText interactable is stale, unknown, hidden, or disabled"});
            return activation;
        }
        activation.input = core::RuntimeInputMessage{core::SelectInteractionSubjectsInput{
            {core::compiled::InteractableInteractionSubject{*interactable.value_if()}}}};
        return activation;
    }

    return activate_continue(view);
}

ActiveTextPresenterActivation
ActiveTextPresenter::activate_continue(const core::TypedRuntimeUIViewState* view)
{
    ActiveTextPresenterActivation activation;
    if (!view || active_text_content_key(*view).empty())
        return activation;
    const auto document = active_text_document(*view, m_shader_materials);
    if (document.plain_text.empty() && document.page_breaks.empty() &&
        std::none_of(document.runs.begin(), document.runs.end(),
                     [](const auto& run) { return run.beat != core::RichTextBeat::None; }))
        return activation;
    activation.consumed = true;
    if (m_timed_page_expired_this_tick || m_timed_page_click_pending || m_playback.locked ||
        view->effective_gameplay_pause.paused || active_text_content_key(*view) != m_content_key)
        return activation;
    if (m_playback.can_skip_reveal || m_playback.inline_wait) {
        auto input =
            playback_input(*view, m_page_index, 0.0f, m_shader_materials, m_playback_config);
        input.click = true;
        m_playback = update_active_text_playback(m_playback, input, m_playback_config);
        // Permanently discard blips skipped by click-to-reveal-rest.
        if (m_blip_state.instance_id == m_playback.instance_id) {
            const auto page = active_text_document_page(document, m_page_index);
            const auto total = page_grapheme_count(page);
            float scaled = m_playback.reveal_progress * static_cast<float>(total);
            if (std::abs(scaled - std::round(scaled)) < 1e-5f)
                scaled = std::round(scaled);
            m_blip_state.last_grapheme_count =
                std::min<std::size_t>(static_cast<std::size_t>(std::max(scaled, 0.0f)), total);
        }
        if (view)
            m_overall_reveal_progress =
                active_text_overall_progress(active_text_document(*view, m_shader_materials),
                                             m_page_index, m_playback.reveal_progress);
        activation.local_state_changed = true;
        activation.input = dialogue_reveal_input(view, m_page_index, m_playback.reveal_progress,
                                                 true, true, m_shader_materials);
        return activation;
    }
    if (m_playback.can_continue) {
        if (m_page_index + 1u < m_page_count) {
            if (view) {
                const auto input = playback_input(*view, m_page_index, 0.0f, m_shader_materials,
                                                  m_playback_config);
                m_timed_page_click_pending = input.page_delay_seconds > 0.0f;
            }
            ++m_page_index;
            m_playback = {};
            m_blip_state.reset(0, 0, 0);
            m_playback.reveal_progress = 0.0f;
            if (view)
                m_overall_reveal_progress = active_text_overall_progress(
                    active_text_document(*view, m_shader_materials), m_page_index, 0.0f);
            m_time_seconds = 0.0;
            activation.local_state_changed = true;
            activation.input =
                dialogue_reveal_input(view, m_page_index, 0.0f, false, false, m_shader_materials);
        } else if (!m_no_wait_emitted) {
            activation.input = core::RuntimeInputMessage{core::ContinueInput{}};
            if (m_playback.no_wait)
                m_no_wait_emitted = true;
        }
        return activation;
    }
    if (view->can_continue && m_playback.pacing_complete && !m_no_wait_emitted)
        activation.input = core::RuntimeInputMessage{core::ContinueInput{}};
    return activation;
}

core::ActiveTextPresentationPhase ActiveTextPresenter::presentation_phase() const noexcept
{
    // At a locked Dialogue beat the semantic cursor is reconstructible; the
    // remaining timer is deliberately disposable. Keep other reveal/fade
    // barriers and all independently causal operations intact.
    if (m_dialogue_cursor_owned && m_playback.locked)
        return core::ActiveTextPresentationPhase::Stable;
    if (m_playback.phase == ActiveTextPlaybackPhase::Appearing ||
        m_playback.phase == ActiveTextPlaybackPhase::Revealing) {
        return core::ActiveTextPresentationPhase::Reveal;
    }
    if (m_playback.phase == ActiveTextPlaybackPhase::Disappearing)
        return core::ActiveTextPresentationPhase::Fade;
    return core::ActiveTextPresentationPhase::Stable;
}

} // namespace noveltea::ui::rmlui
