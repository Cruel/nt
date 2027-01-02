#include "ui/rmlui/stage_image_element.hpp"

#include "render/bgfx/render_host.hpp"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/PropertyIdSet.h>
#include <RmlUi/Core/RenderManager.h>

#include <algorithm>
#include <utility>

namespace noveltea::ui::rmlui {

Rml::Mesh make_stage_image_mesh(Rml::Vector2f box, RenderSurfaceExtent image,
                                const StageImageView& view, Rml::ColourbPremultiplied tint)
{
    Rml::Mesh mesh;
    Rect uv = view.crop;
    const float source_width = static_cast<float>(image.width) * uv.width;
    const float source_height = static_cast<float>(image.height) * uv.height;
    if (!(box.x > 0 && box.y > 0 && source_width > 0 && source_height > 0))
        return mesh;

    Rect quad{0, 0, box.x, box.y};
    const float scale_x = box.x / source_width;
    const float scale_y = box.y / source_height;
    if (view.fit == StageImageFit::Contain) {
        const float scale = std::min(scale_x, scale_y);
        quad.width = source_width * scale;
        quad.height = source_height * scale;
        quad.x = (box.x - quad.width) * 0.5f;
        quad.y = (box.y - quad.height) * 0.5f;
    } else if (view.fit == StageImageFit::Cover) {
        const float scale = std::max(scale_x, scale_y);
        const float width = uv.width * scale_x / scale;
        const float height = uv.height * scale_y / scale;
        uv = {uv.x + (uv.width - width) * 0.5f, uv.y + (uv.height - height) * 0.5f, width, height};
    }
    if (view.flip_x) {
        uv.x += uv.width;
        uv.width = -uv.width;
    }
    if (view.flip_y) {
        uv.y += uv.height;
        uv.height = -uv.height;
    }

    const auto vertex = [&](float x, float y) {
        mesh.vertices.push_back({{quad.x + quad.width * x, quad.y + quad.height * y},
                                 tint,
                                 {uv.x + uv.width * x, uv.y + uv.height * y}});
    };
    vertex(0, 0);
    vertex(1, 0);
    vertex(1, 1);
    vertex(0, 1);
    mesh.indices = {0, 2, 1, 0, 3, 2};
    return mesh;
}

StageImageElement::StageImageElement(const Rml::String& tag) : Rml::Element(tag) {}

void StageImageElement::set_image(StageImageToken token, RenderSurfaceExtent extent)
{
    m_shader_dirty = m_shader_dirty || token != m_token;
    m_geometry_dirty = m_geometry_dirty || extent != m_extent;
    m_token = token;
    m_extent = extent;
}

void StageImageElement::set_view(const StageImageView& view)
{
    m_geometry_dirty = m_geometry_dirty || view != m_view;
    m_view = view;
}

void StageImageElement::OnResize() { m_geometry_dirty = true; }

void StageImageElement::OnPropertyChange(const Rml::PropertyIdSet& changed)
{
    Rml::Element::OnPropertyChange(changed);
    if (changed.Contains(Rml::PropertyId::ImageColor) || changed.Contains(Rml::PropertyId::Opacity))
        m_geometry_dirty = true;
}

void StageImageElement::OnRender()
{
    auto* manager = GetRenderManager();
    if (!manager)
        return;
    if (m_shader_dirty) {
        m_shader_dirty = false;
        m_shader = {};
        if (m_token.serial != 0) {
            m_shader = manager->CompileShader(
                kStageImageShader, {{"token", Rml::Variant(m_token.serial)},
                                    {"context", Rml::Variant(static_cast<void*>(GetContext()))}});
        }
    }
    // Without a shader RmlUi would fill the quad with the plain tint.
    if (!m_shader)
        return;
    if (m_geometry_dirty) {
        m_geometry_dirty = false;
        const auto& computed = GetComputedValues();
        auto mesh =
            make_stage_image_mesh(GetBox().GetSize(), m_extent, m_view,
                                  computed.image_color().ToPremultiplied(computed.opacity()));
        // The device origin is fixed for the process, so this is the one place it is applied.
        for (auto& vertex : mesh.vertices) {
            const Rect uv = bgfx_backend::RenderHost::surface_uv(
                {vertex.tex_coord.x, vertex.tex_coord.y, 0, 0});
            vertex.tex_coord = {uv.x, uv.y};
        }
        m_geometry = manager->MakeGeometry(std::move(mesh));
    }
    m_geometry.Render(GetAbsoluteOffset(Rml::BoxArea::Content), {}, m_shader);
}

} // namespace noveltea::ui::rmlui
