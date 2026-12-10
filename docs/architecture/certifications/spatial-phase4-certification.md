# Phase 4 spatial presentation certification (#756)

Status: **In progress — not certified.** ADR 0010 remains proposed. This ledger distinguishes implementation checks from clean-revision certification; a passing implementation test is not sufficient to close the milestone.

## Implementation evidence

The initial certification slice was implemented on top of `7d6891d05699dc679d49bc7b7e894de3a4d82ccc` on `refactor/spatial-presentation`. These checks were performed against the working tree, not a clean certification revision.

| Check | Result |
| --- | --- |
| `cmake --fresh --preset linux-debug -DNOVELTEA_BUILD_BENCHMARK_APP=ON` (with the configured vcpkg root) | Passed; stale shared dependency cache fingerprint required regeneration |
| `cmake --build --preset linux-debug --target noveltea-benchmark-runner-tests noveltea-benchmark-app` | Passed |
| `build/linux-debug/apps/benchmark/noveltea-benchmark-runner-tests` | Passed |
| `python3 scripts/test-spatial-2d-baseline.py` | 10 passed |
| `python3 -m py_compile scripts/spatial-reference-fixtures.py` | Passed |
| Native CLI `validate` on Fixture F using the #755 development build | Passed, zero diagnostics |
| Native CLI `test run` using that development build | Blocked: `CLI_NATIVE_RUNTIME_COMPILER_UNBOUND` |

## Reference Fixture F

The authored project is `tests/projects/spatial-reference-f`. The existing reference-fixture harness accepts `--fixture f` for `package`, `readback`, `capture` and `verify`. The first witness checks the Session compass, viewport hit and miss, Room changes and a live Activity win with saved property values. The project also contains an Activity mock and neutral clickability expectations. The primary Activity controller has an explicit cancellation path and a finish-then-fault path; these still require execution witnesses. The contract uses an integer payload, as required by the current scalar Activity outcome schema, rather than a Lua table payload.

Remaining fixture coverage includes dynamic mounts and equal-order restoration, live controller identity and state continuity, ambient failure/dispatch rollback, disposable SFX, modal visible variant, different-cadence Replay and checkpoint parity, exhaustive three-state/provisional spatial verdict witnesses, and rendered runtime-ui verification. No player capture or fixture package has yet been certified.

## Performance gate

Use the matched-host command from #756, including `--workload all --frames 300 --repeats 3 --require-clean --check-phase4-gates --matched-baseline <historical-report-dir>`. The comparator writes `phase4-gates.json`. Both historical #653 workloads require zero depth allocations, at most one color allocation, at most four spatial passes, zero unchanged structure and batch rebuilds, and zero controller work. The independent animated motion workload intentionally rebuilds moving batches and retains its merge-efficiency check; all other Phase 4 counter limits still apply. Median trial p50/p95 tolerances remain +5%/+10%.

Controller counters are cumulative Engine-lifetime diagnostics: host callback dispatch attempts (including a missing-method probe) and successfully admitted transient nodes, including expanded subtrees. They cannot reset when a controller is unmounted or a session is replaced. Zero is therefore evidence of no controller dispatch or admitted transient work, not an estimate based on authored definitions. A missing counter or incomplete diagnostic sample set fails the gate.

Matched timing/counter tables are pending a clean revision run; no measured Phase 4 result is claimed.

## Remaining certification matrix

All six invariance axes (Save/Load, Rollback, Neutral scrub/render, Skip, Replay, Pause clocks) need named passing witnesses at the final clean revision. The integration lanes in #756 remain mandatory: native quick/policy/link-closure, sealed CLI and Fixture F playback/package/readback, 100% Feature Lab, Editor check/test, Web preview, and matched performance. Feature Lab has not been changed or re-run in this slice. Do not mark the ADR or roadmap certified until the ledger contains actual passing evidence.
