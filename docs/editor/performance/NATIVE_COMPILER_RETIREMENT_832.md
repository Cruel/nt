# Native compiler retirement and V2 certification (#832)

This is the in-progress V2 evidence ledger for #817. Production editor
validation, prediction, Play, authored Test and export use the retained native
owner. The remaining TypeScript semantic compiler and artifact preparation
modules are differential test dependencies, not production fallbacks. Do not
remove the differential registrations until their native replacements cover
the relevant behavior and pass.

## Production closure

- Focused controller commands use `composition-input-wire.ts` for the small
  typed input projection; this is not a Project compiler.
- The export dialog reads the authored material collection to present UI
  controls. Its readiness and export results remain native-owned.
- The candidate source-graph test includes main, preload, renderer and the
  native authoring worker. It rejects the old compiler lowering, prediction
  compiler, artifact preparation and legacy platform-export implementations.
- The emitted production provenance guard rejects the same compiler modules
  in bundled chunks. The renderer and Electron builds passed this guard
  across all five production output roots.

## Initial Linux Debug evidence

Base `16858a224`, lawdeep, isolated worktree, standard `linux-debug` preset,
Node 24.16.0 (the workspace requests 24.18.0). The native CLI and
`noveltea-runtime-cache-publish-certify` were rebuilt. Editor typecheck,
80 focused editor tests and all 16 closure guard tests passed. The aggregate
editor build was blocked by pre-existing control-coverage inventory failures
in the Model/Character editors; the renderer and Electron bundles built
independently and passed production closure.

`native_semantic_prediction` passed (112.92 s, Debug), including the focused
#829 evidence for inline icons, prediction groups and Engine3D material
resource/Save Contract behavior. This does not certify #805's independent
performance gate. `native_runtime_physical` was skipped because the pinned
FFmpeg 9.0.1 media tool was unavailable.

The compiler corpus now supports a transitional `--native-only` mode that
compiles independently with reversed input object ordering, preserves ordered
arrays, and exercises the existing native decoder, admission, staged-family,
execution and pinned Save Contract assertions without invoking the TypeScript
compiler. The focused `ordering,missing-entrypoint` cases passed, including
the unconditional speaking/model/physical glTF drift witnesses. The full
native-only corpus also passed 11 complete-wire cases and nine invalid-input
rejections, including Feature Lab runtime execution, prediction hints,
extended locales and source drift (about 183 s elapsed). The original
differential registrations are retained until the migration is complete.

## Outstanding V2 work

Physical deletion of the semantic test implementations and migration of
their remaining tests; native-only artifact/package coverage; optimized
compiler corpus certification; actual editor Play/Test/export integration and
lifecycle/failure witnesses; applicable web/platform runs; and comparative
performance certification against the #828 baseline and #829 budgets. Record
Feature Lab and the three representative text-heavy workload sizes, including
the structural counters, latency, memory and responsiveness measures from
#832. See `NATIVE_SEMANTIC_RETENTION_BUDGET_829.md` for the baseline limitations
and existing budgets. No schema or protocol versions changed in this slice.
