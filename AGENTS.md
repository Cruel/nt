# AGENTS.md

NovelTea is a visual novel and adventure game engine with an Electron editor. The runtime is C++20 on SDL3, bgfx, RmlUi and Lua, and targets Linux, Web and Android.

This file holds only rules that apply across the repository, are not obvious from the code, and cause real harm when missed. Everything else belongs in an area guide.

## Where to look

- **Before planning or implementing:** `docs/agents/development.md` covers verification levels, testing, Feature Lab, documentation and completion reports.
- **Before changing an area:** read its guide first, and open other documents only when it points to them. `docs/guides.json` maps source folders to guides.
- **Before writing specs, tickets or domain terms:** `docs/agents/domain.md` and the glossary in `CONTEXT.md`.
- **Issues and specs:** GitHub Issues for `Cruel/nt`, through `gh`. See `docs/agents/issue-tracker.md`.

| Work | Start at |
| --- | --- |
| Anything not listed here | `docs/OVERVIEW.md` |
| Architecture and C++ framework | `docs/architecture/OVERVIEW.md` |
| Runtime state, Lua, saving, playback | `docs/runtime/OVERVIEW.md` |
| Project and entity records | `docs/engine/OVERVIEW.md` |
| Rendering, Stages, text, materials | `docs/rendering/OVERVIEW.md` |
| Runtime UI (RmlUi) | `docs/ui/OVERVIEW.md` |
| Assets, import and loading | `docs/assets/OVERVIEW.md` |
| Editor (`editor/`), preview, export | `docs/editor/OVERVIEW.md` |
| Build, CI, toolchains, platforms | `docs/build/OVERVIEW.md` |
| Public contracts, Agent Kit, Website docs | `docs/adr/0022-public-contracts-agent-kit-and-site-docs.md` |

`docs/archive/` is history, not current direction.

## Rules

### One current schema version

NovelTea is unreleased. Every schema, protocol, saved state, package and manifest supports only its current version.

- Change a contract in one step: producers, consumers, fixtures, tests and documents together.
- Readers reject, discard or regenerate anything else. Do not add migrations, legacy aliases, missing-version defaults, or readers or writers for old shapes.
- Do not raise a version number because a schema changed. That is a separate release decision.
- Convert old data only through a separate importer that the user explicitly asked for.

See `docs/architecture/SCHEMA_VERSION_POLICY.md`. Keep its checker inventory current when adding or changing a versioned contract.

### Architecture

- Lua is the only runtime scripting language. Do not add a JavaScript engine or compatibility layer.
- Core code stays free of SDL3, bgfx, RmlUi, ImGui, Lua, Electron, Android and Emscripten types. Put those in adapters.
- RmlUi is the game's UI. Dear ImGui is for developer tools only.
- Make ownership, lifetime, viewport size and GPU handles explicit in renderer-facing APIs.
- Keep the tree building after every slice.

### Dependencies

Avoid new third-party dependencies unless the task justifies one. A new shipped C++ dependency must first pass the admission gate in `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md`. Building with `-fno-exceptions` is not enough evidence.

### Local checkouts

These may or may not be present.

- `rmlui-bgfx/` is a separate project that some builds use from a local checkout. Never delete it, clean it or treat it as build output.
- `refs/` holds reference clones. Do not edit them, build them or link to them from production code.

### Builds

`docs/build/BUILD_AND_VERIFY.md` has the commands. Run the smallest set that covers the change.

- Use the worktree's preset build directory. Do not create one per ticket, branch or agent.
- Never override `CMAKE_BUILD_PARALLEL_LEVEL` with `--parallel`, `-j` or direct `ninja` or `make` calls. Run your own builds one at a time, because overlapping builds can exhaust memory. Other agents' builds in other worktrees do not block yours.
- Format with the pinned `format` and `format-check` targets, not a system `clang-format`. Do not reformat unrelated files.
- If a required check cannot run, say why and report the closest one that did.

### Comments

Comment only what the code cannot show: an invariant, a lifetime or timing assumption, a platform quirk, or why the simpler approach is wrong. Keep it to a line where possible.

### Documentation and reports

- When behavior changes, update the area guide or the reference it links to, or say why no change was needed.
- Run `node scripts/check-docs.mjs` after changing `docs/`, or adding, moving or removing files and source folders.
- Put plans, progress, audits and results in the owning GitHub issue, never in new files under `docs/`.

## Subagent Policy

- Only the root task may delegate. Subagents must not start other agents.
- If the user prohibits subagents, do every step yourself, including reviews. This overrides skills that say to delegate.
- Default to none. Delegate only independent, bounded work that saves more than it costs to explain.
- Planning, architecture, integration and final judgment stay in the root task.
- Use one writer per slice, and do not verify files another agent is editing.
- Ask for short reports: files inspected and changed, findings, risks, checks run or skipped, and next action.

Project roles are described in `.codex/README.md`.
