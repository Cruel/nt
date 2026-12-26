# CMake Options

## Mandatory Dependencies

The following are always required for the `noveltea_engine` target. If any cannot be
provided, CMake emits a `FATAL_ERROR` with a clear message.

| Dependency | Purpose | Acquisition |
|---|---|---|
| bgfx | Cross-platform rendering backend. | Fetched and built on every platform by default. With `NOVELTEA_FETCH_BGFX=OFF`, `find_package(bgfx)` must succeed; the vcpkg manifest does not provide it. |
| RmlUi | Runtime UI framework (with Lua bindings and CSS math expressions). | A pinned Cruel/RmlUi commit with NovelTea patches, fetched on every platform. See [RmlUi patches](#rmlui-patches). |
| rmlui-bgfx | Reusable RmlUi renderer package. | `find_package(rmlui_bgfx)` or `NOVELTEA_FETCH_RMLUI_BGFX=ON` (FetchContent). |
| RmlUi::Lua | Official RmlUi Lua plugin. | Bundled with RmlUi; the `lua` feature must be enabled. |
| Lua 5.5 + sol2 | Runtime scripting. | Desktop: `lua` 5.5 and `sol2` vcpkg packages. Web/Android: FetchContent. |
| FreeType, HarfBuzz, SheenBidi, libunibreak | Engine-owned text shaping/layout. | Desktop: vcpkg packages. Web/Android: FetchContent. |

The lower production modules remain backend-neutral. `noveltea_domain` has no third-party runtime
dependency. `noveltea_content` uses jsoncons and miniz headers privately at named external
boundaries. `noveltea_runtime` depends on domain/content; `noveltea_presentation` depends on
domain/runtime; and `noveltea_script_lua` depends on domain/runtime while keeping Lua/sol2 private.
SDL, bgfx, RmlUi, miniaudio, text backends, Twink, and optional ImGui belong to `noveltea_engine`.

Ordinary runtime UI links `RmlUi::Core` directly. `RmlUi::Debugger` is an explicit devtools-only
dependency rather than an incidental dependency of the umbrella `RmlUi::RmlUi` target. This keeps
devtools-off final links free of debugger code while leaving the debugger component available to
developer frontends that opt into it.

## User-Facing Cache Variables

### Feature Toggles

| Variable | Default | Description |
|---|---|---|
| `NOVELTEA_BUILD_SANDBOX` | `ON` | Build the sandbox application. |
| `NOVELTEA_BUILD_PLAYER` | `ON` | Build the dedicated release-facing `noveltea-player` application. |
| `NOVELTEA_ENABLE_MODEL_3D` | `ON` | Enable 3D Model rendering and the `model-3d` player capability. |
| `NOVELTEA_ENABLE_MODEL_VRM` | Value of `NOVELTEA_ENABLE_MODEL_3D` | Enable VRM humanoid features. Explicit `ON` with Model support disabled is invalid. |
| `NOVELTEA_ENABLE_OZZ_ANIMATION` | Value of `NOVELTEA_ENABLE_MODEL_3D` | Enable the Ozz Model animation evaluator, the native host-only offline converter, and the `model-3d-ozz` player capability. Set `OFF` for static-only Model builds. Explicit `ON` with Model support disabled is invalid. |
| `NOVELTEA_BUILD_HOST_TOOLS` | `ON` | Build native editor/host-tool targets, including the embedded shaderc tooling. Player-only builds can disable this to avoid compiling host tooling. |
| `NOVELTEA_ENABLE_COVERAGE` | `OFF` | Instrument first-party targets in native GCC builds for informational gcov coverage. See [Coverage](COVERAGE.md). |
| `NOVELTEA_BUILD_BENCHMARKS` | `OFF` | Build the existing native JSON/Lua microbenchmark executable (`noveltea-benchmark`); separate from the graphics app. |
| `NOVELTEA_BUILD_BENCHMARK_APP` | `OFF` | Build the standalone Linux/Android/Web SDL3/bgfx graphics benchmark with a portable runner, strict Clean trials, an independent ImGui dashboard, and local/JSON-download results (`noveltea-benchmark-app`, `benchmark.html` on Web); raw reference scenarios do not initialize NovelTea Engine. |
| `NOVELTEA_ENABLE_DEVTOOLS` | `ON` in Debug, otherwise `OFF` | Compile shared developer-observation/debugging infrastructure and versioned Devtools Snapshot capabilities. Host composition decides whether a Dear ImGui frontend is also compiled; the standalone devtools-enabled Web player includes it, while the optimized Web editor-preview preset enables instrumentation without any ImGui dependency. Mixed editor-preview/player builds are rejected because they share the engine target. |
| `NOVELTEA_BUILD_EDITOR_PREVIEW` | `OFF` | Build the Web editor preview. Needs Emscripten, with the player and sandbox both `OFF`. Use the `web-editor-preview` preset. |
| `NOVELTEA_ENABLE_EDITOR_VIEWPORT` | Value of `NOVELTEA_BUILD_EDITOR_PREVIEW` | Build the native editor viewport overlay. The `linux-debug` preset turns it on. |
| `NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER` | `OFF` | Compile the editor-only asset memory and prefetch profiler. Enabled only by dedicated editor-profiler presets. |
| `NOVELTEA_ENABLE_VALIDATION_COUNTERS` | `ON` | Compile observational native Project validation counters and timing into the host CLI/daemon and editor Node-API addon. `OFF` removes recorder storage and recording operations; it does not disable semantic cache/diagnostic correctness. `NOVELTEA_VALIDATION_WORK_PROFILE=1` is a separate runtime switch for public CLI JSON profiling and reports an explicit unavailable error in counter-disabled builds. |
| `NOVELTEA_ENABLE_RENDER_PERF` | `ON` | Compile renderer performance counters. Release presets turn it off. |
| `NOVELTEA_ENABLE_WEB_STACK_OVERFLOW_CHECK` | `OFF` | Emscripten level-2 stack checks. The `web-debug` presets turn it on. |
| `NOVELTEA_TARGET_WINDOWS_10_1809` | `OFF` | Compile against the Windows 10 1809 API floor. Windows only. |
| `NOVELTEA_COMPILE_SHADERS` | `ON` | Compile bgfx shader binaries through the host `noveltea` CLI's embedded shaderc. Set `OFF` to use prebuilt shaders from `NOVELTEA_PREBUILT_SHADER_ASSET_ROOT`. |
| `NOVELTEA_ENABLE_THREADS` | `ON` | Enable NovelTea's SDL job workers. Canonical native, Android, and Web presets enable this; explicit `*-no-threads` presets select cooperative execution. Threaded Web artifacts require `SharedArrayBuffer` and cross-origin isolation. |
| `NOVELTEA_JOB_WORKER_COUNT` | `0` | Number of NovelTea SDL job workers. `0` selects the native automatic policy (`clamp(logical CPU count - 1, 1, 4)`). Threaded Web presets must set an explicit count and currently use `1`; non-threaded builds require `0`. |

Existing CMake caches retain their selected feature values. To adopt the Ozz default in an older
Model-enabled build, reconfigure its preset with `-U NOVELTEA_ENABLE_OZZ_ANIMATION` or explicitly
set `-DNOVELTEA_ENABLE_OZZ_ANIMATION=ON`. Android Gradle builds default to Ozz enabled; use
`-PnovelteaEnableOzzAnimation=false` for a static-only Android player.

### Dependency Acquisition

| Variable | Default | Description |
|---|---|---|
| `NOVELTEA_FETCH_BGFX` | `ON` | Fetch and build the pinned bgfx release on every platform. An installed bgfx must provide at least 1,024 views (`BGFX_CONFIG_MAX_VIEWS=1024`). |
| `NOVELTEA_FETCH_RMLUI` | `ON` | Fetch, verify, patch, and statically build the pinned Cruel/RmlUi `feature-calc` commit on every production platform. CSS mathematical expressions are enabled. Setting this `OFF` is a desktop-only fallback and configuration fails unless the installed package reports the exact current NovelTea patch revision and exposes the complete Context extension API. |
| `NOVELTEA_FETCH_RMLUI_BGFX` | `ON` | Fetch `rmlui-bgfx` from `NOVELTEA_RMLUI_BGFX_GIT_REPOSITORY` when `rmlui_bgfx::rmlui_bgfx` is not already available. |
| `NOVELTEA_USE_LOCAL_RMLUI_BGFX` | `OFF` | Use a local `rmlui-bgfx` checkout instead of an installed package or the remote FetchContent repository. Intended for tandem renderer/engine development. |
| `NOVELTEA_LOCAL_RMLUI_BGFX_DIR` | `${CMAKE_SOURCE_DIR}/rmlui-bgfx` | Local checkout path used when `NOVELTEA_USE_LOCAL_RMLUI_BGFX=ON`. |
| `NOVELTEA_RMLUI_BGFX_GIT_REPOSITORY` | `https://github.com/Cruel/rmlui-bgfx.git` | FetchContent repository for `rmlui-bgfx`. |
| `NOVELTEA_RMLUI_BGFX_GIT_TAG` | See `CMakeLists.txt` | Pinned `rmlui-bgfx` commit. |

For local tandem development with a checkout beside `nt`, use the dedicated preset or enable the explicit local dependency mode:

```sh
cmake --preset linux-debug-local-rmlui-bgfx
```

or:

```sh
cmake --preset linux-debug -DNOVELTEA_USE_LOCAL_RMLUI_BGFX=ON
```

For a checkout elsewhere, also set the path:

```sh
cmake --preset linux-debug -DNOVELTEA_USE_LOCAL_RMLUI_BGFX=ON -DNOVELTEA_LOCAL_RMLUI_BGFX_DIR=/path/to/rmlui-bgfx
```

#### RmlUi patches

`cmake/NovelTeaRmlUi.cmake` pins the commit, the patches, their order and their hashes; the patches
themselves are in `cmake/patches/`. Each configure writes what it used to
`build/<preset>/reports/rmlui-dependency.txt`. Linux, Web and Android must report the same commit,
patches and hashes.

On native Linux test builds, `rmlui-patch-test` checks the patched behavior. CTest also configures fake
current and outdated installed packages to check the `NOVELTEA_FETCH_RMLUI=OFF` probe.

### Local build caches

Artifact optimizations and the shared dependency store apply only to eligible
native Linux Debug development. Compiler-result caching is independent of
these restrictions; CI continues to manage its own launchers.

| Variable | Default | Description |
|---|---|---|
| `NOVELTEA_LOCAL_BUILD_OPTIMIZATIONS` | `ON` (eligible local builds) | Probe split DWARF, zstd (or zlib) debug compression, and LLD for local native Linux Debug builds; retain full Debug information. Non-published Linux Debug CI builds also probe LLD while keeping split DWARF and debug compression local-only. |
| `NOVELTEA_LOCAL_THIN_ARCHIVES` | `ON` (eligible private Linux Debug builds, local and CI) | Use thin archives with a supported GNU/LLVM archiver for private Linux Debug targets. Never enabled for Release, authoring-release, or `NOVELTEA_LOCAL_CACHE_PRODUCER` builds. Do not distribute these archives independently of their objects. |
| `NOVELTEA_ENABLE_PCH` | `ON` (local Linux Clang Debug), `OFF` otherwise | Share Clang `REUSE_FROM` precompiled headers across matching runtime, engine, and test targets. Defaults `OFF` for GCC and CI. |
| `NOVELTEA_ENABLE_PROJECT_PCH` | `OFF` | Opt-in single-worktree extension to `NOVELTEA_ENABLE_PCH` that adds layered core `noveltea_domain` and `noveltea_runtime` headers to local Clang PCHs for faster integration-hub rebuilds. Strictly gated to local non-CI Clang builds with `NOVELTEA_ENABLE_PCH=ON`; reduces cross-worktree `ccache` reuse. |
| `NOVELTEA_ENABLE_CI_UNITY_GROUPS` | `ON` in CI (`CI` or `GITHUB_ACTIONS`), `OFF` locally | Group the split `runtime_session` and `typed_runtime_session` translation units via explicit `UNITY_BUILD_MODE GROUP` to avoid cold-build CPU inflation in CI while keeping fast single-file local rebuilds. |
| `NOVELTEA_LOCAL_CCACHE` | `ON` (local builds) | Use installed ccache for GNU/Clang-style C and C++ compilers, including Release, sanitizer, coverage, Web, Android and standalone host authoring, unless the caller supplies a launcher. |
| `NOVELTEA_LOCAL_SOURCE_CACHE` | `ON` (supported local Linux hosts) | Reuse verified pinned source downloads across build types and worktrees independently of compiled packages. Requires Node.js and flock; bypassed in CI and disconnected FetchContent modes. |
| `NOVELTEA_LOCAL_DEPENDENCY_CACHE` | `ON` (fresh eligible local builds) | Immutable compiled dependency packages; requires Node.js and flock. Existing private builds retain their previous provider until reconfigured with a fresh cache. |
| `NOVELTEA_BUILD_CACHE_ROOT` | `$XDG_CACHE_HOME/noveltea/build-cache` or `$HOME/.cache/noveltea/build-cache` | Local package store; the environment variable of the same name also selects the default. |

See [Local build cache](LOCAL_BUILD_CACHE.md) for migration, debugging, and package management.

### Shader Tool Paths

| Variable | Default | Description |
|---|---|---|
| `NOVELTEA_CLI_EXECUTABLE` | `""` | Path to the host `noveltea` CLI used for build-time shader compilation. If unset, CMake checks the `NOVELTEA_CLI` environment variable, `build/cli/linux/noveltea`, then `PATH`. |
| `NOVELTEA_SHADERC_EXECUTABLE` | `""` | Path to a standalone bgfx `shaderc`. This is the CI bootstrap provider for canonical precompiled shader assets; normal repository and export builds use `NOVELTEA_CLI_EXECUTABLE`. |
| `NOVELTEA_BGFX_SHADER_INCLUDE_DIR` | `""` | Directory containing `bgfx_shader.sh`. |
| `NOVELTEA_PREBUILT_SHADERC_ROOT` | `""` | Extracted `nt-tools` static shaderc closure. When set, host tooling imports its pinned shaderc archive, link closure, headers, and shader resources instead of fetching and compiling shaderc source. |
| `NOVELTEA_PREBUILT_SHADER_ASSET_ROOT` | `""` | Root directory for prebuilt shader binaries. Expected structure: `shaders/bgfx/<variant>/`. |
| `NOVELTEA_SHADER_VARIANTS` | `""` | Semicolon-separated shader variants to build/stage. Default varies by platform (e.g., `glsl-330` for desktop). |

### Runtime Asset Paths

| Variable | Default | Description |
|---|---|---|
| `NOVELTEA_RUNTIME_ASSET_ROOT` | `<binary-dir>/runtime-assets` | Staged runtime asset root. |
| `NOVELTEA_PROJECT_ASSET_SOURCE` | `apps/sandbox/assets` | Source directory for project/demo assets. |
| `NOVELTEA_CMAKE_STAGE_RUNTIME_ASSETS` | `ON` (desktop), `OFF` (Android) | Stage runtime assets during CMake build. |

CMake runtime-asset staging is owned by final applications rather than production libraries.
Building `noveltea-player` or `noveltea-sandbox` stages the system assets, generated shaders, and the
configured project/demo asset source they consume. Building the module libraries alone does not
stage shaders or sandbox assets. The render-backend test target depends only on generated shaders so
the standalone shader verification remains valid when both applications are disabled. Android keeps
using its Gradle-owned shader and runtime-asset staging pipeline.

### Test toggles

| Variable | Default | Description |
|---|---|---|
| `BUILD_TESTING` | `ON`, except in Web and some Release presets | Build and register CTest tests. Requires Catch2, which vcpkg installs through the `tests` manifest feature. |
| `NOVELTEA_ENABLE_EXTERNAL_MODEL_TESTS` | `OFF` | Run the offline practical-model render tests. |
| `NOVELTEA_ENABLE_SANITIZERS` | `OFF` | Enable native desktop ASan and UBSan instrumentation. Unsupported for Web and Android builds. |
| `NOVELTEA_BUILD_FUZZERS` | `OFF` | Build malformed-input harnesses for JSON/save import, rich text, ZIP packages, and typed runtime-project decoding. |
| `NOVELTEA_USE_LIBFUZZER` | `OFF` | Build fuzz harnesses with Clang libFuzzer instead of deterministic CTest smoke corpora. Requires `NOVELTEA_BUILD_FUZZERS=ON` and Clang. |

Options used only by CI and package scripts, such as `NOVELTEA_NATIVE_SCHEMA_PREGENERATED` and
`NOVELTEA_CLI_CROSS_HOST_EXPORT_CERTIFY`, are described where CMake declares them.

## Exceptions and RTTI

Exceptions and compiler RTTI are off for every shipped C++ target. There is no option to turn them on,
and none should be added; see the [dependency policy](../architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md).

<!-- not-in-repo: build/cli/ -->
