# Tests, Feature Lab and Benchmarks

## Owns / does not own

Owns the test programs, their fixtures and Projects, test tiers, coverage, and the benchmarks.

Folders: `tests/`, `apps/benchmark/`, `tools/benchmark/`, `tools/feature-lab/`, `examples/`,
`editor/src/renderer/test/`, `editor/src/renderer/test-support/` and `editor/src/test-support/`.

Does not own:

- **When a test is needed, and how much to run:** [development policy](../agents/development.md).
- **Commands and setup:** [Build and Verify](BUILD_AND_VERIFY.md). It covers `VCPKG_ROOT`, `xvfb-run` and
  running one failing test.
- **CI workflows:** [build guide](OVERVIEW.md).
- **What the tested code should do:** the guide of that area. Its Testing section names the targets.
- **Tests in a Project:** [Test records](../engine/TEST.md) and [playback](../editor/preview/PREVIEW_AND_TEST_PLAYBACK.md).

## How it works

Tests run at several levels. Use the lowest one that shows the behavior.

| Level | Where | Run with |
| --- | --- | --- |
| C++ | `tests/<area>/`, grouped into programs in `tests/CMakeLists.txt` | The program or CTest |
| Images | The `*_readback_verifier.cpp` tests | CTest, as a `_capture` and `_verify` pair |
| Project compiler and CLI | `tools/project_authoring/*_certify.cpp`, `tests/native_cli/*.py` | CTest |
| Editor | `editor/src/renderer/test/`, Vitest | `pnpm -C editor run test '<file>'` |
| Scripts and CI | `tests/ci/`, `scripts/*.test.mjs`, `editor/scripts/*.test.mjs` | `node --test` |
| Web player pages | `tests/web/*.mjs` | `node --test` |
| Whole game | Authored Tests in Feature Lab | `noveltea --project tests/projects/feature-lab test run [id]` |

1. CMake registers every C++ and CLI test with CTest. Each Catch2 case is its own CTest.
2. A script sorts them into Quick, Regression and Certification
   ([tiers](NATIVE_TEST_CONSOLIDATION.md)). CI runs them in shards, and the largest CLI ones against the
   Release CLI.
3. Coverage and nightly checks run in their own workflows.

**Feature Lab** is an ordinary Project in `tests/projects/feature-lab/`. It shows every feature that a player
can notice, for checking by hand and as an example for authors. Its catalog, `assets/data/feature-lab.json`,
lists the stations and what to check in each, and feeds the in-game menu.

**Benchmarks** are run by hand on a known machine. CI checks only that the Web version works, never speed.

## Main files

- `tests/CMakeLists.txt`: C++ test programs and image tests
- `tools/editor_tool/CMakeLists.txt`: registers most tests in `tests/native_cli/`
- `scripts/run-tests.sh`, `scripts/ci/linux-native-shards.py`: tiers and shards
- `tests/runtime_test_services.hpp`, `tests/fake_*.hpp`, `tests/frozen_wall_clock.hpp`: stand-ins for C++ tests
- `editor/vite.config.ts`: Vitest settings, and which tests get a DOM
- `editor/src/renderer/test-support/`: fakes for the native session, commands and files
- `editor/src/renderer/test/fixtures/`: compiled Project samples and a minimal Project. C++ tests use them too
- `tests/projects/`: Feature Lab, `spatial-reference-*`, the model, lighting and
  illustrated-alley Projects
- `tests/doc-examples/`: Projects shown in the Agent Kit and the Website
- `tests/assets/models.lock.json`: downloaded 3D models with their hashes
- `tools/feature-lab/validate.mjs`: checks the catalog
- `examples/noveltea-examples.revision`: accepted commit of the public examples

## Common changes

### Add a C++ test

1. Look for an existing test of the same contract, using the
   [ownership table](NATIVE_TEST_CONSOLIDATION.md#who-owns-which-contract).
2. Add the case to the file for that area. For a new file, add it to a program in `tests/CMakeLists.txt`
   that already links the needed library.
3. Build that program and run it. Cases in the main programs run in Quick; the few others are in Regression.

### Add a CLI test

These scripts test the CLI itself. To check a game rule through the CLI, use an authored Test in Feature Lab.

1. Extend the script in `tests/native_cli/` that owns the contract, or add one.
2. Register a new script with `add_test()` in `tools/editor_tool/CMakeLists.txt`.
3. It joins Regression. For another tier, change `linux-native-shards.py`.

### Add an editor test

Add `<name>.test.ts`, or `.test.tsx` when it renders components, to `editor/src/renderer/test/`. If a
`.test.ts` file needs a DOM, list it in `domTestFiles` in `editor/vite.config.ts`.

### Show a feature in Feature Lab

1. Decide whether it [applies](../agents/development.md#feature-lab-applicability).
2. Add or extend a station, its catalog entry and its authored Test.
3. Follow the [Feature Lab README](../../tests/projects/feature-lab/README.md), including the model download.
4. Run `node tools/feature-lab/validate.mjs --project tests/projects/feature-lab`, then the authored Test.
5. The Test does not judge the picture. Look at it in the editor's preview.

### Other changes

- A benchmark: [a new option](GRAPHICS_BENCHMARK.md#add-an-option-to-a-workload),
  [a new workload](GRAPHICS_BENCHMARK.md#add-a-workload) or
  [comparing two versions](GRAPHICS_BENCHMARK.md#compare-two-versions)
- A 3D model for tests: [model corpus](../../tests/assets/README.md)
- The public examples commit: [move the pin](DEVELOPMENT_EXAMPLES.md#move-the-pin)
- A tier, or an expensive test: [test rules](NATIVE_TEST_CONSOLIDATION.md#rules)

## Rules

- Skipped is not passed. CTest marks exit code 77 as skipped, so report it that way.
- Test the CLI that you just built, with `--no-daemon` or its own daemon, and never rely on a warm cache.
- Never write a second Project reader, validator or compiler in TypeScript for tests. Use the native CLI or
  addon. The Web export fixture's asset writer is for tests only.
- A C++ test that drives frames itself must send newly accepted operations and poll audio completions every
  frame, as the engine does. Otherwise waiting operations never finish.
- Work on temporary copies. Tests must not change tracked Projects.
- `feature-lab.json` is the only catalog. `ready` means that a station exists, not that someone checked it.
- Map stations are left out of Feature Lab until the maintainer asks for them.
- Never compare speeds from different machines. Debug, Xvfb and software rendering count only in the
  [matched 2D gate](SPATIAL_QUALIFICATION.md#2d-performance-gate).
- Old fixtures are updated with the format. Tests must not keep a reader for an old shape.

## Testing

- Test script or tier: `node --test tests/ci/*.mjs`
- Test helper: every program that includes it
- Feature Lab catalog tools: `node --test tests/ci/feature_lab_tests.mjs`
- Benchmark: its [own CTests](GRAPHICS_BENCHMARK.md#testing), which CI does not run
- Coverage scripts: `node --test tests/ci/coverage_tests.mjs`

## Read more

- [Native test tiers](NATIVE_TEST_CONSOLIDATION.md): tiers, cold acceptance, who owns a contract
- [Coverage](COVERAGE.md): reading reports, running it locally
- [Spatial qualification](SPATIAL_QUALIFICATION.md): 2D performance gate and picture fixtures
- [Focused rendering](../architecture/certifications/cli-focused-rendering.md): `noveltea render` without a GPU
- [Benchmark](GRAPHICS_BENCHMARK.md), [its workloads](GRAPHICS_BENCHMARK_WORKLOADS.md) and
  [CLI benchmark](CLI_BENCHMARK.md)
- [Public examples](DEVELOPMENT_EXAMPLES.md): how the Website's games are checked
- [CLI test scripts](../../tests/native_cli/README.md): what many of them cover
- [Domain documents](../agents/domain.md) and [issue tracker](../agents/issue-tracker.md): agent rules for planning
