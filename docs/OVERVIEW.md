# Documentation Overview

## Purpose

This is the map of current NovelTea documentation. Find your area below and read its guide before changing code there. Open other documents only when the guide points to them. `docs/guides.json` lists every guide with the source folders it covers.

`docs/archive/` is history, never current direction.

## Documents For Every Area

- `AGENTS.md` — the rules that apply across the repository.
- `docs/agents/development.md` — testing, Feature Lab, documentation and completion reports. Read it before implementation work.
- `docs/architecture/SCHEMA_VERSION_POLICY.md` — the single-current-version rule for schemas, protocols, saved state, packages, manifests and generated files.
- `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` — admission of C++ dependencies that ship, and the exemption for host tools.
- `docs/adr/0022-public-contracts-agent-kit-and-site-docs.md` — how machine-checked contracts, the Agent Kit and the Website documentation are kept apart. Read it before changing any of them.
- `docs/adr/` — why other decisions were made. Guides link to the ones that matter for them.

## Area Entry Points

- `docs/architecture/OVERVIEW.md` — the engine host: startup, the frame loop, input, the window, background jobs, the player and sandbox programs, and the split into libraries. Start here to add a source file, or to change loading, reset or shutdown.
- `docs/architecture/CORE_DOMAIN_MODEL.md` — the engine's typed data: IDs, definitions, Properties, session state, and how compiled games, packages and saves are read. Start here to change a decoder, a definition or what a playthrough remembers.
- `docs/build/OVERVIEW.md` — CMake, presets, dependencies, shader build steps, policy checks, CI, releases and editor packaging. Start here to add a dependency or build option, or to change a workflow.
- `docs/build/PLATFORM_EXPORT_SUPPORT.md` — the Android and Web players and the player templates that exports start from. Start here for anything in `android/` or `web/`.
- `docs/build/TESTING.md` — test programs, fixtures, tiers, Feature Lab, coverage and benchmarks. Start here to add a test, a Feature Lab station or a benchmark workload.
- `docs/engine/OVERVIEW.md` — what authors write: Project records, their schemas and validation, public contracts and the Agent Kit. Start here to add a record field, Condition, Gameplay Command or collection, or to change `engine/contracts/`.
- `docs/editor/OVERVIEW.md` — the desktop editor. Start here for any work in `editor/`. It covers tabs, panels, record editors, shared controls, shortcuts and UI text, and links to Project saving, preview and export.
- `docs/editor/project/OVERVIEW.md` — the open Project in the editor: opening, edits and Undo, saving, recovery, changes made on disk, Project files and IPC. Start here to add a command, Save unit or IPC channel, or to change what is restored after a crash.
- `docs/editor/CLI.md` — the `noveltea` command-line program, its daemon, `validate`, `render` and the narrative reports. Start here to add a command or change where it runs.
- `docs/editor/preview/OVERVIEW.md` — the game inside the editor: Play, previews of single records, viewport editing, Material previews, the preview message protocol and the debugging tools. Start here to change a preview, add an editor-to-engine message or show a new debugging value.
- `docs/editor/export/EXPORT_AND_PACKAGING.md` — the Export tab: profiles, readiness, templates, signing, and the rules every export follows. Start here to change an export option or what an export checks.
- `docs/architecture/AUTHORING_COMPILER.md` — reading, checking, compiling and packaging a Project in C++, used by the CLI and the editor. Start here to change YAML handling, validation, the reference graph, the compiler or the runtime cache.
- `docs/runtime/OVERVIEW.md` — the running game: gameplay state, Scene/Dialogue/Room/Interaction execution, input, saves, rollback, player profiles and Flow prediction. Start here to change what is saved or to add a presentation feature.
- `docs/runtime/LUA_RUNTIME.md` — the Lua VM, sandbox, bindings, hooks and script permissions. Start here to add or change a Lua function.
- `docs/rendering/OVERVIEW.md` — the game picture: Stages, Room and Scene presentation, cameras, transitions, motion, 3D models and the bgfx renderer. Start here to change what a Room shows or to add a visual effect.
- `docs/rendering/TEXT_IMPLEMENTATION.md` — ActiveText markup, reveal and clicks, plus fonts, text shaping and Stage Text. Start here to add a markup tag or a Text Style field.
- `docs/rendering/MATERIALS_AND_SHADERS.md` — Material Presets, inheritance, overrides, shader source, compilation and binding. Start here to add a preset or change what a shader receives.
- `docs/ui/OVERVIEW.md` — the game interface: menus, HUD, Dialogue screens and authored Layouts, the data and actions they use, and input order. Start here to change a built-in screen or give Layouts a new value or action.
- `docs/assets/OVERVIEW.md` — files in the running game: asset loading and memory, audio playback, video preparation and decoding, and runtime packages. Start here to change what is loaded, how a sound plays or what an `.ntpkg` contains.
- `docs/archive/OVERVIEW.md` — historical reports and old planning notes. Read only for background.

## Documentation Maintenance Rules

The [development policy](agents/development.md) owns the working rules: when to update a guide, where
reports go, and the documentation check (`node scripts/check-docs.mjs`).

`AGENTS.md` points here, this map points to the area guides, and the guides point to detailed references. Keep the list of areas only in this map.

Public authoring contracts live under `engine/contracts/`, coding-agent prose lives under
`editor/agent-kit/`, and human creator documentation lives under
`site/src/content/docs/docs/dev/guides/` (with split generated reference pages under
`site/src/pages/docs/dev/reference/`). See
`docs/adr/0022-public-contracts-agent-kit-and-site-docs.md`. Keep `docs/` strictly for internal
engineering, architecture, policy, and ADR documentation.

Stable/current behavior docs live at subsystem roots or in named subsystem directories. Active implementation plans live under `plans/`. Existing history lives under `archive/`; new reports go in the owning GitHub issue.

Stable subsystem documentation and production/test identifiers describe durable behavior, ownership,
or policy rather than implementation-plan stage numbers. Keep numbered stages inside active plans or
archived historical records. When a plan completes, archive its implementation history and reconcile
current documents to semantic names and current ownership.

When adding a substantial new editor, runtime, rendering, engine component, build/platform workflow, or integration surface, describe it in the guide of the area that owns it. When the detail does not fit, put it in a reference and link that from the guide.
