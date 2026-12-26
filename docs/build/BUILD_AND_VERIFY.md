# Build and Verify

Use the ticket’s required checks and [verification level](../agents/development.md#verification-boundaries).
For V1, build affected targets and run focused tests. Reserve broader suites for their V2 integration
or V3 release owner unless the ticket or a specific risk requires them earlier. Follow the
[C++ header and compile boundary guidelines](../agents/development.md#c-headers-and-compile-boundaries)
when adding or changing headers under `engine/include/noveltea/`.

## Reuse the worktree’s build

- For standard Debug and Release builds, use the [preset](../../CMakePresets.json) without a
  `-B` override. Do not create a new build directory per ticket, branch, review or agent.
  For example, `cmake --preset linux-debug` creates `build/linux-debug` if missing and reuses it otherwise.
- Configure once and rerun the same preset when configuration changes. Prefer
  `cmake --fresh --preset <preset>` when a clean reconfigure is needed. Use a separate `-B`
  directory only for incompatible settings or a required clean comparison, prefer an existing
  variant preset first, and remove any temporary `-B` directory when finished. Keep each worktree’s
  CMake files private. Matching relative paths improve [ccache reuse](LOCAL_BUILD_CACHE.md).
- Run builds started by your own task sequentially unless the user explicitly requests concurrency.
  Independent builds started by the user or other agents in separate worktrees or build directories
  are not a reason to defer your own build. Never run overlapping builds against the same build
  directory. Inherit `CMAKE_BUILD_PARALLEL_LEVEL`. Never override it with `--parallel`, `-j`,
  CPU counts or direct Ninja/Make calls.

## Documentation

After changing `docs/`, or adding, moving or removing files and source folders, run
`node scripts/check-docs.mjs`. It needs only Node and Git. The
[development policy](../agents/development.md#documentation) explains its rules.
After changing the check itself, also run `node --test scripts/check-docs.test.mjs`.

## Linux C++

Prefer the `linux-clang-debug` preset (`clang++-22` + `lld-22` + cross-worktree-safe shared
external PCH, building into `build/linux-clang-debug/`) as the daily-driver local Linux build when
Clang 22 is installed. Keep `linux-debug` (GCC, `build/linux-debug/`) for compiler parity
verification and CI matching.

For focused single-worktree iteration on integration hubs and end-to-end tests that pull in many
core headers, you can opt into the layered project-header Clang PCH:

```sh
cmake --preset linux-clang-debug -DNOVELTEA_ENABLE_PROJECT_PCH=ON
```

Leave `NOVELTEA_ENABLE_PROJECT_PCH=OFF` (the default, and forced `OFF` in CI) for normal
multi-worktree development: `ccache` rejects cached project-header PCHs across newly checked-out
worktrees due to newer header timestamps, and editing one of the precompiled core headers rebuilds
the PCH and its consumers. Reset the cache back to `OFF` with
`cmake --preset linux-clang-debug -DNOVELTEA_ENABLE_PROJECT_PCH=OFF` when finished.

Use Ninja, and set `VCPKG_ROOT` to a bootstrapped vcpkg checkout, usually `$HOME/dev/vcpkg`. Native
presets and `noveltea:build` fail without it. Install pinned dependencies with
`pnpm install --frozen-lockfile` from the repository root in a fresh checkout. Before configuring with shader
compilation enabled, build or refresh the host CLI with `pnpm -C editor run noveltea:build` if
`build/cli/linux/noveltea` is missing or CLI/shader-compiler sources changed.

Replace the target and test pattern with the ones for the change, and build the test executable before
running CTest.

- **Whole target:** run `./build/linux-clang-debug/tests/<target>` (or `./build/linux-debug/tests/<target>`).
  Exceptions are off, so the first failed `REQUIRE` ends the program and hides every later test.
- **Through CTest:** each Catch2 test case is its own CTest test and process, so one failure does not hide
  the others. `ctest -R` matches test case names, not the name of the executable.
- **Without a display:** prefix either one with `xvfb-run -a -s "-screen 0 1280x1024x24 -noreset"`. Without
  `-noreset`, Xvfb resets when a test closes its only window, and the next window can fail to open. `noveltea_host_tests`,
  `noveltea_ui_backend_tests` and `noveltea_render_backend_tests` open windows and abort without it.

```sh
cmake --preset linux-clang-debug
cmake --build --preset linux-clang-debug --target <target>
ctest --test-dir build/linux-clang-debug --output-on-failure -R '<test-regex>' --no-tests=error
```

- **C/C++ edits** — Run `cmake --build --preset linux-debug --target format-check` before final
  verification. Use the pinned `format` target for corrections and keep unrelated files untouched. Requires `uv`.
- **C++, CMake, dependencies, runtime templates or platform graphs** — Run
  `cmake --build --preset linux-debug --target cxx-policy`, which includes `public-header-probes`.
- **Rendering, input, runtime loop or UI** — Build `noveltea-sandbox` and run
  `./build/linux-debug/apps/sandbox/noveltea-sandbox`.
- **Asset requests, residency, streaming or package sources** — Build and run `noveltea_asset_tests`
  with both `linux-debug` and `linux-debug-no-threads`.
- **Parsers, filesystem, callbacks or ownership** — Run the [sanitizer checks](EXTENDED_QUALIFICATION.md#local-sanitizer-checks).
  Host/backend lifetime changes also require the devtools-disabled checks there.
- **Broader native coverage** — Use `./scripts/run-tests.sh` for the [quick tier](NATIVE_TEST_CONSOLIDATION.md).

## Web

For engine changes, build the affected Web target with the Emscripten SDK active.
For browser smoke, build `noveltea-sandbox` and run `pnpm run web:smoke:debug`.

```sh
cmake --preset web-debug
cmake --build --preset web-debug --target <target>
cmake --build --preset web-debug --target cxx-policy
```

## Android

For CMake, SDL3, bgfx, shader, platform, JNI/Gradle or packaged asset changes, run the following
with the Android SDK available. Supply the active ABI directory containing `compile_commands.json`.

```sh
(cd android && ./gradlew :app:assembleDebug)
cmake -DBUILD_DIR='<android/app/.cxx/Debug/hash/abi>' -DPLATFORM_NAME=Android -P cmake/VerifyDependencyCompilerPolicy.cmake
```

## Electron editor

Read the [editor guide](../editor/OVERVIEW.md) first. Install dependencies as above, then run
the relevant checks from the repository root.

```sh
pnpm -C editor run typecheck
pnpm -C editor run test '<test-file>'
```

For rendering, interaction, routing or preview changes, run the relevant UI smoke or
`pnpm -C editor run dev`. Use `pnpm -C editor run build` for build changes.
See [distribution](../editor/BUILD_AND_DISTRIBUTION.md) for packaging.

Use the [platform helpers](PLATFORM_EXPORT_SUPPORT.md#testing) for Web and
Android export smoke. The [build overview](OVERVIEW.md) points to coverage, benchmarks, and CI.

<!-- not-in-repo: build/linux-debug/ build/linux-clang-debug/ build/cli/ -->
