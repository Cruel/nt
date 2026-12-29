# Keep CLI authoring graphics-independent and reuse the private engine worker

Status: accepted (revised design; implementation pending, 2026-12-05).

Keep `noveltea` as the sole public CLI and retain its existing graphics-free link closure. Rename the distributed `noveltea-ui-test-runner` to `noveltea-engine-worker`, retaining headless UI Test and license verification operations and adding disposable focused rendering. Only render operations initialize graphics. Ship the existing archive-based tool closure (CLI, worker, system resources, private FFmpeg), adding verified built-in shader assets. No legacy executable alias, embedded/extracted executable or new third-party dependency. ADR 0003 remains in force.

Invoke the worker directly from the CLI using existing request/response file transport, not the authoring daemon. The parent owns deadlines, failure classification and atomic PNG publication. Keep semantic/compiler/shader/media preparation in graphics-free host tooling; the worker realizes admitted typed presentation and pinned resources through existing engine authority. Electron retains native working-session authority and eventually consumes the same preparation through a detached working snapshot. The addon does not link the compiler or engine.

The same private worker also handles Continuous Capture (`noveltea capture`): it prepares once, keeps one focused preview alive and steps a controlled clock. The CLI stays graphics-free and alone publishes the result.

## Rationale

The single-binary Linux prototype established pinned bgfx software EGL rendering without a display and graphics failure containment, but required experimental isolation of 33 overlapping shaderc/runtime symbols. Combining executables complicates prebuilt shaderc/local package closures, compiler policy and duplicate engine linkage without eliminating the existing system-resource and FFmpeg archive. Reusing the shipped worker avoids those costs. A two-stage shader bootstrap remains necessary: build host tools first, compile and verify built-in shaders using the built CLI, then stage the complete distribution.

Linux CPU-only displayless rendering is mandatory, with hardware preference in auto mode and explicit software support. Windows/macOS rendering is discovery and later certification. Editor native preparation migration is independent of Linux acceptance and the Phase 3 gate. See [CLI rendering plan](../archive/plans/CLI_RENDERING_PLAN.md).
