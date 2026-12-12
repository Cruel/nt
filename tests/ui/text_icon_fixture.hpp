#pragma once

#include "noveltea/core/compiled_project.hpp"
#include "noveltea/assets/asset_cache_keys.hpp"
#include "noveltea/assets/asset_manager.hpp"
#include "noveltea/assets/mandatory_asset_gate.hpp"
#include <catch2/catch_test_macros.hpp>

namespace noveltea::test {

struct IconTexture final : assets::AssetLeaseControl<assets::TextureAsset> {
    assets::TextureAsset value;
    assets::AssetCacheKey key;
    int pins = 1;
    void assert_owner_thread() const noexcept override {}
    void retain_pin_on_owner() noexcept override { ++pins; }
    void release_pin_on_owner() noexcept override { --pins; }
    void mark_used_on_owner() noexcept override {}
    const assets::TextureAsset& asset_on_owner() const noexcept override { return value; }
    const assets::AssetCacheKey& cache_key_on_owner() const noexcept override { return key; }
};

inline std::shared_ptr<IconTexture> publish_icon(assets::AssetManager& assets)
{
    auto texture = std::make_shared<IconTexture>();
    const assets::TextureAssetRequest request{.path = "project:/assets/flag.png"};
    texture->value = {.handle = 123, .path = request.path, .width = 32, .height = 16};
    texture->key = assets::make_texture_cache_key(request, assets.source_generation_on_owner());
    std::vector<assets::StructuredAssetLeaseRecord> records;
    records.push_back(
        {{request, texture->key},
         assets::AssetLease<assets::TextureAsset>::adopt_existing_pin_on_owner(texture)});
    assets.set_supplemental_leases_on_owner(assets::StructuredAssetLeaseSet(std::move(records)));
    return texture;
}

inline core::CompiledProject text_icon_project()
{
    using namespace core;
    const auto room = RoomId::create("room").value();
    const auto script = ScriptId::create("bootstrap").value();
    const auto variant = AssetId::create("flag-fr").value();
    const auto image = compiled::AssetKind::Image;
    const auto linear = compiled::ImageSampling::Linear;
    auto project = CompiledProject::create(
        {.identity = {ProjectId::create("icons").value(), "Icons", "1.0", "Author", "Test"},
         .settings = {{compiled::ReferenceResolution{1920, 1080}, "#000000",
                       compiled::WorldRasterPolicy::Capped},
                      {{true, 1.0, 2.0}, {true, 1.0, 2.0}},
                      {},
                      {true, true, "Start", "", std::nullopt}},
         .entrypoint = room,
         .bootstrap_module = script,
         .save_contract = "sc2:00000000000000000000000000000000",
         .localization = {"en",
                          "en",
                          {{"en", std::nullopt, true}, {"fr", std::nullopt, true}},
                          {{"en", {}}, {"fr", {}}}},
         .assets = {{AssetId::create("flag").value(),
                     image,
                     "assets/flag.png",
                     {},
                     linear,
                     32,
                     16,
                     {{"fr", compiled::LocalizedAssetRealizationState::Variant, variant}}},
                    {variant, image, "assets/flag-fr.png", {}, linear, 16, 32, {}}},
         .scripts = {{script, compiled::InlineLuaSource{"return {}"}}},
         .rooms = {{.identity = {room, {}, {}},
                    .display_name = "Room",
                    .description = TextContent{InlineText{"Room"}, TextMarkup::Plain},
                    .background = {std::nullopt, std::nullopt, compiled::BackgroundFit::Cover,
                                   std::nullopt},
                    .lifecycle = {Always{}, Always{}}}}});
    if (!project)
        for (const auto& error : project.error())
            WARN(error.message);
    REQUIRE(project);
    return std::move(project).value();
}

} // namespace noveltea::test
