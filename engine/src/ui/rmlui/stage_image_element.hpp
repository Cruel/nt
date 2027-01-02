#pragma once

#include "noveltea/math/geometry.hpp"
#include "noveltea/render/render_surface.hpp"

#include <RmlUi/Core/CompiledFilterShader.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Geometry.h>
#include <RmlUi/Core/Mesh.h>

#include <cstdint>

namespace noveltea::ui::rmlui {

// Draw right to one leased Stage image in one RmlUi context. BgfxRenderInterface issues it and
// never reuses a serial, so a token from another context or a retired image draws nothing.
struct StageImageToken {
    std::uint64_t serial = 0;
    bool operator==(const StageImageToken&) const = default;
};

// Renderer-private CompileShader() name. RCSS decorators cannot produce it: shader() always
// compiles as "shader" and its text never reaches this route.
inline constexpr const char* kStageImageShader = "noveltea-stage-image";

enum class StageImageFit : std::uint8_t {
    Stretch,
    Contain,
    Cover
};

struct StageImageView {
    // Logical top-left UVs of the completed image.
    Rect crop{0, 0, 1, 1};
    StageImageFit fit = StageImageFit::Stretch;
    bool flip_x = false;
    bool flip_y = false;
    bool operator==(const StageImageView&) const = default;
};

// One quad in element space with logical top-left UVs. Contain leaves its bars undrawn, so the
// element's own background shows there.
[[nodiscard]] Rml::Mesh make_stage_image_mesh(Rml::Vector2f box, RenderSurfaceExtent image,
                                              const StageImageView& view,
                                              Rml::ColourbPremultiplied tint);

// Displays a leased Stage image as ordinary RmlUi content. Deliberately has no registered tag:
// only engine code can create one and hand it a token.
class StageImageElement final : public Rml::Element {
public:
    explicit StageImageElement(const Rml::String& tag);

    void set_image(StageImageToken token, RenderSurfaceExtent extent);
    void set_view(const StageImageView& view);

protected:
    void OnRender() override;
    void OnResize() override;
    void OnPropertyChange(const Rml::PropertyIdSet& changed) override;

private:
    StageImageToken m_token;
    RenderSurfaceExtent m_extent;
    StageImageView m_view;
    Rml::Geometry m_geometry;
    Rml::CompiledShader m_shader;
    bool m_geometry_dirty = true;
    bool m_shader_dirty = true;
};

} // namespace noveltea::ui::rmlui
