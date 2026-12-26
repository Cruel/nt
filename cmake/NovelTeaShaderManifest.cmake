# Runtime/player programs only. Editor preview programs have a separate manifest.
set(NOVELTEA_SHADER_PROGRAMS
    triangle vs_triangle.sc fs_triangle.sc
    quad     vs_quad.sc     fs_quad.sc
    world_mesh world/vs_mesh.sc fs_quad.sc
    model_unlit world/vs_shadow_depth.sc world/fs_model.sc
    engine_3d_unlit world/vs_engine_3d.sc world/fs_engine_3d_unlit.sc
    engine_3d_pbr world/vs_engine_3d.sc world/fs_engine_3d_pbr.sc
    engine_3d_toon world/vs_engine_3d.sc world/fs_engine_3d_toon.sc
    engine_3d_mtoon world/vs_engine_3d.sc world/fs_engine_3d_mtoon.sc
    engine_3d_mtoon_outline world/vs_engine_3d_mtoon_outline.sc world/fs_engine_3d_mtoon_outline.sc
    shadow_opaque world/vs_shadow_depth.sc world/fs_shadow_opaque.sc
    shadow_mask world/vs_shadow_depth.sc world/fs_shadow_mask.sc
    world_surface world/vs_mesh.sc fs_premultiplied_quad.sc
    video_alpha vs_quad.sc fs_video_alpha.sc
    video_yuv vs_video_yuv.sc fs_video_yuv.sc
    premultiplied_quad vs_quad.sc fs_premultiplied_quad.sc
    graded_quad vs_quad.sc fs_graded_quad.sc
    graded_world_mesh world/vs_mesh.sc fs_graded_quad.sc
    masked_quad vs_quad.sc fs_masked_quad.sc
    stage_blur vs_quad.sc fs_stage_blur.sc
    hdr_resolve vs_quad.sc fs_hdr_resolve.sc
    deformed_quad vs_deformed_quad.sc fs_quad.sc
    weighted_quad vs_weighted_quad.sc fs_quad.sc
    masked_world_mesh world/vs_masked_mesh.sc world/fs_masked_mesh.sc
    deformed_world_mesh world/vs_deformed_mesh.sc fs_quad.sc
    deformed_masked_world_mesh world/vs_deformed_masked_mesh.sc world/fs_masked_mesh.sc
    deformed_engine_3d world/vs_deformed_engine_3d.sc world/fs_engine_3d_unlit.sc
    deformed_engine_3d_mtoon_outline world/vs_deformed_engine_3d_mtoon_outline.sc world/fs_engine_3d_mtoon_outline.sc
    hotspot_alpha vs_quad.sc fs_hotspot_alpha.sc
    hotspot_custom vs_quad.sc fs_hotspot_custom.sc
    postprocess_tint vs_postprocess_tint.sc fs_postprocess_tint.sc
    transition_dissolve vs_postprocess_tint.sc fs_transition_dissolve.sc
    transition_rule_mask vs_postprocess_tint.sc fs_transition_rule_mask.sc
    transition_wipe vs_postprocess_tint.sc fs_transition_wipe.sc
    transition_iris vs_postprocess_tint.sc fs_transition_iris.sc
    text     vs_text.sc     fs_text.sc
    active_text_glow vs_text.sc fs_active_text_glow.sc
    active_text_typewriter_fade vs_text.sc fs_text_typewriter_fade.sc
    active_text_fade_across vs_text.sc fs_text_fade_across.sc
    active_text_wave vs_text_wave.sc fs_text.sc
    active_text_shake vs_text_shake.sc fs_text.sc
    active_text_tremble vs_text_tremble.sc fs_text.sc
    active_text_nod vs_text_nod.sc fs_text.sc
    active_text_pop vs_text_pop.sc fs_text.sc
    active_text_glow_pulse vs_text.sc fs_text_glow_pulse.sc
    active_text_glitch vs_text_glitch.sc fs_text.sc
    active_text_dissolve vs_text.sc fs_text_dissolve.sc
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
