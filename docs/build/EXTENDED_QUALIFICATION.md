# Extended Qualification (CI integration branch)

The independent `Extended Qualification` GitHub Actions workflow runs nightly
and by manual dispatch from `master`. It is **not** a PR gate. Its workload
is deliberately separate from the required `Build`: sanitizers and parser
fuzz smoke, repeated Windows daemon/source-cache and native worker lifetime
checks, cooperative Linux/Android builds, Chromium/Firefox benchmark smoke,
Android API 24/35 emulator export/update smoke, and native CLI performance
diagnostics. Required production-target compilation, public/native CLI
correctness, ordinary CTest, Feature Lab, and package/export correctness remain
in `Build`.

## Local sanitizer checks

Use `linux-sanitize` for parser, filesystem, callback, and ownership changes. Build and run only
the affected cases. For example, the rich text parser smoke runs as follows.

```sh
cmake --preset linux-sanitize
cmake --build --preset linux-sanitize --target noveltea_fuzz_rich_text
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build/linux-sanitize --output-on-failure --no-tests=error \
  -R '^noveltea_fuzz_rich_text_smoke$'
```

The [Extended workflow](../../.github/workflows/extended-qualification.yml) owns the complete
target list and selectors, including the `asan-smoke` and `fuzz-smoke` labels. It runs GPU smoke
separately with leak reporting disabled because Mesa/EGL can retain driver allocations at exit.
Keep leak detection enabled for parser and authoring tests.

For host/backend lifetime changes, also check the devtools stub using `linux-sanitize`, which
disables devtools. Build `noveltea_host_tests`, `noveltea_ui_tests`, `noveltea_ui_backend_tests`,
and `public-header-probes`. Run the affected cases under Xvfb with the same sanitizer options.

For sustained fuzzing, use a separate Clang build with `NOVELTEA_BUILD_FUZZERS=ON` and
`NOVELTEA_USE_LIBFUZZER=ON`. Run the affected `noveltea_fuzz_*` executable with a corpus directory.

## Selecting a revision

A manual dispatch accepts an exact lowercase 40-character `sha`; if omitted,
it uses `master`'s triggering SHA. The authorization job verifies that the
commit exists and is an ancestor of the trusted master branch, then identifies
a successfully completed **master-push Build** workflow run for that SHA.
It rechecks the candidate Build run's repository, branch, event, path, status,
conclusion and source commit via the authenticated GitHub API. A PR, integration
branch, or merely manually dispatched Build cannot authorize Extended.

All Extended jobs check out the selected SHA. Android emulator smoke downloads
the two exported APK fixtures from the selected trusted Build run; native CLI
performance reuses its exact candidate artifact and verifies the candidate's
production-promotion trust contract. Windows daemon and CLI stress uses the
same MSVC test-build artifact as Build's native certification jobs. Source
authorization resolves its exact artifact ID from the successful Build
producer job's attempt (which may precede the latest rerun attempt) and
requires the successful Windows C++ policy aggregate. The four independent
Windows stress lanes authenticate the selected checkout, producer run and
attempt, archive digest and CTest registrations before executing any test.
The transport verifier comes from the immutable Extended workflow revision,
so a manual dispatch may select an older compatible Build artifact without
changing the source checkout or test inputs.
Core reruns lightweight, transactions, platform, repair, shader, launch and
ten broker-proof checks; incremental and portable each run once plus three
stress repetitions; interop retains its separate addon build and handoff.
The policy audit is inherited from the same authorized Build, not recompiled.
The matrix succeeds only when every lane succeeds. No expired or missing
artifact can silently trigger recompilation; rerun all Build jobs to regenerate the
seven-day artifact when necessary. The separate worker-lifetime lane retains
its independent authoring-host build. Other compatibility jobs reuse their
existing source-owned tests and pinned tools at that SHA.

## Qualification evidence

The workflow's final job uses `if: always()` and refuses to seal a receipt if
**any** required job failed, was skipped, was cancelled, or was omitted. A source
authorization failure also prevents certification. It then writes the
`noveltea-extended-qualification` artifact containing a current-contract
`receipt.json`. That receipt records the qualified source SHA (which may
differ from the workflow-definition SHA), workflow run ID/attempt, event,
repository/ref/path, trusted Build run ID, source-owned contract SHA-256, and
the complete successful job set. Its contract and verifier live at
`scripts/ci/extended-qualification-contract.json` and
`scripts/ci/extended-qualification.mjs`.

**The receipt alone is not release authority.** Before relying on it, Release
must download it from the exact Actions run, call
`verifyTrustedQualificationRun(receipt, authenticatedRun, sourceSha)` and
independently establish that the enclosing run is a completed success, with
matching repository, workflow path, source selection, workflow SHA, run ID and
attempt. It must also establish the corresponding trusted Build run and its
candidate artifacts; #645 integrates those checks and the missing-evidence
dispatch/retry policy. If any selected-SHA evidence is missing or invalid,
publication fails closed.

## Cache budget and completion boundary

Coverage retains a 2048M instrumented compiler-object cache in seven-day
workflow artifacts outside the shared Actions cache quota. Extended likewise
uses bounded compiler snapshots outside that quota: 2048M sanitizer, 1024M
Linux cooperative, 896M Android cooperative and 256M Web benchmark. Shared
compiled dependencies and compiler caches remain **read-only**. Each distinct
compiler/configuration scope restores only exact-ID, SHA-256-verified snapshots
from a successful canonical master schedule/dispatch run. Only successful
lanes qualifying the workflow's exact master HEAD may publish, never previews
or older selected SHAs. Missing/unusable snapshots fall back to a read-only
compatible cache or cold compilation; upload failure is nonfatal. Snapshots
expire after seven days, and maintenance retains the latest two successful
snapshots per scope when a new trusted producer completes. They are acceleration
inputs, not qualification receipts, and no test is skipped on a hit. Downloaded vcpkg source/SDK
checkouts are pinned and bootstrapped but are not cached. The shared vcpkg bootstrap
continues to pin its source regardless of a cache hit. Run
`node scripts/ci/cache-budget.mjs allocation` for the current occupancy,
zero incremental shared Coverage allocation, 128 MiB safety reserve and
remaining capacity before the 10 GiB limit. The snapshot recorded on 2026-11-20 was 9.37 GiB; it predated
the higher instrumented allowance and is not an allocation estimate for the
new policy. On 2026-11-22, six obsolete branch-specific cache entries were
reclaimed, lowering observed repository occupancy from 10.03 to 6.43 GiB.
The next exact-SHA hosted campaign must verify that new Windows GNU/MSVC
compiler-object and compiled-vcpkg cache generations fit after population.
This is a **local capacity model**, not a claim that the complete canonical
Build matrix will remain resident: #646 measures
actual hosted cache residency, workflow success, warm/cold timings and
cross-platform reliability through post-cutover acceptance.

Local validation: `node --test tests/ci/extended_qualification_tests.mjs
tests/ci/cache_budget_tests.mjs`. The full integrated hosted nonpublishing
campaign is intentionally deferred to #646; this branch must not be merged
or used to publish in isolation. Feature Lab is not changed by these CI
workflow contracts (the existing authored Lab suite remains covered).
