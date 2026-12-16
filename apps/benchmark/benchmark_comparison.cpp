#include "benchmark_comparison.hpp"
#include "noveltea/core/json_access.hpp"
#include "benchmark_report.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace noveltea::benchmark {
namespace {
using Json = jsoncons::json;

const Json& null_json()
{
    static const Json value = Json::null();
    return value;
}

const Json& member_or_null(const Json& object, std::string_view key)
{
    const auto* found = core::json_access::member(object, key);
    return found ? *found : null_json();
}

std::string_view string_or_empty(const Json& value)
{
    return core::json_access::get_or<std::string_view>(value, {});
}

bool fields(const Json& object, std::initializer_list<const char*> keys)
{
    if (!object.is_object())
        return false;
    for (const auto* key : keys)
        if (!object.contains(key))
            return false;
    return true;
}

bool finite_nonnegative(const Json& number)
{
    const auto val = core::json_access::get<double>(number);
    return val && std::isfinite(*val) && *val >= 0.0;
}

bool unsigned_count(const Json& number)
{
    return core::json_access::get<std::uint64_t>(number).has_value();
}

bool valid_raw_samples(const Json& samples)
{
    if (samples.is_null())
        return true;
    if (!samples.is_array())
        return false;
    for (const auto& sample : samples.array_range()) {
        if (!fields(sample, {"wall_ms", "cpu_operation_ms"}) || sample.size() != 2 ||
            !finite_nonnegative(member_or_null(sample, "wall_ms")) ||
            !finite_nonnegative(member_or_null(sample, "cpu_operation_ms")))
            return false;
    }
    return true;
}

bool valid_distribution(const Json& value)
{
    if (value.is_null())
        return true;
    if (!fields(value, {"samples", "mean_ms", "min_ms", "max_ms", "p50_ms", "p95_ms", "p99_ms",
                        "standard_deviation_ms"}))
        return false;
    const auto samples = core::json_access::member_as<std::uint64_t>(value, "samples");
    if (!samples || *samples == 0)
        return false;
    for (const auto* field :
         {"mean_ms", "min_ms", "max_ms", "p50_ms", "p95_ms", "p99_ms", "standard_deviation_ms"})
        if (!finite_nonnegative(member_or_null(value, field)))
            return false;
    const auto d = [&](const char* key) {
        return core::json_access::member_as<double>(value, key).value_or(0.0);
    };
    return d("min_ms") <= d("p50_ms") && d("p50_ms") <= d("p95_ms") && d("p95_ms") <= d("p99_ms") &&
           d("p99_ms") <= d("max_ms") && d("min_ms") <= d("mean_ms") && d("mean_ms") <= d("max_ms");
}

bool count_matches(const Json& distribution, uint64_t count)
{
    return count == 0 ? distribution.is_null()
                      : distribution.is_object() && valid_distribution(distribution) &&
                            core::json_access::member_as<std::uint64_t>(distribution, "samples") ==
                                std::optional<std::uint64_t>{count};
}

bool valid_trial_group(const Json& group, uint64_t completed, const Json& trials,
                       std::string_view arm)
{
    if (!fields(group, {"completed_trials", "trial_wall_medians_ms", "trial_cpu_medians_ms",
                        "trial_wall_p95_ms", "trial_cpu_p95_ms", "trial_wall_p99_ms",
                        "trial_cpu_p99_ms"}) ||
        core::json_access::member_as<std::uint64_t>(group, "completed_trials") !=
            std::optional<std::uint64_t>{completed})
        return false;
    for (const auto* metric : {"trial_wall_medians_ms", "trial_cpu_medians_ms", "trial_wall_p95_ms",
                               "trial_cpu_p95_ms", "trial_wall_p99_ms", "trial_cpu_p99_ms"}) {
        const auto& recorded = member_or_null(group, metric);
        if (!count_matches(recorded, completed))
            return false;
        const bool wall = std::string_view(metric).find("wall") != std::string_view::npos;
        const char* percentile =
            std::string_view(metric).find("medians") != std::string_view::npos ? "p50_ms"
            : std::string_view(metric).find("p95") != std::string_view::npos   ? "p95_ms"
                                                                               : "p99_ms";
        std::vector<FrameSample> observations;
        for (const auto& trial : trials.array_range())
            if (string_or_empty(member_or_null(trial, "outcome")) == "complete" &&
                string_or_empty(member_or_null(trial, "arm")) == arm) {
                const auto& dist =
                    member_or_null(trial, wall ? "frame_wall_ms" : "cpu_operation_ms");
                const double ms =
                    core::json_access::member_as<double>(dist, percentile).value_or(0.0);
                observations.push_back({ms / 1000.0, 0.0});
            }
        const auto expected = summarize(observations, true);
        if (!completed)
            continue;
        const auto equal = [&](const char* key, double value) {
            const double actual = core::json_access::member_as<double>(recorded, key).value_or(0.0);
            return std::abs(actual - value) <=
                   1e-7 * std::max({1.0, std::abs(value), std::abs(actual)});
        };
        if (!equal("mean_ms", expected.mean_ms) || !equal("min_ms", expected.min_ms) ||
            !equal("max_ms", expected.max_ms) || !equal("p50_ms", expected.p50_ms) ||
            !equal("p95_ms", expected.p95_ms) || !equal("p99_ms", expected.p99_ms) ||
            !equal("standard_deviation_ms", expected.standard_deviation_ms))
            return false;
    }
    return true;
}

bool valid_percentage(const Json& value)
{
    if (value.is_null())
        return true;
    const auto v = core::json_access::get<double>(value);
    return v && std::isfinite(*v);
}

bool valid_warnings(const Json& warnings)
{
    return warnings.is_array() &&
           std::all_of(warnings.array_range().begin(), warnings.array_range().end(),
                       [](const Json& item) { return item.is_string(); });
}

bool near_seconds(double a, double b)
{
    return std::abs(a - b) <= 1e-8 * std::max({1.0, std::abs(a), std::abs(b)});
}

bool valid_counter(const Json& value)
{
    if (value.is_null())
        return true;
    if (!fields(value, {"snapshots", "mean", "min", "max"}))
        return false;
    const auto snaps = core::json_access::member_as<std::uint64_t>(value, "snapshots");
    if (!snaps || *snaps == 0 || !finite_nonnegative(member_or_null(value, "mean")) ||
        !unsigned_count(member_or_null(value, "min")) ||
        !unsigned_count(member_or_null(value, "max")))
        return false;
    const double min_v = core::json_access::member_as<double>(value, "min").value_or(0.0);
    const double mean_v = core::json_access::member_as<double>(value, "mean").value_or(0.0);
    const double max_v = core::json_access::member_as<double>(value, "max").value_or(0.0);
    return min_v <= mean_v && mean_v <= max_v;
}

bool valid_diagnostic(const Json& value)
{
    if (value.is_null())
        return true;
    if (!fields(value, {"observations",
                        "bgfx_stats_snapshots",
                        "stats_scope",
                        "cpu_update_ms",
                        "cpu_submission_ms",
                        "rmlui_update_ms",
                        "rmlui_render_ms",
                        "ui_fixture_mutation_ms",
                        "engine_events_ms",
                        "engine_jobs_ms",
                        "engine_assets_ms",
                        "engine_update_ms",
                        "engine_runtime_ms",
                        "engine_layout_ms",
                        "engine_render_ms",
                        "engine_scope",
                        "rmlui_scope",
                        "ui_fixture_scope",
                        "stage_additivity",
                        "bgfx_frame_cpu_ms",
                        "bgfx_render_thread_ms",
                        "bgfx_wait_render_ms",
                        "bgfx_wait_submit_ms",
                        "gpu_execution_ms",
                        "gpu_scope",
                        "draw_calls",
                        "compute_calls",
                        "blit_calls",
                        "view_count",
                        "view_scope",
                        "resource_textures",
                        "resource_framebuffers",
                        "resource_programs"}))
        return false;
    const auto observations = core::json_access::member_as<std::uint64_t>(value, "observations");
    const auto stats_snaps =
        core::json_access::member_as<std::uint64_t>(value, "bgfx_stats_snapshots");
    if (!observations || !stats_snaps || *observations == 0)
        return false;
    for (const auto* field : {"stats_scope", "gpu_scope", "view_scope", "engine_scope",
                              "rmlui_scope", "ui_fixture_scope", "stage_additivity"}) {
        const auto str = core::json_access::member_as<std::string_view>(value, field);
        if (!str || str->empty())
            return false;
    }
    for (const auto* field :
         {"cpu_update_ms", "cpu_submission_ms", "rmlui_update_ms", "rmlui_render_ms",
          "ui_fixture_mutation_ms", "engine_events_ms", "engine_jobs_ms", "engine_assets_ms",
          "engine_update_ms", "engine_runtime_ms", "engine_layout_ms", "engine_render_ms",
          "bgfx_frame_cpu_ms", "bgfx_render_thread_ms", "bgfx_wait_render_ms",
          "bgfx_wait_submit_ms", "gpu_execution_ms"})
        if (!valid_distribution(member_or_null(value, field)))
            return false;
    for (const auto* field : {"draw_calls", "compute_calls", "blit_calls", "view_count",
                              "resource_textures", "resource_framebuffers", "resource_programs"})
        if (!valid_counter(member_or_null(value, field)))
            return false;
    return true;
}

bool is_headless_scenario(std::string_view id)
{
    return is_cpu_scenario(id) || id == "asset-source-read" || id == "asset-project-prepare" ||
           id == "video-decode";
}

bool valid_graphics(const Json& value)
{
    if (value.is_null())
        return true; // A failed or mixed-host suite may not have a graphics owner.
    if (!fields(value, {"platform", "video_driver", "renderer", "frame_path", "gpu_vendor_id",
                        "gpu_device_id", "width_pixels", "height_pixels", "browser",
                        "asset_workload", "video_decode_backend", "video_decode_fallback",
                        "video_upload_pipeline", "video_hardware_decode_confirmed"}))
        return false;
    if (!member_or_null(value, "platform").is_string() ||
        !member_or_null(value, "browser").is_string())
        return false;
    for (const auto* key : {"video_driver", "renderer", "frame_path"}) {
        const auto& v = member_or_null(value, key);
        if (!v.is_null() && !v.is_string())
            return false;
    }
    for (const auto* key :
         {"video_decode_backend", "video_decode_fallback", "video_upload_pipeline"}) {
        const auto& v = member_or_null(value, key);
        if (!v.is_null()) {
            const auto str = core::json_access::get<std::string_view>(v);
            if (!str || str->empty())
                return false;
        }
    }
    const auto& hw_confirmed = member_or_null(value, "video_hardware_decode_confirmed");
    if (!hw_confirmed.is_null() && !hw_confirmed.is_bool())
        return false;
    const auto& asset = member_or_null(value, "asset_workload");
    if (!asset.is_null()) {
        const auto platform = string_or_empty(member_or_null(value, "platform"));
        const auto manager_cache = string_or_empty(member_or_null(asset, "manager_cache"));
        const auto graphics_backend = string_or_empty(member_or_null(asset, "graphics_backend"));
        const auto expected_source = platform == "Android"      ? "SDL packaged assets"
                                     : platform == "Emscripten" ? "Web MEMFS"
                                                                : "directory source";
        if (!fields(asset, {"manager_cache", "os_page_cache", "source_backend", "graphics_backend",
                            "gpu_upload_execution_ms"}) ||
            (manager_cache != "warm" && manager_cache != "cold") ||
            string_or_empty(member_or_null(asset, "os_page_cache")) != "uncontrolled" ||
            string_or_empty(member_or_null(asset, "source_backend")) != expected_source ||
            (graphics_backend != "none" && graphics_backend != "production Renderer/bgfx") ||
            !member_or_null(asset, "gpu_upload_execution_ms").is_null())
            return false;
    }
    for (const auto* key : {"gpu_vendor_id", "gpu_device_id", "width_pixels", "height_pixels"}) {
        const auto& v = member_or_null(value, key);
        if (!v.is_null() && !core::json_access::get<std::int64_t>(v))
            return false;
    }
    return true;
}

std::string text_field(const Json& object, const char* key)
{
    const auto* value = core::json_access::member(object, key);
    if (!value)
        return "<unavailable>";
    return value->is_null() ? "<unavailable>" : core::json_access::dump(*value);
}

void mismatch(ReportComparison& result, const char* what, const Json& left, const Json& right,
              const char* field)
{
    if (text_field(left, field) == text_field(right, field))
        return;
    result.controlled = false;
    result.warnings.emplace_back(std::string(what) + " differs: " + text_field(left, field) +
                                 " vs " + text_field(right, field));
}

const Json* by_id(const Json& scenarios, const std::string& id)
{
    for (const auto& scenario : scenarios.array_range())
        if (string_or_empty(member_or_null(scenario, "id")) == id)
            return &scenario;
    return nullptr;
}

void add_metric(ReportComparison& result, const std::string& scenario, const char* name,
                const Json& left, const Json& right, const char* field)
{
    if (left.is_null() || right.is_null())
        return;
    const double a = core::json_access::member_as<double>(left, field).value_or(0.0);
    const double b = core::json_access::member_as<double>(right, field).value_or(0.0);
    ComparisonMetric metric;
    metric.scenario = scenario;
    metric.name = name;
    metric.baseline = a;
    metric.candidate = b;
    metric.delta = b - a;
    if (a != 0.0)
        metric.percent = 100.0 * (b - a) / a;
    metric.baseline_stddev =
        core::json_access::member_as<double>(left, "standard_deviation_ms").value_or(0.0);
    metric.candidate_stddev =
        core::json_access::member_as<double>(right, "standard_deviation_ms").value_or(0.0);
    metric.baseline_samples =
        core::json_access::member_as<std::uint64_t>(left, "samples").value_or(0);
    metric.candidate_samples =
        core::json_access::member_as<std::uint64_t>(right, "samples").value_or(0);
    result.metrics.push_back(std::move(metric));
}

bool valid_name(const std::string& name)
{
    return !name.empty() && name.size() <= 64 &&
           std::none_of(name.begin(), name.end(),
                        [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; });
}
} // namespace

bool decode_imported_report(std::string_view source, std::string name, ImportedReport& report,
                            std::string& error)
{
    if (source.size() > 16 * 1024 * 1024) {
        error = "report exceeds 16 MiB import limit";
        return false;
    }
    const auto parsed = core::json_access::parse(source);
    if (!parsed) {
        error = "invalid or unsupported benchmark result V1";
        return false;
    }
    const Json& root = *parsed;
    const auto& build = member_or_null(root, "build");
    const auto& timing = member_or_null(root, "timing");
    const auto& outcome = member_or_null(root, "outcome");
    const auto& scenarios = member_or_null(root, "scenarios");
    const auto& capacity_search = member_or_null(root, "capacity_search");
    if (!fields(root, {"format", "version", "configuration", "build", "graphics", "timing",
                       "outcome", "scenarios", "capacity_search"}) ||
        root.size() != 9 ||
        string_or_empty(member_or_null(root, "format")) != "noveltea.benchmark.result" ||
        core::json_access::member_as<std::int64_t>(root, "version") !=
            std::optional<std::int64_t>{1} ||
        !build.is_object() || !timing.is_object() || !outcome.is_string() ||
        !scenarios.is_array() || (!capacity_search.is_null() && !capacity_search.is_object())) {
        error = "invalid or unsupported benchmark result V1";
        return false;
    }
    const auto outcome_allowed = [](const Json& value) {
        const auto text = string_or_empty(value);
        return text == "complete" || text == "partial" || text == "failed" || text == "cancelled";
    };
    if (!outcome_allowed(outcome)) {
        error = "unsupported benchmark suite outcome";
        return false;
    }
    const auto& root_config = member_or_null(root, "configuration");
    Options config;
    if (!decode_configuration(core::json_access::dump(root_config), config, error)) {
        error = "report configuration: " + error;
        return false;
    }
    if (!fields(build, {"revision", "type", "source_fingerprint_sha256"}) ||
        !member_or_null(build, "type").is_string() || !timing.contains("clock") ||
        !member_or_null(timing, "clock").is_string() ||
        !valid_graphics(member_or_null(root, "graphics"))) {
        error = "invalid benchmark build, clock or graphics metadata";
        return false;
    }
    std::set<std::string> ids;
    for (const auto& scenario : scenarios.array_range()) {
        const auto& sc_outcome = member_or_null(scenario, "outcome");
        const auto& sc_trials = member_or_null(scenario, "trials");
        const auto& aggregate = member_or_null(scenario, "aggregate");
        const auto& graphics = member_or_null(scenario, "graphics");
        if (!fields(scenario, {"id", "outcome", "trials", "aggregate", "graphics", "alternating",
                               "repeated"}) ||
            !member_or_null(scenario, "id").is_string() || !sc_outcome.is_string() ||
            !sc_trials.is_array() || !aggregate.is_object() || !valid_graphics(graphics) ||
            !outcome_allowed(sc_outcome)) {
            error = "invalid scenario or graphics metadata";
            return false;
        }
        const std::string id =
            core::json_access::member_as<std::string>(scenario, "id").value_or(std::string{});
        const auto sc_outcome_text = string_or_empty(sc_outcome);
        if (sc_outcome_text == "complete" && (is_asset_scenario(id) || is_video_scenario(id)) &&
            !graphics.is_object()) {
            error = "completed asset or video workload lacks backend evidence";
            return false;
        }
        if (graphics.is_object()) {
            const auto& asset = member_or_null(graphics, "asset_workload");
            if (is_asset_scenario(id) != asset.is_object() ||
                (is_asset_scenario(id) &&
                 (string_or_empty(member_or_null(asset, "manager_cache")) != config.asset_cache ||
                  string_or_empty(member_or_null(asset, "graphics_backend")) !=
                      (id == "asset-texture-realize" ? "production Renderer/bgfx" : "none"))) ||
                (!is_video_scenario(id) &&
                 (!member_or_null(graphics, "video_decode_backend").is_null() ||
                  !member_or_null(graphics, "video_decode_fallback").is_null() ||
                  !member_or_null(graphics, "video_upload_pipeline").is_null() ||
                  !member_or_null(graphics, "video_hardware_decode_confirmed").is_null()))) {
                error = "scenario backend or cache evidence contradicts its workload";
                return false;
            }
            if (is_video_scenario(id)) {
                const auto& backend = member_or_null(graphics, "video_decode_backend");
                const auto& hardware = member_or_null(graphics, "video_hardware_decode_confirmed");
                const auto& upload = member_or_null(graphics, "video_upload_pipeline");
                const auto backend_text = core::json_access::get<std::string_view>(backend);
                const auto hw_bool = core::json_access::get<bool>(hardware);
                const bool complete = sc_outcome_text == "complete";
                if ((complete && backend.is_null()) ||
                    (id == "video-decode" && !upload.is_null()) ||
                    (complete && id != "video-decode" && upload.is_null()) ||
                    (backend_text == "libvpx-vp9" && hw_bool != std::optional<bool>{false}) ||
                    ((backend_text == "nvdec-vp9" || backend_text == "va-api-vp9" ||
                      backend_text == "mediacodec-vp9" || backend_text == "mediafoundation-vp9" ||
                      backend_text == "videotoolbox-vp9") &&
                     hw_bool != std::optional<bool>{true}) ||
                    (backend.is_null() && !hardware.is_null()) ||
                    (backend_text == "browser-media-gpu" && !hardware.is_null()) ||
                    (!backend.is_null() && backend_text != "browser-media-gpu" &&
                     backend_text != "libvpx-vp9" && backend_text != "nvdec-vp9" &&
                     backend_text != "va-api-vp9" && backend_text != "mediacodec-vp9" &&
                     backend_text != "mediafoundation-vp9" && backend_text != "videotoolbox-vp9")) {
                    error = "video report lacks valid decoder or upload evidence";
                    return false;
                }
            }
        }
        const auto& suite_scenarios = quick_suite_scenarios();
        if (id.empty() || !ids.insert(id).second ||
            (!config.quick_suite && id != config.scenario) ||
            (config.quick_suite && std::find(suite_scenarios.begin(), suite_scenarios.end(), id) ==
                                       suite_scenarios.end())) {
            error = "invalid or duplicate scenario identity for reported configuration";
            return false;
        }
        const auto& agg_cadence = member_or_null(aggregate, "frame_loop_cadence_hz");
        if (!fields(aggregate, {"measured_frames", "measured_wall_seconds", "frame_loop_cadence_hz",
                                "frame_wall_ms", "cpu_operation_ms"}) ||
            !unsigned_count(member_or_null(aggregate, "measured_frames")) ||
            !finite_nonnegative(member_or_null(aggregate, "measured_wall_seconds")) ||
            (!agg_cadence.is_null() && !finite_nonnegative(agg_cadence)) ||
            !valid_distribution(member_or_null(aggregate, "frame_wall_ms")) ||
            !valid_distribution(member_or_null(aggregate, "cpu_operation_ms"))) {
            error = "invalid aggregate distribution";
            return false;
        }
        if (is_cpu_scenario(id)) {
            const auto& batch_tp = member_or_null(aggregate, "cpu_work_batches_per_second");
            if (!graphics.is_object() ||
                string_or_empty(member_or_null(graphics, "frame_path")) !=
                    "cpu-work-batch-no-presentation" ||
                !member_or_null(graphics, "renderer").is_null() ||
                !member_or_null(graphics, "video_driver").is_null() ||
                !member_or_null(graphics, "gpu_vendor_id").is_null() ||
                !member_or_null(graphics, "gpu_device_id").is_null() ||
                !member_or_null(graphics, "width_pixels").is_null() ||
                !member_or_null(graphics, "height_pixels").is_null() || !agg_cadence.is_null() ||
                !aggregate.contains("cpu_work_batches_per_second") ||
                (!batch_tp.is_null() && !finite_nonnegative(batch_tp))) {
                error = "CPU scenario requires headless batch timing metadata";
                return false;
            }
        }
        const bool alternating = !member_or_null(root_config, "alternate").is_null();
        const bool repeated = !alternating && sc_trials.size() > 1;
        const auto& sc_repeated = member_or_null(scenario, "repeated");
        const auto& sc_alternating = member_or_null(scenario, "alternating");
        if (repeated != !sc_repeated.is_null()) {
            error = "inconsistent repeated-trial summary";
            return false;
        }
        if (alternating != !sc_alternating.is_null()) {
            error = "inconsistent A/B/A summary";
            return false;
        }
        if (alternating) {
            const auto& detail = sc_alternating;
            if (!fields(detail, {"order", "baseline", "candidate", "wall_delta_percent",
                                 "cpu_delta_percent", "wall_drift_percent", "cpu_drift_percent",
                                 "warnings"}) ||
                string_or_empty(member_or_null(detail, "order")) != "A/B/A" ||
                !valid_warnings(member_or_null(detail, "warnings"))) {
                error = "invalid A/B/A reliability summary";
                return false;
            }
            for (const auto* metric : {"wall_delta_percent", "cpu_delta_percent",
                                       "wall_drift_percent", "cpu_drift_percent"}) {
                const auto& mval = member_or_null(detail, metric);
                if (!mval.is_null() && !valid_percentage(mval)) {
                    error = "invalid A/B/A percentage";
                    return false;
                }
            }
            for (const auto* arm : {"baseline", "candidate"}) {
                const auto& group = member_or_null(detail, arm);
                if (!fields(group, {"completed_trials", "trial_wall_medians_ms",
                                    "trial_cpu_medians_ms", "trial_wall_p95_ms", "trial_cpu_p95_ms",
                                    "trial_wall_p99_ms", "trial_cpu_p99_ms"}) ||
                    !unsigned_count(member_or_null(group, "completed_trials"))) {
                    error = "invalid A/B/A trial group";
                    return false;
                }
                for (const auto* key :
                     {"trial_wall_medians_ms", "trial_cpu_medians_ms", "trial_wall_p95_ms",
                      "trial_cpu_p95_ms", "trial_wall_p99_ms", "trial_cpu_p99_ms"})
                    if (!valid_distribution(member_or_null(group, key))) {
                        error = "invalid A/B/A trial distribution";
                        return false;
                    }
            }
        }
        size_t ordinal = 0;
        uint64_t completed_a = 0, completed_b = 0, frames = 0;
        double wall_seconds = 0.0;
        for (const auto& trial : sc_trials.array_range()) {
            const auto& t_outcome = member_or_null(trial, "outcome");
            const auto& t_arm = member_or_null(trial, "arm");
            const auto& t_attempts = member_or_null(trial, "interrupted_attempts");
            const auto& t_frames = member_or_null(trial, "measured_frames");
            const auto& t_wall = member_or_null(trial, "measured_wall_seconds");
            const auto& t_retries = member_or_null(trial, "interruption_retries");
            const auto& t_frame_wall = member_or_null(trial, "frame_wall_ms");
            const auto& t_cpu_op = member_or_null(trial, "cpu_operation_ms");
            const auto& t_diag = member_or_null(trial, "diagnostic");
            const auto& t_raw = member_or_null(trial, "raw_samples");
            const auto t_outcome_text = string_or_empty(t_outcome);
            if (!fields(trial, {"outcome", "arm", "interrupted_attempts", "measured_frames",
                                "measured_wall_seconds", "interruption_retries", "frame_wall_ms",
                                "cpu_operation_ms", "diagnostic", "raw_samples"}) ||
                !t_outcome.is_string() ||
                (t_outcome_text != "complete" && t_outcome_text != "failed" &&
                 t_outcome_text != "cancelled") ||
                !t_arm.is_string() ||
                string_or_empty(t_arm) != (alternating && ordinal % 3 == 1 ? "B" : "A") ||
                !t_attempts.is_array() || t_attempts.size() > kMaxInterruptionRetries ||
                !unsigned_count(t_frames) || !unsigned_count(t_retries) ||
                !valid_distribution(t_frame_wall) || !valid_distribution(t_cpu_op) ||
                !valid_raw_samples(t_raw) || !valid_diagnostic(t_diag) ||
                ((config.profile == "diagnostic" && t_outcome_text == "complete") !=
                 !t_diag.is_null())) {
                error = "invalid trial measurement";
                return false;
            }
            for (const auto& attempt : t_attempts.array_range())
                if (!fields(attempt, {"reason", "warmup_frames", "measured_frames"}) ||
                    !member_or_null(attempt, "reason").is_string() ||
                    !unsigned_count(member_or_null(attempt, "warmup_frames")) ||
                    !unsigned_count(member_or_null(attempt, "measured_frames"))) {
                    error = "invalid interrupted attempt";
                    return false;
                }
            if (t_attempts.size() != core::json_access::get<std::uint64_t>(t_retries).value_or(0)) {
                error = "inconsistent retry metadata";
                return false;
            }
            const bool complete = t_outcome_text == "complete";
            if (is_cpu_scenario(id)) {
                const auto& batch_tp = member_or_null(trial, "cpu_work_batches_per_second");
                const auto& cadence = member_or_null(trial, "frame_loop_cadence_hz");
                if (!trial.contains("cpu_work_batches_per_second") ||
                    !trial.contains("frame_loop_cadence_hz") || !cadence.is_null() ||
                    (complete != !batch_tp.is_null()) ||
                    (complete && !finite_nonnegative(batch_tp))) {
                    error = "CPU trial must report batch throughput without frame cadence";
                    return false;
                }
            }
            const uint64_t count =
                complete ? core::json_access::get<std::uint64_t>(t_frames).value_or(0) : 0;
            if ((complete && count == 0) || !count_matches(t_frame_wall, count) ||
                !count_matches(t_cpu_op, count) ||
                (!t_raw.is_null() && (t_raw.size() != count || !complete))) {
                error = "trial outcome, measured frames and sample counts disagree";
                return false;
            }
            if (complete) {
                ++(string_or_empty(t_arm) == "B" ? completed_b : completed_a);
                frames += count;
                const auto wall_val = core::json_access::get<double>(t_wall);
                if (!finite_nonnegative(t_wall) || !wall_val || *wall_val <= 0.0) {
                    error = "completed trial lacks elapsed wall time";
                    return false;
                }
                wall_seconds += *wall_val;
            }
            ++ordinal;
        }
        const uint64_t completed = completed_a + completed_b;
        const uint64_t expected = static_cast<uint64_t>(config.repeats) * (alternating ? 3u : 1u);
        if (frames != core::json_access::member_as<std::uint64_t>(aggregate, "measured_frames")
                          .value_or(frames + 1) ||
            !near_seconds(wall_seconds,
                          core::json_access::member_as<double>(aggregate, "measured_wall_seconds")
                              .value_or(-1.0)) ||
            !count_matches(member_or_null(aggregate, "frame_wall_ms"), frames) ||
            !count_matches(member_or_null(aggregate, "cpu_operation_ms"), frames) ||
            sc_trials.size() > expected ||
            (sc_outcome_text == "complete" &&
             (completed != expected || sc_trials.size() != expected)) ||
            (sc_outcome_text == "failed" && completed != 0) ||
            (sc_outcome_text == "partial" && completed == 0) ||
            (sc_outcome_text == "complete" && completed == 0)) {
            error = "scenario outcome, trials and aggregate measurements disagree";
            return false;
        }
        if (alternating && (!valid_trial_group(member_or_null(sc_alternating, "baseline"),
                                               completed_a, sc_trials, "A") ||
                            !valid_trial_group(member_or_null(sc_alternating, "candidate"),
                                               completed_b, sc_trials, "B"))) {
            error = "A/B/A completed-arm summaries disagree with trials";
            return false;
        }
        if (repeated) {
            const auto& summary = sc_repeated;
            if (!fields(summary,
                        {"trials", "wall_drift_percent", "cpu_drift_percent", "warnings"}) ||
                !valid_trial_group(member_or_null(summary, "trials"), completed_a, sc_trials,
                                   "A") ||
                !valid_percentage(member_or_null(summary, "wall_drift_percent")) ||
                !valid_percentage(member_or_null(summary, "cpu_drift_percent")) ||
                !valid_warnings(member_or_null(summary, "warnings"))) {
                error = "repeated-trial reliability summary disagrees with trials";
                return false;
            }
        }
    }
    if (string_or_empty(outcome) == "complete" && capacity_search.is_null() &&
        (scenarios.empty() ||
         !std::all_of(scenarios.array_range().begin(), scenarios.array_range().end(),
                      [](const Json& value) {
                          return string_or_empty(member_or_null(value, "outcome")) == "complete";
                      }))) {
        error = "complete suite lacks complete scenario evidence";
        return false;
    }
    report = {std::move(*parsed), std::move(name)};
    error.clear();
    return true;
}

ReportComparison compare_reports(const ImportedReport& baseline, const ImportedReport& candidate)
{
    ReportComparison result;
    const auto& a = baseline.document;
    const auto& b = candidate.document;
    const auto& ac = member_or_null(a, "configuration");
    const auto& bc = member_or_null(b, "configuration");
    Options a_options;
    Options b_options;
    std::string decode_error;
    // Imported reports were already checked against the current configuration
    // contract before reaching this point.
    (void)decode_configuration(core::json_access::dump(ac), a_options, decode_error);
    (void)decode_configuration(core::json_access::dump(bc), b_options, decode_error);
    const auto& abuild = member_or_null(a, "build");
    const auto& bbuild = member_or_null(b, "build");
    const auto& atiming = member_or_null(a, "timing");
    const auto& btiming = member_or_null(b, "timing");
    mismatch(result, "Build type", abuild, bbuild, "type");
    if (text_field(abuild, "source_fingerprint_sha256") !=
        text_field(bbuild, "source_fingerprint_sha256"))
        result.warnings.emplace_back(
            "Build source differs (expected for before/after code changes)");
    mismatch(result, "Clock", atiming, btiming, "clock");
    mismatch(result, "Timing profile", atiming, btiming, "profile");
    mismatch(result, "Clock policy", ac, bc, "clock_policy");
    mismatch(result, "A/B/A candidate configuration", ac, bc, "alternate");
    mismatch(result, "Workload version", ac, bc, "scenario_version");
    // Ignore run duration, repeats, raw-sample export and output name when
    // checking workload identity. A Quick Suite's selection is per scenario.
    const auto& aset = member_or_null(ac, "settings");
    const auto& bset = member_or_null(bc, "settings");
    for (const auto* key : {"vsync", "native_resolution", "width", "height", "capacity_dimension",
                            "capacity_target", "capacity_threshold", "capacity_mode"}) {
        // A CPU-only batch does not create a window; requested pixel dimensions have no effect.
        if (is_headless_scenario(a_options.scenario) && is_headless_scenario(b_options.scenario) &&
            (std::string_view(key) == "width" || std::string_view(key) == "height"))
            continue;
        mismatch(result, key, aset, bset, key);
    }
    const auto& ascenarios = member_or_null(a, "scenarios");
    const auto& bscenarios = member_or_null(b, "scenarios");
    for (const auto& scenario : ascenarios.array_range()) {
        const std::string id =
            core::json_access::member_as<std::string>(scenario, "id").value_or(std::string{});
        const auto* other = by_id(bscenarios, id);
        if (!other) {
            result.controlled = false;
            result.warnings.push_back("Scenario absent from candidate: " + id);
            continue;
        }
        const auto parameters_for = [&](const Json& config,
                                        const Options& options) -> std::optional<Json> {
            const auto& settings = member_or_null(config, "settings");
            if (core::json_access::member_as<bool>(settings, "quick_suite") ==
                std::optional<bool>{true}) {
                const Options reference = reference_scenario_options(options, id);
                if (const auto encoded = core::json_access::parse(encode_configuration(reference)))
                    if (const auto* params = core::json_access::member(*encoded, "parameters"))
                        return *params;
                return std::nullopt;
            }
            if (options.scenario == id)
                if (const auto* params = core::json_access::member(config, "parameters"))
                    return *params;
            return std::nullopt;
        };
        const auto a_parameters = parameters_for(ac, a_options);
        const auto b_parameters = parameters_for(bc, b_options);
        if (!a_parameters || !b_parameters) {
            result.controlled = false;
            result.warnings.push_back(id + ": workload parameters cannot be verified");
        } else if (*a_parameters != *b_parameters) {
            result.controlled = false;
            result.warnings.push_back(id + ": workload parameters differ");
        }
        const auto& sc_graphics = member_or_null(scenario, "graphics");
        const auto& ot_graphics = member_or_null(*other, "graphics");
        const Json& ag = sc_graphics.is_null() ? member_or_null(a, "graphics") : sc_graphics;
        const Json& bg = ot_graphics.is_null() ? member_or_null(b, "graphics") : ot_graphics;
        if (ag.is_null() || bg.is_null()) {
            result.controlled = false;
            result.warnings.push_back(id + ": graphics identity unavailable");
        } else {
            for (const auto* key : {"platform",
                                    "browser",
                                    "video_driver",
                                    "renderer",
                                    "frame_path",
                                    "gpu_vendor_id",
                                    "gpu_device_id",
                                    "width_pixels",
                                    "height_pixels",
                                    "ui_raster_width_pixels",
                                    "ui_raster_height_pixels",
                                    "world_raster_width_pixels",
                                    "world_raster_height_pixels",
                                    "raw_workload",
                                    "ui_render_path",
                                    "ui_reference_msaa_samples",
                                    "asset_workload",
                                    "video_decode_backend",
                                    "video_decode_fallback",
                                    "video_upload_pipeline",
                                    "video_hardware_decode_confirmed"})
                mismatch(result, (id + ": " + key).c_str(), ag, bg, key);
            // Headless CPU reports legitimately lack graphics hardware and pixel dimensions.
            // Requiring those fields would make every CPU comparison exploratory by definition.
            for (const auto* key : {"platform", "renderer", "gpu_vendor_id", "gpu_device_id",
                                    "width_pixels", "height_pixels"}) {
                if (is_headless_scenario(id) && std::string_view(key) != "platform")
                    continue;
                if (text_field(ag, key) == "<unavailable>" || text_field(ag, key) == "null" ||
                    text_field(bg, key) == "<unavailable>" || text_field(bg, key) == "null") {
                    result.controlled = false;
                    result.warnings.push_back(id + ": " + key +
                                              " unavailable; cannot verify parity");
                }
            }
        }
        if (is_video_scenario(id) && ag.is_object() && bg.is_object() &&
            (member_or_null(ag, "video_hardware_decode_confirmed").is_null() ||
             member_or_null(bg, "video_hardware_decode_confirmed").is_null())) {
            result.controlled = false;
            result.warnings.push_back(id + ": hardware decoder identity is unverified");
        }
        if (string_or_empty(member_or_null(scenario, "outcome")) != "complete" ||
            string_or_empty(member_or_null(*other, "outcome")) != "complete") {
            result.controlled = false;
            result.warnings.push_back(id + ": incomplete scenario; metrics may be unavailable");
        }
        for (const auto* label : {"baseline", "candidate"}) {
            const auto& measured = std::string_view(label) == "baseline" ? scenario : *other;
            for (const auto& trial : member_or_null(measured, "trials").array_range()) {
                if (core::json_access::member_as<std::uint64_t>(trial, "interruption_retries")
                        .value_or(0) > 0) {
                    result.warnings.push_back(id + ": " + label +
                                              " required interruption recovery / fresh warmup");
                    break;
                }
            }
        }
        // A/B/A aggregate mixes two different workloads and must never be compared.
        const auto& sc_alt = member_or_null(scenario, "alternating");
        const auto& ot_alt = member_or_null(*other, "alternating");
        if (!sc_alt.is_null() || !ot_alt.is_null()) {
            const auto warn_arm = [&](const Json& source, const char* label) {
                const auto& detail = member_or_null(source, "alternating");
                if (detail.is_null())
                    return;
                for (const auto& warning : member_or_null(detail, "warnings").array_range()) {
                    result.warnings.push_back(id + ": " + label + " A/B/A: " +
                                              core::json_access::get_or<std::string>(warning, {}));
                    result.controlled = false;
                }
                for (const auto* drift : {"wall_drift_percent", "cpu_drift_percent"}) {
                    const auto drift_val = core::json_access::member_as<double>(detail, drift);
                    if (drift_val && std::abs(*drift_val) > 10.0) {
                        result.controlled = false;
                        result.warnings.push_back(id + ": " + label + " " + drift + " exceeds 10%");
                    }
                }
            };
            warn_arm(scenario, "baseline");
            warn_arm(*other, "candidate");
            if (sc_alt.is_null() || ot_alt.is_null()) {
                result.controlled = false;
                result.warnings.push_back(id + ": A/B/A and ordinary runs cannot be compared");
                continue;
            }
            for (const auto* arm : {"baseline", "candidate"}) {
                const auto& sc_arm = member_or_null(sc_alt, arm);
                const auto& ot_arm = member_or_null(ot_alt, arm);
                for (const auto* metric :
                     {"trial_wall_medians_ms", "trial_cpu_medians_ms", "trial_wall_p95_ms",
                      "trial_cpu_p95_ms", "trial_wall_p99_ms", "trial_cpu_p99_ms"}) {
                    const auto& left = member_or_null(sc_arm, metric);
                    const auto& right = member_or_null(ot_arm, metric);
                    for (const auto* field : {"mean_ms", "p50_ms", "p95_ms", "p99_ms"})
                        add_metric(result, id,
                                   (std::string(arm) + "." + metric + "." + field).c_str(), left,
                                   right, field);
                }
            }
            continue;
        }
        const auto warn_repeated = [&](const Json& source, const char* label) {
            const auto& detail = member_or_null(source, "repeated");
            if (detail.is_null())
                return;
            for (const auto& warning : member_or_null(detail, "warnings").array_range()) {
                result.warnings.push_back(id + ": " + label + " repeated trials: " +
                                          core::json_access::get_or<std::string>(warning, {}));
                result.controlled = false;
            }
        };
        warn_repeated(scenario, "baseline");
        warn_repeated(*other, "candidate");
        const auto& sc_agg = member_or_null(scenario, "aggregate");
        const auto& ot_agg = member_or_null(*other, "aggregate");
        for (const auto* key : {"frame_wall_ms", "cpu_operation_ms"}) {
            const auto& left = member_or_null(sc_agg, key);
            const auto& right = member_or_null(ot_agg, key);
            for (const auto* field : {"mean_ms", "p50_ms", "p95_ms", "p99_ms"})
                add_metric(result, id, std::string(key).append(".").append(field).c_str(), left,
                           right, field);
            if (!left.is_null() && !right.is_null()) {
                const auto noisy = [](const Json& v) {
                    const double mean =
                        core::json_access::member_as<double>(v, "mean_ms").value_or(0.0);
                    const double stddev =
                        core::json_access::member_as<double>(v, "standard_deviation_ms")
                            .value_or(0.0);
                    return mean > 0.0 && stddev / mean > 0.15;
                };
                if (noisy(left) || noisy(right))
                    result.warnings.push_back(id + ": high variability in " + key +
                                              " (stddev exceeds 15% of mean)");
            }
        }
    }
    for (const auto& scenario : bscenarios.array_range()) {
        const std::string id =
            core::json_access::member_as<std::string>(scenario, "id").value_or(std::string{});
        if (!by_id(ascenarios, id)) {
            result.controlled = false;
            result.warnings.push_back("Scenario absent from baseline: " + id);
        }
    }
    if (result.metrics.empty()) {
        result.controlled = false;
        result.warnings.emplace_back("No matching completed metric distributions");
    }
    return result;
}

std::string encode_dashboard_preferences(const DashboardPreferences& state)
{
    Json presets = Json::array();
    for (const auto& preset : state.presets) {
        auto parsed_config = core::json_access::parse(encode_configuration(preset.configuration));
        presets.push_back(Json::object(
            {{"name", preset.name},
             {"configuration", parsed_config ? std::move(*parsed_config) : Json::null()}}));
    }
    auto last_config = core::json_access::parse(encode_configuration(state.last_configuration));
    return core::json_access::dump_pretty(
        Json::object({{"format", "noveltea.benchmark.dashboard-state"},
                      {"version", 1},
                      {"last_configuration", last_config ? std::move(*last_config) : Json::null()},
                      {"presets", std::move(presets)}}),
        2);
}

bool decode_dashboard_preferences(std::string_view source, DashboardPreferences& preferences,
                                  std::string& error)
{
    if (source.size() > 2 * 1024 * 1024) {
        error = "saved dashboard settings exceed 2 MiB";
        return false;
    }
    const auto parsed = core::json_access::parse(source);
    if (!parsed) {
        error = "invalid or unsupported dashboard state V1";
        return false;
    }
    const Json& root = *parsed;
    const auto& presets = member_or_null(root, "presets");
    if (!fields(root, {"format", "version", "last_configuration", "presets"}) || root.size() != 4 ||
        string_or_empty(member_or_null(root, "format")) != "noveltea.benchmark.dashboard-state" ||
        core::json_access::member_as<std::int64_t>(root, "version") !=
            std::optional<std::int64_t>{1} ||
        !presets.is_array() || presets.size() > 32) {
        error = "invalid or unsupported dashboard state V1";
        return false;
    }
    DashboardPreferences next;
    if (!decode_configuration(core::json_access::dump(member_or_null(root, "last_configuration")),
                              next.last_configuration, error))
        return false;
    std::set<std::string> names;
    for (const auto& value : presets.array_range()) {
        const auto name = core::json_access::member_as<std::string>(value, "name");
        if (!fields(value, {"name", "configuration"}) || value.size() != 2 || !name) {
            error = "invalid named preset";
            return false;
        }
        if (!valid_name(*name) || !names.insert(*name).second) {
            error = "invalid or duplicate preset name";
            return false;
        }
        Options config;
        if (!decode_configuration(core::json_access::dump(member_or_null(value, "configuration")),
                                  config, error)) {
            error = "preset " + *name + ": " + error;
            return false;
        }
        next.presets.push_back({*name, std::move(config)});
    }
    preferences = std::move(next);
    error.clear();
    return true;
}

} // namespace noveltea::benchmark
