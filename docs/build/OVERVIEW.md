# Build Documentation Overview

## Purpose

Use this entrypoint before changing CMake presets, dependencies, shader compilation, platform build wiring, CI build behavior, or verification commands.

## Current Documents

- `docs/build/BUILD_AND_VERIFY.md` lists the common local verification commands for Linux, Web, Android, editor, and smoke checks.
- `docs/build/NATIVE_TEST_CONSOLIDATION.md` records the measured native test cost audit, local test tiers, contract ownership and consolidation backlog.
- `docs/build/LOCAL_BUILD_CACHE.md` documents automatic local compiler caching, Linux Debug artifact optimizations and the host-local dependency store.
- `docs/build/GRAPHICS_BENCHMARK.md` documents the standalone Linux/Android SDL3/bgfx graphics benchmark, measurement semantics, platform launch/ADB report retrieval, and hardware smoke.
- `docs/build/COVERAGE.md` describes separate informational native/editor coverage, exclusions, CI artifacts, and local measurement.
- `docs/build/EXTENDED_QUALIFICATION.md` covers local sanitizer runs, nightly diagnostics, and qualification evidence.
- `docs/build/DEVELOPMENT_SNAPSHOTS.md` describes exact-commit master toolchain publication, consumer verification, and retention.
- `docs/build/RELEASE_CANDIDATES.md` documents the #642 integration-branch candidate manifest, trusted producer/consumer seam, bounded compiler/dependency caching and cache-budget maintenance; it is not yet a completed Build/Release cutover.
- `docs/build/DEVELOPMENT_EXAMPLES.md` describes the exact public-examples pin, qualification artifact, pin-update PR workflow, and local site preparation contract.
- `docs/build/CMAKE_OPTIONS.md` lists supported CMake cache variables, dependency acquisition choices, shader tool paths, runtime asset paths, and removed options.
- `docs/build/PLATFORM_EXPORT_SUPPORT.md` records the versioned initial player-template/export target matrix and provisional compatibility floors.
- `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` defines the active compiler, dependency,
  custom-RTTI, host-tool exemption, and dependency-admission policy.
- `docs/architecture/HOST_MODULE_DEPENDENCY_AUDIT.md` records the final configured target graph,
  public/private dependency visibility, platform differences, public-header closure, and source-size
  review. Regenerate exact reports with the `module-dependency-inventory` target.
- `docs/architecture/MODULE_BOUNDARY_POLICY.md` defines the enforced production include/link graph and
  exception process. `public-header-probes` validates module and Engine consumer closure.
- `docs/architecture/SCHEMA_VERSION_POLICY.md` governs versioned build artifacts, generated manifests,
  and caches. Their build/read paths must emit and accept only the inventoried current identity and
  version.
- `docs/archive/reports/CXX_NO_EXCEPTIONS_BENCHMARK_REPORT.md` preserves the historical migration
  size and runtime comparison; it is not current build policy.

## Code Areas

- `CMakeLists.txt`, `engine/CMakeLists.txt`, `apps/*/CMakeLists.txt`, and `cmake/` define C++ build behavior.
- `android/` contains the Android Gradle project and native build integration.
- `.github/workflows/` contains CI/release workflows.
- `package.json` and scripts under `scripts/` may provide Web smoke and helper commands.

## Agent Rules

For CI scheduling and cache changes, use the [Build workflow](../../.github/workflows/build.yml)
and the [candidate cache policy](RELEASE_CANDIDATES.md) as the source of truth. Compare cold and
warm runs at the same revision before changing timeouts.

Keep Linux and Web builds healthy after engine/build changes. Run the smallest relevant build first, then the broader build or smoke check called out by `docs/build/BUILD_AND_VERIFY.md` when the touched area requires it.

When adding or removing a CMake option, update `docs/build/CMAKE_OPTIONS.md` and any affected command examples in `docs/build/BUILD_AND_VERIFY.md`.

When changing Android, shader, packaged-asset, or cross-platform build behavior, record the completed verification and any unavailable SDK/tool limitation in the final response.
