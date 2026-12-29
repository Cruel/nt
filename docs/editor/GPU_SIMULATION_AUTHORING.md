# GPU Simulation Authoring

How the editor authors Simulation Surfaces, Particle Emitters and Stage impulses. Runtime rules are in
[Spatial Stage contracts](../architecture/SPATIAL_STAGE_CONTRACTS.md#particle-emitters).

## Simulation Surface

Add the attachment to a Stage or Composition Node after creating a simulation-role Material. Enable
the pointer brush on a Simulation Surface or Reactive Spring, and supply explicit bounds when the
Node has no supported geometry. Use the Composition Contract to publish a local surface or
re-export a nested Composition's public surface. Apply those contract changes together. Stage Node
Material texture overrides can select an Image Asset, a local surface or a mounted public surface.
Use **Inject Stage impulse** in a Scene for a local UV impulse or a spring channel velocity kick.

## Particle Emitter

Create a Particle Process and a Particle Draw Material, then add the attachment to a Stage or
Composition Node. Lowering **Max particles** below the burst size lowers the burst in the same edit.
Bind Composition inputs to `emitting`, `rateScale` or `speedScale`. Motion Tracks animate only the two
numeric scales. In a Scene, use **Set particle emitting** to start, stop or clear the saved override,
**Trigger particle burst** for one burst, and **Inject Stage impulse** to push existing particles.

The Simulation Surface and Particle Emitter Inspectors share their Material and stepping fields in
`editors/stages/inspector/StageGpuStateFields.tsx`.
