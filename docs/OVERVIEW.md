# Documentation Overview

## Purpose

This is the top-level map for current NovelTea documentation. Agents should start here when they need project context, then read the area guide for the code they are changing. `docs/guides.json` lists every guide with the source folders it covers.

Do not treat `docs/archive/` as current implementation direction. Archive files are historical references only.

## First Documents To Read

- `AGENTS.md` defines the rules that apply across the repository and routes to the area guides.
- `docs/agents/development.md` defines implementation testing, Feature Lab applicability,
  documentation, and completion-report policy; read it before implementation work.
- `docs/architecture/OVERVIEW.md` routes top-level architecture work.
- `docs/architecture/SCHEMA_VERSION_POLICY.md` defines the mandatory single-current-version policy
  for schemas, protocols, persisted state, packages, manifests, and generated artifacts.
- `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` is the authoritative shipped-C++ dependency
  admission and host-tool exemption policy.
- `docs/build/OVERVIEW.md` routes build, test, and platform verification work.
- `docs/adr/0022-public-contracts-agent-kit-and-site-docs.md` defines the separation between
  machine-checked contracts (`engine/contracts/`), coding-agent prose (`editor/agent-kit/`), and
  human Website docs (`site/src/content/docs/docs/dev/guides/`).
- The area guide below should be read before changing code in that area. Open other documents only
  when it points to them.

## Area Entry Points

- `docs/architecture/OVERVIEW.md` — the engine host: startup, the frame loop, input, the window, background jobs, the player and sandbox programs, and the split into libraries. Start here to add a source file, or to change loading, reset or shutdown.
- `docs/architecture/CORE_DOMAIN_MODEL.md` — the engine's typed data: IDs, definitions, Properties, session state, and how compiled games, packages and saves are read. Start here to change a decoder, a definition or what a playthrough remembers.
- `docs/build/OVERVIEW.md` — CMake options, platform builds, shader/toolchain notes, and verification command routing.
- `docs/build/TESTING.md` — test programs, fixtures, tiers, Feature Lab, coverage and benchmarks. Start here to add a test, a Feature Lab station or a benchmark workload.
- `docs/engine/OVERVIEW.md` — what authors write: Project records, their schemas and validation, public contracts and the Agent Kit. Start here to add a record field, Condition, Gameplay Command or collection, or to change `engine/contracts/`.
- `docs/editor/OVERVIEW.md` — the desktop editor. Start here for any work in `editor/`. It covers tabs, panels, record editors, shared controls, shortcuts and UI text, and links to Project saving, preview and export.
- `docs/editor/project/OVERVIEW.md` — the open Project in the editor: opening, edits and Undo, saving, recovery, changes made on disk, Project files and IPC. Start here to add a command, Save unit or IPC channel, or to change what is restored after a crash.
- `docs/editor/CLI.md` — the `noveltea` command-line program, its daemon, `validate`, `render` and the narrative reports. Start here to add a command or change where it runs.
- `docs/editor/preview/OVERVIEW.md` — the game inside the editor: Play, previews of single records, viewport editing, Material previews, the preview message protocol and the debugging tools. Start here to change a preview, add an editor-to-engine message or show a new debugging value.
- `docs/architecture/AUTHORING_COMPILER.md` — reading, checking, compiling and packaging a Project in C++, used by the CLI and the editor. Start here to change YAML handling, validation, the reference graph, the compiler or the runtime cache.
- `docs/runtime/OVERVIEW.md` — the running game: gameplay state, Scene/Dialogue/Room/Interaction execution, input, saves, rollback, player profiles and Flow prediction. Start here to change what is saved or to add a presentation feature.
- `docs/runtime/LUA_RUNTIME.md` — the Lua VM, sandbox, bindings, hooks and script permissions. Start here to add or change a Lua function.
- `docs/rendering/OVERVIEW.md` — the game picture: Stages, Room and Scene presentation, cameras, transitions, motion, 3D models and the bgfx renderer. Start here to change what a Room shows or to add a visual effect.
- `docs/rendering/TEXT_IMPLEMENTATION.md` — ActiveText markup, reveal and clicks, plus fonts, text shaping and Stage Text. Start here to add a markup tag or a Text Style field.
- `docs/rendering/MATERIALS_AND_SHADERS.md` — Material Presets, inheritance, overrides, shader source, compilation and binding.
- `docs/ui/OVERVIEW.md` — the game interface: menus, HUD, Dialogue screens and authored Layouts, the data and actions they use, and input order. Start here to change a built-in screen or give Layouts a new value or action.
- `docs/assets/OVERVIEW.md` — files in the running game: asset loading and memory, audio playback, video preparation and decoding, and runtime packages. Start here to change what is loaded, how a sound plays or what an `.ntpkg` contains.
- `docs/archive/OVERVIEW.md` — historical reports and old planning notes. Read only for background.

## Documentation Maintenance Rules

The [development policy](agents/development.md) owns the working rules: when to update a guide, where
reports go, and the documentation check (`node scripts/check-docs.mjs`).

`AGENTS.md` routes agents to this map and the area guides; area guides route agents to detailed references.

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

## Current Audit Notes

- The editor has the most detailed operational docs and should keep using `docs/editor/OVERVIEW.md` as the top entrypoint.
- Engine entity docs are substantial and should remain split per entity under `docs/engine/`.
- Runtime/rendering/UI docs are thinner than editor/engine docs; agents should update them when changing those areas rather than relying only on implementation plans.
- Platform-specific Android/Web packaging behavior is partly documented through build/runtime docs, but it may eventually need a dedicated platform hierarchy if platform work grows.
