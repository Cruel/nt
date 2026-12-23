# Native CLI validation performance investigation

## #837: native JSON consolidation (in progress)

See [JSONCONS_CONSOLIDATION_837.md](../../editor/performance/JSONCONS_CONSOLIDATION_837.md)
for the migration's interim verification, compatibility notes, and preserved
baseline. Matched post-migration release measurements are still outstanding.

## #835: focused CLI render admission, contracts, and source reproof (December 15, 2026)

Issue #835 established matched Debug and Release focused-render baselines on
Feature Lab, added an authoritative in-process closure-boundary reproof fence
(with full supervised fallback on ambient/directory changes), stripped the
unused `"schemas"` payload from `embedded_contracts.hpp` with lazy per-node
`jsoncons::jsonschema` compilation and index-based validation in
`contracts.cpp`, enabled cold read-only clean-cache hydration and lazy
serialization in `semantic_graph.cpp`, replaced hot `std::regex` checks in
`yaml_codec.cpp` and `room_session.cpp`, avoided duplicate font/resource
staging copies/hashes in `prepare_focused_stage()`, and added a disposable,
exact-source-and-fence-verified focused-admission cache under
`.noveltea/cache/focused-render/`. On Feature Lab `alpha-occupancy-loop`
(`--backend software`), Release wall time dropped from `3,754 ms` to `2,241 ms`
cold (`1,465 ms` warm repeat, with `llvmpipe` graphics worker at `~1,427 ms` /
`~94%` of total), Debug wall time dropped from `25.5 s` to `9.0 s` cold
(`2.66 s` warm repeat), and `native_cli_focused_feature_lab` dropped from
`249.03 s` to `83.58 s` (`native_cli_focused_render`: `223.91 s` → `129.36 s`).
See [FOCUSED_RENDER_OPTIMIZATION_835.md](FOCUSED_RENDER_OPTIMIZATION_835.md)
for full matched Release and Debug measurements and remaining bottlenecks.

## #834: compact dependency-keyed caches and cold admission (December 14, 2026)

Issue #834 replaced serialized JSON font cache keys and persisted
`stages.projection.fontCoverageInputs` with compact XXH3-128 digests
(`font-coverage:xxh3-128:`, `typography-shape:xxh3-128:`, and
`stages.projection.fontCoverageKeys`), added single-pass header/stage scanning
for `native-clean-current.json`, enabled read-only cold Stage 1 hydration and
equivalent scoped Save reuse in `ProjectSession`, and added bounded parallel
cold shader compilation subprocesses on Linux. Feature Lab's
`native-clean-current.json` dropped from 23.55 MB to 5.05 MB. See
[NATIVE_VALIDATION_COMPACTION_834.md](../../editor/performance/NATIVE_VALIDATION_COMPACTION_834.md)
for matched Debug and Release before/after measurements and V1 verification
boundaries. Historical #576–#600 measurements below are preserved unchanged.

## #576 final review: corrupted-cache certification and source-revision types (November 2, 2026)

The native source-revision contract is XXH3-128 (32 lowercase hex digits).
The active editor's typed Project Workspace snapshot, file revisions, localization
coverage dependency generation, and save preconditions use that identity.
SHA-256 remains the separate cryptographic identity for Asset bytes and package
integrity, and for non-authoritative filesystem digest helpers.

A corrupted-cache recovery check must not assume that daemon stop also means
a departing owner has finished its best-effort shutdown publication. The
public #594 certification now acquires the Project's existing stable native
cache-writer OS lock before truncating the ledger. A direct no-daemon validation
while that lock is held must rebuild every record and leave the corrupt cache
untouched, proving it did not borrow a repaired snapshot. The independent
daemon recovery then tests diagnostic parity; an idle writer may publish a
complete current contributor bundle before the foreground request, so zero
foreground rechecks alone are not evidence of corrupted cache admission.
The daemon path checks current Room source bytes and complete contributor
inventory if that occurs. The opt-in public work profile now exposes
`residentWarm`: the certification requires zero physical proof work from a
retained healthy resident, while a cold readmission must match fresh diagnostics
and establish zero-work reuse on the next request. No new cache authority,
debounce path, or elapsed-time threshold was introduced.

## #594: post-#596–#600 native test repairs and complete-Project input reuse (November 2, 2026)

On current HEAD after `5a797427`, the native dependency graph records Room-exit
targets at `@identity` scope, and restored binary Assets require affected
semantic-contribution rechecks and exact diagnostic parity, **not** reparsing
unchanged YAML. The Debug `native_authoring_dependency_mutation_graph` and
`native_authoring_project_validation` tests both pass. The Release public
dependency-mutation suite passes **793 assertions with zero failures**.

For a valid saved Lua/RML/RCSS edit, source reindexing can recheck a Layout
contribution without changing any normalized YAML Project input. The CLI
resident now retains that already assembled complete-Project JSON until a
record change, global/localization invalidation, source membership change or
session readmission retires it. A changed physical source **still** receives
an independently watcher-fenced portable containment/readability check; this
does not reuse stale portable results, bypass the final generation fence or
affect clean cold-session admission. The public
`native_cli_portable_validation_cache` regression verifies one-source portable
rechecks, no complete-Project preparation/serialization, and exact direct CLI
diagnostic parity for Lua, RML and RCSS edits.

Matched manual Release measurements on the Debian Ryzen 7 5700G host used a
disposable Feature Lab copy and 35 alternating saved edits per file type,
single persistent daemon, and independent full diagnostics equality. See the
tracked [paired summary](cli-performance-baselines/validation-2026-11-02-594-project-input-reuse.json)
and local full sample reports in `build/reports/validation-594-current-598-599-600.json`,
`validation-594-project-input-reuse.json` and
`validation-594-unprofiled-current.json`. With profiling enabled, median
end-to-end subprocess response times (milliseconds) changed as follows:

| Source edit | Before retained Project input | After | Physical reads / hashes (after) |
| --- | ---: | ---: | ---: |
| Lua | 49.67 | **23.06** | 1 / 6 |
| RML | 50.00 | **23.41** | 1 / 6 |
| RCSS | 49.78 | **23.30** | 1 / 6 |

All 105 post-change requests showed zero complete-Project preparations and
serialization, zero global-stage executions and one incremental portable
source recheck. An independent **unprofiled** run measured medians of **23.09
ms Lua**, **23.18 ms RML** and **23.13 ms RCSS**, without exact-result cache
hits because each request immediately followed an edit. The provisional
20 ms changed-file target is therefore **close but not attained** on this
host. Separately, #600's background quiet-window publication allows the next
unchanged CLI request to use its exact-result cache; that is a different
scenario from immediate saved-edit validation. Windows/macOS watcher and
source-authority qualification is still outstanding.

## #595: dependency mutation work-contract certification (November 2, 2026)

The new `native_cli_dependency_mutation_certification` CTest exercises the
**running public daemon**, not only `ProjectSession`: Room add/delete/
restore/rename/duplicate, missing and restored exit targets, shared consumers,
dependency chains, cycles and simultaneous edits on 2/101/501-Room Projects;
Feature Lab Lua/RML/RCSS/shader edits and repairs, binary Asset mutation,
and Project/trait/localization/Material edits. It compares complete ordered
public diagnostics (including severity and source location) against a
separate cache-free `--no-daemon` Project copy on each step.

Profiling now also reports `recheckedRecordOwners`,
`recheckedContributionOwners`, `invalidatedOwners`, and
`coldValidationFallback`. The cold invalid-admission fallback explicitly
reports its status and reason, rather than reporting zero record work as
evidence of incrementality. The suite asserts affected identities, resident
session admissions, source reads/YAML parses and stage execution counts;
clock timings are **not** CI assertions.

`native_authoring_dependency_mutation_graph` additionally tests Room-exit
identity edges with shared consumers and a cycle. Existing
`native_cli_shader_validation_cache` independently covers recursive shader
includes, negative-cache repair, compiler output integrity and Material input
changes; existing source/watcher and clean-cache tests retain authority and
recovery coverage. Feature Lab remains an unmodified input fixture: all
mutation tests work on disposable copies.

To run in a test-enabled build:

```sh
ctest --test-dir build/linux-debug --output-on-failure \
  -R '^(native_authoring_(typed_reference_invalidation|dependency_mutation_graph)|native_cli_dependency_mutation_certification)$'
```

The new tests are intentionally a **red incremental-work contract** against
the current implementation. They must not be weakened to pass while broad
fallbacks remain: #596 repairs resident record membership changes; #597
narrows spatial stages; #598 limits text-source invalidation; #599 reduces
duplicate physical proofs. #594 should use these tests as sign-off blockers
alongside independent diagnostic parity and cross-platform certification.

## Scope and status

Active optimization follow-up for daemon-backed `noveltea validate`. The first implementation
slice removes fresh Project admission from validation's final source-generation proof; the second
reuses the clean-validation snapshot during compiler-input preparation and eliminates redundant
large response-buffer initialization. See [Slice 1](#slice-1-retained-validation-freshness-proof)
and [Slice 2](#slice-2-reuse-validated-preparation-and-client-resources). The original investigation below
records baseline evidence from `4e0dcdfc`, not performance guarantees. See
[CLI contracts](../../editor/CLI.md) before changing validation or source-authority behavior.

The problem is **repeated whole-Project work around an incremental validator**, not an
unoptimized compiler build or failure to retain the primary validation session.

### Warm Room presentation edit: strict physical-work contract (November 1, 2026)

The public Release CLI's healthy resident watcher path now retains exact
binary Asset proofs by watched physical revision and uses the same pinned
evidence for the final generation fence. Linux watches physical Asset inodes
as well as parent directories so writes through hard links revoke the proof;
unreliable coverage falls back to full-byte verification. macOS retains the
conservative exact-byte path until an equally strong inode-link fence is
certified. The whole resident contributor bundle and stage ledger are built
only at the elected quiet-window publication, not on each saved edit. The
resident owner reuses independently certified font results without entering
the coverage wrapper when Project font sources and system-font inode/parent
evidence remain unchanged. Other platforms retain their conservative fallback.

The real `incremental_validation_certification.py` now enforces, on Linux,
**one changed Room file read, one YAML parse, one Record/contribution
recheck, zero binary Asset proof reads, zero font/shader proof reads, zero
unrelated stages, zero foreground Project/ledger assembly, and zero directory
enumerations**, comparing full diagnostics with fresh direct CLI validation
on Feature Lab and 1/101/501 Room fixtures. Changed external inputs, lost
watchers, corrupted ledgers and source races continue to require conservative
reconciliation. These are work bounds, not stopwatch assertions.

The first live Release Feature Lab measurement after removing eager resident
bundle construction reported **1 file read (554 bytes), 1 YAML parse,
0 binary Asset proof reads, 0 font wrapper invocations, and ~1.7 ms within
the native semantic validation stage**. The public CLI call was still about
69 ms before compacting its redundant intermediate Message/Material response
fields.

The independent matched post-change Release CLI/addon benchmark is recorded
at `build/reports/validation-2026-11-01-incremental-work-contract.json`
(the disposable 83-sample harness, same Debian Ryzen 7 5700G host and
Feature Lab/1/101/501 Room fixtures). Warm saved-label medians are
**34.13 / 10.84 / 16.73 / 51.62 ms**, versus the immediate pre-change
**108.42 / 9.60 / 20.15 / 64.80 ms**. Feature Lab's three sampled warm
edits each read exactly **one YAML file**, parsed it once, checked one
record/contribution, performed zero binary Asset/font/shader proofs, and
spent zero time in the cached font wrapper or Project/ledger rebuild.
The read byte count differs with the edited fixture's YAML size (1,848
bytes for the benchmark's Feature Lab edit). The warm unchanged broker
shortcut remains a separate unprofiled behavior; this profiler bypasses it.

The hard physical-work budget is now achieved on Linux, but **the 20 ms
saved-edit latency goal is not yet met** for Feature Lab or the 501-Room
fixture. Current cost is dominated by retained in-memory Project traversal,
complete diagnostic/CLI response assembly and host dispatch rather than
unrelated disk I/O. Do not interpret one semantic contribution as constant
end-to-end CPU time, or close #576 on the strength of the work counts alone.
Windows/macOS watchers and respective conservative fallbacks still require
native platform certification.

### #576: public validation result and owner/broker IPC (November 1, 2026)

Low-level `perf` call-stack sampling and `strace` of 120 warm Room-label
edits showed that the remaining hot functions were dominated by JSON
serialization/deserialization, allocation, and memory movement across the
owner, broker, and short-lived CLI. The synthetic 501-Room fixture returns
**501 complete diagnostics**, approximately 104 KB of public JSON per edit.
That complete public diagnostic contract is retained.

The optimized public path now:

- Constructs only CLI diagnostics when the caller opts into the compact
  validation response (editor diagnostics remain available to editor callers)
  and moves the owned CLI array into the final result instead of deep-copying.
- Serializes the resident response only once, patching the observed
  serialization duration into its numerical profiling field without a second
  full JSON `dump()`.
- Wraps an already serialized worker result in the broker's response frame
  without rebuilding its JSON tree. Untrusted worker result syntax is still
  checked before forwarding; malformed results become JSON null as before.
- Performs the independent, watcher-fenced final source-generation proof
  within the resident validation call, after downstream validation and
  publication preparation, instead of requiring a separate CLI IPC exchange.
  The standalone proof action remains for other clients.
- Sends owner-only observations a SHA-256 identity of the *complete*
  length-delimited Project manifest. The broker still owns the full manifest
  and its exact source authority, but the owner no longer receives/parses
  its 70 KB serialized entry array twice per changed request. Other public
  observation responses retain their original shape.

The independent matched Release CLI/Node-API harness recorded results under
`build/reports/validation-transport-final.json` (the prior evidence is
`build/reports/validation-2026-11-01-incremental-work-contract.json`):

| Fixture | Pre-IPC saved Room-label | Optimized saved Room-label |
|---|---:|---:|
| Feature Lab | 34.13 ms | **26.61 ms** |
| 1 Room | 10.84 ms | **8.42 ms** |
| 101 Rooms | 16.73 ms | **14.85 ms** |
| 501 Rooms | 51.62 ms | **38.51 ms** |

All **67 comparable public diagnostic fingerprints match** across the two
83-sample runs. Each changed Room still incurs exactly one source read,
one YAML parse, one contribution, zero unrelated byte proofs and zero
directory enumerations. These are sampled timings, not CI thresholds.
The complete public diagnostic output and some remaining IPC cost still
scale with diagnostic count, so the 20 ms objective is **not yet met** for
Feature Lab or 501 Rooms. Platform-specific watcher certification remains
outstanding.

### #576 final review follow-up (November 2, 2026)

The native clean-cache correctness regression was an obsolete test expectation:
the test restores the Asset's *original exact bytes* before changing one Room,
so the imported ledger should recheck one Room, not the restored Asset record.
The test now verifies that restoration explicitly; it retains the separate
same-size/restored-mtime Asset corruption rejection test. The Release public
incremental certification also repeats the formerly intermittent 101-Room
malformed-ledger restart three times, asserting a complete semantic rebuild,
ordered diagnostic parity with an independent cache-free CLI, and verified
daemon termination before each overwrite. This is stronger regression coverage,
not proof of a specific root cause for the historical intermittent failure.

The Build native-authoring host matrix now runs typed-reference, watcher-race,
cache alias, offline recovery and cross-process writer checks on Linux, Windows
and macOS. Public incremental, shader and portable stage certification is now
required by the Linux/Windows Build CLI jobs and the macOS Release CLI job.
The Windows Build and macOS Release jobs also build the real Node-API editor
addon and exercise CLI/editor writer handoff in separate processes, including
both opening orders and graceful shutdown.
Those host-specific CI additions are **pending hosted execution**; Linux tests
cannot establish NTFS USN or macOS FSEvents coverage and fallback correctness.

A fresh matched Release CLI **and** Release Node-API addon 83-sample profile
on the original Debian Ryzen 7 5700G host is at
`build/reports/validation-2026-11-02-576-final-fix.json`. The original #577
reference and its fixtures/profiling protocol are unchanged. Relative to that
reference, median warm saved Room-label latencies (ms) were:

| Fixture | #577 baseline | Post-#576 review |
| --- | ---: | ---: |
| Feature Lab | 323.31 | 23.81 |
| 1 Room | 13.17 | 5.84 |
| 101 Rooms | 45.22 | 11.32 |
| 501 Rooms | 167.99 | 36.85 |

Feature Lab cached-cold restart was **2,930.01 → 497.04 ms**, and unsaved
in-memory validation was **94.38 → 1.62 ms**. The measured warm-saved figures
include validation instrumentation and complete public output; the ordinary
broker's unchanged exact-result shortcut is intentionally bypassed by this
harness. Feature Lab still misses the provisional 20 ms warm-saved objective
slightly, and a 501-Room fixture still returns 501 complete diagnostics. The
sub-500 ms cached-cold target is now met on this reference run, with limited
margin. These remain engineering measures rather than elapsed-time CI gates.

### Unchanged exact-hit result path (November 2, 2026)

The normal CLI's unchanged-result fast path is distinct from engineering
profiles that deliberately bypass the broker's exact-result cache. Before
the following optimization, 60 unprofiled Release samples returned at
median **7.11 ms** for Feature Lab (2 diagnostics, ~712 bytes) and **14.55
ms** for 501 synthetic Rooms (501 diagnostics, ~104 KB). Making the latter
501 Rooms warning-free reduced the median to **6.57 ms**, confirming that
unchanged-result scaling mainly follows diagnostic output size, not
revalidation of unchanged Rooms.

The CLI now submits the invocation **before** asking for daemon status.
Only a specifically identified failed connection may trigger ordinary
single-owner startup and a subsequent request. A failed send, cancelled
request, lost reply, or any ambiguity after dispatch must not cause an
automatic replay of a mutating command. On Windows the initial connect
probe does not wait for the normal two-second pipe-acquisition retry; after
bootstrap the normal connection policy remains intact.

For a current exact-result hit, the broker embeds the retained serialized
validation payload without parsing it into another diagnostic tree solely
to serialize it back into the result frame. The frame still validates the
JSON syntax, and the CLI wrapper **moves** rather than deep-copies the
diagnostic array when constructing its public result. The fresh native
authority observation and source-generation comparison are unchanged.
Other cached-result consumers and cold/direct validation remain covered by
the daemon owner and public incremental certifications.

An unprofiled 100-request post-change spot check returned **10.44 ms** for
501 Rooms with 501 diagnostics; the 150-request Feature Lab A/B measurement
was effectively flat (**7.43 → 7.44 ms**). These are observed timings, not
portable targets; the small-result case is still dominated by process
startup and broker/CLI dispatch. The 24.09 ms unchanged time from earlier
instrumented runs was explicitly a *forced resident path*, not a normal
exact-result hit.

### Unchanged CLI response buffer (November 2, 2026)

The short-lived native CLI formerly constructed a 16 MiB zero-filled
`thread_local std::string` response buffer on its first broker call in
every process. The single-dispatch native broker API already writes the
response bytes and reports their exact length. The CLI now retains the
same 16 MiB maximum and thread-local lifetime using an **uninitialized**
owned byte array, validates the returned length, and parses only the
returned byte range. A length probe/retry remains prohibited for
stateful operations.

Direct temporary instrumentation on Release `-O3` measured **2.22 ms**
to initialize the old buffer and **0.009 ms** for the replacement;
the matched instrumented unchanged Feature Lab median fell from
**5.96 to 3.44 ms**. The temporary instrumentation was removed.

Normal unprofiled end-to-end CLI measurements, with captured subprocess
output and **65/65 confirmed exact-result hits per fixture**, were:

| Fixture | Median unchanged CLI |
|---|---:|
| 1 Room, 1 diagnostic | **2.47 ms** |
| Feature Lab, 2 diagnostics | **3.37 ms** |
| 101 Rooms, 101 diagnostics | **3.36 ms** |
| 501 Rooms, 501 diagnostics (~104 KB) | **7.82 ms** |
| 501 Rooms, 0 diagnostics | **3.68 ms** |

An older Python timing harness used `subprocess.run` with output
redirected to `DEVNULL` *and* a timeout. The subprocess timeout wait
polls, inflating some observed durations to approximately 7.4 ms.
Cross-checking 60 unchanged requests each measured **7.43 ms** with
DEVNULL+timeout, versus **3.35 ms** with DEVNULL and a blocking wait
and **3.31 ms** with PIPE+timeout. Future fast-path measurements must
use the latter two equivalent subprocess timing methods, not the
polling-induced overhead.

The 3–4 ms goal is met for unchanged Projects without large diagnostic
output. Returning 501 existing diagnostics necessarily retains an
output-size-dependent cost under the current public CLI contract.
Background save-to-diagnostics latency and changed-record latency
have not been redefined by this change.

### #583: watcher-fenced broker authority (November 1, 2026)

**Cross-platform follow-up (implementation pending host CI):** Both the broker and native
`SourceAuthority` now have a shared host-only filesystem-change monitor. Linux keeps inotify;
Windows uses the NTFS USN change journal to synchronously resolve changed paths via parent
file IDs, alongside its existing asynchronous `ReadDirectoryChangesW` notification channel;
macOS uses file-level FSEvents with `FSEventStreamFlushSync`. Healthy source generations on
supported filesystems reuse cached inventory and recheck only changed paths. A directory or
reparse-point change, dropped/coalesced FSEvent, journal discontinuity, inaccessible parent file
ID, unsupported journal format, or missing journal/stream triggers full source discovery instead.
Tracked Windows hard-linked sources disable journal-only reuse and are byte-hashed during
full observation, since an external link can be modified without a Project-relative path event.
Windows remote/non-NTFS/inaccessible-journal volumes retain the conservative full-scan path.
This cross-platform extension has been built and run on **Linux only**; native Windows/macOS
compilation, runtime counter checks and filesystem race certification are still required before
claiming parity. Existing Linux performance measurements below are not Windows/macOS benchmarks.

The broker's resident Project authority now uses a Linux inotify queue fence before and after
each observation. A healthy watched generation reuses its retained directory inventory and
source manifest: unchanged requests do no discovery or per-file metadata work, and file-only
notifications recapture only affected source paths. Directory notifications, missing or uncertain
watcher coverage, newly admitted Projects, and restored checkpoints still force a conservative
complete scan. The Linux watcher fence drains notifications before acknowledging the caller;
the native disk-validation owner also uses the #583 Windows USN/macOS FSEvents
synchronous fence when the monitor proves coverage, falling back to a full
exact source observation when that evidence is unavailable. An owner
generation advances on any observed watcher epoch change, even when file size, modification time,
and inode are restored. Final publication and the broker's exact-diagnostics shortcut reject
unstable observed generations instead of publishing an obsolete result.

The [separate #583 Release profile](cli-performance-baselines/validation-2026-11-01-583-watcher-fenced.json)
uses the same 83-sample #577 harness, reference host, fixture/cache protocol and profiling mode,
with Release CLI and Release Node-API addon. Against the immediately preceding instrumented
`build/reports/validation-2026-11-01-577-broker-and-bytes.json` profile, the median Feature Lab
warm saved Room-label broker cost decreased from **16,461 to 1,744 µs**, **98 to zero** directory
enumerations, and **1,774 to one** stat/readlink operations; native source captures remained
**one**. At 501 Rooms the broker decreased from **16,269 to 2,307 µs**, **16 to zero** directory
enumerations and **2,068 to one** metadata operations. The two before/after observations remain
as independent source-change fences, but no longer traverse the complete tree on a healthy
watcher generation. Cold startup continues to scan because resident watcher evidence does not
survive suspension or restart.

Relative to the fixed pre-optimization #577 baseline, the new cumulative median public warm
saved-label latency is **323.31 → 167.86 ms** (Feature Lab), **13.17 → 9.40 ms** (one Room),
**45.22 → 24.19 ms** (101 Rooms), and **167.99 → 79.45 ms** (501 Rooms). These are full process
latencies, not isolated #583 speedups. The benchmark checks diagnostic fingerprints for all
sampled states; the public incremental certification separately checks complete diagnostics,
source recovery, and the watcher-fenced broker work counters. Neither timing is a CI threshold.

### #594: end-to-end parity and scale certification (November 1, 2026)

The final certification uses the unchanged #577 83-sample Release workload and
[separate #594 result](cli-performance-baselines/validation-2026-11-01-certification.json).
Both runs were on the same 16-logical-CPU Ryzen 7 5700G Debian reference host,
using GCC `-O3 -DNDEBUG` Release CLI **and** Release Node-API addon,
three repetitions per applicable state, identical Feature Lab and synthetic
1/101/501-Room fixtures, and the same profiling flag and cache states. Both
build identities, binary hashes, fixture protocol, source revision and host
metadata are in the JSON artifacts. This is a cumulative comparison against
the fixed pre-optimization baseline, **not** the isolated effect of #594.

Medians (ms) below are **#577 baseline → #594**, including process startup for
public CLI requests and excluding editor patch application from the in-memory
validation measure:

| Scenario | Feature Lab | 1 Room | 101 Rooms | 501 Rooms |
| --- | ---: | ---: | ---: | ---: |
| Editor unsaved in-memory edit | 94.38 → 1.66 | 1.23 → 0.18 | 7.53 → 0.84 | 34.08 → 4.46 |
| Warm saved Room-label edit | 323.31 → 207.89 | 13.17 → 10.47 | 45.22 → 26.11 | 167.99 → 89.74 |
| Unchanged warm daemon | 328.37 → 199.75 | 13.05 → 9.14 | 38.86 → 25.55 | 152.07 → 107.82 |
| Cold cached daemon startup | 2,930.01 → 579.44 | 104.34 → 100.20 | 197.95 → 125.07 | 587.69 → 246.80 |
| Cold uncached daemon startup | 3,440.47 → 3,090.07 | 86.09 → 101.67 | 205.17 → 187.43 | 595.43 → 531.76 |
| Cached direct `--no-daemon` | 2,631.72 → 635.65 | 82.60 → 78.27 | 168.62 → 102.93 | 626.95 → 215.16 |

The complete diagnostic fingerprints match #577 for **all comparable sampled
states**, across all four Project sizes; the profile harness also checks
unchanged/resident, saved edits and cold/direct equivalence within each run.
The independent public [incremental certification](../../../tests/native_cli/incremental_validation_certification.py)
compares *entire* ordered diagnostics, exit codes and statuses against fresh
cache-free direct validation, including deterministic invalid YAML and recovery,
renamed/deleted/reintroduced records, escaping symlinks, negative record lookups,
corrupt-ledger fallback, deterministic portable export byte parity, and warm/cold
Project residence. It asserts **zero
validation-stage executions** for unchanged warm requests and cold cached
hits, and one record/contribution rechecked for an unrelated Room-label edit.
It does not assert elapsed-time budgets. Together with the existing editor
working-session, writer-election, daemon/editor, shader, portable, watcher,
source-race, and native source-transaction certifications, this exercises the
real public production seams rather than a second synthetic validator.

The direct cold Feature Lab path also exposed a Release-only shutdown crash:
the short-lived CLI's `OwnerValidation` function-local static could destroy
its `ProjectSession` *after* the function-local record-contract table had
already been destroyed. Its best-effort shutdown cache flush then read that
table during validation. The CLI now explicitly releases its resident Project
before leaving `main`, while the validation statics are alive. A fresh
`--no-daemon` validation with an empty ledger is covered by the independent
certification, so a destructor-time crash cannot silently pass as successful
JSON output.

The retained shader-cache certification also caught an offline stage import
that could wipe valid resident shader/Material evidence after a missing-include
recovery. A failed optional stage import now leaves previously verified
resident candidates in place; their exact dependencies are still checked on
reuse. The repaired include recompiles only its affected shader program.

Key **end-to-end** work medians (same #577 → #594 comparison):

| Counter | Feature Lab warm label | Feature Lab unchanged | Feature Lab cached cold | 501 Rooms warm label |
| --- | ---: | ---: | ---: | ---: |
| Complete source captures | 5 → 1 | 4 → 1 | 5 → 1 | 5 → 1 |
| Directory enumerations | 205 → 0 | 164 → 0 | 205 → 41 | 30 → 0 |
| File byte reads | 2,268 → 137 | 1,847 → 135 | 2,813 → 725 | 2,559 → 3 |
| Content hashes | 3,813 → 65 | 3,337 → 62 | 4,515 → 713 | 2,561 → 6 |
| Record/dependency contributions | 1 → 1 | 0 → 0 | 0 → 0 | 1 → 1 |
| Font preparations | 1 → 0 | 1 → 0 | 1 → 0 | 1 → 0 |
| Material/shader preparations | 13 → 0 | 13 → 0 | 13 → 0 | 0 → 0 |
| Portable source checks | 1 → 0 | 1 → 0 | 1 → 0 | 1 → 0 |

For Feature Lab in-memory editor edits, directory enumerations, file byte
reads, content hashes and source captures all fall to zero; one record and
one dependency contribution are recomputed. Warm unchanged still performs
**one source capture, 135 byte reads and 62 hashes** on Feature Lab: zero
*validation stages* is not zero physical authority/proof work. Cold cached
Feature Lab still scans 41 directories, reads 725 files and hashes 713 inputs.
Cold cached 501-Room admission still parses 507 YAML documents and performs
1,025 content hashes, despite zero rechecked semantic records.

**Feasibility, not CI pass/fail budgets:** The ~1–2 ms editor in-memory goal
is met on Feature Lab and up to 101 Rooms, but the 501-Room median is 4.46 ms.
The ≤20 ms warm saved-file goal is met only on the one-Room fixture; the
101-Room median is 26.11 ms, 501 Rooms 89.74 ms, and Feature Lab 207.89 ms.
The sub-500 ms cached cold CLI goal is met on the three synthetic sizes but
**not** Feature Lab (579 ms daemon, 636 ms direct). Public CLI process/broker
dispatch and persistent physical integrity checks remain material even when
semantic stages are reused. Full uncached validation continues to pay for
real Project preparation and shader/font work. These are remaining measurable
bottlenecks, not reasons to weaken source proofs or reject fast CI tests.

**Reproduction (from the repository root):** build both `noveltea` in
`build/linux-authoring-release` and `noveltea-authoring-node` in
`build/native-authoring-host` in Release configuration, without overlapping
CMake builds, then run:

```sh
python3 tests/native_cli/validation_performance.py \
  build/linux-authoring-release/tools/editor_tool/native-cli/noveltea "$PWD" \
  --issue 594 --machine reference-linux \
  --output docs/editor/cli-performance-baselines/validation-2026-11-01-certification.json
python3 tests/native_cli/incremental_validation_certification.py \
  build/linux-authoring-release/tools/editor_tool/native-cli/noveltea "$PWD"
python3 tests/native_cli/portable_validation_cache.py \
  build/linux-authoring-release/tools/editor_tool/native-cli/noveltea "$PWD/tests/projects/feature-lab"
python3 tests/native_cli/shader_validation_cache.py \
  build/linux-authoring-release/tools/editor_tool/native-cli/noveltea "$PWD/tests/projects/feature-lab"
ctest --test-dir build/native-authoring-host \
  -R 'native_authoring_(project_validation|source_watcher_races|clean_cache_(recovery|correctness|offline)|cache_writer_processes)' \
  --output-on-failure
python3 tests/native_cli/cache_writer_cli_editor.py \
  build/linux-authoring-release/tools/editor_tool/native-cli/noveltea \
  build/native-authoring-host/noveltea-authoring-node.node "$PWD"
```

Use the same host, Release build flags and profiling mode for numerical
comparisons; other hosts and builds can certify correctness but cannot be
presented as a matched latency comparison. CI's source/watcher, CAS,
metadata-restoration, symlink/containment, invalid/negative, transactional
race, and writer-election tests deliberately use work/output assertions, not
wall-clock thresholds. Linux watcher coverage loss and restored metadata are
exercised through `native_authoring_source_watcher_races`, clean-cache recovery
and `native_cli_portable_validation_cache`; the optional bind-mount namespace
test requires user/mount namespaces. Windows/macOS native and real CLI/editor
interop certification remains required on their release hosts; Linux results
do not substitute for those platform runs.

One real CLI/editor writer-election run, executed concurrently with the full
41-test native host suite, failed its Feature Lab shutdown-ledger assertion.
The same cross-process test passed in isolation and an independent large-Project
graceful-stop reproduction published correctly; this intermittent result is
not evidence of a diagnostic mismatch, but remains a shutdown-load regression
to watch in CI. The full native host suite passed 41/41, source-race and
bind-mount containment tests passed, and source C++/format checks passed. The
Release `cxx-dependency-policy` target could not complete on this host because
its runtime link graph lacks the configured NovelTea policy triplet; this is
not a validator test failure.

### #594 reopened: physical work, post-optimization certification, and remaining gates

The original #594 measurements above describe the **initial** certification,
before the reopened #583/#586/#587/#588/#589/#591/#593 changes. Do not cite its
207.89 ms Feature Lab saved-file median as the latest result. The
[post-reopening #594 Release profile](cli-performance-baselines/validation-2026-11-01-594-reopened.json)
reruns the same #577 workload on the same Ryzen 7 5700G reference host, with
Release CLI and Release Node-API addon, profiling enabled and three samples
per scenario. It includes the external-stage source-revision fix below and
supersedes the [intermediate post-#589 profile](cli-performance-baselines/validation-2026-11-01-589-recheck.json).
The profile records build identity, host and the dirty working tree under test;
it is a **cumulative** comparison, not an isolated #594 speedup:

| Scenario, median ms | Feature Lab (#577 → post-#594) | 1 Room | 101 Rooms | 501 Rooms |
| --- | ---: | ---: | ---: | ---: |
| Editor in-memory edit | 94.38 → 1.75 | 1.23 → 0.18 | 7.53 → 0.83 | 34.08 → 4.09 |
| Warm saved label | 323.31 → 110.81 | 13.17 → 9.41 | 45.22 → 22.91 | 167.99 → 63.95 |
| Unchanged warm daemon | 328.37 → 107.94 | 13.05 → 8.55 | 38.86 → 21.25 | 152.07 → 60.86 |
| Cached cold daemon | 2,930.01 → 538.13 | 104.34 → 97.70 | 197.95 → 124.56 | 587.69 → 237.45 |
| Cached direct `--no-daemon` | 2,631.72 → 638.07 | 82.60 → 80.94 | 168.62 → 106.11 | 626.95 → 231.40 |

**Physical counters matter more than semantic cache hits.** The post-#594
Feature Lab saved-label median reports one rechecked Record and zero font
coverage executions, shader compilations, portable checks, shader output proofs,
font proof reads, and shader proof reads. Nevertheless the physical validation
still performs **102 file-byte reads, 17.84 MB read**, including **25 generation
Asset proof reads (8.90 MB)**, and approximately **17.14 ms** inside the
font-coverage wrapper (including its input/cache reuse path). Unchanged warm
validation still reads **17.84 MB** across **100 byte-read sites**, with zero
semantic rechecks. That is not zero end-to-end work. The original #594 test's
zero-stage assertions alone were insufficient to establish the avoided-proof
claim; `incremental_validation_certification.py` now also checks the physical
font/shader proof reads, hashes and bytes on Linux, conditional shader-stage
presence and cross-platform conservative fallback, retained input reuse,
Project/ledger assembly avoidance and generation Asset proof accounting. The
separate `shader_validation_cache.py` and `portable_validation_cache.py`
certifications cover changes to shader inputs and portable external evidence.

The reopened portable certification also exposed a stale notice-stage hit for
an external notice rewritten with the **same byte count and restored mtime**.
The resident maintenance loop could consume the watcher change before public
validation, so a per-request event list was not sufficient to invalidate the
older external-stage proof. Retained portable and distribution-notice stages
now capture the source authority's physical revision for each verified external
path and compare it against the current certified generation before reuse.
Missing, changed or uncertain evidence forces a conservative stage recheck;
this does not add redundant byte reads for an unchanged watched generation.
The public portable regression tests valid-to-valid, valid-to-invalid, and
invalid-to-repaired notice writes with restored metadata and confirms fresh
direct-CLI diagnostic parity. The persisted ledger format is unchanged; its
existing exact admission proof remains mandatory.

The public certification compares **complete ordered** CLI diagnostic objects,
statuses and exit codes to a fresh, cache-free, direct CLI on every Project
size. It exercises unsaved/editor checks via the independent Release harness,
warm changed/unchanged, cold cached admission, invalid YAML and repair,
negative lookup, moved/deleted sources, escaped symlinks, font mutation with
restored timestamps, deterministic portable export bytes and malformed cache
recovery. On ledger corruption the harness now verifies daemon termination and
on-disk malformed bytes **before** the next admission, then requires all
semantic contributors to be freshly rechecked. This strengthens observability
around the once-reported intermittent 101-Room recovery result; it does not
establish that an unreplicated race has been eliminated.

**Remaining sign-off gaps:** 110.81 ms saved-file and 538.13 ms cached-cold
Feature Lab still miss the provisional ≤20 ms and under-500 ms objectives;
101/501-Room saved-file medians also miss ≤20 ms. The retained source-generation
Asset proofs, font-coverage reuse overhead and public CLI/native request
boundary remain measurable bottlenecks. Release profiles are **not** the
unprofiled broker shortcut: measure that separately when asserting ordinary
interactive latency. Linux certification cannot replace native Windows/macOS
watcher, filesystem-race, writer-handoff, shader/font fallback and editor/CLI
interop checks. Parent #576 must remain unsigned until these gaps and the
remaining open dependency tickets are verified; no wall-time CI threshold is
appropriate.

For a post-fix matched measurement, rerun the existing Release CLI **and**
Release addon builds (with `NOVELTEA_ENABLE_VALIDATION_COUNTERS=ON`) on the
reference host, then use the `validation_performance.py` command above with
`--issue 594` and a **new** dated output file. Do not overwrite the fixed #577
baseline or compare numbers from different machines/build modes. Run
`incremental_validation_certification.py`, `shader_validation_cache.py`,
`portable_validation_cache.py`, `cache_writer_cli_editor.py` and the native
host CTest suite separately to preserve independent correctness evidence.

### #593: cross-process clean-ledger writer and quiet publication

Saved CLI Project sessions attempt a nonblocking exclusive OS lock at
`.noveltea/cache/authoring/native-clean-writer.lock` on admission. The lock
belongs to the canonical Project directory, is never unlinked on release, and
is released by the operating system on process death. Unix/macOS uses `flock`;
Windows uses `LockFileEx`. Nonowners can still validate authoritative sources
and read the exact clean ledger, but cannot publish to it. They only retry the
writer lease every five seconds during serialized resident maintenance. A
missing, read-only or malformed optional cache directory must not make Project
validation fail.

The CLI daemon's existing Project owner uses its broker-approved idle turn for
cache maintenance. Since #745, Electron's native Project session reads saved
evidence without acquiring the writer lease, and its working validation worker
maintains independent downstream evidence. Neither starts a separate cache daemon
or Project reader for saved-ledger maintenance. Only the elected writer observes sources *for maintenance*;
every physical change delays publication until the source set has been quiet
for five seconds. The writer then uses the same resident dependency validator,
exact source-generation proofs and atomic ledger replacement as public
validation. A byte-identical ledger is not rewritten. Successful foreground
validation can make the resident result available immediately, but schedules
its disk publication for the quiet period. On graceful owner release, pending
clean evidence is flushed after the normal physical authority proofs; dirty
editor overlays never enter the ledger. A new owner may publish promptly if
the current sources are demonstrably older than the quiet window.

The native process certification `native_authoring_cache_writer_processes`
exercises competing real processes, a canonical-path alias, nonowner reads and
validation, changed-source debounce, immutable ledger restat, orderly exit,
crash handoff, private unsaved edits, and unavailable cache storage. This is a
correctness contract, **not** a latency claim. The #577 Release profiling
scenarios remain the reference for reporting like-for-like performance data;
elapsed-time thresholds are not CI acceptance criteria.

The independent `cache_writer_cli_editor.py` integration also runs a real
brokered CLI daemon alongside the editor's Node-API Project resident, in both
opening orders. It checks editor validation without publication or a writer
lease, direct `--no-daemon` parity, and saved CLI publication while the editor
is open and after daemon shutdown. The earlier #593 shutdown certification
caught a broker-level shutdown bug: ordinary daemon stop
previously terminated its owners before their native cache destructors ran.
The broker now gives a retiring owner up to eight seconds to flush and exit
before force termination, without making crash recovery depend on that path.
CI runs the native process election test on Linux, Windows and macOS; release
host certification runs real daemon/editor interop on those same platforms.

The separate [#593 Release profile](cli-performance-baselines/validation-2026-11-01-cache-writer.json)
ran on the original Ryzen 7 5700G reference host using Release CLI and Release
Node-API addon, with the same fixtures, cache states, profile counters and
repetitions as [#577](cli-performance-baselines/validation-2026-10-31-release.json).
The driver validated full diagnostic-fingerprint parity for all comparable
states (and parity of the public, non-profiled CLI output). Medians in ms:

| Fixture | #577 → #593 uncached start | #577 → #593 warm saved label | #577 → #593 cached restart |
| --- | ---: | ---: | ---: |
| Feature Lab | 3,440.47 → 3,736.97 | 323.31 → 217.96 | 2,930.01 → 612.72 |
| 1 Room | 86.09 → 100.86 | 13.17 → 11.36 | 104.34 → 98.29 |
| 101 Rooms | 205.17 → 190.03 | 45.22 → 26.08 | 197.95 → 128.12 |
| 501 Rooms | 595.43 → 534.06 | 167.99 → 89.91 | 587.69 → 242.49 |

For Feature Lab's cached restart, rechecked records stay **0 → 0**, source
captures **5 → 1**, directory enumerations **205 → 41**, byte reads
**2,813 → 725**, and content hashes **4,515 → 713**. The single saved label
edit still rechecks exactly **one** owner, with directory enumerations
**205 → 0**, byte reads **2,268 → 137**, and content hashes **3,813 → 65**.
The cold Feature Lab startup is slower than the old reference by 296.50 ms;
the one-Room startup is also slower by 14.77 ms. As with the #592 profile,
these are **cumulative** comparisons spanning multiple optimization tickets,
not isolated latency improvements attributable to #593. #593 primarily adds
correctness and deferred maintenance ownership. No elapsed-time assertions
were introduced in CI.

### #592: cold offline-change reconciliation

The native clean ledger now admits a **partial** restoration when the global
validator/build identity and Project manifest agree but source membership or
metadata changed during downtime. Admission first proves the current physical
source generation, validates the saved ledger checksum and each saved YAML
contributor against its *saved* exact revision, then compares saved/current
source metadata including added and deleted members. The source watcher is
already registered during Project admission, and a second physical generation
proof fences the import. There is no cached-result hit for an offline change.

Only unchanged record contributors are restored as usable results. Old
normalized identities and reference edges of changed/deleted records are
retained **solely as before-state dependency evidence** so missing-to-present,
present-to-missing and rewired references reach the correct consumers; the
existing resident validator rebuilds changed owners and their dependent
closure. Binary Asset changes also invalidate their owning record even when
its YAML is unchanged. The new generation is published only after the normal
end-to-end validation and source-generation fence. Cached external projections
are not accepted across a changed generation: independently keyed font and
shader evidence may be imported and must pass their ordinary new-input and
output-byte proofs before reuse.

A changed Project manifest or global validator fingerprint is a full miss.
Incomplete, corrupted or semantically unsafe contributor/dependency evidence
also falls back to full authoritative validation; uncertainty, interrupted
transactions and failed source proofs never authorize partial cached success.
Optional cache I/O errors do not make Project validation fail. In particular,
restored diagnostics from an old generation are *never* returned after an
offline edit: the new diagnostic assembly retains full order, severity and
source coordinates, even for deterministic invalid results.

The Feature Lab Project-session certification covers three offline Room label
edits, unaffected contributor and global-stage retention, removed/re-added
reference targets, a physical rename, unresolved-to-resolved references, and
an invalid diagnostic ledger followed by another offline edit. Every resulting
snapshot is checked for ordered diagnostic/source-coordinate parity against a
separate uncached native validation. It exercises the existing public
Project-session seam, rather than a separate cache validator.

The matched [#592 Release profile](cli-performance-baselines/validation-2026-11-01-offline-reconciliation.json)
uses the unchanged #577 scenario definitions plus eight explicit offline
cached/uncached restart samples (91 samples total). Both the CLI and Node-API
addon were rebuilt as Release, the tracked tree was clean, and the machine was
the original Ryzen 7 5700G reference host. Diagnostic fingerprints matched
uncached validation for every corresponding state, including each offline pair.
The new scenario measures a stopped daemon, physical edits to three Rooms
(one for the smallest fixture), restart with the existing disk ledger, then a
second restart with that ledger removed but the **same edited Project**.

| Fixture | Offline cached / uncached median (ms) | Rechecked records | Retained records |
| --- | ---: | ---: | ---: |
| Feature Lab | **708.94 / 3,219.12** | 3 / 306 | 303 / 0 |
| 1 Room | **97.21 / 82.85** | 1 / 9 | 8 / 0 |
| 101 Rooms | **135.46 / 194.61** | 3 / 109 | 106 / 0 |
| 501 Rooms | **310.17 / 558.58** | 3 / 509 | 506 / 0 |

Feature Lab offline reconciliation retains the global diagnostic contribution
(1 reuse / 0 executions, versus 0 / 1 uncached), avoids font preparation and
portable-source rechecking (0 / 0, versus 1 / 1), and cuts file byte reads
from 1,518 to 918 and content hashes from 1,546 to 1,037. Its directory
enumerations remain **41** and full exact source captures rise from **1 to 2**
because cold reconciliation proves both the restored and new generations.
For 101 and 501 Rooms the extra admission hashing costs more hashes than a
full revalidation (334 versus 228 and 1,534 versus 1,028 respectively), but
avoids almost all semantic work. On the one-Room fixture the extra proof
overhead makes reconciliation **14.36 ms slower**, so the improvement is not
universal and no elapsed-time threshold is imposed in CI.

The same-machine #577 comparison remains valid for its original unchanged
states: Feature Lab cached restart **2,930.01 → 651.63 ms**, uncached startup
**3,440.47 → 3,149.82 ms**, and warm saved-label **323.31 → 278.77 ms**;
cached restarts for 1, 101 and 501 Rooms were **104.34 → 99.70 ms**,
**197.95 → 131.54 ms**, and **587.69 → 273.49 ms**. These cumulative
differences include prior #582–#591 work and must **not** be attributed solely
to #592. In particular, the #577 baseline has no offline-change restart
scenario, so the matched same-generation pair above is the isolated #592
comparison.

### #591: cold dependency-keyed validation ledger

The optional `native-clean-current.json` v1 ledger now records the exact clean
diagnostic result, saved record contributors, local and global diagnostic
contributions, semantic dependency keys, spatial findings, and per-source
revisions/physical metadata. On a compatible cold hit the native Project session
can return exact stable diagnostics (including invalid findings and source
coordinates) without constructing all record sessions or reverse graph indexes.
The first subsequent mutation hydrates admitted saved bytes and restores the
reverse index; malformed entries or source uncertainty fall back to authoritative
validation. Unsaved editor patches and shader/text overlays never enter the disk
cache.

Cold admission also hashes each embedded record's saved YAML bytes against its
already-proved exact source revision, without re-reading or semantically parsing
those source files. This rejects internally inconsistent, well-shaped contributor
payloads before returning cached diagnostics; these in-memory integrity hashes
are not semantic stage executions. Optional storage failures remain harmless.
Independent payload checksums reject corruption of derived normalized records
or diagnostics while allowing malformed optional font/shader/portable evidence
to be discarded without invalidating otherwise proven semantic contributors.
These checksums detect accidental corruption; they do not authenticate cache
files against a malicious writer with access to the same Project directory.

Successful public validation also persists already-certified portable source,
distribution notice, localization/font-input and Material projections, per-locale
font evidence, and dependency-keyed shader/compiler/reflection evidence. The
cold direct CLI or restarted daemon can restore these projections without
reassembling the complete Project. The canonical font validator still proves
physical font revisions; the shader validator still checks engine dependencies
and SHA-256-proves output bytes. Invalid optional stages fall back to ordinary
preparation, without turning malformed cache data into validation failures.
This slice implements one-process restoration/publication, not cross-process
writer election or periodic publication.
With the #593 elected-writer cadence, successful foreground validations now
retain references to their already-certified external-stage inputs rather than
eagerly constructing or JSON-serializing the external stage ledger. The
matching generation's stage payload is materialized only by the elected owner
at an actual quiet-window publication or orderly shutdown, after an exact
source-proof fence. A later edit clears the pending stage builder; nonowners
never materialize it for disk publication. The public profiling counters for
stage-ledger construction, serialization count and serialized-byte count should
therefore remain zero on ordinary warm saved-file edits.

The stage subdocument now also binds its cached Material compiler projections
to the complete exact Material/Asset YAML source revision map, including added
and removed records. A warm resident or cold cache admission must reassemble
stale Material inputs rather than adopting program evidence from a different
physical record generation. Older seven-field stage subdocuments fail closed
and rebuild; the surrounding clean-ledger schema and independent font/shader
proof contracts are unchanged.
On hosts without Linux inotify, external-stage evidence may be recorded and
used on a **cold byte-exact admission**; subsequent warm validations still rerun
portable-source and notice checks because they lack watcher event evidence.

The build fingerprint covers native authoring and tooling sources, embedded
engine shader `.sc` inputs, relevant CMake configuration, generated contracts,
compiler identity and platform. Source admission compares complete exact source
membership/revisions and metadata and **still reads binary Asset bytes** to
prove their exact hashes: cold admission is not metadata-only. Atomic replacement
is guarded by validation generation and a final source metadata recheck; storage
failures are optional cache misses. The native Project-session and public CLI
tests cover corrupted ledgers, deterministic invalid diagnostics, deferred
publication fencing, and cold direct/daemon parity. Feature Lab is the input
fixture rather than a newly authored runtime feature.

The matched [#591 Release result](cli-performance-baselines/validation-2026-11-01-ledger.json)
uses the unchanged #577 harness, reference Ryzen 7 5700G machine, GCC Release
`-O3 -DNDEBUG` CLI and Node-API addon, four fixture sizes and all 83 sample
states. All comparable CLI diagnostic fingerprints agree with the committed
October 31 baseline. Feature Lab median cold cached daemon restart is
**2,930.01 → 655.33 ms**, cold direct `--no-daemon` **2,631.72 → 643.91 ms**,
and warm saved Room-label validation **323.31 → 278.53 ms**. Cold cached
restart medians across 1, 101 and 501 Rooms are respectively **104.34 →
98.53 ms**, **197.95 → 134.50 ms**, and **587.69 → 273.77 ms**. The separate
editor in-memory Room-label median for Feature Lab is **94.38 → 1.74 ms**;
this cumulative change largely reflects the preceding #590 working-generation
optimization, not the #591 disk ledger alone.

For the Feature Lab cached-restart scenario, the end-to-end profile changes
from **5 → 1 source captures**, **205 → 41 directory enumerations**,
**2,813 → 725 file byte reads**, **4,515 → 713 content hashes**,
**153 → 4 Lua parses**, **38 → 2 RML parses**, **1 → 0 font preparations**,
**13 → 0 Material preparations**, and **1 → 0 portable source checks**.
This stage still performs physical source and binary-output integrity proofs,
and instrumentation does not count every direct core fingerprint operation.
The elapsed-time differences against the #577 reference include all intervening
#582–#590 optimizations; no latency improvement is attributed exclusively to
#591. Elapsed-time targets are informational, not CI thresholds.

The reopened #591 deferred-stage-publication follow-up is measured in
[the 2026-11-01 Release profile](cli-performance-baselines/validation-2026-11-01-ledger-deferred.json)
on the same reference host with the Release CLI and Release Node-API addon.
Its immediately preceding, matched
[#583 watcher-fenced profile](cli-performance-baselines/validation-2026-11-01-583-watcher-fenced.json)
provides the more isolated comparison than the original #577 baseline:

| Fixture | Warm saved Room-label median before → after | Foreground ledger construction median | Foreground ledger JSON median |
| --- | ---: | ---: | ---: |
| Feature Lab | 167.86 → 143.19 ms | 13.59 → 0 ms | 6.72 → 0 ms |
| 1 Room | 9.40 → 9.63 ms | 0.03 → 0 ms | 0.01 → 0 ms |
| 101 Rooms | 24.19 → 22.68 ms | 0.31 → 0 ms | 0.15 → 0 ms |
| 501 Rooms | 79.45 → 78.28 ms | 1.50 → 0 ms | 0.76 → 0 ms |

The foreground `stageLedgerSerializations` and new
`stageLedgerBytesSerialized` work counters are both zero for every sampled
saved-label request. The writer-process test separately asserts one deferred
stage construction at idle publication, zero repeated idle constructions, and
one replacement after a source edit; public CLI certification checks that the
seven-part ledger survives graceful shutdown and restores exact diagnostics.
Elapsed-time differences are observations, not CI thresholds.

### #588: resident Material projection and transitive shader validation

Public `noveltea validate` now asks the existing resident native Project owner
to certify shader programs before publishing its pinned source generation.
The CLI continues to apply the same compiler-diagnostic and Material reflection
presentation policy, but no longer invokes a separate shaderc pass after
receiving the validated generation.

The owner now compares each certified saved Material's compiler-relevant data,
reusing resolved inputs and generated compiler requests for unchanged owners.
An edited Material re-resolves only itself and its transitive inheritors;
unrelated Materials retain their projected inputs, even across a new Project
admission caused by source membership changes. A newly admitted clean snapshot
and identical source Material/Asset data are required for such reuse; changing
an Asset conservatively revokes all Material inputs, and changing the canonical
Project root clears the cache. Presentation-only Material labels do not alter
compiler inputs. The owner retains bounded per-program shaderc
results in memory, keyed by the canonical program request within that owner
process/compiler build. Successful results record the recursive compiler's
Project source dependency identities against the independently verified
SourceAuthority revisions, and recheck each emitted compiled binary's exact
size, SHA-256, and contained non-symlink output path before reuse. A modified
nested `.sh` include revokes only programs that consume it. Compiler failures
with deterministic diagnostic codes and no partial outputs retain negative
evidence against the whole shader source inventory, so additions/repairs
revoke those findings. Compiler I/O uncertainty, partial-output failures and
unexpected responses are never cached. Embedded shaderc resources are part of
the immutable in-process compiler identity; materialized engine shader sources
are independently hashed from their physical files on each resident cache hit
without re-traversing their include tree. The compiler's original
content-based persistent cache and include resolver still handle every miss.
Per-Material reflected-interface findings use the existing native semantic
checker and public diagnostic projection, now shared by the explicit shader
command and the resident owner. Each finding is retained against the
effective Material and its exact compiler output/interface proof, so unchanged
Materials do not rerun interface validation, while shader edits recheck only
their dependent Materials. The resident cache is not a second durable format or
validation authority. Source admission, watcher coverage loss, final source
fences, and public CLI diagnostics remain independent.

Pinned disk validation also reuses the source watcher's shader-file revisions
when preparing its complete Project, avoiding a second recursive shader
directory scan and source-byte hash pass. The source inventory now observes
every file under the authored `shaders/` tree so included shader sources of
other extensions (such as `.inc` and `.glsl`) are not invisible to that proof.
Dirty/unpinned editor preview preparation keeps its independent physical reads.

The public validation profile now distinguishes `materialInputReuses`,
`shaderCompileRuns` (per-program shaderc service invocations),
`shaderProgramsReused`, `shaderOutputProofs` (actual output integrity
verifications), `materialInterfaceValidations`, and
`materialInterfaceReuses`. A warm Room metadata edit with unchanged Materials
should report zero `materialShaderPreparations`, zero `shaderCompileRuns`,
and zero `materialInterfaceValidations`, while
still proving the relevant binary outputs before publishing diagnostics.
Focused coverage is `native_cli_shader_validation_cache`.

**Reopened #588 output-proof follow-up:** The former path entered shader
validation on an unrelated saved Room-label edit. Feature Lab still performed
48 output proofs plus materialized-engine dependency proofs (70 physical
SHA-256 reads/hashes, 37,536 bytes, and a measured 2,867 µs shader-validation
median), even with no compiler runs. A *resident-only* certified stage now
holds compiler results and Material interface diagnostics against its exact
effective Material/program inputs and compiler-recorded transitive Project
source revisions. On Linux a separate inotify fence watches every verified
binary and engine-copy inode (including writes via hard links) and every path
ancestor (including replacements). On Windows the NTFS USN journal monitors
the generated-artifact tree and disqualifies hard-linked or unsupported
filesystems; on macOS, where the existing FSEvents path watch cannot prove
external hard-link writes, the full SHA-256 path remains mandatory. A source
dependency edit, artifact event, lost proof/monitor coverage, root change or
offline ledger restore falls back to the canonical shader validator. The
watch is armed **before** a fresh SHA-256 certification and fenced after;
metadata alone never authorizes reuse. The resident proof is not serialized.
The normal compiler cache still independently proves physical outputs and
engine copies on every miss. `shaderValidationCalls` now counts actual cache
invocations, `shaderStageReuses` counts whole-stage reuse, and
`shaderProofReads`/`shaderProofHashes` count the physical output and engine
proofs (including first-time stage certification). `shaderOutputProofs` counts
the output portion only. Source-generation/publication fences remain separate.
The focused test covers an unrelated Room and Material label edit and a
same-size, restored-mtime binary tamper; no cross-host acceleration claim is
made without native host certification. The test also corrupts a materialized
engine `varying.def.sc` dependency with restored timestamps and verifies that
the original diagnostic output survives both recovery paths.

The separate matched Release CLI/addon result is
`cli-performance-baselines/validation-2026-11-01-588-reopened.json`, run on the
same Ryzen 7 5700G reference host with the unchanged #577 harness and the
same disposable fixture/cache protocol. Its **67/67 comparable public
diagnostic fingerprints match** the immutable October 31 reference. For
Feature Lab's warm saved Room-label edit the median changes from **323.31 ms
(#577) to 106.51 ms (current)**; unchanged resident validation from
**328.37 to 104.98 ms**. The 1-, 101-, and 501-Room saved-label medians are
respectively **13.17 → 11.09**, **45.22 → 20.65**, and **167.99 → 73.33 ms**.
These are *cumulative* effects of all intervening validation optimizations,
not an isolated #588 time saving or CI latency threshold. On each of the
three Feature Lab warm-label samples, `shaderValidationCalls=0`,
`shaderStageReuses=1`, `shaderOutputProofs=0`, and the request-scoped physical
`shaderProofReads=shaderProofHashes=shaderBytesRead=shaderBytesHashed=0`.
`shaderValidationMicros=0`, `shaderCompileRuns=0`, and Material preparations
and reflected-interface validations also remain zero. First-time compiler
output admission and any invalidated stage still use the original physical
SHA-256 checks; avoiding these reads applies only to a healthy, already
certified resident artifact generation.

The test also changes saved Material YAML: an explorer-label-only edit,
an inherited parameter value, a fragment-source switch to an existing or
new shader program, and a missing Material shader reference followed by
repair. The public disk validator resolves these edits from its certified
clean contributors, not potentially stale editor-inspected record owners.
Metadata-only Material edits retain compiler inputs; shader and interface
reuse remains scoped to verified program and effective Material identities.
The focused test additionally exercises a second inheritance level, adding
and deleting Material owners, changed inherited parameters, and an orphaned
Material interface warning repaired without recompilation. Its work counters
require one Material preparation for an independent shader-path edit, four
for an edited base with two children and one grandchild, and zero unnecessary
preparations after removing an unrelated descendant.
The previous whole-Material reprojection would prepare all 13 Feature Lab
Materials after any compiler-relevant Material edit. The new focused test
asserts **13 → 1** preparations when one independent Material switches shader
source; changing the shared Engine2D parent prepares **3 of 13** (parent plus
two inheritors), or **4 of 14** after creating a grandchild. These are matched
work-count comparisons, not a new elapsed-time benchmark.

The matched 83-sample Release CLI/Release addon run on the reference Ryzen
7 5700G is retained as
`docs/editor/cli-performance-baselines/validation-2026-10-31-material-shader.json`.
All 67 comparable public diagnostic fingerprints match the committed #577
baseline. Feature Lab's warm saved-label median changed from 323.31 ms in
that baseline (and 212.17 ms after #587) to 185.60 ms; the matched warm work
changed from one shader compiler call and 13 Material preparations to zero
compiler calls, zero Material preparations, and zero Material-interface
validations (with eight program and eleven interface results reused).
The improvement against #577 includes previous #582–#587 work, so those
numbers are a cumulative comparison, not an isolated #588 speedup claim.

### #589: portable-source and distribution-notice stage reuse

The resident public disk-validation owner now retains a successful portable
source-path check against an explicit projection of distribution notice paths,
Asset sources/attachments, Layout script dependencies, and authored Material
shader source paths. A separate retained result covers validated distribution
notice names and UTF-8/control-byte contents. Neither stage is keyed to the
whole Project revision: a Room label edit does not rerun either stage, and the
public `validationWork` profile reports `portableSourceReuses`,
`noticeValidationRuns`, and `noticeValidationReuses` alongside the existing
`endToEnd.portableSourceChecks` counter.

Reuse requires an authoritative source observation and every checked external
file to be part of its watched inventory. The source observer now watches the
recursive portable `workflows/` inventory (respecting bundle exclusions) and
tracks its binary members by metadata-only physical identity. Added, deleted,
renamed, edited, and unsafe source or workflow changes revoke the affected
result or force native Project readmission. A watcher event also revokes the
affected result on a same-size write with restored timestamps; byte-exact
generation publication remains an independent obligation. Failed portable
checks, invalid notices, and unobserved external paths are never cached as
successful or deterministic negative proofs. Package export continues to
enumerate and hash its own source files independently of validation reuse.
The later #583 host monitor extends source fencing to Windows (USN journal)
and macOS (synchronous FSEvents) where available. Without trustworthy
notification coverage, source observation falls back to a full scan rather
than treating unchanged metadata as proof; a stage is retained only when its
required paths are independently proven. Cross-platform behavior still
requires certification on the respective native release hosts.

#586 introduces a retained projection for certified unchanged or Room/Map
presentation-only generations. The #577 timers distinguish complete-Project
preparation from portable/notice input-key extraction; the earlier ~11 ms
estimate for portable input extraction conflated these stages. Some saved
Room-label validation sequences still take the full preparation path despite
successfully reusing portable and notice validations; the broader source
of complete-Project work is tracked by #586. The expanded #589 public CLI
certification asserts zero **external validation executions** on Room-label
edits and exercises record-path swaps, removed/escaping binary and notice
paths, and daemon/direct diagnostic parity. These tests assert stage work
and semantics, not input-extraction timing budgets.

`tests/native_cli/portable_validation_cache.py` exercises these boundaries
through public direct and daemon CLI requests on a disposable Feature Lab
copy. The runtime Feature Lab does not require a new authored gameplay case:
this is physical-source admission and validation caching, not runtime behavior.

The matching Release evidence is
`docs/editor/cli-performance-baselines/validation-2026-11-01-external-stages.json`
(`tests/native_cli/validation_performance.py --issue 589`). It uses the same
Ryzen 7 5700G Linux host, GCC Release `-O3 -DNDEBUG`, CLI and native addon
configuration, profiler, fixture sizes and request sequences as the October 31
reference baseline. Warm saved-label medians in milliseconds were **323.31 →
162.03** (Feature Lab), **13.17 → 10.00** (1 Room), **45.22 → 24.89** (101
Rooms), and **167.99 → 91.00** (501 Rooms). These are cumulative differences
across the intervening validation optimization commits, not an isolated #589
speedup. On every measured warm saved-label request, the portable-stage
execution counter is **0** (previous reference: **1**), with
`portableSourceReuses = 1` and `noticeValidationReuses = 1`; all comparable
public CLI diagnostic fingerprints are identical to the reference baseline.

**Post-#586 recheck (November 1, 2026):**
[separate Release result](cli-performance-baselines/validation-2026-11-01-589-recheck.json)
reruns the same 83-sample #577 harness on the same Ryzen 7 5700G reference
host with Release CLI and Release Node-API addon, their build identities and
profiling configuration recorded in the artifact. The checked-out tests and
docs were modified during the run, but the production binaries correspond
to source commit `cb956824`; no validator implementation was changed here.
Warm saved Room-label medians (ms, reference → current) are **323.31 →
114.62** (Feature Lab), **13.17 → 9.42** (1 Room), **45.22 → 23.14**
(101 Rooms) and **167.99 → 64.90** (501 Rooms). This is a *cumulative*
comparison across earlier optimization tickets, not an isolated #589 benefit.
Every sampled warm label change rechecks one record; the median
`portableSourceReuses=1`, `noticeValidationReuses=1`, and both
`portableSourceChecks=0` and `noticeValidationRuns=0` hold at every size.
Moreover, the median `completeProjectPreparationMicros`,
`portableInputPreparationMicros` and `noticeInputPreparationMicros` are all
**zero** for the ordinary warm-label benchmark scenario. Feature Lab median
end-to-end byte reads are **2,268 → 102**, hashes **3,813 → 57** and directory
enumerations **205 → 0**. The benchmark verifies diagnostic parity rather
than imposing latency thresholds. A separate #589 regression sequence that
corrupts and restores stage ledgers can still take a conservative complete-
Project preparation path on a subsequent Room edit; this is distinguished
from the clean resident warm-label case and tracked under #586.

### #590: retained editor working-generation validation

The Node-API `validateWorking` entrypoint validates the current unsaved native
Project generation without borrowing or publishing the persistent clean-disk
result. On Linux, the serialized worker first fences the verified resident
source observer. If no tracked physical change or watcher uncertainty is
pending, validation reuses that observed source generation and finishes with
a second watcher fence. A failed fence falls back to the normal full native
source observation and reconciliation; other hosts retain full observation.
This is a read-only validation fast path, not a relaxation of the exact disk
revision checks and source transactions required by patch, Save, and recovery.

Inspected YAML owner baselines now compare against the observer's verified
exact source revisions rather than independently reopening every inspected
file. Room/Map label and description-only working patches preserve their
localization source indexes; validation rechecks that owner while retaining
independent global diagnostics and saved-source navigation. Unsaved Lua/RML/RCSS
overlays maintain a separate last-validated text generation and invalidate
only their source consumers and the relevant shared source analysis. Restoring
the original text withdraws its working diagnostics without changing disk
authority or the CLI's authoritative clean result.

### #598: text-source invalidation matrix

Native `SourceAnalysis` is shared by validation, localization Message tracking,
and the workbench graph. Source ownership determines the record contributors;
managed Message occurrences separately determine whether the localization
generation must be rebuilt. Text-source diagnostics are evaluated after the
retained global diagnostic contribution, so their changes cannot themselves
force unrelated global work.

| Mutation | Semantic record impact | Localization | Text/resource and preview impact |
| --- | --- | --- | --- |
| Lua body or static `import("id")` without managed Messages | Direct source owners; no import-target semantic cascade | Reuse | Recheck text diagnostics; update resource/preview graph edges |
| Lua `Text.msg("key")` / arguments | Direct owners | Reuse Message model | Recheck named-key/argument diagnostics |
| Lua `Text.tr`, plural/select, or incomplete lexical analysis | Direct owners | Rebuild tracked Message inputs or conservatively revalidate | Recheck text diagnostics and preview |
| RML `<script>` or `<link>` target change without managed Messages | Declared Layout owners | Reuse | Re-resolve references without reparsing unchanged linked files |
| RCSS content change without managed Messages | Declared owners | Reuse | Do not reparse unchanged RML; update relevant UI preview |
| Source addition/removal or missing/repaired declaration | Old/new source owners; retain unrelated contributions | Rebuild if managed occurrence or absence cannot be proven | Update unresolved-source diagnostics and resource membership; rerun global stage if the owner's validity flips, since conditional global checks depend on prior validity |
| YAML semantic/i18n change or uncertain source authority | Typed reverse dependents; conservative fallback if uncertain | Rebuild as needed | Invalidate downstream physical input proofs |

The runtime exposes Script Module `import`, not Lua `require` (`package` is
disabled). The native graph already retains static imports, missing targets
and import cycles as resource/preview relationships, not semantic cascades.
Dynamic import targets have no exact edge and must be handled conservatively
by runtime and preview consumers. An RCSS byte change is not equivalent to an
RML `<link>` change: only the latter changes the RML reference. External
portable/bundle and preview stages continue to use their independently
verified physical source dependencies; global-stage reuse is not permission
to reuse a changed runtime resource.

`noveltea-cli-native-certify --validation-generation` tests dirty label,
Lua and RML edits, unchanged working hits, no new source capture on an intact
Linux watcher epoch, and clean-cache byte isolation. The real Node-API worker
suite also checks the working revision, zero recaptures and unchanged diagnostic
output across repeat requests. The runtime Feature Lab is already the input
fixture; no new authored runtime behavior is needed for this editor-only cache.

In a focused Release addon Feature Lab run, three consecutive unsaved label
validations took **1.82, 1.65 and 1.56 ms** (validation alone), rechecking one
record contribution with **zero source captures, file reads and hashes** each.
Patch application was separately measured at approximately **267–431 ms**;
the ~1–2 ms provisional target is therefore not an end-to-end editing latency
claim.

The complete [#590 Release benchmark](cli-performance-baselines/validation-2026-11-01-editor-working.json)
uses the unchanged #577 driver, same Ryzen 7 5700G host, GCC Release
`-O3 -DNDEBUG` CLI and Node-API addon, four fixture sizes and all 83 matching
sample states. Working Room-label validation medians (milliseconds, excluding
patch time) compare as follows:

| Fixture | #577 reference | #589 cumulative | #590 current |
| --- | ---: | ---: | ---: |
| Feature Lab | 94.38 | 29.23 | **1.80** |
| 1 Room | 1.23 | 0.69 | **0.19** |
| 101 Rooms | 7.53 | 3.57 | **0.82** |
| 501 Rooms | 34.08 | 15.42 | **3.91** |

Each #590 dirty-label sample rechecks exactly one record/dependency
contribution and performs **0 source captures, directory enumerations, byte
reads, and content hashes**. All comparable direct/daemon CLI diagnostic
fingerprints agree with the reference; for Feature Lab the warm saved-label
median is **323.31 → 161.87 ms**, with source captures **5 → 1**, directory
enumerations **205 → 0**, byte reads **2,268 → 87** and content hashes
**3,813 → 65**. Those CLI figures include the earlier #582–#589
optimizations and are not an isolated #590 speedup. The 501-Room benchmark
does not meet the provisional 1–2 ms validation target; further scaling work
remains possible without making elapsed time a CI gate.

### #586: retained diagnostic assembly and YAML provenance

The native Project session retains record-local diagnostic contributions and the
post-record Project-wide diagnostic stage independently. For a verified Room
or Map edit that changes only presentation metadata (`label` or `description`)
without invalidating localization, the affected record contribution is
rechecked while the Project-wide stage's raw diagnostics (including
deterministic negative findings) are reused.
Other record families can feed generated localization or Message diagnostics
even through presentation metadata, so they conservatively run the global
stage. Edits to semantic fields or uncertain source evidence take the normal
conservative validation path. Text-only inputs follow the #598 matrix above;
changed source membership still needs its own physical proof. This does **not**
replace the authoritative source watcher, dependency index or CLI output.

The post-record contribution retains diagnostics before YAML navigation is
attached. Per-owner YAML location indexes are keyed by exact saved revision;
changing one YAML source never reparses unrelated YAML solely for navigation.
Unchanged resident validation returns the complete pinned result without
running a diagnostic stage or rebuilding its locations. The original #586
portable import retained the complete result and record contributors but
rebuilt the global stage on invalidation. The subsequent #591 ledger also
restores the global contribution and dependency keys; YAML location indexes
remain RAM-only and are rebuilt lazily when needed.
Source uncertainty cannot authorize use of retained results, and final
publication still requires the independent physical generation proof.

The public disk-validation work profile reports `globalStageExecutions`,
`globalStageReuses`, `diagnosticAssemblies`, and `sourceLocationRebuilds`.
`completeProjectReused`, `completeProjectProjected`, and
`completeProjectSnapshotReads` describe the normalized Project input reused
or updated for downstream font/material preparation. The historical
`endToEnd.fullResultAssemblies` counts full-Project **serialization**, not
the number of records rebuilt, so it must not be used alone as evidence of
whole-Project recomputation.

The reopened #586 follow-up also retains downstream stage projections for
source-proven unchanged generations and presentation-only Room/Map edits. On
all hosts, the native semantic validator's unchanged work or global-contribution
reuse proves that no semantic or localization input changed; the resident owner
reuses its independently watched stage inputs instead of assembling and
JSON-parsing a complete Project. Font and shader stages continue verifying
their own physical evidence and final source-generation fences are unchanged.
Missing source evidence, other semantic edits, and cold/direct admissions
fall back to normal preparation. Reliable inotify, NTFS USN or FSEvents
coverage permits cheap publication fences; unsupported or unreliable
monitoring requires a complete exact physical source observation before
reusing the same retained projections. Changed portable/notice paths revoke
their stages even when size and mtime have been restored.
`retainedStageProjections` identifies this
path. `endToEnd.completeProjectPreparations`,
`completeProjectPhysicalProjections`, `completeProjectSerializationMicros`,
and `completeProjectBytesSerialized` distinguish complete preparation calls,
physical contributor projection, JSON serialization time, and bytes. All are
zero for a proven retained-stage edit; `completeProjectProjected` alone does
not prove that a complete JSON result was avoided.

The separate [reopened #586 Release profile](cli-performance-baselines/validation-2026-11-01-586-reopened.json)
uses the same reference host, 83-sample #577 workload, Release CLI and
Release Node-API addon, cache protocol, and diagnostic fingerprints. Warm
saved-label medians in milliseconds are **#577 baseline → #594 preceding
certification → reopened #586**: Feature Lab **323.31 → 207.89 → 118.13**,
1 Room **13.17 → 10.47 → 9.81**, 101 Rooms **45.22 → 26.11 → 20.70**, and
501 Rooms **167.99 → 89.74 → 68.47**. Unchanged warm medians are respectively
**328.37 → 199.75 → 116.93**, **13.05 → 9.14 → 9.73**,
**38.86 → 25.55 → 19.01**, and **152.07 → 107.82 → 60.03**. All 67
comparable public diagnostic fingerprints match the preceding certification.
Every sampled Linux warm saved-label edit reused retained stage projections
with **zero** complete preparation calls, physical projections, complete
Project serialization bytes/time, or portable source rechecks; a cold first
validation still performs full preparation. These end-to-end timings reflect
all changes since the fixed #577 baseline and are not CI latency thresholds.
Native Windows and macOS performance/certification is not established by
these Linux measurements. The retained-stage eligibility and final source
fence now use the platform-independent source authority, with full exact-scan
fallback. Native host CI must still confirm work counters, source-race
behavior, and unsupported-filesystem paths.

The [#586 matched Release comparison](cli-performance-baselines/validation-2026-10-31-retained-diagnostics.json)
records 67/67 matching diagnostic fingerprints (from 83 total samples, 16
editor work-only) against the untouched #577 baseline, Release CLI/addon
identities, medians, and the new stage and source
work counters. It includes the cumulative effects of #582–#585; no latency
gain in the combined comparison is attributed exclusively to #586.

### #587: independent localization and font-coverage reuse

The public disk owner retains the complete native localization/Message font
input projection only while its resident semantic contributor generation is
unchanged, or a verified Room/Map presentation-only edit reuses the global
diagnostic stage. It drops this projection even on validation requests that
do **not** ask for font inputs if they advance relevant semantic inputs, so a
later request cannot reuse a stale localization generation. The editor's
working source projection and the cold/direct public validation authority
remain unchanged.

The native font-coverage tool retains a bounded result for each distinct
locale, keyed by the complete effective Message text, source provenance,
font stack, locale support policy, and exact font file identities. Project
fonts and the system fallback are resolved under their respective contained
roots and fingerprinted by byte content (XXH3-128), not size/mtime alone.
Missing glyphs and an absent fallback font are deterministic negative results
that can be reused and revoked when their input or physical font changes.
Other I/O uncertainty is not admitted as cached proof. On Linux, a resident
Project session may retain a previously byte-hashed referenced font while the
same Project watcher epoch certifies its physical Asset path. That proof is
**session-local**, never trusted from an offline ledger or a public JSON hint.
The first visit still establishes the exact hash; later covered visits reuse it
without reopening the file. A source write, watcher loss, or session readmission
revokes the proof. Untracked, aliased, and unsafe Project font paths continue
to receive independent byte checks. On platforms without the native watcher,
all Project fonts retain conservative physical verification.

The system fallback is outside the Project watcher. On Linux it has an
independent inotify watch on both the font inode and parent directory, with a
fresh stat/path check for every use. File modification, replacement, lost
watch coverage, or metadata change revokes its hash. If those watches cannot
be installed, the tool hashes the font on each request instead. In all cases,
the post-coverage check retains physical race detection; it does not need to
rehash unchanged covered fonts. The independent public source-generation
fence and pre/post Asset digest proofs are still mandatory.

The same resident native owner runs coverage once for its missed locales and
returns the canonical diagnostics to the public CLI. The CLI applies its
existing presentation, severity, ordering, and exit policy; it does not
launch a second TextEngine for an already-prepared generation. Instrumentation
distinguishes `fontInputReuses`, `fontCoverageRuns` (number of recomputed
locales), `fontCoverageReusedLocales`, and the existing
`endToEnd.fontPreparations`, `endToEnd.localizationChecks`, and actual
`endToEnd.fontProofReads`/`fontBytesHashed`. Zero coverage executions alone
still do **not** prove that physical font-byte verification was avoided; the
font proof counters and `fontCoverageMicros` must confirm it.

The [#587 matched Release comparison](cli-performance-baselines/validation-2026-10-31-localization-font.json)
retains the original #577 baseline, records the Release CLI/addon and harness
identities, and matches all 67/67 public diagnostic fingerprints from 83
samples. Feature Lab warm saved-label validation is 212.17 ms versus 323.31 ms
in #577, with no localization projection preparation or glyph coverage work;
`fr` and its descendant `fr-CA` do still rerun coverage when their inherited
translation text changes. The benchmark includes the cumulative changes from
#582 onward; it does not isolate #587's individual latency contribution.

#### #587 reopened: watched font-byte proof correction (2026-11-01)

The reopened audit measured **42,997 µs** median `fontCoverageMicros`, six
`fontProofReads`/`fontProofHashes`, and **14,269,656 bytes** read and hashed on
each unchanged-font Feature Lab Room-label edit, despite zero shaped locales.
The corrected Linux resident owner instead reuses exact font-content proofs
within the fenced Project watcher epoch, and tracks the out-of-Project system
fallback with a separate fail-closed file-and-directory watcher. The final
Release run shows **0 font proof reads, 0 font proof hashes, 0 font bytes read,
and 0 font bytes hashed** on warm saved-label edits, with all five locales
reused, zero locale shaping, and **16,340 µs** median cached
`fontCoverageMicros`. The remaining stage cost includes source/path checks,
request serialization, fingerprint selection, and cached-result assembly; it
is not reported as zero latency or zero total Project Asset proof work.

The independent [#587 correction comparison](cli-performance-baselines/validation-2026-11-01-font-proof.json)
uses the same Release CLI/Release Node-API benchmark harness and reference
machine as the committed [#577 baseline](cli-performance-baselines/validation-2026-10-31-release.json).
All **67/67** comparable diagnostic fingerprints match; neither the baseline
nor its cache fixtures were modified.

| Fixture | #577 warm saved-label median | Correction median | #577 cold / correction cold | #577 cached restart / correction cached restart |
|---|---:|---:|---:|---:|
| Feature Lab | 323.31 ms | 185.71 ms | 3,440.47 / 3,073.54 ms | 2,930.01 / 554.88 ms |
| 1 Room | 13.17 ms | 10.06 ms | 86.09 / 102.09 ms | 104.34 / 100.64 ms |
| 101 Rooms | 45.22 ms | 25.80 ms | 205.17 / 183.20 ms | 197.95 / 127.68 ms |
| 501 Rooms | 167.99 ms | 92.02 ms | 595.43 / 539.28 ms | 587.69 / 255.14 ms |

Feature Lab warm work counters versus the original #577 baseline: resident
source captures **3 → 1**, directory enumerations **205 → 0**, instrumented
file-byte-read operations **2,268 → 232**, content-hash operations **3,813 →
187**, semantic record rechecks **1 → 1**, `fontPreparations` **1 → 0**,
`fontCoverageRuns` **1 → 0**, Material/shader preparations **13 → 0**, and
shader compiler runs **1 → 0**. The older #577 baseline predates the new
byte-size and font timing counters, so its missing metrics are *not* treated
as measured zero. The reopened audit's instrumented six font proofs and
14.27 MB provide the separate same-build pre-correction work reference. These
baseline-to-current elapsed-time and aggregate-work differences include other
#576 optimization tickets; they must not be credited solely to this correction.

The updated public incremental certification additionally writes a referenced
Feature Lab font, restores its original mtime and size, requires renewed font
proof work and uncached/direct diagnostic parity, then restores its bytes and
requires the original diagnostics to return. Font-coverage CTests cover system
fallback loss/recovery, same-size/restored-mtime edits, locale-specific
invalidation, and negative glyph results; native Project tests cover watcher
loss and recovery. The independent final source-generation proof is unchanged.

### #582: watcher-backed native Project source inventory

Linux resident `SourceAuthority` now arms inotify coverage during cold discovery,
retains direct directory memberships and immutable verified source bytes/revisions/
parsed YAML, and drains watcher invalidations before each observation. An
unchanged, covered request uses the resident inventory without filesystem tree
enumeration, source byte reads, or source rehashing. Reported file paths are
re-read even if their size and mtime match the retained metadata. Added,
removed, renamed, and newly nested sources update the affected membership;
new directories are watched before enumeration. Changed Asset YAML also
refreshes its referenced binary source membership without reading unrelated
binary files.

If coverage is lost (including inotify overflow or a replaced watched
directory), authority is revoked until a full source readmission succeeds.
Linux watches include write-time `IN_MODIFY` notifications, not only close-write,
so a writer that flushes while retaining an open descriptor cannot publish an
unchanged generation. For source files admitted through in-root **file symlinks**,
the lexical parent watcher cannot guarantee coverage of an untracked resolved
target directory. Those aliases therefore use conservative exact target-byte
reproof on each observation and publication fence; changes invalidate the
pinned generation even without a lexical inotify event. Referenced binary
Asset aliases use the same conservative exact-byte evidence. This exceptional
path trades symlink-target IO for correctness without imposing it on ordinary
file sources.
Symlink changes, cycles and paths escaping the canonical Project root fail
closed rather than reusing cached evidence. Platforms without native watcher
coverage still perform full observations. The healthy-watcher policy
intentionally does **not** detect unreported equal-size, restored-mtime changes
on every request. Transaction compare-and-swap, root containment checks, and
exact Asset/bundle publication proofs are **independent** of this source
inventory cache; watcher evidence never substitutes for a write precondition.
The performance counter `sourceCaptures` continues to count observation calls,
including warm captures; the avoided work appears in `directoryEnumerations`,
`fileByteReads`, `contentHashes`, and parser counters. Other validation and
final-publication phases may still read/hash sources independently.

### #583: one pinned generation across public validation

The resident native CLI owner now starts with one watcher-backed observation
and pins that generation for semantic validation, clean-cache admission,
preparation, and source-generation assembly. The previously observed source
authority is reused by cache admission instead of making another physical
capture. Exact Asset revisions proven at admission are carried into preparation,
without rereading all Asset bytes. Linux checks the watched source epoch before
and after preparation and final publication, with **no new directory inventory
or `SourceAuthority::capture` calls**. New tracked notifications, watcher loss,
root replacement, or a mismatched final generation deny publication. Other
platforms retain conservative full source observations when native coverage
is unavailable.

The public CLI's **final** independent proof still rehashes referenced binary
Asset bytes and checks containment: a same-size, restored-mtime binary edit
between preparation and publication cannot reuse the prior result even if its
native event has not yet arrived. The watcher epoch is likewise fenced around
that exact proof, so edits during hashing cannot silently publish stale
diagnostics. The owner stays scoped to one canonical Project per daemon
process; `--no-daemon` uses the same validation contract for its short-lived
owner. Source transactions and publication security checks remain separate
from the cached semantic evidence. This optimization changes internal work
counters, not CLI diagnostics, source-generation identity, or cache schema.

#### #583 reference-machine certification (2026-10-31)

The separate [pinned-generation result](cli-performance-baselines/validation-2026-10-31-pinned-generation.json)
records all **83 samples** against the unmodified #577 benchmark harness with
the clean implementation commit `ed488efc`, Release native CLI and Release
Node-API addon. The machine (Ryzen 7 5700G), tool versions, cache/fixture
conditions, compiler flags, and harness SHA-256 match the pre-optimization
[#577 baseline](cli-performance-baselines/validation-2026-10-31-release.json) and
[#582 result](cli-performance-baselines/validation-2026-10-31-watcher-backed.json).
All **83 diagnostic fingerprints match both**; semantic recheck counts,
dependent font/shader preparation invocations, and final-generation-proof
counts also agree. All times are milliseconds, median of the repeated cases.

| Project | Unchanged resident, #582 → #583 | Warm saved label, #582 → #583 | `--no-daemon`, #582 → #583 |
|---|---:|---:|---:|
| Feature Lab | 220.1 → 210.2 | 233.1 → 218.8 | 2,555.7 → 2,542.8 |
| 1 Room | 10.2 → 9.9 | 11.9 → 11.0 | 81.9 → 79.8 |
| 101 Rooms | 30.8 → 28.8 | 31.3 → 30.4 | 161.4 → 178.2 |
| 501 Rooms | 117.7 → 110.8 | 118.9 → 126.3 | 522.8 → 497.1 |

Feature Lab **warm saved label** now performs **one** end-to-end source
capture instead of five (and still one record recheck), with **zero**
directory enumerations in both #582 and #583. **Unchanged resident** drops
from four captures to **one**, with zero record rechecks. Cold Feature Lab
also drops from six captures to **one**. All matching Feature Lab byte-read
and hash counters remain unchanged: the final binary Asset proof is still
independently performed. The warm saved label has **419** instrumented byte
reads and **1,964** content hashes in both results, with one font coverage,
shader compile, and final-generation proof invocation. Relative to the
original #577 baseline, the same warm label went from **205 directory
enumerations to zero**, **five captures to one**, 2,268 reads to 419, and
3,813 hashes to 1,964.

The 501-Room warm-label case likewise falls from five to one capture with
zero enumerations, five reads, seven hashes and one record recheck in both
#582 and #583. Editor in-memory measurements and work counters are unchanged
by this public-CLI-specific optimization. Median latencies fluctuate in
either direction, especially for small Projects and cold restarts; reduced
capture calls are the deterministically verified improvement, not a time
budget or a claim of uniformly faster requests. Source-gen fences still
perform independent exact binary checks and fail closed on uncertainty.

#### #582/#583 watcher correctness review follow-up (2026-10-31)

Commit `95ec9f47` corrects the open-writer and file-symlink notification gaps:
Linux invalidates on `IN_MODIFY` before the writer closes the descriptor, and
contained file-symlink sources whose resolved targets may be unwatched are
conservatively reproven at observation and publication fences. Focused native
regressions cover a flushed but still-open Lua writer, an altered target in an
untracked directory, absent target creation, and lexical symlink deletion.

The separate [watcher review result](cli-performance-baselines/validation-2026-10-31-watcher-review-fix.json)
contains all **83 samples**, measured with Release CLI and Node-API addon on
the same Ryzen 7 5700G reference host using the unchanged harness SHA-256,
build flags and fixture/cache conditions as #583. **All 83 diagnostic digests
match** the pre-fix pinned-generation run. Across every comparable sample,
source captures, directory enumerations, byte reads, hashes, semantic rechecks,
font/shader preparation invocations, and final proof counts also match. Feature
Lab's saved Room-label median changes from **218.8 to 219.1 ms** (one capture,
zero tree enumerations, one semantic recheck in both); unchanged-resident time
is **210.2 to 213.6 ms** (one capture, zero enumerations, no semantic rechecks).
The 501-Room saved-label median is **126.3 to 109.8 ms** (one capture, zero
enumerations, five reads, seven hashes and one record recheck in both).
These timings are informational. The standard fixtures have no newly introduced
file-symlink aliases; conservative reproof applies to such aliases specifically,
and their correctness is certified independently of the benchmark.

#### #582 reference-machine certification (2026-10-31)

The separate [watcher-backed result](cli-performance-baselines/validation-2026-10-31-watcher-backed.json)
contains all **83 samples** from the unchanged #577 harness, with a clean source
commit `04cfc4c9`, Release native CLI and Release Node-API addon. The reference
Ryzen 7 5700G machine, OS/tool versions, fixture/cache conditions, build flags,
and harness SHA-256 agree with the [#577 baseline](cli-performance-baselines/validation-2026-10-31-release.json).
Every comparable sample's **diagnostic digest matches**; semantic recheck counts,
source-capture counts, and font/shader/final-generation stage invocation counts
also remain unchanged. All timings below are request milliseconds, using medians
for repeated states; editor timing excludes patch application.

| Project | Unchanged resident, #577 → #582 | Warm saved label, #577 → #582 | Editor unsaved label, #577 → #582 |
|---|---:|---:|---:|
| Feature Lab | 328.4 → 220.1 | 323.3 → 233.1 | 94.4 → 68.2 |
| 1 Room | 13.1 → 10.2 | 13.2 → 11.9 | 1.2 → 0.7 |
| 101 Rooms | 38.9 → 30.8 | 45.2 → 31.3 | 7.5 → 3.5 |
| 501 Rooms | 152.1 → 117.7 | 168.0 → 118.9 | 34.1 → 15.0 |

Feature Lab **unchanged resident** work fell from 164 to **0** directory
enumerations, 1,847 to **367** instrumented file reads, and 3,337 to **1,857**
hash calls (four source captures, zero record rechecks, and one font coverage,
shader compile and final-generation proof in both runs). Its **warm saved label**
fell from 205 to **0** enumerations, 2,268 to **419** reads and 3,813 to
**1,964** hashes (five captures and one record recheck in both runs).
For **501 Rooms**, unchanged resident work fell from 24 to **0** enumerations,
2,047 to **3** reads and 2,048 to **4** hashes. Its warm label change fell from
30 to **0** enumerations, 2,559 to **5** reads and 2,561 to **7** hashes;
semantic work remains one record recheck. The editor's 501-Room in-memory
validation fell from 12 to **0** enumerations, 1,024 to **2** reads and 1,023
to **1** hash, still with two source captures.

Cold admission also avoids repeated *inner* captures' physical tree work:
Feature Lab cold-start enumerations fell 246 → **41**, reads 3,333 → **1,483**
and hash calls 4,766 → **2,916**, with the same 306 record rechecks and six
source captures. The one-room cold-start latency increased from 86 to 102 ms;
the optimization is not a universal cold-latency improvement. The #577-to-#582
time differences also include the intervening #579 source-hash optimization:
against the separate [post-#579 reference](cli-performance-baselines/validation-2026-10-31-xxh3-128.json),
Feature Lab unchanged-resident time is 247.2 → **220.1** ms and 501-Room
unchanged-resident time is 157.7 → **117.7** ms. These measurements describe
end-to-end work, not a new authorization or source-revision proof contract.

### #577: end-to-end native validation work counters and reproducible baselines

Validation counters are opt-in and observational, not authorization evidence, cache keys,
or timing thresholds. Set `NOVELTEA_VALIDATION_WORK_PROFILE=1` on the native CLI.
JSON `noveltea validate` then includes `validationWork`; without the environment variable
the existing public JSON diagnostic/exit-code contract is unchanged. The profiler deliberately
disables the broker's exact-result shortcut for its requests so the native resident validator
actually runs; **do not compare these timings to normal broker-cache hits**.

`validationWork.endToEnd` accumulates work from native disk validation and its final
source-generation proof. `sourceCaptures` counts actual `SourceAuthority::capture`
invocations; `directoryEnumerations` counts calls initiating enumerations; and
`statReadlinkCalls` records the instrumented containment/type checks (not every kernel
`stat`/ `readlink` across the CLI). `fileByteReads` counts instrumented exact-file read
attempts, including cache/proof reads; `contentHashes` counts calls to the authoritative
`exact_source_revision` function, not bytes hashed or hashes in third-party code.
`parsedYaml` counts actual decoder calls after its decode-cache short circuit.
`parsedLua`, `parsedRml` and `parsedRcss` count native text analyzer calls, not
runtime compiler parses. `recordContributions`, `dependencyContributions`, and
`localizationChecks` report the native validator's rechecked/rebuilt semantic work.
`fontPreparations`, `materialShaderPreparations`, `portableSourceChecks` and
`fullResultAssemblies` cover corresponding preflight/projection stages; the
top-level `fontCoverageRuns`, `shaderCompileRuns` and `finalGenerationProofs`
count additional CLI stages. Zeros mean no instrumented work in that phase,
not proof that no downstream caller did any related work.

Native editor Node-API `validateWorking` returns `work` counters and `validateClean`
returns `work.endToEnd`, retaining their existing semantic work fields.
Counters are request-scoped and thread-local, so they cannot accumulate across
successive requests or cause a saved/working Project to share cache authority.

The reopened #577 adds physical font fingerprint reads/hashes
(`fontProofReads` / `fontProofHashes`), font asset reads (`fontAssetReads`),
shader output and engine dependency proof reads/hashes
(`shaderProofReads` / `shaderProofHashes`), native
`generationAssetProofReads` / `generationAssetProofHashes` and
`generationTextProofReads` for final-generation bytes,
`sourceGenerationFences`, `diskSafetyChecks`, stage ledger construction and validation response
serialization counts. These can be nonzero with zero font coverage runs or
shader compiler runs: reuse still performs physical source integrity proofs.
They count operations, not bytes, elapsed time or every syscall. In particular,
the native source-generation fences are **not** broker exact-result proofs;
profiled public requests bypass the broker's exact-result shortcut entirely.

The end-to-end counters also include `sessionValidationMicros`,
`fontCoverageMicros`, `shaderValidationMicros`, `sourceGenerationMicros`,
`diskSafetyMicros` and `stageLedgerMicros`. CLI profiling adds `nativeRequestMicros` and
`finalProofRequestMicros` around the two daemon requests. These overlapping
durations are diagnostic observations, not additive accounting or CI timing
gates. The benchmark harness writes the stage times as milliseconds alongside
the existing per-sample workload and diagnostic fingerprints.

Build with `NOVELTEA_ENABLE_VALIDATION_COUNTERS=ON` (default) to include
private, enum-indexed instrumentation in the native session, public CLI/daemon
and editor Node-API addon. With `OFF`, recording methods, TLS activation and
instrumentation-specific JSON are compiled out, not merely runtime-disabled.
Semantic work accounting and all cache/authorization checks are unaffected.
The public `NOVELTEA_VALIDATION_WORK_PROFILE=1` runtime request reports
`VALIDATION_PROFILE_UNAVAILABLE` when the build disables counters; unprofiled
CLI diagnostics and exit behavior remain unchanged regardless of build mode.

### Reopened #577: measured physical work (November 1, 2026)

Reproduced on **dev-lawdeep** (AMD Ryzen 7 5700G, 16 logical CPUs, Linux
6.1.0-35-amd64), Release `-O3` CLI and Release Node-API addon, against
`33c51b0` plus the in-progress #577 instrumentation changes. The complete
disposable-fixture run (per-sample counter payloads, digest parity, compiler and
machine identity) was saved to the local build artifact
`build/reports/validation-2026-11-01-577-complete.json`; the harness source is
`tests/native_cli/validation_performance.py`. Regenerate with:

```sh
python3 tests/native_cli/validation_performance.py \
  build/linux-authoring-release/tools/editor_tool/native-cli/noveltea . \
  --machine dev-lawdeep-release \
  --output build/reports/validation-2026-11-01-577-complete.json
```

| Disposable Project | Warm saved-label median | Font coverage stage | Session validation stage | Stage ledger stage |
|---|---:|---:|---:|---:|
| Feature Lab | 203.70 ms | 41.58 ms | 24.87 ms | 15.08 ms |
| 1 Room | 10.42 ms | 0.79 ms | 0.77 ms | 0.03 ms |
| 101 Rooms | 26.42 ms | 1.02 ms | 2.07 ms | 0.32 ms |
| 501 Rooms | 91.47 ms | 2.69 ms | 9.69 ms | 1.41 ms |

The stage values above are from a representative saved-label sample, whereas
the wall times are medians of all saved-label samples. They should not be
summed or interpreted as an exclusive cost breakdown. The Feature Lab sample
counted **238 instrumented byte reads, 168 hashes, six font proof reads, 70
shader proof reads, 25 binary Asset generation proof reads, 48 shader output
proofs, four native source fences, and two physical disk-safety checks**.
Font locale executions and shader compilations were both **zero**. Thus the
original semantic-only #577 measurements had materially understated reused
physical work. The Feature Lab median remains far above #576's optimization
target; the counters expose work but do not themselves eliminate it.

### #577 reviewer follow-up: broker, byte volume and publication stages

The broker's source-authority observations run in a separate process, so
`validationWork.brokerAuthority` reports **the two observations bracketing
each profiled owner validation** separately from native `endToEnd` counters.
It includes `brokerAuthorityObservations`, `brokerAuthorityMicros`,
directory enumerations, stat/readlink checks, read and hash operations,
and bytes. This is per-request evidence, not a delta of global broker counters;
concurrent owners cannot contaminate it. Profiled requests still bypass the
broker exact-result shortcut; normal unprofiled shortcuts are unchanged.

`fileBytesRead` and `contentBytesHashed` measure successfully consumed
bytes at instrumented native read/hash sites alongside their existing
operation counts. `fontBytesRead`/`fontBytesHashed`,
`shaderBytesRead`/`shaderBytesHashed`, and
`generationAssetBytesRead`/`generationAssetBytesHashed` disaggregate
physical proof volume. These are **not** OS syscall counts or a guarantee of
complete third-party I/O coverage; broker byte counts are separate.

The added timing fields `completeProjectPreparationMicros`,
`portableInputPreparationMicros`, `portableSourceValidationMicros`,
`noticeInputPreparationMicros`, `noticeValidationMicros`,
`stageLedgerConstructionMicros`, `stageLedgerJsonSerializationMicros`,
and `deferredPublicationMicros` separately measure preparation,
serialization, and actual deferred-publication attempts
(`deferredPublications`). `stageLedgerMicros` remains for compatibility.
`validationResponseSerializationMicros` measures the first complete JSON
serialization; instrumentation needs a second pass to include that elapsed
measurement within its own response. Durations can overlap and are not timing
thresholds. No cache-authority or diagnostic behavior depends on these values.

The Release benchmark at
`build/reports/validation-2026-11-01-577-broker-and-bytes.json` uses the
existing reproducible `tests/native_cli/validation_performance.py` harness.
The matched dev-lawdeep Release run (AMD Ryzen 7 5700G, 16 logical CPUs;
`e62929fa` plus this uncommitted follow-up) recorded:

| Project | Warm saved-label median | Broker observations (sample) | Native bytes read (sample) | Native bytes hashed (sample) |
|---|---:|---:|---:|---:|
| Feature Lab | 208.28 ms | 2 / 16.46 ms | 32,203,785 | 32,295,275 |
| 1 Room | 11.10 ms | 2 / 0.63 ms | 280,102 | 284,000 |
| 101 Rooms | 27.16 ms | 2 / 3.85 ms | 280,102 | 311,560 |
| 501 Rooms | 93.89 ms | 2 / 16.27 ms | 280,102 | 423,560 |

For a representative Feature Lab saved-label sample, the measured native
stages include roughly 9.6 ms complete-Project preparation, 14.7 ms ledger
construction, 6.8 ms ledger JSON serialization, and 0.6 ms deferred
publication. In that sample, approximately 14.27 MB were font bytes and
8.90 MB were binary Asset generation proofs; no glyph coverage or shader
compilations ran. These values illustrate physical work even on semantic
cache hits, **not** a measured performance improvement attributable to the
instrumentation.

The improved `tests/native_cli/validation_counter_modes.py` certifies Release
ON/OFF CLI and native addon behavior for valid/invalid Projects, cold/direct
and warm daemon calls, broker measurement, public JSON/exit parity, editor
working validation, and optimized no-op OFF codegen. It reports timings but
never asserts machine-specific speed thresholds. Feature Lab and the
1/101/501-record fixtures remain the acceptance workloads.

### Authoritative pre-optimization baseline: Linux Release (#577)

Future #576 optimization tickets should compare against the **complete, machine-readable**
baseline at [validation-2026-10-31-release.json](cli-performance-baselines/validation-2026-10-31-release.json).
This dataset was measured on the reference Linux machine planned for the follow-up work,
with an AMD Ryzen 7 5700G (16 logical CPUs), **Release** CLI and **Release** native
Node-API addon. The JSON preserves every operation's latency, complete work-counter payload,
diagnostic fingerprint, source commit, executable SHA-256, compiler flags, CMake build directories,
CPU/kernel/tool versions and cache policy. In addition to the original scenarios, it repeats
unchanged resident validations and cached/uncached daemon restarts three times each, and
measures three `--no-daemon` requests per fixture (after the final uncached daemon restart
has populated the disk cache). It is evidence, not a latency budget.

The measured times below are in milliseconds. Cold-start is one sample per Project; all other
columns are medians of three samples. The editor column is the native working validation
time **excluding patch application** (which is recorded separately in JSON).

| Project | Uncached start | Unchanged resident | Warm saved label | Cached restart | Uncached restart | `--no-daemon` | Editor unsaved label |
|---|---:|---:|---:|---:|---:|---:|---:|
| Feature Lab | 3,440 | 328 | 323 | 2,930 | 3,334 | 2,632 | 94 |
| 1 Room | 86 | 13 | 13 | 104 | 105 | 83 | 1 |
| 101 Rooms | 205 | 39 | 45 | 198 | 196 | 169 | 8 |
| 501 Rooms | 595 | 152 | 168 | 588 | 648 | 627 | 34 |

The final baseline contains **83 complete samples** across the four fixtures, measured with
a clean committed harness (identified by the artifact's source commit). The Feature Lab unchanged resident calls rechecked
zero records while still performing four source captures, 164 directory enumerations,
1,847 instrumented file reads and 3,337 authoritative hash calls. Warm label changes
rechecked one record but still performed five captures, 205 enumerations, 2,268 reads and
3,813 hashes. This distinguishes the true end-to-end work bottleneck from semantic
incrementality, and gives #583–#594 stable baseline counters to reduce.

Reproduce the baseline on the reference Linux machine (or rerun after each optimization using the same
machine/configuration) with the pinned source revision and dependencies:

```bash
cmake --build build/linux-authoring-release --target noveltea-native-cli
cmake --build build/native-authoring-host --target noveltea-authoring-node
python3 tests/native_cli/validation_performance.py \
  build/linux-authoring-release/tools/editor_tool/native-cli/noveltea . \
  --machine reference-linux \
  --output docs/editor/cli-performance-baselines/validation-2026-10-31-release.json
```

For subsequent tickets, write a **new dated baseline file** instead of overwriting the original.
Compare scenario-level medians and all work counters, including file reads, hashes, source captures,
semantic rechecks, preparatory stages, and diagnostic fingerprints. Only compare latency on the
same machine and optimization level; changed diagnostic fingerprints require semantic investigation,
not an unqualified performance win. With profiling enabled, the broker's exact-result shortcut
is disabled, so unchanged resident results represent actual native validation work rather than
the fastest normal-public-CLI cache path.

### #579: XXH3-128 source-revision comparison (2026-10-31)

The separate [post-cutover Release result](cli-performance-baselines/validation-2026-10-31-xxh3-128.json)
uses the **unchanged #577 harness**, the same Ryzen 7 5700G reference Linux machine,
Release CLI and Release Node-API addon, equivalent temporary fixtures/cache conditions,
and all **83 samples**. The original pre-optimization baseline remains untouched.
The dataset identifies implementation commit `8fe2a379`; the native algorithm
changes were committed before capture so `workingTreeModified` is false.

| Project | Unchanged resident, before → after | Warm saved label, before → after | Editor unsaved label, before → after |
|---|---:|---:|---:|
| Feature Lab | 328 → 247 ms | 323 → 268 ms | 94 → 85 ms |
| 1 Room | 13.1 → 11.4 ms | 13.2 → 15.0 ms | 1.2 → 1.2 ms |
| 101 Rooms | 38.9 → 36.6 ms | 45.2 → 43.4 ms | 7.5 → 7.2 ms |
| 501 Rooms | 152.1 → 157.7 ms | 168.0 → 170.4 ms | 34.1 → 32.9 ms |

These are medians of the same repeated request states, excluding editor patch time.
**All matching diagnostic fingerprints agree** across both datasets. For Feature Lab,
unchanged-resident work is still **2 top-level source captures** (4 end-to-end),
**164 directory enumerations**, **1,847 file-byte reads**, **3,337 content-hash calls**,
**0 records rechecked**, and **1 each** font coverage, shader compile and final-generation
proof. Warm saved label remains **3 top-level captures** (5 end-to-end), **205
enumerations**, **2,268 byte reads**, **3,813 hash calls**, **1 record rechecked**,
and the same downstream stages. The remaining fixtures likewise have generally
unchanged work counts (one small unchanged-resident cache sample differs).
This cutover changes the *cost per source hash*, not the frequency of captures,
rechecks or other downstream stages; those reductions belong to later tickets.
Timings vary, with regressions for some small fixtures and 501-Room requests;
these measurements are **informational, never CI stopwatch thresholds**.

### #584: typed dependency contribution certification (2026-10-31)

The [typed-dependency Release dataset](cli-performance-baselines/validation-2026-10-31-typed-dependencies.json)
was captured at implementation commit `d02a9b9e` on the same Ryzen 7 5700G
reference Linux machine, with Release CLI and Release Node-API addon, the
unchanged #577 benchmark harness, and **83 samples** under matching fixture,
cache and profiler settings. The source tree was clean. All 83 corresponding
public CLI diagnostic fingerprints agree with the original #577 baseline.

| Project | Unchanged resident, #577 → #584 | Warm saved label, #577 → #584 | Editor unsaved label, #577 → #584 |
|---|---:|---:|---:|
| Feature Lab | 328 → 211 ms | 323 → 218 ms | 94 → 29 ms |
| 1 Room | 13.1 → 11.0 ms | 13.2 → 11.5 ms | 1.2 → 0.9 ms |
| 101 Rooms | 38.9 → 28.5 ms | 45.2 → 30.7 ms | 7.5 → 3.5 ms |
| 501 Rooms | 152 → 112 ms | 168 → 110 ms | 34.1 → 16.1 ms |

These are **cumulative #577→#584 results**, including improvements from the
preceding watcher, source-hash and pinned-generation tickets; they **do not**
isolate the marginal performance benefit of #584. The 1-Room uncached start
increased from 86 ms to 101 ms; single-sample cold-start timings are not a
gating threshold. The original baseline remains unchanged.

For Feature Lab warm saved-label validation, semantic contributions are still
**1 rechecked / 305 retained**, with 1 dependency-index rebuild. End-to-end
source captures are 5 → 1, directory enumerations 205 → 0, byte reads
2,268 → 419 and content hashes 3,813 → 1,964. Unchanged resident checks still
recheck **0** contributions, with byte reads 1,847 → 367 and hashes
3,337 → 1,857. The dependent font and shader stages remain at **1 invocation
each**, and the final-generation proof also runs once; these stages have not
been eliminated. For 501 Rooms the warm edit still rechecks **1** contribution
and retains **508**, while byte reads fall from 2,559 to 5 and hashes from
2,561 to 7. The working editor's Feature Lab unsaved-label counter drops
from 106 to 1 record contribution with identical diagnostic fingerprints.

The additional #584 Project-session certification exercises unrelated target
fields, consumed target fields, missing/restored records, old/new rewired edges
and fresh-versus-warm diagnostic **ordering and source coordinates**. Profiled
public CLI work may include `semanticFallbackReasons` for shared inputs and
conservative subsystems; these are non-authoritative work explanations, not
new user-facing diagnostic findings.

### Historical Debug baseline (not comparable to the Release baseline)

The first instrumented baseline was measured on **a different machine** with a **Debug CLI**
and a Release addon. It is retained only as historical evidence, not the baseline for #578–#594.

To reproduce that older Debug experiment from a Linux host with the pinned development dependencies:

```bash
cmake --build --preset linux-debug --target noveltea-native-cli
node editor/scripts/build-native-authoring-addon.mjs --addon-only
python3 tests/native_cli/validation_performance.py \
  build/linux-debug/tools/editor_tool/native-cli/noveltea .
```

The harness copies Feature Lab, then creates disposable 1/101/501-Room Projects.
For each it records uncached start, unchanged resident, three warm saved-label
edits, daemon restart with native disk cache, daemon restart after clearing the
native disk cache, and editor-side unchanged plus three *unsaved* in-memory label
edits through the real Node-API binding. Feature Lab additionally exercises
three warm Lua edits. All mutations, cache clearing, daemon runs, and editor
patches use temporary Projects: the tracked fixtures and running editor are
untouched. The JSON-lines output contains the source commit, working-tree state,
executable paths and independently discovered CMake configurations for CLI and
addon, cache state, individual operation latency and work. Build the
CLI and addon from the same source revision; keep CPU, filesystem, compiler
optimization level and fixture size constant when comparing like-for-like
measurements.
Do not check wall-clock thresholds into CI.

That initial instrumented Linux baseline (commit
`c81eb346e` plus the working changes for #577) used a **Debug CLI** and
**Release Node-API addon** and produced the following measurements in milliseconds. All changed values are medians of three label
edits, editor values are *validation time only* (patch time is reported
separately in the JSON-lines output).

| Project | Uncached CLI | Unchanged resident | Warm saved label | Cached restart | Uncached restart | Editor unsaved label |
|---|---:|---:|---:|---:|---:|---:|
| Feature Lab | 14,335 | 955 | 1,003 | 12,475 | 13,898 | 60 |
| 1 Room | 308 | 33 | 31 | 310 | 312 | 1 |
| 101 Rooms | 693 | 102 | 110 | 684 | 682 | 4 |
| 501 Rooms | 2,227 | 387 | 406 | 2,186 | 2,239 | 19 |

Feature Lab's warm saved-label request rechecked **one of 306** records but
still reported **five captures, 205 directory enumerations, 2,268 file-byte
reads and 3,813 authoritative hash calls**. The unchanged resident request
rechecked **zero records** but still reported **four captures, 164
enumerations and 3,337 hashes**. Unsaved editor validation itself still
observed two source captures. These instrumented CLI Debug measurements are
*not* comparable to earlier uninstrumented Release CLI latency tables; Debug
profiling also increases observable overhead. Editor and CLI measurements use
**different build configurations** and must not be interpreted as a direct
throughput comparison.

Certifications assert semantic diagnostics and structural work properties
rather than timing: unchanged requests have zero rechecked records yet still
perform outer source work; the editor benchmark rejects changed semantic
diagnostics or any physical YAML mutation from an unsaved patch. Saved YAML
line/column annotations can differ for dirty in-memory owners, so editor
comparison excludes those presentation coordinates.

### #574: capture-local filesystem component evidence (2026-10-30)

**Attribution and change.** A targeted Release `strace -f` of two successive
changed-label, `--no-daemon` Feature Lab validations, with
`NOVELTEA_NATIVE_PROOF_TRACE=1`, confirmed six complete source captures per
measured edit. The repeated `/tmp`, Project root, `records`, and
`records/layouts` `readlink` calls come primarily from prefix walks by
`SourceAuthority::capture` (`secure()` and its publication recheck). The same
capture also performed a redundant follow-status of every non-symlink leaf,
checked already-resolved source parents for directory watches, and checked
scanned source directories twice. Separately, native source generation and
clean-cache Asset exact proof used two file-type checks to establish a
single no-follow regular-file requirement. The attribution combines syscall
path histograms, the exact source call sites, and the opt-in capture/proof
events; it is **not** an unwound stack count for every syscall.

The observer now resolves each unique parent component once per capture:
ordinary POSIX directory components extend their verified parent path without
repeating a full canonical walk, and symlink components still use
`weakly_canonical`. A **new** component map at the end of the capture checks
both resolved targets and entry types before authority is published. The
Project root is independently re-canonicalized. The already-observed
`symlink_status` proves an ordinary leaf's type without a second `status`;
contained symlinks still need following checks. Parent evidence is reused
only within that capture for watcher registration. Windows retains full
`weakly_canonical` resolution for each component because reparse points and
junctions are not equivalent to POSIX directory entries. Two independent
source-generation/cache proof sites now use one no-follow type query each.

| Changed-label direct CLI, six captures | Before | After | Delta |
|---|---:|---:|---:|
| `newfstatat` | 26,039 | 19,932 | −6,107 (−23.5%) |
| `readlink` | 9,110 | 6,578 | −2,532 (−27.8%) |
| `openat` | 5,074 | 5,074 | 0 |
| `getdents64` | 828 | 828 | 0 |
| `readlink` of `/tmp` | 2,351 | 1,763 | −588 |
| `readlink` of Project root | 2,351 | 1,763 | −588 |
| `readlink` of `records` | 825 | 381 | −444 |
| `readlink` of `records/layouts` | 357 | 93 | −264 |

The traces used the same temporary Feature Lab Project, equivalent warm
changed-label requests, and successive Release builds. Each compared sample
had exactly six `complete-capture` events; `openat` and `getdents64` being
unchanged corroborates that source membership scans and physical reads were
not eliminated. Other checks continue outside `capture`: `exact_proof`,
`native_project_source_generation`, portable `project_paths`, disk safety,
and clean-cache operations enforce different admission/preparation/publication
boundaries. The trace's opt-in *completion* events cannot precisely assign
all intervening syscalls to a single phase, and the total count must not be
called six identical per-capture costs.

Uninstrumented `validation_performance.py` used the persistent native daemon
owner and disposable Project fixtures, with the same three changed-label
sequence per size. All values are milliseconds, with warm changed results
reported as medians of three edits, not stability guarantees.

| Project | Before cold / unchanged / changed | After cold / unchanged / changed |
|---|---|---|
| Feature Lab | 3,100.45 / 13.63 / 368.35 | 3,118.61 / 13.00 / 362.48 |
| 1 Room | 104.04 / 5.77 / 13.77 | 101.03 / 6.26 / 13.12 |
| 101 Rooms | 203.27 / 9.20 / 48.66 | 196.37 / 10.03 / 49.81 |
| 501 Rooms | 609.93 / 21.44 / 208.27 | 605.74 / 21.58 / 190.49 |

The Feature Lab changed-label median fell **5.87 ms (1.6%)** in this matched,
small-sample run; one after-request took 509.51 ms, so the result is noisy.
An intermediate observer-only build measured 352.17 ms, also illustrating
run-to-run variation. Do **not** translate the much larger traced syscall
reductions into equivalent wall-time percentages, and do not add them to the
already-realized #571–#573 savings. The exploratory 200 ms target is still
unmet. The Linux `strace` numbers are for direct CLI, whereas the untraced
latencies include native daemon/broker overhead; the two modes are not
interchangeable.

Containment and correctness are unchanged in intent: prefix evidence lasts
only through one capture, watcher hints remain non-authoritative, no source
membership or byte-exact Asset digest pass was suppressed, and independent
pre/post validation fences are preserved. Tests cover in-root directory
aliases, escaping parent/leaf replacement and recovery, recursive aliases,
source deletion/recreation, watcher-loss recovery, and same-size Asset edits
with restored timestamps. Linux descriptor-relative `openat2` could provide a
stronger atomic containment boundary but was not mixed into this portable
optimization: preserving admitted in-root symlink aliases, mount behavior,
cross-platform semantics, and all read/commit fences requires a separate
design and acceptance matrix. This change makes no claim to eliminate all
filesystem TOCTOU windows or to reject bind mounts already accepted by the
existing `std::filesystem` path contract.

**Qualification:** Linux Debug source-hash, Project-session,
Project-validation and three clean-cache CTests passed (six tests); the
native-disk validation regression passed 425 assertions across seven cases.
The relocated Release daemon-owner certification and six-stage native CLI
performance gate passed. The editor check and full editor test suite passed
(2,103 tests passed; 135 skipped), as did clang-format and Release/Debug
build targets. The initial local certification did not exercise other host
platforms or an intentional concurrent symlink-swap TOCTOU harness; the
cross-host matrix and subsequent Linux stress tests are noted below.

**Completion qualification:** The Linux mount-namespace fixture in
`tests/native_cli/source_observation_mount.py` passed with an actual bind
mount: a contained mounted Lua source was accepted, a symlink from the
mounted directory to an outside file was rejected, and removal restored
valid admission. Bind mounts themselves retain the preexisting lexical
Project-root policy; this does not establish a new physical-filesystem
boundary. The companion `source_observation_race.py` performed **276 source
creates/deletes during three direct CLI validations**. All three ongoing
observations rejected the continuously unstable source state; both settled
membership states subsequently validated. The race harness asserts recovery
and protocol consistency rather than requiring a machine-dependent number
of rejected requests. Both scripts are wired into Linux host CLI CI; the
mount test skips on Linux agents without user/mount namespace privileges.
Native authoring host CI now also executes the complete Project-session and
clean-cache-correctness certifications on Windows, macOS, and Linux. This
adds cross-host execution coverage to the existing ordinary-source tests;
Windows symlink creation remains guarded when permissions or native APIs
do not support it. No claim is made that this stress harness atomically
prevents all concurrent symlink-swap TOCTOU windows; that would require a
separately designed descriptor-relative source-reading boundary.

### #573: eliminate per-Message translation DOM copies (2026-10-30)

**Confirmed allocation source.** Heaptrack was attached to the **persistent native
daemon Project-owner PID**, not to the short-lived CLI client, on the Linux
Release (`-O3`) executable. The owner was warmed with a disposable Feature Lab
copy and then received ten distinct `records/rooms/feature-lab-home.yaml` label
edits and validations, with an isolated certification daemon runtime root.
The before and after runs used the same checkout, fixture and request sequence,
with the CLI rebuilt between runs. Release function symbols resolved the
dominant stack through `native_font_coverage_inputs` to `effective_translation`:

`effective_translation` used `localization.value("translations", Json::object())`,
**copying the whole translation map for each Message and locale lookup**. This
was independent of whether any individual Message actually had a translation.
The replacement borrows the request-local immutable DOM and uses an empty
fallback only for absent translations. It retains the same locale-parent
lookup, source fallback, Message ordering and output shapes; no view or new
cache survives the call.

| Heaptrack owner, ten edits | Before | After | Change |
|---|---:|---:|---:|
| Allocation calls | 36,546,671 | 20,287,073 | -44.5% |
| Bytes requested by allocations | 3,869,844,241 | 3,035,744,947 | -21.6% |
| Highest allocation-call stack (all call sites, calls) | `std::_Rb_tree::_M_copy`, 9,544,539 | `std::_Rb_tree::_M_copy`, 1,866,514 | -80.4% |
| Heaptrack-reported peak heap | 27.55 MB | 27.55 MB | no observed change |

The before stack includes `nlohmann::json` copy construction inside
`effective_translation`; after the change it is no longer among the dominant
allocation stacks. The raw heaptrack `a` allocation definitions and `+`
events were used to sum requested bytes, independent of allocation-call counts.
The attach/detach streams reported incomplete final compressed trailers; the
event data was recoverable by `heaptrack_print`, but the attach-time *leaked*
bytes metric is not an owner-lifetime leak or retained-cache measurement. No
cache was introduced. Source-level DWARF line attribution was unnecessary for
this symbolized, confirmed call-site copy; no claim is made that the top
allocator alone identified the problem before its callers were inspected.

Uninstrumented, same-owner changed-label validations (excluding the first
owner-admission call) yielded medians of **393.11 ms before** and **353.84 ms
after**, a **39.27 ms / 10.0% improvement** over seven warm changed-label
requests in each run. The after-only reproducible
`tests/native_cli/validation_performance.py` run reported:

| Project | Cold (ms) | Unchanged (ms) | Changed label median (ms) |
|---|---:|---:|---:|
| Feature Lab | 3,101.67 | 13.15 | 357.27 |
| 1 Room | 106.53 | 5.58 | 15.58 |
| 101 Rooms | 203.91 | 9.08 | 50.57 |
| 501 Rooms | 616.37 | 21.48 | 197.20 |

The 1/101/501-Room figures are **after-only scaling checks**, not A/B speedup
estimates. Exclusive stage attribution is limited to the confirmed translation
copy inside `native_font_coverage_inputs` (called from validation after
`prepare_complete_working` and `native_project_localization_view`): source
observation/proof, clean-cache validation, Project assembly, Material request
projection, response serialization and daemon IPC were not modified by this
slice. Their independent JSON and snapshot-copy costs remain potential future
profiling targets, not measured gains attributed to this fix.

The regression `warm font coverage matches cold recomputation after a
translation edit` compares unchanged and cross-localization-dependency
responses, including font coverage, Material inputs, diagnostics and source
generation; the existing native disk suite covers a Room edit, stale proof,
invalid sources and restarted owners. The original 200 ms Feature Lab target
remains exploratory, not a CI gate.

Verification: the rebuilt Debug `noveltea_tooling_tests '[native-disk-validation]'`
passed **425 assertions in seven cases**; the relocated Release
`tests/native_cli/daemon_owner.py` passed owner lifecycle, replacement,
reconciliation, concurrent operations and restart; the six-stage native CLI
performance gate passed. The CLI behavior change is internal to the C++
authoring tool, not runtime gameplay, so Feature Lab needs no new authored
scenario; its existing fixture serves the regression and profiling workload.

**Final Debug integration qualification (2026-10-30):**
`ctest --test-dir build/linux-debug --output-on-failure -R '^native_cli_feature_lab_cold$'`
passed after rebuilding `noveltea-player` from the current checkout. The
previous run had passed all 43 authored Tests, ZIP/package validation and CLI
entrypoints but failed at the player startup smoke with prepared-media schema
errors; its local player executable dated from October 10 while the CLI had
been rebuilt on October 30. Rebuilding the player resolved that mismatch.
The full rerun passed in 605.34 seconds, including player startup. The Debug
public-contract, daemon-owner and font-coverage bridge CTests also passed in
the same qualification cycle.

### #571: XXH3-128 physical-Asset proofs and shared hashing (2026-10-30)

**Decision:** Use XXH3-128 for internal, independently repeated binary Asset
fingerprints during native CLI validation, while preserving SHA-256 for
externally visible source revisions, text revisions, authored Asset hashes,
Project bundle manifests and player/package integrity. ZIP still uses CRC32.
The public source-generation identity remains SHA-256, but its material now
contains XXH3-128 binary member digests, so the canonical domain separator
was advanced to `native-project-source-generation-v2` to invalidate old
generation/cache entries. None of the three independent byte-exact physical
Asset proof boundaries from #572 were removed or replaced by metadata hints.

The selected XXH3-128 implementation is xxHash v0.8.4, pinned at
`c87183a77d67f7d37e3d2d1b7eaac5e7c695e4f0` through
`cmake/NovelTeaXxhash.cmake`, header-only, with no runtime linker dependency.
`noveltea::core::Xxh3Hasher` provides incremental hashing without copying
large binary sources, and uses upstream canonical digest byte order.
The same wrapper is available to host authoring and engine code; runtime UI
thumbnail filenames now use XXH3-64 rather than FNV-1a. No cryptographic
digest in player/package verification or in externally trusted downloads
was replaced.

**Why not change every `sha256:` string?** These are not all local
fingerprints. Several are persisted/editor-visible revision contracts, while
others certify package, shader, or downloaded bytes. In particular, the
editor's source buffers and native transaction preconditions still speak
`sha256:<64 lowercase hex>`; changing only one side would make saves and
recovery inconsistent. A full editor protocol/format migration is a
separate atomic change, not hidden behind this performance optimization.

**#579 local authoring cutover:** Native Project/record/text revisions now
publish `xxh3-128:<32 lowercase hex>`, including source observation, journal
after-revisions and the clean native validation cache's algorithm-tagged proof.
The native writer still checks previously captured SHA-256 preconditions against
SHA-256 and returns XXH3-128 for new revisions. Editor source reading, Save
acknowledgment, and recovery accept both formats; the native addon supplies
the same pinned XXH3 implementation to main-process source-byte verification.
Existing clean cache entries tagged `sha256` are rejected and recalculated.
Runtime Asset content hashes and download/package/shader integrity remain
cryptographic SHA-256, not local source-revision hashes.

The original #571 measurement on the Ryzen 7 5700G showed XXH3-128 at
**21,425 MiB/s** on Feature Lab's 6,235,344-byte `ipag.ttf` input, versus
**331 MiB/s** for the portable scalar SHA-256 and **754 MiB/s** for
SHA-NI. That is 0.278 ms for XXH3 versus 17.95 ms for scalar SHA-256
or 7.88 ms for SHA-NI (one-shot benchmark; excludes disk I/O).
The committed SHA-NI specialization was removed in favor of XXH3 on the
hot binary proof path. These are isolated hashing measurements, not an
end-to-end validation speedup claim.

The revised `tests/native_cli/source_hash_benchmark.cpp` compares XXH3
streaming, independent libxxhash XXH3, and pinned libfyaml BLAKE3. The
`native_authoring_source_hash` certification covers upstream reference
vectors, binary data and incremental hashing across small and large
chunk boundaries. Other source/cache/daemon and Feature Lab qualification
still applies: the decision changes digest cost, not trust boundaries.
The revised Release benchmark (same Ryzen 7 5700G, GCC `-O3`) measured
the selected header-only XXH3-128 stream at **30,196 MiB/s** for 64 KiB
updates on `ipag.ttf` (0.197 ms), compared with **21,751 MiB/s**
for the independent one-shot libxxhash reference (0.273 ms).
With 1 KiB updates the header-only stream measured 18,843 MiB/s.
These measurements exclude disk reads, other proof work and CLI startup.

**Qualification (Linux Debug, 2026-10-30):** The pinned XXH3 vectors and
streaming tests, native Project session and validation certifications,
clean-cache correctness, Feature Lab public validation, native daemon-owner
relocation/concurrency/restart certification, clang-format, schema-version
policy, and C++ module/dependency/compiler policy checks passed. The
candidate native CLI performance gate passed its six stages
(cold standalone 488 ms, cold daemon 505 ms, warm unchanged 12 ms, changed
record 42 ms, changed Lua 38 ms, export preparation 479 ms). These six
small-fixture stage timings are not an A/B comparison to the former SHA-NI
code; the original hash microbenchmarks isolate the byte-digest gain.
The daemon test required an explicit temporary build identity on the dirty
test checkout; production cache admission still requires a build-bound
compiler identity. Web, Android and Windows/macOS certification were not
run in this Linux qualification.

#### Post-#572 XXH3 qualification and matched Release A/B (2026-10-30)

The existing `tests/native_cli/validation_performance.py` driver was
repeated on the same Linux Ryzen 7 5700G host with two saved Release CLI
executables and disposable fixture copies. The earlier executable
(`e446b3521bba24553bba33ed891f0a6c34cfadd74f9bb68b4b229205b4f3df16`)
already had SHA-NI-accelerated binary proofs; the XXH3 executable
(`0b152cb46f801fe73975af6f85f47d00eea290393074daf659590a00efefad94`)
replaces that path with XXH3-128. The runs alternated SHA-NI, XXH3,
XXH3, SHA-NI to limit ordering effects. Each run measured cold and
unchanged validation followed by three changed Room-label validations
with a fresh isolated native daemon owner and cleared validation cache.
Numbers below are the **median changed-label latency per run in ms**.

| Project | SHA-NI run 1 | XXH3 run 1 | XXH3 run 2 | SHA-NI run 2 |
|---|---:|---:|---:|---:|
| Feature Lab | 427.83 | 398.55 | 394.74 | 408.92 |
| 1 Room | 13.91 | 14.11 | 13.76 | 13.41 |
| 101 Rooms | 50.71 | 50.55 | 48.97 | 48.29 |
| 501 Rooms | 197.54 | 196.88 | 203.62 | 200.07 |

Feature Lab's mean of per-run medians improved from **418.38 to 396.65 ms**
(**21.73 ms / 5.2%**). The small Room-only cases showed no consistent
benefit, as expected when large physical binary digests are absent. Cold
Feature Lab admission remained around 3.2 s; unchanged validations were
around 13 ms. These are local, small-sample measurements, not a
machine-independent CI performance budget. The 200 ms exploratory Feature
Lab goal remains unmet and is outside this hashing ticket.

For a comparable CPU attribution check, `perf record -e cycles:u -F 599
-p <resident-owner-pid>` sampled 12 successive changed-label validations
per variant. Baseline: **2,542 samples**, zero lost;
SHA `message_schedule` **10.22%** and `compress_sha_ni` **4.48%** exclusive
samples. XXH3 candidate: **2,436 samples**, zero lost;
the retained scalar `exact_source_revision` SHA used for text contracts
accounted for **7.74%** exclusive samples, while
`XXH3_hashLong_128b_default` was **0.17%** and
`XXH3_update_regular` **0.09%**. The named symbols are not a complete
partition of total hash cycles, and changed sampling profiles must not be
interpreted as additive latency savings. This is a post-#572 and post-#571
profile of resident owner work, not the original pre-deduplication 29.52%
SHA-256 profile.

Additional regression qualification used the rebuilt current-code Debug
`noveltea_tooling_tests '[native-disk-validation]'` suite:
**396 assertions across six test cases passed** (same-size Asset mutations
with restored mtime, intervening edits, symlink substitution, source
membership changes, and stale-generation rejection). Five focused
`native_authoring_*` source-hash, Project-session and clean-cache CTests
passed. The daemon broker/lifecycle regression and six-stage CLI
performance gate also passed, preserving independent pre/post byte-exact
fences and the `native-project-source-generation-v2` cache invalidation.

The GitHub Build qualification on
`qualification/571-xxh3` (run
`41023248720`) passed native Project authoring on **Linux, Windows and
macOS**, and Android cooperative compilation. Web/Emscripten compiled
but its template packaging rejected the newly fetched xxHash source
because its license/SBOM applicability was unclassified. Commit
`905097c3` explicitly classifies the pinned xxHash BSD-2-Clause
license for player targets, including Android; the metadata generator
passed against the Linux dependency inventory and captured the actual
license bytes. Follow-up cross-platform verification was dispatched on
`qualification/571-xxh3-webfix` (run `41024794114`): its
**Web/Emscripten** player build and template packaging both passed with
xxHash's required notice included, and its macOS native-authoring job
passed. The preceding run also passed Linux/Windows/macOS native authoring
and Android cooperative compilation. This verifies native authoring on
all three host platforms and runtime compilation on Web and Android.
Standalone Windows player/Android emulator/runtime functional testing is
not a hash-algorithm-specific requirement of #571; full Build workflow
jobs may continue beyond this targeted qualification.

### #572: exact Asset proof boundaries and diagnostics

The native owner retains these distinct byte-exact fingerprint checks on a successful
changed-label public validation:

1. Clean-validation pre-proof: checks the physical Asset bytes alongside the
   exact text revisions captured at request admission.
2. Preparation source generation: rehashes binary Assets **after** semantic
   validation and complete Project/font/Material source preparation, and
   binds those inputs to the public `sha256:` generation identity. Its exact
   path/digest map is compared to the pre-proof and, only on a match, reused
   to publish the durable clean cache. A standalone editor validation still
   publishes with its own independent post-validation proof; it never trusts
   metadata-only `physical:size:mtime` hints.
3. Final public proof: independently rehashes the same Assets after external
   font coverage and shader processing. Its pre/post physical observations
   check source membership and containment. This second generation cannot
   reuse preparation digests, even when size and mtime are unchanged.

For a warm label edit, the standalone post-validation cache-publication
digest pass is no longer needed by the public native owner: it is merged into
the later preparation proof only while both checks are inside the same
serialized request. On a **valid public native clean-cache hit**, the initial
exact cache proof is retained as provisional digest evidence; the later
independent preparation source-generation proof must match its complete
path/digest map before the owner returns success. This avoids the separate
`cache-final` Asset pass. The post-font/shader final proof remains independent.
Standalone/editor consumers and invalid cached results still perform
`cache-final` immediately because they have no guaranteed later generation
proof. A mismatch revokes source authority and fails closed rather than
accepting the cache or rewriting it.
The revision map is consumed through an observation-scoped read-only view
rather than copied merely to iterate; it must not be retained across source
observation.
On a cache miss in the same request, the exact cache-admission map is also the
pre-validation digest evidence; it does not need a second immediately adjacent
binary pass. The independently re-observed post-preparation generation must
still match that pre-validation map. Any uncertain/rejected cache hydration
revokes this evidence and falls back to a full physical observation.
Native generation uses bounded bulk reads rather than allocating its entire
file one byte at a time. The resulting source generation string, SHA-256
algorithm and durable clean-cache format remain unchanged.

Set `NOVELTEA_NATIVE_PROOF_TRACE=1` **on the native owner process** for
debugging. Its stderr reports `[native-proof]` records for each physical
Asset read/hash (`phase`, `asset`, `bytes`, `hashes=1`, `reads=1`), each complete
source capture, text SHA reuse within the immediately observed generation,
and selected conflicts/recovery. Group records by phase and sum `bytes` to
reconstruct the source-work timeline. Use `noveltea --no-daemon` to capture
stderr directly: detached daemon-owner stderr may be redirected and is not
guaranteed to appear in the client output. Ordinary Release requests do not emit
these records; this opt-in trace is not a public CLI diagnostic or a cache.
It does not authorize reusing digest evidence across external operations,
between distinct requests, or after any uncertainty about source authority.

#### Reproduced proof-work reduction (2026-10-29)

On the Linux profiling host, two successive local Release CLI builds
were run against identical disposable Feature Lab copies. Each copy was first
validated with `--no-daemon`, then the home Room's `label` was changed and a
second direct validation ran with `NOVELTEA_NATIVE_PROOF_TRACE=1`. The earlier
build included the post-preparation publication consolidation but still
performed a separate second pre-proof after a cold cache miss. The later
build reuses that already verified cache-admission proof:

| Changed-label `--no-daemon` trace | Before final pre-proof reuse | After |
|---|---:|---:|
| Referenced physical binary Assets | 25 | 25 |
| Byte-exact pre-proof passes | 2 | 1 |
| Byte-exact preparation-generation passes | 1 | 1 |
| Byte-exact final-generation passes | 1 | 1 |
| Complete source captures | 7 | 7 |
| Asset digest reads/hashes | 100 | 75 |
| Asset bytes read/hashed | 35,604,788 | 26,703,591 |

Each full pass reads 8,901,197 Asset bytes, including `ipag.ttf` (6,235,344),
`DejaVuSans.ttf` (759,720), and `DejaVuSans-Bold.ttf` (708,920). The later
generation phases each reuse 370 observed exact text revisions but **never**
reuse a binary Asset digest across the shader/compiler boundary. This is a
25% reduction in direct-route physical Asset digest work for this edit, not
a 25% expected wall-clock reduction. On a resident warm owner, cache-admission
is normally skipped; the pre, preparation and final passes remain independent.

#### Diagnostic-heavy validation (2026-12-09)

Location enrichment must scale with distinct physical YAML sources and semantic
pointers, not with the number of findings. The saved CLI batches distinct
pointers before dispatch; both saved and working validation reuse a decoded
source, parsed JSON, indexed YAML coordinates, and memoized pointer resolution
within one admitted source generation. The saved validation owner reuses
its already-decoded SourceAuthority evidence and retains resolved coordinates
for the last exact source generation. No extra Project admission or YAML
read/decode is needed. The working subprocess still uses publication-local
indexes. Neither bypasses the generation checks before and after enrichment.
The saved CLI preserves the existing root fallback; working diagnostics
continue to require an actual authored field origin.

When `NOVELTEA_VALIDATION_WORK_PROFILE=1`, a nonempty location batch reports
`validationWork.diagnosticLocations` with `findings`, `uniquePaths`, `sources`,
`sourceReads`, `yamlDecodes`, `reusedPaths`, and `micros`. The read/decode counts cover only
the location enrichment batch, not the independent source-generation proofs.
This makes the scaling invariant observable without brittle wall-clock gates.

A disposable Feature Lab with system-only font selection and multilingual
stress text produced 23,968 findings (106 distinct paths). Before the change,
GDB measured 49.30 s in saved location lookup out of 52.07 s total; native
validation itself took 2.06 s. The final build took 3.20 s with identical
diagnostic content, order, and source coordinates. Location enrichment took
261 ms for 23,965 findings, 104 distinct unresolved paths and five source
reads/decodes. The native working-session addon located the 23,850 stress
Dialogue findings in 132 ms, including its JSON round-trip, with the same
coordinates as the saved CLI. Reusing the resident saved owner subsequently
reduced location enrichment to approximately 8 ms with zero additional YAML
reads/decodes, preserving every finding and coordinate.

Normal daemon-backed JSON validation now admits completed glyph-coverage
failures (exit 6) to the existing exact-result cache. Eligibility requires
actual missing-cluster errors and excludes other downstream errors and
font-coverage execution failures. Existing exact-generation proof and
invalidation rules are unchanged; profiling requests deliberately bypass this
shortcut. The 23,968-finding stress Project returned the full 9,392,010-byte
response in 258–267 ms on unchanged requests, compared with approximately
1.20 s before exact-result reuse. A comment that shifted Dialogue coordinates
invalidated the result; the next unchanged validation reused the corrected
locations. No findings were aggregated or omitted.

The editor's separate downstream subprocess now negotiates diagnostic-batch
reuse. A disposable failing Feature Lab produced 23,965 downstream findings
in a 9,415,608-byte initial response (1,801 ms). Three unchanged requests
returned only 626 bytes including work counters, in 127–143 ms, with zero
font-coverage executions. An unknown batch identity forces a full response;
a source-coordinate change invalidates the batch and re-resolves all
locations. These are subprocess round-trip timings, not end-to-end Electron
validation timings. Main-process Stage 1 and projection reuse requires fresh
native admission proof, and the renderer can reuse its complete classified
findings without another large IPC transfer.

Font coverage now groups identical findings by source pointer, Message,
locale, effective font stack, Text Style, severity and unresolved cluster.
First-occurrence order is retained; the native coverage response supplies
`occurrenceCount`, and public diagnostics include the count in the message
when it exceeds one. The locale-result cache key is versioned independently
of reusable shaping proofs. On the same failing Feature Lab, grouping reduced
23,968 findings to 4,909 rows (2,006,773 bytes of public JSON), with 2.15 s
cold direct validation and 1.27 s in a fresh process reusing the durable ledger.
Expanding the counts reproduced the original full diagnostic multiset,
including paths, severities, messages and coordinates. The staged editor
validation subprocess returned 4,906 downstream findings in 1,073 ms
(2,011,312 bytes); unchanged requests returned 626-byte acknowledgments
in 66–67 ms, with no font-coverage execution.

A separate native addon timing on a disposable copy measured 298 ms for
initial Stage 1, 40 ms for the initial detached projection, 0.6–1.7 ms for
Stage 1 after Room label edits and 31–32 ms for changed projection assembly.
These are narrow label-edit measurements, not worst-case semantic validation
or end-to-end Electron responsiveness. At this measurement point,
changed/cold Stage 1 still ran on the serialized authoring owner. The
subsequent editor optimization detaches semantic work on an independently
watched read-only native fork; only capture and proven cache adoption need
the live lane. A disposable Feature Lab run measured initial capture below
1 ms, 304 ms total semantic work, and 2–5 ms capture for later label edits.
A concurrent edit succeeded while validation was pending; obsolete evidence
was rejected and the subsequent revision validated. Without independent
watcher authority, the exact serialized path remains the correctness fallback.

Representative incremental edits were also measured using a detached worker
and native addon against a disposable copy of the same failing Project. The
worker now retains a diagnostic batch across unrelated edits when the raw
findings and all source-location evidence (including negative membership
queries, tombstones and exact source revisions) agree under the same proven
watcher epoch. A changed diagnostic source, unknown result identity, or
revoked watcher proof requires a new location pass and full result. Native
publication fences and downstream external-input checks remain mandatory.

| Edit | Stage 1 (ms) | Projection (ms) | Downstream before (ms) | Downstream after (ms) | Response after |
|---|---:|---:|---:|---:|---:|
| Room label | 0.71 | 29.04 | 133 | 104 | 626 bytes |
| Stage transform | 29.40 | 29.91 | 329 | 290 | 628 bytes |
| Large Dialogue text | 6.83 | 46.36 | 655 | 625 | 2.01 MB |
| Stage text | 32.49 | 40.79 | 598 | 520 | 2.02 MB |
| Asset label | 5.00 | 41.38 | 340 | 282 | 628 bytes |
| Typography fallback | 0.76 | 42.51 | 747 | 686 | 0.67 MB |
| Room label, with dirty Dialogue | 1.88 | 43.48 | 141 | 115 | 627 bytes |
| Stage transform, with dirty Stage text | 30.42 | 49.00 | 343 | 354 | 2.02 MB |

These are single-run diagnostic measurements, not performance gates.
Edits accumulate in the same working Project. The final transform edits a
Stage that now owns missing-glyph findings, so its changed source revision
conservatively revokes location reuse. The original worker rebuilt font-input projections after Stage-transform
and Asset-label changes despite reusing shaping evidence. It now proves
unchanged font inputs from the normalized Project under the same watcher
epoch, ignoring only typed node transforms and Asset labels. Measured
downstream times fell from 290 to 222 ms for a Stage transform and from
282 to 202 ms for an Asset-label edit. The worker retains compact exact
diagnostic JSON rather than a duplicate DOM, shares immutable certified
font inputs, and caches shaping cluster counts instead of repeated
occurrence strings. Working YAML projections are cached by source revision,
working JSON and complete patch/comment dispositions; the contributor
assembly is retained independently of the temporary working overlays. Dialogue and Typography edits can change
the actual font-coverage result and require fresh stage work.

#### Saved CLI transport and durable-cache follow-up

The linked C++ CLI now invokes the native Project-validation and daemon broker
operations through typed JSON entry points instead of round-tripping those
results through the external byte-buffer C ABI. The C ABI remains available to
external consumers. Completed human-readable validation uses the same exact
result cache as JSON validation, with a shared formatter and batched diagnostic
output. Source-generation proofs and cache eligibility remain unchanged.

Durable clean-cache imports read the bounded ledger into a contiguous buffer,
move rather than copy its semantic and stage payloads, and retain the already
serialized resident payload. On shutdown, a validated unchanged import can skip
reconstructing the ledger only if the fresh source proof, certified stage digest,
existing cache file digest and transaction/watcher checks all agree. Otherwise,
ordinary elected-writer maintenance continues.

Linux Release measurements on disposable Projects, milliseconds, before and
after this follow-up (median of five repetitions for unchanged requests;
changed-source measurements are single profiled samples):

| Scenario | Before | After |
|---|---:|---:|
| Small Project, warm JSON | 2.10 | 1.62 |
| 501-room Project, warm JSON | 5.22 | 4.29 |
| 501-room Project, cold durable hit | 165.73 | 155.53 |
| Clean Feature Lab, cold durable hit | 1204.02 | 972.06 |
| Failing Feature Lab, cold durable hit | 1158.90 | 969.34 |
| Failing Feature Lab, warm JSON (2 MB response) | 46.97 | 30.93 |
| Clean Feature Lab, warm human output | 43.84 | 2.35 |
| Failing Feature Lab, warm human output | 179.56 | 27.00 |
| Failing Feature Lab, warm saved-label edit (profiled) | 252.90 | 168.60 |

The 501-room cold changed-source sample was 255.30 ms versus 239.36 ms before;
this does not demonstrate an improvement. Measurements are exploratory, not CI
latency gates. Cold Feature Lab admission, independent font/shader proofs and
stage restoration still require work; the unchanged exact-result path already
meets the small synthetic Project targets. The daemon-owner certification checks
cross-format result reuse, byte-for-byte human output and diagnostic coordinate
invalidation after a source edit.

#### Bounded development-workflow audit

Exact broker results now carry an independently checked revision of the
installed system-asset tree. The owner proves that revision before and after
validation, and the broker checks it at retention and reuse. The embedded
shader compiler remains covered by the CLI build/compiler identity. Missing,
unreadable or unsupported system-asset evidence disables the optional exact
result shortcut, not validation itself. Linux font watches are permanently
revoked after a notification or failed drain, and retained coverage results
are bound to the certified system-font watch generation. A same-size font
replacement with restored mtime must not return stale success.

The disk command owner retains only the most recent successful inspection
and usages response, independently. Reuse requires the same request, exact
source revision generation, watcher epoch and a fresh source fence.
Mutations and source changes revoke the memos. Usages also consumes the
already admitted disk localization model instead of rebuilding it, with
the original standalone fallback for unavailable evidence.

On a disposable clean Feature Lab, repeated inspection improved from
27.15 ms to 14.52 ms and repeated usages from 139.45 ms to 13.53 ms
(medians of five warm calls). A resident mutation audit retained a single
validation session across create, rename, delete and format, with zero
shader compiler executions. Representative mutation-to-validation
samples follow (milliseconds, single profiled requests):

| Saved mutation | Subsequent validation before | After | Records rechecked |
|---|---:|---:|---:|
| Room create | 824 | 788 | 1 |
| Room rename | 833 | 800 | 23 |
| Room delete | 609 | 583 | 21 |
| Project format | 528 | 428 | 61 |

The owner reconciles the observed changes, including structural and
localization repairs. It does not readmit the entire validation session.
These samples do not establish a further stage-specific speedup; no
transaction safety or dependency checks were removed.

A temporary Linux workload of 120 saved label edits showed stable native
owner RSS after the first 30 edits (446 MiB), with total broker/worker RSS
about 464–466 MiB. A separate 10-Project workload exercised the existing
worker-process cap and dormant owner eviction, with total RSS about 1.19 GiB
at the last switches. These are process RSS sums, not unique physical memory
measurements. No new memory limits, CI targets, or permanent benchmark
workloads were introduced. The existing daemon-owner certification covers
font mutation, cross-format exact results, memo parity and deletion
invalidation.

#### Additional valid cache-hit consolidation

A further check of the same Release direct-route binary found that a fresh
process reloading an unchanged durable clean cache still hashed all Assets in
`cache-final`, even though its public validation owner would independently
hash them again at `validation-preparation-generation`. For valid hydrated
cache hits only, `cache-final` is now deferred to that later mandatory proof.
An opt-in trace against disposable Feature Lab copies measured:

| Unchanged `--no-daemon` clean-cache hit | Before | After |
|---|---:|---:|
| Referenced physical Assets | 25 | 25 |
| Asset digest passes | 4 | 3 |
| Asset read/hash operations | 100 | 75 |
| Asset bytes read/hashed | 35,604,788 | 26,703,591 |

Cold clean-cache misses continue to require three passes. The independent
post-font/shader proof is unchanged. A focused native certification checks
standalone immediate verification, valid public deferred-cache acceptance,
no unnecessary cache rewrite, restored-size/mtime font mutation between
admission and preparation proof (must reject), and fresh-owner recovery.
The relocated CLI daemon-owner lifecycle suite and all six stages of native
CLI performance certification pass. A fresh four-project daemon benchmark
reported Feature Lab cold 3,230.28 ms, unchanged 13.19 ms, and median
changed-label 471.90 ms; 1/101/501-Room changed-label medians were 14.21,
49.09, and 228.95 ms. These are small observational samples, not a controlled
same-host A/B latency claim; the trace above measures the exact proof-work
reduction.

The final Release CLI was also measured using
`python3 tests/native_cli/validation_performance.py build/cli/linux/noveltea .`
with an isolated native daemon runtime and three changed-label validations
per project, following cold and unchanged validations:

| Project | Cold (ms) | Unchanged (ms) | Median changed label (ms) |
|---|---:|---:|---:|
| Feature Lab | 3,332.80 | 13.24 | **476.93** |
| 1 Room | 106.41 | 5.83 | **14.18** |
| 101 Rooms | 202.13 | 9.09 | **52.25** |
| 501 Rooms | 632.09 | 22.01 | **204.02** |

The earlier #572 ticket recorded ~522.2 ms for the Feature Lab changed-label
median on `e1de9493`; this newer 476.93 ms observation is directionally lower,
but the two measurements were not made as a controlled same-host A/B. The
investigative Feature Lab target below 200 ms is still unmet and is not a CI
acceptance threshold. The direct-route proof counters above *were* measured
in matched before/after runs on the same checkout and machine.

An independent **post-change resident daemon-owner CPU profile** sampled
12 successive Feature Lab label edits using
`perf record -e cycles:u -F 599 -p <owner-pid>` with the Release CLI and a
disposable isolated native daemon. Its 3,068 samples had zero reported losses;
the 12 edits had a 480.13 ms wall-time median (range 470.74–502.15 ms).
`exact_source_revision()` still contributed **27.86%** of exclusive sampled
user-mode cycles and `__memcmp_avx2_movbe` **5.85%**. This is remaining
CPU work, not the performance savings from eliminating a duplicate pass.
The earlier ticket's 29.52% SHA-256 profile used a different build/session,
so those sample percentages are directional, not a controlled before/after
CPU improvement claim. Source-authority fences and independent final physical
digests remain potential optimization costs, not redundant work to remove.

Regression qualification in this checkout: Linux Release CLI build and its
relocation smoke, the Debug native Project-session certification, the Debug
native CLI Project certification, `tests/native_cli/daemon_owner.py`, the
six-stage `editor/scripts/certify-native-cli-performance.mjs`, and the
1/101/501-Room and Feature Lab benchmark all passed. A disposable Feature Lab
validation compared `--no-daemon` and daemon routes on unchanged and edited
Room sources and observed equal public diagnostics and exit status. The added
native certifications independently overwrite an image, a font, and a shader
with original size/mtime retained between generation creation and final proof;
all old-generation proofs reject, followed by successful recovery. The clean
cache certification independently rejects an overwritten binary Asset with
its original size/mtime restored. These checks exercise fixed source-boundary
mutations rather than depending on scheduler-sensitive timing.

## Reproduction and build identity

The measured installed executable was `build/cli/linux/noveltea`, SHA-256
`edc9feacd5d58bb811478adadc799eed246b06a86cda24efe6b1a0aaaa34cfb5`.
It exactly matched `build/linux-authoring-release/tools/editor_tool/native-cli/noveltea`.
The Ninja compilation rules for both `native_cli.cpp` and `room_session.cpp` specify
`-O3 -DNDEBUG`. The handoff's formerly dirty macOS path fix was already committed.

All measurements used disposable copies, normal daemon routing, and successful JSON validation
responses. A cold admission was followed by an unchanged request and three distinct edits to
only the Room's top-level `label`. Source files in the repository were not changed.
The Feature Lab copy's `.noveltea/cache` was removed before admission; other copied local state
was left as-is. “Cold” therefore means new owner/no validation cache, not a cold OS page cache
or necessarily empty shader build outputs.

| Project | Cold admission | Unchanged | Median changed label (3 edits) |
|---|---:|---:|---:|
| Feature Lab, uninstrumented | 3,740 ms | 16 ms | 1,124 ms |
| Feature Lab, detailed probes | 3,826 ms | 16 ms | 1,139 ms |
| Generated Project, 1 simple Room | 92 ms | 11 ms | 26 ms |
| Generated Project, 101 simple Rooms | 234 ms | 12 ms | 118 ms |
| Generated Project, 501 simple Rooms | 827 ms | 24 ms | 483 ms |

The synthetic Projects duplicate the default Room from `entity create rooms performance`,
changing each duplicate's ID and filename, with `performance` as the manifest entrypoint.
The same `performance` label is edited in all sizes. This isolates approximately linear
Project-size growth without Feature Lab's shader/localization complexity.

The existing `editor/scripts/certify-native-cli-performance.mjs` passed all six stages:
candidate cold standalone 108 ms, cold daemon 113 ms, unchanged 13 ms, YAML edit 27 ms,
Lua edit 27 ms, Project export 77 ms. Its YAML edit appends a **comment**, not a label.
Both its “oracle” and “candidate” are the same native executable, not a historical baseline;
that gate does not detect this shared Project-size cost.

### Repeat the Feature Lab measurement

Run from the repository root after building the CLI. This intentionally fails while the
symptom remains; 200 ms is an investigative budget, **not** a portable CI threshold.

```sh
python3 - <<'PY'
import json, pathlib, shutil, statistics, subprocess, tempfile, time
binary = str(pathlib.Path('build/cli/linux/noveltea').resolve())
with tempfile.TemporaryDirectory(prefix='nt-cli-perf-') as tmp:
    project = pathlib.Path(tmp) / 'project'
    shutil.copytree('tests/projects/feature-lab', project)
    shutil.rmtree(project / '.noveltea/cache', ignore_errors=True)
    def validate():
        start = time.perf_counter()
        result = subprocess.run(
            [binary, '--json', '--project', str(project), 'validate'],
            capture_output=True, text=True, check=True)
        assert json.loads(result.stdout)['success'] and not result.stderr
        return (time.perf_counter() - start) * 1000
    cold, warm = validate(), validate()
    room = project / 'records/rooms/feature-lab-home.yaml'
    original = room.read_text()
    assert 'label: Feature Lab Home' in original
    changed = []
    for index in range(3):
        room.write_text(original.replace('label: Feature Lab Home',
                                         f'label: Feature Lab Home Bench {index}'))
        changed.append(validate())
    print({'cold_ms': cold, 'warm_ms': warm, 'changed_ms': changed})
    assert statistics.median(changed) < 200, 'Local edit exceeds investigative budget'
PY
```

## Slice 1: retained validation freshness proof

Implemented on top of `79a89a51`. Only public validation's final check now dispatches
`validation-source-generation-proof` to the existing native disk-validation owner. Other commands'
`source-generation-proof` and `native_project_source_generation_is_current` behavior is unchanged.
There is no label-specific fast path, semantic-validation skip, font/shader bypass, or new cache.

The proof requires the retained session for the same canonical root. It brackets the existing exact
all-source hash (including physical binary Asset bytes) with two retained source observations and
read-only disk-safety checks. Those observations rediscover source membership, validate containment,
and hash text bytes; they do not trust watcher events or metadata as exact content evidence.
Pending transaction/import state rejects publication without recovery. A changed or unavailable
authority returns a conflict and drops the retained session, so consuming a membership delta in a
failed proof cannot conceal it from the next validation. The proof never opens a replacement session.
This deliberately retains repeated physical reads; consolidating them is a separate slice.

### Controlled before/after measurements

Both binaries were rebuilt from the same Release tree, with only the three production files in this
slice applied/reverted. The baseline executable SHA-256 was
`edc9feacd5d58bb811478adadc799eed246b06a86cda24efe6b1a0aaaa34cfb5`; the candidate was
`cdf39c780c50a69d47fbfb8379781a67756622f4297edeb238fe38891b21cf14`.
Run the new manual measurement driver from the repository root:

```sh
python3 tests/native_cli/validation_performance.py \
  build/linux-authoring-release/tools/editor_tool/native-cli/noveltea .
```

The driver uses normal daemon routing with a unique certification broker directory, disposable
Projects, successful JSON responses, and three distinct top-level label edits. It stops the broker
and removes `.noveltea/cache` before each Project's first validation, including after synthetic
Project creation, so all rows start with a new owner. Other copied local state remains unchanged;
this is not a cold OS-page-cache measurement. Synthetic Rooms come from ordinary `entity create`,
with unique IDs/filenames and a normal Room entrypoint. Timings are wall-clock milliseconds.

| Project | Cold before → after | Unchanged before → after | Median label edit before → after | Reduction |
|---|---:|---:|---:|---:|
| Feature Lab | 3,714 → 3,522 | 16.8 → 16.9 | 1,123.8 → 946.6 | 15.8% |
| 1 Room | 112.5 → 117.3 | 11.3 → 10.8 | 26.01 → 25.96 | ~0% |
| 101 Rooms | 249.1 → 244.6 | 12.0 → 11.4 | 122.45 → 112.42 | 8.2% |
| 501 Rooms | 823.2 → 782.0 | 24.1 → 24.2 | 493.03 → 462.93 | 6.1% |

Feature Lab changed samples were `[1118.68, 1124.82, 1123.80]` before and
`[976.54, 943.87, 946.63]` after. The 501-Room samples were
`[493.03, 492.61, 493.06]` before and `[462.99, 453.42, 462.93]` after.
The 200 ms investigative budget is **not met**; size-dependent preparation remains substantial.
These small samples are local evidence, not statistical or portable CI guarantees.

An earlier non-isolated rerun after replacing the executable encountered a broker owner exit and
lost warm reuse. It is excluded from the table. The committed driver isolates broker state and
stops it on completion; do not benchmark across a rebuild using an already-running broker.

### Regression and verification evidence

- `noveltea_tooling_tests '[native-disk-validation]'`: **289 assertions, 2 cases passed**.
  The new case calls the actual native command dispatch used by public validation, including
  `includeFontCoverageInputs`, followed by its final proof. It asserts one changed record and no
  additional retained-validator admissions after a label edit or final proof. Internal
  `work.sessionAdmissions` counts this owner's admission attempts over its process lifetime;
  it is not a global counter for all CLI ProjectSession users.
- Final-proof rejection covers intervening valid/invalid record edits, added/deleted membership,
  same-size Asset byte changes with restored timestamps, pending transaction state, a source-file
  symlink escape, and an Asset-directory symlink escape even with identical target bytes.
  Existing boundary coverage also exercises invalid-source diagnostics, removal/restoration,
  unchanged contribution reuse, and release/restart behavior.
- Release `noveltea-native-cli` and Debug `noveltea_tooling_tests` built successfully. Repository-pinned
  `format-check` passed after formatting the touched test.
- `tests/native_cli/daemon_owner.py` passed against the rebuilt Release binary: relocated public
  broker, resident/local result parity, edits, invalid diagnostics, concurrency, replacement/restart.
- Existing six-stage performance certification passed: candidate standalone cold 94 ms, daemon cold
  118 ms, unchanged 12 ms, YAML-comment edit 27 ms, Lua edit 32 ms, export 84 ms. This remains a
  same-binary comparison, not the historical baseline measurement above.
- Feature Lab: **already covered**; its real Project is measured via disposable copies. No authored
  content or runtime behavior changed. Full engine/Web/Android, Electron checks, and graphical
  smoke were not run: this slice changes host CLI validation only, not runtime, build wiring, or UI.

Capture/read totals and unrelated font/shader preparation counts were not re-instrumented in this
slice. The original 11-capture profile below must not be interpreted as a post-change count.
Next: consolidate request-scoped proofs without removing external-boundary observations, then
narrow the broad preparation work. Keep this slice independently testable before pursuing either.

## Slice 2: reuse validated preparation and client resources

Public validation's clean Project validation already produces a resident, revision-pinned
diagnostic snapshot. The subsequent `prepare_complete_working()` formerly ran
`validate_project()` again before assembling compiler inputs. The public-validation owner now
opts into reusing that snapshot, if it remains valid, has the expected working revision, has no
pending physical source changes, and has no Test-specific preparation scope. It performs another
exact-content source observation before assembly and retains the existing end-of-preparation
observation. If the resident snapshot is not suitable (including legacy result-only cache reuse),
it falls back to full validation. An intervening physical change fails closed rather than treating
the previously validated snapshot as new authority. All other preparation callers keep the
original full-validation path.

The CLI client and native command dispatcher also retain their fixed 16 MiB response buffers
within their respective process/thread rather than repeatedly zero-initializing them. The
dispatcher parses only the valid returned byte range **without shrinking** its reusable buffer.
The signal/cancellation watcher retains five-millisecond polling but uses an interruptible
`stop_token` wait, avoiding an extra polling delay when a request completes. Neither optimization
changes command dispatch or response limits.

`SourceAuthority` now counts full physical source captures; the native disk-validation response
exposes the request delta as `work.sourceCaptures`, alongside the Slice 1 owner-admission count.
The native boundary regression checks a bounded number of captures for a changed Room and
requires unchanged font-coverage and Material compiler inputs across the label edit. This is
diagnostic work accounting, **not** a cache or an alternative to physical-source proof.

### Release measurements after Slice 2

Built `noveltea-native-cli` in the Linux authoring Release configuration with **no temporary
profiling instrumentation**. The same `tests/native_cli/validation_performance.py` driver used
in Slice 1 ran with normal daemon routing, disposable Projects, a fresh owner per Project, and
three distinct Room-label edits. The median is for those three changes, not cold admission.

| Project | Slice 1 median edit | Slice 2 median edit | Reduction |
|---|---:|---:|---:|
| Feature Lab | 946.6 ms | 937.65 ms | 0.9% |
| 1 Room | 25.96 ms | 19.07 ms | 26.5% |
| 101 Rooms | 112.42 ms | 106.92 ms | 4.9% |
| 501 Rooms | 462.93 ms | 429.24 ms | 7.3% |

Slice 2 cold admissions were 3548.87, 108.88, 241.71, and 771.30 ms respectively;
unchanged validations were 13.63, 5.85, 9.73, and 22.42 ms. Full changed-label samples were
`[954.22, 930.64, 937.65]`, `[20.48, 19.07, 18.46]`, `[106.92, 107.32, 105.58]`, and
`[429.24, 424.95, 442.71]` ms in the same Project order. These are local samples without
statistical error bounds; the 200 ms Feature Lab investigative budget is **still unmet**.

### Verification and remaining work

- The Debug native disk-validation boundary passed **321 assertions in 2 test cases**, including
  exact source-generation conflicts, same-size binary Asset edits with restored timestamps,
  source additions/removals, transaction state, symlink escapes, and retained-owner admission.
- The relocated public daemon-owner suite passed its mutation, disk reconciliation, concurrency,
  restart, and ownership cases. The existing six-stage native CLI performance certification passed;
  its oracle and candidate are still the same native executable, so it is not a historical speedup
  comparison.
- The pinned `format-check` passed (719 C/C++ files). Feature Lab is already covered by its
  disposable Project measurement; no runtime-authored fixture change is appropriate for host-only
  CLI preparation behavior.

Next, focus on repeated whole-Project work during each successful validation: exact source scans
across nested proof boundaries, full Project assembly, portable-source projection, localization/font
coverage collection, and Material compiler evidence. Reuse *already observed* request-scoped
source identity only when the required pre/post external-boundary proofs stay intact. Avoid
independent freshness caches, watcher-only certification, or presentation-label special cases.

### Deep current-path profile: why a one-Room edit takes ~0.94 seconds

Follow-up investigation instrumented the **Slice 2 Release binary** with temporary per-process
wall-clock and thread-CPU phase timers. The same disposable Project/daemon benchmark ran again
with three successive Room-label edits per Project. The profiler was removed after collecting
the results. Feature Lab changed-label medians were **937.56 ms** in the first instrumented run,
**933.07 ms** after deeper localization instrumentation, and **933.14 ms** with filesystem-read
breakdown; instrumentation did not materially change the ~938 ms uninstrumented result. The
CLI's synchronous `project_read` median was **901.68 ms wall / 900.23 ms thread CPU**: the work
is mostly CPU and filesystem metadata/byte processing, not blocked on slow disk I/O or daemon
startup. Ordinary daemon/process overhead accounts for the difference from end-to-end time.

The first table is a **non-overlapping decomposition** of a single changed-label CLI call.
Values are medians of three edits; numbers are approximate and separately computed medians may
not sum precisely.

| Top-level operation | Median |
|---|---:|
| Public native Project validation including compiler-input preparation | 686 ms |
| Native font coverage execution after preparation | 16 ms |
| Shader tool invocation, compiler-cache verification, and material result handling | 107 ms |
| Final retained-session exact source-generation proof | 89 ms |
| Additional CLI/daemon/process overhead | ~40 ms |

Within the **686 ms native-validation request**, nested phases were:

| Validation phase | Median |
|---|---:|
| Initial retained authority observation | 19 ms |
| `validate_clean_project` | 230 ms |
| Complete Project preparation | 60 ms |
| Portable-source preparation and notice validation | 83 ms |
| Font-input localization projection | 177 ms |
| Material/Shader request preparation | 23 ms |
| Source-generation calculation | 60 ms |
| Other work around those phases | ~34 ms |

Inside `validate_clean_project`, a **pre-validation exact proof** takes ~47 ms, actual
`validate_project` ~89 ms, and **two post-validation exact proofs** plus cache publication
~94 ms. Within that ~89 ms validation, reconciling changed records consumes ~1.7 ms, while
~44 ms constructs a complete normalized Project snapshot and ~42 ms is spent in initial/final
source observation. The semantic contributor reuse is effective; repeated whole-Project
observations and reassembly are not.

Inside **177 ms of font-input projection**, `native_project_localization_view` consumes
~133 ms and the subsequent per-locale message projection ~44 ms. The localization view
calls `validate_project` **again** (~23 ms), prepares a working view (~5 ms), iterates all
validated record snapshots to extract structured messages/usages (~54 ms), and reprocesses
script/RML text sources (~43 ms). These operations are performed even for edits that leave
most records and script sources unchanged. Material input preparation adds another ~23 ms.

Inside **83 ms of portable preparation**, `native_project_bundle` takes ~64 ms: gathering
source paths ~6.5 ms and checking/reopening/reading/hashing the portable sources ~51 ms.
This is part of public `validate`, **not an export request**. Complete preparation (~60 ms)
does another source observation at both ends of its retained-snapshot route and still assembles
the full Project. Source generation hashes every admitted source again (~47 ms per invocation).
The final proof brackets another such generation hash with two membership observations.

#### Exact physical workload, per edit

`SourceAuthority::capture` performs **12 full scans per changed-label request**.
Each scan touches **370 non-binary source files / ~1,364,378 bytes**, even though only one
Room's semantic record/contribution is rechecked. That is approximately **4,440 file reads
and 16.4 MB of rehashed source bytes per edit** from SourceAuthority alone, excluding
generation hashing, portable-source checking, compiler/source analyses, and the broker's
own authority observations. The 49 captures logged across one cold and three changed
validations performed 18,130 source-file reads.

| Work inside one source capture | Median (49 scans) |
|---|---:|
| Canonical path/containment checking | 6.85 ms |
| Reading source bytes | 3.98 ms |
| Hashing source bytes | 4.27 ms |
| Directory traversal, other checks, and bookkeeping | ~3.8 ms |
| **Total per full capture** | **18.9 ms** |

The repeated 12 captures alone account for **~227 ms** per edit. Two generation hashes
cost approximately **94 ms** more, portable-source read/hash adds **~51 ms**, and the
shader-tool call adds **~103 ms**. These are distinct operations, but do **not** add them to
the nested tables above: they are already included in the corresponding top-level phases.
The shader stage's measured time is inside `noveltea_tooling_compile_shaders_json`; it
does not establish whether cached outputs were verified or actual shaderc compilation occurred
on those requests.

Cold Feature Lab validation in the same profile took ~3.55 s. The CLI request accounted for
~1.40 s of native Project preparation, **~1.57 s of font coverage execution**, ~0.44 s of
shader processing, and ~0.09 s for the final proof. Cold font and shader work are separate
optimization opportunities; they do not explain warm label-edit scaling.

**Conclusion and recommended next experiment:** This is *not* slow YAML parsing or a missed
incremental record-validator cache. First design a request-scoped immutable source identity
and prepared data view shared by clean-validation proofs, portable preparation, localization,
and final generation checking. Retain authoritative membership and transaction/symlink
observations bracketing publication, and retain byte-exact checks (especially same-size Asset
changes with restored timestamps). Then make localization messages/usages and shader validation
dependent on their actual per-record/source fingerprints. Instrument **capture count,
source-file reads, localization record walks, shader-tool invocations, and cache-hit counts**
at the real daemon boundary before claiming savings. Do not eliminate final external-change
checking or replace it with watcher/mtime hints.

### Exact duplicate-call accounting and shader cache-hit experiment

A follow-up source-level trace established the **12 source-capture calls** for a warm,
single-Room edit. All are complete source-inventory captures, not changed-path observations:

| Caller | Captures per changed validation |
|---|---:|
| `tooling_native_project_validation.cpp::validate` initial `observe_sources` | 1 |
| `clean_validation_cache.cpp::validate_clean_project` initial `proof` | 1 |
| `room_session.cpp::validate_project` initial and final `observe_sources` | 2 |
| `clean_validation_cache.cpp::validate_clean_project` two post-validation `proof` calls | 2 |
| `preview_preparation.cpp::prepare_complete_working` pre/post observations | 2 |
| `tooling_native_project_localization.cpp::native_project_localization_view` nested `validate_project` | 1 |
| `tooling_native_project_sync.cpp::current_sources` nested `validate_project` | 1 |
| `tooling_native_project_validation.cpp::validate` final source-generation proof's pre/post observations | 2 |
| **Total** | **12** |

The two nested localization `validate_project` calls return early from semantic validation
when the resident contribution snapshot is unchanged, but still perform a full physical
`observe_sources` each. The first validates the localization view; the second comes from
`native_project_localization_sources(session)` → `current_sources(session)`. Also,
`current_sources` reconstructs every Layout's inline Lua/RML analysis directly with
`analyze_project_text`, bypassing the session's already revision-keyed
`text_analysis_cache_` for those inputs. It re-parses normalized records and builds a
fresh source/occurrence list on each invocation.

`native_project_bundle(action="test-source-preparation")` returns the whole prepared
Project, the portable source-path list, and a complete map of exact source revisions, but
public validation only checks its `ok` or failure result. No consumer uses that newly
computed revision map. Rebuilding and hashing this map nevertheless costs ~64 ms
(~51 ms in checked reads/hashes). Similarly, `native_project_source_generation` rereads
and rehashes every source **twice** per public validation—at initial generation publication
and again during the final proof (~47 ms each)—without accepting the already verified revisions
from `SourceAuthority`.

The shader tool was investigated separately using **temporary audit instrumentation**, which
was removed afterward. On two consecutive warm, label-edited disposable Feature Lab requests,
the compiler returned **90 cache hits and 0 misses** on each. Yet its tool call still cost
~103–107 ms. Within a single cached request, **48 calls to
`run_embedded_shaderc(..., true)` consumed 76.9 ms**. This is the cache-hit path in
`ShaderCompilerService::compile_source_program`:
`cache_entry_matches` → `append_output(true)` → sampler-stage reflection preprocessing.
The compiled binary is cached, but its derived reflected interface/sampler evidence is
reconstructed through embedded shaderc. The remaining tool time includes file validation,
binary reflection, request/result processing, and other compile-service operations.

**Concrete next implementation boundaries:** (1) a byte-exact request-scoped Project
observation/proof context shared across outer validation and preparation, with re-observation
at genuine external boundaries; (2) persistent normalized/localization-message contributions
by record/source revision rather than independent full-project passes; (3) shader
reflection/sampler-stage evidence cached by compiler, binary and source-dependency identity,
with corruption and same-byte-change rejection; (4) a portable-source *check-only* interface
for public `validate` that does not build unused exported revision maps. Keep adversarial race
tests in each optimization. Do not equate a shader binary cache hit with having cached the
shader's derived validation evidence.

### External CPU profiler and syscall corroboration (2026-10-29)

The Debian 12 workspace now has `perf`, `valgrind`, `strace`, and `heaptrack` installed,
with `kernel.perf_event_paranoid=1`. All measurements below were made on **temporary
Feature Lab copies** with the actual resident native CLI owner attached, not on the user
Project or a short-lived client proxy. No production-source instrumentation was added.

**Baseline under sampling:** ten successive Room-label edits with the owner observed by
`perf record -e cycles:u -F 399 -p <owner-pid> --call-graph dwarf,8192` had a **933.565 ms
median**, recording 3,474 samples. Deep DWARF-stack report generation was prohibitively slow
on this release build, so a second eight-edit run used **flat** owner CPU sampling:
`perf record -F 599 -e cycles:u -p <owner-pid>`. It recorded 3,954 samples. The top
exclusive **sampled user-CPU cycle** percentages were:

| Symbol or category | User CPU cycles |
|---|---:|
| `noveltea::authoring::exact_source_revision` | **28.17%** |
| `native_project_source_generation` itself (excluding callees) | 2.85% |
| `__memcmp_avx2_movbe` | 3.85% |
| `_int_malloc`, `_int_free`, `malloc`, `malloc_consolidate`, `cfree` combined | **~13.2%** |
| `__memmove_avx_unaligned_erms` | 2.53% |
| `shaderc::PreprocessorImpl::pushFrame`, `expand`, `run` combined | ~3.44% |

These are *self* CPU samples, not inclusive call-path attribution or guaranteed end-to-end
latency reductions. In particular, `cycles:u` excludes kernel work. Hashing is the single
largest directly identifiable hot symbol.

**System-call counts:** `strace -c -f -p <owner-pid>` over **two** successful Room-label
edits reported 147,084 `readlink`, 93,234 `newfstatat`, 17,032 `openat`, 27,942
`read`, 16,488 `close`, and 3,564 `getdents64` calls. Tracing increased validation
latency to ~3.15 seconds per edit; do not compare those timings to untraced benchmarks.
To identify path multiplicity, a second `strace -e readlink -p <owner-pid>` captured
**73,542 `readlink` calls during one label edit**, for only 475 distinct paths.
**73,541** returned `EINVAL` (the expected no-symlink result), showing that the same
non-symlink path components are checked repeatedly rather than following useful links:

| Repeated path component | `readlink` calls, one edit |
|---|---:|
| `/tmp` | 12,810 |
| Disposable Project's temporary parent directory | 12,810 |
| Disposable Project root | 12,810 |
| `.../project/records` | 9,820 |
| `.../project/records/layouts` | 2,374 |
| `.../project/records/rooms` | 1,350 |

This validates the prior timing probes: whole-source `capture()` rehashing and repeated
`std::filesystem::canonical` / containment checks are real hot-path costs. Before optimizing
paths, preserve the security requirement that source inventory changes, symlink substitution
and concurrent replacements must not be mistaken for the same admitted bytes. A safe
architecture can hold verified directory handles / safely reuse common prefixes *within
an immutable observation* and recheck at meaningful external mutation boundaries, rather
than re-resolving each root component thousands of times.

**Callgrind feasibility:** `valgrind --tool=callgrind` successfully profiled a standalone
`--no-daemon` single-Room validation and counted 635,970,416 simulated instructions, but
the current Release build (`-O3 -DNDEBUG`, no `-g`) did not provide useful C++ source-level
names to `callgrind_annotate`. Source-annotated Callgrind analysis requires a separate
symbols-enabled optimized build; the single-Room direct CLI is **not** the daemon-backed warm
Feature Lab workload. The `perf` and `strace` conclusions above do not depend on that
extra build.

**Prioritization updated by independent profiler evidence:** first collapse redundant
source-generation/source-authority byte hashing and repeated containment resolution; then
fix the verified shader cache-hit preprocessing (~76.9 ms), and introduce incremental
localization projections. Continue testing with the exact daemon-owner benchmark, especially
same-size timestamp-restored Asset edits, source additions/removals and symlink substitutions.

### Source-authority and exact-proof deduplication implementation

The native validation owner now reuses exact source evidence at **explicit,
serialized internal boundaries**. An authoritative initial observation may be
supplied to `validate_clean_project`; its `validate_project` consumes observed
revisions, and still performs a real final observation when rebuilding semantic
contributions. Successful internal localization/font-input consumers reuse the
resident semantic snapshot instead of independently reentering `validate_project`.
Complete preparation still performs a fresh post-assembly observation. Public
validation observes sources again after deriving font and Material inputs; its
final source-generation proof continues to bracket byte-exact verification with
fresh external observations.

`native_project_source_generation` has an explicit observed-at-entry mode. It
reuses exact SHA-256 identities for source bytes hashed by the immediately
preceding authoritative observation, while **always rereading and rehashing
binary Assets**. Independent callers retain physical rereads. The clean
validation proof similarly reuses fresh text-source observations while
retaining a byte-exact binary Asset comparison before and after validation,
including same-size edits with restored timestamps.

Within `SourceAuthority::capture`, the path-containment check resolves
canonical parent directories once per capture, checks leaf symlinks
individually, and rechecks each cached parent and the Project root before
publishing a capture. No verified directory prefix is trusted across captures;
watcher events remain scheduling hints, not proof.

Disposable **daemon-backed Release** benchmarks (median of three changed
Room labels for each Project):

| Project | Before | After source-proof optimization | Reduction |
|---|---:|---:|---:|
| Feature Lab | ~934 ms | **743.19 ms** | ~20% |
| 1 Room | ~19 ms | **14.94 ms** | ~21% |
| 101 Rooms | ~99 ms | **66.93 ms** | ~32% |
| 501 Rooms | ~430 ms | **282.97 ms** | ~34% |

The 200 ms Feature Lab investigative budget is **not yet met**. Full
localization/font-input projection, portable-source preparation, and cache-hit
shader preprocessing remain outside this slice.

### Incremental localization projections and shared inline analysis

After committing the exact source-authority optimization as `b23227a7`,
localization preparation was profiled and optimized independently:

- `native_project_localization_view` retains **per-record source messages,
  named usages, presentation fingerprints, and guidance fingerprints** in
  the resident Project session. A record's normalized JSON is its local
  revision. Named Message key/ID bindings, structured Message ID overrides,
  and cross-record Archetype/Trait/Variable inputs are included in the
  dependency identity, so their edits invalidate affected projections. A
  Room-label change rebuilds the changed Room contribution but reuses the
  remaining records. The final translation/freshness projection still uses
  the current target locale and current localized messages.
- Native managed-source discovery separately retains the set of registered
  inline Lua text paths for each normalized record. It does not reparse
  hundreds of unchanged records to rediscover those fields.
- Localization's inline Lua named-usage scan and Layout Lua/RML source
  extraction now reuse `ProjectSession`'s exact-text source analysis.
  Reindexing an unchanged inline source no longer discards its existing
  lexical analysis. Changed source text reanalyzes from its new exact bytes;
  RML sources not in the main Lua index have a separate exact-text cache.
- The two redundant nested `validate_project()` calls in the internal
  localization view/source-discovery path were already removed in the
  source-authority optimization; they remain bypassed only for a prior,
  same-owner validated snapshot, with a final physical-generation proof
  performed by the outer validation.

The same disposable daemon-backed Release driver reports these medians:

| Project | Source-proof baseline | Localization optimized | Reduction |
|---|---:|---:|---:|
| Feature Lab | 743.19 ms | **691.71 ms** | 6.9% |
| 1 Room | 14.94 ms | **14.17 ms** | 5.2% |
| 101 Rooms | 66.93 ms | **52.93 ms** | 20.9% |
| 501 Rooms | 282.97 ms | **209.19 ms** | 26.1% |

The benchmark includes the original source-authority improvements, and
changed-label speedups are not a substitute for correctness. Dedicated
regression coverage checks that warm localization views are byte-identical
to fresh Project views after unrelated and localization-relevant edits,
that unchanged record/source-path projections are reused, and that altered
inline Lua text receives a new lexical analysis. The 200 ms Feature Lab
investigative budget remains unmet: portable-source preparation and
shader-cache preprocessing are still independently expensive.

### Shader cache-hit sampler evidence and portable validation check-only path

The native source-program shader compiler now stores the preprocessor-derived
sampler-stage map beside each cached shader binary in
`shader-cache/manifest.json` (`samplerStageSchema: preprocessed-v1`). The
metadata proof binds that map to the compiler/source/variant cache key and the
**freshly verified binary SHA-256**; malformed, absent, or stale metadata
falls back to real shaderc preprocessing and repairs the manifest. Reflected
binary inputs, video-alpha reservations, contract validation, browser shader
payloads, and byte-exact binary-cache corruption checks retain their original
paths. A separate shader compilation regression verifies initial, cached,
and corrupted-metadata reflection equality.

The portable source collector has a separate internal
`validation-source-check` action for **public validation only**.
`project_paths()` continues to check source membership, containment, and
ordinary-file safety; the check-only path also verifies stream readability,
then returns only success/failure instead of reopening and SHA-256 hashing
every source to construct an unused Project/revision-map response. Public
validation still requires fresh exact source-generation proof after derived
work. Crucially, **`test-source-preparation` is unchanged**: the daemon
shader/runtime/package worker uses its pinned full source revisions and would
abort if it received the check-only response. Regression coverage proves both
action contracts, including missing-source rejection. During verification,
that shared-action assumption caused a reproducible owner SIGABRT; it was
diagnosed under gdb and fixed by giving the lightweight operation a distinct
action, after which relocated daemon-owner certification passed.

Disposable daemon-backed Release benchmark (three changed-label edits per
Project; numbers are local observations, not a portable performance gate):

| Project | After localization optimization | After shader + portability changes |
|---|---:|---:|
| Feature Lab | 691.71 ms | **543.39 ms** |
| 1 Room | 14.17 ms | **14.70 ms** |
| 101 Rooms | 52.93 ms | **55.18 ms** |
| 501 Rooms | 209.19 ms | **217.25 ms** |

The Feature Lab reduction is approximately **148 ms / 21%** on this slice.
The small synthetic-Project changes are within run-to-run noise; their
shader/portable workload is far smaller. The 200 ms investigative Feature
Lab goal remains unmet. Remaining work includes complete Project assembly,
JSON allocations, Material compiler request preparation, and outer protocol
overhead.

### Incremental complete Project assembly and Material request reuse

After `06f77864`, native complete-Project preparation was changed to
retain a **session-local jsoncons complete Project DOM** and exact per-owner
normalized/source-text identities. A repeated call with the identical
prepared base Project, authored overrides, and test-error policy reuses the
existing DOM; it inserts only changed validated record contributors and
removes contributors deleted from the authoritative inventory. Any changed
base/override policy reconstructs the Project, and every call still runs
the existing post-assembly physical source observation and revision proof
before publishing a complete Project. The same byte-exact record identity
also guards the Layout-specific dependency shape fixup.

The serialized complete Project and its runtime Asset-reference closure are
still recomputed, as is the physical proof. Consequently this is a targeted
reduction in **record parse and materialization** work, not a blanket skip of
all preparation. No globally shared caches or timestamp-based assumptions
were introduced. Direct disk-authoritative validation reuses the immediately
preceding validated semantic snapshot for preparation only when its working
revision matches and a fully accepted localization model is already
available. Cold/independent preparations fall back to ordinary `snapshot()`.

The public Material compiler-input projection now uses
`material_shader_program_request` on the effective Material it just
resolved, avoiding an identical second `resolve_material` traversal.
Effective Material projection and the shader compiler's physical verification
remain unchanged.

An early build exposed an invalid `WorkingPreparation` destructor after
adding fields to the public preparation structure. Those fields were
removed and the instrumentation moved into the private complete-Project
cache; Valgrind and gdb identified the invalid free, and subsequent Release
validations and daemon certification no longer reproduce it. The
new regression compares repeated assembly, a Room-label edit, and a
fresh-session complete Project, and asserts that the warm edit projects
only its changed contributor.

Disposable Release daemon-backed benchmark medians:

| Project | Prior batch | After incremental assembly |
|---|---:|---:|
| Feature Lab | 543.39 ms | **530.10 ms** |
| 1 Room | 14.70 ms | **15.34 ms** |
| 101 Rooms | 55.18 ms | **49.51 ms** |
| 501 Rooms | 217.25 ms | **206.28 ms** |

Two runs of this slice measured Feature Lab medians of **517.72 ms** and
**530.10 ms**, compared to 543.39 ms before this slice. The difference is
modest and partly subject to measurement noise; the latter measurement is
shown above because it reflects the final overlay-precedence safeguard.
The total reduction from the original ~934 ms warm-label baseline is
approximately **43%**. The broader
200 ms investigative target remains open; further JSON and allocation
profiling is warranted rather than assuming all remaining time is spent in
Project assembly.

## Measured critical path (original baseline)

Temporary `steady_clock` phase probes wrote to a separate file, not CLI stdout/stderr.
No sampling profiler was available (`perf`, `gdb`, and Valgrind were absent).
These are wall-clock boundary measurements, not CPU attribution. Probes were removed and
the Release CLI rebuilt after measurement. Instrumented total time remained close to baseline.

Median exclusive top-level phases for the three changed-label requests:

| Phase | Time | Relevant implementation |
|---|---:|---|
| Native validation request, total | 701 ms | `native_cli.cpp::project_read` |
| Font coverage execution | 17 ms | `native_font_coverage` |
| Shader/material compile path and reflection | 113 ms | `native_material_compile`, `append_material_reflection_diagnostics` |
| Final source-generation proof | 265 ms | `native_project_source_generation_is_current` |
| Final response processing | 3 ms | `project_read` |

The remaining roughly 40 ms includes outer command/daemon routing and uninstrumented request
setup; it is not precisely attributed. Independently computed medians need not sum exactly.
The shader row measures the compile/cache path; it does **not** establish that shader machine
code is regenerated on each edit.

Breakdown within the native validation request (nested, **do not add to the table above**):

| Phase | Time |
|---|---:|
| Observe retained session | 19 ms |
| Admission | ~0 ms |
| `validate_clean_project` | 232 ms |
| Complete Project preparation | 67 ms |
| Portable-source preparation and distribution notices | 86 ms |
| Font coverage input projection | 174 ms |
| Material input preparation | 24 ms |
| Source generation identity and adjacent final preparation | 62 ms |

`validate_clean_project` itself spends approximately **48 ms in pre-proof**, **88 ms in
`validate_project`**, **94 ms in two post-proofs**, and **1.2 ms publishing the cache**.
Within the changed full snapshot, localization rebuilding takes approximately 35 ms;
record/project semantic checks take approximately 2 ms, inventory checks 4 ms.
Cache serialization/write is not the significant cache-related cost.

Cold validation has an additional major cost: **font coverage execution ~1,569 ms**.
That is separate from the 174 ms font-input projection and warrants a cold-path investigation
if startup becomes the next priority.

## Actual work and causal code paths

### Incremental record reuse is working

`tooling_native_project_validation.cpp::validate` reports, on each label edit:

- warm retained session: true;
- rechecked records/contributions: **1 / 1**;
- retained records/contributions: **305 / 305**.

`ProjectSession::validate_project` recognizes presentation-only updates and does not invalidate
the Room's entire dependency closure. Replacing this mechanism is not the first optimization.

The ~16 ms unchanged request is a broker-level exact-result hit. It does not run the same
validation stack cheaply: no corresponding inner validation probe appears. See
`native_cli_daemon.cpp::owner_process` and its bracketed source observations/result publication.

### Repeated source captures, then fresh admission

Across one changed-label CLI request, `SourceAuthority::capture` runs **11 times**:

- each capture reads/hashes **370 non-binary source files**, totaling about **1.36 MB**;
- each capture also observes **25 physical Asset entries**;
- aggregate: **4,070 source reads**, **15,008,213 bytes**, **275 physical Asset observations**;
- nine captures decode no YAML, one decodes the single changed YAML, and one decodes **307 YAML
  sources** from scratch.

These counters cover this source-authority implementation only. They exclude additional reads
from generation hashes, portable-source preparation, clean-cache binary proofs, font/shader
operations, and broker-side authority. They are not total filesystem syscall counts.

The full decode is explained by
`tools/editor_tool/tooling_native_project_generation.cpp::native_project_source_generation_is_current`:
it calls **`ProjectSession::open(root, error)`**, then computes a generation hash.
Measured time is **213 ms for fresh open**, then about **48 ms for the all-source hash**, plus
cleanup/dispatch. A supposedly cheap final freshness check recreates substantial Project state.

`native_project_source_generation` also rereads/hashes every present admitted source rather
than consuming already-computed exact identities. `clean_validation_cache.cpp::exact_proof`
rehashes physical binary Assets; its caller observes all text sources before each proof.
Those correctness obligations are real, but their repeated implementation is expensive.

### Broad preparation behind `includeFontCoverageInputs`

`tooling_native_project_validation.cpp::validate` does all of the following for public validate:

1. `prepare_complete_working` (another validation call and complete Project assembly).
2. `native_project_bundle(action="test-source-preparation")`, which collects portable paths
   and rereads/hashes their bytes, even though this command is not exporting a bundle.
3. `native_font_coverage_inputs`, which calls `native_project_localization_view`.
4. That localization view calls `validate_project`, `prepare_working`, collects record snapshots
   and builds the full message/usages projection.
5. Material owner inspection/resolution, followed by the CLI shader compile/cache path.
6. Another source-generation hash, then the fresh-session final proof described above.

A Room label is not a font or shader input, but it changes the all-Project generation and exits
the broker's exact-result fast path. These broader operations lack equivalent scoped reuse.

## Recommended optimization order and acceptance constraints

1. **Remove semantic re-admission from final freshness checking.** Verify the retained authority's
   current exact source generation without constructing another mutable ProjectSession. Keep
   root containment, membership, transaction, deletion, symlink, and concurrent-change checks.
   The measured final proof offers a roughly 265 ms opportunity, not a promise of saving all of it.
2. **Consolidate request-scoped physical proofs.** Identify which nested operations consume one
   already-pinned generation and which genuinely require a new external-boundary observation.
   Eliminate redundant capture/hash passes while preserving before/after publication checks.
   Never substitute size/mtime or an unverified watcher hint for exact binary content evidence.
3. **Make validation preparation narrow.** Reuse admitted normalized records/localization inputs
   rather than rebuilding a complete Project, portable bundle projection, and localization UI view.
   Cache font/shader evidence by the actual dependency inputs; invalidate font bytes, locale/text/
   font-stack changes, shader includes, interfaces, and Material changes correctly.
4. **Then refine the remaining core passes.** Localization currently rebuilds for a label change;
   source observation and normalized-index iteration also scale with total Project size.
   These are smaller than the surrounding repeated preparation but become important afterward.

Do not implement a label-only bypass that hides these costs for one benchmark. Add work-count
regressions at the actual daemon/public-validation boundary: retained session admission count,
source captures/reads, changed contribution count, and unrelated font/shader preparation count.
Existing contribution-reuse tests alone miss this problem. Compare fresh and resident diagnostic
results across valid, invalid, removed/restored, same-size Asset changes, and source races.
Re-run both Feature Lab and independent-Room scaling after each optimization slice.

## Original investigation verification and limitations

- Reproduced the slow path with a red-capable local budget assertion; it remains slow because
  this pass deliberately makes no production behavior change.
- Rebuilt `noveltea-native-cli` in the Release tree for probes, then rebuilt after removing them.
- Ran the existing native CLI performance certification: all six stages passed.
- Feature Lab: already covers the authored behavior; only temporary copies were edited.
- No permanent test changes: this is diagnosis, not a fix. Full engine/Web/editor suites and
  graphical smoke checks were not run because no engine/editor behavior remains changed.
- Next investigation can use the named boundaries above without relying on temporary logs or
  the original chat. No reduction in freshness/correctness guarantees is authorized by this report.

## 2026-10-30 continuation: retained localization invalidation

The native CLI still exhibited project-size-dependent latency after the earlier
hashing, file-cache and YAML-cache changes. On this Linux Release host,
`tests/native_cli/validation_performance.py` measured a median of approximately
**349 ms** for one changed Feature Lab Room label and **192 ms** for a changed
label in a synthetic 501-Room Project; unchanged requests took about 16 ms
and 23 ms respectively. The driver uses disposable Projects and three distinct
label edits, with resident daemon routing.

Temporary opt-in wall-clock probes identified several distinct phases for the
changed Feature Lab request: native validation ~220 ms; outer font coverage
~17-28 ms, Material compiler/cache checks ~15-22 ms, and final source-generation
proof ~33-34 ms. Within native validation, clean Project validation cost
~65-70 ms; ~41 ms of that was `ProjectSession::snapshot()`. The snapshot's
apparent Asset-alias validation block consumed ~35 ms, but more granular probes
and an independently verified alias-cache hit demonstrated the time was spent
**before** alias checking, in `validate_working_localization()`.

Root cause: `ProjectSession::observe_sources()` revoked the entire localization
cache whenever *any* `records/` YAML changed. The subsequently refreshed
Room also called `index_text_owner()`, which reset localization again for
any source-JSON change, even a top-level `label` edit. Both paths discarded
a valid full-Project localization generation for presentation-only changes.

The targeted fix recognizes a top-level label/description-only Room/Map edit
using the retained admitted record, a newly decoded source and the **exact**
revision from `SourceAuthority`. It preserves localization and text-source
analysis only when all other decoded fields match. A malformed, missing,
inexact, or non-presentation source change continues to invalidate both.
Complete source observation and final generation proofs remain unchanged.
The normalized-reference index also skips re-reading unchanged retained
records. Work counters (`localizationRebuilds`,
`referenceIndexedRecords`) now provide deterministic regression assertions
instead of a flaky time limit.

With instrumentation still enabled, median changed-label validation decreased
from approximately **344 to 309 ms** for Feature Lab and **193 to 175 ms**
for 501 independent Rooms. The localization rebuild phase itself disappeared
from the changed-label critical path; these are small samples and should not
be treated as hard performance budgets. The cold/unchanged paths remained
approximately comparable.

After removing all timing probes and rebuilding the Release executable,
the repeat run measured **306.12 ms** for Feature Lab and **182.96 ms** for
501 Rooms, versus the initial uninstrumented baselines of approximately
**349 ms** and **192 ms**. The remaining linear growth is real; a scoped
localization fix is not sufficient by itself.

This solves **one** invalidation error, not incremental performance in general.
The broader resident path still performs complete working-Project assembly
(~24 ms on Feature Lab), portable source preparation (~33 ms), font input
projection (~29 ms), Material preparation (~22 ms), initial/final physical
observation and the outer compiler/final proof. Prioritize bounded,
dependency-keyed preparation and reducing redundant physical reads, while
continuing to reject byte-exact source races. The editor addon
patch/save/Lua stage/save timings from the handoff were not remeasured here
and remain a separate, open investigation.

### Further continuation: cached complete-Project contributor snapshots

The `prepare_complete_working` path previously called `snapshot()` on **every**
validated record on every request even when its complete-Project assembly cache
reused those contributors. It now reads cached normalized/source JSON directly
for unchanged owners, and obtains existing exact record revisions from the
clean validator's admitted revision table. A monotonic validation-generation
counter prevents stale invalidation sets from forcing another full snapshot
pass when complete preparation is requested repeatedly without revalidation.
The test seam `complete_project_snapshot_reads()` confirms a cold Project
requires full snapshots, an unchanged repeat requires **zero**, and a changed
Room label requires **one**. Cold vs warm normalized complete Project content
is compared in the native disk validation test.

The change reduces actual repeated work but is **not** an end-to-end latency
breakthrough. With Release CLI on the same host, the manual daemon benchmark
measured median **311.15 ms** for a Feature Lab Room-label edit and **179.32 ms**
for a 501-Room label edit (compared with 313.29/179.26 ms before this slice).
An added Feature Lab Layout Lua comment-edit case measured **362.94 ms**. No
hard speedup claim is warranted from these small samples. The Lua case uses
three distinct comment edits of `records/layouts/feature-lab-hud/layout.lua`
in a disposable copy, leaving source project data unchanged.

Remaining validation performs several complete physical source observations
and generation proofs and broad portable/font/material preparation. Further
reductions require tracing these bounded phases and preserving the exact
same-size/same-timestamp edit and containment-race guarantees. A per-owner
snapshot count is a regression guard, not evidence the public CLI is fast.

### Deferred intermediate observation in native public validation

`prepare_complete_working()` normally performs an authoritative post-assembly
source observation. The native public disk-validation caller additionally
performs a later authoritative observation **after** preparing font inputs,
portable source inputs, and Material compiler inputs, followed by its final
exact source-generation proof. It now requests deferred intermediate
observation; other preparation consumers retain their original immediate
observation. Any physical change during preparation still prevents the native
validation response from succeeding at the later mandatory fence.

After rebuilding the Release CLI, the median Room-label edit fell from
**311.15 to 292.40 ms** on Feature Lab; the 501-Room label edit measured
**177.07 ms** (previously 179.32 ms), and the Feature Lab Layout Lua comment
edit measured **356.70 ms** (previously 362.94 ms). The isolated gain is
small and project-dependent. The native test directly checks that deferred
preparation performs no further source capture and that a subsequent edit is
detected by an authoritative observation. Broader scaling and the editor
addon Save/patch stage remain unresolved.

### Follow-up root-cause audit: current Release, warm single-Room edit

Re-profiled the current `1d421c27` native Release CLI with short-lived opt-in
wall-clock probes in both `project_read` and the resident disk validator. The
probes have been removed; no production behavior was changed by this audit.
The benchmark remains `tests/native_cli/validation_performance.py`, running
three distinct Room-label edits in disposable Projects through the real daemon.
Measured medians: Feature Lab **291.89 ms**; Feature Lab Layout Lua comment
**343.36 ms**; 1 Room **13.17 ms**; 101 Rooms **43.85 ms**; 501 Rooms
**162.46 ms**. Small sample sizes and variance preclude hard latency budgets.

Feature Lab Room-label edit, medians in milliseconds:

| Work | Median |
| --- | ---: |
| Native Project validation plus compiler input preparation | 192.45 |
| Font coverage execution | 16.92 |
| Shader compiler/cache verification | 15.47 |
| Final source-generation proof | 32.59 |
| CLI/daemon and other overhead, by difference | ~35 |

Within the **192.45 ms** native request (non-overlapping probes):

| Work | Median ms |
| --- | ---: |
| Initial complete physical source observation | 13.86 |
| Clean validation, including its own final observation | 30.49 |
| Complete Project assembly | 9.41 |
| Portable-source path checks | 32.33 |
| Font/localization input projection | 29.49 |
| Material/compiler input projection | 22.09 |
| Final physical observation | 20.04 |
| Exact generation computation | 3.28 |
| Response bookkeeping and other native work | ~32 |

The observed source-verification multiplication is structural, not a timing
accident. On this warm path there are **five** complete `SourceAuthority`
captures: the initial observed source delta, `validate_project()`'s final
observation, the validation request's final observation, and the two observations
bracketing `source-generation-proof`. Each `SourceAuthority::capture()` traverses
the same source directories and reads/hashes **all** tracked text sources,
not merely the changed Room. Feature Lab's earlier per-capture audit counted
370 such sources (~1.36 MB) plus 25 physical Asset references, implying
roughly **1,850 redundant-or-repeated text-source reads across the five
captures**, if that inventory remains unchanged. These are physical reads, not
1,850 semantic Room validations. The authoritative daemon owner additionally
performs **two** distinct broker authority observations, each of which begins
with `owner_authority_configuration()` recursively enumerating the entire
Project and then `ProjectAuthorityManager::observe()` traversing its manifest.
On this Linux host broker evidence normally uses size/inode/mtime rather than
rehashing every file; do not conflate it with the five native byte-exact scans.

Additionally, public `validate` always requests `includeFontCoverageInputs`.
Thus a changed Room's presentation label causes an entirely new portable source
check, localization/font-input projection, Material program projection and
shader compile/cache validation. The CLI's binary shader cache hits do not
mean its derived evidence is free. For unrelated Room labels, these
authoritative inputs should be reusable under their own exact dependency keys,
with invalidation for actual localization, font, shader or Material changes.

**Root cause:** semantic record invalidation is already scoped (one Room), but
the outer **certification and source-authority pipeline is keyed to the entire
Project**. Every legitimate single-record edit misses the whole-Project exact
result cache and redoes several full-source proofs plus independently scoped
global compiler/input checks. It is wrong to call this a cold validation:
the mutable Project and its unchanged semantic contributions remain resident.

**Next required engineering work:** consolidate the native and broker authority
around request-scoped immutable source evidence with a bounded pre-/post-
publication fence; avoid re-reading the same exact text generation at every
internal boundary; build and retain independent portable path/font/localization/
Material/shader validation contributions keyed by their *actual* dependencies.
When authority is uncertain, fall back to a complete physical scan. Preserve
symlink/replacement checks, additions/deletions, same-size edits with restored
timestamps and concurrent mutations. A valid production optimization must
include an outer daemon/public-CLI work-count regression for source captures,
source reads and unrelated compiler/preparation calls—not merely
`recheckedRecords == 1`. Do not replace exact physical authority with
size/mtime-only cache hits.

**Decision update, 2026-10-30:** The last sentence above describes the
strict behavior assumed during the original investigation, **not** the newly
accepted warm-validation policy. Compiler-style metadata reuse and watcher-
directed invalidation are now explicitly accepted, with a documented
timestamp-preserving-edit tradeoff, optimized (not removed) containment checks,
XXH3 local revisions and a resident inventory. The four accepted decisions,
their scope and the still-unimplemented end-to-end validation reuse proposal
are tracked in
[CLI_INCREMENTAL_VALIDATION_PLAN.md](../../editor/CLI_INCREMENTAL_VALIDATION_PLAN.md).

### #585 source-relationship impact qualification (2026-10-31)

The committed reference-machine baseline is
[`cli-performance-baselines/validation-2026-10-31-release.json`](cli-performance-baselines/validation-2026-10-31-release.json)
at `0ac2e181`. The separately retained post-change evidence is
[`cli-performance-baselines/validation-2026-10-31-source-impacts.json`](cli-performance-baselines/validation-2026-10-31-source-impacts.json)
at `345317e3`. Both were captured on `reference-linux` (Ryzen 7 5700G), with
matching Release CLI and Release Node-API addon builds, the same profiler,
disposable Project/cache conditions and three-repetition harness. The new run
was performed from a clean working tree. Figures below are median elapsed
milliseconds for matching scenarios; they are *observations*, not CI budgets.

| Scenario | Baseline | Post-change |
| --- | ---: | ---: |
| Feature Lab, warm saved Room label | 323.31 | 247.42 |
| Feature Lab, warm Layout Lua source edit | 347.79 | 270.82 |
| Feature Lab, unchanged resident | 328.37 | 251.36 |
| Feature Lab, uncached start | 3440.47 | 3062.35 |
| 501 Rooms, warm saved Room label | 167.99 | 116.79 |
| 501 Rooms, unchanged resident | 152.07 | 109.62 |
| 1 Room, warm saved Room label | 13.17 | 12.14 |

For the **Feature Lab warm saved Room-label** request, median native
end-to-end counters changed as follows: source captures **5 → 1**, directory
enumerations **205 → 0**, byte reads **2268 → 419**, and content hashes
**3813 → 1964**. Semantic record rechecks and contribution rechecks stayed at
**1 → 1**. Font coverage, shader compile, final generation proof, font input
preparation, portable path preparation, and Material/shader preparation
invocation counts were unchanged (**1, 1, 1, 1, 1, and 13**, respectively).
For the **501-Room** warm saved label request, captures **5 → 1**, directory
enumerations **30 → 0**, byte reads **2559 → 5**, hashes **2561 → 7**, and
semantic contribution rechecks **1 → 1**.

Per-state diagnostic digests matched **for every sample** across all four
project inventories (Feature Lab, 1, 101 and 501 Rooms). The #585 native
certification also tests RCSS-only source edits with no parent RML reparsing,
warm graph queries with zero repeated Lua/RML/RCSS tokenization, and focused
editor preview/resource field impact. No separate pre-change RCSS-only latency
sample is claimed, because that operation was not present in the original
benchmark fixture.

**Attribution limit:** these two revisions span other incremental-authoring
optimizations (#582–#584), including source-authority capture changes. The
large reductions in physical source work are an end-to-end comparison across
that range, **not** evidence that #585 alone eliminated those captures. The
specific #585 avoided work is established by the source-analysis work-count
certifications, not by attributing all elapsed-time changes to this ticket.

### #635 retained localization validation for dirty Room text (2026-11-15)

**Scope:** native `ProjectSession::patch` on a Room's `data.displayName` or
inline `data.description.source.text`, before a disk Save. A physical Save
changes SourceAuthority's admitted generation and is intentionally not covered
by this warm unsaved-Patch fast path. `Save All` and general validation retain
their existing whole-Project guarantees.

Previously, every Room Patch invalidated the working localization result. The
native validator reused unchanged structured-source YAML projections (#632),
but still assembled, serialized and checked the *whole* generated localization
model, then rescanned all dialogue cues. The retained cache now remembers a
fully accepted model, its exact observed physical revisions, i18n overlays,
dirty record inputs, managed analyzed-source identities and per-record source
contributions. It reprojects the structured sources (only the edited Room is
rechecked), identifies changed Message IDs, validates only the changed
generated Message fragments with the generated contract, and checks only their
translated consumers using the existing cross-fragment rules. No alternate
schema or semantic-validator implementation is introduced. Sparse Room
descriptions also contribute their schema-default `plain` TextContent source.

**Proof / conservative fallbacks:** incremental checking requires an intact,
complete SourceAuthority revision view, identical observed physical sources,
unchanged i18n inputs and managed text analyses, and a stable set of
structured Message IDs. Every dirty record input is compared; changed inputs
must be existing Rooms whose *only* semantic changes are display-name or inline
description text. Room changes involving other fields, tracked-source pointers,
changed source/locale policy, record addition/deletion, changed generated-ID
membership, non-Room edits or uncertain physical authority fall back to the
full fragment/model/cue validator. Failed incremental diagnostics never become
the retained accepted baseline. The emitted diagnostic paths, codes, messages,
order and source provenance are compared with fresh full validation in
`native_authoring_localization`, including invalid → fixed → invalid edits,
translation placeholder mismatch, locale mutations, Room deletion/recreation
and lost watcher coverage. `native_authoring_presentation_edit` additionally
proves repeated *unsaved* Room Patches avoid full model/cue work.

**Release measurements** on the development Linux host, Feature Lab copied
into a disposable directory, 20 repetitions per field (first warm-up excluded):

| Path | Warm median | P95 | Full localization validations | Changed Message checks | Physical localization YAML reads |
| --- | ---: | ---: | ---: | ---: | ---: |
| Native Room display-name Patch | 15.29 ms | 17.75 ms | 0 / 19 | 19 / 19 | 0 |
| Native Room description Patch | 15.32 ms | 18.22 ms | 0 / 19 | 19 / 19 | 0 |

Run with `build/issue-601-release-ninja/tools/project_authoring/noveltea-project-session-certify
--profile-unsaved-room-patches tests/projects/feature-lab`. This profile
reports `meanStructuredProjectionMs`, `meanTranslationDependencyMs`,
`meanProjectSnapshotsMs`, and full-versus-incremental work counts. The
historical 42.48 ms display-name and 42.10 ms description medians came from
`--profile-presentation-edit`, which **saves after every Patch**. Thus these
figures describe different workload profiles, and their difference must not be
presented as a controlled pre/post optimization result. The new unsaved-patch
profile is the appropriate benchmark for this cache's intended eligibility.

The **real Release Node-API addon** now measures **19.56 ms median / 20.79 ms
p95** for display-name dirty Patch and **20.44 ms median / 21.58 ms p95** for
description (19 warm samples each), using
`node editor/scripts/benchmark-native-localization-patches.mjs
build/native-authoring-host/noveltea-authoring-node.node`. The issue's earlier
same-host **patch-only** addon baseline was **43.49 ms median / 45.70 ms p95**
on one inspected Room. Compared with that workload, the new display-name
median is approximately **55% lower**, although the separate benchmark harness
and normal run-to-run noise limit precision. These are latency comparisons,
not proof that every millisecond was spent inside localization validation.

A repeat after the final translation-rule extraction reported native medians
**16.41 / 16.87 ms** (display-name / description) and addon medians
**20.46 / 19.63 ms**. The native description p95 in that repeat was
**36.89 ms** during concurrent host checks, versus 18.22 ms in the first run.
Treat these timings as development-host evidence with scheduler noise, not
deterministic or cross-host CI thresholds.

**Remaining latency:** on the new warm dirty-Patch profile, snapshot
publication itself averages 7.8–8.1 ms; structured-source projection takes
about 0.63 ms, and translated-dependent checking about 0.15 ms. These are
independently measured phases, not an exhaustive CPU breakdown of the whole
Patch. Further latency reduction should target Project snapshot publication
and record patch preparation separately; do not remove source-authority or
cross-fragment validation fences to gain another few milliseconds.

### #636: Source-proven Patch publication and immutable record baseline reuse

After #635, the unsaved-Project Patch path still assembled the complete editor
Project snapshot at both entry and publication, validated a Room's unchanged
disk baseline repeatedly, and reparsed working/baseline JSON for sparse
effective-field projection and conflict cleanup. #636 reuses the preceding
Patch's published snapshot **only as the next diagnostic baseline**, when the
native source-authority fence proves the same physical generation, the
working revision is identical, and no intervening inspection/compiler
publication changed the editor view. Every changed Patch still assembles a
fresh post-mutation Project snapshot with the full cross-owner validation and
diagnostics. Recovery, structural batches, source conflicts, watcher-uncertain
sessions, and non-Patch mutations retain their existing conservative paths.

The reuse proof runs at the *next Patch's entry*, not when the preceding Patch
finishes. An eager extra fence after Patch was tried and rejected: it consumed
tracked filesystem changes and inadvertently revoked authority for subsequent
scoped Saves. The native Project and structural journal tests caught that
regression; keeping publication side-effect-free restored both tests.

`RoomSession::patch` now uses its prior effective working/baseline values for
ordinary projection, retaining explicit validation when baseline evidence is
unavailable. `RoomSession::snapshot` also retains the immutable normalized
disk baseline across changes to working JSON, provided its exact disk
revision and Layout companion inputs match. Sparse default reconstruction,
typed reference projection, editable-invalid records, source CAS and atomic
multi-owner rollback are exercised by
`native_authoring_patch_publication` and the existing native session suites.

**Release, same development host, Feature Lab disposable copies.** Each
measurement is 20 Patches with the first excluded, reported as median / p95
in milliseconds. The before-#636 figures were remeasured on #635's parent
implementation using the *same unsaved-patch workload*, not the older
save-between-patches profile.

| Workload | After #635, before #636 | After #636 |
| --- | ---: | ---: |
| C++ Room display-name, one inspected | 15.48 / 17.40 | **9.77 / 11.41** |
| C++ Room description, one inspected | 14.85 / 16.07 | **10.00 / 11.68** |
| C++ Room display-name, 17 inspected | Not recorded | **10.39 / 12.14** |
| C++ Room description, 17 inspected | Not recorded | **10.39 / 11.32** |
| Real Node addon Room display-name, one inspected | 19.97 / 21.49 | **14.02 / 15.16** |
| Real Node addon Room description, one inspected | 20.31 / 23.96 | **13.48 / 16.03** |
| Real Node addon Room display-name, 17 inspected | Not recorded | **14.84 / 15.74** |
| Real Node addon Room description, 17 inspected | Not recorded | **14.65 / 15.42** |
| Real Node addon Project title, one / 17 inspected | Not recorded | **17.51 / 19.54**; **18.70 / 20.50** |
| Real Node addon Room exit target, one / 17 inspected | Not recorded | **67.29 / 69.53**; **75.33 / 86.96** |
| Real Node addon Room + Project batch, one / 17 inspected | Not recorded | **25.63 / 27.33**; **26.89 / 32.32** |
| Real Node addon Room inverse Patch, one / 17 inspected | Not recorded | **14.17 / 15.56**; **14.47 / 15.41** |

The warm C++ profile now observes **19 Project snapshot assemblies and
19 source-proven baseline reuses per 19 Patches** (one assembly instead of
two). Mean cumulative Project snapshot assembly time is about **5.25–5.81 ms
per Patch**, versus **7.6–8.0 ms** after #635 and before #636. Incremental
localization still performs one changed-Message check per Patch; it performs
**zero full localization-model validations and zero physical localization YAML
reads** for these warmed, unchanged-source Room edits. Structured-source
projection averages about 0.62–0.64 ms and translated-dependent checks about
0.14–0.15 ms. Physical exact-revision CAS checks remain mandatory and are not
counted as localization YAML reads.

An exploratory `perf record -g` on the C++ profile attributed significant
sample overhead to string comparison (`memcmp`), allocator traffic and
JSON parsing/validation. Those samples include benchmark setup and are
*not* an isolated Patch-only allocation census. The remaining one-snapshot
Project assembly and record patch/validation costs account for the measured
gap without attributing unmeasured milliseconds to specific functions.

Reproduce using:

```sh
build/issue-601-release-ninja/tools/project_authoring/noveltea-project-session-certify --profile-unsaved-room-patches tests/projects/feature-lab
build/issue-601-release-ninja/tools/project_authoring/noveltea-project-session-certify --profile-unsaved-room-patches-17 tests/projects/feature-lab
node editor/scripts/benchmark-native-localization-patches.mjs build/native-authoring-host/noveltea-authoring-node.node
node editor/scripts/benchmark-native-localization-patches.mjs build/native-authoring-host/noveltea-authoring-node.node --additional-inspected=16
```

**Target status:** on this run, the one-inspected C++ display-name median
meets 10 ms, description is approximately at the threshold, and 17-inspected
medians remain about 0.4 ms above it; all common Room p95 values are under
20 ms. Real addon Room p95 values are also under 20 ms. A prior run saw a
single >20 ms native p95 outlier under different host load; these are
non-deterministic local measurements, not CI performance assertions.
Dependency edits and broad batches intentionally retain full semantic work
and are separately reported rather than classified as presentation edits.
The addon inverse benchmark measures native Patch/ack serialization, **not**
renderer draft flushing or complete Ctrl+Z-to-visible-update latency; #602
owns that renderer pipeline and needs independent interactive measurement.

#### #636 closure qualification: buffered Undo and wider Patch workloads

The renderer's `undoAsync` now emits two distinct browser Performance
measurements: `noveltea.project-edit.undo-field-flush` (Undo entry through
all pending field flushes) and `noveltea.project-edit.undo-to-native-ack`
(Undo entry through the acknowledged inverse command). Both are emitted
from the **real renderer command path**, not inferred from a C++ Patch
benchmark. Inspect these in the running editor's DevTools Performance
timeline; the latter includes the flush and queued native acknowledgment.
Invalid raw input or unsuccessful flushing still blocks Undo and must not
be reported as a successful inverse-command acknowledgment.

`native-field-drafts.test.tsx` also runs **21 buffered Undo cycles**, with
the first excluded and each cycle staging a field, flushing it through the
normal command queue, submitting the inverse command, and checking the
restored Project and cleared overlay. Its in-process native-ack **test
fixture**, not Electron or the real addon, measured **0.505 / 0.625 ms**
for the flush and **0.900 / 1.076 ms** for the whole Undo (p50 / p95,
20 warm measurements). These values characterize *renderer test-host*
overhead; they must **not** be added naively to standalone Node measurements
or called packaged-editor Ctrl+Z timings. Packaged-editor timing remains
environment-dependent and can be collected with the new real-path marks.

The separate Release C++ matrix is available via
`noveltea-project-session-certify --profile-unsaved-patch-matrix` and
`--profile-unsaved-patch-matrix-17` with the Feature Lab path. It exercises
20 unsaved commands per workload (first excluded), not Save or UI repaint.
This complements the real addon matrix with matching workloads and reports
snapshot counts/durations, baseline reuse, instrumented physical read
calls, affected-owner counts, and diagnostic counts.

| C++ Patch workload | 1 inspected (p50 / p95 ms) | 17 inspected (p50 / p95 ms) |
| --- | ---: | ---: |
| Room display name | 9.61 / 10.28 | 10.61 / 11.99 |
| Room description | 9.55 / 10.56 | 10.47 / 11.56 |
| Project title | 13.62 / 15.06 | 14.42 / 15.38 |
| Room exit target | 60.88 / 63.34 | 60.31 / 62.66 |
| Room and Project batch | 19.88 / 20.87 | 20.82 / 23.32 |
| Room inverse Patch | 9.75 / 11.98 | 10.43 / 11.89 |

Every workload recorded **one Project snapshot assembly per command** and
19/19 source-proven prior-publication reuses after warm-up. The exit-target
change requires full dependent semantics, with ~55 ms of each ~60 ms command
spent in Project snapshot validation; it is **not** eligible for a
presentation-only bypass. The Project-title profile performs more physical
read work because the manifest changed; it is measured separately for that
reason. These `FileByteReads`/transaction read counters reflect instrumented
read operations, not a deduplicated filesystem syscall trace. CPU profiling
also observed substantial JSON parsing, memory comparison and allocation
costs; a per-Patch allocation census was not produced.

The existing C++ baseline still stages clones of the already-open sessions
for batch rollback. With 17 inspected Rooms, narrow edits increase median
latency by about 0.9–1.0 ms, so replacing the tested all-or-nothing
transaction mechanism with ownership-sharing would add risk without
meaningfully addressing the remaining snapshot/semantic-validation costs.
The remaining ~0.5–0.6 ms above the 10 ms median target in the 17-inspected
case is documented rather than accepting weaker revision or source
authority guarantees. Feature Lab needs no authored changes: this is an
editor-native session and command-path optimization, not a runtime story
behavior change.
