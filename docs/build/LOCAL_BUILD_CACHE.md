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
supported. Keep the objects and `.dwo` files with the build for linking and debugging. To switch an
old Makefiles build to Ninja, remove its generated build files before reconfiguring.
Ninja link pools limit concurrent links. Use `LINK_POOL_SIZE` to tune the pool in
`scripts/run-tests.sh`. If a Makefiles build runs short of memory during linking, build one
executable target at a time.

## Compiler cache

Local GNU and Clang builds pick up installed ccache and respect its host settings. CI supplies its
own launchers. Set `-DNOVELTEA_LOCAL_CCACHE=OFF` to opt out, or supply your own CMake compiler
launchers. An empty explicit launcher disables caching for that language. If an older build
cached the setting as off, reconfigure with `-DNOVELTEA_LOCAL_CCACHE=ON`.

Reuse the same relative preset directory in each worktree. Automatic native Linux Debug builds
map debug paths relative to the worktree, allowing matching objects and split debug data to hit
across worktrees. Out-of-tree builds, shared package producers, SDK paths and coverage profiles
can retain absolute paths. The automatic launcher disables hard links and leaves directory hashing enabled.

## Shared dependencies

- **Compiled packages** are shared by eligible local Linux Debug builds. Configure resolves them
  and may rebuild them when flags change. Node.js, flock, Ninja and a canonical vcpkg checkout are required.
  Use `-DNOVELTEA_LOCAL_DEPENDENCY_CACHE=OFF` for private compiled dependencies.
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
