# Single-Source Stage Node Attachment Registry and Primary Drawable Exclusivity

Status: proposed (2026-12-18; specification: `Cruel/nt#856`; follows ADRs `0003`, `0005`, `0008`, `0010`, and `0015`).

## Decision

Unify `Stage Node` attachment eligibility, exclusivity, pairing, and Editor UI grouping into a single declarative contract registry—mirroring `engine/material-contracts/material-contract-registry.json`—and tighten two remaining structural ambiguities on `Stage Node` while keeping NovelTea's composable attachment model intact:

1. **Declarative Single-Source Attachment Registry with C++ and TypeScript Codegen:**
   - Add `engine/spatial-contracts/stage-node-attachment-registry.json` as the sole authority for `Stage Node` attachment/capability rules: coordinate-space eligibility (`canvas-2d`, `world-3d`, or both), cardinality (`singleton` vs. `multi`), mutual-exclusivity groups, required/overlay pairings, billboard incompatibilities, and Editor `+ Add Attachment` grouping (`common` vs. `advanced`).
   - Generate both `engine/include/noveltea/core/stage_node_attachment_registry.generated.hpp` (consumed by `noveltea_domain` validation in `spatial_stage.cpp` and native authoring contract checks in `tools/project_authoring/contracts.cpp`) and `editor/src/shared/project-schema/stage-node-attachment-registry.generated.ts` (consumed by TypeScript schemas, editing helpers, and the Stage Editor's `+ Add Attachment` menu) via `scripts/generate-stage-node-attachment-registry.mjs`, gated by `--check` in `pnpm -C editor run check` and CI alongside a C++↔TS parity test.
   - Eliminates the existing 4-way hand-maintained drift between C++ runtime validation, native authoring contracts, TypeScript Zod schemas, and Editor UI gating.

2. **Primary Drawable Mutual Exclusivity (Preserving Required & Overlay Pairings):**
   - Generalize `model.drawable_conflict` so all four primary drawables on a `Stage Node`—`visual` (including `visualColor` / `materialApplication` visual quads), `mesh`, `model`, and `text`—are mutually exclusive (at most one primary drawable per node).
   - Explicitly preserve the two intentional multi-attachment pairings:
     - **Diegetic `3D World` UI:** `layoutSurface` continues to require one un-materialed `plane` `mesh` and allows at most one rectangular `inputRegion` on the same node.
     - **`2D Canvas` Layout Overlay:** `canvasLayout` remains valid both standalone and layered atop a `2D Canvas` `visual` on the same node (preserving `tests/projects/feature-lab/records/rooms/world-composition.yaml` unchanged).
   - Composable non-drawable attachments (`inputRegions`, `dropSurface`, `light`, `camera`, `controller`, `reactiveDrivers`, `motion`, and `2D Canvas` `flatten`) remain attachable alongside primary drawables subject to the registry's space, singleton, and billboard rules.

3. **`Composition` Mount Exclusivity:**
   - A `Stage Node` mounting a `composition` is a mount container (owning `transform`, `visible`, `inputs`, `bindings`, `children`, `motion`, `reactiveDrivers`, `controller`, and optional `inputRegions`/`dropSurface`) and may not also carry primary drawables (`visual`, `mesh`, `model`, `text`), `camera`, `light`, `layoutSurface`, or `canvasLayout` on the same node.

4. **Typed Creation Presets + Clean Exclusion in the Stage Editor:**
   - The Stage Editor presents Godot-style typed presets (including a raw empty `Node` and compound presets like `3D Layout Panel`) while authoring standard composable `StageNode` YAML underneath—without introducing separate serialized node subclasses.
   - The Inspector displays only attachments present on the selected node and populates `+ Add Attachment` strictly from the generated registry, omitting invalid, conflicting, cross-space, and already-present attachments completely rather than cluttering the menu with disabled entries, while separating remaining valid additions into contextual **Common** and **Advanced** groups.

## Considered Options

- **Keep hand-written validation across C++ and TypeScript with only a parity test:** Rejected because four independent copies (`spatial_stage.cpp`, `contracts.cpp`, `authoring-spatial.ts`, and Stage Editor UI) have already drifted in practice, and agents adding future attachments would still have to discover and update all four call sites manually.
- **Query the native authoring worker asynchronously to build the `+ Add Attachment` menu:** Rejected because Inspector menus must open synchronously without IPC round-trips, and the generated static registry already keeps UI and native rules bit-identical.
- **Enforce exclusivity only in the Editor UI while leaving C++ permissive:** Rejected because YAML/CLI authors and AI agents could still author ambiguous multi-drawable nodes (`visual` + `text`, `composition` + `mesh`) whose bounds, resize handles, and tree identity conflict with the Editor's model.
- **Also make `canvasLayout` exclusive with `visual`:** Rejected because `feature-lab` (`world-composition.yaml`) intentionally overlays a bounds-pinned `canvasLayout` onto a `2D Canvas` sprite node, and `canvasLayout` acts as a 2D UI overlay rather than competing world geometry.

## Consequences

- Adding a future `Stage Node` attachment requires editing one declarative registry entry, running the generator, and implementing the domain/render contract—automatically updating C++ validation, TypeScript schemas, and the Stage Editor's `+ Add Attachment` menu together.
- Existing project fixtures across `tests/projects/` (including all of `feature-lab`) remain valid without migration; any hand-authored YAML violating the new primary-drawable or `composition`-mount rules fails closed consistently across CLI validation, Editor validation, and engine admission without incrementing schema versions under `SCHEMA_VERSION_POLICY.md`.
