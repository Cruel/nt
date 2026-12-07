# Linux focused rendering qualification

Acceptance and historical execution evidence belong in [#716](https://github.com/Cruel/nt/issues/716);
retain generated reports in CI artifacts or the ignored build directory, not Git.

## Installed Release gate

Use a clean candidate checkout, Node 24.18.0, pinned vcpkg dependencies and
the configured package cache. Run source and checksum-verified prebuilt
shaderc configurations in separate clean build directories (or clean the
generated build directory between configurations). For the latter, set
`NOVELTEA_PREBUILT_SHADERC_ROOT` both in the environment and CMake cache.
Do not substitute another build's worker or resources.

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

The Build workflow verifies the downloaded archive manifest, glsl-330 shader
closure, relocated installation, export, UI Tests, licenses and isolated
rendering. Use `sudo -n python3 ... --sudo` when unprivileged namespaces are
unavailable. CPU isolation removes display variables, hides DRM and requires
software/auto success and explicit hardware rejection. Hardware success is
conditional on a suitable runner. The graphics-free chroot admits only
installed files and non-graphics ELF dependencies; ordinary commands must
work even without the worker. Windows/macOS rendering remains unsupported.

The executable criteria live in `tests/native_cli/focused_render.py` and
`focused_render_isolation.py`: fixed 5x5 sample regions at 1280x720, RGB
tolerance 3, alpha 255, exact repeated decoded RGBA, and explicit failure,
cleanup, source-invariance and atomic publication checks. Use the existing
[Phase 2](spatial-phase2-certification.md) and
`scripts/spatial-reference-fixtures.py` native/WASM comparisons without
relaxing their accepted coordinates or rounding tolerances.

## Matched-host performance

Use independently built, revision-bound baseline and candidate artifacts
on the same idle host. The accepted CLI and editor revisions may differ.

```sh
node editor/scripts/certify-native-cli-performance.mjs --matched-host \
  "$BASE_CLI_SHA" "$CANDIDATE_SHA" "$BASE_EDITOR_SHA" "$BASE_CLI" "$CANDIDATE_CLI" \
  "$BASE_EDITOR" "$CANDIDATE_EDITOR" \
  "$BASE_STAGE_MANIFEST" "$CANDIDATE_STAGE_MANIFEST" \
  build/reports/cli-focused-rendering/performance.json
```

The harness verifies compiled CLI identities and packaged editor manifests.
After warmup, compare 30 paired CLI validation samples and the existing
5,000-record Stage benchmark (50 samples). Both median and p95 must be at
most baseline + max(10% of baseline, 1 ms). Record cold timings and package
size. `--matched-cli BASE_CLI_SHA CANDIDATE_SHA BASE_CLI CANDIDATE_CLI REPORT`
qualifies only the CLI portion, not the editor gate. Do not compare timings
from different hosts or bypass a missing candidate artifact.
