# Practical model test corpus

`models.lock.json` pins upstream revisions, content hashes and attribution for
third-party GLB, VRM and VRMA assets. These models are the primary visual integration
inputs for Model Foundation, Ozz animation, and humanoid certification. Do not
commit the binaries or edit the cached originals. Procedural test inputs remain
appropriate for exact mathematical oracles and malformed/budget boundary cases,
but a procedural readback alone is not realistic visual certification.

## Test selection and fixture retirement

Use this shared corpus for GLB import, Ozz playback and VRM/VRMA integration
instead of maintaining parallel generated model projects for those features.
Reuse existing captures and witnesses where they protect the same contract.

| Verification | When to run |
| --- | --- |
| Focused mathematical, codec, rejection and boundary tests | Normal CI and relevant V1 changes |
| Practical native rendering and live-player integration | Model-related changes and V2 certification |
| NovelTea native/WebGL2 comparison | Relevant V2 renderer certification |
| Independent Three.js/three-vrm visual review | On demand for substantial rendering, import or animation changes and applicable certification |

Retire redundant procedural 3D integration fixtures and their test registrations
once the practical corpus or a smaller focused test protects the same behavior.
Audit existing Model Foundation, animated-model and humanoid reference projects
as a single group; avoid retaining a separate broad fixture just because a
previous phase introduced it. Keep generated inputs only where they isolate a
distinct mathematical invariant, malformed/unsupported source, exact rendering
contract, lifecycle behavior or budget boundary that the practical corpus
cannot reliably exercise. Prefer a small targeted test over a permanent scene
and another full readback matrix. Do not remove a unique acceptance witness
before its replacement passes, or weaken existing numerical tolerances.

Finish the outstanding #827 V2 acceptance gates using their existing witnesses;
then consolidate redundant procedural integration coverage rather than keeping
both complete suites indefinitely. Retain historical certification reports as
evidence, not as a requirement to continue running obsolete tests. Evaluate the
reduction in test count, runtime and fixture maintenance as part of that audit.

Populate the shared cache once, from any worktree:

```sh
python3 scripts/fetch-test-models.py
```

Defaults are `$XDG_CACHE_HOME/noveltea/model-cache` (or
`~/.cache/noveltea/model-cache`) on Linux/WSL, `%LOCALAPPDATA%/NovelTea/model-cache`
on Windows, and `~/Library/Caches/NovelTea/model-cache` on macOS. Set
`NOVELTEA_MODEL_CACHE_ROOT` to override on any platform. All worktrees for the
same user reuse the content-addressed `blobs/<sha256>` files; interprocess locks
and checksum-verified atomic publication prevent duplicate or partial downloads.
`--offline` fails on absent or corrupted blobs instead of using the network.
`--import-dir <directory>` verifies and seeds already downloaded files.
`--materialize <directory>` makes private copies for mutable test projects.
An entry with a `derivation` is the one exception to using originals unchanged: `url` and
`sourceSha256` pin the untouched upstream file, and `sha256` pins the result of running the named
script on it. `pink-claw-clip-girl` uses `scripts/fit_vrm_model_budgets.py`, because the original
exceeds the skin-joint, spring, scene-node and texture-slot budgets. It shortens the hair rig and drops
blank placeholder textures. Its geometry, 115 morph targets and expressions are
unchanged. Derive only from a source whose license allows modification.
There are no writable hard links into the shared cache. License/credit fields
are included in the JSON report; preserve them when distributing captures.

Run a native visual smoke suite after building the Model/Ozz/VRM-enabled CLI:

```sh
xvfb-run -a python3 tests/native_cli/practical_model_reference.py \
  --cli build/linux-debug/tools/editor_tool/native-cli/noveltea \
  --output-root build/reports/practical-model-reference --offline
```

Select models with repeated `--model` flags for focused development. The suite
uses original unchanged sources; it authors only private Project records, camera,
lighting and animation/expression intent. It retains original-size PNGs, CLI
diagnostics, source revisions, renderer information and hashes. Inspect the
actual captures, including animation poses, VRM three-quarter views and the same
external VRMA gesture retargeted to both avatars, and
record visual findings in the certification ledger. Pixel sanity and repeat
checks do not prove fidelity against another implementation. For V2 also
exercise the corresponding live-player and WebGL2 parity cases; this native
smoke suite alone does not certify those targets or exact VRMA retargeting fidelity.
The live-player smoke driver exports each original model as an actual runtime
package and observes animation, skinning, Gameplay pause/resume, and a retained
player screenshot:

```sh
xvfb-run -a python3 tests/native_cli/practical_model_reference_player.py \
  --cli build/linux-debug/tools/editor_tool/native-cli/noveltea \
  --player build/linux-debug/apps/player/noveltea-player \
  --output-root build/reports/practical-model-reference
```

The opt-in WebGL2 comparison uses the same pinned assets and animation
sources. It samples the native model silhouette in named interior regions
before looking at the Web readback (mean RGB delta <= 4, maximum channel
delta <= 12 for VRM and <= 2 for non-VRM). It retains both readbacks and
foreground overlap, and requires visible animation and deterministic repeat
scrubs on both renderers. This is NovelTea cross-target parity, not an
independent renderer comparison.

```sh
xvfb-run -a python3 tests/native_cli/practical_model_reference_wasm.py \
  --cli build/linux-debug/tools/editor_tool/native-cli/noveltea \
  --preparation build/linux-debug/tools/editor_tool/noveltea-focused-preparation-certify \
  --web build/web-editor-preview/apps/editor_preview \
  --output-root build/reports/practical-model-reference
```

The opt-in CTests `native_cli_practical_model_reference`,
`native_cli_practical_model_reference_player` and
`native_cli_practical_model_reference_wasm` are available with
`-DNOVELTEA_ENABLE_EXTERNAL_MODEL_TESTS=ON` and the Linux rendering targets.
It runs offline: prepare the cache before invoking it. CI may restore the same
cache directory keyed by the manifest digest, then fill missing blobs before
certification. Ordinary builds and unit tests do not access the network for
these assets. The cache tests run with local/mock data on all host platforms.

### Independent reference renderer

For visual review against another implementation, use the pinned Three.js
and three-vrm render harness. This is an on-demand comparison tool, not a
mandatory regression suite or a dependency of routine CI. Do not commit
reference screenshots or establish cross-renderer RGB golden-image thresholds.
Inspect actual side-by-side images and investigate meaningful discrepancies;
reuse this tool rather than adding model-specific reference-renderer drivers.
Install its optional dependencies once in the
user-wide cache (no changes to the Editor's dependencies):

```sh
ref_cache="${XDG_CACHE_HOME:-$HOME/.cache}/noveltea/model-cache/reference-renderer-v1"
mkdir -p "$ref_cache"
printf '%s\n' '{"private":true,"dependencies":{"three":"0.180.0","@pixiv/three-vrm":"3.4.2","@pixiv/three-vrm-animation":"3.4.2"}}' > "$ref_cache/package.json"
npm install --prefix "$ref_cache" --ignore-scripts --no-audit --no-fund
```

Supply the retained report from `practical_model_reference_wasm.py` (its
`--native-only` mode suffices). Use an absolute report path and an absolute
output directory:

```sh
xvfb-run -a editor/node_modules/.bin/electron --no-sandbox \
  tests/native_cli/practical_model_reference_renderer.cjs \
  "$native_report" "$ref_cache" "$reference_output"
python3 tests/native_cli/practical_model_reference_review.py \
  "$native_report" "$reference_output/report.json"
```

The harness checks original asset digests against the corpus lock, records
renderer versions and dependency-lock digest, and reloads the model at every
sample. The review verifies capture digests, animation changes and identical
repeat samples, and reports unaligned foreground-mask intersection over union.
This mask is sensitive to lighting and antialiasing: it is a diagnostic for
manual side-by-side review, not an independent-renderer RGB acceptance threshold.
