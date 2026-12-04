# Runtime/player programs only. Editor preview programs have a separate manifest.
set(NOVELTEA_SHADER_PROGRAMS
    triangle vs_triangle.sc fs_triangle.sc
    quad     vs_quad.sc     fs_quad.sc
    world_mesh world/vs_mesh.sc fs_quad.sc
    world_surface world/vs_mesh.sc fs_premultiplied_quad.sc
    video_alpha vs_quad.sc fs_video_alpha.sc
    video_yuv vs_video_yuv.sc fs_video_yuv.sc
    premultiplied_quad vs_quad.sc fs_premultiplied_quad.sc
    hotspot_alpha vs_quad.sc fs_hotspot_alpha.sc
    hotspot_custom vs_quad.sc fs_hotspot_custom.sc
    postprocess_tint vs_postprocess_tint.sc fs_postprocess_tint.sc
    text     vs_text.sc     fs_text.sc
    active_text_glow vs_text.sc fs_active_text_glow.sc
    imgui    vs_imgui.sc    fs_imgui.sc
    rmlui    vs_rmlui.sc    fs_rmlui.sc
    rmlui_composite vs_rmlui_composite.sc fs_rmlui_composite.sc
    rmlui_composite_filter vs_rmlui_composite.sc fs_rmlui_composite_filter.sc
    rmlui_copy vs_rmlui_composite.sc fs_rmlui_composite.sc
    rmlui_opacity vs_rmlui_composite.sc fs_rmlui_opacity.sc
    rmlui_color_matrix vs_rmlui_composite.sc fs_rmlui_color_matrix.sc
    rmlui_mask_multiply vs_rmlui_composite.sc fs_rmlui_mask_multiply.sc
    rmlui_blur vs_rmlui_blur.sc fs_rmlui_blur.sc
    rmlui_drop_shadow vs_rmlui_composite.sc fs_rmlui_drop_shadow.sc
    rmlui_gradient vs_rmlui.sc fs_rmlui_gradient.sc
    rmlui_noise_panel vs_rmlui.sc fs_rmlui_noise_panel.sc
)

set(NOVELTEA_SHADER_VARIANT_DATA
    glsl-330 linux   330
    essl-300 asm.js  300_es
    metal     osx     metal
)
