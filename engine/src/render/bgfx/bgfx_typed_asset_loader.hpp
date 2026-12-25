#pragma once

#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/asset_request_orchestrator.hpp"

#include <bgfx/bgfx.h>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace noveltea::bgfx_backend {

class NativeVideoTextureLoader;

struct Rgba8MipChain {
    std::vector<std::uint8_t> bytes;
    std::uint8_t mip_count = 0;
};

struct PreparedTextureUpload {
    assets::TextureAssetRequest request;
    std::vector<std::uint8_t> bytes;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::uint8_t mip_count = 0;
    std::optional<assets::TextureAlphaCoverage> alpha_coverage;
    std::shared_ptr<const assets::RegionMaskCoverage> region_mask_coverage = nullptr;
};

struct PreparedHotspotMaskUpload {
    assets::HotspotMaskAssetRequest request;
    std::vector<std::uint8_t> bytes;
};

struct PreparedModelUpload {
    assets::ModelAsset asset;
    assets::ResidencyCost cost;
};

class ModelPreparationOwner {
public:
    virtual ~ModelPreparationOwner() = default;
    [[nodiscard]] virtual core::Result<assets::PreparedAsset<assets::ModelAsset>, core::Diagnostics>
    finalize_model_on_owner(PreparedModelUpload prepared) noexcept = 0;
};

class ModelPreparationTask final : public assets::AssetPreparationTask<assets::ModelAsset> {
public:
    ModelPreparationTask(const assets::AssetManager& assets, ModelPreparationOwner& owner,
                         assets::ModelAssetRequest request);
    ~ModelPreparationTask() override;
    [[nodiscard]] bool requires_strict_residency_on_owner() const noexcept override { return true; }
    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override;
    [[nodiscard]] bool reservation_update_required_on_owner() const noexcept override;
    void reservation_update_granted_on_owner() noexcept override;
    [[nodiscard]] assets::AssetCacheState cache_state_for_next_step() const noexcept override;
    [[nodiscard]] assets::AssetPreparationTelemetry telemetry_on_owner() const noexcept override;
    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override;
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::ModelAsset>, core::Diagnostics>
    finalize_on_owner() noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

struct PreparedShaderProgram {
    assets::ShaderProgramAssetRequest request;
    assets::AssetBytes vertex_bytes;
    assets::AssetBytes fragment_bytes;
};

class TexturePreparationOwner {
public:
    virtual ~TexturePreparationOwner() = default;
    [[nodiscard]] virtual core::Result<assets::PreparedAsset<assets::TextureAsset>,
                                       core::Diagnostics>
    finalize_texture_on_owner(PreparedTextureUpload prepared) noexcept = 0;
};

class HotspotMaskPreparationOwner {
public:
    virtual ~HotspotMaskPreparationOwner() = default;
    [[nodiscard]] virtual core::Result<assets::PreparedAsset<assets::HotspotMaskAsset>,
                                       core::Diagnostics>
    finalize_hotspot_mask_on_owner(PreparedHotspotMaskUpload prepared) noexcept = 0;
};

class ShaderMaterialPreparationOwner {
public:
    virtual ~ShaderMaterialPreparationOwner() = default;
    [[nodiscard]] virtual core::Result<assets::PreparedAsset<assets::ShaderProgramAsset>,
                                       core::Diagnostics>
    finalize_shader_program_on_owner(PreparedShaderProgram prepared) noexcept = 0;
    [[nodiscard]] virtual core::Result<assets::PreparedAsset<assets::MaterialAsset>,
                                       core::Diagnostics>
    finalize_material_on_owner(assets::MaterialAssetRequest request, MaterialDefinition material,
                               std::uint64_t prepared_cpu_bytes) noexcept = 0;
};

class TexturePreparationTask final : public assets::AssetPreparationTask<assets::TextureAsset> {
public:
    TexturePreparationTask(const assets::AssetManager& assets, TexturePreparationOwner& owner,
                           assets::TextureAssetRequest request);
    ~TexturePreparationTask() override;
    [[nodiscard]] bool requires_strict_residency_on_owner() const noexcept override;

    [[nodiscard]] assets::AssetPreparationCapabilities
    requested_capabilities_on_owner() const noexcept override;
    [[nodiscard]] bool request_additional_capabilities(
        assets::AssetPreparationCapabilities capabilities) noexcept override;
    [[nodiscard]] assets::AssetPreparationCapabilities
    provided_capabilities_on_owner() const noexcept override;
    [[nodiscard]] std::unique_ptr<assets::AssetEnrichmentTask<assets::TextureAsset>>
    create_enrichment_task_on_owner(
        assets::AssetPreparationCapabilities capabilities) const override;
    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override;
    [[nodiscard]] bool reservation_update_required_on_owner() const noexcept override;
    void reservation_update_granted_on_owner() noexcept override;
    [[nodiscard]] assets::AssetCacheState cache_state_for_next_step() const noexcept override;
    [[nodiscard]] assets::AssetPreparationTelemetry telemetry_on_owner() const noexcept override;
    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override;
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>
    finalize_on_owner() noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

class HotspotMaskPreparationTask final
    : public assets::AssetPreparationTask<assets::HotspotMaskAsset> {
public:
    HotspotMaskPreparationTask(HotspotMaskPreparationOwner& owner,
                               assets::HotspotMaskAssetRequest request);
    ~HotspotMaskPreparationTask() override;
    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override;
    [[nodiscard]] assets::AssetPreparationTelemetry telemetry_on_owner() const noexcept override;
    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override;
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::HotspotMaskAsset>, core::Diagnostics>
    finalize_on_owner() noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

template<class T> class ShaderMaterialPreparationTask;

template<>
class ShaderMaterialPreparationTask<assets::ShaderProgramAsset> final
    : public assets::AssetPreparationTask<assets::ShaderProgramAsset> {
public:
    ShaderMaterialPreparationTask(const assets::AssetManager& assets,
                                  ShaderMaterialPreparationOwner& owner,
                                  assets::ShaderProgramAssetRequest request);
    ~ShaderMaterialPreparationTask() override;

    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override;
    [[nodiscard]] assets::AssetCacheState cache_state_for_next_step() const noexcept override;
    [[nodiscard]] assets::AssetPreparationTelemetry telemetry_on_owner() const noexcept override;
    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override;
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::ShaderProgramAsset>, core::Diagnostics>
    finalize_on_owner() noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

template<>
class ShaderMaterialPreparationTask<assets::MaterialAsset> final
    : public assets::AssetPreparationTask<assets::MaterialAsset> {
public:
    ShaderMaterialPreparationTask(ShaderMaterialPreparationOwner& owner,
                                  assets::MaterialAssetRequest request,
                                  std::optional<MaterialDefinition> material,
                                  std::string preparation_error = {});
    ~ShaderMaterialPreparationTask() override;

    [[nodiscard]] assets::ResidencyCost estimated_cost_on_owner() const noexcept override;
    [[nodiscard]] jobs::JobStepOutcome step(jobs::JobContext& context) noexcept override;
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::MaterialAsset>, core::Diagnostics>
    finalize_on_owner() noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

[[nodiscard]] bool texture_sampler_uses_linear_filtering(MaterialTextureSampler sampler) noexcept;
[[nodiscard]] std::uint64_t
model_texture_sampler_flags(const assets::ModelTextureSampling& sampling) noexcept;
[[nodiscard]] Rgba8MipChain
build_rgba8_mip_chain(std::span<const std::uint8_t> base_level, std::uint16_t width,
                      std::uint16_t height,
                      assets::TextureColorSpace color_space = assets::TextureColorSpace::Linear);

class BgfxTypedAssetLoader final : public assets::TextureAssetLoader,
                                   public assets::ModelAssetLoader,
                                   public assets::HotspotMaskAssetLoader,
                                   public assets::ShaderProgramAssetLoader,
                                   public assets::MaterialAssetLoader,
                                   private TexturePreparationOwner,
                                   private ModelPreparationOwner,
                                   private HotspotMaskPreparationOwner,
                                   private ShaderMaterialPreparationOwner {
public:
    explicit BgfxTypedAssetLoader(const assets::AssetManager& assets);
    ~BgfxTypedAssetLoader() override;

    void set_shader_material_project(const ShaderMaterialProject* project);
    void set_fallback_texture(bgfx::TextureHandle texture);

    [[nodiscard]] std::unique_ptr<assets::AssetPreparationTask<assets::TextureAsset>>
    create_texture_preparation_task(const assets::TextureAssetRequest& request) override;
    [[nodiscard]] std::unique_ptr<assets::AssetPreparationTask<assets::ModelAsset>>
    create_model_preparation_task(const assets::ModelAssetRequest& request) override;
    [[nodiscard]] std::unique_ptr<assets::AssetPreparationTask<assets::HotspotMaskAsset>>
    create_hotspot_mask_preparation_task(const assets::HotspotMaskAssetRequest& request) override;
    [[nodiscard]] std::unique_ptr<assets::AssetPreparationTask<assets::ShaderProgramAsset>>
    create_shader_program_preparation_task(
        const assets::ShaderProgramAssetRequest& request) override;
    [[nodiscard]] std::unique_ptr<assets::AssetPreparationTask<assets::MaterialAsset>>
    create_material_preparation_task(const assets::MaterialAssetRequest& request) override;

private:
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::ModelAsset>, core::Diagnostics>
    finalize_model_on_owner(PreparedModelUpload prepared) noexcept override;
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::TextureAsset>, core::Diagnostics>
    finalize_texture_on_owner(PreparedTextureUpload prepared) noexcept override;
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::HotspotMaskAsset>, core::Diagnostics>
    finalize_hotspot_mask_on_owner(PreparedHotspotMaskUpload prepared) noexcept override;
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::ShaderProgramAsset>, core::Diagnostics>
    finalize_shader_program_on_owner(PreparedShaderProgram prepared) noexcept override;
    [[nodiscard]] core::Result<assets::PreparedAsset<assets::MaterialAsset>, core::Diagnostics>
    finalize_material_on_owner(assets::MaterialAssetRequest request, MaterialDefinition material,
                               std::uint64_t prepared_cpu_bytes) noexcept override;

    const assets::AssetManager& m_assets;
    const ShaderMaterialProject* m_shader_materials = nullptr;
    bgfx::TextureHandle m_fallback_texture = BGFX_INVALID_HANDLE;
    std::unique_ptr<NativeVideoTextureLoader> m_native_video;
};

} // namespace noveltea::bgfx_backend
