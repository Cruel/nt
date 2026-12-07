# Linux focused rendering qualification (#716)

**Status: open; source-built Linux Release installation qualified for the
focused-rendering, graphics-free and CLI validation-performance gates.**
The remaining configurations, packaged editor comparison and wider release
certification are still required before #707 closure or Phase 3.

## Reproduction and admission

Use a clean source checkout of the exact candidate SHA with Node 24.18.0,
the repository-pinned dependencies, and the configured vcpkg package cache.
Build and stage the actual distribution, not a CLI borrowed from another
checkout. Run each source/prebuilt shaderc configuration in its own clean
build directory or checkout; do not substitute one build's worker or shaders.

```sh
cmake --preset linux-authoring-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
  -DNOVELTEA_BUILD_HOST_TOOLS=ON -DNOVELTEA_COMPILE_SHADERS=OFF \
  -DNOVELTEA_CMAKE_STAGE_RUNTIME_ASSETS=OFF \
  -DNOVELTEA_NATIVE_CLI_BUILD_IDENTITY="git:$(git rev-parse HEAD)"
cmake --build --preset linux-authoring-release --target noveltea-native-cli
pnpm -C editor run noveltea:build
node editor/scripts/check-native-cli-closure.mjs
mkdir -p build/reports/cli-focused-rendering
python3 tests/native_cli/focused_render_isolation.py --cpu-only \
  --cli build/cli/linux/noveltea --source-root . \
  --report build/reports/cli-focused-rendering/cpu-render.log
python3 tests/native_cli/focused_render_isolation.py \
  --cli build/cli/linux/noveltea --source-root . \
  --report build/reports/cli-focused-rendering/no-graphics.json
pnpm -C editor run noveltea:certify -- "$PWD/build/cli/linux/noveltea" --cli-only
```

For the prebuilt shaderc configuration, provide the pinned, checksum-verified
`NOVELTEA_PREBUILT_SHADERC_ROOT` to the installation script and the equivalent
CMake cache variable to the configure command. Preserve the dependency cache
configuration and logs for each build. The build script checks the complete
glsl-330 shader manifest and relocates the installation to a path with spaces.
The Build-produced host and Debian release candidates are additionally
downloaded and manifest-verified before the mandatory namespace/chroot checks;
the existing platform export, UI Test, license, and archive gates still run.

The isolation driver defaults to an unprivileged user namespace. On runners
that disallow unprivileged user namespaces, invoke the driver with `sudo -n
python3 ... --sudo` as in Build. The CPU namespace removes display environment,
masks `/dev/dri`, and uses a private PID namespace; it does not stop unrelated
host Xvfb sessions. Software must pass, auto must select software without the
external software-forcing variable, explicit hardware must fail closed. Real
hardware success requires a separately available GPU runner. The graphics-free
chroot contains only the relocated distribution, fixture inputs, basic writable
directories, and enumerated non-graphics ELF runtime libraries. It mounts a
private procfs plus `/dev/null` and `/dev/urandom`, never the host filesystem
or graphics devices. `readelf`, `ldd`, the compiled CLI source identity and
SHA-256 evidence for the archive members are recorded in the JSON report.
No Node/source/build directory is mounted. A missing worker must not prevent
ordinary validation or semantic tests; a UI Test must explicitly fail.

## Fixed pixel criteria and failure witnesses

Use `tests/native_cli/focused_render.py` as the executable specification.
Its `SAMPLES` map fixes the 5x5 interior regions at 1280x720, with per-channel
RGB tolerance 3 and opaque alpha 255. Spatial A/B checks include layered
(210,190), (210,430), (565,175), (880,175), (530,390), (620,425); panned
(117,162), (73,426), (472,156), (824,156), (287,190), (287,430); foreground
(100,100), (1000,675); world (490,360), (840,360), (870,165), (1000,675).
The Fixture C, Room, Composition, Animation, Layout and Feature Lab branches
fix their own expected regions and sample times in that script. Video center
5x5 primary-channel values must exceed 220 and other channels be below 35;
transparent video samples use the existing strict less-than-25 channel
tolerance. Repeated CPU samples compare complete decoded RGBA exactly.
Do not substitute PNG file-byte equality for decoded RGBA determinism.
For the existing cross-backend criteria retain the accepted regions and
tolerances in [Phase 2 certification](spatial-phase2-certification.md) and
`scripts/spatial-reference-fixtures.py`; rerun the relevant native/WASM gates
on the candidate. Historical acceptance is not a new candidate test result.

The public witness exercises fatal pre-response abort/retry, explicit backend
response mismatch, malformed response, missing resources, immutable pinned
bytes during change/restore, drift, invalid sibling isolation, Lua rejection,
media failure/cancellation, deadline/SIGINT, symlinks and atomic publication.
The candidate must preserve authored files and incumbent output on failures;
the destination race must preserve the competing destination and original
bytes. The script verifies process cleanup and absence of render metadata on
failure, rather than treating an exit code alone as sufficient evidence.

## Matched-host performance gate

Select the accepted pre-rendering baseline revision and its own CLI and
packaged Electron editor, and build the candidate equivalents on the same
host/configuration. Do not compare the historical WSL numbers against a
different machine or compare two modes of the same executable. The accepted
Phase 2 record identifies its native and editor evidence revisions separately;
record the selected baseline builds and their exact provenance.

```sh
node editor/scripts/certify-native-cli-performance.mjs --matched-host \
  "$BASE_CLI_SHA" "$CANDIDATE_SHA" "$BASE_EDITOR_SHA" "$BASE_CLI" "$CANDIDATE_CLI" \
  "$BASE_EDITOR" "$CANDIDATE_EDITOR" \
  "$BASE_STAGE_MANIFEST" "$CANDIDATE_STAGE_MANIFEST" \
  build/reports/cli-focused-rendering/performance.json
```

The matched mode binds each CLI to the expected compiled source identity
and independently verifies the packaged editor's emitted bundles and runtime
resources against its exact revision's stage manifest. The accepted Phase 2
CLI and editor evidence revisions may differ. It records executable and
editor app.asar/manifest hashes, unpacked CLI distribution
sizes, cold standalone/daemon validation and 30 interleaved warm validation
samples following five warmups. It reuses the existing 5,000-record packaged
Stage benchmark with 50 measured release-to-ack samples after five warmups,
requiring successful Stage behavior and zero graph IPC. Compare median and
p95 independently: candidate <= baseline + max(10% of baseline, 1 ms).
Both workloads must pass. Run on an idle matched host; preserve both editor
reports. For an accepted baseline, retain the editor's package manifest as
well as the hashes in the report. No performance conclusion can be drawn
without actual baseline and candidate artifacts.

To qualify the CLI portion separately before the candidate editor package is
available, use `--matched-cli BASE_CLI_SHA CANDIDATE_SHA BASE_CLI CANDIDATE_CLI REPORT`
with the same script. This report is explicitly marked `cli-only` and does not
close the packaged editor performance gate.

The local accepted Phase 2 baseline artifacts were located and verified:

| Artifact | Source revision |
|---|---|
| Installed CLI | `0facd771e5a93387cb4cbd4769261f2b2454d983` |
| Packaged editor | `37ce913732321f4a6d6da3085143462ea5359cfd` |

The baseline editor's manifest SHA-256 is
`793d26853e60473275ef6cb440366b239be6756d8470f15e494b7361f4b01268`,
and its app.asar SHA-256 is
`e41fe0ec3656bc6647ae09d9ffb20cbf2e3f993fb919aad762e750c55f2fb0cd`.
All 127 packaged runtime files checked against the manifest matched.
The baseline CLI also successfully compiled the standalone shader and texture,
exported the static Runtime Package, and passed the Feature Lab semantic Test
chosen for chroot qualification. These fixture smoke results are not candidate
performance or isolation results.

## Preliminary evidence, 2026-12-06

Workspace `ws_f1d21f552a`, checkout starting at
`4c10e02a07e7973b28fe1a527796f47661886ac2` (#712). Existing Debug binaries
were copied into a temporary installation with the private media tools from
the existing checkout. These are **not** a SHA-bound production archive.

| Artifact | SHA-256 |
|---|---|
| Debug CLI | `b8267897a20d3606f206d7ee278019c9f1ec7007d1879da80f1e22398f6a08cf` |
| Debug worker | `340cb5f9fe638a0df63027375ae4f81f9a052ff1d30842da4222a145d10b8495` |

- Clean Linux Release configure succeeded; compilation and staged production
  distribution are not established by that result.
- Updated relocated Debug public witness passed (`/tmp/nt-716-debug-focused.log`).
  Software and auto reported OpenGL, Mesa/X.org, llvmpipe (LLVM 15.0.6, 256 bits).
- The private CPU-only namespace also completed the public, Feature Lab and
  Stage video/media-cache witnesses with exit 0 (`/tmp/nt-716-cpu-debug.log`).
  Auto selected llvmpipe with the external software-forcing variable unset.
- Preliminary physically graphics-free chroot: version, minimal and Feature
  Lab validation, and media-tool check succeeded. Debug semantic Test failed
  code 70, `CLI_NATIVE_RUNTIME_COMPILER_UNBOUND`, because the Debug compiler
  identity is not bound. No production proof was synthesized or bypassed;
  the final gate requires the real Release provenance and source identity.
- ELF audit of the Debug CLI, worker and private FFmpeg found only the basic
  libc/libstdc++/libm/libgcc and dynamic loader dependencies.
- The new Build workflow structure tests passed (5/5); Python syntax and
  Node syntax checks passed.
- Native CLI inventory passed (51 public paths, 29 native actions, 16 IPC
  routes); production qualification unit tests passed (7/7).
- C++ policy initially exposed two #708 test-target configuration defects.
  `tests/tooling/windowless_capture_tests.cpp` and its target in
  `tools/editor_tool/CMakeLists.txt` now use the runtime compiler policy and
  nonthrowing assertions/filesystem operations. The focused preparation
  witness is host-only compiler/JSON tooling; the exact source/target pair
  is classified accordingly in `cmake/VerifyDependencyCompilerPolicy.cmake`,
  without exempting the engine witness or production runtime. Reconfigured
  the existing Debug build with `NOVELTEA_BUILD_PLAYER=ON` (previously OFF)
  so the policy could inspect the required player link graph. Module-boundary,
  schema-version and C++ policy passed; `native_windowless_capture` passed
  (1/1). Log: `/tmp/nt-716-policy-player.log`.

## Source-built Release installation, 2026-12-06

Tested source identity: `e99c457cad516c77e489a5011e02b088ea4b4c65`.
The clean Ninja Release configure and source-shaderc CLI build started at
`c891f4948912a5eb87b107570b079e2eb7ef309b`; all 1,736 build steps completed.
The intervening commits changed qualification scripts/docs only, not shipped
C++ implementation. The normal `pnpm -C editor run noveltea:build` script
reconfigured and rebuilt the source identity-bearing CLI objects for
`e99c457ca`, linked it, compiled and staged the full glsl-330 shader manifest,
verified pinned FFmpeg, and passed the relocation smoke in a path containing
spaces. The CLI reported the exact expected source identity. The initial
generated Makefiles configuration required clearing the generated FetchContent
subbuild CMake caches before switching to Ninja; the local package cache was
retained. Build logs: `/tmp/nt-716-release-configure.log`,
`/tmp/nt-716-release-build.log`, `/tmp/nt-716-release-stage.log`.

| Installed member | SHA-256 |
|---|---|
| CLI | `fc007cd6c07c8d75eebcbbee2b3ba3a801695fb5f2c0882ce8fac1b8e56ffcfb` |
| Engine worker | `be9e4bad4e642f596c5909d04d1552ca723c653e0b5fdb4f062a5c779a29b4f9` |
| Private FFmpeg | `e97c607b15e168c0466c8ea875887b21a4e96ed6b1d5be9d3ce0c504a22ebc2b` |

Installed distribution: 102 regular files, 149,193,181 payload bytes.
The source-built installation passed the following gates:

- Installed direct-C++ executable/worker closure and SHA-256 proof.
- Physical graphics-library-free chroot: all 19 expected command outcomes,
  ordinary version/validation/shaderc/texturec/media/semantic Test/package
  export, render unavailability with old PNG preserved, cold semantic Tests
  and static package export without the worker, and explicit missing-worker
  UI Test failure. The only dynamic dependencies for each binary were the
  loader, libc, libstdc++, libm and libgcc_s. No graphics libraries were copied.
- CPU-only namespace: all three public, Feature Lab and video/media-cache
  witnesses returned zero. Software and auto reported OpenGL, Mesa/X.org,
  llvmpipe (LLVM 15.0.6, 256 bits). Explicit hardware rejection and the public
  failure/race checks passed. No hardware success claim is made.
- Relocated Agent Kit, native CLI inventory (51 paths), and existing production
  regressions passed. The public contract suite initially failed on the
  obsolete 45-path assertion. Updated `tests/native_cli/contract.py` to require
  the exact 51-path inventory, render help and usage, plus unsupported-platform
  status (the latter is exercised on non-Linux runners). The rerun passed
  against the same Release binary, including native mutation, lifecycle,
  validation, narrative parity, Runtime Package bytes, font coverage and
  shader/material diagnostics. The associated test/docs corrections do not
  change the installed C++ binary.
- Production qualification unit tests passed (8/8), including packaged editor
  provenance rejection for incorrect revision, missing files and tampering.

Retained reports in this workspace:
`build/reports/cli-focused-rendering/source/{no-graphics.json,cpu-render.log,production-regressions.log,public-contract.log,cli-performance.json}`.
The isolation report retains all member hashes and the actual readelf/ldd
output. The report describes a local production installation, not a
Build-uploaded/downloaded release candidate.

Matched-host CLI performance: the accepted baseline CLI SHA-256
`a189d801b9c67ded8207497abaa8ac429768f8f10313938a05f6e49a70b076c5`
matches the Phase 2 ledger. Thirty interleaved warm samples per artifact
passed both thresholds:

| Measurement | Baseline | Candidate |
|---|---:|---:|
| Warm validation median (ms) | 3.312 | 3.282 |
| Warm validation p95 (ms) | 4.398 | 4.162 |
| Cold standalone validation (ms) | 132.127 | 134.389 |
| Cold daemon admission (ms) | 128.375 | 107.275 |
| Installed payload bytes | 142,158,355 | 149,193,181 |

The allowed warm median and p95 limits were 4.312 and 5.398 ms respectively.
The package increased by 7,034,826 bytes (~4.95%). This is a CLI-only matched
report; packaged editor release-to-ack remains unmeasured on this candidate.

Pinned alternate build inputs have been downloaded and verified under
`build/qualification-inputs/`: shaderc r6 archive SHA-256
`a5feee27f79ee7b7aa57f3b18f03be4692a21ab4245650c9073406d0b954f01e`
and FFmpeg r3 archive SHA-256
`cb2640b736c0b179b7e1cf292d69f87a264c1bb505d50b8d94d8febb04178d59`.
The shaderc archive is extracted at
`build/qualification-inputs/shaderc/toolchain`. The prebuilt-input Release
configuration has not yet been built or certified.

Still required before acceptance: prebuilt shaderc and remaining local-cache
configuration certification, actual CI artifact upload/download and promotion
checks, matched packaged-editor performance, candidate native/WASM Phase 2
pixel checks, full candidate UI Test/license/native authoring/renderer and
remaining production regression suites, and existing Windows/macOS ordinary
contracts. No Linux acceptance gate is waived. Windows/macOS rendering remains
unsupported.
