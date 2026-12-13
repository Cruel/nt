# CMake Options

## Mandatory Dependencies

The following are always required for the `noveltea_engine` target. If any cannot be
provided, CMake emits a `FATAL_ERROR` with a clear message.

| Dependency | Purpose | Acquisition |
|---|---|---|
| bgfx | Cross-platform rendering backend. | Desktop: `bgfx` vcpkg package. Web/Android: `NOVELTEA_FETCH_BGFX=ON` (FetchContent). |
| RmlUi | Runtime UI framework (with Lua bindings and CSS math expressions). | Linux, Web, and Android use commit `c6744d15bda5e9df7ad9c1f8eae937157e7ed309` from Cruel/RmlUi's `feature-calc` line with the rebased presentation, font-raster, Lua-listener, dynamic-fallback-font, Lua pointer-ownership, and Lua error-severity patches through `NOVELTEA_FETCH_RMLUI=ON`. The final revision is `6f-lua-error-severity-1`. The vcpkg manifest contains no RmlUi dependency or override. An installed desktop package is accepted only when it reports that exact revision and exposes the complete NovelTea extension API. |
| rmlui-bgfx | Reusable RmlUi renderer package. | `find_package(rmlui_bgfx)` or `NOVELTEA_FETCH_RMLUI_BGFX=ON` (FetchContent). |
| RmlUi::Lua | Official RmlUi Lua plugin. | Bundled with RmlUi; the `lua` feature must be enabled. |
| Lua 5.5 + sol2 | Runtime scripting. | Desktop: `lua` 5.5 and `sol2` vcpkg packages. Web/Android: FetchContent. |
| FreeType, HarfBuzz, SheenBidi, libunibreak | Engine-owned text shaping/layout. | Desktop: vcpkg packages. Web/Android: FetchContent. |

The lower production modules remain backend-neutral. `noveltea_domain` has no third-party runtime
dependency. `noveltea_content` uses nlohmann-json and miniz headers privately at named external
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
| `NOVELTEA_ENABLE_OZZ_ANIMATION` | Value of `NOVELTEA_ENABLE_MODEL_3D` | Enable the Ozz Model animation evaluator, the native host-only offline converter, and the `model-3d-ozz` player capability. Set `OFF` for static-only Model builds. Explicit `ON` with Model support disabled is invalid. |
| `NOVELTEA_BUILD_HOST_TOOLS` | `ON` | Build native editor/host-tool targets, including the embedded shaderc tooling. Player-only builds can disable this to avoid compiling host tooling. |
| `NOVELTEA_ENABLE_COVERAGE` | `OFF` | Instrument first-party targets in native GCC builds for informational gcov coverage. See [Coverage](COVERAGE.md). |
| `NOVELTEA_BUILD_BENCHMARKS` | `OFF` | Build the existing native JSON/Lua microbenchmark executable (`noveltea-benchmark`); separate from the graphics app. |
| `NOVELTEA_BUILD_BENCHMARK_APP` | `OFF` | Build the standalone Linux/Android/Web SDL3/bgfx graphics benchmark with a portable runner, strict Clean trials, an independent ImGui dashboard, and local/JSON-download results (`noveltea-benchmark-app`, `benchmark.html` on Web); raw reference scenarios do not initialize NovelTea Engine. |
| `NOVELTEA_ENABLE_DEVTOOLS` | `ON` | Compile shared developer-observation/debugging infrastructure and versioned Devtools Snapshot capabilities. Host composition decides whether a Dear ImGui frontend is also compiled; the standalone devtools-enabled Web player includes it, while the optimized Web editor-preview preset enables instrumentation without any ImGui dependency. Mixed editor-preview/player builds are rejected because they share the engine target. |
| `NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER` | `OFF` | Compile the editor-only asset memory and prefetch profiler. Enabled only by dedicated editor-profiler presets. |
| `NOVELTEA_ENABLE_VALIDATION_COUNTERS` | `ON` | Compile observational native Project validation counters and timing into the host CLI/daemon and editor Node-API addon. `OFF` removes recorder storage and recording operations; it does not disable semantic cache/diagnostic correctness. `NOVELTEA_VALIDATION_WORK_PROFILE=1` is a separate runtime switch for public CLI JSON profiling and reports an explicit unavailable error in counter-disabled builds. |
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
| `NOVELTEA_FETCH_BGFX` | `ON` | Fetch and build bgfx via FetchContent (Web/Android). Installed desktop bgfx must provide at least 1,024 views (`BGFX_CONFIG_MAX_VIEWS=1024`); insufficient capacity is rejected before presentation initialization. |
| `NOVELTEA_FETCH_RMLUI` | `ON` | Fetch, verify, patch, and statically build the pinned Cruel/RmlUi `feature-calc` commit on every production platform. CSS mathematical expressions are enabled. Setting this `OFF` is a desktop-only fallback and configuration fails unless the installed package reports the exact current NovelTea patch revision and exposes the complete Context extension API. |
| `NOVELTEA_FETCH_RMLUI_BGFX` | `ON` | Fetch `rmlui-bgfx` from `NOVELTEA_RMLUI_BGFX_GIT_REPOSITORY` when `rmlui_bgfx::rmlui_bgfx` is not already available. |
| `NOVELTEA_USE_LOCAL_RMLUI_BGFX` | `OFF` | Use a local `rmlui-bgfx` checkout instead of an installed package or the remote FetchContent repository. Intended for tandem renderer/engine development. |
| `NOVELTEA_LOCAL_RMLUI_BGFX_DIR` | `${CMAKE_SOURCE_DIR}/rmlui-bgfx` | Local checkout path used when `NOVELTEA_USE_LOCAL_RMLUI_BGFX=ON`. |
| `NOVELTEA_RMLUI_BGFX_GIT_REPOSITORY` | `https://github.com/Cruel/rmlui-bgfx.git` | FetchContent repository for `rmlui-bgfx`. |
| `NOVELTEA_RMLUI_BGFX_GIT_TAG` | `a1b330d3f9205f120bfec3b7004b1b4dc45d303d` | FetchContent ref for `rmlui-bgfx`, including the frame-submission result contract. |
| `NOVELTEA_NLOHMANN_JSON_COMPILE_DEFINITIONS` | `JSON_NOEXCEPTION=1` | Semicolon-separated definitions applied only to direct nlohmann-json consumers. Keep the default unless the JSON boundary implementation and its failure-path coverage are updated together. |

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

RmlUi dependency identity is written to `build/<preset>/reports/rmlui-dependency.txt`. The final
contract is Cruel/RmlUi commit `c6744d15bda5e9df7ad9c1f8eae937157e7ed309` from the
`feature-calc` line, base patch revision `6a-feature-calc-presentation-1` with SHA-256
`95c2fdee763da0b2d87cf13e0ee9aac690d09d13e62069ccf0b0ecf87732cbc8`, followed by font-raster
revision `6b-feature-calc-font-raster-1` with SHA-256
`2e259f79b14f78ff37c868f23fca0c59a33dac0d35744c4e0eba2c96e7ac4f50`, Lua-listener revision
`6c-feature-calc-lua-listener-state-1` with SHA-256
`b519e72f0dfe1666445dccfddedf9ebf884f48ecb61ecd2ce5cddeb71327ff27`, dynamic-fallback
revision `6d-dynamic-fallback-fonts-1` with SHA-256
`eabc10c8b95f8287f27a4979b4aac28da31e83c1143786f14fb79f47d2be19f3`, Lua pointer-ownership
revision `6e-lua-pointer-ownership-1` with SHA-256
`d2218173bbde8be648c24be0f8b2cd844e75b17f4fdc3cfe06f149e66c87d4e8`, and final Lua error-severity
revision `6f-lua-error-severity-1` with SHA-256
`915b7a49e69adc8a3523e1f0e6fec6b748ed5db10be11c17111db66f405978a8`. Linux, Web, and Android
configuration reports must agree on all values. Native Linux test builds expose the focused
`rmlui-patch-test` target, which validates the patch marker, media-query-dimension and context
text/font-raster-scale extensions, dynamic fallback-family replacement over already-loaded faces,
Lua ownership independent of CRT pointer formatting, and Lua-listener creation-state teardown without enabling RmlUi's upstream test suite. CTest also configures fake current and outdated installed packages to
exercise the `NOVELTEA_FETCH_RMLUI=OFF` revision and extension probe.

### Local build caches

Artifact optimizations and the shared dependency store apply only to eligible
native Linux Debug development. Compiler-result caching is independent of
these restrictions; CI continues to manage its own launchers.

| Variable | Default | Description |
|---|---|---|
| `NOVELTEA_LOCAL_BUILD_OPTIMIZATIONS` | `ON` (eligible local builds) | Probe split DWARF, zstd (or zlib) debug compression, and LLD; retain full Debug information. |
| `NOVELTEA_LOCAL_THIN_ARCHIVES` | `ON` (eligible local builds) | Use thin archives with a supported GNU/LLVM archiver for private build targets. Do not distribute these archives independently of their objects. |
| `NOVELTEA_LOCAL_CCACHE` | `ON` (local builds) | Use installed ccache for GNU/Clang-style C and C++ compilers, including Release, sanitizer, coverage, Web, Android and standalone host authoring, unless the caller supplies a launcher. |
| `NOVELTEA_LOCAL_SOURCE_CACHE` | `ON` (supported local Linux hosts) | Reuse verified pinned source downloads across build types and worktrees independently of compiled packages. Requires Node.js and flock; bypassed in CI and disconnected FetchContent modes. |
| `NOVELTEA_LOCAL_DEPENDENCY_CACHE` | `ON` (fresh eligible local builds) | Immutable compiled dependency packages; requires Node.js and flock. Existing private builds retain their previous provider until reconfigured with a fresh cache. |
| `NOVELTEA_BUILD_CACHE_ROOT` | `$XDG_CACHE_HOME/noveltea/build-cache` or `$HOME/.cache/noveltea/build-cache` | Local package store; the environment variable of the same name also selects the default. |

See [Local build cache](LOCAL_BUILD_CACHE.md) for migration, debugging, and package management.

### Shader Tool Paths

| Variable | Default | Description |
|---|---|---|
| `NOVELTEA_CLI_EXECUTABLE` | `""` | Path to the host `noveltea` CLI used for build-time shader compilation. If unset, CMake checks `NOVELTEA_CLI`, `PATH`, then `build/cli/linux/noveltea`. |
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
| `NOVELTEA_GENERATED_ASSET_ROOT` | `<binary-dir>/generated-assets` | Generated asset output directory. |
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
| `BUILD_TESTING` | `OFF` | Build and register CTest tests. Requires Catch2. |
| `NOVELTEA_ENABLE_SANITIZERS` | `OFF` | Enable native desktop ASan and UBSan instrumentation. Unsupported for Web and Android builds. |
| `NOVELTEA_BUILD_FUZZERS` | `OFF` | Build malformed-input harnesses for JSON/save import, rich text, ZIP packages, and typed runtime-project decoding. |
| `NOVELTEA_USE_LIBFUZZER` | `OFF` | Build fuzz harnesses with Clang libFuzzer instead of deterministic CTest smoke corpora. Requires `NOVELTEA_BUILD_FUZZERS=ON` and Clang. |

## Removed Options

The following were previously supported as `NOVELTEA_ENABLE_*` feature toggles
but have been removed. Their corresponding subsystems are now mandatory for the
`noveltea_engine` target:

- `NOVELTEA_ENABLE_BGFX` — bgfx is always required for `noveltea_engine`.
- `NOVELTEA_ENABLE_RMLUI` — RmlUi is always required for `noveltea_engine`.
- `NOVELTEA_ENABLE_RMLUI_LUA` — RmlUi Lua is always required; RmlUi and Lua are both mandatory.
- `NOVELTEA_ENABLE_LUA` — Lua is always required for `noveltea_engine`.
- `NOVELTEA_ENABLE_TEXT` / `NOVELTEA_ENABLE_TEXT_LAB` — text stack is always required for `noveltea_engine`.
- `NOVELTEA_ENABLE_RENDER2D` — the bgfx 2D substrate is core infrastructure, not optional.
- `NOVELTEA_USE_IMGUI` — deprecated alias for `NOVELTEA_ENABLE_DEVTOOLS`.

NovelTea intentionally does not provide `NOVELTEA_NO_EXCEPTIONS`, `NOVELTEA_NO_RTTI`, or inverse
feature toggles. Exceptions and compiler RTTI are disabled unconditionally for every shipped C++
target. Supporting an alternate implementation path would weaken policy enforcement and is not a
supported configuration.
