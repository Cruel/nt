#include "noveltea/core/reactive_driver.hpp"
#include "noveltea/core/character_automatic_motion.hpp"
#include "noveltea/core/character_viseme_rig.hpp"
#include "noveltea/core/compiled_project.hpp"
#include "noveltea/core/model_playback.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <tuple>

using namespace noveltea;
using namespace noveltea::core;
using Catch::Approx;

namespace {
ReactiveDriver scalar_driver(decltype(ReactiveDriver::filter) filter)
{
    return {ReactiveProperty::MaterialParameter, "strength", LayoutClockDomain::Gameplay,
            std::move(filter)};
}
double sample(const ReactiveDriver& driver, ReactiveFilterState& state, double target, double dt,
              bool scrub = false)
{
    return std::get<double>(step_reactive_driver(driver, state, target, {1, 0}, dt, 17, scrub));
}
} // namespace

TEST_CASE("Reactive driver validation rejects nonfinite and incorrectly typed parameters",
          "[reactive-driver]")
{
    CHECK(valid_reactive_driver(scalar_driver(PointerParallax{2.0, 1, 0})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(PointerParallax{Vec3{1, 1, 1}, 1, 0})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(ReactiveSpring{0, 1, 1})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(ReactiveSpring{1, -1, 1})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(ReactiveSmoothDamp{0, {}})));
    CHECK_FALSE(valid_reactive_driver(scalar_driver(NoiseDrift{1, -1.0})));
    CHECK_FALSE(valid_reactive_driver(
        scalar_driver(NoiseDrift{std::numeric_limits<double>::infinity(), 1.0})));
}

TEST_CASE("Speech reactivity distinguishes eligible quiet voice from absent voice",
          "[reactive-driver]")
{
    SpeechSignalSample signal{true, .01, .8, false};
    CHECK(resolve_speech_activity(SpeechSyncMode::Auto, signal) == .01);
    CHECK(resolve_speech_activity(SpeechSyncMode::Text, signal) == .8);
    signal.voice_active = false;
    CHECK(resolve_speech_activity(SpeechSyncMode::Auto, signal) == .8);
    CHECK(resolve_speech_activity(SpeechSyncMode::Voice, signal) == 0);
    signal.hard_reset = true;
    CHECK(resolve_speech_activity(SpeechSyncMode::Auto, signal) == 0);
}

TEST_CASE("Speech frame aggregates independently and resets without contaminating other speakers",
          "[reactive-driver]")
{
    SpeechSignalFrame frame;
    const auto alice = CharacterId::create("alice").value();
    const auto bob = CharacterId::create("bob").value();
    const auto unknown = CharacterId::create("unknown").value();
    frame.include_voice(alice, .3);
    frame.include_voice(alice, .6);
    frame.include_voice(bob, 0);
    frame.include_voice({}, .9);
    frame.include_text(bob, .7);
    CHECK(frame.sample(alice).voice_rms == .6);
    CHECK(frame.sample(bob).voice_active);
    CHECK(frame.sample(bob).voice_rms == 0);
    CHECK(resolve_speech_activity(SpeechSyncMode::Auto, frame.sample(bob)) == 0);
    CHECK(resolve_speech_activity(SpeechSyncMode::Text, frame.sample(bob)) == .7);
    CHECK(frame.sample().voice_rms == .9);
    CHECK_FALSE(frame.sample(unknown).voice_active);
    frame.reset_speaker(alice);
    CHECK(frame.sample(alice).hard_reset);
    CHECK(frame.sample().hard_reset);
    CHECK_FALSE(frame.sample(bob).hard_reset);
    frame.reset_all = true;
    CHECK(frame.sample(unknown).hard_reset);
}

TEST_CASE("Speech reactive parameters fail closed outside their ranges", "[reactive-driver]")
{
    SpeechReactive filter;
    filter.amplitude = -2.0;
    CHECK(valid_reactive_driver(scalar_driver(filter)));
    auto invalid = [&](auto member, double value) {
        auto candidate = filter;
        candidate.*member = value;
        CHECK_FALSE(valid_reactive_driver(scalar_driver(candidate)));
    };
    invalid(&SpeechReactive::threshold, -.01);
    invalid(&SpeechReactive::threshold, .951);
    invalid(&SpeechReactive::gain, 0);
    invalid(&SpeechReactive::gain, 16.01);
    invalid(&SpeechReactive::attack_ms, -1);
    invalid(&SpeechReactive::attack_ms, 1001);
    invalid(&SpeechReactive::release_ms, -1);
    invalid(&SpeechReactive::release_ms, 2001);
    invalid(&SpeechReactive::gain, std::numeric_limits<double>::quiet_NaN());
    filter.threshold = .95;
    filter.gain = 16;
    filter.attack_ms = 1000;
    filter.release_ms = 2000;
    CHECK(valid_reactive_driver(scalar_driver(filter)));
    filter.source = SpeechSyncMode::Always;
    CHECK_FALSE(valid_reactive_driver(scalar_driver(filter)));
    filter.source = SpeechSyncMode::Text;
    filter.amplitude = Vec3{1, 0, 0};
    CHECK_FALSE(valid_reactive_driver(scalar_driver(filter)));
}

TEST_CASE("Speech reactive envelope holds on pause, releases on EOF and resets on discontinuity",
          "[reactive-driver]")
{
    const auto driver = scalar_driver(SpeechReactive{SpeechSyncMode::Auto, {}, 0, 1, 0, 100, 2.0});
    ReactiveFilterState state;
    auto step = [&](SpeechSignalSample speech, double dt, bool scrub = false) {
        return std::get<double>(step_reactive_driver(driver, state, 0.0, {}, dt, 0, scrub, speech));
    };
    CHECK(step({true, .5, 0, false}, .016) == 1);
    CHECK(step({}, 0) == 1);
    CHECK(step({}, .1) == Approx(std::exp(-1.0)));
    CHECK(step({true, 1, 0, true}, .016) == 0);
    CHECK(step({true, 1, 0, false}, .016) == 2);
    CHECK(step({true, 1, 0, false}, .016, true) == 0);
    CHECK(step({false, 0, .5, false}, .016) == 1);
}

TEST_CASE("Speaking hangover applies only to an eligible quiet voice", "[reactive-driver]")
{
    SpeechSpeakingState state;
    auto step = [&](SpeechSignalSample signal, double dt,
                    SpeechSyncMode mode = SpeechSyncMode::Auto, bool paused = false,
                    bool scrub = false) {
        return step_speech_speaking(state, mode, .04, signal, true, dt, paused, scrub);
    };
    CHECK(step({true, .5, 0, false}, .01));
    CHECK(step({}, 1, SpeechSyncMode::Auto, true));
    CHECK(step({true, 0, 1, false}, .1));
    CHECK_FALSE(step({true, 0, 1, false}, .03));
    CHECK(step({true, .5, 0, false}, .01));
    CHECK_FALSE(step({}, .01));
    CHECK(step({false, 0, 1, false}, .01));
    CHECK_FALSE(step({false, 0, 1, true}, .01));
    CHECK(step({}, .01, SpeechSyncMode::Always, true));
    CHECK_FALSE(step({}, .01, SpeechSyncMode::Always, true, true));
}

TEST_CASE("Character blink schedules restart deterministically and preserve closed eyes",
          "[reactive-driver]")
{
    const CharacterBlinkTiming timing{.interval_ms = 1000};
    CharacterBlinkSchedule schedule;
    CHECK_FALSE(step_character_blink(schedule, timing, 200, 123, .9).active);
    auto blink = step_character_blink(schedule, timing, 200, 123, .15);
    REQUIRE(blink.active);
    CHECK(blink.elapsed_ms == Approx(50));
    CHECK(character_blink_weight(blink, 70, 50, 80) == Approx(50.0 / 70));
    CHECK(compose_character_blink_morph(.9, .5) == .9);
    CHECK(compose_character_blink_morph(.1, 2) == 1);
    CHECK_FALSE(step_character_blink(schedule, timing, 200, 123, 1, true).active);
    CHECK_FALSE(step_character_blink(schedule, timing, 200, 123, .9).active);
    blink = step_character_blink(schedule, timing, 200, 123, .15);
    CHECK(blink.elapsed_ms == Approx(50));
}

TEST_CASE("Random Character blink uses an isolated repeatable double-blink schedule",
          "[reactive-driver]")
{
    const CharacterBlinkTiming timing{.mode = CharacterBlinkMode::RandomRange,
                                      .min_interval_ms = 100,
                                      .max_interval_ms = 100,
                                      .double_blink_chance = 1};
    CharacterBlinkSchedule a, b;
    CHECK(step_character_blink(a, timing, 200, 17, .15).active);
    CHECK_FALSE(step_character_blink(a, timing, 200, 17, .2).active);
    CHECK(step_character_blink(a, timing, 200, 17, .1).active);
    CHECK_FALSE(step_character_blink(a, timing, 200, 17, 0, true).active);
    CHECK(step_character_blink(a, timing, 200, 17, .15) ==
          step_character_blink(b, timing, 200, 17, .15));
    const CharacterBlinkTiming invalid{
        .mode = CharacterBlinkMode::RandomRange, .min_interval_ms = 99, .max_interval_ms = 100};
    CHECK_FALSE(valid_character_blink_timing(invalid));
}

TEST_CASE("Gaze-shift blink triggers frame-rate-independently with cooldown and reset",
          "[reactive-driver]")
{
    const CharacterBlinkTiming timing{.interval_ms = 60000};
    const GazeShiftBlinkConfig config{.enabled = true, .threshold_deg = 20.0, .cooldown_ms = 400};
    CHECK(valid_gaze_shift_blink_config(config));
    CHECK_FALSE(valid_gaze_shift_blink_config({.enabled = true, .threshold_deg = 0.0}));
    CHECK_FALSE(valid_gaze_shift_blink_config({.enabled = true, .threshold_deg = 181.0}));

    constexpr double deg_to_rad = 3.14159265358979323846 / 180.0;
    const auto dir_yaw = [](double deg) {
        return Vec3{static_cast<float>(std::sin(deg * deg_to_rad)), 0.0f,
                    static_cast<float>(std::cos(deg * deg_to_rad))};
    };

    for (const double hz : {30.0, 60.0, 144.0}) {
        const double dt = 1.0 / hz;
        // Sudden turn: initial direction never blinks; 30 deg shift triggers once;
        // immediate reversal inside 400 ms cooldown waits until cooldown expires.
        CharacterBlinkSchedule sudden;
        int sudden_triggers = 0;
        bool was_active = false;
        double first_trigger_s = -1.0;
        for (int i = 0; i < static_cast<int>(hz * 1.2); ++i) {
            const double t = i * dt;
            const double yaw = t < 0.1 ? 0.0 : t < 0.25 ? 30.0 : 0.0;
            const auto sample =
                step_character_blink(sudden, timing, 150, 7, dt, false, config, dir_yaw(yaw));
            if (sample.active && !was_active) {
                ++sudden_triggers;
                if (first_trigger_s < 0.0)
                    first_trigger_s = t;
            }
            was_active = sample.active;
        }
        CHECK(sudden_triggers == 2);
        CHECK(first_trigger_s == Approx(0.1).margin(dt * 1.5));

        // Gradual turn: 0 -> 30 deg over 1.0 s crosses 20 deg at t ~= 0.667 s at every Hz.
        CharacterBlinkSchedule gradual;
        int gradual_triggers = 0;
        double gradual_time_s = -1.0;
        was_active = false;
        for (int i = 0; i <= static_cast<int>(hz * 1.0); ++i) {
            const double t = i * dt;
            const double yaw = std::min(30.0, t * 30.0);
            const auto sample =
                step_character_blink(gradual, timing, 150, 7, dt, false, config, dir_yaw(yaw));
            if (sample.active && !was_active) {
                ++gradual_triggers;
                if (gradual_time_s < 0.0)
                    gradual_time_s = t;
            }
            was_active = sample.active;
        }
        CHECK(gradual_triggers == 1);
        CHECK(gradual_time_s == Approx(20.0 / 30.0).margin(dt * 1.5));

        // Reset clears reference direction and cooldown.
        CHECK_FALSE(
            step_character_blink(gradual, timing, 150, 7, 0.0, true, config, dir_yaw(0.0)).active);
        CHECK_FALSE(gradual.gaze_reference_dir.has_value());
        CHECK(gradual.gaze_cooldown_remaining_ms == 0.0);
        CHECK_FALSE(
            step_character_blink(gradual, timing, 150, 7, dt, false, config, dir_yaw(45.0)).active);
    }
}

TEST_CASE("Triggered Character blink enters Primary once and resets waiting timer",
          "[reactive-driver]")
{
    const CharacterBlinkTiming timing{.interval_ms = 1000};
    CharacterBlinkSchedule schedule;
    CHECK_FALSE(trigger_character_blink(schedule, timing, 0, 7));
    CHECK_FALSE(step_character_blink(schedule, timing, 200, 7, .85).active);
    REQUIRE(trigger_character_blink(schedule, timing, 200, 7));
    auto first = step_character_blink(schedule, timing, 200, 7, .05);
    REQUIRE(first.active);
    CHECK(first.elapsed_ms == Approx(50));
    // Re-triggering during an active Primary blink is a clean no-op.
    REQUIRE(trigger_character_blink(schedule, timing, 200, 7));
    auto continued = step_character_blink(schedule, timing, 200, 7, .05);
    REQUIRE(continued.active);
    CHECK(continued.elapsed_ms == Approx(100));
    // Finishing the triggered blink resets the waiting timer to a full interval.
    CHECK_FALSE(step_character_blink(schedule, timing, 200, 7, .15).active);
    CHECK_FALSE(step_character_blink(schedule, timing, 200, 7, .9).active);
    CHECK(step_character_blink(schedule, timing, 200, 7, .1).active);
}

TEST_CASE("Character speech morphs respect source, pause and disposable resets",
          "[reactive-driver]")
{
    CharacterSpeechMorphState state;
    CharacterSpeechMorphSettings settings;
    settings.attack_ms = 0;
    settings.release_ms = 0;
    settings.gain = 2;
    CHECK(step_character_speech_morph(state, settings, {true, .2, .8, false}, true, .016) ==
          Approx(.4));
    CHECK(step_character_speech_morph(state, settings, {false, 0, .3, false}, true, .016) ==
          Approx(.6));
    CHECK(step_character_speech_morph(state, settings, {}, true, .016, true) == Approx(.6));
    CHECK(step_character_speech_morph(state, settings, {}, true, .016) == 0);
    settings.sync_mode = SpeechSyncMode::Always;
    CHECK(step_character_speech_morph(state, settings, {}, true, .016) == 1);
    CHECK(step_character_speech_morph(state, settings, {.hard_reset = true}, true, .016) == 0);
    CHECK(step_character_speech_morph(state, settings, {}, true, .016, false, true) == 0);
    std::map<std::string, double> weights{{"eyes", .8}, {"mouth", .2}};
    apply_character_speech_morphs(weights, {{"mouth", .5}}, .8);
    CHECK(weights.at("eyes") == .8);
    CHECK(weights.at("mouth") == Approx(.4));
}

TEST_CASE("Viseme rigs fall back per viseme from bindings to detected shapes to VRM vowels",
          "[character][viseme]")
{
    const auto target = [](const CharacterVisemeRig& rig, Viseme viseme) {
        return rig.targets[static_cast<std::size_t>(viseme)];
    };
    PreparedVrm vrm;
    ModelPlaybackCatalog catalog;
    catalog.vrm_expression_keys = std::set<std::string>{};
    std::uint32_t next = 0;
    for (const auto* vowel : {"aa", "ih", "ou", "ee", "oh"}) {
        catalog.vrm_expression_keys->insert(vowel);
        vrm.expressions[vowel].morph_binds.push_back({0, next++, 1});
    }
    compiled::CharacterModelSpeaking speaking;
    const auto stock = resolve_character_viseme_rig(speaking, {}, catalog, &vrm);
    CHECK(stock.plays_visemes);
    CHECK(stock.resolved_tier_name() == "vrm5-fallback");
    const std::pair<Viseme, std::map<std::string, float>> table[]{
        {Viseme::sil, {}},
        {Viseme::PP, {}},
        {Viseme::FF, {{"ih", .25f}, {"ou", .15f}}},
        {Viseme::TH, {{"ih", .30f}, {"aa", .15f}}},
        {Viseme::DD, {{"ih", .30f}, {"aa", .20f}}},
        {Viseme::kk, {{"aa", .25f}, {"ih", .20f}}},
        {Viseme::CH, {{"ou", .35f}, {"ih", .25f}}},
        {Viseme::SS, {{"ih", .40f}, {"ee", .20f}}},
        {Viseme::nn, {{"ih", .25f}, {"aa", .15f}}},
        {Viseme::RR, {{"ou", .35f}, {"ih", .15f}}},
        {Viseme::aa, {{"aa", 1.f}}},
        {Viseme::E, {{"ee", 1.f}}},
        {Viseme::ih, {{"ih", 1.f}}},
        {Viseme::oh, {{"oh", 1.f}}},
        {Viseme::ou, {{"ou", 1.f}}}};
    for (const auto& [viseme, expressions] : table)
        CHECK(target(stock, viseme) == CharacterVisemeTarget{{}, expressions});
    CHECK(stock.mouth_channels.size() == 5);

    catalog.morph_keys = {{"Face.vrc.v_aa", {{0, 10}}},  {"viseme_I", {{0, 11}}},
                          {"custom", {{0, 12}, {1, 0}}}, {"Fcl_MTH_Up", {{0, 13}}},
                          {"mouthBlink", {{0, 14}}},     {"Fcl_ALL_Joy", {{0, 15}}}};
    speaking.visemes[Viseme::ou].morph_weights["custom"] = .5;
    speaking.visemes[Viseme::ou].expression_weights["oh"] = .25;
    const auto partial = resolve_character_viseme_rig(speaking, {}, catalog, &vrm);
    CHECK(partial.resolved_tier_name() == "explicit");
    CHECK(partial.target_tiers[static_cast<std::size_t>(Viseme::ou)] ==
          CharacterVisemeTier::Explicit);
    CHECK(partial.target_tiers[static_cast<std::size_t>(Viseme::aa)] ==
          CharacterVisemeTier::Auto15Viseme);
    CHECK(partial.target_tiers[static_cast<std::size_t>(Viseme::E)] ==
          CharacterVisemeTier::Vrm5Fallback);
    CHECK(partial.target_morph_names[static_cast<std::size_t>(Viseme::aa)] ==
          std::vector<std::string>{"Face.vrc.v_aa"});
    CHECK(target(partial, Viseme::ou) ==
          CharacterVisemeTarget{{{{0, 12}, .5f}, {{1, 0}, .5f}}, {{"oh", .25f}}});
    CHECK(target(partial, Viseme::aa) == CharacterVisemeTarget{{{{0, 10}, 1.f}}, {}});
    CHECK(target(partial, Viseme::ih) == CharacterVisemeTarget{{{{0, 11}, 1.f}}, {}});
    CHECK(target(partial, Viseme::E) == target(stock, Viseme::E));
    CHECK(partial.mouth_channels.contains({0, 13}));
    CHECK_FALSE(partial.mouth_channels.contains({0, 14}));
    CHECK_FALSE(partial.mouth_channels.contains({0, 15}));
    CHECK(resolve_character_viseme_rig(speaking, std::vector<std::string>{"Fcl_ALL_Joy"}, catalog,
                                       &vrm)
              .mouth_channels == std::set<ModelMorphChannel>{{0, 15}});

    // A raw ARKit face without VRM.
    catalog.vrm_expression_keys.reset();
    catalog.morph_keys = {{"jawOpen", {{0, 0}}},
                          {"mouthClose", {{0, 1}}},
                          {"mouthFunnel", {{0, 2}}},
                          {"mouthPressLeft", {{0, 3}}},
                          {"mouthPressRight", {{0, 4}}}};
    speaking.visemes.clear();
    const auto auto15 = resolve_character_viseme_rig(
        speaking, {}, ModelPlaybackCatalog{.morph_keys = {{"Face.vrc.v_aa", {{0, 10}}}}}, nullptr);
    CHECK(auto15.resolved_tier_name() == "auto-15-viseme");
    const auto arkit = resolve_character_viseme_rig(speaking, {}, catalog, nullptr);
    CHECK(arkit.resolved_tier_name() == "arkit-recipe");
    CHECK(target(arkit, Viseme::PP).morphs == ModelMorphPose{{{0, 3}, .5f}, {{0, 4}, .5f}});
    CHECK(target(arkit, Viseme::oh).morphs == ModelMorphPose{{{0, 0}, .55f}, {{0, 2}, .65f}});
    catalog.morph_keys.erase("jawOpen");
    const auto rms_only = resolve_character_viseme_rig(speaking, {}, catalog, nullptr);
    CHECK_FALSE(rms_only.plays_visemes);
    CHECK(rms_only.resolved_tier_name() == "rms");
}

TEST_CASE("Mouth steps share open visemes and close exactly on PP", "[character][viseme]")
{
    const auto weights = [](std::initializer_list<std::pair<Viseme, float>> values) {
        VisemeWeights result{};
        for (const auto& [viseme, weight] : values)
            result[static_cast<std::size_t>(viseme)] = weight;
        return result;
    };
    const auto at = [](const CharacterMouthSample& sample, Viseme viseme) {
        return sample.visemes[static_cast<std::size_t>(viseme)];
    };
    const auto open = [](const CharacterMouthSample& sample) {
        float total = 0;
        for (std::size_t i = 2; i < viseme_count; ++i)
            total += sample.visemes[i];
        return total;
    };
    CharacterMouthState state;
    CharacterMouthInput input{weights({{Viseme::aa, 1}, {Viseme::oh, 1}}), true, {}};
    auto raw = step_character_mouth(state, {.smooth_ms = 0}, input, .016);
    CHECK(at(raw, Viseme::aa) == Approx(.5));
    CHECK(open(raw) == Approx(1));

    // Loudness bends open shapes only, both ways, and never past the shared budget.
    input.visemes = weights({{Viseme::sil, .5f}, {Viseme::aa, .5f}});
    for (const auto& [rms, expected] :
         {std::pair{0.0, .325}, {.125, .5}, {.25, .675}, {5.0, .675}}) {
        input.rms = rms;
        raw = step_character_mouth(state, {.smooth_ms = 0}, input, .016);
        CHECK(at(raw, Viseme::aa) == Approx(expected));
        CHECK(at(raw, Viseme::sil) == Approx(.5));
    }
    raw = step_character_mouth(state, {.smooth_ms = 0, .loudness_emphasis = 0}, input, .016);
    CHECK(at(raw, Viseme::aa) == Approx(.5));

    // Smoothed: attack beats release, and a full PP closes whatever the filters still hold.
    state = {};
    input = {weights({{Viseme::aa, 1}}), true, .25};
    const auto attack = at(step_character_mouth(state, {}, input, .015), Viseme::aa);
    for (int i = 0; i < 20; ++i)
        (void)step_character_mouth(state, {}, input, .016);
    auto releasing = state;
    const auto release =
        1 - at(step_character_mouth(releasing, {}, {{}, false, {}}, .015), Viseme::aa);
    CHECK(attack > release);
    input.visemes = weights({{Viseme::PP, 1}});
    const auto closed = step_character_mouth(state, {}, input, .001);
    CHECK(state.visemes[static_cast<std::size_t>(Viseme::aa)].value > .5f);
    CHECK(open(closed) == 0);
    CHECK(closed.closure == 1);
    CHECK(at(closed, Viseme::PP) == 1);
    CHECK(step_character_mouth(state, {}, {}, .016, true) == closed);
    CHECK(step_character_mouth(state, {}, input, .016, false, true) == CharacterMouthSample{});

    // Presence rises faster than it falls, and closure does not wait for it.
    state = {};
    const auto onset = step_character_mouth(state, {}, input, .001);
    CHECK(onset.speaking_presence < .1f);
    CHECK(onset.closure == 1);
    const auto rise = step_character_mouth(state, {}, input, .035).speaking_presence;
    for (int i = 0; i < 40; ++i)
        (void)step_character_mouth(state, {}, input, .016);
    const auto fall = 1 - step_character_mouth(state, {}, {}, .035).speaking_presence;
    CHECK(rise > 2 * fall);
}

TEST_CASE("Character speech clips freeze gameplay phase and stop at text pauses or resets",
          "[reactive-driver]")
{
    CharacterSpeechClipState state;
    const auto step = [&](SpeechSyncMode mode, SpeechSignalSample signal, double dt,
                          bool paused = false, bool reset = false) {
        return step_character_speech_clip(state, mode, .04, signal, true, dt, paused, reset);
    };
    CHECK(step(SpeechSyncMode::Auto, {.text_activity = .8}, .016));
    CHECK(state.elapsed_seconds == 0);
    CHECK(step(SpeechSyncMode::Auto, {.text_activity = .8}, .05));
    CHECK(state.elapsed_seconds == Approx(.05));
    CHECK(step(SpeechSyncMode::Auto, {}, .5, true));
    CHECK(state.elapsed_seconds == Approx(.05));
    CHECK_FALSE(step(SpeechSyncMode::Auto, {}, .016));
    CHECK(state.elapsed_seconds == 0);
    CHECK_FALSE(step(SpeechSyncMode::Voice, {.text_activity = .8}, .016));
    CHECK(step(SpeechSyncMode::Voice, {.voice_active = true, .voice_rms = .8}, .016));
    CHECK_FALSE(step(SpeechSyncMode::Voice, {}, .016));
    CHECK(step(SpeechSyncMode::Always, {}, .016));
    CHECK_FALSE(
        step_character_speech_clip(state, SpeechSyncMode::Always, .04, {}, false, .016, true));
    CHECK(step(SpeechSyncMode::Always, {}, .016, true));
    CHECK(state.elapsed_seconds == 0);
    CHECK_FALSE(step(SpeechSyncMode::Always, {.hard_reset = true}, .016, true));
    CHECK(step(SpeechSyncMode::Always, {}, .016));
    CHECK_FALSE(step(SpeechSyncMode::Always, {}, .016, false, true));
}

TEST_CASE("Reactive filters clamp frame hitches and scrub exactly neutral", "[reactive-driver]")
{
    const ReactiveDriver drivers[]{
        scalar_driver(PointerParallax{2.0, 1, 40}),
        scalar_driver(ReactiveSpring{100, 0.5, 3}),
        scalar_driver(ReactiveSmoothDamp{100, 10}),
        scalar_driver(NoiseDrift{2, 0.5}),
    };
    for (const auto& driver : drivers) {
        ReactiveFilterState a, b;
        CHECK(sample(driver, a, 0, 0) == 0);
        CHECK(sample(driver, b, 0, 0) == 0);
        CHECK(sample(driver, a, 2, 8) == sample(driver, b, 2, 0.1));
        CHECK(sample(driver, a, 2, 0.1, true) == 0);
        CHECK(sample(driver, a, 100, 100, true) == 0);
        CHECK(sample(driver, a, 100, 0.1) == 0);
    }
}

TEST_CASE("Reactive smooth damp obeys speed cap and spring bounds displacement",
          "[reactive-driver]")
{
    ReactiveFilterState state;
    const auto damp = scalar_driver(ReactiveSmoothDamp{50, 2});
    CHECK(sample(damp, state, 0, 0) == 0);
    CHECK(sample(damp, state, 10, 0.1) == Approx(-9.8));
    state = {};
    const auto spring = scalar_driver(ReactiveSpring{100, 1, 2});
    CHECK(sample(spring, state, 0, 0) == 0);
    CHECK(std::abs(sample(spring, state, 100, 0.1)) <= 2);
}

TEST_CASE("Reactive first-order damping retains its time constant and radial vector speed cap",
          "[reactive-driver]")
{
    ReactiveFilterState state;
    const auto scalar = scalar_driver(ReactiveSmoothDamp{100, {}});
    CHECK(sample(scalar, state, 0, 0) == 0);
    CHECK(sample(scalar, state, 10, .1) == Approx(-3.678794411714423).margin(1e-9));
    CHECK(sample(scalar, state, 10, .05) == Approx(-2.231301601484298).margin(1e-9));
    CHECK(sample(scalar, state, 5, 0) == Approx(2.768698398515702).margin(1e-9));
    CHECK(sample(scalar, state, 5, -1) == Approx(2.768698398515702).margin(1e-9));
    CHECK(sample(scalar, state, 5, std::numeric_limits<double>::infinity()) ==
          Approx(2.768698398515702).margin(1e-9));
    CHECK(sample(scalar, state, std::numeric_limits<double>::quiet_NaN(), .1) == 0);
    CHECK(sample(scalar, state, 12, .1) == 0);

    const ReactiveDriver vector{
        ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSmoothDamp{50, 2}};
    const auto step = [&](Vec3 target, double dt, bool scrub = false) {
        return std::get<Vec3>(step_reactive_driver(vector, state, target, {}, dt, 17, scrub));
    };
    state = {};
    CHECK(step({}, 0) == Vec3{});
    auto offset = step({3, 4, 0}, .1);
    CHECK(offset.x == Approx(-2.88).margin(1e-6));
    CHECK(offset.y == Approx(-3.84).margin(1e-6));
    CHECK(offset.z == 0);
    offset = step({3, 4, 0}, .1);
    CHECK(offset.x == Approx(-2.76).margin(1e-6));
    CHECK(offset.y == Approx(-3.68).margin(1e-6));
    CHECK(step({3, 4, 0}, .1, true) == Vec3{});
    CHECK(step({8, 6, 4}, .1) == Vec3{});
}

TEST_CASE("Reactive pointer parallax clamps before first-order smoothing", "[reactive-driver]")
{
    ReactiveFilterState state;
    const ReactiveDriver driver{ReactiveProperty::Position,
                                {},
                                LayoutClockDomain::Gameplay,
                                PointerParallax{Vec3{3, 4, 9}, 2, 100}};
    const auto step = [&](double dt) {
        return std::get<Vec3>(step_reactive_driver(driver, state, Vec3{}, {1, 1}, dt, 17));
    };
    CHECK(step(0) == Vec3{});
    const auto offset = step(.1);
    CHECK(offset.x == Approx(.7585446705942692).margin(1e-6));
    CHECK(offset.y == Approx(1.0113928941256922).margin(1e-6));
    CHECK(offset.z == 0);
    CHECK(step(0) == offset);
    state = {};
    const auto immediate = scalar_driver(PointerParallax{3., 2, 0});
    CHECK(sample(immediate, state, 0, 0) == 0);
    CHECK(sample(immediate, state, 0, .01) == 2);
}

TEST_CASE("Reactive springs retain analytical responses and vector displacement constraints",
          "[reactive-driver]")
{
    // Unit step from rest, natural frequency 10 rad/s, evaluated after 0.1 s.
    const std::array<std::pair<double, double>, 4> references{{
        {.5, -.6597001533917017},
        {1, -.7357588823428847},
        {1.0000001, -.7357588823428847},
        {2, -.8222634239018094},
    }};
    for (const auto& [ratio, expected] : references) {
        CAPTURE(ratio);
        ReactiveFilterState state;
        const auto driver = scalar_driver(ReactiveSpring{100, ratio, 10});
        CHECK(sample(driver, state, 0, 0) == 0);
        CHECK(sample(driver, state, 1, .1) == Approx(expected).margin(1e-7));
    }
    ReactiveFilterState state;
    const ReactiveDriver driver{
        ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSpring{100, 1, 2}};
    const auto step = [&](Vec3 target, double dt) {
        return std::get<Vec3>(step_reactive_driver(driver, state, target, {}, dt, 17));
    };
    CHECK(step({}, 0) == Vec3{});
    auto offset = step({3, 4, 0}, .1);
    CHECK(offset.x == Approx(-1.2).margin(1e-6));
    CHECK(offset.y == Approx(-1.6).margin(1e-6));
    offset = step({3, 4, 0}, .1);
    CHECK(offset.x == Approx(-.8829106588114616).margin(1e-6));
    CHECK(offset.y == Approx(-1.1772142117486155).margin(1e-6));
    CHECK(offset.z == 0);
}

TEST_CASE("ReactiveSpring velocity kicks before the first sample and reset during scrub",
          "[reactive-driver]")
{
    ReactiveFilterState state;
    const auto driver = scalar_driver(ReactiveSpring{100, 1, 2});
    kick_reactive_spring(driver, state, 10.0);
    CHECK(sample(driver, state, 5.0, .1) == Approx(std::exp(-1.0)));
    kick_reactive_spring(driver, state, std::numeric_limits<double>::max());
    CHECK(state.velocity[0] == 20.0);
    CHECK(std::abs(sample(driver, state, 5.0, .1)) <= 2.0);
    CHECK(sample(driver, state, 5.0, .1, true) == 0.0);
    CHECK(sample(driver, state, 5.0, .1) == 0.0);
}

TEST_CASE("Reactive spring moving targets retain velocity across irregular steps",
          "[reactive-driver]")
{
    // Captured from the pre-cutover solver, including the legacy near-critical band.
    const std::array<std::pair<double, double>, 6> steps{{
        {2, .03125},
        {5, .0625},
        {-1, .015625},
        {3, .125},
        {3, 0},
        {1, .03125},
    }};
    const std::array<std::pair<double, std::array<double, 6>>, 4> references{{
        {.5,
         {-1.912469188156633, -3.919536769043078, 2.395578406756262, -.157753880639994,
          -.157753880639994, 2.043886510656263}},
        {.9999999,
         {-1.920491025984935, -4.126871267402674, 2.084774376478507, -1.039836929802357,
          -1.039836929802357, 1.083078524761916}},
        {1.0000001,
         {-1.920491025984935, -4.126871267402674, 2.084774376478507, -1.039836929802357,
          -1.039836929802357, 1.083078524761916}},
        {2,
         {-1.933432263943385, -4.382548171479145, 1.726264950540981, -1.787854622873668,
          -1.787854622873668, .288231320586019}},
    }};
    for (const auto& [ratio, expected] : references) {
        CAPTURE(ratio);
        ReactiveFilterState state;
        const auto driver = scalar_driver(ReactiveSpring{100, ratio, 100});
        CHECK(sample(driver, state, 0, 0) == 0);
        for (std::size_t i = 0; i < steps.size(); ++i) {
            CAPTURE(i);
            CHECK(sample(driver, state, steps[i].first, steps[i].second) ==
                  Approx(expected[i]).margin(1e-7));
        }
        CHECK(sample(driver, state, 9, .1, true) == 0);
        CHECK(sample(driver, state, 9, .1) == 0);
        CHECK(sample(driver, state, 11, .03125) == Approx(expected[0]).margin(1e-7));
    }
}

TEST_CASE("Reactive first-order damping retains three-axis moving-target speed budget",
          "[reactive-driver]")
{
    const ReactiveDriver driver{
        ReactiveProperty::Position, {}, LayoutClockDomain::Gameplay, ReactiveSmoothDamp{50, 2}};
    ReactiveFilterState state;
    const auto step = [&](Vec3 target, double dt, bool scrub = false) {
        return std::get<Vec3>(step_reactive_driver(driver, state, target, {}, dt, 17, scrub));
    };
    CHECK(step({}, 0) == Vec3{});
    // Frozen legacy offsets; all three axes share one radial displacement budget.
    const std::array<std::tuple<Vec3, double, Vec3>, 5> samples{{
        {{3, 4, 12}, .03125, {-2.98557692f, -3.98076923f, -11.94230769f}},
        {{6, -3, 9}, .0625, {-5.91863143f, 2.98546228f, -8.84229274f}},
        {{-1, 2, 4}, .015625, {1.07381056f, -2.00045752f, -3.81543782f}},
        {{2, 3, -1}, .125, {-1.82365470f, -2.84073744f, 1.12150568f}},
        {{1, 4, 1}, 0, {-.82365470f, -3.84073744f, -.87849432f}},
    }};
    for (const auto& [target, dt, expected] : samples) {
        const auto actual = step(target, dt);
        CHECK(actual.x == Approx(expected.x).margin(1e-6));
        CHECK(actual.y == Approx(expected.y).margin(1e-6));
        CHECK(actual.z == Approx(expected.z).margin(1e-6));
    }
    CHECK(step({3, 4, 5}, .1, true) == Vec3{});
    CHECK(step({3, 4, 5}, .1) == Vec3{});
}

TEST_CASE("Reactive solver time conversion clamps before checked nanosecond quantization",
          "[reactive-driver]")
{
    ReactiveFilterState state;
    const auto immediate = scalar_driver(PointerParallax{3., 2, 0});
    CHECK(sample(immediate, state, 0, 0) == 0);
    CHECK(sample(immediate, state, 0, .5e-9) == 0);
    CHECK(sample(immediate, state, 0, std::numeric_limits<double>::quiet_NaN()) == 0);
    CHECK(sample(immediate, state, 0, 1.5e-9) == 2);

    state = {};
    const auto damp = scalar_driver(ReactiveSmoothDamp{.000001, {}});
    CHECK(sample(damp, state, 0, 0) == 0);
    CHECK(sample(damp, state, 1, 1.5e-9) == Approx(-.3678794411714423).margin(1e-9));

    state = {};
    const auto spring = scalar_driver(ReactiveSpring{100, .5, 10});
    CHECK(sample(spring, state, 0, 0) == 0);
    CHECK(sample(spring, state, 1, std::numeric_limits<double>::max()) ==
          Approx(-.6597001533917017).margin(1e-7));

    // Nonfinite targets still clear state, and the next valid sample initializes neutrally.
    CHECK(sample(spring, state, std::numeric_limits<double>::infinity(), .1) == 0);
    CHECK(sample(spring, state, 4, .1) == 0);

    state = {};
    const auto extreme = scalar_driver(
        ReactiveSpring{std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), 10});
    CHECK(sample(extreme, state, 0, 0) == 0);
    CHECK(sample(extreme, state, 1, .1) == 0);
    CHECK(sample(extreme, state, 2, .1) == 0);
}

TEST_CASE("Reactive drift is deterministic and bounded with an occurrence-independent seed",
          "[reactive-driver]")
{
    const StageNodeKey key{{RoomPresentationOwner{RoomId::create("room").value()},
                            StageMountSlotId::create("slot").value()},
                           {{}, {StageNodeId::create("node").value()}}};
    auto other = key;
    other.address.terminal.push_back(StageNodeId::create("child").value());
    const auto seed = reactive_driver_seed(key, 0);
    CHECK(seed == reactive_driver_seed(key, 0));
    CHECK(seed != reactive_driver_seed(key, 1));
    CHECK(seed != reactive_driver_seed(other, 0));
    ReactiveFilterState a, b, distinct;
    const auto driver = scalar_driver(NoiseDrift{3, 0.5});
    bool different = false;
    for (int i = 0; i < 100; ++i) {
        const auto first = std::get<double>(step_reactive_driver(driver, a, 0.0, {}, 0.016, seed));
        CHECK(first == std::get<double>(step_reactive_driver(driver, b, 0.0, {}, 0.016, seed)));
        const auto alternative = std::get<double>(
            step_reactive_driver(driver, distinct, 0.0, {}, 0.016, reactive_driver_seed(key, 1)));
        different |= first != alternative;
        CHECK(std::abs(first) <= 0.5);
    }
    CHECK(different);
}

TEST_CASE("Reactive filters validate and step StageParameter scalar and vector2 channels",
          "[reactive-driver][stage-parameter]")
{
    const auto make_param = [](std::string path, auto filter) {
        return ReactiveDriver{ReactiveProperty::StageParameter, std::move(path),
                              LayoutClockDomain::Gameplay, std::move(filter)};
    };
    // Valid scalar and vector2 descriptors across behaviors, weighted slots, mask and blur.
    for (const std::string& scalar_path :
         {"compositing.blurRadius", "compositing.mask.cutoff", "compositing.mask.feather",
          "compositing.mask.rotation", "deformation.sway.amplitude",
          "deformation.weightedTransform.r.rotation", "deformation.bend.angle",
          "deformation.wave.phase", "deformation.expand.strength",
          "deformation.displacementMap.depth", "deformation.interactiveRipple.amplitude"}) {
        CHECK(valid_reactive_driver(make_param(scalar_path, PointerParallax{1.5, 10.0, 0.0})));
        CHECK(valid_reactive_driver(make_param(scalar_path, NoiseDrift{2.0, 0.5})));
        CHECK(valid_reactive_driver(make_param(scalar_path, SpeechReactive{.amplitude = 1.0})));
        CHECK_FALSE(
            valid_reactive_driver(make_param(scalar_path, PointerParallax{Vec2{1, 1}, 10.0, 0.0})));
        CHECK_FALSE(valid_reactive_driver(
            make_param(scalar_path, PointerParallax{Vec3{1, 1, 1}, 10.0, 0.0})));
    }
    for (const std::string& vec2_path :
         {"compositing.mask.offset", "compositing.mask.scale", "deformation.sway.direction",
          "deformation.weightedTransform.g.translation", "deformation.weightedTransform.a.scale",
          "deformation.bend.pivot", "deformation.wave.direction", "deformation.expand.scale",
          "deformation.displacementMap.amplitude", "deformation.interactiveRipple.center"}) {
        CHECK(valid_reactive_driver(make_param(vec2_path, PointerParallax{Vec2{2, -3}, 10.0, 0})));
        CHECK(valid_reactive_driver(make_param(vec2_path, NoiseDrift{2.0, Vec2{0.5f, 0.25f}})));
        CHECK(valid_reactive_driver(
            make_param(vec2_path, SpeechReactive{.amplitude = Vec2{0.5f, -0.25f}})));
        CHECK_FALSE(valid_reactive_driver(make_param(vec2_path, PointerParallax{1.0, 10.0, 0.0})));
        CHECK_FALSE(valid_reactive_driver(
            make_param(vec2_path, PointerParallax{Vec3{1, 1, 1}, 10.0, 0.0})));
    }
    // Reject structural, unknown, and invalid-slot paths.
    for (const std::string& bad_path :
         {"", "compositing.blendMode", "compositing.colorMatrix", "deformation.sway.speed",
          "deformation.weightedTransform.x.rotation", "deformation.weightedTransform.rotation"}) {
        CHECK_FALSE(valid_reactive_driver(make_param(bad_path, PointerParallax{1.0, 10.0, 0.0})));
        CHECK_FALSE(
            valid_reactive_driver(make_param(bad_path, PointerParallax{Vec2{1, 1}, 10.0, 0.0})));
    }

    // Stepping a 2D vector2 pointer parallax driver and scrubbing neutral.
    const auto vec_driver =
        make_param("compositing.mask.offset", PointerParallax{Vec2{4.0f, -2.0f}, 10.0, 0.0});
    ReactiveFilterState state;
    CHECK(std::get<Vec2>(step_reactive_driver(vec_driver, state, Vec2{1, 2}, Vec2{0.5f, 0.5f}, 0,
                                              42)) == Vec2{0, 0});
    const auto moved = std::get<Vec2>(
        step_reactive_driver(vec_driver, state, Vec2{1, 2}, Vec2{0.5f, 0.5f}, 0.016, 42));
    CHECK(moved.x == Catch::Approx(2.0f));
    CHECK(moved.y == Catch::Approx(-1.0f));
    // Static scrub returns neutral and resets filter state.
    const auto scrubbed = std::get<Vec2>(
        step_reactive_driver(vec_driver, state, Vec2{1, 2}, Vec2{0.5f, 0.5f}, 0.016, 42, true));
    CHECK(scrubbed == Vec2{0, 0});
    CHECK_FALSE(state.initialized);
}

TEST_CASE("Twink expression smoothing and 4D hemisphere quaternion damping obey continuity and "
          "settling",
          "[reactive-driver]")
{
    using noveltea::core::compiled::TransitionEasing;
    // Easing presets match endpoints and produce smooth non-linear EaseInOut curves.
    CHECK(ease_twink_transition(TransitionEasing::Linear, 0.25) == Approx(0.25));
    CHECK(ease_twink_transition(TransitionEasing::EaseIn, 0.5) == Approx(0.25));
    CHECK(ease_twink_transition(TransitionEasing::EaseOut, 0.5) == Approx(0.75));
    CHECK(ease_twink_transition(TransitionEasing::EaseInOut, 0.25) == Approx(0.125));
    CHECK(ease_twink_transition(TransitionEasing::EaseInOut, 0.5) == Approx(0.5));
    CHECK(ease_twink_transition(TransitionEasing::EaseInOut, 1.0) == Approx(1.0));

    // Critically-damped smooth-damp: 0 ms is instant, positive ms preserves velocity across flips.
    ReactiveScalarChannel scalar{0.f, 0.f};
    CHECK(step_smooth_damp_scalar(scalar, 1.f, 0.0, 0.016));
    CHECK(scalar.value == Approx(1.f));
    CHECK(scalar.velocity == 0.f);

    scalar = {0.f, 0.f};
    CHECK_FALSE(step_smooth_damp_scalar(scalar, 1.f, 120.0, 0.06));
    CHECK(scalar.value > 0.1f);
    CHECK(scalar.value < 0.9f);
    CHECK(scalar.velocity > 0.f);
    // Mid-flight target reversal preserves positive incoming velocity momentarily before turning.
    const float peak_vel = scalar.velocity;
    CHECK_FALSE(step_smooth_damp_scalar(scalar, 0.f, 120.0, 0.005));
    CHECK(scalar.velocity < peak_vel);
    bool settled = false;
    for (int i = 0; i < 120 && !settled; ++i)
        settled = step_smooth_damp_scalar(scalar, 0.f, 120.0, 0.016);
    CHECK(settled);
    CHECK(scalar.value == Approx(0.f).margin(1e-4));
    CHECK(scalar.velocity == Approx(0.f).margin(1e-3));

    // Underdamped spring overshoots its target before settling with zero velocity.
    ReactiveScalarChannel spring{0.f, 0.f};
    float max_val = 0.f;
    settled = false;
    for (int i = 0; i < 200 && !settled; ++i) {
        settled = step_spring_scalar(spring, 1.f, 180.0, 0.35, 0.01);
        max_val = std::max(max_val, spring.value);
    }
    CHECK(max_val > 1.15f);
    CHECK(settled);
    CHECK(spring.value == Approx(1.f).margin(1e-4));
    CHECK(spring.velocity == Approx(0.f).margin(1e-3));

    // 4D hemisphere-aligned SmoothDamp: double-cover sign flip q -> -q causes zero spin.
    constexpr float pi = 3.14159265358979323846f;
    const auto yaw_q = [&](float deg) {
        const float half = (deg * pi / 180.f) * 0.5f;
        return Quaternion{0.f, std::sin(half), 0.f, std::cos(half)};
    };
    const Quaternion plus_170 = yaw_q(170.f);
    const Quaternion flipped{-plus_170.x, -plus_170.y, -plus_170.z, -plus_170.w};
    ReactiveQuatChannel q_same{plus_170, {}};
    CHECK(step_smooth_damp_quaternion(q_same, flipped, 120.0, 0.016));
    CHECK(std::abs(q_same.value.x * plus_170.x + q_same.value.y * plus_170.y +
                   q_same.value.z * plus_170.z + q_same.value.w * plus_170.w) ==
          Approx(1.f).margin(1e-5));

    // 180-degree shortest-path test: +170 deg -> -170 deg is a 20 deg arc across 180 deg,
    // never wrapping around 0 deg, with unit norm and zero drift at every step.
    const Quaternion minus_170 = yaw_q(-170.f);
    ReactiveQuatChannel q_arc{plus_170, {}};
    settled = false;
    const float min_abs_y = std::sin(85.f * pi / 180.f) - 1e-4f;
    for (int i = 0; i < 120 && !settled; ++i) {
        settled = step_smooth_damp_quaternion(q_arc, minus_170, 100.0, 0.016);
        const float norm = std::sqrt(q_arc.value.x * q_arc.value.x + q_arc.value.y * q_arc.value.y +
                                     q_arc.value.z * q_arc.value.z + q_arc.value.w * q_arc.value.w);
        CHECK(norm == Approx(1.f).margin(1e-5));
        // Staying within the 20-degree arc across 180 deg means |y| stays >= sin(85 deg).
        CHECK(std::abs(q_arc.value.y) >= min_abs_y);
    }
    CHECK(settled);
    const float final_dot = q_arc.value.x * minus_170.x + q_arc.value.y * minus_170.y +
                            q_arc.value.z * minus_170.z + q_arc.value.w * minus_170.w;
    CHECK(std::abs(final_dot) == Approx(1.f).margin(1e-5));
    CHECK(q_arc.velocity == std::array<float, 4>{0.f, 0.f, 0.f, 0.f});
}
