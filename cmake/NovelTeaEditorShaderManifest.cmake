# Editor viewport programs are never part of the runtime shader manifest.
set(NOVELTEA_EDITOR_SHADER_PROGRAMS
    editor_world_solid world/vs_mesh.sc world/fs_editor_solid.sc
    editor_outline_mask world/vs_mesh.sc world/fs_editor_outline_mask.sc
    editor_model_outline_mask world/vs_shadow_depth.sc world/fs_editor_model_outline_mask.sc
    editor_outline_composite vs_quad.sc fs_editor_outline_composite.sc
    editor_bounds editor/vs_editor_gizmo.sc editor/fs_editor_bounds.sc
    editor_hdr_intensity vs_bloom.sc fs_editor_hdr_intensity.sc
    editor_grid vs_quad.sc fs_editor_grid.sc
    editor_gizmo editor/vs_editor_gizmo.sc editor/fs_editor_gizmo.sc
)
