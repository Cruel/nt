# Archive Documentation Overview

## Purpose

`docs/archive/` contains historical plans and reports. These files help explain why earlier decisions were made, but they are not current implementation requirements unless a current document explicitly references them.

## Rules For Agents

- Do not start implementation work from an archive document alone.
- Prefer current docs under `docs/OVERVIEW.md` and the relevant area overview.
- If an archive report contains still-relevant information, copy or summarize the current requirement into an active doc instead of linking agents directly to stale history.
- Do not add new reports here. Reports, audits and certification results go in the owning GitHub issue; only finished documents that already exist under `docs/` move to the archive.

## Current Contents

- `docs/archive/plans/SPATIAL_PRESENTATION_ROADMAP.md` is the completed Phases 1–5C and 3DA–3DD spatial presentation roadmap. Active follow-on presentation and VFX specs live in `docs/rendering/plans/PRESENTATION_ROADMAP.md`.
- Finished spatial certifications:
  - `docs/archive/reports/spatial-final-certification.md` (Phase 1, #664) and
    `docs/archive/reports/spatial-phase2-certification.md` (motion, #687). Current checks are in
    `docs/build/SPATIAL_QUALIFICATION.md`.
  - `docs/archive/reports/spatial-bgfx-module-cleanup.md` (#665) and
    `docs/archive/reports/spatial-stage-module-cleanup.md` (#666). Current rules are in
    `docs/rendering/RENDERER.md`.
  - `docs/archive/reports/editor-viewport-world-overlays.md`: outlines and handles (#691, #695). Current rules
    are in `docs/editor/preview/STAGE_VIEWPORT.md`.
  - `docs/archive/reports/spatial-phase3-certification.md` (typography, #725, #741) and
    `docs/archive/reports/canonical-yaml-and-vn-loop-certification.md` (YAML and icons, #794). Current rules are
    in `docs/rendering/ACTIVE_TEXT.md` and `docs/rendering/FONTS_AND_GLYPHS.md`.
  - `docs/archive/reports/room-stage-certification.md` (#736) and
    `docs/archive/reports/spatial-phase4-certification.md` (Stage Controllers, #756). Current rules are in
    `docs/engine/ROOM.md` and `docs/ui/RMLUI_RUNTIME_UI.md`.
  - `docs/archive/reports/spatial-phase5a-certification.md` (Player Profiles and rollback, #767) and
    `docs/archive/reports/spatial-phase5b-certification.md` (audio, #776). Current rules are in
    `docs/runtime/STATE_AND_PLAYBACK.md` and `docs/runtime/AUDIO_PLAYBACK.md`.
- `docs/archive/reports/spatial-2d-baseline.md` and `docs/archive/reports/spatial-reference-fixtures.md` are the
  former 2D performance gate and fixture procedure, with their measurements. Current rules are in
  `docs/build/SPATIAL_QUALIFICATION.md`.
- `docs/archive/reports/EDITOR_AGENT_GUIDE.md`, `docs/archive/reports/ITEM.md` and
  `docs/archive/reports/MIGRATION_OVERVIEW.md` were merged into `docs/editor/OVERVIEW.md` and
  `docs/editor/workbench/WORKBENCH.md`, `docs/engine/INTERACTABLE.md`, and `AGENTS.md`.
- `docs/archive/reports/TWINK_MIGRATION_BASELINE.md` (#700) and
  `docs/archive/reports/TWINK_MIGRATION_CERTIFICATION.md` (#704) record the switch to the current Twink library.
  Current rules are in `docs/rendering/ANIMATION_AND_TWEENING.md` and `docs/engine/MOTION_TRACK.md`. Release
  checks on other platforms are on #706.
- Finished model certifications, all under `docs/archive/reports/`: `model-foundation-certification.md` (#786),
  `lighting-materials-certification.md` (#805), `animated-models-certification.md` (#815) and
  `humanoid-characters-certification.md` (#827). Current rules are in `docs/rendering/MODELS.md` and
  `docs/architecture/SPATIAL_STAGE_CONTRACTS.md`.
- `docs/archive/plans/MODEL_FOUNDATION_SPEC.md` and `docs/archive/plans/MODEL_FORMAT_RESEARCH.md` are the
  finished 3D model specification (#777) and its research. Current rules are in
  `docs/rendering/MODELS.md`.
- `docs/archive/reports/RENDERING_STACK.md` is the former rendering ownership document. Current
  ownership is in `docs/rendering/RENDERER.md`; current Material rules are in
  `docs/rendering/MATERIALS_AND_SHADERS.md`. Its text and RmlUi details are kept here for background.
- `docs/archive/plans/SHADER_MATERIAL_PLAN.md` and
  `docs/archive/reports/MATERIAL_AUTHORING_CUTOVER_CERTIFICATION.md` are the first shader and Material
  plan and the finished #292 cutover record.
- `docs/archive/plans/ACTIVE_TEXT_FONT_RESOLVER_IMPLEMENTATION_PLAN.md` and
  `docs/archive/plans/TEXT_FONT_STYLE_PLAN.md` are the finished font family and synthetic style plans.
  Current rules are in `docs/rendering/FONTS_AND_GLYPHS.md`.
- `docs/archive/reports/BUILT_IN_LAYOUT_AUDIT.md` is the audit of the built-in system Layouts and its
  proposed menu redesigns. Current rules are in `docs/ui/RMLUI_RUNTIME_UI.md`.
- `docs/archive/reports/NATIVE_CLI_CUTOVER_HISTORY.md` preserves the retired
  ScriptC/QuickJS host, partial native candidate, staged #474 cutover evidence
  and old cache/daemon contracts. The active command reference is
  `docs/editor/CLI.md`.
- `docs/archive/plans/CLI_RENDERING_PLAN.md` and
  `docs/archive/reports/FOCUSED_RENDER_OPTIMIZATION_835.md` are the finished `noveltea render` plan and
  its performance work. Current rules are in `docs/editor/CLI_RENDERING.md`.
- `docs/archive/plans/NATIVE_CLI_CUTOVER_HANDOFF.md` and `docs/archive/reports/SCRIPTC_COMPATIBILITY.md`
  describe the switch from the retired ScriptC CLI to C++.
- `docs/archive/reports/CLI_PERFORMANCE.md` is the validation performance log (#571 to #837), with raw data
  in `docs/archive/reports/cli-performance-baselines/`. Current rules are in `docs/editor/CLI_DAEMON.md`.
- `docs/archive/reports/EDITOR_CONTROL_COVERAGE_607.md` is the editor control audit (#607). The control
  classes and the coverage check are now in `docs/editor/workbench/WORKBENCH.md`.
- `docs/archive/reports/FEATURE_LAB_PERFORMANCE_DIAGNOSIS.md` is the Feature Lab stutter
  diagnosis. Its lasting rule about prediction is in `docs/runtime/OVERVIEW.md`.
- `docs/archive/reports/TRANSPARENT_VIDEO_TRACER.md` is the transparent video proof (#408) and its
  measurements. Current rules are in `docs/assets/NATIVE_VIDEO.md`.
- `docs/archive/reports/ASSET_MEMORY_MEASUREMENTS.md` explains how the built-in asset memory ceilings
  were chosen. Current rules are in `docs/assets/ASSET_MEMORY_PROFILES.md`.
- `docs/archive/reports/VIDEO_AUTHORING_AUDIT.md` is the video authoring audit of 2026-12-19. The
  resulting plan is `docs/editor/plans/VIDEO_AUTHORING.md` (#866).
- `docs/archive/reports/AUTHORING_GRAPH_AND_FOCUSED_PREVIEW_VERIFICATION.md` is the verification report
  for the dependency graph and focused previews. Current rules are in
  `docs/editor/project/AUTHORING_DEPENDENCY_GRAPH.md` and
  `docs/editor/preview/ENGINE_PREVIEW_COMMUNICATION.md`.
- `docs/archive/reports/AGENT_AUTHORING_AUDIT_FOLLOWUP.md` is the completed agent-authoring audit
  follow-up.
- `docs/archive/reports/NATIVE_INTEGRATION_608.md` is the completed native Save, recovery and conflict
  certification (#608). Current rules are in
  `docs/editor/project/PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md` and
  `docs/editor/project/PROJECT_SAVE_UNITS_AND_RECOVERY.md`.
- `docs/archive/reports/SPATIAL_EDIT_PERFORMANCE_676.md` is the spatial edit performance log (#676, #669).
- `docs/archive/reports/PROJECT_VALIDATION_AND_SAVING_CERTIFICATION.md` is the Project validation and Save test
  ledger. Its outstanding items are on #609.
- `docs/archive/reports/PLATFORM_LICENSE_VIEWER_CERTIFICATION.md` is the license viewer test record. Its outstanding
  items are on #418.
- `docs/archive/reports/ATOMIC_CUTOVER_ACCEPTANCE.md` is the CI cutover log. Its outstanding items are on #646.
  Current rules are in `docs/build/RELEASE_CANDIDATES.md`.
- `docs/archive/reports/PROJECT_REPAIR_ACCEPTANCE.md` is the finished Project repair and offline recovery
  acceptance record (#622). Current rules are in
  `docs/editor/project/PROJECT_WORKING_SOURCE_PROJECTION.md`.
- `docs/archive/plans/CLI_INCREMENTAL_VALIDATION_PLAN.md`,
  `docs/archive/reports/VALIDATION_INCREMENTAL_AUDIT.md`, `docs/archive/reports/VALIDATION_599.md` and
  `docs/archive/reports/NATIVE_VALIDATION_COMPACTION_834.md` are the incremental validation design and its
  performance work. Current rules are in `docs/architecture/NATIVE_AUTHORING_CONTRACTS.md` and
  `docs/editor/CLI_DAEMON.md`.
- `docs/archive/reports/EXPORT_VALIDATION_SHARING_AUDIT.md` describes how the former TypeScript exports reused
  validation results. Current rules are in `docs/editor/export/EXPORT_PROFILES_AND_PUBLISHING.md`.
- `docs/archive/reports/NATIVE_COMPILER_RETIREMENT_832.md` and
  `docs/archive/reports/JSONCONS_CONSOLIDATION_837.md` record the removal of the TypeScript compiler and the
  second JSON library. Current rules are in `docs/architecture/AUTHORING_COMPILER.md` and
  `docs/architecture/JSON_BOUNDARY_POLICY.md`.
- `docs/archive/reports/NATIVE_COMPILED_PROJECT.md`, `docs/archive/reports/NATIVE_PREPARED_RUNTIME_ARTIFACT.md`,
  `docs/archive/reports/NATIVE_RUNTIME_PHYSICAL_PREPARATION.md` and
  `docs/archive/reports/NATIVE_RUNTIME_CACHE_LIFECYCLE.md` certified the native compiler and runtime files
  (#557 to #560). Current rules are in `docs/architecture/COMPILING_AND_RUNTIME_ARTIFACTS.md`.
- `docs/archive/reports/WORKING_VALIDATION_TRANSPORT_BASELINE_828.md`,
  `docs/archive/reports/WORKING_VALIDATION_TRANSPORT_CUTOVER_828.md`,
  `docs/archive/reports/NATIVE_SEMANTIC_RETENTION_BUDGET_829.md` and
  `docs/archive/reports/WORKING_RUNTIME_PLAY_830.md` are the editor validation and Play performance logs.
  Current rules are in `docs/editor/project/NATIVE_AUTHORING_WORKER.md`.
- `docs/archive/reports/MIGRATION_STATUS.md` is the closing record of the typed-runtime migration.
  Current ownership is in `docs/runtime/OVERVIEW.md`.
- `docs/archive/reports/FEATURE_LAB_BASELINE.md` (#259) and
  `docs/archive/reports/NATIVE_FEATURE_LAB_COLD_ACCEPTANCE.md` (#561) are finished Feature Lab
  certifications. Current rules are in `tests/projects/feature-lab/README.md` and
  `docs/build/NATIVE_TEST_CONSOLIDATION.md`.
- Bootstrap and legacy-core plans from earlier migration work.
- Completed typed-asset architecture implementation plans.
- The completed threading, asset-streaming, residency, prefetch, and telemetry plan plus its final
  cross-platform completion report.
- The completed host/module-boundary plan and its pre-cutover ownership/dependency inventories.
- `docs/archive/reports/ENGINE_ARCHITECTURE.md`, `docs/archive/reports/HOST_CHARACTERIZATION_MATRIX.md`,
  `docs/archive/reports/HOST_MODULE_DEPENDENCY_AUDIT.md` and
  `docs/archive/reports/HOST_MODULE_FILE_CLASSIFICATION.md` are the host documents from before #937. Current
  rules are in `docs/architecture/OVERVIEW.md`, `docs/architecture/HOST_INTERNAL_CONTRACTS.md` and
  `docs/architecture/MODULE_BOUNDARY_POLICY.md`.
- `docs/archive/reports/CXX_RUNTIME_DEPENDENCY_EVIDENCE.md` holds the admission measurements for shipped C++
  libraries. The policy is `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md`.
- Finished certifications of the domain and authoring model:
  - `docs/archive/reports/CANONICAL_MODEL_CERTIFICATION.md` (#135) and
    `docs/archive/reports/UNIFIED_AUTHORING_INTEGRATION_CERTIFICATION.md` (#128): Interactable Definitions,
    Instances and Properties. Current rules are in `docs/engine/INTERACTABLE.md` and
    `docs/architecture/CORE_DOMAIN_MODEL.md`.
  - `docs/archive/reports/FIRST_CLASS_LOCALIZATION_ALIGNMENT_CERTIFICATION.md`: game localization. Current rules
    are in `docs/editor/project/PROJECT_WORKSPACE_FORMAT.md` and `docs/architecture/COMPILED_PROJECT_WIRE.md`.
  - `docs/archive/reports/SCHEMA_VERSION_POLICY_CERTIFICATION.md`: the change to one current schema version.
    Current rules are in `docs/architecture/SCHEMA_VERSION_POLICY.md`.
- Finished records of the switch to native authoring:
  - `docs/archive/reports/NATIVE_EDITOR_MAIN_AUTHORITY_BOUNDARY.md` (#539) and
    `docs/archive/reports/NATIVE_AUTHORING_RETIRED_TESTS.md` (#521). Current rules are in
    `docs/editor/project/OVERVIEW.md` and `docs/build/TESTING.md`.
  - `docs/archive/reports/NATIVE_PLATFORM_EXPORT_FINAL_GATE.md` (#569). Current rules are in
    `docs/editor/export/EXPORT_AND_PACKAGING.md`.
  - `docs/archive/reports/NATIVE_AUTHORING_CUTOVER_READINESS.md` (#520) and
    `docs/archive/reports/NATIVE_AUTHORING_PRODUCTION_QUALIFICATION.md` (#522). What is still open is
    listed on #522.
- The completed authoring dependency graph, graph-backed repair, and unified focused Room/Layout/Shader
  preview implementation plan.
- `docs/archive/plans/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME_IMPLEMENTATION_PLAN.md` is the
  completed hotspot authoring, exact Interaction activation, generated-mask, world rendering/input,
  and cross-platform verification plan. Its current contract and certification are
  `docs/architecture/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md` and
  `docs/archive/reports/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME_CERTIFICATION.md`.
- The runtime capability cutover baseline and pre-consolidation presentation/checkpoint history.
- The no-exceptions/no-RTTI migration benchmark comparison.
- Reports mapping old NovelTea systems and current framework state.
- Historical text/rendering/web sampling notes.
