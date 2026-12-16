# Feature Lab CPU performance diagnosis

## Status

Fixed: Runtime Session now caches prediction requirement discovery by semantic frontier,
while refreshing authoritative values on every publication. The reported symptom was a saturated CPU
core and ~14 FPS after starting the Lab menu in WSL2, despite accelerated `glxinfo`.
The local reproduction showed the visible menu at ~39–43 FPS at 1280×720. The exact
14 FPS report was not reproduced, but a substantial independent main-thread bottleneck
was confirmed in the same Project/runtime path.

## GPU identity

`OpenGL / SDL3` identifies APIs, not acceleration. `glxinfo` checks a different
context from the application and is insufficient by itself.

With process-local settings:

```sh
export LD_LIBRARY_PATH=/usr/lib/wsl/lib:${LD_LIBRARY_PATH:-}
export GALLIUM_DRIVER=d3d12
export MESA_D3D12_DEFAULT_ADAPTER_NAME=NVIDIA
```

A debugger finish breakpoint on `bgfx::gl::getGLString`, when its `_name` argument
was `GL_RENDERER` (`0x1f01`), captured the sandbox's actual string:

```text
D3D12 (NVIDIA GeForce RTX 5070 Ti)
```

Thus this reproduction was hardware accelerated. The EGL/X11 initialization still
printed a DRI3 warning; that warning alone did not establish software fallback.
The renderer's trace callback currently discards bgfx trace messages, and its
ordinary API-name log does not expose the hardware renderer string.

## Reproduction

Use the existing package exported by `scripts/run-labs.sh`. From the repository
root, with the settings above:

```sh
build/linux-debug/apps/sandbox/noveltea-sandbox \
  --project-assets build/run-labs \
  --compiled-project project:/feature-lab.ntpkg \
  --run-runtime --skip-title-screen --frames 120 --render-perf \
  --screenshot build/labs-gpu-diagnosis/baseline.ppm
```

Build was Debug with render-perf enabled. The screenshot verified the Lab catalog
menu was visible. Logged FPS samples ranged from 39 to 43, with median 42.

## Main-thread evidence

Four debugger interruptions of the running app landed in runtime Flow prediction.
The deeper stacks included:

```text
Engine::Impl::tick
GameHost::advance
RuntimeSession::dispatch
RuntimeSession::project_publication
build_prediction_context
FlowPredictor::predict
PredictionTraversal / ordinary Room topology / Scene and Dialogue traversal
find_slice (linear comparison of prediction points)
```

This identifies prediction-context requirement collection as a strong CPU hotspot,
not a shader-conversion or software-rasterization problem. Sparse stack samples do
not quantify individual inner-function costs or establish that linear lookup is
itself the dominant part. Broader traversal and repeated recomputation both require
profiling before selecting an optimization.

## Controlled ablation

Without changing source, a debugger breakpoint at
the pre-fix `engine/src/runtime/runtime_session.cpp:89` jumped to the existing early return at
line 90 (these line numbers describe the pre-fix source only). At that location `context` has already been copied from
`navigation_context`; later requirement-discovery locals have not been constructed.
This skipped `build_prediction_context`'s speculative requirement traversal while
leaving normal rendering and mandatory asset publication in place.

**Do not ship or adopt this bypass.** It omits prediction facts and can change
speculative plans; it is an attribution experiment, not a correctness-preserving fix.

An initial 180-frame ablation finished too quickly for the menu to appear, so it
was not used as the final comparison. A 1,500-frame run allowed asynchronous work
to settle and captured the same visible Lab menu. Across that run, logged FPS had
median **218**, versus **42** in the ordinary run. It still used the accelerated
NVIDIA context. This strongly supports expensive requirement prediction as a major
cause of reduced frame rate in the reproduction.

Local debugger scripts, logs, and screenshots are in
`build/labs-gpu-diagnosis/`. The build directory is not a durable artifact; this
record preserves the bounded findings. The diagnostic phase introduced no source
instrumentation or production bypass. The subsequent source fix is described below.
The existing user change to `scripts/run-labs.sh` was left untouched.

## Fix and verification

The implemented fix separates requirement discovery from authoritative fact evaluation.
`RuntimeSession` retains one discovery result keyed by the normalized discovery context
and active semantic roots. The Compiled Project is immutable and belongs to the session;
no cache is shared across projects or persisted. Root equivalence is owned by runtime
and reused by the asset gate. See [Flow Prediction Boundary](OVERVIEW.md#flow-prediction-boundary)
for the current cache contract.

A normal run with prediction enabled, **without debugger bypass**, captured the same
visible menu over 1,500 frames: median **249 FPS**, range **235–282**. A separate
900-frame debugger-count run recorded **905 context builds but only one requirement
discovery**. This verifies the expensive prepass is reused rather than disabled.
Artifacts: `fixed.log`, `fixed.ppm`, and `discovery-count.log` in the local diagnosis directory.

Regression coverage verifies Scene-frontier invalidation, fresh global and non-global
Condition values across clock ticks, fresh slot-bound Interaction facts, and semantic
root equality (including reveal microstate versus cue/wait changes). Full native runtime,
Lua/script, and asset test suites passed, along with the production asset boundary policy
tests. Linux sandbox and Web-debug player compilation, Linux/Web C++ policy, and the
repository-pinned format check passed. Full repository-wide CTest and browser playback
were not run; verification stayed focused on the changed portable runtime boundary.
Android/editor verification is not applicable: no platform/build or editor code changed.

Feature Lab is **already covered** by its ordinary catalog/menu reproduction; no authored
Project behavior changed. Prediction remains enabled, mandatory publication is unchanged,
and no diagnostic bypass or source instrumentation is present in the fixed application.

## Full-game Model playback (2026-12-16)

Continuous animation previously caused repeated structural checkpoints, mandatory asset
publication, Model preparation, and render-target allocation. Phase-only updates now
coalesce time checkpoints, reuse admitted assets when presentation intent is unchanged,
and reuse Ozz samplers. Eligible World-only presentation updates sample the admitted
Model resources without full Stage preparation. Retired Stage render targets can be
recycled across frame boundaries under a bounded idle pool; logical lease generations
remain distinct. Other presentation changes retain the ordinary admission path.

Instrumented Electron playback on dev-nt, using software WebGL and disposable copies of
Feature Lab, measured VRM Wasm heap capacity growing from 207 to 429 MiB in about 20
seconds before the changes. Afterward it stayed at 207 MiB for about 45 seconds, with
no additional framebuffer creations during steady playback (239 before). Animated GLB
playback also stayed at 207 MiB with no new framebuffers over about 25 seconds.
Renderer RSS still increased gradually; a forced garbage collection after the GLB
probe reduced JS heap usage from about 211 MB to 157 MB. These short probes do not
establish long-duration memory stability or hardware-rendered frame rate. The existing
Feature Lab stations cover the changed playback path without authored content changes.

## Restart-related Asset Performance stalls

A disposable copy of the real Feature Lab project booted directly into Animated GLB Models
and invoked the same `Game.restart` runtime operation as the Lab's Restart button every eight
seconds. In an instrumented Electron Play tab on dev-nt (software WebGL), hidden Asset Performance
polling requested deltas once a second. Typical restart-related responses were 5–24 MB of JSON;
the Wasm export alone took 71–296 ms. One 23.6 MB delta contained 37 generation upserts and
37 releases. The live asset RAM estimate was only about 11 MB. Repeated logically identical
speculative plans were being retagged on presentation publication, with complete prediction
provenance retained each time. This explains the post-restart freezes and a source of memory
growth distinct from model or texture residency.

The editor now polls only while Asset Performance is visible. The engine and editor bound the
variable-size prediction history as described in the [Asset Profiler Handoff](../editor/preview/ASSET_PROFILER_HANDOFF.md).
The mandatory asset gate reuses a semantically equivalent speculative plan and generation
when the memory policy is unchanged and a previously budget-rejected plan has no new available
Warm residency. Source or package changes invalidate the cached plan, and submission failures
are not cached. Explicit planner replacements retain their existing semantics.

The rebuilt preview eliminated hidden JSON polling and the observed 200–400 ms post-restart
gaps. The initial/actual remount still had a roughly 117–150 ms gap under software WebGL.
This is not a hardware-rendered FPS certification or a proof of indefinite process-memory
stability.

A second independent source of editor-side churn was the live runtime debug snapshot
heartbeat. The Play editor previously called React state setters for every preview message,
including unrequested snapshots and unrelated telemetry, rerendering the entire Play host.
Snapshots now update a small external store subscribed to only by the transport toolbar and
inspector; only explicit snapshot requests create log entries. This was covered by the
existing Play editor UI tests (33 passing) and TypeScript typecheck. In a short Electron
software-renderer idle run, the preview process remained around 360 MiB; the editor UI RSS
still grew, so the overall process-memory leak is **not** considered closed. In particular,
this run did not demonstrate a stable editor RSS plateau over a long session.

Further process accounting separated the Vite development server from Electron's two renderer
processes. After roughly half an hour of repeated source edits and HMR, the Vite+ server
was at 1.8 GiB RSS and its Linux `VmHWM` reported a 10.7 GiB peak. These figures are not
engine model allocations, and the high-water mark alone does not prove a leak. A 90-second
allocation-sampling pass of the editor renderer showed JS heap at about 206 MB before and
174 MB after an explicit V8 collection, with React/JSX allocation churn prominent in the
sample. In that session the preview manager held only one diagnostic, so its separate
unbounded-retention bug was not the cause of the measured growth.

The preview manager nevertheless had a real retention defect: its diagnostic order was
limited to 200 entries, but `diagnosticsById` and per-session diagnostic references were
never evicted. It now bounds all three, and uses a monotonic ID sequence to avoid collisions
once the history reaches capacity. A regression test records 450 distinct diagnostics.

For a definitive long-duration leak comparison, collect RSS by process (Vite+, Electron main,
editor renderer, preview renderer and GPU process) during an idle and restart-heavy run,
ideally also using a packaged renderer without Vite/HMR. Do not equate Vite's `VmHWM` with
live game memory or attribute transient RSS growth to retained objects without a post-GC
comparison.
