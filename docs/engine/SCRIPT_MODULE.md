# Script Module Component

<!-- not-in-repo: scripts/*.lua -->

## Contract

A Script Module is a runtime resource containing Lua source. Its authoring record uses a
`project-file` source with a normalized Project-relative `scripts/*.lua` path. The Lua bytes
live in that file and are edited through the Project Files view. The optional
`additionalDependencies` list names records the source uses in ways that analysis cannot see.

Modules never autorun because they exist in a collection or package. Every Project names one Bootstrap Module by stable Script Module ID. A fresh Project VM imports that module synchronously before the Room/Scene/Dialogue entrypoint begins; other modules execute only when the Bootstrap Module, another explicit runtime reference, or a compiled hook mapping imports them. Bootstrap and module initialization cannot yield.

Bootstrap may register engine-defined hooks through `hooks.register(semantic_kind, hook_kind, selector, module_id, export_name)`. The registry admits two closed families. Semantic kind `room` has the hooks `can-enter`, `can-leave`, `reject-enter`, `reject-leave`, `before-enter`, `after-enter`, `before-leave`, `after-leave` and `resolve`. Semantic kind `stage` has only `resolve`. See the [Lua guide](../runtime/LUA_RUNTIME.md) for how they run. Selectors are typed as exact identity, a trailing qualified-prefix wildcard such as `chapter.*`, or catchall `*`; resolution is exact, then longest matching qualified prefix, then catchall. Direct Room mappings from the compiled Project and Bootstrap registrations share one registry. Duplicate mappings for the same semantic kind, hook kind, and selector are errors. Before On Game Ready, NovelTea imports every referenced handler module, validates the named export as a function, and freezes the registry. On Game Ready and later runtime code cannot mutate it.

A loaded module opts into **On Game Ready** by exporting `on_ready` as a function. After authoritative runtime state exists, NovelTea runs all loaded handlers synchronously: imported dependencies first, then stable Script Module ID order. This lifecycle runs for initial session creation, reset, and successful restoration. It may read authoritative gameplay state and rebuild module-local/transient Lua state, but its dedicated capability profile admits no gameplay mutation and no yielding. It also cannot initialize a module that was not already loaded during Bootstrap/module initialization. Invalid `on_ready` exports or handler failures reject the lifecycle operation. There is no separate effectful New Game Hook.

## Execution and state

Conditions and text expressions are synchronous and cannot yield. Effect scripts and explicit script instructions may yield and return a closed Completed/Suspended outcome through `core::Result`. Every suspension has an engine-owned typed correlation handle bound to one flow frame.

Lua VM and coroutine state are never serialized. Saving is rejected while suspended unless an engine-defined serializable wait token represents that suspension. Lua reads/writes globals and definition properties only through declared typed APIs; it cannot inspect or replace generic property JSON.

## Authoring, compiled, and state disposition

- **Authoring:** collection-specific Script Module record with a safe project-relative `scripts/*.lua` source path in tracked workspace-v1 persistence plus editor-facing label/notes. The record references the file by path.
- **Compiled/package:** validated `ScriptId`, source/resource reference, explicit call sites, and direct definition hook mappings as stable `{Script Module, named export}` references. Native package loading validates Lua syntax before use.
- **Mutable:** engine-owned invocation/correlation state only; serializable logical waits may enter `SaveState`, never VM state.
- **Tooling only:** categories, tags, colors, sort keys, source-editor selection, diagnostics display, and preview state.

Native source analysis reads the Project files referenced by Script Modules. The Room editor can
explain direct Hook Registry mappings from record data and reports uncertainty for Bootstrap
registrations when only those records are available. The native Lua loader validates module syntax
and handler exports when preparing execution.

## Implementation

The editor's canonical Script Module source is strictly `project-file`, with an explicit `scripts/*.lua` path. Persisted `inline-lua` is rejected; inline Lua remains an internal compiled transport and is not a Script Module authoring option. There is no script Asset branch. The compiler lowers file-backed modules as `project-file` logical paths and emits the Project's stable `bootstrapModule` reference and Room `scriptHooks` mappings in the current compiled-project format.

The native Project loader gives every Script Module a module-local environment with an `import(id, export?)`
function. First import executes the target once in the current Project VM, requires the module to return an
exports table, caches that table, records the import dependency for deterministic On Game Ready ordering, and
returns either the table or the requested named export. Repeated imports return the cached object. Missing
modules, missing named exports, import cycles, yielded initialization, and failed initialization are hard errors;
a failed module is not retried in the same VM. `package`, `require`,
`dofile`, `loadfile`, and unrestricted filesystem loaders are unavailable.
