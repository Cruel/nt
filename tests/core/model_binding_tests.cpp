#include "noveltea/core/model_binding.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace noveltea::core;

TEST_CASE("Model morph bindings fan out across selected meshes and pin ordinals", "[model]")
{
    ModelBindingSource source;
    source.source_revision = "first";
    source.scenes = {{"Head", {0, 1}}, {"Other", {2}}};
    source.nodes = {{"Face", {}, 0}, {"Lashes", {}, 1}, {"Other", {}, 2}};
    source.morph_targets = {{"blink", "", "aa"}, {"aa", "blink"}, {"blink"}};
    const ModelBinding named{"eyes", ModelMorphSelector{"blink"}, {}};
    const ModelBinding pinned{"unnamed", ModelMorphSelector{"", 0, {}, 1}, "first"};
    const std::array bindings{named, pinned};
    const auto both = resolve_model_name(source, bindings, ModelBindingKind::Morph, 0, "eyes");
    REQUIRE(both);
    CHECK(both.value().morph_targets == std::vector<ModelMorphChannel>{{0, 0}, {1, 1}});
    const std::array<std::uint32_t, 1> lash_only{1};
    const auto one = resolve_model_morph_name(source, bindings, lash_only, "eyes");
    REQUIRE(one);
    CHECK(one.value().morph_targets == std::vector<ModelMorphChannel>{{1, 1}});
    CHECK_FALSE(resolve_model_morph_name(source, bindings, lash_only, "unnamed"));
    REQUIRE(resolve_model_binding(source, pinned));
    source.nodes.push_back({"Instance", {}, 0});
    source.scenes[0].roots.push_back(3);
    const auto shared = resolve_model_name(source, bindings, ModelBindingKind::Morph, 0, "eyes");
    REQUIRE(shared);
    CHECK(shared.value().morph_targets == std::vector<ModelMorphChannel>{{0, 0}, {1, 1}, {3, 0}});
    const ModelBinding node_only{"one", ModelMorphSelector{"", {}, 3, 1}, "first"};
    CHECK(resolve_model_binding(source, node_only).value().morph_targets ==
          std::vector<ModelMorphChannel>{{3, 1}});
    source.nodes.pop_back();
    source.scenes[0].roots.pop_back();
    source.source_revision = "second";
    CHECK(resolve_model_binding(source, pinned).error() == ModelBindingError::StaleRevision);
    std::swap(source.morph_targets[0][0], source.morph_targets[0][2]);
    CHECK(resolve_model_name(source, bindings, ModelBindingKind::Morph, 0, "eyes")
              .value()
              .morph_targets == std::vector<ModelMorphChannel>{{0, 2}, {1, 1}});
    source.morph_targets[0].push_back("blink");
    CHECK(resolve_model_binding(source, named).error() == ModelBindingError::Ambiguous);
}

TEST_CASE("Ordinal model bindings require review after source revision changes", "[model]")
{
    ModelBindingSource source;
    source.source_revision = "first";
    source.clips = {"Open", "Open"};
    const ModelBinding binding{"door-open", ModelClipSelector{{"Open", 1}}, "first"};
    REQUIRE(resolve_model_binding(source, binding).value().index == 1);
    // Same-named clips are indistinguishable by name after re-export.
    source.source_revision = "swapped";
    REQUIRE(resolve_model_binding(source, binding).error() == ModelBindingError::StaleRevision);
    REQUIRE_FALSE(validate_model_bindings(source, std::span(&binding, 1)));
    REQUIRE(
        resolve_model_name(source, std::span(&binding, 1), ModelBindingKind::Clip, 0, "door-open")
            .error() == ModelBindingError::StaleRevision);
}

TEST_CASE("Unique model node paths survive source reordering and reject ambiguity", "[model]")
{
    ModelBindingSource source;
    source.source_revision = "first";
    source.scenes = {{"Room", {0}}, {"Other", {2}}};
    source.nodes = {{"Cabinet", {1}}, {"Door", {}}, {"Door", {}}};
    const ModelBinding binding{
        "Door", ModelNodeSelector{{"Room", {}}, {{"Cabinet", {}}, {"Door", {}}}}, {}};
    REQUIRE(resolve_model_binding(source, binding).value().index == 1);
    source.source_revision = "second";
    source.nodes = {{"Door", {}}, {"Cabinet", {2, 0}}, {"Shelf", {}}, {"Door", {}}};
    source.scenes = {{"Other", {3}}, {"Room", {1}}};
    REQUIRE(resolve_model_binding(source, binding).value().index == 0);
    REQUIRE(resolve_model_name(source, std::span(&binding, 1), ModelBindingKind::Node, 0, "Door")
                .error() == ModelBindingError::WrongScene);
    source.nodes[1].children.push_back(3);
    REQUIRE(resolve_model_binding(source, binding).error() == ModelBindingError::Ambiguous);
    source.nodes[1].children = {2};
    REQUIRE(resolve_model_binding(source, binding).error() == ModelBindingError::Missing);
}

TEST_CASE("Model name lookup is scene scoped and binding keys never fall through", "[model]")
{
    ModelBindingSource source;
    source.source_revision = "one";
    source.scenes = {{"First", {0}, {0}, {0, 2}}, {"Second", {1}, {1}, {1}}};
    source.nodes = {{"Root", {}}, {"Root", {}}};
    source.clips = {"Open", "Open"};
    source.materials = {"Wood", "Wood", "NoTexture"};
    REQUIRE(resolve_model_name(source, {}, ModelBindingKind::Clip, 1, "Open").value().index == 1);
    REQUIRE(resolve_model_name(source, {}, ModelBindingKind::Material, 0, "Wood").value().index ==
            0);
    REQUIRE(
        resolve_model_name(source, {}, ModelBindingKind::Material, 0, "NoTexture").value().index ==
        2);
    const ModelBinding first{"Open", ModelClipSelector{{"Open", 0}}, "one"};
    REQUIRE(resolve_model_name(source, std::span(&first, 1), ModelBindingKind::Clip, 1, "Open")
                .error() == ModelBindingError::WrongScene);
    REQUIRE(resolve_model_name(source, std::span(&first, 1), ModelBindingKind::Node, 0, "Open")
                .error() == ModelBindingError::WrongKind);
    const ModelBinding surface{"surface", ModelMaterialSelector{{"NoTexture", {}}}, {}};
    REQUIRE(resolve_model_binding(source, surface).value().index == 2);
    REQUIRE(resolve_model_name(source, {}, ModelBindingKind::Clip, 2, "Open").error() ==
            ModelBindingError::WrongScene);
}

TEST_CASE("Model occurrences resolve scenes without implicit first-scene fallback", "[model]")
{
    ModelBindingSource source;
    source.scenes = {{"First", {}}, {"Second", {}}};
    REQUIRE(resolve_model_scene(source, {}, {}).error() == ModelBindingError::Ambiguous);
    REQUIRE(resolve_model_scene(source, 1, {}).value() == 1);
    REQUIRE(resolve_model_scene(source, 1, "First").value() == 0);
    REQUIRE(resolve_model_scene(source, 1, "Missing").error() == ModelBindingError::Missing);
    source.scenes[1].name = "First";
    REQUIRE(resolve_model_scene(source, 1, "First").error() == ModelBindingError::Ambiguous);
    source.source_revision = "revision-one";
    const ModelSceneOrdinal pinned{1, source.source_revision};
    REQUIRE(resolve_model_scene(source, {}, {}, pinned).value() == 1);
    REQUIRE_FALSE(resolve_model_scene(source, {}, "First", pinned));
    source.source_revision = "revision-two";
    REQUIRE(resolve_model_scene(source, {}, {}, pinned).error() ==
            ModelBindingError::StaleRevision);
    source.scenes.pop_back();
    REQUIRE(resolve_model_scene(source, {}, {}).value() == 0);
}

TEST_CASE("Model occurrence root selections reject overlapping subtrees and aliases", "[model]")
{
    ModelBindingSource source;
    source.scenes = {{"Room", {0, 3}}, {"Other", {4}}};
    source.nodes = {{"Cabinet", {1, 2}}, {"Door", {}}, {"Shelf", {}}, {"Chair", {}}, {"Lamp", {}}};
    const std::vector<ModelBinding> bindings{
        {"door-alias", ModelNodeSelector{{"Room", {}}, {{"Cabinet", {}}, {"Door", {}}}}, {}}};
    const auto resolve = [&](std::vector<std::string> roots) {
        return resolve_model_subtrees(source, bindings, 0, roots);
    };
    const auto whole = resolve_model_subtrees(source, bindings, 0, {});
    REQUIRE(whole);
    CHECK(whole.value().roots == std::vector<std::uint32_t>{0, 3});
    CHECK(whole.value().nodes == std::vector<std::uint32_t>{0, 1, 2, 3});
    const auto nested = resolve({"door-alias", "Chair"});
    REQUIRE(nested);
    CHECK(nested.value().nodes == std::vector<std::uint32_t>{1, 3});
    CHECK(resolve({"Cabinet", "Door"}).error() == ModelBindingError::OverlappingRoots);
    CHECK(resolve({"Door", "Cabinet"}).error() == ModelBindingError::OverlappingRoots);
    CHECK(resolve({"Door", "door-alias"}).error() == ModelBindingError::OverlappingRoots);
    CHECK(resolve({"Lamp"}).error() == ModelBindingError::Missing);
    CHECK(resolve({}).error() == ModelBindingError::Missing);
}
