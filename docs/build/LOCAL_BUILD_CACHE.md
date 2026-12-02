# Local builds and shared caches

`cmake --preset linux-debug` uses Ninja. Native local Debug builds probe the
compiler and linker for split DWARF, zstd (falling back to zlib), and LLD.
They retain full debug information, assertions, and the C++ runtime policies.
Private module archives use thin archives when the archiver supports them.
An existing Unix Makefiles build needs a fresh binary directory (or removal
of its generated build files) before switching to Ninja.

Keep the build directory, including its object and `.dwo` files, for linking
and source-level debugging. Thin archives are not standalone distributions.

## Compiler cache (all local build modes)

When installed, ccache is selected automatically for GNU and Clang-style
compilers in local Debug, Release, sanitizer, coverage, Web, Android and
standalone native authoring builds. The same CMake integration is used by the
normal build presets, native CLI, editor addon and Android Gradle native
builds; no worktree setup script is required. CI retains its explicit compiler
launchers. The host cache location and size limit are respected, and Emscripten
compiler identity includes the SDK compiler's version rather than just the
wrapper executable's metadata.

Use `-DNOVELTEA_LOCAL_CCACHE=OFF` to disable automatic selection, or supply
your own CMake compiler launchers. An empty explicit launcher disables caching
for that language. Existing configurations which previously recorded the
old Linux-Debug-only default as `OFF` can enable it with
`-DNOVELTEA_LOCAL_CCACHE=ON`. Android's explicit
`-PnovelteaUseCcache=true` and the native CLI's
`NOVELTEA_CLI_USE_CCACHE=1` remain supported for CI and other callers.

For automatically configured native Linux Debug builds inside the worktree
(including sanitizer builds), compiler debug paths are mapped relative to the
worktree root. Identical translation units in worktrees using the same
relative build directory can then reuse object and split-DWARF files. Start
GDB with the worktree as its working directory so that it can resolve the
relative compilation directory before loading symbols:

```sh
gdb -cd "$PWD" build/linux-debug/tests/noveltea_runtime_tests
# Equivalent from the repository root, using the package script:
pnpm build:debug build/linux-debug/tests/noveltea_runtime_tests
```

Run that command from the worktree root, or supply its absolute path to
`-cd` when launching from elsewhere. The same requirement applies to IDE
debugger startup (not merely the inferior process's working directory).
Shared package producers and out-of-tree builds retain absolute debug paths.
Cross-compiled debug builds retain the SDK's debug-source paths; these paths
and coverage profile paths may limit cache hits across relocated worktrees.
Hardlink mode is disabled for the automatic launcher; directory hashing is
not disabled.

## Shared packages

The host-local package store is enabled for fresh canonical native Linux
Debug worktrees. The standard preset prepares and resolves packages:

```sh
cmake --preset linux-debug
cmake --build --preset linux-debug
```

Or run `pnpm build:cache prepare`. The first configuration may build the
dependencies before generating the private engine build graph. Keep the
existing `CMAKE_BUILD_PARALLEL_LEVEL` environment limit when building.
Node.js, flock, Ninja and an initialized canonical vcpkg checkout are required.
Explicit toolchain and dependency overrides may select the private provider.
Existing private builds do not automatically switch to the shared store. Use
`cmake --fresh --preset linux-debug -DNOVELTEA_LOCAL_DEPENDENCY_CACHE=ON`
to migrate an existing Ninja build; use a new binary directory if migrating
from another generator. Install the pinned JavaScript dependencies as usual
when configuring native host tools in a new worktree.
Use a fresh binary directory when switching vcpkg providers or when the shared
vcpkg fingerprint changes, to avoid stale CMake package discovery entries.
When overriding the preset's binary directory with `-B`, set
`VCPKG_INSTALLED_DIR` to that directory's `vcpkg_installed` subdirectory.

Each package has a fingerprint of the recipe, toolchain, relevant flags,
dependency inputs and transitive package identities. A package is complete
only after its manifest has been published while holding its per-key lock.
Dependency sources, compiled archives, generated headers, audit compile
commands and split debug data are retained at stable paths in the store.
Packages do not share a mutable build graph. The dependency policy audit
includes the producer's recorded compile commands. Shader outputs are copied
into the private output directory; their key includes the shader compiler
binary and shader inputs.

## Shared source downloads

The independent `NOVELTEA_LOCAL_SOURCE_CACHE` option defaults to `ON` on
supported local Linux hosts with Node.js and flock, across Debug, Release,
sanitizer, coverage, Web, Android and standalone authoring builds. The
repository's FetchContent declarations resolve SHA-256/SHA-512-pinned archives
and full Git commits through the same package store, under
`dependencies/source-archive` and `dependencies/source-git`. The source cache
is independent of compiled package eligibility and ccache. Mutable Git refs
(including the default rmlui-bgfx development branch), explicit source
choices, unpinned downloads, disconnected FetchContent modes, and CI retain
the normal acquisition behavior. Third-party downloads not declared by
NovelTea (including SDK ports and vcpkg) retain their own cache policies.

Each build extracts or clones pristine cached sources into its own `_deps`
directory and applies its own patches. Android FreeType also resolves its
pinned dlg submodule from the source store. No mutable extracted source directory
or compiled object is shared by this mechanism. Different patch sets can
reuse the same download; ccache independently decides which translation
units match. Deleting `build/` does not delete the source cache, but a fresh
build must still extract/clone, configure, patch and link. To bypass only
source caching, configure with `-DNOVELTEA_LOCAL_SOURCE_CACHE=OFF`. Existing
builds can reconfigure normally; CMake may repopulate dependencies once when
their acquisition origin changes.

```sh
pnpm build:cache status
pnpm build:cache doctor
pnpm build:cache prune --dry-run
pnpm build:cache prune
pnpm build:cache clear
```

Set `NOVELTEA_BUILD_CACHE_ROOT` to override the default store location and
`NOVELTEA_BUILD_CACHE_MAX_BYTES` to override the 20 GiB pruning budget.
Successful shared configurations opportunistically prune unreferenced
packages; the budget is a soft target when live builds need more storage.
`doctor` verifies content hashes; normal resolution checks the manifest,
file sizes and modification times, hashing changed files. `clear` and `prune`
never deliberately remove a package referenced by an existing build directory
or locked by another process. Obsolete references remain conservatively
protected until their build directories are removed. A corrupt referenced
package must not be overwritten: remove its dependent generated build
directories and clear the unreferenced package before rebuilding.

Use `-DNOVELTEA_LOCAL_DEPENDENCY_CACHE=OFF` to select private compiled dependencies.
The local optimization options can be disabled independently. CI, sanitizer,
coverage, release and cross-compiled builds retain their existing artifact
contracts; this store is not a remote cache or a distribution mechanism.

The focused cache lifecycle tests run with:

```sh
node --test scripts/build-cache*.test.mjs
```

Set `EMSDK` or `ANDROID_NDK_HOME` to an installed SDK/NDK to include actual
Web or Android compiler-cache probes in the mode regression.
