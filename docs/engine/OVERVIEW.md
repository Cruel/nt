# Engine Documentation Overview

## Purpose

Use this entrypoint before changing authoring project/entity schemas, command behavior, validation, editor integration for project records, runtime/export status for entities, or component docs under `docs/engine/`.

The engine docs are current behavior documentation, not just planning notes. Update the relevant component document when code changes alter user-visible or agent-relevant behavior.

## Current Component Documents

Read the specific component doc before changing its schema, commands, editor UI, preview, runtime/export behavior, or validation:

- `docs/engine/PROJECT.md` — root project document, metadata, settings, runtime defaults, and project-wide references.
- `docs/engine/ASSET.md` — authoring assets, import metadata, asset editor/library behavior, runtime/export status.
- `docs/engine/ANIMATION.md` — first-class raster Animation resources, named sprite and opaque-video motions, canonical media preparation, production resource realization, and current scope.
- `docs/engine/MOTION_TRACK.md` — seekable spatial motion definitions, timing and blend contracts, reusable YAML records, and current implementation scope.
- `docs/engine/ROOM.md` — typed Room definitions, owner-local Features, Hotspot target geometry, placements/exits, lifecycle pipeline, and mutable room state.
- `docs/engine/CHARACTER.md` — immutable Character definitions, actor state, poses/expressions, and current scaffolding.
- `docs/engine/DIALOGUE.md` — the specialized dialogue graph/program, call-return and state semantics, and current scaffolding.
- `docs/engine/SCENE.md` — the Scene program and frame contract, call-return and safe-point semantics, and current scaffolding.
- `docs/engine/INTERACTABLE.md` — unique Interactable definitions, owner-local Features, semantic Hotspot targets, and placement/location/state separation.
- `docs/engine/ITEM.md` — retirement boundary for the former Item Definition/Item Stack project model; current inventory objects use exact Interactable Instances.
- `docs/engine/VERB.md` — named Verb slots, Subject Selectors, binding order, localized command templates, availability, and definition-local fallback.
- `docs/engine/INTERACTION.md` — Character/Interactable/Feature subject identity, Interaction matching, typed programs, outcomes, and mutable-state effects.
- `docs/engine/MAP.md` — exit-backed map presentation and selection without duplicate navigation topology.
- `docs/engine/SCRIPT_MODULE.md` — Lua module ownership, explicit execution, yielding, save, and package rules.
- `docs/engine/LAYOUT.md` — authored RmlUi layouts, system layout roles, source files, preview, export, and runtime mounting.
- `docs/engine/SHADER.md` — source-backed Material shader programs, compiler reflection, derived program identity, canonical ActiveText Material binding, and runtime/export status; there is no authored Shader-record collection or direct ActiveText shader path.
- `docs/engine/MATERIAL.md` — Material Presets, single-parent sparse inheritance, source-backed shader overrides, reflected interfaces, preview, and runtime/export status.
- `docs/engine/MATERIAL_AUTHORING_CUTOVER_CERTIFICATION.md` — final #292 cutover boundary and cross-seam certification evidence for the Material/preset/source-file architecture.
- `docs/engine/VARIABLE.md` — project Variables/Global Properties, typed Property resolution, mutation, saves, and Lua APIs.
- `docs/engine/TRAIT.md` — Property-backed Trait declarations, attachments, precedence, validation, discovery, and runtime behavior.
- `docs/engine/GAMEPLAY_COMMAND.md` — shared typed Gameplay Commands, operands/results, atomic mutation groups, yielding boundaries, and reusable editor/runtime execution.
- `docs/engine/TEST.md` — authoring tests, semantic recorder/playback inputs, stable identities, test editor, and playback integration.

## Migration Context

- `docs/migration/STATUS.md` and `docs/architecture/RUNTIME_CAPABILITY_DISPOSITION.md` record
  final migration dispositions and independently deferred work.
- `docs/architecture/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md` is the permanent contract for
  owner-qualified Features, Room/Interactable Hotspot geometry, semantic target dispatch,
  runtime-generated masks, and world pointer routing.

## Code Areas

- Core engine/runtime C++ code lives under `engine/`.
- Authoring project schema, entity operations, validators, and export adapters live under `editor/src/shared/`.
- Entity editors live under `editor/src/renderer/editors/`.
- Command-bus-backed entity mutations live in shared/editor operation modules and must preserve undo/redo and dirty state.

## Agent Rules

When changing an entity shape, update the component doc's data model, validation, command behavior, editor behavior, runtime/export status, known gaps, and implementation-file list as needed.

Do not rely on `refs/NovelTea/` as a compatibility contract. If legacy reference behavior is intentionally preserved or rejected, document that decision in the component doc's legacy/reference or known-gaps section.

If a new entity or substantial component is added, create a matching component document under `docs/engine/` using the existing component document structure, then link it from this overview.
