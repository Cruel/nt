# Assets, Shaders, and Materials

Use [`../guides/presentation-and-localization.md`](../guides/presentation-and-localization.md) for
Asset/Material/shader ownership and [`../reference/materials.md`](../reference/materials.md) for
the exact generated shader roles, reserved uniforms/samplers, parameter defaults, and sampler
policies.

## Workflow essentials

- Add files with `noveltea asset import <path>...` (`noveltea asset audit` lists unregistered files
  under `assets/`). Preserve complete import/provenance metadata on Asset records.
- Materials are semantic records rooted in engine presets or another Material. Shader source lives
  under `shaders/` (not a Shader record or Asset). Reuse shared logic via `#include`.
- Compile native shaders with `noveltea shaders compile` (raw forwarding: `noveltea shaderc ...`).

## Shader-authoring invariants

- **Premultiplied alpha output:** Material fragment outputs are premultiplied RGBA unless a role
  explicitly documents otherwise. For straight-alpha colors, `#include "noveltea_shader.sc"` and
  write `noveltea_premultiply_alpha(color)` (`vec4(rgb * a, a)`) to `gl_FragColor`. Do **not**
  double-premultiply `engine.postprocess_source` (it is already premultiplied).
- **Author texture interpretation:** Author-owned slots sample stored bytes as `colorSpace: linear` and
  `alphaInterpretation: straight` by default. Use `srgb` for color artwork that needs linear light, never
  for masks or packed channels. For `premultiplied` images, bind a `vec4` parameter to
  `engine.premultiplied_textures` and read the slot through
  `noveltea_straight_texel(texel, u_name, stage)`.
- **Curves and gradients:** Give a Material parameter type `curve` or `gradient` to author 1 to 16
  stops inline instead of making a ramp texture. In the shader declare `uniform vec4 u_name;`, include
  `noveltea_shader.sc`, and call `noveltea_sample_curve(u_name, t)` or
  `noveltea_sample_gradient(u_name, t)`, which returns straight-alpha **linear-light** RGBA. The Material
  then reserves one sampler stage: `10` on `engine-3d`, `15` on `simulation`, `particle-process` and
  `particle-draw`, `12` on other roles.
  `engine-3d-mtoon` does not support them.
- **Scene `shaderOutput` (`sdr` vs `sdr-and-linear-hdr`):** Custom scene fragments (`engine-2d`,
  `engine-3d`, `particle-draw`) default to `shaderOutput: sdr`. To certify a custom fragment for both SDR and linear
  HDR pipelines, set `shaderOutput: sdr-and-linear-hdr`, declare renderer-owned `uniform vec4
u_outputPipeline;` so it reflects in every compiled variant, and convert outputs with
  `noveltea_shader.sc` helpers (`noveltea_output_is_linear_hdr`, `noveltea_output_from_linear`,
  `noveltea_output_from_srgb`). In the HDR branch read `s_texColor` color through
  `noveltea_draw_texture_to_linear`, because a flattened group already holds linear light.
- **Reserved renderer inputs:** Renderer-owned samplers and uniforms come from the selected role in
  [`../reference/materials.md`](../reference/materials.md); never override their sources in
  authoring data.
- **Particles:** A custom `particle-process` fragment includes `nt_particle_process.sh`, defines
  `nt_particle_spawn` and `nt_particle_step`, and writes `nt_particle_state0..2` to `gl_FragData[0..2]`.
  Ages and lifetimes are seconds. Derivatives, `gl_FragCoord` and `discard` are compile errors: sample
  with `texture2DLod`, and set `lifetime` to 0 to drop a particle.
- **World3D (`engine-3d`) ceilings:** Stay within WebGL 2 / GLES 3.0 floors across `glsl-330`,
  `essl-300`, and `metal`: **7 vertex attributes** (`a_position`, `a_normal`, `a_tangent`,
  `a_texcoord0`, `a_color0`, `a_indices`, `a_weight`) and **16 sampler stages (`0..15`)** — stages
  `0..10` material/MToon textures, `11` the renderer-owned Visual Mask (`s_visualMask`), `12..14`
  shadow maps (`s_shadowMap0..2`), and `15` mutually exclusively GPU skinning matrices
  (`s_skinMatrices`) or deformation weights (`s_deformWeights`). On `engine-2d`, stages `13..15`
  are reserved for `s_videoAlpha`, `s_visualMask`, and `s_deformWeights`. Use `highp` float for
  world positions, light vectors, shadow depth, and PBR specular math; avoid dynamic sampler-array
  indexing. Custom vertex-stage shaders cannot act as shadow casters or deformed drawables.
- **Data roles (`simulation`, `particle-process`):** These write raw numbers to `gl_FragData`, not color:
  no premultiplication, no `shaderOutput`. A `simulation` shader reads its previous state from
  `s_prevState0..3` (stages `0..3`), author textures start at stage `4`, and impulses arrive in
  `u_impulsePos[8]`, `u_impulseDir[8]` and `u_impulseCount`.
- **Particles:** Include `nt_particle_process.sh` and define `nt_particle_spawn` and `nt_particle_step`.
  Particle shaders see `position`, `velocity`, `age` and `lifetime` in seconds through `NtParticle`. Never
  read `s_particleState*` directly, because half-float devices store age in other units.
- **ActiveText (`active-text`) per-glyph rules:** Text draws run per-glyph against the hybrid
  coverage/SDF atlas (`s_textAtlas`, stage `0`) with renderer-owned `u_textStyleOutline`,
  `u_textStyleShadow`, `u_textStyleGlow`, and `u_textStyleParams`. `[fx=material-id ...]` spans
  affect glyphs without warping inline `[icon=...]` images (icons inherit reveal/tint only).
  Inner Material spans replace outer ones.
