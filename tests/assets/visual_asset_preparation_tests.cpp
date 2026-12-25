#include <catch2/catch_test_macros.hpp>

#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include "noveltea/core/prepared_model_codec.hpp"
#include "noveltea/jobs/cooperative_job_executor.hpp"
#include "noveltea/jobs/inline_job_executor.hpp"
#include "noveltea/jobs/sdl_thread_pool_job_executor.hpp"
#include "noveltea/text/text_asset_loader.hpp"
#include "render/bgfx/bgfx_typed_asset_loader.hpp"
#include "text/text_engine.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace noveltea;
using namespace std::chrono_literals;

assets::AssetBytes one_pixel_png()
{
    return {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
            0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00,
            0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78,
            0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99,
            0x3d, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
}

assets::AssetBytes compressible_32_pixel_png()
{
    return {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
            0x44, 0x52, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x20, 0x08, 0x06, 0x00, 0x00,
            0x00, 0x73, 0x7a, 0x7a, 0xf4, 0x00, 0x00, 0x00, 0x1a, 0x49, 0x44, 0x41, 0x54, 0x78,
            0xda, 0xed, 0xc1, 0x01, 0x01, 0x00, 0x00, 0x00, 0x82, 0x20, 0xff, 0xaf, 0x6e, 0x48,
            0x40, 0x01, 0x00, 0x00, 0x00, 0xef, 0x06, 0x10, 0x20, 0x00, 0x01, 0xc9, 0xb5, 0xc3,
            0xb1, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
}

assets::ResidencyBudget generous_budget()
{
    constexpr std::uint64_t generous = 16u * 1024u * 1024u;
    return {.source_bytes = generous,
            .prepared_cpu_bytes = generous,
            .gpu_bytes = generous,
            .audio_bytes = generous,
            .temporary_bytes = generous,
            .warm_prepared_cpu_bytes = generous,
            .warm_gpu_bytes = generous,
            .warm_audio_bytes = generous};
}

template<class Predicate> bool drive_until(jobs::InlineJobExecutor& executor, Predicate predicate)
{
    for (std::size_t iteration = 0; iteration < 1024; ++iteration) {
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
        if (predicate())
            return true;
        if (!executor.advance_one_step())
            return predicate();
    }
    return false;
}

template<class Predicate>
bool drive_until(jobs::CooperativeJobExecutor& executor, Predicate predicate)
{
    for (std::size_t iteration = 0; iteration < 1024; ++iteration) {
        executor.pump(5ms);
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
        if (predicate())
            return true;
    }
    return false;
}

template<class Predicate>
bool drive_until(jobs::SdlThreadPoolJobExecutor& executor, Predicate predicate)
{
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        executor.pump(0ns);
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
        if (predicate())
            return true;
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

void shutdown(jobs::InlineJobExecutor& executor)
{
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    REQUIRE(executor.shutdown_complete());
}

void shutdown(jobs::CooperativeJobExecutor& executor)
{
    executor.begin_shutdown();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    REQUIRE(executor.shutdown_complete());
}

void shutdown(jobs::SdlThreadPoolJobExecutor& executor)
{
    executor.begin_shutdown();
    REQUIRE(drive_until(executor, [&] { return executor.shutdown_complete(); }));
}

struct PreparationProbe {
    std::thread::id owner_thread;
    std::atomic<std::uint64_t> finalizations = 0;
    std::atomic<std::uint64_t> destructions = 0;
    std::atomic<bool> wrong_owner_thread = false;
    std::atomic<std::uint64_t> prepared_bytes = 0;
    std::thread::id source_read_thread;
};

class RecordingAssetReader final : public assets::AssetReader {
public:
    RecordingAssetReader(assets::AssetBytes bytes, std::shared_ptr<PreparationProbe> probe)
        : m_bytes(std::move(bytes)), m_probe(std::move(probe))
    {
    }

    assets::AssetResult<std::uint64_t> size() const noexcept override
    {
        return {m_bytes.size(), {}};
    }

    assets::AssetResult<std::size_t> read(void* destination, std::size_t bytes) noexcept override
    {
        m_probe->source_read_thread = std::this_thread::get_id();
        const std::size_t count = std::min(bytes, m_bytes.size() - m_offset);
        if (count != 0)
            std::memcpy(destination, m_bytes.data() + m_offset, count);
        m_offset += count;
        return {count, {}};
    }

    assets::AssetResult<void> seek(std::int64_t offset,
                                   assets::AssetSeekOrigin origin) noexcept override
    {
        std::int64_t base = 0;
        if (origin == assets::AssetSeekOrigin::Current)
            base = static_cast<std::int64_t>(m_offset);
        else if (origin == assets::AssetSeekOrigin::End)
            base = static_cast<std::int64_t>(m_bytes.size());
        const std::int64_t next = base + offset;
        if (next < 0 || static_cast<std::uint64_t>(next) > m_bytes.size()) {
            return {false,
                    {.code = std::string(assets::asset_source_error_code::seek_failed),
                     .message = "test seek is out of range",
                     .source_description = "recording-source"}};
        }
        m_offset = static_cast<std::size_t>(next);
        return {true, {}};
    }

    assets::AssetResult<std::uint64_t> tell() const noexcept override { return {m_offset, {}}; }

private:
    assets::AssetBytes m_bytes;
    std::shared_ptr<PreparationProbe> m_probe;
    std::size_t m_offset = 0;
};

class RecordingAssetSource final : public assets::AssetSource {
public:
    RecordingAssetSource(std::string path, assets::AssetBytes bytes,
                         std::shared_ptr<PreparationProbe> probe)
        : m_path(std::move(path)), m_bytes(std::move(bytes)), m_probe(std::move(probe))
    {
    }

    assets::AssetResult<assets::AssetEntryMetadata>
    stat(const assets::AssetPath& path) const override
    {
        if (!exists(path)) {
            return {std::nullopt,
                    {.code = std::string(assets::asset_source_error_code::not_found),
                     .message = "missing test asset",
                     .logical_path = path,
                     .source_description = describe()}};
        }
        return {assets::AssetEntryMetadata{.uncompressed_size = m_bytes.size(),
                                           .compressed_size = std::nullopt,
                                           .seekable = true},
                {}};
    }

    bool exists(const assets::AssetPath& path) const override
    {
        return path.relative_path() == m_path;
    }

    assets::AssetResult<assets::AssetReaderPtr> open(const assets::AssetPath& path) const override
    {
        if (!exists(path)) {
            return {std::nullopt,
                    {.code = std::string(assets::asset_source_error_code::not_found),
                     .message = "missing test asset",
                     .logical_path = path,
                     .source_description = describe()}};
        }
        return {std::make_unique<RecordingAssetReader>(m_bytes, m_probe), {}};
    }

    std::string describe() const override { return "recording-source"; }
    const char* kind() const override { return "test-recording"; }

private:
    std::string m_path;
    assets::AssetBytes m_bytes;
    std::shared_ptr<PreparationProbe> m_probe;
};

class TestModelLoader final : public assets::ModelAssetLoader,
                              public bgfx_backend::ModelPreparationOwner {
public:
    TestModelLoader(const assets::AssetManager& assets, std::shared_ptr<PreparationProbe> probe)
        : m_assets(assets), m_probe(std::move(probe))
    {
    }

    std::unique_ptr<assets::AssetPreparationTask<assets::ModelAsset>>
    create_model_preparation_task(const assets::ModelAssetRequest& request) override
    {
        return std::make_unique<bgfx_backend::ModelPreparationTask>(m_assets, *this, request);
    }

    core::Result<assets::PreparedAsset<assets::ModelAsset>, core::Diagnostics>
    finalize_model_on_owner(bgfx_backend::PreparedModelUpload prepared) noexcept override
    {
        if (std::this_thread::get_id() != m_probe->owner_thread)
            m_probe->wrong_owner_thread.store(true);
        m_probe->finalizations.fetch_add(1);
        m_probe->prepared_bytes.store(prepared.cost.prepared_cpu_bytes);
        for (auto& mesh : prepared.asset.buffers)
            for (auto& primitive : mesh)
                primitive = {71, 72};
        return core::Result<assets::PreparedAsset<assets::ModelAsset>, core::Diagnostics>::success(
            {.asset = std::move(prepared.asset),
             .cost = prepared.cost,
             .destroy_on_owner = [probe = m_probe](assets::ModelAsset&) {
                 if (std::this_thread::get_id() != probe->owner_thread)
                     probe->wrong_owner_thread.store(true);
                 probe->destructions.fetch_add(1);
             }});
    }

private:
    const assets::AssetManager& m_assets;
    std::shared_ptr<PreparationProbe> m_probe;
};

assets::AssetBytes prepared_triangle_bytes(std::size_t primitive_count = 1, bool textured = false)
{
    core::PreparedModel model;
    model.default_scene = 0;
    model.scenes = {{"main", {0}}};
    model.nodes = {{"triangle", core::identity_matrix, 0, {}}};
    core::PreparedModelPrimitive triangle;
    triangle.vertices.resize(3);
    triangle.vertices[1].position = {1, 0, 0};
    triangle.vertices[2].position = {0, 1, 0};
    triangle.indices = {0, 1, 2};
    if (textured) {
        triangle.material = 0;
        model.images.push_back({"image/png", 1, 1});
        model.materials.push_back(
            {.name = "paint", .base_color_texture = core::PreparedModelTextureSlot{0}});
    }
    model.meshes.resize(1);
    model.meshes[0].primitives.resize(primitive_count, triangle);
    const auto encoded = core::encode_prepared_model(model);
    REQUIRE(encoded);
    const auto& bytes = encoded.value();
    assets::AssetBytes result(bytes.size());
    std::memcpy(result.data(), bytes.data(), bytes.size());
    return result;
}

class TestTextureLoader final : public assets::TextureAssetLoader,
                                public bgfx_backend::TexturePreparationOwner {
public:
    TestTextureLoader(const assets::AssetManager& assets, std::shared_ptr<PreparationProbe> probe)
        : m_assets(assets), m_probe(std::move(probe))
    {
    }

    std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
    create_texture_preparation_task(const assets::TextureAssetRequest& request) override
    {
        return std::make_unique<bgfx_backend::TexturePreparationTask>(m_assets, *this, request);
    }

    core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>
    finalize_texture_on_owner(bgfx_backend::PreparedTextureUpload prepared) noexcept override
    {
        if (std::this_thread::get_id() != m_probe->owner_thread)
            m_probe->wrong_owner_thread.store(true, std::memory_order_relaxed);
        m_probe->finalizations.fetch_add(1, std::memory_order_relaxed);
        m_probe->prepared_bytes.store(prepared.bytes.size(), std::memory_order_relaxed);
        const auto alpha_bytes =
            prepared.alpha_coverage ? prepared.alpha_coverage->retained_bytes() : 0u;
        const auto mask_bytes =
            prepared.region_mask_coverage ? prepared.region_mask_coverage->retained_bytes() : 0u;
        auto probe = m_probe;
        return core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>::
            success(
                {.asset = assets::TextureAsset{.handle = 71,
                                               .path = std::move(prepared.request.path),
                                               .width = prepared.width,
                                               .height = prepared.height,
                                               .sampler = prepared.request.sampler,
                                               .mip_count = prepared.mip_count,
                                               .alpha_coverage = std::move(prepared.alpha_coverage),
                                               .region_mask_coverage =
                                                   std::move(prepared.region_mask_coverage)},
                 .cost = {.prepared_cpu_bytes = alpha_bytes + mask_bytes,
                          .gpu_bytes = prepared.bytes.size()},
                 .destroy_on_owner = [probe = std::move(probe)](assets::TextureAsset&) {
                     if (std::this_thread::get_id() != probe->owner_thread)
                         probe->wrong_owner_thread.store(true, std::memory_order_relaxed);
                     probe->destructions.fetch_add(1, std::memory_order_relaxed);
                 }});
    }

private:
    const assets::AssetManager& m_assets;
    std::shared_ptr<PreparationProbe> m_probe;
};

class TestHotspotMaskLoader final : public assets::HotspotMaskAssetLoader,
                                    public bgfx_backend::HotspotMaskPreparationOwner {
public:
    explicit TestHotspotMaskLoader(std::shared_ptr<PreparationProbe> probe)
        : m_probe(std::move(probe))
    {
    }

    std::unique_ptr<assets::AssetPreparationTask<assets::HotspotMaskAsset>>
    create_hotspot_mask_preparation_task(const assets::HotspotMaskAssetRequest& request) override
    {
        return std::make_unique<bgfx_backend::HotspotMaskPreparationTask>(*this, request);
    }

    core::Result<assets::PreparedAsset<assets::HotspotMaskAsset>, core::Diagnostics>
    finalize_hotspot_mask_on_owner(
        bgfx_backend::PreparedHotspotMaskUpload prepared) noexcept override
    {
        m_bytes = prepared.bytes;
        m_probe->finalizations.fetch_add(1, std::memory_order_relaxed);
        auto probe = m_probe;
        return core::Result<assets::PreparedAsset<assets::HotspotMaskAsset>, core::Diagnostics>::
            success({.asset = assets::HotspotMaskAsset{.owner = std::move(prepared.request.owner),
                                                       .handle = 72,
                                                       .width = prepared.request.width,
                                                       .height = prepared.request.height},
                     .cost = {.gpu_bytes = prepared.bytes.size()},
                     .destroy_on_owner = [probe = std::move(probe)](assets::HotspotMaskAsset&) {
                         probe->destructions.fetch_add(1, std::memory_order_relaxed);
                     }});
    }

    const std::vector<std::uint8_t>& bytes() const noexcept { return m_bytes; }

private:
    std::shared_ptr<PreparationProbe> m_probe;
    std::vector<std::uint8_t> m_bytes;
};

class TestShaderMaterialLoader final : public assets::ShaderProgramAssetLoader,
                                       public assets::MaterialAssetLoader,
                                       public bgfx_backend::ShaderMaterialPreparationOwner {
public:
    TestShaderMaterialLoader(const assets::AssetManager& assets,
                             std::shared_ptr<PreparationProbe> probe)
        : m_assets(assets), m_probe(std::move(probe))
    {
        m_material.id = *parse_material_id("demo/material").id;
        m_material.shader = *parse_shader_id("demo/shader").id;
        m_material.uniforms.push_back({.name = "u_amount", .value = 1.0f});
        m_material.textures.push_back(
            {.sampler = "s_source", .source = "project:/textures/source.png"});
    }

    std::unique_ptr<assets::AssetPreparationTask<assets::ShaderProgramAsset>>
    create_shader_program_preparation_task(
        const assets::ShaderProgramAssetRequest& request) override
    {
        return std::make_unique<
            bgfx_backend::ShaderMaterialPreparationTask<assets::ShaderProgramAsset>>(
            m_assets, *this, request);
    }

    std::unique_ptr<assets::AssetPreparationTask<assets::MaterialAsset>>
    create_material_preparation_task(const assets::MaterialAssetRequest& request) override
    {
        return std::make_unique<bgfx_backend::ShaderMaterialPreparationTask<assets::MaterialAsset>>(
            *this, request, m_material);
    }

    core::Result<assets::PreparedAsset<assets::ShaderProgramAsset>, core::Diagnostics>
    finalize_shader_program_on_owner(bgfx_backend::PreparedShaderProgram prepared) noexcept override
    {
        owner_finalize(prepared.vertex_bytes.size() + prepared.fragment_bytes.size());
        auto probe = m_probe;
        return core::Result<assets::PreparedAsset<assets::ShaderProgramAsset>, core::Diagnostics>::
            success({.asset =
                         assets::ShaderProgramAsset{
                             .handle = 72, .key = std::move(prepared.request.resolution.key)},
                     .cost = {.gpu_bytes =
                                  prepared.vertex_bytes.size() + prepared.fragment_bytes.size()},
                     .destroy_on_owner = [probe = std::move(probe)](assets::ShaderProgramAsset&) {
                         probe->destructions.fetch_add(1, std::memory_order_relaxed);
                     }});
    }

    core::Result<assets::PreparedAsset<assets::MaterialAsset>, core::Diagnostics>
    finalize_material_on_owner(assets::MaterialAssetRequest request, MaterialDefinition material,
                               std::uint64_t prepared_cpu_bytes) noexcept override
    {
        owner_finalize(prepared_cpu_bytes);
        auto* definition = new MaterialDefinition(std::move(material));
        auto probe = m_probe;
        return core::Result<assets::PreparedAsset<assets::MaterialAsset>, core::Diagnostics>::
            success({.asset = assets::MaterialAsset{.definition = definition,
                                                    .id = std::move(request.id)},
                     .cost = {.prepared_cpu_bytes = prepared_cpu_bytes},
                     .destroy_on_owner = [probe = std::move(probe)](assets::MaterialAsset& asset) {
                         delete asset.definition;
                         asset.definition = nullptr;
                         probe->destructions.fetch_add(1, std::memory_order_relaxed);
                     }});
    }

private:
    void owner_finalize(std::uint64_t bytes) noexcept
    {
        if (std::this_thread::get_id() != m_probe->owner_thread)
            m_probe->wrong_owner_thread.store(true, std::memory_order_relaxed);
        m_probe->finalizations.fetch_add(1, std::memory_order_relaxed);
        m_probe->prepared_bytes.fetch_add(bytes, std::memory_order_relaxed);
    }

    const assets::AssetManager& m_assets;
    std::shared_ptr<PreparationProbe> m_probe;
    MaterialDefinition m_material;
};

class TestFontLoader final : public assets::FontAssetLoader,
                             public text::FontSourcePreparationOwner {
public:
    TestFontLoader(const assets::AssetManager& assets, std::shared_ptr<PreparationProbe> probe)
        : m_assets(assets), m_probe(std::move(probe))
    {
    }

    std::unique_ptr<assets::AssetPreparationTask<assets::FontAsset>>
    create_font_preparation_task(const assets::FontAssetRequest& request) override
    {
        FontFamilyDesc family;
        family.alias = request.alias;
        family.regular = FontDesc{.asset_path = "project:/fonts/regular.ttf"};
        family.bold = FontDesc{.asset_path = "project:/fonts/bold.ttf"};
        return std::make_unique<text::FontSourcePreparationTask>(m_assets, *this, request,
                                                                 std::move(family));
    }

    core::Result<assets::PreparedAsset<assets::FontAsset>, core::Diagnostics>
    finalize_font_source_on_owner(assets::FontAssetRequest request,
                                  text::PreparedFontSource prepared) noexcept override
    {
        if (std::this_thread::get_id() != m_probe->owner_thread)
            m_probe->wrong_owner_thread.store(true, std::memory_order_relaxed);
        m_probe->finalizations.fetch_add(1, std::memory_order_relaxed);
        const auto bytes = prepared.total_source_bytes();
        m_probe->prepared_bytes.store(bytes, std::memory_order_relaxed);
        auto probe = m_probe;
        return core::Result<assets::PreparedAsset<assets::FontAsset>, core::Diagnostics>::success(
            {.asset = assets::FontAsset{.face = FontHandle{73},
                                        .family = FontFamilyHandle{74},
                                        .resolved_alias = std::move(request.alias),
                                        .requested_style = request.style},
             .cost = {.source_bytes = bytes},
             .destroy_on_owner = [probe = std::move(probe)](assets::FontAsset&) {
                 probe->destructions.fetch_add(1, std::memory_order_relaxed);
             }});
    }

private:
    const assets::AssetManager& m_assets;
    std::shared_ptr<PreparationProbe> m_probe;
};

template<class Executor> void run_texture_executor_contract(Executor& executor)
{
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();
    core::AssetTelemetryRecorder telemetry(256);
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget(), &telemetry,
                                                                     executor.mode());

    {
        assets::AssetManager manager;
        auto source =
            std::make_shared<RecordingAssetSource>("textures/one.png", one_pixel_png(), probe);
        manager.mount("project", source);
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency, &telemetry));

        const assets::TextureAssetRequest request{
            .path = "project:/textures/one.png",
            .sampler = MaterialTextureSampler::ClampLinear,
            .retain_alpha_coverage = true,
        };
        auto requested = manager.request_texture(request, assets::AssetRequestReason::Demand);
        REQUIRE(requested);
        auto handle = std::move(requested).value();
        REQUIRE(drive_until(executor,
                            [&] { return handle.state() == assets::AssetRequestState::Ready; }));
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
        CHECK_FALSE(probe->wrong_owner_thread.load(std::memory_order_relaxed));
        CHECK(probe->prepared_bytes.load(std::memory_order_relaxed) == 4);
        if (executor.mode() == jobs::JobExecutionMode::Threaded)
            CHECK(probe->source_read_thread != probe->owner_thread);
        else
            CHECK(probe->source_read_thread == probe->owner_thread);

        auto lease = std::move(handle).take_ready();
        REQUIRE(lease);
        CHECK((*lease)->width == 1);
        CHECK((*lease)->height == 1);
        CHECK((*lease)->mip_count == 1);
        REQUIRE((*lease)->alpha_coverage);
        CHECK((*lease)->alpha_coverage->occupancy_bits.size() == 1);
        CHECK(assets::texture_alpha_coverage_contains(*(*lease)->alpha_coverage, 0.0f, 0.0f));
        CHECK(assets::texture_alpha_coverage_contains(*(*lease)->alpha_coverage, 1.0f, 1.0f));
        CHECK_FALSE(assets::texture_alpha_coverage_contains(
            *(*lease)->alpha_coverage, std::numeric_limits<float>::infinity(), 0.0f));
        const auto cache_key = lease->cache_key();
        lease->reset();
        CHECK(
            residency->evict_on_owner(cache_key, assets::ResidencyEvictionReason::BudgetPressure));
        CHECK(probe->destructions.load(std::memory_order_relaxed) == 1);

        auto reload_result = manager.request_texture(request, assets::AssetRequestReason::Demand);
        REQUIRE(reload_result);
        auto reload = std::move(reload_result).value();
        REQUIRE(drive_until(executor,
                            [&] { return reload.state() == assets::AssetRequestState::Ready; }));
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 2);
        auto reloaded_lease = std::move(reload).take_ready();
        REQUIRE(reloaded_lease);
        reloaded_lease->reset();
        CHECK(residency->evict_on_owner(
            assets::make_texture_cache_key(request, manager.source_generation_on_owner()),
            assets::ResidencyEvictionReason::ExplicitRelease));

        const auto snapshot = telemetry.snapshot_on_owner();
        CHECK(snapshot.aggregates.compressed_bytes_read == one_pixel_png().size() * 2u);
        CHECK(snapshot.aggregates.uncompressed_bytes_read == one_pixel_png().size() * 2u);
        CHECK(snapshot.aggregates.source_read_duration > 0ns);
        CHECK(snapshot.aggregates.preparation_duration > 0ns);
        CHECK(snapshot.aggregates.owner_finalization_duration > 0ns);
        CHECK(snapshot.memory.high_water.gpu_bytes >= 4);
        CHECK(snapshot.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::ReloadedAfterEviction)] == 1);
        const auto source_event = std::find_if(
            snapshot.retained_events.begin(), snapshot.retained_events.end(),
            [](const auto& event) {
                return event.kind == core::AssetTelemetryEventKind::SourceReadCompleted;
            });
        REQUIRE(source_event != snapshot.retained_events.end());
        CHECK(source_event->execution_mode == executor.mode());
        CHECK(source_event->compressed_bytes == one_pixel_png().size());
        CHECK(source_event->uncompressed_bytes == one_pixel_png().size());
    }
    shutdown(executor);
}

template<class Executor> void run_texture_capability_enrichment_contract(Executor& executor)
{
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget(), nullptr,
                                                                     executor.mode());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();

    {
        assets::AssetManager manager;
        auto source =
            std::make_shared<RecordingAssetSource>("textures/one.png", one_pixel_png(), probe);
        manager.mount("project", source);
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency));

        const assets::TextureAssetRequest weak{.path = "project:/textures/one.png",
                                               .sampler = MaterialTextureSampler::ClampLinear};
        auto weak_result = manager.request_texture(weak, assets::AssetRequestReason::Demand);
        REQUIRE(weak_result);
        auto weak_handle = std::move(weak_result).value();
        REQUIRE(drive_until(
            executor, [&] { return weak_handle.state() == assets::AssetRequestState::Ready; }));
        auto weak_lease = std::move(weak_handle).take_ready();
        REQUIRE(weak_lease);
        REQUIRE_FALSE((*weak_lease)->alpha_coverage);

        auto strong = weak;
        strong.retain_alpha_coverage = true;
        auto strong_result = manager.request_texture(strong, assets::AssetRequestReason::Demand);
        REQUIRE(strong_result);
        auto strong_handle = std::move(strong_result).value();
        REQUIRE(drive_until(
            executor, [&] { return strong_handle.state() == assets::AssetRequestState::Ready; }));
        auto strong_lease = std::move(strong_handle).take_ready();
        REQUIRE(strong_lease);

        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
        CHECK(strong_lease->cache_key() == weak_lease->cache_key());
        CHECK((*strong_lease)->handle == (*weak_lease)->handle);
        REQUIRE((*strong_lease)->alpha_coverage);
        REQUIRE((*weak_lease)->alpha_coverage);
        const auto accounting = residency->accounting_on_owner().current;
        CHECK(accounting.gpu_bytes == 4);
        CHECK(accounting.prepared_cpu_bytes == 1);
    }
    shutdown(executor);
}

TEST_CASE("Texture preparation task obeys inline cooperative and threaded executor contracts",
          "[assets][residency-matrix][telemetry-matrix]")
{
    SECTION("inline")
    {
        jobs::InlineJobExecutor executor;
        run_texture_executor_contract(executor);
    }
    SECTION("cooperative")
    {
        jobs::CooperativeJobExecutor executor;
        run_texture_executor_contract(executor);
    }
    SECTION("SDL thread pool")
    {
        jobs::SdlThreadPoolJobExecutor executor(1);
        run_texture_executor_contract(executor);
    }
}

TEST_CASE("Texture capability enrichment is cooperative and threaded executor independent",
          "[assets][texture-alpha][capabilities][residency-matrix]")
{
    SECTION("cooperative")
    {
        jobs::CooperativeJobExecutor executor;
        run_texture_capability_enrichment_contract(executor);
    }
    SECTION("SDL thread pool")
    {
        jobs::SdlThreadPoolJobExecutor executor(1);
        run_texture_capability_enrichment_contract(executor);
    }
}

TEST_CASE("Stronger texture capability joins compatible preparation before it freezes",
          "[assets][texture-alpha][capabilities]")
{
    jobs::InlineJobExecutor executor;
    core::AssetTelemetryRecorder telemetry(128);
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget(), &telemetry,
                                                                     executor.mode());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();

    {
        assets::AssetManager manager;
        auto source =
            std::make_shared<RecordingAssetSource>("textures/one.png", one_pixel_png(), probe);
        manager.mount("project", source);
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency, &telemetry));

        const assets::TextureAssetRequest weak{.path = "project:/textures/one.png",
                                               .sampler = MaterialTextureSampler::ClampLinear};
        auto weak_result = manager.request_texture(weak, assets::AssetRequestReason::Demand);
        REQUIRE(weak_result);
        auto weak_handle = std::move(weak_result).value();

        REQUIRE(executor.advance_one_step());

        auto strong = weak;
        strong.retain_alpha_coverage = true;
        auto strong_result = manager.request_texture(strong, assets::AssetRequestReason::Demand);
        REQUIRE(strong_result);
        auto strong_handle = std::move(strong_result).value();

        REQUIRE(drive_until(executor, [&] {
            return weak_handle.state() == assets::AssetRequestState::Ready &&
                   strong_handle.state() == assets::AssetRequestState::Ready;
        }));
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);

        auto weak_lease = std::move(weak_handle).take_ready();
        auto strong_lease = std::move(strong_handle).take_ready();
        REQUIRE(weak_lease);
        REQUIRE(strong_lease);
        CHECK(weak_lease->cache_key() == strong_lease->cache_key());
        CHECK((*weak_lease)->handle == (*strong_lease)->handle);
        REQUIRE((*strong_lease)->alpha_coverage);
        CHECK(
            assets::texture_alpha_coverage_contains(*(*strong_lease)->alpha_coverage, 0.0f, 0.0f));
        const auto telemetry_snapshot = telemetry.snapshot_on_owner();
        CHECK(telemetry_snapshot.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::CapabilityJoined)] == 1);
    }
    shutdown(executor);
}

TEST_CASE("Resident texture gains stronger alpha capability without another GPU finalization",
          "[assets][texture-alpha][capabilities]")
{
    jobs::InlineJobExecutor executor;
    core::AssetTelemetryRecorder telemetry(128);
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget(), &telemetry,
                                                                     executor.mode());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();

    {
        assets::AssetManager manager;
        auto source =
            std::make_shared<RecordingAssetSource>("textures/one.png", one_pixel_png(), probe);
        manager.mount("project", source);
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency, &telemetry));

        const assets::TextureAssetRequest weak{.path = "project:/textures/one.png",
                                               .sampler = MaterialTextureSampler::ClampLinear};
        auto weak_result = manager.request_texture(weak, assets::AssetRequestReason::Demand);
        REQUIRE(weak_result);
        auto weak_handle = std::move(weak_result).value();
        REQUIRE(drive_until(
            executor, [&] { return weak_handle.state() == assets::AssetRequestState::Ready; }));
        auto weak_lease = std::move(weak_handle).take_ready();
        REQUIRE(weak_lease);
        CHECK_FALSE((*weak_lease)->alpha_coverage);
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);

        auto strong = weak;
        strong.retain_alpha_coverage = true;
        auto strong_result = manager.request_texture(strong, assets::AssetRequestReason::Demand);
        REQUIRE(strong_result);
        auto strong_handle = std::move(strong_result).value();
        CHECK(strong_handle.state() == assets::AssetRequestState::Pending);
        REQUIRE(drive_until(
            executor, [&] { return strong_handle.state() == assets::AssetRequestState::Ready; }));

        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
        auto strong_lease = std::move(strong_handle).take_ready();
        REQUIRE(strong_lease);
        CHECK(strong_lease->cache_key() == weak_lease->cache_key());
        CHECK((*strong_lease)->handle == (*weak_lease)->handle);
        REQUIRE((*strong_lease)->alpha_coverage);
        REQUIRE((*weak_lease)->alpha_coverage);
        CHECK(
            assets::texture_alpha_coverage_contains(*(*strong_lease)->alpha_coverage, 0.0f, 0.0f));
        const auto accounting = residency->accounting_on_owner().current;
        CHECK(accounting.gpu_bytes == 4);
        CHECK(accounting.prepared_cpu_bytes == 1);
        const auto telemetry_snapshot = telemetry.snapshot_on_owner();
        CHECK(telemetry_snapshot.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::CapabilityEnriched)] == 1);
    }
    shutdown(executor);
}

TEST_CASE("Strong texture prefetch enriches compatible weak residency in place",
          "[assets][texture-alpha][capabilities][prefetch]")
{
    jobs::InlineJobExecutor executor;
    core::AssetTelemetryRecorder telemetry(128);
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget(), &telemetry,
                                                                     executor.mode());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();

    {
        assets::AssetManager manager;
        auto source =
            std::make_shared<RecordingAssetSource>("textures/one.png", one_pixel_png(), probe);
        manager.mount("project", source);
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency, &telemetry));

        const assets::TextureAssetRequest weak{.path = "project:/textures/one.png",
                                               .sampler = MaterialTextureSampler::ClampLinear};
        auto weak_result = manager.request_texture(weak, assets::AssetRequestReason::Demand);
        REQUIRE(weak_result);
        auto weak_handle = std::move(weak_result).value();
        REQUIRE(drive_until(
            executor, [&] { return weak_handle.state() == assets::AssetRequestState::Ready; }));
        auto weak_lease = std::move(weak_handle).take_ready();
        REQUIRE(weak_lease);
        REQUIRE_FALSE((*weak_lease)->alpha_coverage);

        auto generation = manager.create_prefetch_generation_on_owner();
        REQUIRE(generation);
        auto strong = weak;
        strong.retain_alpha_coverage = true;
        auto prefetched = manager.prefetch_texture(strong, *generation.value_if());
        REQUIRE(prefetched);
        auto ticket = std::move(prefetched).value();
        REQUIRE(drive_until(executor, [&] { return (*weak_lease)->alpha_coverage.has_value(); }));

        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
        REQUIRE((*weak_lease)->alpha_coverage);
        CHECK(assets::texture_alpha_coverage_contains(*(*weak_lease)->alpha_coverage, 0.0f, 0.0f));
        const auto accounting = residency->accounting_on_owner().current;
        CHECK(accounting.gpu_bytes == 4);
        CHECK(accounting.prepared_cpu_bytes == 1);
        const auto telemetry_snapshot = telemetry.snapshot_on_owner();
        CHECK(telemetry_snapshot.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::CapabilityEnriched)] == 1);
        ticket.cancel();
    }
    shutdown(executor);
}

TEST_CASE("Demand promotes an in-flight texture capability prefetch enrichment",
          "[assets][texture-alpha][capabilities][prefetch][priority]")
{
    jobs::InlineJobExecutor executor;
    core::AssetTelemetryRecorder telemetry(128);
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget(), &telemetry,
                                                                     executor.mode());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();

    {
        assets::AssetManager manager;
        auto source =
            std::make_shared<RecordingAssetSource>("textures/one.png", one_pixel_png(), probe);
        manager.mount("project", source);
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency, &telemetry));

        const assets::TextureAssetRequest weak{.path = "project:/textures/one.png",
                                               .sampler = MaterialTextureSampler::ClampLinear};
        auto weak_result = manager.request_texture(weak, assets::AssetRequestReason::Startup);
        REQUIRE(weak_result);
        auto weak_handle = std::move(weak_result).value();
        REQUIRE(drive_until(
            executor, [&] { return weak_handle.state() == assets::AssetRequestState::Ready; }));
        auto weak_lease = std::move(weak_handle).take_ready();
        REQUIRE(weak_lease);
        REQUIRE_FALSE((*weak_lease)->alpha_coverage);

        auto strong = weak;
        strong.retain_alpha_coverage = true;
        auto generation = manager.create_prefetch_generation_on_owner();
        REQUIRE(generation);
        auto prefetched = manager.prefetch_texture(strong, *generation.value_if());
        REQUIRE(prefetched);
        auto ticket = std::move(prefetched).value();

        auto demanded = manager.request_texture(strong, assets::AssetRequestReason::Demand);
        REQUIRE(demanded);
        auto demand = std::move(demanded).value();
        CHECK(demand.state() == assets::AssetRequestState::Pending);

        const auto joined = telemetry.snapshot_on_owner();
        CHECK(joined.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::PriorityPromoted)] == 1);
        CHECK(joined.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::PrefetchLate)] == 1);

        REQUIRE(drive_until(executor,
                            [&] { return demand.state() == assets::AssetRequestState::Ready; }));
        auto strong_lease = std::move(demand).take_ready();
        REQUIRE(strong_lease);
        REQUIRE((*strong_lease)->alpha_coverage);
        CHECK((*strong_lease)->handle == (*weak_lease)->handle);
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
        ticket.cancel();
    }
    shutdown(executor);
}

TEST_CASE("Explicit mask residency retains decoded channels without upgrading visual textures",
          "[assets][region-mask]")
{
    bool large = false;
    SECTION("single texel") {}
    SECTION("retained block summaries") { large = true; }
    jobs::InlineJobExecutor executor;
    core::AssetTelemetryRecorder telemetry(128);
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget(), &telemetry,
                                                                     executor.mode());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();
    {
        assets::AssetManager manager;
        auto source = std::make_shared<RecordingAssetSource>(
            "textures/one.png", large ? compressible_32_pixel_png() : one_pixel_png(), probe);
        manager.mount("project", source);
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency, &telemetry));
        const assets::TextureAssetRequest visual{.path = "project:/textures/one.png",
                                                 .sampler = MaterialTextureSampler::ClampNearest};
        auto mask = visual;
        mask.retain_region_mask_coverage = true;
        auto visual_request = manager.request_texture(visual, assets::AssetRequestReason::Demand);
        REQUIRE(visual_request);
        auto mask_request = manager.request_texture(mask, assets::AssetRequestReason::Demand);
        REQUIRE(mask_request);
        auto visual_handle = std::move(visual_request).value();
        auto mask_handle = std::move(mask_request).value();
        REQUIRE(drive_until(executor, [&] {
            return visual_handle.state() == assets::AssetRequestState::Ready &&
                   mask_handle.state() == assets::AssetRequestState::Ready;
        }));
        auto visual_lease = std::move(visual_handle).take_ready();
        auto mask_lease = std::move(mask_handle).take_ready();
        REQUIRE(visual_lease);
        REQUIRE(mask_lease);
        CHECK_FALSE((*visual_lease)->region_mask_coverage);
        REQUIRE((*mask_lease)->region_mask_coverage);
        CHECK((*mask_lease)->region_mask_coverage->valid());
        CHECK(bool((*mask_lease)->region_mask_coverage->spatial_index) == large);
        CHECK(visual_lease->cache_key() != mask_lease->cache_key());
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 2);
        const auto cost = residency->accounting_on_owner().current;
        CHECK(cost.gpu_bytes == (large ? 8u * 32u * 32u : 8u));
        CHECK(cost.prepared_cpu_bytes == (*mask_lease)->region_mask_coverage->retained_bytes());
    }
    shutdown(executor);
}

TEST_CASE("Texture alpha coverage sampling uses exact fixed bit layout and clamped UVs",
          "[assets][texture-alpha]")
{
    const assets::TextureAlphaCoverage coverage{
        .width = 10,
        .height = 2,
        .row_stride_bytes = 2,
        .occupancy_bits = {0b00000001, 0b00000001, 0b00000000, 0b00000010},
    };

    CHECK(assets::texture_alpha_coverage_contains(coverage, 0.0f, 0.0f));
    CHECK_FALSE(assets::texture_alpha_coverage_contains(coverage, 0.1f, 0.0f));
    CHECK(assets::texture_alpha_coverage_contains(coverage, 0.8f, 0.0f));
    CHECK(assets::texture_alpha_coverage_contains(coverage, 1.0f, 1.0f));
    CHECK(assets::texture_alpha_coverage_contains(coverage, 2.0f, 2.0f));
    CHECK(assets::texture_alpha_coverage_contains(coverage, -1.0f, -1.0f));
    CHECK_FALSE(assets::texture_alpha_coverage_contains(
        coverage, std::numeric_limits<float>::quiet_NaN(), 0.0f));

    auto malformed = coverage;
    malformed.row_stride_bytes = 1;
    CHECK_FALSE(assets::texture_alpha_coverage_contains(malformed, 0.0f, 0.0f));

    const assets::TextureAlphaCoverage graded{
        .width = 3,
        .height = 1,
        .occupancy_bits = {},
        .alpha_samples = {0, 128, 255},
    };
    CHECK(assets::sample_texture_alpha_coverage(graded, 0.0f, 0.0f) == 0.0f);
    CHECK(assets::sample_texture_alpha_coverage(graded, 0.5f, 0.0f) == 128.0f / 255.0f);
    CHECK(assets::sample_texture_alpha_coverage(graded, 1.0f, 0.0f) == 1.0f);
}

TEST_CASE("Texture prefetch expands its reservation from encoded dimensions before decoding")
{
    jobs::InlineJobExecutor executor;
    auto budget = generous_budget();
    budget.temporary_bytes = 1024u;
    core::AssetTelemetryRecorder telemetry(128);
    auto residency =
        std::make_shared<assets::AssetResidencyManager>(budget, &telemetry, executor.mode());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();

    {
        assets::AssetManager manager;
        auto source = std::make_shared<RecordingAssetSource>("textures/compressible.png",
                                                             compressible_32_pixel_png(), probe);
        manager.mount("project", source);
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency, &telemetry));

        const auto generation = manager.create_prefetch_generation_on_owner();
        REQUIRE(generation);
        auto requested = manager.prefetch_texture({.path = "project:/textures/compressible.png",
                                                   .sampler = MaterialTextureSampler::ClampLinear},
                                                  generation.value());
        REQUIRE(requested);
        auto ticket = std::move(requested).value();

        for (std::size_t iteration = 0; iteration < 32; ++iteration) {
            (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
            if (!executor.advance_one_step())
                break;
        }
        (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());

        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
        CHECK(residency->accounting_on_owner().current.temporary_bytes == 0);
        CHECK(residency->accounting_on_owner().high_water.temporary_bytes > budget.temporary_bytes);
        const auto snapshot = telemetry.snapshot_on_owner();
        CHECK(snapshot.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::RequestCanceled)] == 0);
        CHECK(snapshot.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::BudgetPressure)] >= 1);
        ticket.reset();
    }
    shutdown(executor);
}

TEST_CASE("Concrete shader material and font-source preparation tasks expose typed residency costs",
          "[assets][residency-matrix][telemetry-matrix]")
{
    jobs::InlineJobExecutor executor;
    core::AssetTelemetryRecorder telemetry(256);
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget(), &telemetry,
                                                                     executor.mode());
    auto shader_probe = std::make_shared<PreparationProbe>();
    auto font_probe = std::make_shared<PreparationProbe>();
    shader_probe->owner_thread = std::this_thread::get_id();
    font_probe->owner_thread = std::this_thread::get_id();

    {
        assets::AssetManager manager;
        auto source = std::make_shared<assets::MemoryAssetSource>();
        source->add("shaders/demo.vs.bin", {1, 2, 3, 4});
        source->add("shaders/demo.fs.bin", {5, 6, 7});
        source->add("fonts/regular.ttf", {10, 11, 12, 13, 14});
        source->add("fonts/bold.ttf", {20, 21, 22});
        manager.mount("project", source);

        TestShaderMaterialLoader shader_loader(manager, shader_probe);
        TestFontLoader font_loader(manager, font_probe);
        manager.bind_shader_program_loader(&shader_loader);
        manager.bind_material_loader(&shader_loader);
        manager.bind_font_loader(&font_loader);
        REQUIRE(manager.configure_async_requests(executor, residency, &telemetry));

        assets::ShaderProgramAssetRequest shader_request;
        shader_request.resolution.key.material_id = "demo/material";
        shader_request.resolution.key.variant = "test";
        shader_request.resolution.vertex.path = "project:/shaders/demo.vs.bin";
        shader_request.resolution.fragment.path = "project:/shaders/demo.fs.bin";

        auto shader_result =
            manager.request_shader_program(shader_request, assets::AssetRequestReason::Demand);
        auto material_result =
            manager.request_material({.id = "demo/material"}, assets::AssetRequestReason::Demand);
        auto font_result = manager.request_font({.alias = "body", .style = TextFontBold},
                                                assets::AssetRequestReason::Demand);
        REQUIRE(shader_result);
        REQUIRE(material_result);
        REQUIRE(font_result);
        auto shader = std::move(shader_result).value();
        auto material = std::move(material_result).value();
        auto font = std::move(font_result).value();
        REQUIRE(drive_until(executor, [&] {
            return shader.state() == assets::AssetRequestState::Ready &&
                   material.state() == assets::AssetRequestState::Ready &&
                   font.state() == assets::AssetRequestState::Ready;
        }));

        auto shader_lease = std::move(shader).take_ready();
        auto material_lease = std::move(material).take_ready();
        auto font_lease = std::move(font).take_ready();
        REQUIRE(shader_lease);
        REQUIRE(material_lease);
        REQUIRE(font_lease);
        CHECK((*shader_lease)->handle == 72);
        CHECK((*material_lease)->definition != nullptr);
        CHECK((*font_lease)->resolved_alias == "body");
        CHECK(shader_probe->finalizations.load(std::memory_order_relaxed) == 2);
        CHECK(font_probe->finalizations.load(std::memory_order_relaxed) == 1);
        CHECK(font_probe->prepared_bytes.load(std::memory_order_relaxed) == 8);

        const auto accounting = residency->accounting_on_owner().current;
        CHECK(accounting.gpu_bytes == 7);
        CHECK(accounting.prepared_cpu_bytes > 0);
        CHECK(accounting.source_bytes == 8);

        const auto shader_key = shader_lease->cache_key();
        const auto material_key = material_lease->cache_key();
        const auto font_key = font_lease->cache_key();
        shader_lease->reset();
        material_lease->reset();
        font_lease->reset();
        CHECK(residency->evict_on_owner(shader_key,
                                        assets::ResidencyEvictionReason::ExplicitRelease));
        CHECK(residency->evict_on_owner(material_key,
                                        assets::ResidencyEvictionReason::ExplicitRelease));
        CHECK(
            residency->evict_on_owner(font_key, assets::ResidencyEvictionReason::ExplicitRelease));
        CHECK(residency->accounting_on_owner().current.total_bytes() == 0);

        const auto snapshot = telemetry.snapshot_on_owner();
        CHECK(snapshot.aggregates.compressed_bytes_read == 15);
        CHECK(snapshot.aggregates.uncompressed_bytes_read == 15);
        CHECK(snapshot.aggregates.source_read_duration > 0ns);
        CHECK(snapshot.aggregates.preparation_duration > 0ns);
        CHECK(snapshot.aggregates.owner_finalization_duration > 0ns);
        CHECK(snapshot.memory.high_water.gpu_bytes >= 7);
        CHECK(snapshot.memory.high_water.source_bytes >= 8);
        CHECK(snapshot.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::SourceReadStarted)] == 2);
        CHECK(snapshot.event_counts[static_cast<std::size_t>(
                  core::AssetTelemetryEventKind::SourceReadCompleted)] == 2);
    }
    shutdown(executor);
}

TEST_CASE("Text font-source preparation registers and evicts a private runtime family")
{
    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget());

    {
        assets::AssetManager manager;
        manager.mount_directory("project",
                                std::string(NOVELTEA_SOURCE_DIR) + "/apps/sandbox/assets");
        manager.mount_directory("system",
                                std::string(NOVELTEA_SOURCE_DIR) + "/engine/assets/system");
        text::TextEngine engine(manager);
        REQUIRE(engine.valid());
        text::TextFontAssetLoader loader(manager, engine);
        manager.bind_font_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency));

        auto requested = manager.request_font(
            {.alias = std::string(kSystemFontDisplayName), .style = TextFontBold},
            assets::AssetRequestReason::Demand);
        REQUIRE(requested);
        auto handle = std::move(requested).value();
        REQUIRE(drive_until(executor,
                            [&] { return handle.state() == assets::AssetRequestState::Ready; }));

        auto lease = std::move(handle).take_ready();
        REQUIRE(lease);
        CHECK((*lease)->face);
        CHECK((*lease)->family);
        CHECK((*lease)->resolved_alias == std::string(kSystemFontAlias));
        CHECK(((*lease)->synthetic_style & TextFontBold) != 0u);
        CHECK(residency->accounting_on_owner().current.source_bytes > 0);

        const auto family = (*lease)->family;
        const auto key = lease->cache_key();
        lease->reset();
        CHECK(residency->evict_on_owner(key, assets::ResidencyEvictionReason::ExplicitRelease));
        CHECK(residency->accounting_on_owner().current.source_bytes == 0);
        CHECK_FALSE(engine.resolve_font(family, TextFontRegular).face);
    }
    shutdown(executor);
}

TEST_CASE("Texture prefetch coalesces with demand and canceled preparation never finalizes")
{
    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();

    {
        assets::AssetManager manager;
        auto source = std::make_shared<assets::MemoryAssetSource>();
        source->add("textures/one.png", one_pixel_png());
        source->add("textures/canceled.png", assets::AssetBytes(300u * 1024u, 0));
        manager.mount("project", source);
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency));

        const auto generation = manager.create_prefetch_generation_on_owner();
        REQUIRE(generation);
        const assets::TextureAssetRequest prefetched{.path = "project:/textures/one.png"};
        auto ticket_result = manager.prefetch_texture(prefetched, generation.value());
        REQUIRE(ticket_result);
        auto ticket = std::move(ticket_result).value();
        auto demand_result =
            manager.request_texture(prefetched, assets::AssetRequestReason::Demand);
        REQUIRE(demand_result);
        auto demand = std::move(demand_result).value();
        REQUIRE(drive_until(executor,
                            [&] { return demand.state() == assets::AssetRequestState::Ready; }));
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
        ticket.cancel();
        auto lease = std::move(demand).take_ready();
        REQUIRE(lease);
        const auto key = lease->cache_key();
        lease->reset();
        CHECK(residency->evict_on_owner(key, assets::ResidencyEvictionReason::ExplicitRelease));

        auto canceled_result = manager.request_texture({.path = "project:/textures/canceled.png"},
                                                       assets::AssetRequestReason::Demand);
        REQUIRE(canceled_result);
        auto canceled = std::move(canceled_result).value();
        REQUIRE(executor.advance_one_step());
        canceled.cancel();
        REQUIRE(drive_until(
            executor, [&] { return canceled.state() == assets::AssetRequestState::Canceled; }));
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
    }
    shutdown(executor);
}

TEST_CASE("Hotspot mask preparation rasterizes binary unions and demand joins prefetched work",
          "[assets][hotspot-mask]")
{
    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget(), nullptr,
                                                                     executor.mode());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();
    assets::AssetManager manager;
    TestHotspotMaskLoader loader(probe);
    manager.bind_hotspot_mask_loader(&loader);
    REQUIRE(manager.configure_async_requests(executor, residency));

    const auto room = core::RoomId::create("mask-room");
    const auto first = core::HotspotId::create("first");
    const auto second = core::HotspotId::create("second");
    REQUIRE(room);
    REQUIRE(first);
    REQUIRE(second);
    const assets::HotspotMaskAssetRequest request{
        .owner = core::compiled::RoomHotspotOwnerRef{.room = *room.value_if()},
        .width = 4,
        .height = 4,
        .regions = {{.hotspot = *first.value_if(),
                     .bounds = {.x = 0.0, .y = 0.0, .width = 0.5, .height = 0.5}},
                    {.hotspot = *second.value_if(),
                     .bounds = {.x = 0.5, .y = 0.5, .width = 0.5, .height = 0.5}}}};

    const auto generation = manager.create_prefetch_generation_on_owner();
    REQUIRE(generation);
    auto prefetched = manager.prefetch_hotspot_mask(request, *generation.value_if());
    REQUIRE(prefetched);
    auto demanded = manager.request_hotspot_mask(request, assets::AssetRequestReason::Demand);
    REQUIRE(demanded);
    auto mismatched_request = request;
    mismatched_request.width = 5;
    const auto mismatched =
        manager.request_hotspot_mask(mismatched_request, assets::AssetRequestReason::Demand);
    REQUIRE_FALSE(mismatched);
    CHECK(mismatched.error().code == "assets.hotspot_mask.request_mismatch");
    auto demand = std::move(demanded).value();
    REQUIRE(
        drive_until(executor, [&] { return demand.state() == assets::AssetRequestState::Ready; }));
    CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
    REQUIRE(loader.bytes().size() == 16);
    CHECK(loader.bytes() == std::vector<std::uint8_t>{255, 255, 0, 0, 255, 255, 0, 0, 0, 0, 255,
                                                      255, 0, 0, 255, 255});

    auto lease = std::move(demand).take_ready();
    REQUIRE(lease);
    CHECK((*lease)->width == 4);
    CHECK((*lease)->height == 4);
    const auto key = lease->cache_key();
    lease->reset();
    std::move(*prefetched.value_if()).cancel();
    CHECK(residency->evict_on_owner(key, assets::ResidencyEvictionReason::ExplicitRelease));
    CHECK(probe->destructions.load(std::memory_order_relaxed) == 1);

    const auto canceled_room = core::RoomId::create("canceled-room");
    REQUIRE(canceled_room);
    auto canceled_request = request;
    canceled_request.owner = core::compiled::RoomHotspotOwnerRef{.room = *canceled_room.value_if()};
    canceled_request.width = 1024;
    canceled_request.height = 1024;
    auto canceled_result =
        manager.request_hotspot_mask(canceled_request, assets::AssetRequestReason::Demand);
    REQUIRE(canceled_result);
    auto canceled = std::move(canceled_result).value();
    canceled.cancel();
    (void)executor.advance_one_step();
    (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
    CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
    const auto canceled_accounting = residency->accounting_on_owner();
    CHECK(canceled_accounting.current.temporary_bytes == 0);
    CHECK(canceled_accounting.high_water.temporary_bytes >= 1024u * 1024u);
    shutdown(executor);
}

TEST_CASE("Representative hotspot preparation measurements retain exact residency",
          "[assets][hotspot-mask][performance]")
{
    const auto measure = [](std::uint16_t width, std::uint16_t height) {
        jobs::InlineJobExecutor executor;
        assets::ResidencyBudget budget{.source_bytes = 128u * 1024u * 1024u,
                                       .prepared_cpu_bytes = 128u * 1024u * 1024u,
                                       .gpu_bytes = 128u * 1024u * 1024u,
                                       .audio_bytes = 16u * 1024u * 1024u,
                                       .temporary_bytes = 128u * 1024u * 1024u};
        auto residency =
            std::make_shared<assets::AssetResidencyManager>(budget, nullptr, executor.mode());
        auto probe = std::make_shared<PreparationProbe>();
        probe->owner_thread = std::this_thread::get_id();
        assets::AssetManager manager;
        TestHotspotMaskLoader mask_loader(probe);
        manager.bind_hotspot_mask_loader(&mask_loader);
        REQUIRE(manager.configure_async_requests(executor, residency));

        const auto alpha_bytes =
            static_cast<std::uint64_t>((static_cast<std::uint32_t>(width) + 7u) / 8u) * height;
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * height * 4u, 0xffu);
        std::vector<std::uint8_t> occupancy(static_cast<std::size_t>(alpha_bytes), 0u);
        const auto alpha_started = std::chrono::steady_clock::now();
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                if (rgba[(static_cast<std::size_t>(y) * width + x) * 4u + 3u] != 0u) {
                    occupancy[static_cast<std::size_t>(y) * ((width + 7u) / 8u) + x / 8u] |=
                        static_cast<std::uint8_t>(1u << (x % 8u));
                }
            }
        }
        const auto alpha_elapsed = std::chrono::steady_clock::now() - alpha_started;
        CHECK(occupancy.size() == alpha_bytes);

        const auto room = core::RoomId::create("measurement-room");
        const auto hotspot = core::HotspotId::create("measurement-hotspot");
        REQUIRE(room);
        REQUIRE(hotspot);
        assets::HotspotMaskAssetRequest mask_request{
            .owner = core::compiled::RoomHotspotOwnerRef{.room = *room.value_if()},
            .width = width,
            .height = height,
            .regions = {{.hotspot = *hotspot.value_if(),
                         .bounds = {.x = 0.125, .y = 0.125, .width = 0.75, .height = 0.75}}}};
        auto mask_result =
            manager.request_hotspot_mask(mask_request, assets::AssetRequestReason::Demand);
        REQUIRE(mask_result);
        auto mask = std::move(mask_result).value();
        const auto mask_started = std::chrono::steady_clock::now();
        std::chrono::nanoseconds mask_max_step{};
        std::size_t mask_steps = 0;
        while (mask.state() != assets::AssetRequestState::Ready) {
            (void)executor.dispatch_owner_completions(std::numeric_limits<std::size_t>::max());
            if (mask.state() == assets::AssetRequestState::Ready)
                break;
            const auto step_started = std::chrono::steady_clock::now();
            REQUIRE(executor.advance_one_step());
            mask_max_step =
                std::max(mask_max_step, std::chrono::steady_clock::now() - step_started);
            ++mask_steps;
        }
        const auto mask_elapsed = std::chrono::steady_clock::now() - mask_started;
        auto mask_lease = std::move(mask).take_ready();
        REQUIRE(mask_lease);

        const auto accounting = residency->accounting_on_owner();
        const auto mask_bytes = static_cast<std::uint64_t>(width) * height;
        CHECK(accounting.current.gpu_bytes == mask_bytes);
        std::cout << "HOTSPOT_PREPARATION_MEASUREMENT width=" << width << " height=" << height
                  << " alphaMs=" << std::chrono::duration<double, std::milli>(alpha_elapsed).count()
                  << " maskMs=" << std::chrono::duration<double, std::milli>(mask_elapsed).count()
                  << " maskMaxStepMs="
                  << std::chrono::duration<double, std::milli>(mask_max_step).count()
                  << " maskSteps=" << mask_steps << " alphaCpuBytes=" << alpha_bytes
                  << " textureGpuBytes=" << static_cast<std::uint64_t>(width) * height * 4u
                  << " maskGpuBytes=" << mask_bytes << '\n';
        mask_lease->reset();
        shutdown(executor);
    };

    measure(1920, 1080);
    measure(3840, 2160);
}

TEST_CASE("Prepared Model leases share geometry and preserve the published sample over budget",
          "[model][mandatory-assets][residency]")
{
    jobs::InlineJobExecutor executor;
    auto budget = generous_budget();
    // Three vertices of the current Prepared Model ABI and three uint16 indices.
    // A second small Model cannot fit with the original lease pinned.
    constexpr std::uint64_t triangle_gpu =
        3 * sizeof(core::PreparedModelVertex) + 3 * sizeof(std::uint16_t);
    budget.gpu_bytes = 2 * triangle_gpu - 1;
    budget.warm_gpu_bytes = budget.gpu_bytes;
    auto residency = std::make_shared<assets::AssetResidencyManager>(budget);
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();
    {
        assets::AssetManager manager;
        manager.mount("project", std::make_shared<RecordingAssetSource>(
                                     "models/first.ntpm", prepared_triangle_bytes(), probe));
        manager.mount("project", std::make_shared<RecordingAssetSource>(
                                     "models/second.ntpm", prepared_triangle_bytes(), probe));
        manager.mount("project", std::make_shared<RecordingAssetSource>(
                                     "models/oversized.ntpm", prepared_triangle_bytes(2), probe));
        manager.mount("project", std::make_shared<RecordingAssetSource>(
                                     "models/invalid.ntpm", assets::AssetBytes{1, 2, 3}, probe));
        TestModelLoader loader(manager, probe);
        manager.bind_model_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency));
        assets::MandatoryPublicationScope publication(manager,
                                                      assets::AssetLeaseLookupScope::Runtime);
        const auto generation = manager.source_generation_on_owner();
        const assets::ModelAssetRequest first{.path = "project:/models/first.ntpm"};
        const assets::ModelAssetRequest second{.path = "project:/models/second.ntpm"};
        const assets::ModelAssetRequest oversized{.path = "project:/models/oversized.ntpm"};
        const assets::ModelAssetRequest invalid{.path = "project:/models/invalid.ntpm"};
        const auto descriptor = [&](const assets::ModelAssetRequest& request) {
            return assets::StructuredAssetRequestDescriptor{
                .request = request, .cache_key = assets::make_model_cache_key(request, generation)};
        };
        assets::MandatoryAssetRequestGroup group(manager, {descriptor(first)});
        REQUIRE(drive_until(executor, [&] {
            group.poll_on_owner();
            return group.state_on_owner() == assets::MandatoryAssetGroupState::Ready;
        }));
        auto leases = group.take_ready_leases_on_owner();
        REQUIRE(leases);
        auto transaction = publication.begin_transaction_on_owner(std::move(*leases), generation);
        REQUIRE(transaction.commit_on_owner(false));
        const auto* original = manager.leased_model_on_owner(first);
        REQUIRE(original);
        CHECK((*original)->model.meshes[0].primitives[0].vertices.size() == 3);
        CHECK((*original)->mesh_bounds[0] == core::PreparedModelBounds{{0, 0, 0}, {1, 1, 0}});
        auto repeated = manager.request_model(first, assets::AssetRequestReason::Demand);
        REQUIRE(repeated);
        REQUIRE(repeated.value().state() == assets::AssetRequestState::Ready);
        auto shared = std::move(repeated).value().take_ready();
        REQUIRE(shared);
        CHECK(shared->cache_key() == original->cache_key());
        CHECK((*shared)->buffers[0][0].vertices == (*original)->buffers[0][0].vertices);
        CHECK(probe->finalizations.load() == 1);
        const auto resident = residency->accounting_on_owner().current;
        CHECK(resident.gpu_bytes == triangle_gpu);
        CHECK(resident.prepared_cpu_bytes == probe->prepared_bytes.load());
        CHECK(resident.prepared_cpu_bytes >= 3 * sizeof(core::PreparedModelVertex));
        CHECK(resident.source_bytes == 0);
        CHECK(resident.temporary_bytes == 0);
        for (const auto& candidate : {second, oversized, invalid}) {
            assets::MandatoryAssetRequestGroup rejected(manager, {descriptor(candidate)});
            REQUIRE(drive_until(executor, [&] {
                rejected.poll_on_owner();
                return rejected.state_on_owner() == assets::MandatoryAssetGroupState::Failed;
            }));
            CHECK(manager.leased_model_on_owner(first) == original);
            CHECK_FALSE(manager.leased_model_on_owner(candidate));
            CHECK(residency->accounting_on_owner().current == resident);
            CHECK(probe->finalizations.load() == 1);
        }
        CHECK_FALSE(probe->wrong_owner_thread.load());
        shared.reset();
        publication.clear_on_owner();
        CHECK(residency->evict_on_owner(descriptor(first).cache_key,
                                        assets::ResidencyEvictionReason::ExplicitRelease));
        CHECK(probe->destructions.load() == 1);
        CHECK(residency->accounting_on_owner().current == assets::ResidencyCost{});
    }
    shutdown(executor);
}

TEST_CASE("Mandatory Model readiness pins geometry through shared texture acquisition",
          "[model][mandatory-assets]")
{
    bool missing = false;
    SECTION("two occurrences share the embedded image") {}
    SECTION("a missing image fails the entire group") { missing = true; }
    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();
    {
        assets::AssetManager manager;
        manager.mount("project", std::make_shared<RecordingAssetSource>(
                                     "models/model.ntpm", prepared_triangle_bytes(1, true), probe));
        if (!missing)
            manager.mount("project", std::make_shared<RecordingAssetSource>(
                                         "models/image-0.png", one_pixel_png(), probe));
        TestModelLoader geometry(manager, probe);
        TestTextureLoader textures(manager, probe);
        manager.bind_model_loader(&geometry);
        manager.bind_texture_loader(&textures);
        REQUIRE(manager.configure_async_requests(executor, residency));
        const auto generation = manager.source_generation_on_owner();
        const assets::ModelAssetRequest model{.path = "project:/models/model.ntpm"};
        assets::StructuredAssetRequestDescriptor descriptor{
            .request = model, .cache_key = assets::make_model_cache_key(model, generation)};
        descriptor.model_demands.resize(2);
        assets::MandatoryAssetRequestGroup group(manager, {descriptor});
        REQUIRE(drive_until(executor, [&] {
            group.poll_on_owner();
            return group.state_on_owner() == assets::MandatoryAssetGroupState::Ready ||
                   group.state_on_owner() == assets::MandatoryAssetGroupState::Failed;
        }));
        auto leases = group.take_ready_leases_on_owner();
        REQUIRE(leases.has_value() == !missing);
        if (leases) {
            CHECK(leases->find_model(descriptor.cache_key));
            assets::TextureAssetRequest image{.path = "project:/models/image-0.png"};
            image.model_sampling =
                assets::model_texture_sampling(core::PreparedModelTextureSlot{0});
            CHECK(leases->find_texture(assets::make_texture_cache_key(image, generation)));
            CHECK(probe->finalizations.load() == 2);
            // A subsequent animation publication has the exact same resident
            // geometry and texture set. One poll must settle both ready waves,
            // without holding the Controller scheduler behind a false barrier.
            assets::MandatoryAssetRequestGroup warm(manager, {descriptor});
            warm.poll_on_owner();
            REQUIRE(warm.state_on_owner() == assets::MandatoryAssetGroupState::Ready);
            auto warm_leases = warm.take_ready_leases_on_owner();
            REQUIRE(warm_leases);
            CHECK(warm_leases->find_model(descriptor.cache_key));
            CHECK(warm_leases->find_texture(assets::make_texture_cache_key(image, generation)));
            CHECK(probe->finalizations.load() == 2);
        }
    }
    shutdown(executor);
}

TEST_CASE("Prepared Model upload creates shared immutable bgfx handles", "[model][model-render]")
{
    bgfx::Init init;
    init.type = bgfx::RendererType::Noop;
    init.swapChain.width = 0;
    init.swapChain.height = 0;
    REQUIRE(bgfx::init(init));
    struct ShutdownBgfx {
        ~ShutdownBgfx() { bgfx::shutdown(); }
    } bgfx_scope;
    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();
    {
        assets::AssetManager manager;
        manager.mount("project", std::make_shared<RecordingAssetSource>(
                                     "model.ntpm", prepared_triangle_bytes(), probe));
        bgfx_backend::BgfxTypedAssetLoader loader(manager);
        manager.bind_model_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency));
        const assets::ModelAssetRequest request{.path = "project:/model.ntpm"};
        auto first = manager.request_model(request, assets::AssetRequestReason::Demand);
        auto second = manager.request_model(request, assets::AssetRequestReason::Demand);
        REQUIRE(first);
        REQUIRE(second);
        REQUIRE(drive_until(executor, [&] {
            return first.value().state() == assets::AssetRequestState::Ready &&
                   second.value().state() == assets::AssetRequestState::Ready;
        }));
        auto a = std::move(first).value().take_ready();
        auto b = std::move(second).value().take_ready();
        REQUIRE(a);
        REQUIRE(b);
        const auto& buffers = (*a)->buffers[0][0];
        CHECK(bgfx::isValid(bgfx::VertexBufferHandle{buffers.vertices}));
        CHECK(bgfx::isValid(bgfx::IndexBufferHandle{buffers.indices}));
        CHECK(buffers.vertices == (*b)->buffers[0][0].vertices);
        CHECK(buffers.indices == (*b)->buffers[0][0].indices);
        CHECK(residency->accounting_on_owner().current.gpu_bytes ==
              3 * sizeof(core::PreparedModelVertex) + 3 * sizeof(std::uint16_t));
        const auto key = a->cache_key();
        a.reset();
        b.reset();
        CHECK(residency->evict_on_owner(key, assets::ResidencyEvictionReason::ExplicitRelease));
        CHECK(residency->accounting_on_owner().current == assets::ResidencyCost{});
        bgfx::frame();
    }
    shutdown(executor);
}

TEST_CASE("Material slots share one upload unless the texture data differs", "[material-texture]")
{
    bgfx::Init init;
    init.type = bgfx::RendererType::Noop;
    init.swapChain.width = 0;
    init.swapChain.height = 0;
    REQUIRE(bgfx::init(init));
    struct ShutdownBgfx {
        ~ShutdownBgfx() { bgfx::shutdown(); }
    } bgfx_scope;
    jobs::InlineJobExecutor executor;
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget());
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();
    {
        assets::AssetManager manager;
        manager.mount("project", std::make_shared<RecordingAssetSource>(
                                     "textures/packed.png", compressible_32_pixel_png(), probe));
        bgfx_backend::BgfxTypedAssetLoader loader(manager);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency));
        const auto acquire = [&](MaterialTextureSampler sampler, TextureColorSpace color_space) {
            auto result =
                manager.request_texture(assets::material_texture_request(
                                            ShaderRole::Engine2D, "s_packed",
                                            "project:/textures/packed.png", sampler, color_space),
                                        assets::AssetRequestReason::Demand);
            REQUIRE(result);
            auto handle = std::move(result).value();
            REQUIRE(drive_until(
                executor, [&] { return handle.state() == assets::AssetRequestState::Ready; }));
            auto lease = std::move(handle).take_ready();
            REQUIRE(lease);
            return std::move(*lease);
        };
        const auto gpu_bytes = [&] { return residency->accounting_on_owner().current.gpu_bytes; };
        constexpr std::uint64_t base = 32 * 32 * 4;
        constexpr std::uint64_t mipmapped = 5460;

        const auto repeat =
            acquire(MaterialTextureSampler::RepeatLinear, TextureColorSpace::Linear);
        const auto clamp = acquire(MaterialTextureSampler::ClampLinear, TextureColorSpace::Linear);
        CHECK(repeat->handle == clamp->handle);
        // A later sprite must not inherit the address mode of the first Material.
        CHECK(clamp->sampler == MaterialTextureSampler::ClampLinear);
        CHECK(gpu_bytes() == mipmapped);

        const auto srgb = acquire(MaterialTextureSampler::ClampLinear, TextureColorSpace::Srgb);
        CHECK(srgb->handle != clamp->handle);
        CHECK(gpu_bytes() == 2 * mipmapped);
        CHECK(acquire(MaterialTextureSampler::RepeatLinear, TextureColorSpace::Srgb)->handle ==
              srgb->handle);

        const auto nearest =
            acquire(MaterialTextureSampler::RepeatNearest, TextureColorSpace::Linear);
        CHECK(nearest->mip_count == 1);
        CHECK(gpu_bytes() == 2 * mipmapped + base);
    }
    shutdown(executor);
}

TEST_CASE("Model texture leases share identical sampling and separate incompatible slots",
          "[model]")
{
    jobs::InlineJobExecutor executor;
    auto probe = std::make_shared<PreparationProbe>();
    probe->owner_thread = std::this_thread::get_id();
    auto residency = std::make_shared<assets::AssetResidencyManager>(generous_budget());
    {
        assets::AssetManager manager;
        manager.mount("project", std::make_shared<RecordingAssetSource>(
                                     "textures/slot.png", compressible_32_pixel_png(), probe));
        TestTextureLoader loader(manager, probe);
        manager.bind_texture_loader(&loader);
        REQUIRE(manager.configure_async_requests(executor, residency));
        core::PreparedModelTextureSlot slot{.image = 0};
        assets::TextureAssetRequest nearest{.path = "project:/textures/slot.png",
                                            .model_sampling = assets::model_texture_sampling(
                                                slot, core::compiled::ImageSampling::Nearest)};
        auto linear = nearest;
        linear.model_sampling =
            assets::model_texture_sampling(slot, core::compiled::ImageSampling::Linear);
        auto different = linear;
        different.model_sampling->wrap_v = core::ModelWrap::MirroredRepeat;
        auto linear_color = linear;
        linear_color.model_sampling->color_space = assets::TextureColorSpace::Linear;
        const auto acquire = [&](const auto& request) {
            auto result = manager.request_texture(request, assets::AssetRequestReason::Demand);
            REQUIRE(result);
            auto handle = std::move(result).value();
            REQUIRE(drive_until(
                executor, [&] { return handle.state() == assets::AssetRequestState::Ready; }));
            auto lease = std::move(handle).take_ready();
            REQUIRE(lease);
            return std::move(*lease);
        };
        auto first = acquire(nearest);
        auto shared = acquire(nearest);
        CHECK(first.cache_key() == shared.cache_key());
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 1);
        CHECK(first->mip_count == 1);
        auto mipmapped = acquire(linear);
        CHECK(mipmapped->mip_count == 6);
        auto wrapped = acquire(different);
        auto color = acquire(linear_color);
        CHECK(mipmapped.cache_key() != wrapped.cache_key());
        CHECK(mipmapped.cache_key() != color.cache_key());
        CHECK(probe->finalizations.load(std::memory_order_relaxed) == 4);
        CHECK(residency->accounting_on_owner().current.gpu_bytes == 4096 + 3 * 5460);
    }
    shutdown(executor);
}

TEST_CASE("Visual asset cache-key builders include options and source generations")
{
    const assets::AssetSourceGeneration first{41};
    const assets::AssetSourceGeneration second{42};
    const assets::TextureAssetRequest nearest{.path = "project:/textures/a.png",
                                              .sampler = MaterialTextureSampler::ClampNearest};
    const assets::TextureAssetRequest linear{.path = "project:/textures/a.png",
                                             .sampler = MaterialTextureSampler::ClampLinear};
    const assets::TextureAssetRequest linear_with_alpha{.path = "project:/textures/a.png",
                                                        .sampler =
                                                            MaterialTextureSampler::ClampLinear,
                                                        .retain_alpha_coverage = true};
    CHECK(assets::make_texture_cache_key(nearest, first) !=
          assets::make_texture_cache_key(linear, first));
    CHECK(assets::make_texture_cache_key(linear, first) ==
          assets::make_texture_cache_key(linear_with_alpha, first));
    auto explicit_mask = linear;
    explicit_mask.retain_region_mask_coverage = true;
    CHECK(assets::make_texture_cache_key(explicit_mask, first) !=
          assets::make_texture_cache_key(linear, first));
    CHECK(assets::make_texture_cache_key(nearest, first).source_generation == first);
    CHECK(assets::make_texture_cache_key(nearest, first) !=
          assets::make_texture_cache_key(nearest, second));

    assets::FontAssetRequest regular{.alias = "body", .style = TextFontRegular, .size = 16.0f};
    assets::FontAssetRequest same_source{.alias = "body", .style = TextFontRegular, .size = 32.0f};
    assets::FontAssetRequest bold{.alias = "body", .style = TextFontBold, .size = 16.0f};
    CHECK(assets::make_font_cache_key(regular, first) ==
          assets::make_font_cache_key(same_source, first));
    CHECK(assets::make_font_cache_key(regular, first) != assets::make_font_cache_key(bold, first));

    assets::ShaderProgramAssetRequest shader;
    shader.resolution.key.material_id = "demo/material";
    shader.resolution.key.variant = "glsl-330";
    CHECK(assets::make_shader_program_cache_key(shader, first).source_generation == first);
    CHECK(assets::make_material_cache_key({.id = "demo/material"}, first).valid());
}

} // namespace
