#include "ui/text_icon_fixture.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "noveltea/jobs/inline_job_executor.hpp"
#include "noveltea/text/text_asset_loader.hpp"
#include "text/text_engine.hpp"
#include "ui/rmlui/active_text_presenter.hpp"

#include <cmath>
#include <bit>
#include <limits>
#include <memory>
#include <variant>

namespace {

noveltea::core::TypedRuntimeUIViewState make_room_view(std::string description,
                                                       bool can_continue = false)
{
    const auto room = noveltea::core::RoomId::create("room");
    REQUIRE(room);
    noveltea::core::TypedRuntimeUIViewState view;
    view.mode = "room";
    view.room =
        noveltea::core::RoomView{.room = *room.value_if(),
                                 .description = std::move(description),
                                 .description_markup = noveltea::core::TextMarkup::ActiveText};
    view.can_continue = can_continue;
    return view;
}

noveltea::ui::rmlui::ActiveTextPresenterSurface surface(float text_scale = 1.0f,
                                                        float font_raster_scale = 1.0f)
{
    return {.bounds = {10.0f, 20.0f, 400.0f, 100.0f},
            .text_scale_factor = text_scale,
            .font_raster_scale = font_raster_scale};
}

noveltea::assets::ResidencyBudget font_test_budget()
{
    constexpr std::uint64_t budget = 16u * 1024u * 1024u;
    return {.source_bytes = budget,
            .prepared_cpu_bytes = budget,
            .gpu_bytes = budget,
            .audio_bytes = budget,
            .temporary_bytes = budget,
            .warm_prepared_cpu_bytes = budget,
            .warm_gpu_bytes = budget,
            .warm_audio_bytes = budget};
}

} // namespace

TEST_CASE("ActiveTextPresenter completion phase is independent of arbitrary RmlUi state")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("Presented text");

    (void)presenter.advance(&view, 0.0f);
    CHECK(presenter.presentation_phase() == noveltea::core::ActiveTextPresentationPhase::Reveal);

    presenter.refresh_layout(&view, std::nullopt);
    CHECK(presenter.render_snapshot().glyphs.empty());
    CHECK(presenter.presentation_phase() == noveltea::core::ActiveTextPresentationPhase::Reveal);

    (void)presenter.advance(&view, 2.0f);
    CHECK(presenter.presentation_phase() == noveltea::core::ActiveTextPresentationPhase::Stable);

    (void)presenter.advance(nullptr, 0.01f);
    CHECK(presenter.presentation_phase() == noveltea::core::ActiveTextPresentationPhase::Fade);
}

TEST_CASE("Live ActiveText attributes speech, honors pacing and clears replaced lines",
          "[speech-signal]")
{
    using namespace noveltea;
    core::Diagnostics diagnostics;
    ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    const auto hero = core::CharacterId::create("hero").value();
    const auto other = core::CharacterId::create("other").value();
    core::TypedRuntimeUIViewState view;
    view.mode = "dialogue";
    view.dialogue = core::DialogueView{
        .frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = core::DialogueId::create("dialogue").value(),
        .segment = core::DialogueSegmentId::create("line").value(),
        .line = core::PresentedTextState{.speaker = hero,
                                         .text = "ABCDEFGHIJKLMNOPQRSTUVWXYZ",
                                         .markup = core::TextMarkup::ActiveText}};
    view.can_continue = true;
    const auto sample = [&](bool paused = false) {
        core::SpeechSignalFrame frame;
        presenter.append_speech_signal(frame, &view, paused);
        return frame;
    };
    (void)presenter.advance(&view, .05F);
    CHECK(sample().sample(hero).text_activity == 0); // Appearing, not Revealing.
    (void)presenter.advance(&view, .15F);
    auto frame = sample();
    CHECK(frame.sample(hero).text_activity > 0);
    CHECK(frame.sample(other).text_activity == 0);
    CHECK(frame.sample().text_activity == frame.sample(hero).text_activity);
    CHECK(sample(true).sample(hero).text_activity == 0);
    // The semantic publication can change after the UI's last pacing tick.
    view.dialogue->segment = core::DialogueSegmentId::create("next").value();
    view.dialogue->line->speaker = other;
    frame = sample();
    CHECK(frame.sample(hero).hard_reset);
    CHECK(frame.sample(other).hard_reset);
    CHECK(frame.sample().text_activity == 0);
    (void)presenter.advance(&view, .05F);
    frame = sample();
    CHECK(frame.sample(hero).hard_reset);
    CHECK(frame.sample(other).hard_reset);
    (void)presenter.advance(&view, .15F);
    CHECK(sample().sample(other).text_activity > 0);
    presenter.set_reveal_speed(core::InstantTextReveal{});
    (void)presenter.advance(&view, 0);
    CHECK(sample().sample(other).text_activity == 0);
    presenter.reset_playback();
    frame = sample();
    CHECK(frame.sample(other).hard_reset);
    CHECK_FALSE(sample().sample(other).hard_reset);
}

TEST_CASE("ActiveTextPresenter occurrence shader time freezes with the gameplay clock")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("Clock sample");
    (void)presenter.advance(&view, 0.0f);
    (void)presenter.advance(&view, 0.5f);
    presenter.refresh_layout(&view, surface());
    const auto sample = presenter.render_snapshot().time_seconds;
    CHECK(sample == Catch::Approx(0.5));
    // RuntimeUI passes gameplay_delta == 0 while Gameplay is paused.
    (void)presenter.advance(&view, 0.0f);
    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().time_seconds == sample);
    (void)presenter.advance(&view, 0.25f);
    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().time_seconds == Catch::Approx(0.75));
}

TEST_CASE("ActiveTextPresenter applies a live profile reveal-speed change without restarting")
{
    using namespace noveltea;
    core::Diagnostics diagnostics;
    ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    presenter.set_reveal_speed(2.0);
    (void)presenter.advance(&view, 0.125f);
    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().visible_text == "ABCDEFGH");
    presenter.set_reveal_speed(0.5);
    (void)presenter.advance(&view, 0.125f);
    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().visible_text == "ABCDEFGHIJ");
    presenter.set_reveal_speed(core::InstantTextReveal{});
    (void)presenter.advance(&view, 0.0f);
    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().visible_text == "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
}

TEST_CASE("ActiveTextPresenter returns typed activation without dispatching it")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("Continue", true);

    (void)presenter.advance(&view, 2.0f);
    presenter.refresh_layout(&view, surface());
    const auto activation = presenter.activate(&view, 0.0f, 0.0f);

    CHECK(activation.consumed);
    CHECK_FALSE(activation.local_state_changed);
    REQUIRE(activation.input);
    CHECK(std::holds_alternative<noveltea::core::ContinueInput>(*activation.input));
}

TEST_CASE("ActiveTextPresenter owns local page playback but not desired gameplay state")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("First[page]Second");

    (void)presenter.advance(&view, 2.0f);
    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().visible_text == "First");

    const auto next_page = presenter.activate(&view, 0.0f, 0.0f);
    CHECK(next_page.consumed);
    CHECK(next_page.local_state_changed);
    CHECK_FALSE(next_page.input);

    (void)presenter.advance(&view, 2.0f);
    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().visible_text == "Second");

    auto replacement = make_room_view("Replacement first[page]Replacement second");
    (void)presenter.advance(&replacement, 2.0f);
    presenter.refresh_layout(&replacement, surface());
    CHECK(presenter.render_snapshot().visible_text == "Replacement second");
}

TEST_CASE("ActiveTextPresenter remaps page-local reveal from normalized progress after realization "
          "changes")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("AAAA[page]BBBB");

    (void)presenter.advance(&view, 2.0f);
    presenter.refresh_layout(&view, surface());
    REQUIRE(presenter.activate(&view, 0.0f, 0.0f).local_state_changed);

    auto replacement = make_room_view("AA[page]BBBBBB");
    (void)presenter.advance(&replacement, 0.0f);
    presenter.refresh_layout(&replacement, surface());
    CHECK(presenter.render_snapshot().visible_text == "BB");
}

TEST_CASE("ActiveTextPresenter consumes a timed page advance exactly once")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("First[page 1s]Second[page]Third");

    (void)presenter.advance(&view, 0.25f);
    presenter.refresh_layout(&view, surface());
    REQUIRE(presenter.render_snapshot().visible_text == "First");

    SECTION("Timer expiry alone starts the next page unrevealed")
    {
        (void)presenter.advance(&view, 1.0f);
    }
    SECTION("Click alone starts the next page unrevealed")
    {
        REQUIRE(presenter.activate(&view, 0.0f, 0.0f).local_state_changed);
    }
    SECTION("Click before expiry in the same update")
    {
        REQUIRE(presenter.activate(&view, 0.0f, 0.0f).local_state_changed);
        (void)presenter.advance(&view, 1.0f);
    }
    SECTION("Click after expiry in the same update")
    {
        (void)presenter.advance(&view, 1.0f);
        CHECK_FALSE(presenter.activate(&view, 0.0f, 0.0f).local_state_changed);
    }

    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().page_index == 1u);
    CHECK(presenter.render_snapshot().visible_text.empty());
}

TEST_CASE("ActiveTextPresenter no-wait continues once after a lock and continuation gate")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("A[pause 1s lock][nw]");
    CHECK_FALSE(presenter.advance(&view, 0.5f));
    CHECK_FALSE(presenter.activate(&view, 0, 0).input);
    CHECK_FALSE(presenter.advance(&view, 1.0f));
    view.can_continue = true;
    view.effective_gameplay_pause.paused = true;
    CHECK_FALSE(presenter.advance(&view, 0.0f));
    view.effective_gameplay_pause.paused = false;
    const auto continued = presenter.advance(&view, 0.0f);
    REQUIRE(continued);
    CHECK(std::holds_alternative<noveltea::core::ContinueInput>(*continued));
    CHECK_FALSE(presenter.advance(&view, 0.0f));
}

TEST_CASE("ActiveTextPresenter reconstructs a lock from the committed Dialogue cursor")
{
    using namespace noveltea;
    core::Diagnostics diagnostics;
    core::TypedRuntimeUIViewState view;
    view.mode = "dialogue";
    view.dialogue = core::DialogueView{
        .frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = core::DialogueId::create("dialogue").value(),
        .segment = core::DialogueSegmentId::create("line").value(),
        .reveal_progress = 0.5,
        .line = core::PresentedTextState{.text = "A[pause 1s lock]B[nw]",
                                         .markup = core::TextMarkup::ActiveText}};
    view.can_continue = true;
    ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    CHECK_FALSE(presenter.advance(&view, 0.5f));
    CHECK_FALSE(presenter.activate_continue(&view).input);
    CHECK(presenter.presentation_phase() == core::ActiveTextPresentationPhase::Stable);
    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().visible_text == "A");
    // A fresh presenter restores only the semantic cursor, not elapsed timer state.
    ui::rmlui::ActiveTextPresenter restored(diagnostics);
    CHECK_FALSE(restored.advance(&view, 0.5f));
    CHECK_FALSE(restored.activate_continue(&view).input);
    CHECK(restored.presentation_phase() == core::ActiveTextPresentationPhase::Stable);
    CHECK_FALSE(restored.advance(&view, 0.0f));
    const auto reveal = restored.advance(&view, 0.6f);
    REQUIRE(reveal);
    CHECK(std::holds_alternative<core::AdvanceDialogueRevealInput>(*reveal));
    view.dialogue->reveal_progress = 1.0;
    const auto continued = restored.advance(&view, 0.0f);
    REQUIRE(continued);
    CHECK(std::holds_alternative<core::ContinueInput>(*continued));
    CHECK_FALSE(restored.advance(&view, 0.0f));
    CHECK_FALSE(restored.activate_continue(&view).input);
    // A rollback to the same occurrence re-arms disposable playback.
    view.dialogue->reveal_progress = 0.5;
    CHECK_FALSE(restored.advance(&view, 0.0f));
    CHECK_FALSE(restored.activate_continue(&view).input);
}

TEST_CASE("ActiveTextPresenter restores a locked cursor after combining marks")
{
    using namespace noveltea;
    core::Diagnostics diagnostics;
    core::TypedRuntimeUIViewState view;
    view.mode = "dialogue";
    view.dialogue = core::DialogueView{
        .frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = core::DialogueId::create("dialogue").value(),
        .segment = core::DialogueSegmentId::create("line").value(),
        .reveal_progress = 0.8,
        .line = core::PresentedTextState{.text = "A é[pause 1s lock]B",
                                         .markup = core::TextMarkup::ActiveText}};
    view.can_continue = true;
    ui::rmlui::ActiveTextPresenter restored(diagnostics);
    CHECK_FALSE(restored.advance(&view, 0.1f));
    CHECK_FALSE(restored.activate_continue(&view).input);
    CHECK(restored.presentation_phase() == core::ActiveTextPresentationPhase::Stable);
    restored.refresh_layout(&view, surface());
    CHECK(restored.render_snapshot().visible_text == "A é");
    CHECK_FALSE(restored.advance(&view, 0.5f));
    CHECK(restored.advance(&view, 0.5f));
}

TEST_CASE("ActiveTextPresenter commits and restores the side of a page boundary",
          "[phase5a][playback]")
{
    using namespace noveltea;
    core::Diagnostics diagnostics;
    core::TypedRuntimeUIViewState view;
    view.mode = "dialogue";
    view.can_continue = true;
    view.dialogue = core::DialogueView{
        .frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = core::DialogueId::create("dialogue").value(),
        .segment = core::DialogueSegmentId::create("line").value(),
        .reveal_progress = 0.5,
        .line = core::PresentedTextState{.text = "A[page][pause 1s lock]B",
                                         .markup = core::TextMarkup::ActiveText}};
    ui::rmlui::ActiveTextPresenter first(diagnostics);
    CHECK_FALSE(first.advance(&view, 1.0f));
    first.refresh_layout(&view, surface());
    CHECK(first.render_snapshot().visible_text == "A");
    const auto click = first.activate_continue(&view);
    REQUIRE(click.input);
    const auto* page = std::get_if<core::AdvanceDialogueRevealInput>(&*click.input);
    REQUIRE(page);
    CHECK(page->progress == 0.5);
    CHECK(page->page == 1);
    view.dialogue->reveal_page = 1;
    ui::rmlui::ActiveTextPresenter restored(diagnostics);
    CHECK_FALSE(restored.advance(&view, 0.1f));
    restored.refresh_layout(&view, surface());
    CHECK(restored.render_snapshot().page_index == 1);
    CHECK(restored.render_snapshot().visible_text.empty());
    CHECK_FALSE(restored.activate_continue(&view).input);
    CHECK(restored.presentation_phase() == core::ActiveTextPresentationPhase::Stable);
    SECTION("Skip on an unseen later page honors the remaining lock")
    {
        CHECK_FALSE(restored.advance(&view, 0.4f, true, false));
        restored.refresh_layout(&view, surface());
        CHECK(restored.render_snapshot().visible_text.empty());
        const auto reveal = restored.advance(&view, 0.6f, true, false);
        REQUIRE(reveal);
        const auto* advance = std::get_if<core::AdvanceDialogueRevealInput>(&*reveal);
        REQUIRE(advance);
        CHECK(advance->progress == 1.0);
        CHECK(advance->page == 1);
    }
    SECTION("Skip on a seen later page bypasses the lock")
    {
        const auto reveal = restored.advance(&view, 0.0f, true, true);
        REQUIRE(reveal);
        const auto* advance = std::get_if<core::AdvanceDialogueRevealInput>(&*reveal);
        REQUIRE(advance);
        CHECK(advance->progress == 1.0);
        CHECK(advance->page == 1);
    }
}

TEST_CASE(
    "ActiveTextPresenter reconciles external semantic advances without resetting local pacing")
{
    using namespace noveltea;
    core::Diagnostics diagnostics;
    core::TypedRuntimeUIViewState view;
    view.mode = "dialogue";
    view.can_continue = true;
    view.dialogue = core::DialogueView{
        .frame = std::bit_cast<core::FlowFrameId>(std::uint64_t{1}),
        .dialogue = core::DialogueId::create("dialogue").value(),
        .segment = core::DialogueSegmentId::create("line").value(),
        .reveal_progress = 0.5,
        .line = core::PresentedTextState{.text = "A[page][pause 1s lock]B[nw]",
                                         .markup = core::TextMarkup::ActiveText}};
    ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    CHECK_FALSE(presenter.advance(&view, 0.0f));
    presenter.refresh_layout(&view, surface());
    REQUIRE(presenter.render_snapshot().visible_text == "A");

    // Replay of a committed page advance, with no local click or timer input.
    view.dialogue->reveal_page = 1;
    CHECK_FALSE(presenter.advance(&view, 0.0f));
    presenter.refresh_layout(&view, surface());
    CHECK(presenter.render_snapshot().page_index == 1);
    CHECK(presenter.render_snapshot().visible_text.empty());
    CHECK_FALSE(presenter.activate_continue(&view).input);
    CHECK_FALSE(presenter.advance(&view, 0.6f));
    // An unchanged publication must not restart the active lock.
    const auto reveal = presenter.advance(&view, 0.5f);
    REQUIRE(reveal);
    const auto* advance = std::get_if<core::AdvanceDialogueRevealInput>(&*reveal);
    REQUIRE(advance);
    CHECK(advance->progress == 1.0);
    view.dialogue->reveal_progress = advance->progress;
    const auto continued = presenter.advance(&view, 0.0f);
    REQUIRE(continued);
    CHECK(std::holds_alternative<core::ContinueInput>(*continued));
    CHECK_FALSE(presenter.advance(&view, 0.0f));

    // A fresh external advance within a page must also reconcile the local
    // reveal, even when the presenter has not ticked its disposable clock.
    view.dialogue->line->text = "ABCD";
    view.dialogue->reveal_page = 0;
    view.dialogue->reveal_progress = 0.0;
    ui::rmlui::ActiveTextPresenter within_page(diagnostics);
    (void)within_page.advance(&view, 0.0f);
    view.dialogue->reveal_progress = 0.75;
    CHECK_FALSE(within_page.advance(&view, 0.0f));
    within_page.refresh_layout(&view, surface());
    CHECK(within_page.render_snapshot().visible_text == "ABC");
}

TEST_CASE(
    "ActiveTextPresenter remaps normalized progress when markup changes but plain text does not")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("AAAA[page]BBBB");

    (void)presenter.advance(&view, 2.0f);
    presenter.refresh_layout(&view, surface());
    REQUIRE(presenter.activate(&view, 0.0f, 0.0f).local_state_changed);

    auto replacement = make_room_view("AA[page]AABBBB");
    (void)presenter.advance(&replacement, 0.0f);
    presenter.refresh_layout(&replacement, surface());
    CHECK(presenter.render_snapshot().visible_text == "AA");
}

TEST_CASE("ActiveTextPresenter scales its fixed base size inside the supplied logical box")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("Scaled ActiveText");
    (void)presenter.advance(&view, 2.0f);

    presenter.refresh_layout(&view, surface(1.5f, 3.0f));
    const auto& layout = presenter.render_snapshot();
    REQUIRE_FALSE(layout.glyphs.empty());
    CHECK(layout.bounds.x == Catch::Approx(10.0f));
    CHECK(layout.bounds.y == Catch::Approx(20.0f));
    CHECK(layout.bounds.width == Catch::Approx(400.0f));
    CHECK(layout.bounds.height == Catch::Approx(100.0f));
    CHECK(layout.glyphs.front().font_size == 26u);
    CHECK(layout.glyphs.front().bounds.x >= layout.bounds.x);
    CHECK(layout.glyphs.front().bounds.y >= layout.bounds.y);
    CHECK(layout.glyphs.front().bounds.x + layout.glyphs.front().bounds.width <=
          layout.bounds.x + layout.bounds.width);
    CHECK(layout.glyphs.front().bounds.y + layout.glyphs.front().bounds.height <=
          layout.bounds.y + layout.bounds.height);
}

TEST_CASE("ActiveTextPresenter retains semantic object hit bounds independently of Material")
{
    noveltea::core::Diagnostics diagnostics;
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("[fx=shake][obj=key-object]Key[/obj][/fx]");
    (void)presenter.advance(&view, 2.0f);
    (void)presenter.advance(&view, 0.25f);
    presenter.refresh_layout(&view, surface(1.25f));

    const auto& layout = presenter.render_snapshot();
    REQUIRE_FALSE(layout.glyphs.empty());
    REQUIRE_FALSE(layout.object_spans.empty());
    CHECK(layout.glyphs.front().material_id == "shake");
    const auto& hit_rect = layout.object_spans.front().rects.front();
    const noveltea::Vec2 logical_hit{hit_rect.x + hit_rect.width * 0.5f,
                                     hit_rect.y + hit_rect.height * 0.5f};
    REQUIRE(layout.object_at(logical_hit));
    CHECK(*layout.object_at(logical_hit) == "key-object");
}

TEST_CASE("ActiveTextPresenter reacquires its font after project font generation changes")
{
    noveltea::jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<noveltea::assets::AssetResidencyManager>(font_test_budget());
    noveltea::assets::AssetManager assets;
    assets.mount_directory("project", std::string(NOVELTEA_SOURCE_DIR) + "/engine/assets/system");
    assets.mount_directory("system", std::string(NOVELTEA_SOURCE_DIR) + "/engine/assets/system");
    REQUIRE(assets.configure_async_requests(executor, residency));

    noveltea::core::Diagnostics diagnostics;
    noveltea::text::TextEngine text_engine(assets);
    REQUIRE(text_engine.valid());
    noveltea::text::TextFontAssetLoader font_loader(assets, text_engine);
    assets.bind_font_loader(&font_loader);
    noveltea::ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    presenter.initialize(assets,
                         [&text_engine](const noveltea::StyledText& text, float raster_scale) {
                             return text_engine.layout_text(text, raster_scale);
                         });
    noveltea::assets::FontAssetConfig font_config;
    font_config.default_alias = "body";
    font_config.families.push_back({.alias = "body",
                                    .regular = {.asset_path = "project:/fonts/LiberationSans.ttf"},
                                    .synthetic_styles = true});
    assets.configure_fonts(std::move(font_config));

    const std::string rich_text = "[font=sys]System[/font] project default";
    const auto parsed = noveltea::core::parse_rich_text(rich_text);
    REQUIRE(parsed.runs.size() >= 2u);
    CHECK(parsed.runs.front().style.font_alias == "sys");
    CHECK(parsed.runs.back().style.font_alias.empty());
    auto view = make_room_view(rich_text);
    bool ready = false;
    for (std::size_t iteration = 0; iteration < 1024 && !ready; ++iteration) {
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
        presenter.refresh_layout(&view, surface());
        ready = presenter.has_font_lease() && presenter.render_snapshot().used_shaped_layout;
        if (!ready)
            (void)executor.advance_one_step();
    }
    REQUIRE(ready);
    const auto& layout = presenter.render_snapshot();
    REQUIRE(layout.glyphs.size() > 6u);
    REQUIRE(layout.glyphs.front().has_shaped_glyph);
    REQUIRE(layout.glyphs.back().has_shaped_glyph);
    const auto renderer_system_font =
        text_engine.resolve_font("sys", noveltea::TextFontRegular).face;
    const auto renderer_body_font =
        text_engine.resolve_font("body", noveltea::TextFontRegular).face;
    REQUIRE(renderer_system_font);
    REQUIRE(renderer_body_font);
    CHECK(renderer_system_font != renderer_body_font);
    CHECK(layout.glyphs.front().shaped_glyph.font == renderer_system_font);
    CHECK(layout.glyphs.back().font_alias.empty());
    CHECK(layout.glyphs.back().shaped_glyph.font.id == renderer_body_font.id);

    // A source-generation change discards the old typed leases and reacquires the configured
    // default/inline families into the same authoritative shaping registry.
    assets.configure_fonts(assets.font_config());
    ready = false;
    for (std::size_t iteration = 0; iteration < 1024 && !ready; ++iteration) {
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
        presenter.refresh_layout(&view, surface());
        ready = presenter.has_font_lease() && presenter.render_snapshot().used_shaped_layout;
        if (!ready)
            (void)executor.advance_one_step();
    }
    REQUIRE(ready);
    CHECK(text_engine.resolve_font("body", noveltea::TextFontRegular).face);

    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    REQUIRE(executor.shutdown_complete());
}

TEST_CASE("ActiveTextPresenter reserves localized icon geometry without a texture and warns once")
{
    using namespace noveltea;
    const auto project = test::text_icon_project();
    core::Diagnostics diagnostics;
    ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    auto view = make_room_view("[icon=flag][icon=flag]");
    (void)presenter.advance(&view, 0.0f);
    (void)presenter.advance(&view, 2.0f);
    for (const auto* locale : {"en", "en", "fr"}) {
        presenter.refresh_layout(&view, surface(), &project, locale);
        const auto& snapshot = presenter.render_snapshot();
        REQUIRE(snapshot.glyphs.size() == 2);
        const auto& icon = snapshot.glyphs.front();
        REQUIRE(icon.icon);
        CHECK_FALSE(icon.icon->texture.valid());
        CHECK(icon.bounds.width ==
              Catch::Approx(icon.bounds.height * (std::string_view(locale) == "fr" ? 0.5 : 2.0)));
    }
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics.front().severity == core::ErrorSeverity::Warning);
}

TEST_CASE("ActiveTextPresenter pins each image through reveal and releases on page replacement")
{
    using namespace noveltea;
    const auto project = test::text_icon_project();
    jobs::InlineJobExecutor executor;
    assets::AssetManager assets;
    assets.mount_directory("system", std::string(NOVELTEA_SOURCE_DIR) + "/engine/assets/system");
    REQUIRE(assets.configure_async_requests(
        executor, std::make_shared<assets::AssetResidencyManager>(font_test_budget())));
    text::TextEngine text_engine(assets);
    text::TextFontAssetLoader loader(assets, text_engine);
    assets.bind_font_loader(&loader);
    const auto image = test::publish_icon(assets);
    core::Diagnostics diagnostics;
    ui::rmlui::ActiveTextPresenter presenter(diagnostics);
    presenter.initialize(assets, [&](const StyledText& text, float scale) {
        return text_engine.layout_text(text, scale);
    });
    REQUIRE(executor.run_until_idle(64));
    auto view = make_room_view("[icon=flag][icon=flag]");
    (void)presenter.advance(&view, 0.0f);
    presenter.refresh_layout(&view, surface(), &project, "en");
    CHECK(image->pins == 2);
    assets.clear_supplemental_leases_on_owner();
    (void)presenter.advance(&view, 2.0f);
    presenter.refresh_layout(&view, surface(), &project, "en");
    REQUIRE(presenter.render_snapshot().glyphs.size() == 2);
    REQUIRE(presenter.render_snapshot().glyphs.front().icon);
    CHECK(presenter.render_snapshot().glyphs.front().icon->texture.handle == 123);
    CHECK(image->pins == 1);
    presenter.refresh_layout(&view, std::nullopt);
    CHECK(image->pins == 0);
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(64);
}
