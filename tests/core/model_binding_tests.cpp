#include "noveltea/core/model_binding.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace noveltea::core;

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
