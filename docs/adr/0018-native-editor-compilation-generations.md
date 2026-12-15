# Retain native editor compilation generations and prepared artifacts

Status: accepted (2026-12-15; implementation specification: #817; certification: #832).

Extend the editor-managed persistent native downstream validation worker from ADR 0009 to own compilation-oriented working generations, shared native compiler results and immutable leased Prepared Runtime Artifacts. The Node-API addon remains the only interactive ProjectSession and Project-tree SourceAuthority owner; the CLI and editor share native compilation and preparation implementations, not a second TypeScript compiler.

Retain the process boundary from ADR 0006 and ADR 0009 rather than link downstream tooling into Electron or create another daemon/ProjectSession. Native tooling has process-global shader compiler behavior and expensive work needing crash/memory isolation. A one-time initial or exceptional resynchronization transfer is an acceptable trade-off; normal operations must use acknowledged native-generated record/source deltas and generation references, without constructing, serializing or hashing complete Projects merely for synchronization/cache lookup. Opaque native bytes avoid intermediate JavaScript reconstruction; bounded framing must not limit Project size. Do not add shared memory or a new binary format absent evidence.

The worker retains compatible compilation outputs from validation, prepares physical resources on demand and leases immutable generation-pinned artifacts to preview, Test and export consumers. Consumers receive handles or scoped byte delivery, not complete intermediate objects; source proof, saved-cache isolation, cancellation, stale publication rejection and active artifact lifetime remain binding. Explicit work must not be stalled by obsolete speculative work or block interactive edits. Recover downstream failure independently of the ProjectSession.

Existing native execution and export services remain authoritative; engine-dependent operations retain the private engine-worker boundary. All changed contracts replace their current shape atomically **without incrementing any schema or protocol version** or adding compatibility paths, per the development compatibility policy. See #817 for detailed scope, acceptance and performance gates.

## Implementation and certification

The implementation slices #828–#833 are integrated into master. The retained native compilation, preparation, Play, authored Test and clean saved export paths replace the retired TypeScript compiler and duplicate preparation authority. Native behavioral certification and source/build/bundle closure replace the retired differential oracles.

See [#832 certification](../editor/performance/NATIVE_COMPILER_RETIREMENT_832.md) for the measured transport, cache reuse, native regression, WASM and interactive editor evidence, including the dense 50 MB fixture admission-limit rejection, successful representative sparse 50 MB workload, and lack of a matched historical renderer latency distribution. Platform release qualification remains with the existing V3 owners; this acceptance does not claim the independent #805 performance gate.

Under the maintainer-approved scope split in #817, residual internal authoring latency and scaling remediation belongs to #838, following JSON library consolidation (#837). Neither follow-up blocks the completed cutover. The structural synchronization, source-proof, artifact-lifetime and cache-reuse requirements remain in force; the transferred latency requirements are not declared passed or relaxed.
