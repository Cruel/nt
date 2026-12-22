# CLI single-frame rendering — accepted delivery plan

Status: revised design accepted, 2026-12-05; Linux delivery and #716 qualification accepted, 2026-12-07 (candidate `2026edfe2`, integrated at `282d48f51`). Remaining hosted CI alignment is maintainer-owned; acceptance does not assert that every hosted platform job passed. Supersedes the original single-binary and editor-cutover gate decisions. [ADR 0006](../../adr/0006-single-executable-cli-rendering.md), [domain glossary](../../../CONTEXT.md), [spatial roadmap](../../archive/plans/SPATIAL_PRESENTATION_ROADMAP.md).

## Scope and ownership

- Finish Phase 2 (#684, #687, #677), then Linux #707 before Phase 3 implementation. Phase 3 design can overlap; #715 editor migration and #717 platform research do not gate #707 or Phase 3.
- Rename existing private runner to `noveltea-engine-worker` in lockstep. Preserve UI Tests/license verification without graphics; existing archive distribution, CLI link prohibition and shaderc/prebuilt/local-package handling. Direct invocation, no broker changes. Build CLI/worker before compiling built-in glsl-330 (Linux/Windows) or metal (macOS) shaders; stage/verify shaders and system resources beside worker.
- Five subjects: Stage (authored camera outputs/order, explicit camera selection), Composition (synthetic Stage, Contract defaults/typed inputs, Canvas2D/World3D, auto framing), Room (canonical initial declared state and ordered Stage mounts, no unrelated Game HUD), raster/video Animation (synthetic single-node Canvas2D Stage, authored canvas/default motion), Layout document/fragment (existing fragment host and restricted initialization). Defer arbitrary Stage bounds framing, Room Property/Location overrides, Layout state overrides, custom display profiles, gameplay checkpoints, stateful controller simulation, multi-frame output, persistent graphics workers, dedicated image cache and single-file distribution.
- `noveltea_project_authoring_session` owns revision-fenced source extraction/semantic graph proof; addon continues linking only it. New host static `noveltea_native_project_compiler` owns existing compiler/codec sources; new host static `noveltea_focused_preview_preparation` consumes compiler and domain/content/runtime contracts for scoped typed preparation and physical staging. JSON conversion at existing host boundaries. No reverse dependency from domain/session/addon to compiler/renderer. Saved revision now; detached exact working revision through native tool service in #715. Reuse canonical lowering, FeatureContractGraph, shader/media/cache infrastructure. Phase 3+ features extend canonical preparation and realization, not duplicate traversal.
- Mandatory closure includes semantic and resource edges, Layout scripts/module/data dependencies, fonts, shaders, animations, Composition children and Room mount/condition/hook dependencies. Unknown/dynamic dependency without a complete bounded admitted closure fails closed. Unrelated attributable errors do not block. Snapshot immutable bytes into private staging; validate logical paths/manifest; re-observe admitted source revisions and graph proof before publication. No writes to authored sources, localization tracking, saves or gameplay state.
- Sample integer milliseconds independent of loading latency; authored loop/clamp semantics for motions. Freeze all visual clocks including Layout/Material across admission and readback ticks. Neutral Reactive Drivers, no marker/signal dispatch, no gameplay entrypoint, Room Lifecycle, Scene progression or StageController. Include authored integral Layout surfaces/overlays; no unrelated HUD/editor overlay.
- Reuse RenderHost surface/readback and ScreenshotService/libpng memory PNG completion, explicit terminal status. Linux pinned bgfx OpenGL surfaceless EGL, Windows WGL with bgfx-owned hidden dummy HWND, or macOS Metal with null native window; zero swapchain extent, no SDL video window/audio/Xvfb/browser. Collect Release device identity, reject explicit backend mismatch/unknown. Linux permits one software retry on auto hardware init failure or pre-response graphics abort; Windows uses only the explicitly admitted worker-local software driver or the installed system driver, without a retry; macOS uses only its admitted GPU-family-capable Metal device; same overall deadline.
- Pure Conditions/Room compose use existing restricted query/draft-only capabilities. Authored Layout initialization (dedicated Lua, embedded RML scripts, load/init events) may execute once in isolated UI environment with read-only admitted queries and local document/model changes. No gameplay command/cursor/save/file/network authority, interaction simulation or frame callbacks. Static-only capability profile: expression-query mask, zero command mask, no yields; existing sandbox, no wall clock/random/nondeterministic access. Cumulative 1,000,000 Lua instructions across admitted hooks/init (count hook every 1,000 instructions, including RmlUi callbacks and threads; no coroutine/debug bypass; terminal exhaustion latch), plus parent deadline. Unsupported capability or budget failure fails closed. Diagnostic indicates initialization-only semantics. Preserve normal player/editor/UI Test profiles.

## Public CLI contract

```
noveltea render status [--backend auto|hardware|software] [--timeout-ms N] [--json]
noveltea [--project PATH] [--json] [--no-daemon] render SUBJECT ID --output PATH [OPTIONS]
```

Existing global option placement; status rejects --project, ID, output and subject flags. --no-daemon accepted as no-op. Unknown/duplicate flags, missing values or invalid combinations => usage. Image render requires saved Project Workspace. Relative paths from caller cwd; exact record IDs including slash. No implicit output/stdin/inline JSON. Common image flags: --backend (auto default), --time-ms (decimal 0..86400000, default 0), --width/--height (decimal 1..8192), --locale (declared locale, default Project locale), --timeout-ms (1..600000, default 120000), --output (required .png).

| Subject | Additional flags |
|---|---|
| stage | --camera authored camera node path, unique output; retain selected viewport, omit other outputs |
| composition | --space canvas-2d (default) or world-3d; --inputs path to UTF-8 JSON object mapping declared Contract input names to typed values (max 16 MiB; reject duplicate/unknown/type errors) |
| room | none |
| animation | --motion authored motion ID (default authored motion) |
| layout | none |

Default size Project reference resolution (Animation authored canvas). One dimension preserves aspect, nearest integer at least 1; both are Fit bounds, not letterbox/stretch. Validate actual output against 8192 per axis and 16,777,216 pixels. Output parent exists; reject symlink components/destination, nonregular target, directory, source/input aliases and tracked authored resource/cache targets. Open parent without following symlinks; exclusive same-directory temp, validate complete PNG/digest; recheck source/target identities; atomic rename only on success. Preserve prior output on failure; no user destination passed to worker.

The capture limit applies to the resolved PNG extent, not the authored reference
extent (up to 10,000 per axis). An explicit smaller bound can render a larger
authored reference. Source and destination checks are optimistic fences, not
filesystem transactions: exclude concurrent writers to the admitted sources,
output file and its parent during final reproof/publication. Existing-file
replacement is atomic but cannot conditionally compare the incumbent inode at
the rename itself; detectable changes before the final checks fail closed.
An absent destination uses atomic no-replace publication. A transient source
change restored before reproof cannot change the pinned worker pixels.

The overall deadline supervises preparation, capture, final source/input reproof
and PNG staging/flush. Remaining parent-side filesystem calls (including
discovery, input opening, publication and cleanup) are checked at boundaries.
An operating-system call stalled in uninterruptible I/O cannot be guaranteed to
return by the deadline. Cancellation observed before the publication commit
point prevents publication; an already completed rename is not rolled back.

### JSON and exit codes

Existing envelope `success: boolean, exitCode: integer, diagnostics: array` (existing diagnostic schema), one compact JSON object plus LF on stdout, empty stderr under --json. Status adds `renderStatus` with required `available: boolean, requestedBackend: string, backend: "opengl"|"metal"|null, acceleration: "hardware"|"software"|"unknown"|null, vendor: string|null, device: string|null, version: string|null`. Available only after successful offscreen init/readback satisfying backend choice. Missing worker/resources/graphics or unsupported platform => unavailable/code 6. Image success adds `render` with `subject: string, id: string, sourceRevision: string (sha256:hex), output: string (absolute path), width: integer, height: integer, timeMs: integer, locale: string, requestedBackend: string, backend: "opengl"|"metal", acceleration: "hardware"|"software"|"unknown", vendor: string, device: string, version: string`. Image failure omits render. Human status prints availability/renderer; render success prints path/dimensions.

| Exit | Meaning |
|---|---|
| 0 | available status or published PNG |
| 2 | usage |
| 3 | workspace/discovery |
| 4 | record, inputs, closure, asset/semantic admission, Lua capability/budget failure |
| 5 | source drift or destination publication failure |
| 6 | unavailable/unsupported graphics, missing worker/system asset, preparation tool failure (including FFmpeg cache miss), crash/timeout |
| 70 | internal invariant or malformed/mismatched worker response |
| 130 | SIGINT |

### Private worker contract

`noveltea-engine-worker --render REQUEST_JSON RESPONSE_JSON`; private owner-only directory created atomically. Redirect both streams to bounded log; no stdin. Existing UI/license operations retain their two-path invocation and cannot dispatch render requests. Render reads are bounded before JSON decoding; duplicate keys are rejected at every nesting level. Render requests: `schema: "noveltea.engine-render-request", version: 1, operation: "render-status"|"render-frame", requestId: string, backend: "auto"|"hardware"|"software", timeoutMs: integer`; frame additionally `sourceRevision, subject, id, locale, timeMs, width, height, document` (FocusedEditorDocumentRequest wire fields), `resourceRoot` (absolute private pinned directory, manifest in document). Resolved dimensions before spawn. FocusedEditorDocumentLimits (16 MiB request, 128 MiB per resource, 512 MiB total). Response: `schema: "noveltea.engine-render-response", version: 1, requestId, ok: boolean, exitCode: integer, diagnostics: array, renderer: {backend, acceleration, vendor, device, version}` (nullable on failure); frame success additionally `sourceRevision, width, height, timeMs, pngSha256`; fixed private `frame.png`. Status no published PNG. Worker exit 0 on ok, 1 reported failure, 2 malformed transport; validate schema/identity/process status together. Parent deadline spans preparation, attempts, publication subject to filesystem limitations; SIGINT/timeout kill/reap process group including media children; cleanup private staging. On Linux, auto retries once only for init failure/pre-response graphics abort, not semantic failure. Windows never switches drivers within a request; macOS has no admitted software fallback. Preserve original diagnostic as fallback warning. Force software through per-worker environment; explicit hardware rejects software/unknown, explicit software rejects hardware/unknown. Noop never accepted. Unsupported platforms keep UI/license paths, render status unavailable.

## Delivery and qualification

The [Linux qualification ledger](../../architecture/certifications/cli-focused-rendering.md)
records #716 reproduction commands and criteria; historical execution evidence
and maintainer acceptance are in [#716](https://github.com/Cruel/nt/issues/716).
The Linux gate is accepted and no longer blocks Phase 3.

Three Linux slices (#708 Stage tracer bullet, #712 remaining subjects, #716 hardening) with green internal checkpoints; #715 independent editor cutover after Linux acceptance. See issue file boundaries and test gates. Retain Phase 1/2 certification evidence and CLI link prohibition. Mandatory clean Linux source/prebuilt/local-cache build, relocated archive, CPU-only no display/no GPU/no Xvfb, ordinary CLI and shader/texture compilation in graphics-library-absent root, fixture pixel checks and repeated fixed-time capture, cancellation/crash/atomicity/drift/FFmpeg failure, existing UI/License/CLI regressions, policy/inventory/Agent Kit/protocol gates. Compare matched-host medians and p95 (30 warm trials, <=10% regression or <=1ms absolute, whichever larger) for ordinary CLI and existing editor workloads; document comparison regions/tolerances before certification; CPU determinism exact decoded pixels. Hardware success conditional on runner, explicit hardware rejection mandatory.

### Platform portability follow-ups

The selected design from #717 is delivered independently of Phase 3: shared
portable parent/worker transport and atomic publication (#737), Windows
OpenGL/WGL with glsl-330 shaders (#738), then macOS headless Metal with metal
shaders (#739). Preserve the existing public executable, private worker,
archive, shared preparation/realization, deadlines and publication contract.
Windows permits a bgfx-owned hidden HWND, not a visible SDL video window;
software requires an explicitly admitted compatible worker-local driver.
Do not bundle Mesa or promise service/session-0 support. macOS has no
supported software fallback; software requests fail closed. Report actual
device and acceleration evidence, never infer hardware from a PCI ID or
platform. The Metal worker reports the name and supported GPU family of its
bgfx-owned device; hardware requires Mac2, Apple7, or Metal3 capability.
This includes GPU-capable paravirtual devices, not a claim of physical GPU
ownership. The public and private response schemas accept only the same-build
native backend and require its version evidence. Native qualification is
pending until the respective platform's exact candidate gates pass.

The #737 transport is private to the native CLI: preparation and source
reproof re-execute the same CLI with a disposable control document, without
giving either subprocess the final destination. POSIX uses a dedicated process
group (and Linux additionally reaps adopted descendants); Windows assigns a
suspended process to a kill-on-close Job Object before resuming it. Media
children must remain inside this containment boundary; deliberately detached
POSIX processes are not covered. The parent alone stages, checks and publishes
the PNG. Extended Qualification repeats the graphics-free native transport
witness on Linux, Windows GNU and macOS arm64; backend-level artifact witnesses
remain part of the respective platform delivery slices.

Required Build coverage uses the existing artifact-consuming jobs and only
minimal real-PNG smoke tests, once per platform candidate; reuse existing
Windows Mesa provisioning and existing macOS CLI certification. No extra
normal Build job, compilation or dependency bootstrap for rendering tests.
Target 15–30 seconds incremental per platform and measure the critical path.
Comprehensive native rendering, stress and performance qualification uses
exact authenticated Build artifacts in Extended Qualification. Preserve
accepted Linux gates. Record native feasibility and execution evidence in
the implementation tickets and CI artifacts, not new tracked research reports.
