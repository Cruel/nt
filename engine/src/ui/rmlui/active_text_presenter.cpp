#include "ui/rmlui/active_text_presenter.hpp"

#include "noveltea/assets/asset_manager.hpp"
#include "text/text_breaks.hpp"
#include "ui/rmlui/rmlui_custom_components.hpp"

#include <algorithm>
#include <type_traits>
#include <utility>
#include <variant>

namespace noveltea::ui::rmlui {
namespace {

constexpr float kActiveTextBaseSize = 17.0f;

Color typography_color(const core::compiled::MaterialColorValue& color)
{
    return {static_cast<float>(color.r), static_cast<float>(color.g), static_cast<float>(color.b),
            static_cast<float>(color.a)};
}

core::RichTextMaterialValue
typography_parameter(const core::compiled::MaterialParameterValue& value)
{
    return std::visit(
        [](const auto& item) -> core::RichTextMaterialValue {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, core::compiled::MaterialColorValue>)
                return core::RichTextMaterialColor{
                    static_cast<float>(item.r), static_cast<float>(item.g),
                    static_cast<float>(item.b), static_cast<float>(item.a)};
            else if constexpr (std::is_same_v<T, double>)
                return static_cast<float>(item);
            else if constexpr (std::is_same_v<T, std::int64_t>)
                return static_cast<int>(item);
            else if constexpr (std::is_same_v<T, bool>)
                return item;
            else {
                std::array<float, std::tuple_size_v<T>> result{};
                std::transform(item.begin(), item.end(), result.begin(),
                               [](double component) { return static_cast<float>(component); });
                return result;
            }
        },
        value);
}

core::RichTextDocument active_text_document(const core::TypedRuntimeUIViewState& state,
                                            const ShaderMaterialProject* shader_materials)
{
    return make_active_text_snapshot(state, shader_materials).rich_text;
}

std::string active_text_content_key(const core::TypedRuntimeUIViewState& state)
{
    if (state.dialogue && state.dialogue->line && state.dialogue->segment)
        return state.mode + ":dialogue:" + std::to_string(state.dialogue->frame.number()) + ":" +
               state.dialogue->segment->text();
    if (state.scene && state.scene->text && state.scene->text_step)
        return state.mode + ":scene:" + state.scene->scene.text() + ":" +
               state.scene->text_step->text();
    if (state.room)
        return state.mode + ":room:" + state.room->room.text() + ":" +
               std::to_string(state.room->visits);
    return {};
}

ActiveTextPlaybackInput playback_input(const core::TypedRuntimeUIViewState& state,
                                       std::size_t page_index, float delta_seconds,
                                       const ShaderMaterialProject* shader_materials)
{
    const auto document = active_text_document(state, shader_materials);
    const auto page = active_text_document_page(document, page_index);
    return ActiveTextPlaybackInput{.body_key = active_text_content_key(state),
                                   .glyph_count = text::utf8_grapheme_count(page.plain_text),
                                   .delta_seconds = delta_seconds,
                                   .awaiting_continue = state.can_continue,
                                   .page_break = page_index + 1u < active_text_page_count(document),
                                   .page_delay_seconds =
                                       page.page_breaks.empty()
                                           ? 0.0f
                                           : static_cast<float>(page.page_breaks.front().delay_ms) /
                                                 1000.0f};
}

std::uint64_t utf8_codepoint_count(std::string_view value) noexcept
{
    std::uint64_t count = 0;
    for (const unsigned char byte : value)
        if ((byte & 0xc0u) != 0x80u)
            ++count;
    return count;
}

double active_text_overall_progress(const core::RichTextDocument& document, std::size_t page_index,
                                    float page_progress)
{
    const auto page_count = active_text_page_count(document);
    page_index = std::min(page_index, page_count - 1u);
    std::uint64_t revealed = 0;
    std::uint64_t total = 0;
    for (std::size_t page = 0; page < page_count; ++page) {
        const auto page_text = active_text_document_page(document, page).plain_text;
        const auto page_length = utf8_codepoint_count(page_text);
        total += page_length;
        if (page < page_index)
            revealed += page_length;
    }
    ActiveTextLayoutOptions options;
    options.page_index = page_index;
    options.reveal_progress = page_progress;
    revealed += utf8_codepoint_count(active_text_visible_text(document, options));
    return total == 0
               ? 1.0
               : std::clamp(static_cast<double>(revealed) / static_cast<double>(total), 0.0, 1.0);
}

void remap_active_text_progress(const core::RichTextDocument& document, double overall_progress,
                                std::size_t& page_index, float& page_progress)
{
    const auto page_count = active_text_page_count(document);
    std::uint64_t total = 0;
    for (std::size_t page = 0; page < page_count; ++page)
        total += utf8_codepoint_count(active_text_document_page(document, page).plain_text);
    const double target = std::clamp(overall_progress, 0.0, 1.0) * static_cast<double>(total);
    std::uint64_t prefix = 0;
    page_index = 0;
    for (std::size_t page = 0; page < page_count; ++page) {
        const auto length =
            utf8_codepoint_count(active_text_document_page(document, page).plain_text);
        if (page + 1u == page_count || target <= static_cast<double>(prefix + length)) {
            page_index = page;
            page_progress =
                length == 0 ? 1.0f
                            : static_cast<float>(std::clamp((target - static_cast<double>(prefix)) /
                                                                static_cast<double>(length),
                                                            0.0, 1.0));
            return;
        }
        prefix += length;
    }
}

std::optional<core::RuntimeInputMessage>
dialogue_reveal_input(const core::TypedRuntimeUIViewState* view, std::size_t page_index,
                      float reveal_progress, bool skipping,
                      const ShaderMaterialProject* shader_materials)
{
    if (view == nullptr || !view->dialogue || !view->dialogue->line || !view->dialogue->segment)
        return std::nullopt;
    const auto document = active_text_document(*view, shader_materials);
    const double progress = active_text_overall_progress(document, page_index, reveal_progress);
    if (progress <= view->dialogue->reveal_progress)
        return std::nullopt;
    return core::RuntimeInputMessage{
        core::AdvanceDialogueRevealInput{view->dialogue->frame, view->dialogue->dialogue,
                                         *view->dialogue->segment, progress, skipping}};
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
    if (m_font_generation.value != current_generation) {
        m_fonts.clear();
        m_font_generation.value = current_generation;
    }

    std::vector<std::string> aliases;
    aliases.push_back(m_assets->default_font_alias());
    aliases.insert(aliases.end(), m_assets->font_fallback_aliases().begin(),
                   m_assets->font_fallback_aliases().end());
    aliases.push_back(std::string(kSystemFontAlias));
    for (const auto& run : document.runs) {
        if (!run.style.font_alias.empty())
            aliases.push_back(run.style.font_alias);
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

std::optional<core::RuntimeInputMessage>
ActiveTextPresenter::advance(const core::TypedRuntimeUIViewState* view, float delta_seconds)
{
    const std::string content_key = view ? active_text_content_key(*view) : std::string{};
    const auto document =
        view ? active_text_document(*view, m_shader_materials) : core::RichTextDocument{};
    const std::string realization_key =
        (view ? view->locale.active_locale : std::string{}) + "\x1f" + document.source;
    const bool same_occurrence = !content_key.empty() && content_key == m_content_key;
    const bool realization_changed =
        view && same_occurrence && realization_key != m_realization_key;
    const double preserved_progress =
        realization_changed
            ? (view->dialogue ? std::clamp(view->dialogue->reveal_progress, 0.0, 1.0)
                              : m_overall_reveal_progress)
            : 0.0;
    if (!content_key.empty() && content_key != m_content_key) {
        m_page_index = 0;
        m_overall_reveal_progress = 0.0;
        m_timed_page_click_pending = false;
    } else if (realization_changed) {
        remap_active_text_progress(document, preserved_progress, m_page_index,
                                   m_playback.reveal_progress);
        m_playback.page_delay_elapsed_seconds = 0.0f;
        m_playback.page_timer_expired = false;
        m_timed_page_click_pending = false;
    }
    m_content_key = content_key;
    m_realization_key = realization_key;
    m_page_count = active_text_page_count(document);
    m_timed_page_expired_this_tick = false;

    const auto previous_instance = m_playback.instance_id;
    ActiveTextPlaybackInput input;
    if (view)
        input = playback_input(*view, m_page_index, delta_seconds, m_shader_materials);
    else
        input.delta_seconds = delta_seconds;
    if (std::exchange(m_timed_page_click_pending, false))
        input.delta_seconds = 0.0f;
    m_playback = update_active_text_playback(m_playback, input, m_playback_config);
    if (realization_changed && previous_instance == 0)
        remap_active_text_progress(document, preserved_progress, m_page_index,
                                   m_playback.reveal_progress);
    if (m_playback.page_timer_expired && m_page_index + 1u < m_page_count) {
        ++m_page_index;
        m_playback = update_active_text_playback(
            {}, playback_input(*view, m_page_index, 0.0f, m_shader_materials), m_playback_config);
        m_time_seconds = 0.0;
        m_timed_page_expired_this_tick = true;
    } else if (m_playback.instance_id != previous_instance) {
        m_time_seconds = 0.0;
    } else if (input.delta_seconds > 0.0f) {
        m_time_seconds += static_cast<double>(input.delta_seconds);
    }
    if (view)
        m_overall_reveal_progress =
            active_text_overall_progress(document, m_page_index, m_playback.reveal_progress);
    return dialogue_reveal_input(view, m_page_index, m_playback.reveal_progress, false,
                                 m_shader_materials);
}

void ActiveTextPresenter::refresh_layout(const core::TypedRuntimeUIViewState* view,
                                         const std::optional<ActiveTextPresenterSurface>& surface)
{
    if (!surface) {
        m_layout = {};
        return;
    }

    const auto document =
        view ? active_text_document(*view, m_shader_materials) : core::RichTextDocument{};
    ensure_font_requests_current(document);
    m_page_count = active_text_page_count(document);
    m_page_index = std::min(m_page_index, m_page_count - 1u);

    ActiveTextLayoutOptions options;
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
        if (const auto found = config.locale_styles.find(config.active_locale);
            found != config.locale_styles.end()) {
            const auto& style = found->second;
            options.default_text_size = static_cast<float>(style.size) * surface->text_scale_factor;
            options.line_spacing = static_cast<float>(style.line_height);
            options.letter_spacing =
                static_cast<float>(style.letter_spacing) * surface->text_scale_factor;
            for (const auto& [tag, value] : style.open_type_features)
                options.open_type_features.push_back({tag, value});
            options.default_color = {
                static_cast<float>(style.color.r), static_cast<float>(style.color.g),
                static_cast<float>(style.color.b), static_cast<float>(style.color.a)};
            if (style.outline) {
                options.text_style.outline = typography_color(style.outline->color);
                options.text_style.outline_size = static_cast<float>(style.outline->size);
            }
            if (style.shadow) {
                options.text_style.shadow = typography_color(style.shadow->color);
                options.text_style.shadow_offset = {static_cast<float>(style.shadow->offset.x),
                                                    static_cast<float>(style.shadow->offset.y)};
                options.text_style.shadow_softness = static_cast<float>(style.shadow->softness);
            }
            if (style.glow) {
                options.text_style.glow = typography_color(style.glow->color);
                options.text_style.glow_radius = static_cast<float>(style.glow->radius);
                options.text_style.glow_intensity = static_cast<float>(style.glow->intensity);
            }
            if (style.material) {
                options.material_id = style.material->material.text();
                for (const auto& parameter : style.material->parameters)
                    if (const auto* literal =
                            std::get_if<core::compiled::MaterialApplicationLiteralSource>(
                                &parameter.source))
                        options.material_overrides.push_back(
                            {parameter.name, typography_parameter(literal->value)});
            }
        }
    }
    options.reveal_progress = m_playback.reveal_progress;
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

    if (m_playback.can_skip_reveal) {
        m_playback = skip_active_text_reveal(m_playback);
        if (view)
            m_overall_reveal_progress =
                active_text_overall_progress(active_text_document(*view, m_shader_materials),
                                             m_page_index, m_playback.reveal_progress);
        activation.local_state_changed = true;
        activation.input = dialogue_reveal_input(view, m_page_index, m_playback.reveal_progress,
                                                 true, m_shader_materials);
        return activation;
    }
    if (m_playback.can_continue) {
        if (m_page_index + 1u < m_page_count) {
            if (view) {
                const auto input = playback_input(*view, m_page_index, 0.0f, m_shader_materials);
                m_timed_page_click_pending = input.page_delay_seconds > 0.0f;
            }
            ++m_page_index;
            m_playback = {};
            m_playback.reveal_progress = 0.0f;
            if (view)
                m_overall_reveal_progress = active_text_overall_progress(
                    active_text_document(*view, m_shader_materials), m_page_index, 0.0f);
            m_time_seconds = 0.0;
            activation.local_state_changed = true;
        } else {
            activation.input = core::RuntimeInputMessage{core::ContinueInput{}};
        }
        return activation;
    }
    if (view && view->can_continue)
        activation.input = core::RuntimeInputMessage{core::ContinueInput{}};
    return activation;
}

core::ActiveTextPresentationPhase ActiveTextPresenter::presentation_phase() const noexcept
{
    if (m_playback.phase == ActiveTextPlaybackPhase::Appearing ||
        m_playback.phase == ActiveTextPlaybackPhase::Revealing) {
        return core::ActiveTextPresentationPhase::Reveal;
    }
    if (m_playback.phase == ActiveTextPlaybackPhase::Disappearing)
        return core::ActiveTextPresentationPhase::Fade;
    return core::ActiveTextPresentationPhase::Stable;
}

} // namespace noveltea::ui::rmlui
