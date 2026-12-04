# Editor viewport programs are never part of the runtime shader manifest.
set(NOVELTEA_EDITOR_SHADER_PROGRAMS
    editor_world_solid world/vs_mesh.sc world/fs_editor_solid.sc
)
