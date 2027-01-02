#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ui/rmlui/stage_image_element.hpp"
#include <noveltea/assets/typed_assets.hpp>
#include <noveltea/core/camera_feed_mapping.hpp>
#include <noveltea/core/feature_view.hpp>
#include <noveltea/core/layout_contracts.hpp>
#include <noveltea/core/message_realization.hpp>
#include <noveltea/core/rich_text.hpp>
#include <noveltea/render/material.hpp>

#include <RmlUi/Core/CompiledFilterShader.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementInstancer.h>
#include <RmlUi/Core/Geometry.h>

namespace Rml {
class Event;
}

namespace noveltea::ui::rmlui {

struct TextIconSource {
    assets::TextureAssetRequest request;
    Vec2 dimensions;
};

[[nodiscard]] std::optional<TextIconSource> resolve_text_icon(const core::CompiledProject* project,
                                                              std::string_view locale,
                                                              const core::AssetId& id);

struct ActiveTextComponentSnapshot {
    std::string title;
    std::string body;
    core::RichTextDocument rich_text;
    bool awaiting_continue = false;
    bool page_break = false;
    float reveal_progress = 1.0f;
};

struct TypedMapViewComponentSnapshot {
    std::optional<core::MapView> map;
    bool open = true;
    core::compiled::InitialMapMode mode = core::compiled::InitialMapMode::FullMap;
    std::optional<core::MapLocationId> focused_location;
    double pan_x = 0.0;
    double pan_y = 0.0;
    double zoom = 1.0;
};

[[nodiscard]] std::string escape_rml(std::string_view value);
[[nodiscard]] ActiveTextComponentSnapshot
make_active_text_snapshot(const core::TypedRuntimeUIViewState& state,
                          const ShaderMaterialProject* shader_materials = nullptr);
[[nodiscard]] TypedMapViewComponentSnapshot
make_map_view_snapshot(const core::TypedRuntimeUIViewState& state,
                       std::optional<core::MapId> map = std::nullopt);
[[nodiscard]] std::string map_view_rml(const TypedMapViewComponentSnapshot& snapshot);

class NtTrElement final : public Rml::Element {
public:
    RMLUI_RTTI_DeclareWithParent(NtTrElement,
                                 Rml::Element) explicit NtTrElement(const Rml::String& tag);
    [[nodiscard]] bool realize(const core::MessageRealizer& realizer, std::string_view locale);
};

class NtActiveTextElement final : public Rml::Element {
public:
    RMLUI_RTTI_DeclareWithParent(NtActiveTextElement,
                                 Rml::Element) explicit NtActiveTextElement(const Rml::String& tag);
    void set_snapshot(const ActiveTextComponentSnapshot& snapshot);
};

class NtMapViewElement final : public Rml::Element {
public:
    RMLUI_RTTI_DeclareWithParent(NtMapViewElement,
                                 Rml::Element) explicit NtMapViewElement(const Rml::String& tag);
    void set_snapshot(const TypedMapViewComponentSnapshot& snapshot);
    [[nodiscard]] std::optional<core::MapId> requested_map() const;

protected:
    void ProcessDefaultAction(Rml::Event& event) override;
    void OnAttributeChange(const Rml::ElementAttributes& changed_attributes) override;

private:
    void refresh();
    void sync_state_attributes();
    void emit_state_change();
    void apply_state_attributes();
    [[nodiscard]] Rml::Element* semantic_location_element(const core::MapLocationId& location);
    [[nodiscard]] Rml::Element*
    semantic_connection_element(const core::MapConnectionId& connection);
    [[nodiscard]] const core::MapLocationView* pick_location(double x, double y) const;
    [[nodiscard]] const core::MapConnectionView* pick_connection(double x, double y) const;

    std::optional<core::MapView> m_map;
    std::optional<core::MapId> m_bound_map;
    bool m_initialized = false;
    bool m_open = true;
    core::compiled::InitialMapMode m_mode = core::compiled::InitialMapMode::FullMap;
    std::optional<core::MapLocationId> m_focused_location;
    double m_pan_x = 0.0;
    double m_pan_y = 0.0;
    double m_zoom = 1.0;
    bool m_syncing_attributes = false;
};

struct CameraFeedBinding {
    StageImageToken token;
    RenderSurfaceExtent extent;
    bool operator==(const CameraFeedBinding&) const = default;
};

class NtCameraFeedElement final : public Rml::Element {
public:
    RMLUI_RTTI_DeclareWithParent(NtCameraFeedElement,
                                 Rml::Element) explicit NtCameraFeedElement(const Rml::String& tag);

    // Explicit context admission and declared port list from RuntimeUI / focused preview.
    // Ineligible contexts (Shell, WorldOverlay, Canvas Layout, LayoutSurface, system roles)
    // leave admitted = false so the element always fails closed.
    void set_admission(bool admitted,
                       const std::vector<core::LayoutFeedPortDefinition>* declared_ports);
    void set_port_binding(std::string_view port, std::optional<CameraFeedBinding> binding);
    void clear_bindings();

    [[nodiscard]] std::string_view bound_port() const noexcept;
    [[nodiscard]] bool admitted() const noexcept;
    [[nodiscard]] bool connected() const noexcept;
    [[nodiscard]] bool view_valid() const noexcept;
    [[nodiscard]] const core::CameraFeedView& view() const noexcept;
    [[nodiscard]] core::CameraFeedMapping current_mapping() noexcept;
    [[nodiscard]] std::optional<RenderSurfaceExtent> active_extent() const noexcept;
    // Whether the bound port asks to forward input. Such a display can take focus.
    [[nodiscard]] bool forwards_input() const noexcept { return m_forwards_input; }

protected:
    void OnRender() override;
    void OnResize() override;
    void OnAttributeChange(const Rml::ElementAttributes& changed_attributes) override;
    void OnPropertyChange(const Rml::PropertyIdSet& changed) override;

private:
    void refresh_view_from_attributes();
    void refresh_active_binding();
    void update_placeholder();

    bool m_admitted = false;
    std::vector<core::LayoutFeedPortDefinition> m_declared_ports;
    std::map<std::string, CameraFeedBinding, std::less<>> m_bindings;
    std::string m_port;
    bool m_port_declared = false;
    bool m_forwards_input = false;
    bool m_view_valid = true;
    core::CameraFeedView m_view;
    std::optional<CameraFeedBinding> m_active_binding;
    bool m_connected = false;
    Rml::Geometry m_geometry;
    Rml::CompiledShader m_shader;
    bool m_geometry_dirty = true;
    bool m_shader_dirty = true;
    bool m_placeholder_dirty = true;
};

class RuntimeUiComponentRegistry {
public:
    RuntimeUiComponentRegistry();
    ~RuntimeUiComponentRegistry();

    RuntimeUiComponentRegistry(const RuntimeUiComponentRegistry&) = delete;
    RuntimeUiComponentRegistry& operator=(const RuntimeUiComponentRegistry&) = delete;

    [[nodiscard]] const std::vector<std::string>& registered_tags() const noexcept;

private:
    void register_component(const char* tag, Rml::ElementInstancer* instancer);

    std::unique_ptr<Rml::ElementInstancer> m_translation;
    std::unique_ptr<Rml::ElementInstancer> m_active_text;
    std::unique_ptr<Rml::ElementInstancer> m_map_view;
    std::unique_ptr<Rml::ElementInstancer> m_camera_feed;
    std::vector<std::string> m_tags;
};

} // namespace noveltea::ui::rmlui
