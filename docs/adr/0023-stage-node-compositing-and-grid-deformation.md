# Keep Compositing and Deformation independent of Material selection

Status: accepted design for [Visual Compositing and Grid Deformation](../rendering/plans/PRESENTATION_ROADMAP.md#1-visual-compositing--grid-deformation). Compositing Blend Modes, child clips, color matrices, Visual Masks from Image Assets and live Stage Outputs, group blur, explicit group bounds, Sway, Weighted Transform, Bend, Wave, Expand and Displacement Map are implemented; the rest is pending.

Use separate singleton Compositing and Deformation attachments under [ADR 0019](0019-stage-node-attachment-registry-and-exclusivity.md). One Compositing attachment gives the Inspector and bindings a single target across drawable kinds. When a Canvas node also flattens its subtree, that target is the completed group. Authors can use a child node to control a drawable inside the group independently.

Selecting a deformation through a Material preset would couple every new shape behavior to every supported shading model. A single stateless Deformation attachment lets an author change how a curtain moves while keeping its shading. Built-in camera and eligible shadow passes share the displaced position calculation so the silhouette stays consistent. Gameplay picking retains the undeformed geometry, following the visual offset precedent in [ADR 0005](0005-declarative-motion-and-composition-contracts.md).

## Why Multiply preserves destination coverage

Multiply shades existing coverage. On a transparent pixel it leaves the pixel transparent, even inside a flattened group. This gives ordinary quads, overlapping deformed triangles and transparent World geometry the same one-draw behavior. Full source-over Multiply would also add source coverage over empty pixels. Reconstructing that contribution in a second draw assumes a single fragment per sample, and reading a separate backdrop for arbitrary draws would consume bounded surface and pass capacity.

## Why plane deformation shares a sampler stage with skinning

The [MToon contract](0017-humanoid-characters-vrm-vrma-mtoon.md) leaves only one of the sixteen portable sampler stages unassigned when shadows and skinning are present. A primitive plane can use MToon, a Visual Mask and deformation weights together, but it cannot be a skinned Model. Reserve stage 11 for the Visual Mask and give stage 15 to either skinning or deformation in mutually exclusive vertex programs. This keeps both effects available without lowering the lighting budget or requiring more texture units.

The engine owns the displaced vertex path so camera, outline and shadow geometry agree. An arbitrary custom vertex shader cannot guarantee that agreement. Likewise, a custom fragment shader cannot guarantee application of a Visual Mask or Color Matrix on its own draw. Flattening provides an explicit boundary where an engine-controlled composite can process the completed pixels of custom-shaded children.

## Why grids share a 16-bit limit

The last index in a 255 × 255 cell grid is 65,535. It fits in an unsigned 16-bit integer, but [WebGL2 reserves the maximum index for primitive restart](https://registry.khronos.org/webgl/specs/latest/2.0/#NO_PRIMITIVE_RESTART_FIXED_INDEX). Limiting all grids to 65,535 vertices keeps one transient index path across platforms. With at most 255 cells per axis, only the 255 × 255 combination would need wider indices or partitioning.
