# Build, Dependencies and CI

## Owns / does not own

Owns how NovelTea is configured, compiled, checked, packaged and released: CMake, presets, dependencies,
shader build steps, policy checks, CI workflows and editor packaging.

Folders: `cmake/`, `.github/`, `scripts/`, `third_party/`, `editor/scripts/`, `editor/native/`,
`editor/branding/`, and the loose files in the repository root, `engine/` and `editor/`.

Does not own:

- **Android and Web builds and player export:** [platforms](PLATFORM_EXPORT_SUPPORT.md).
- **What tests check, and test tiers:** [native tests](NATIVE_TEST_CONSOLIDATION.md).
- **Shader source and Materials:** [Shader](../engine/SHADER.md).
- **What the CLI and compiler do:** [CLI](../editor/CLI.md). This area only builds them.
- **Editor behavior:** [editor](../editor/OVERVIEW.md).

## How it works

**A native build**

1. A preset in `CMakePresets.json` picks the build folder, options and vcpkg triplet.
2. `CMakeLists.txt` reads `VERSION`, then sets up the local caches before `project()`, because vcpkg
   installs packages at that point.
3. Dependencies come from vcpkg (`vcpkg.json`) or from pinned downloads in `cmake/NovelTea*.cmake`. All
   C++ that ships is built without exceptions or RTTI.
4. `engine/CMakeLists.txt` builds six libraries, from `noveltea_domain` up to `noveltea_engine`. Host tools,
   apps and tests follow.
5. The host `noveltea` CLI compiles shaders. Final apps stage shaders and assets; libraries never do.

The CLI is therefore needed before the first full build. `pnpm -C editor run noveltea:build` makes it.

**CI and release**

1. `build.yml` checks and builds everything, including every binary that ships.
2. Coverage and nightly Extended Qualification run separately.
3. After a successful Build, other workflows publish development snapshots and the Website.
4. `release.yml` promotes the exact files from a `master` Build. It never compiles them again.

**The editor package** combines the Vite+ bundles, native addon, CLI, media tools and Web preview into a
checked stage, which electron-builder packages.

## Main files

- `CMakeLists.txt`: options, bgfx, shared dependencies, policy targets
- `CMakePresets.json`: presets and build folders
- `cmake/NovelTeaModuleFileClassification.cmake`: which library owns each engine source and header
- `cmake/NovelTeaShaderManifest.cmake`, `NovelTeaShaders.cmake`: built-in shader programs
- `cmake/NovelTeaCompilerPolicy.cmake`: compiler rules for shipped code
- `cmake/NovelTeaLocal*.cmake`, `scripts/build-cache.mjs`: local caches
- `cmake/Check*.cmake`: policy checks. Each has a `Verify*Checker.cmake` test.
- `cmake/PackageNovelTea*.cmake`: player templates and release files
- `scripts/run-*.sh`: local wrappers for the tests, editor, sandbox, Web and Android
- `scripts/ci/release-candidates.json`: every binary that ships
- `scripts/ci/release-candidate.mjs`, `release-promotion.mjs`: candidate and release trust
- `.github/actions/`: steps shared by workflows
- `editor/scripts/build-noveltea-cli.mjs`: the CLI build
- `editor/scripts/build-native-authoring-addon.mjs`: the editor's native addon
- `editor/scripts/dev-editor.mjs`: development launcher
- `editor/scripts/editor-distribution-lib.mjs`: editor staging and checks

## Common changes

### Add, move or remove an engine source file

1. Edit its library's list in `cmake/NovelTeaModuleFileClassification.cmake`. List headers too.
2. If an include crosses libraries, read the
   [module boundary policy](../architecture/MODULE_BOUNDARY_POLICY.md) first.
3. Build `cxx-policy`.

Tests are listed in `tests/CMakeLists.txt`, and host tools in `tools/*/CMakeLists.txt`.

### Add or change a CMake option

1. Declare it in the `CMakeLists.txt` or module that uses it, and set it in presets where needed.
2. Pass it through `android/app/build.gradle` if Android needs it.
3. Update [CMake options](CMAKE_OPTIONS.md).

### Add or update a dependency

1. For a new shipped C++ library, pass the
   [admission gate](../architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md#contributor-checklist) first.
2. Use `vcpkg.json` for desktop packages, or `noveltea_fetchcontent_declare()` with a version and hash for
   source builds. Check Web and Android too.
3. Update `cmake/player-license-sources.json` so that players carry the license.
4. Update the dependency table in the policy, then build `cxx-policy`.

RmlUi patches have [their own steps](CMAKE_OPTIONS.md#rmlui-patches).

### Add a built-in shader program

Add it to `cmake/NovelTeaShaderManifest.cmake`, or `cmake/NovelTeaEditorShaderManifest.cmake` if only the
editor uses it. List new shared includes in `noveltea_collect_shader_inputs()`.

### Change CI

1. Edit the workflow, or the action if several share the step.
2. For a shipped binary, start from [Release candidates](RELEASE_CANDIDATES.md).
3. Run `node --test tests/ci/*.mjs`.
4. Compare cold and warm runs of the same commit before changing a timeout or cache size.

### Change editor packaging

Follow [editor build and distribution](../editor/BUILD_AND_DISTRIBUTION.md).

## Rules

- Follow the build folder, parallelism and formatting rules in [Build and Verify](BUILD_AND_VERIFY.md).
- `VERSION` is the only place to write the product version.
- Pin every download to an exact version and hash. A cache never replaces a pin or a check.
- Never add exceptions, RTTI or an option to turn them on. Host tools have a
  [limited exemption](../architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md#host-tool-exemption).
- Libraries must not depend on shader or asset staging. Attach staging to the final app or test.
- Fix a policy failure instead of adding to an allowlist.
- Never compile a shipped binary in Release, or publish from anything but a `master` Build and a version tag.
- Keep the workflow name `Build` and its artifact names. Other workflows look them up.
- Use the root pnpm workspace and lockfile only.

## Testing

- CMake, dependencies, templates: `cxx-policy`, then the affected target on each platform it reaches
- Local caches: `node --test scripts/build-cache*.test.mjs`
- CI scripts and workflows: `node --test tests/ci/*.mjs`
- Editor packaging: `pnpm -C editor run package`, then `package:smoke`

Commands and setup are in [Build and Verify](BUILD_AND_VERIFY.md).

## Read more

- [Build and Verify](BUILD_AND_VERIFY.md): commands, setup, what to run
- [CMake options](CMAKE_OPTIONS.md): options and dependency sources
- [Local build cache](LOCAL_BUILD_CACHE.md): ccache, shared packages, debugging symbols
- [Release candidates](RELEASE_CANDIDATES.md): what ships, release trust, CI caches
- [Extended Qualification](EXTENDED_QUALIFICATION.md): nightly checks, sanitizers, fuzzing
- [Development snapshots](DEVELOPMENT_SNAPSHOTS.md): public `master` toolchain builds
- [Editor build and distribution](../editor/BUILD_AND_DISTRIBUTION.md): launcher, staging, installers
- [Coverage](COVERAGE.md), [graphics benchmark](GRAPHICS_BENCHMARK.md),
  [public examples](DEVELOPMENT_EXAMPLES.md): their build and CI parts
- [Schema version policy](../architecture/SCHEMA_VERSION_POLICY.md): manifests and caches with a version
- [Module dependency audit](../architecture/HOST_MODULE_DEPENDENCY_AUDIT.md): the library graph
- [CI cutover ledger](ATOMIC_CUTOVER_ACCEPTANCE.md): evidence for #646, still open
