# AGENTS.md

## Agent skills

### Issue tracker

Issues and specs live in GitHub Issues for `Cruel/nt`, managed with `gh`. See `docs/agents/issue-tracker.md`.

### Development policy

Before planning or implementation, read `docs/agents/development.md` for mandatory verification boundaries, testing, Feature Lab applicability, documentation and completion-report rules.

### Domain docs

Planning, specs, tickets, and domain-language work use root `CONTEXT.md` as a glossary plus rare `docs/adr/` decision rationale. Read `docs/agents/domain.md` before that work.

## Project Purpose

This repository is the new NovelTea runtime/framework and editor. The target stack is SDL3 for platform/input/windowing, bgfx for rendering across Linux, Web, and Android, RmlUi for runtime UI, Dear ImGui for developer/debug UI only, and Lua for runtime scripting.

This is a new engine/editor, not a compatibility fork of the old `Cruel/NovelTea` engine. The old engine is a reference for selected behavior and workflows only; new runtime, editor, and project-format decisions should choose the best new-engine design rather than preserve old formats or APIs.

## Documentation Routing

Use `docs/OVERVIEW.md` as the top-level documentation map. `AGENTS.md` should stay focused on root repository rules and route agents to top-level documentation entrypoints; subsystem detail belongs in the area guides and the references they link to.

Read the relevant area guide first, and open other documents only when it points to them. `docs/guides.json` maps source folders to guides; until an area is marked `converted` there, its overview below is the starting point:

- Build, CMake, CI, toolchains, shaders, platform build wiring: `docs/build/OVERVIEW.md`
- Public authoring contracts (`engine/contracts/`), Agent Kit (`editor/agent-kit/`), and Website docs (`site/`): `docs/adr/0022-public-contracts-agent-kit-and-site-docs.md`
- Engine/runtime architecture and C++ framework direction: `docs/architecture/OVERVIEW.md`
- Authoring project/entity schemas and component behavior: `docs/engine/OVERVIEW.md`
- Electron editor work: `docs/editor/OVERVIEW.md`
- Runtime state, Lua, playback, preview/debugger/recorder, package export: `docs/runtime/OVERVIEW.md`
- Rendering, text, shaders/materials, bgfx, render perf: `docs/rendering/OVERVIEW.md`
- RmlUi runtime UI and custom UI components: `docs/ui/OVERVIEW.md`
- Asset loading/import/export and typed asset manager work: `docs/assets/OVERVIEW.md`
- Legacy-reference decisions and the completed migration's status: `docs/migration/OVERVIEW.md`
- Historical reports only: `docs/archive/OVERVIEW.md`

When a task materially changes behavior, update the affected area guide or the reference it links to, or explicitly report why no documentation change was needed. Run `node scripts/check-docs.mjs` after changing `docs/` or adding, moving or removing files and source folders.

## Repository Layout

- `engine/` contains the portable runtime framework.
- `apps/sandbox/` is the current smoke-test application and should remain a fast verification target.
- `android/` contains the Android Gradle project that builds the native CMake project.
- `cmake/` contains toolchains and build helpers.
- `editor/` is the Electron/TanStack/Vite editor direction, not the old Qt editor.
- `docs/` contains current architecture, build, runtime, UI, rendering, editor, migration, and archive notes.
- `docs/archive/` contains historical reports that must not be treated as current implementation direction.
- `refs/` contains local read-only clones used solely as migration/implementation reference. Currently: `NovelTea/` (old engine), `bgfx/`, `bimg/`, `bx/`, and `RmlUi/` (upstream library snapshots).
- `rmlui-bgfx/` is a separate local project/worktree. Do not delete it, clean it up, or treat it as generated build output from this repository.

## Non-Negotiable Migration Rules

### Single Current Schema Version

NovelTea is unreleased. Every versioned schema, protocol, persisted state, package format, and
generated manifest supports exactly its declared current version. A version change replaces the
previous contract atomically across producers, consumers, fixtures, tests, and development data.
Normal readers must reject, discard, or regenerate unsupported data according to the owning
boundary; they must not add migrations, missing-version defaults, legacy aliases, alternate old
shapes, or dual writers. Accepting multiple historical representations under one numeric version is
compatibility and is equally prohibited. Because NovelTea is unreleased, an explicitly scoped issue or
implementation instruction may preserve an already-selected version while atomically replacing its
single canonical shape; in that case every producer, consumer, fixture, test, and document moves
together and the replaced shape must be rejected immediately. A historical conversion is allowed only
as an explicitly requested, separately invoked importer. See
`docs/architecture/SCHEMA_VERSION_POLICY.md` and keep the schema-policy checker inventory current when
adding or changing a versioned contract.

Treat `refs/NovelTea/` as read-only reference code. Do not edit files under `refs/NovelTea/`. Do not add `refs/NovelTea/` as a CMake subdirectory, production include path, or linked target. Port intentionally selected behavior into the new structure instead.

Do not assume old NovelTea project formats, entity layouts, APIs, or editor workflows are compatibility requirements. They are examples to study, not contracts to preserve. New schema and editor work should be new-engine-first, and old-format import/export should only be implemented when explicitly requested or when a narrow migration tool is intentionally scoped.

The same read-only policy applies to all `refs/` entries (`bgfx/`, `bimg/`, `bx/`, `RmlUi/`). These are upstream snapshots for reference; do not edit them or add them as CMake subdirectories.

Keep the new `nt` tree buildable after each implementation slice. Do not start broad rewrites that require several later fixes before the repository compiles again.

Lua is the only runtime scripting target. Do not implement JavaScript, Duktape, dukglue, embedded JS engines, or JS compatibility shims. Imported legacy script text is either valid Lua or it fails as Lua with diagnostics surfaced to tools/runtime users.

Do not directly translate old SFML drawable classes into bgfx classes. Split old behavior into backend-neutral domain/model/layout/animation code first, then add explicit SDL3/bgfx/RmlUi adapters.

RmlUi is the general runtime UI layer. Complex game widgets such as ActiveText, MapView, TextLog, and similar components should be implemented as C++-backed RmlUi custom elements/components where generic RML/buttons are insufficient.

Do not port the old Qt5 editor unless the user explicitly asks. The old editor is useful for understanding project format and workflows, but the new editor direction is Electron/TanStack/Vite.

Avoid new third-party dependencies unless the task explicitly justifies them. Prefer small adapters and tests over dependency expansion.

Any new shipped C++ runtime dependency must pass the admission gate in
`docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` before it is added to the production graph. The
change must document its transitive C++ objects, exact no-exceptions configuration, exact
no-compiler-RTTI or custom-RTTI configuration, recoverable failure mechanism, supported platforms,
representative failure-path tests, and binary-size impact. “It builds with `-fno-exceptions`” is not
sufficient evidence. Build-host tools may be exempt only when they are kept on the host graph and are
not linked, copied, or packaged into players.

Do not paste large logs or file dumps into the parent conversation. Return concise summaries, and put reports, audits and certification results in the owning GitHub issue, not in new files under `docs/`.

## Current Migration Direction

The previous backend-neutral core migration is complete for the current repository target. Current work should focus on runtime state/playback, Lua execution, RmlUi runtime components, ActiveText/map/text-log rendering, editor preview/testing, save/autosave/object placement, packaging/export, real project fixtures, and documentation that lets agents navigate these systems without chat history.

## Editor Policy

When working under `editor/`, read `docs/editor/OVERVIEW.md` first. That overview routes to the editor agent guide, tech stack/component standards, workbench/tab/preview docs, localization docs, ComfyUI workflow docs, project explorer/settings docs, and export/packaging docs.

Keep stable editor behavior documented in the editor docs hierarchy. Do not reintroduce detailed editor policy into `AGENTS.md` unless it is truly repository-wide.

## Build and Verification Commands

Follow the verification boundaries in `docs/agents/development.md`: V1 focused implementation verification by default, V2 integrated specification certification, and V3 release qualification. Use the smallest sufficient command set for the touched area, keeping Linux and Web healthy during engine work and verifying `editor/` directly when changing editor code. Full suites and broad qualification are not routine V1 requirements. `docs/build/BUILD_AND_VERIFY.md` and `docs/build/OVERVIEW.md` are the source of truth for build and verification commands.

For standard builds such as Debug and Release, use the current worktree’s preset directory.
Do not create separate build directories per ticket, branch, review or agent. See
[Build and Verify](docs/build/BUILD_AND_VERIFY.md) for exceptions and focused commands.

All local CMake builds must respect the existing `CMAKE_BUILD_PARALLEL_LEVEL` environment variable.
Do not override it with `cmake --build --parallel`, build-tool arguments such as `-j`, direct `ninja`
or `make` invocations, or scripts that derive a job count from the host CPU count. Do not start
multiple concurrent CMake builds within your own task: the environment limit applies independently
to each build process, so overlapping builds can exhaust memory even when each honors the limit.
Run your Linux, Web, Android, sanitizer, and policy builds sequentially unless the user explicitly
requests concurrent execution. This is not a host-wide exclusion rule: builds independently
started by the user or other agents in separate worktrees or build directories do not prevent you
from starting your own build. Never run overlapping builds against the same build directory.

Use the repository-pinned CMake `format-check` / `format` targets rather than an ambient system
`clang-format` binary, and do not reformat unrelated files during a behavior change. If a required
verification command cannot run in the current environment, state why and record the closest
completed check.

## Code Comments

Use names and structure to explain what code does. Add brief comments only when they preserve intent that is not obvious from the implementation, such as an invariant, lifecycle or timing assumption, ownership boundary, regression constraint, platform quirk, or why a simpler-looking approach is intentionally avoided.

Prefer one-line rationale comments immediately above the relevant code. Do not add comments that merely restate the next statement, repeat a well-named helper, or narrate routine control flow.

## C++ and Architecture Conventions

Use C++20 for new code. Prefer `noveltea` for new framework code. If old code is temporarily ported with the historical `NovelTea` namespace, isolate that compatibility choice and do not let it leak into new platform/renderer APIs without an explicit reason.

Follow the repository `.clang-format` for C/C++ formatting. Formatting is an enforceable project convention; when adding or editing C/C++ files, keep the touched files clean under the repository-pinned formatter or clearly report why it could not be run.

Keep backend-neutral core code free of SDL3, bgfx, RmlUi, ImGui, Lua, Electron, Android, Emscripten, SFML, and Qt types.

Keep dev/debug UI separate from runtime UI. Dear ImGui is for tooling and diagnostics, not game UI.

Keep renderer-facing APIs explicit about ownership, lifetime, viewport size, texture handles, shader handles, and platform constraints.

Prefer small, named boundaries:

- `core` or `runtime` for backend-neutral game/project behavior.
- `script_lua` or equivalent Lua-facing layers for runtime scripting.
- `platform_sdl` for SDL3 event/window/native handle ownership.
- `renderer_bgfx` for bgfx resources and draw submission.
- `ui/rmlui/runtime_ui` for the private RuntimeUI facade, with focused RmlUi document, input, component, and render-backend owners beside it.
- `ui_debug_imgui` for developer-only overlays.
- `text` or `rich_text` for BBCode parsing, style runs, text layout, animation state, and glyph draw data.

## Subagent Policy

Only the root task may delegate; subagents must not spawn other agents. When the user prohibits subagents, perform every required skill step, including review, in the root task. This overrides generic skill instructions to delegate. Otherwise, flatten nested delegation into one bounded child task when delegation is useful.

Subagents are optional specialists, not a default workflow. Use one only when independent parallel work, a bounded specialist task, or an isolated review is likely to save more effort than the extra context and coordination cost. Most small or already-understood tasks should remain single-agent.

The root agent owns planning, architecture, integration, and final judgment because it has the complete user conversation and project decisions. Do not delegate those merely to create a role boundary.

Available project agents:

- `nt_scout`: one bounded read-only code-mapping or version-specific research question.
- `nt_worker`: one well-specified implementation slice after ownership and acceptance criteria are clear.
- `nt_verifier`: scoped builds, tests, acceptance checks, and failure triage without tracked-file edits.
- `nt_reviewer`: independent semantic review at a meaningful integration boundary.

Treat the concurrency limit as a safety ceiling, not a target. Most tasks should use zero or one subagent; use two only when the work is genuinely independent. Use only one writer for an implementation slice. Do not run verification against files another agent is actively editing. Keep final integration and critical high-risk review in the root task. See `.codex/README.md` for model-routing rationale and `.codex/agents/` for the authoritative role configurations.

When delegating, require each subagent to return:

- files inspected
- key symbols or decisions
- risks found
- recommended next action
- whether it changed files
- verification performed or skipped

Keep subagent outputs concise. Detailed reports and status belong in the owning GitHub issue; only lasting behavior and rules belong in the area guides.

## Durable Project Memory

Future sessions should be able to resume from the area guides and GitHub issues without needing prior chat history.

Use `docs/OVERVIEW.md` for the current documentation hierarchy, the relevant area guide for current behavior, and the owning GitHub issue for plans, progress and results.
