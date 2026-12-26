# Local builds and shared caches

## Linux Debug symbols

The `linux-debug` preset uses Ninja and `-g1` for C and C++. It keeps source lines in backtraces
and supports source breakpoints. For full variable and type information in GDB, reconfigure the
same build directory and rebuild the target.

```sh
cmake --preset linux-debug -DCMAKE_C_FLAGS_DEBUG=-g -DCMAKE_CXX_FLAGS_DEBUG=-g
cmake --build --preset linux-debug --target noveltea_runtime_tests
gdb -cd "$PWD" build/linux-debug/tests/noveltea_runtime_tests
```

Rerun `cmake --preset linux-debug` to restore `-g1`. Start GDB or your IDE debugger from the worktree
root so it can resolve the relative debug paths used with automatic ccache. Run
`pnpm build:debug <binary>` from the root for the same GDB setup.

Local Linux Debug builds use split DWARF, compressed debug sections, LLD, and thin private archives where
supported. Non-published Linux Debug CI test builds also probe LLD and private thin archives while
keeping split DWARF and debug compression local-only (Release, authoring-release, and shared package
producers always emit self-contained archives). Keep the objects and `.dwo` files with the build for
linking and debugging. For faster incremental C++ rebuilds on hosts with Clang 22 installed, prefer the
`linux-clang-debug` preset (`build/linux-clang-debug/`), which pairs `clang++-22` and `lld-22` with
`NOVELTEA_ENABLE_PCH=ON` shared `REUSE_FROM` precompiled headers (default `OFF` on GCC and CI), and
keep `linux-debug` (GCC) for parity verification and CI. To switch an
old Makefiles build to Ninja, remove its generated build files before reconfiguring.
Ninja link pools limit concurrent links. Use `LINK_POOL_SIZE` to tune the pool in
`scripts/run-tests.sh`. If a Makefiles build runs short of memory during linking, build one
executable target at a time.

## Compiler cache

Local GNU and Clang builds pick up installed ccache and respect its host settings. CI supplies its
own launchers. Set `-DNOVELTEA_LOCAL_CCACHE=OFF` to opt out, or supply your own CMake compiler
launchers. An empty explicit launcher disables caching for that language. If an older build
cached the setting as off, reconfigure with `-DNOVELTEA_LOCAL_CCACHE=ON`.

`pnpm -C editor run noveltea:build` uses the same automatic local CMake cache configuration.
`NOVELTEA_CLI_USE_CCACHE=1` selects explicit launchers only in CI, where the workflow owns the
cache environment. If a previous local CLI build cached the bare `ccache` launchers, remove just
those cache entries once (do not remove intentional custom launchers):

```sh
cmake -S . -B build/linux-authoring-release \
  -U CMAKE_C_COMPILER_LAUNCHER -U CMAKE_CXX_COMPILER_LAUNCHER
```

Use the corresponding CLI preset directory on other hosts. This preserves the remaining CMake
configuration and restores automatic path normalization and per-build statistics on reconfigure.

Reuse the same relative preset directory in each worktree. Automatic native Linux and Web Debug
builds map debug paths relative to the worktree, allowing matching objects to hit across worktrees.
The automatic launcher enables `CCACHE_INODECACHE=1` and
`CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime` so shared Clang
precompiled headers and consuming `.cpp` objects achieve direct-mode cross-worktree hits; worktree
paths are confined to small path-accessor translation units rather than target-wide `-D` macros.
Start native debugging from the worktree root; use the worktree root for relative Web DWARF
compilation directories as well. Out-of-tree builds, shared package producers, Android SDK paths and
coverage profiles can retain absolute paths. The automatic launcher disables hard links and leaves
directory hashing enabled. It records per-build compiler results in `reports/ccache.stats` unless
the caller supplies `CCACHE_STATSLOG`. Inspect a preset's independent statistics with:

```sh
CCACHE_STATSLOG="$PWD/build/linux-debug/reports/ccache.stats" ccache --show-log-stats
```

## Shared dependencies

- **Compiled packages** are shared by eligible local Linux Debug builds. Configure resolves them
  and may rebuild them when flags change. Node.js, flock, Ninja and a canonical vcpkg checkout are required.
  Use `-DNOVELTEA_LOCAL_DEPENDENCY_CACHE=OFF` for private compiled dependencies.
  The vcpkg recipe identifies resolved host tools rather than unrelated PATH entries. Newly produced
  installations with identical complete file inventories reuse an existing immutable prefix (the
  vcpkg producer's recorded manifest location alone is immaterial), with
  recipe aliases and references protecting that prefix from pruning. Existing configured prefixes
  are not relocated. A fresh configure is required to adopt a changed provider identity.
  Each package fingerprints its own producer implementation and production helpers, not unrelated
  cache-management code or other package producers. Actual recipe, input, toolchain and format
  changes still invalidate the corresponding package.
- **Pinned source downloads** are shared independently on supported local Linux hosts. Each build
  extracts or clones its own copy into `_deps` and applies its patches there. Mutable refs,
  explicit source overrides, disconnected FetchContent modes and CI use normal acquisition.
  Disable this cache with `-DNOVELTEA_LOCAL_SOURCE_CACHE=OFF`.

Use `cmake --fresh --preset linux-debug -DNOVELTEA_LOCAL_DEPENDENCY_CACHE=ON` to switch an existing
private Ninja build to the shared store. Use `--fresh` when changing vcpkg providers or when CMake
reports a changed vcpkg fingerprint. If you override the binary directory with `-B`, set
`VCPKG_INSTALLED_DIR` to that directory's `vcpkg_installed` subdirectory.

## Store maintenance

```sh
pnpm build:cache status
pnpm build:cache doctor
pnpm build:cache prune --dry-run
pnpm build:cache prune
pnpm build:cache clear
```

Set `NOVELTEA_BUILD_CACHE_ROOT` to change the location or `NOVELTEA_BUILD_CACHE_MAX_BYTES` to change
the 20 GiB soft pruning target. Pruning and clearing protect packages referenced by existing build
directories or locked by another process. To recover a corrupt referenced package, remove its
dependent generated build directories, clear the unreferenced package, then rebuild.

See [CMake options](CMAKE_OPTIONS.md) for cache settings and [Build and Verify](BUILD_AND_VERIFY.md)
for routine build commands. For cache changes, run `node --test scripts/build-cache*.test.mjs`.
Set `EMSDK` or `ANDROID_NDK_HOME` to include the corresponding compiler cache probe.

<!-- not-in-repo: build/linux-debug/ build/linux-clang-debug/ build/linux-authoring-release/ -->
