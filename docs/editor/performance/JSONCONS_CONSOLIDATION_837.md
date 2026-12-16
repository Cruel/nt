# Native JSON consolidation (#837)

## Current qualification status

The implementation is reconciled with master `1a0d88f80` on the isolated
issue branch. The linked Linux Debug suites passed 1,558 cases and 123,770
assertions, and the Web Debug engine, public-header probes and player linked.
The normal production CLI staging command then completed against clean
commit `921e1461096b547a25ad0203c4a2cfc320ce0ca8`. Its installed closure
check, full public CLI contract and repeat Feature Lab validation/export
passed. Feature Lab's entire 5,750,393-byte package is still identical to
the original before/after measurement, including all entry bytes and order,
the compiled game, manifest and Save Contract. No schema or protocol version
was changed. The original matched performance measurements below remain the
isolated migration comparison; the reconciled build includes other features.

All five rebuilt addon/exception-mode/compiler fixture certifications and
25 production qualification unit tests passed. Actual production renderer
and Electron bundles also built, and their bundle and production-closure
policies passed. The aggregate editor build is separately blocked by the
existing #607 control-coverage inventory guard (two unclassified humanoid
modules and seven changed control callback inventories). The entire tracked
`editor/` tree is identical to master; the guard and snapshot are unchanged.
Do not treat independently successful bundle/closure checks as a pass of
the aggregate build. Browser execution and non-Linux release platform
certification were not performed here.

The subsequent sections retain the chronological qualification evidence;
earlier interim limitations are superseded only by explicitly recorded
later successful checks.

## Intentional parser compatibility exceptions

The jsoncons migration preserves the existing valid-document wire formats,
canonical serialization and hashing contracts. Two input-policy differences
are accepted rather than introducing another parser, an extra traversal or
a maintained dependency fork:

- General JSON DOM decoding retains jsoncons's first-value policy for duplicate
  object keys, including nested objects. The former nlohmann parser and
  JavaScript `JSON.parse` keep the last value. RFC 8259 recommends unique
  names; NovelTea interchange requires unique keys for portable interpretation.
  Existing explicit duplicate-key rejection (notably Data Asset ingestion
  and restricted authored YAML) remains in force.
- On the checked native decoding path, extreme binary64 underflow such as
  `1e-999` is rejected instead of rounding to zero. This does not relax
  rejection of nonfinite and overflowed values.

Project validation and semantic compilation are native-authoritative after
#817 and #832. The editor still performs local syntax, editing and transport
checks. Restricted YAML parsing rejects duplicate keys, and ordinary DOM
serialization across the editor/native boundary cannot emit duplicate keys.
External JSON interpreted independently by both languages must use unique
keys. The compatibility exceptions do not authorize drift in well-formed
compiled packages, revision identities, or Save Contracts.

The pinned-parser behavior is covered by `tests/core/json_access_tests.cpp`.

## Pinned jsoncons object merge

The sorted DOM's rvalue `merge_or_update` overload in jsoncons 1.10.0
can omit a new member between existing members. Use the const-reference
overload for source objects (including temporary objects). The standalone
render transport's frame-identity certification exposed this during
migration. Authoring lowerers must preserve both inserted and overwritten
members; this is not an accepted wire-compatibility exception.

## Interim host verification

The Linux Debug `noveltea_narrative` library builds with the shared jsoncons
target. An isolated library-linked probe evaluated every case in
`tests/fixtures/narrative/conformance.json`: all 37 matched the pinned
diagnostics, record hash, and projected coverage hash. The same probe
successfully generated metrics, readiness, and context reports for the
36-record reference Story. Narrative CLI coverage/report translation units
pass syntax checks; their actual CLI dispatch and response envelopes remain
subject to end-to-end certification.

`native_cli_test_catalog_certification` passed after rebuilding the independent
native Test catalog target with jsoncons, covering audio, player-loop, and
spatial-clickable projection. These intermediate checks do not replace the
complete native CLI, editor, platform, and package qualification.

The model inspection/import, asset import, entity/reference commands,
portable bundle, font coverage, shader compiler/cache, disk and downstream
validation, working runtime artifact preparation, and native Project command
dispatch translation units now pass Linux Debug syntax checks against
jsoncons. These are compile-only checks; behavioral and full-link
qualification remain outstanding.

The main CLI, agent kit, ComfyUI, platform export staging, daemon transports,
broker, and runtime cache also pass Linux syntax checks against jsoncons.
The daemon uses one checked streaming admission path across platforms;
ASCII-escaped snapshot serialization preserves its byte-bounded chunks.
The initial 52 affected test/certification translation units have successful Linux
Debug syntax-check results using the existing compilation database with the
pinned jsoncons include path. A subsequent indirect-alias audit identified
and migrated the working validation worker and macOS/Android export tests;
all three pass syntax checks against the regenerated Linux Debug compilation
database. The focused JSON-access regression binary
passed 123 assertions in 11 cases. These results are not a fresh full
build or an execution of the migrated test suites.

The first-party source and dependency inventory no longer contains a direct
nlohmann consumer; remaining references outside documentation are intentional
policy-checker rejection cases. The JSON and module boundary policy scripts
and their verification scripts passed. Active architecture and build
documentation has been updated to describe the shared jsoncons dependency.

## Mixed exception-mode integration resolution

Each header-only C++ namespace must have a consistent exception configuration
within a linked binary. The earlier intermediate build applied
`JSONCONS_NO_EXCEPTIONS=1` to the runtime, but the native host authoring
targets still instantiate jsoncons with exceptions enabled. This is not
merely a theoretical concern: Linux Debug's existing
`save_state_codec.cpp.o` and `contracts.cpp.o` both define the weak symbol
`jsoncons::basic_json<char, jsoncons::sorted_policy, std::allocator<char>>::as_string_view() const`.
The former calls `std::terminate` on conversion failure, while the latter
calls `__cxa_throw` with `jsoncons::conv_error`. The two object files have
1,904 common jsoncons-related function symbols, 163 with differing sizes.
The selected inline definition must not depend on link order.

The solution fixes `JSONCONS_NO_EXCEPTIONS=1` on the shared runtime/CLI
interface target and privately remaps the namespace token to
`noveltea_authoring_jsoncons` for the existing exception-enabled
schema/YAML/session libraries and their own certifications. They exchange
strings and typed results, not DOM objects, with the compiler and runtime.
Both configurations use the exact same immutable source pin; no upstream
patch, compatibility wrapper, duplicate reader or new wire is involved.
The shared codec header rejects the private namespace and the CMake JSON
boundary and compiler policy checks reject leaked/missing configurations.

The regenerated Linux Debug compile database contains 303 nonthrowing
jsoncons-consuming translation units and 40 private authoring translation
units, with no missing or conflicting mode flags. The linked
`native_jsoncons_exception_mode_isolation` CTest passes, exercising the
same conversion function under both namespaces, malformed input via the
real authoring contract API and nonthrowing runtime admission before and
after host error recovery. Symbol inspection confirms distinct
`jsoncons::basic_json::as_string_view` and
`noveltea_authoring_jsoncons::basic_json::as_string_view` definitions.
The ordinary YAML certification, render-transport certification, and
retained Test-catalog certification also pass (four linked CTests total).
The updated JSON boundary checker fixtures, module boundary checker and
schema-version policy pass. The complete native CLI and other linked behavior gates remain
necessary; this regression does not replace them.

The configured Linux Debug vcpkg status database has no nlohmann-json
package, and the shared LIEF build has `LIEF_ENABLE_JSON=OFF`. No nlohmann
include path occurs in the regenerated first-party compile database.
The private authoring namespace may add duplicate header instantiations to
host binaries, so native CLI size and performance remain measured acceptance
items rather than assumed improvements; no private variant is linked to
players.

The Linux Debug `noveltea_content_tests` executable now builds and links.
Its initial execution exposed migration-sensitive fixture construction:
singleton brace assignment is scalar rather than array, indexing does not
implicitly grow arrays, and assigning a member proxy to another member in
the same object can produce null. The latter was reproduced independently
against the pinned headers. Use explicit array construction and sizing, and
materialize JSON values before copying or mutating their owning DOM. The
identified test fixtures and the CLI diagnostic source URL copy were
corrected. The rebuilt Linux Debug content suite passed all 201 test cases
and 4,730 assertions (`--order lex`, `/tmp/nt837-content-test4.log`).
The subsequent Linux Debug domain, runtime, and presentation suites also
build, link, and pass in full:

| Suite | Cases | Assertions | Log |
| --- | ---: | ---: | --- |
| Domain | 65 | 1,429 | `/tmp/nt837-domain-test.log` |
| Runtime | 140 | 3,673 | `/tmp/nt837-runtime-test2.log` |
| Presentation/save state | 314 | 68,704 | `/tmp/nt837-presentation-test2.log` |
| Content (above) | 201 | 4,730 | `/tmp/nt837-content-test4.log` |
| Total | 720 | 78,536 | |

The runtime fixture needed an explicit empty occupants array before
appending; jsoncons does not implicitly construct an array on push.
The presentation suite needed the existing master correction
`df2bf55f3` to the stale Ozz payload-offset test, independently of JSON.
The worktree now contains that exact correction; reconcile it with
master during integration rather than modifying the Ozz codec.
The media cache and font ledger readers now check parsed values and
required member presence before nonthrowing DOM access. A corrupted
font-ledger atomic rejection regression was added but awaits the full
host tooling test build. The focused-render media corruption certification
also exercises invalid JSON and a same-size object with a missing hash key;
the Python source parses, but the linked CLI test remains outstanding.
Additional same-object copies in native lowering, validation and narrative
diagnostics were materialized before inserting into the DOM.

A bounded Linux Debug native CLI build completed 123/190 scheduled steps
without reported compilation errors, including the Lua, authoring-session,
narrative, PE and text-tooling static libraries
(`/tmp/nt837-cli-build.log`). The CLI/worker link is still outstanding.
Five additional linked host authoring certifications passed: flow operations,
RoomSession, RoomMap, material and YAML transaction
(`/tmp/nt837-authoring-cert-test.log`); the earlier four linked certifications
remain passing. Together with the four full native suites above, this is
substantial partial qualification, not final CLI/editor or release evidence.

The resumed Debug CLI build completed all remaining 67 steps, linking the
engine worker, engine, native compiler, focused preview preparation,
tooling and actual CLI executable (`/tmp/nt837-cli-build2.log`). A direct
worker smoke test verified malformed UI JSON returns a structured failure
and exit 1, and malformed or duplicate-key render frames return exit 2
without publishing output. This does not replace rendered-pixel witnesses.

Linked CLI testing found and corrected object/array traversal mistakes in
bounded narrative readiness and typography lowering (fontFamilies/styles
are keyed maps), and the single-program shader compiler request now
constructs an explicit object. The rebuilt CLI passes narrative,
narrative metrics, routes, coverage (including malformed external Test
report), and Agent Kit certifications. Earlier metrics/routes/coverage
results were obtained before the final readiness/typography/shader fixes;
the narrative and Agent Kit retest is in `/tmp/nt837-cli-retest.log`.
The Feature Lab Debug CLI `--json --no-daemon ... validate` exits 0;
its response matches the preserved pre-migration cold validation response
byte-for-byte after replacing the absolute projectRoot value. This is
output parity, not an optimized timing comparison
(`/tmp/nt837-feature-lab-debug.json`).

The public CLI contract retest passed relocated help/version, physical
mutation/lifecycle/validation, narrative-reference and unbound-export
checks, but aborted at the subsequent authored-spatial validation
(`/tmp/nt837-cli-contract-retest.log`, contract.py:545). The preserved
full-contract reproduction (`/tmp/nt837-full-contract-1ksosd3q`) established
that the failing case was explicit empty Composition inputs/signals, not
the initial spatial fixture. Corrected keyed-map traversal in Composition
lowering, signal payloads, Save Contract input/signal declarations,
external clip catalogs and character-pose node overrides. The preserved
failing Project now validates successfully
(`/tmp/nt837-spatial-empty-retest.json`).
The native tooling suite built and passed 38 cases before a Controller
action validation abort. The debugger located another keyed-map mismatch
in Scene activity outcome lowering; corrected it, and the isolated
Controller regression passed (18 assertions). All 20 lexically subsequent
tooling tests passed in isolated executions (631 assertions); the
initial 38 passing cases plus the corrected Controller case and the
20 subsequent cases account for all 59 tooling cases and 1,573 passing
assertions across runs. The combined suite then passed end-to-end after
the last correction: 59 cases, 1,569 assertions
(`/tmp/nt837-tooling-complete.log`). The continuous run is authoritative.
The runtime-cache probe suite passed
7 cases/181 assertions; font coverage passed 10 cases/120 assertions,
including malformed-ledger regression, and the linked tooling bridge's
font-coverage CTest passed. Logs: `/tmp/nt837-tooling-test2.log`,
`/tmp/nt837-controller-retest.log`, `/tmp/nt837-runtime-cache-test.log`,
`/tmp/nt837-font-retest.log`, `/tmp/nt837-tooling-tail.log`,
`/tmp/nt837-tooling-orders-test.log`.
The full relocated public CLI contract then passed through its final
inspection/diagnostics assertions (`/tmp/nt837-full-contract-preserved2.log`).
The temporary copy of the certification only changed temporary-directory
retention and failure logging; its assertions are unchanged. This is
unbound Debug CLI evidence, including correct refusal of unbound runtime
exports, not the sealed Release package-identity qualification.
The working-source saved Project ID
reader and private daemon request/snapshot admission also now check DOM
shape before conversion. The full working/daemon tests remain outstanding.
The full generated schema-certification target was interrupted while
compiling its generated C++ type assertions; the linked YAML and mixed-mode
certifications described above completed separately.

## Remaining qualification

The pinned clang-format 18.1.8 format and check passed for the expanded
925-file inventory, including the two newly introduced host codec headers.
The subsequent worker, platform-test and null-sentinel changes passed a
focused check using that same pinned formatter. The updated JSON boundary
checker and diff whitespace check also passed. The dependency triplet changes
invalidate the local package fingerprint. All 23 Linux Debug vcpkg
dependencies were installed successfully; libvpx required NASM 2.16.01,
supplied from a user-space Debian package at `/tmp/nt837-nasm/usr/bin`
without changing the host package installation. Use the normal preset
with `cmake --fresh --preset linux-debug` to replace stale CMake package
discovery entries. The fresh Linux Debug configuration completed successfully,
including the shared bgfx, RmlUi and LIEF cache rebuilds. An attempted worker
object build reached 117 of 304 steps before being deliberately interrupted
to bound build time; it does not constitute a completed linked build.

Complete the actual Debug, authoring Release,
Web, editor, and package qualification before integration. Run the
migrated tests rather than relying on syntax
checks. Check external wire and artifact identity parity and measure the
post-migration baseline. The parser compatibility exceptions above must
remain explicitly documented and must not be treated as evidence of
identical parser behavior.

The preserved pre-migration baseline (commit `55f028902472`) includes
player size 50,443,872 bytes, compiled-project parse benchmark medians
347.02 and 353.22 ms, and Feature Lab validation cold/warm timings
1,941.86/476.69 ms. Cold package export was 7,107.21 ms. The raw
baseline outputs, exported package, inner game and Save Contract hashes
are retained at the location identified in the #837 handoff.

## Optimized benchmark comparison

The authoring Release preset was freshly configured using Ninja,
`BUILD_TESTING=OFF`, `NOVELTEA_BUILD_BENCHMARKS=ON`, and
`-O3 -DNDEBUG`. The fresh dependency fingerprint required all 37
vcpkg packages to be resolved/installed, including previously cached
packages. The first configure attempt was bounded at 180 seconds and
stopped during libvpx; the subsequent attempt finished installing the
remaining six dependencies. The configure initially encountered the
unspecified Release generator and default testing setting; explicitly
selecting Ninja and the production no-tests setting resolved both.
No repository preset or host package installation was changed.
The regenerated Release compile database has no nlohmann references.
The Release benchmark target built all 114 steps successfully.

The original optimized benchmark, player, and staged CLI installation are
preserved at `/tmp/nt837-pre-migration-binaries`. The benchmark comparison
ran the before/after executables sequentially in the order before, after,
after, before, at 2,000 iterations and 11 samples per run. Raw results,
including wall time, CPU time, peak RSS and host load, are in
`/tmp/nt837-release-benchmark-comparison.jsonl`. No build of this task was
running during the measurement. Other host activity was present; load
averages are recorded rather than claiming exclusive-host timing.

| Metric | Before run medians (ms) | After run medians (ms) | Mean reduction |
| --- | ---: | ---: | ---: |
| Compiled Project parse + typed decode | 350.911727, 355.899778 | 317.647406, 320.270730 | 9.75% |
| Malformed JSON rejection | 1.361122, 1.434552 | 0.303972, 0.308773 | 78.08% |

This measures the real typed decoding operation, not isolated parser
throughput. Both old and new executables emit the two complete JSON
metrics then exit 2 during Lua initialization, as the preserved original
baseline also did. Do not claim a Lua benchmark result. Benchmark binary
size increased from 14,247,928 to 14,285,792 bytes; peak RSS was
14,604/16,024 KiB before and 16,024/16,024 KiB after (shared-host
measurement, no claimed RSS reduction). Player and staged CLI sizes and
end-to-end Feature Lab timing and package identity are still outstanding.

The Debug dependency compiler-policy check passed with
`DEVTOOLS_ENABLED=ON` (388 first-party, 476 dependency and 240 fetched
RmlUi compile commands, `/tmp/nt837-dependency-policy2.log`).
Editor TypeScript typecheck, the 13 production-closure checker unit
tests and the 19 working-validation transport fixture tests passed.
These editor runs used Node 24.16.0 with the package-engine warning;
the repository-required 24.18.0 is installed and will be used for
production staging. The native compiler-backed editor fixture
certification and actual production closure are not yet established.

Using Node 24.18.0, the normal `pnpm -C editor run noveltea:build`
production staging command passed authoring graph metadata verification
(10,390 fields) and native CLI inventory (57 public paths, 30 native
actions, 24 IPC routes). It configured the Release target with its
exact dirty-source build identity and ccache, then completed 460/747
build steps before the deliberate 180-second bound
(`/tmp/nt837-release-cli-build.log`). No compilation errors were
reported. Resume that same command in the same preset directory;
the staged `build/cli/linux` installation has not yet been replaced.
An optimized CLI comparison driver is prepared outside the source tree
at `/tmp/nt837-measure-cli.py`; it refuses to measure an unchanged
staged binary and compares clean base-commit Feature Lab copies,
cold/warm validation and cold exports, including per-entry package
bytes and Save Contract identities. Do not claim those results until
the new CLI is actually staged. Temporary migration scripts are now
outside the worktree at `/tmp/nt837-migration-scripts`.

## Addon, linked worker, and dependency metadata

The second bounded production Release staging attempt reused the
460 completed steps and completed another 52 of 287 remaining
steps before its 180-second cutoff
(`/tmp/nt837-release-cli-build2.log`). The optimized content
library linked; no compilation errors were reported. The production
CLI has not been restaged. Continue the same preset rather than
measuring the old executable.

The real player-template license metadata generator succeeded against
the resolved Release vcpkg and FetchContent inventory, using a temporary
metadata-only stage with canonical system assets and links to the
actual CMake cache and dependency trees
(`/tmp/nt837-metadata-only-path`). The generator produced 29 components.
jsoncons 1.10.0 appears exactly once in each of the SBOM and license
index; its 1,548-byte Boost Software License matches the resolved source
and the generated SHA-256
`97550c71a0bdfc20bf85c6c5167d7b7785f9bd3448baee048fbedf742ed52270`.
Neither inventory contains nlohmann. This is metadata evidence, not
the rebuilt player binary's qualification.

The Linux Debug preset was configured with the certification-only
Node addon enabled and Node 24.18.0 headers. The addon and native
compiler/artifact witness built all four steps successfully
(`/tmp/nt837-debug-addon-build.log`). Material differential and
localization generation addon CTests passed. The native compiler-backed
editor fixture certification passed 154 tests in 14 files, with two
existing skips; the native compiler Map fixture also passed
(`/tmp/nt837-addon-tests.log`, `/tmp/nt837-compiler-editor-detail.log`,
`/tmp/nt837-native-compiler-artifact-test.log`).

The real linked working-validation worker initially aborted when
lowering the Test catalog for the saved UI Test. A captured request
and debugger trace (`/tmp/nt837-ui-worker-gdb.log`) identified
`native_cli_test_catalog.cpp`'s traversal of the keyed
`stageActivityOutcome.expectInputs` map as an array. Fixed the
traversal and extended the catalog certification with empty and
populated maps, including typed asset reference lowering. The
relinked CLI and catalog certification passed, and the complete
working-validation worker certification passed (10.64 seconds),
including dirty Lua, Test-only edits and cancellation
(`/tmp/nt837-linked-worker-retest.log`,
`/tmp/nt837-linked-worker-detail.log`). This is actual native worker
evidence, not the editor fixture transport test.

The Debug daemon-owner test reached its expected unbound compiler
identity rejection at Test execution; repeat using the bound Release
CLI. The portable-cache and cold compiled-project corpora exceeded
the shortened local bounds, and the runtime-artifact certification
was interrupted by the outer batch bound. These remain outstanding,
not passing results. The full production identity, Web, and
performance/size comparisons are still required.

The branch is still uncommitted and requires reconciliation with subsequent
master changes. Do not integrate on the strength of compile-only checks.

## Subsequent Release build and reconciliation preparation

The third production Release staging attempt completed another 87 of
235 outstanding steps within its 240-second bound
(`/tmp/nt837-release-cli-build3.log`). No compile errors were reported.
The interrupted build has 148 steps outstanding before any additional
regeneration work. The staged production CLI remains the old binary,
so no end-to-end timing or package identity result is claimed.

A read-only three-way merge audit against master
`1a0d88f802691246bd1178c02af598e10741e1f9` identified 30
overlapping files: 16 merge textually without conflicts, 14 require
manual reconciliation. A scratch merge draft for all 30 files is
retained in `/tmp/nt837-master-merge-draft`, with original and draft
file hashes and both Git revisions in
`/tmp/nt837-master-merge-draft-manifest.json`. Conflict markers
have been removed in the draft, but it still contains 22 nlohmann
references and other newly introduced legacy JSON operations. These
are **unverified drafts**, not integration-ready source: complete
the migration of master additions, review semantic conflict
resolutions, and build/test the resulting tree. Recheck revisions
and original file hashes before using any draft. No draft has been
applied to the worktree, and master was not changed. This preserves
the original-base candidate for the matched performance comparison.

The fourth bounded production Release build completed 100 of the
148 outstanding steps (`/tmp/nt837-release-cli-build4.log`), linking
the engine, authoring session, narrative library and engine worker.
No compile errors were reported. There are 48 remaining steps before
regeneration or further corrections; the CLI has not been restaged.
The production-closure checker unit tests passed 13/13 under the
required Node 24.18.0.

The Release dependency-policy check initially rejected the valid
`x64-linux-authoring-noveltea` triplet because its Linux link-graph
check assumed `x64-linux-noveltea`. Both triplet definitions impose
the same runtime compiler policy. The checker now requires the
configured repository policy triplet and continues to reject ordinary
Linux archives. The Release recheck passed (224 first-party, 405
dependency and 240 fetched RmlUi compile commands;
`/tmp/nt837-release-dependency-policy2.log`).

The scratch reconciliation draft's remaining explicit nlohmann and
retired JSON API references have been migrated, with original file
hashes rechecked and draft hashes refreshed. These edits remain
uncompiled and outside the worktree. Review new object/array shapes,
proxy lifetimes, and semantic conflict resolutions before applying;
the textual migration alone is not a certification.

## Production Release results

The fifth staging attempt completed all 50 remaining/regenerated
steps, including the linked CLI, worker, shader closure, relocated
smoke project and bundled media-tool checks
(`/tmp/nt837-release-cli-build5.log`). The normal production
staging script emitted the v3 production build seal and the CLI
reported protocolVersion 1. Staged CLI SHA-256:
`dc2c29e3f62b920d8ba65014ae373d04f057e1ee9982ab0c900f350db77d86f0`.
The CLI executable decreased from 78,250,632 to 76,561,624 bytes
(2.16%). The separately linked optimized player decreased from
50,443,872 to 50,347,896 bytes (0.19%); text 39,017,880 to
39,011,941; data 313,180 to 315,660; bss 3,492,048 to 3,492,368.
These are unstripped same-preset executable sizes, not download sizes.

A matched single before/after comparison used preserved sealed CLI
binaries and separate fresh copies of the same 418 tracked Feature Lab
files from base `55f028902`, with no concurrent builds started by this
agent. Cold validation/export used separate copies; warm validation
followed cold validation. Wall time and peak child RSS were measured
with Python wait4. Other host workloads and filesystem caching can
affect these numbers; they are not isolated parser benchmarks.

| Operation | Before ms | After ms | Before peak RSS KiB | After peak RSS KiB |
| --- | ---: | ---: | ---: | ---: |
| Cold validation | 1833.05 | 1757.53 | 164972 | 146496 |
| Warm validation | 384.36 | 363.96 | 100984 | 93160 |
| Cold package export | 6743.70 | 6384.90 | 268924 | 250664 |

All six CLI commands exited zero. Wall-time reductions were 4.12%,
5.31%, and 5.32%; peak RSS reductions were 11.20%, 7.75%, and
6.79%, respectively. Cold/warm diagnostics matched within each
binary, and before/after validation output was byte-identical after
normalizing the project directory.

Both exports were 5,750,393 bytes, byte-for-byte identical, with
SHA-256 `acef361bbf519dd19fbd25b6c0ccf017e419a541c701cf7d214073a4302cf850`,
also matching the original handoff baseline. Every ZIP entry
and its order matched. The 1,174,597-byte compiled game SHA-256
remained `5e3265a1f4df718e4ba474d2f7c82a08eb270064598526a371629bfa16452baf`;
the 9,940-byte manifest SHA-256 remained
`956308b783697d6ac0a09104038132771cc1796e324cfe81f48cea35cedde8cc`.
Save Contract remained `sc2:9f3ce26570183f77a2a144b5d6c8aaeb`.
Raw measurements and artifacts are retained in
`/tmp/nt837-cli-comparison.log` and
`/tmp/nt837-optimized-cli-comparison-k15umov3`. This verifies
Feature Lab on the original-base migration candidate, not the
yet-to-be-reconciled master snapshot.

The actual staged Release CLI passed relocated daemon owner
certification (mutation, disk reconciliation, concurrency,
replacement and restart) and portable/external validation cache
certification (`/tmp/nt837-release-daemon-owner.log`,
`/tmp/nt837-release-portable-cache.log`).

Web Debug configured with the pinned Emscripten SDK and Ninja
(`/tmp/nt837-web-configure.log`); its 768-entry compilation database
contains no nlohmann reference and 713 nonthrowing jsoncons policy
definitions. Compilation and runtime artifact qualification are
tracked separately; a configured database does not prove a Web build.

Web Debug compilation subsequently completed: the first bounded
build completed 683/774 steps and linked content, domain, runtime,
presentation and Lua libraries; the resumed build completed all
91 remaining steps including the engine and public-header probes
(`/tmp/nt837-web-build1.log`, `/tmp/nt837-web-build2.log`).
The actual Web player target then completed all four steps, including
runtime shader compilation, asset staging, and WebAssembly/HTML/JS
linking (`/tmp/nt837-web-player.log`). Emscripten emitted its
SDL3 experimental-port and pthread/memory-growth warnings, but
no compilation or link errors. Browser execution was not tested.

The renewed cold compiled-project certification passed the pinned
speech/timing, model structure and model-layer Save Contract checks,
real glTF re-export invalidation, and Feature Lab deterministic
Compiled Project, Flow Prediction, localization and Save Contract
checks (957 source messages, unchanged Save Contract). Several
smaller fixtures also passed. The complete corpus did not finish
within the 175-second bound; it was interrupted during the subsequent
compiled-wire verification rather than failing a reported assertion
(`/tmp/nt837-cold-compiler-retry.log`). Do not count the complete
corpus as passed.

## Reconciliation with current master

The original-base migration and measured evidence were retained in
local checkpoint commit `e6b0bf315`. The sealed Release CLI and player
were also copied to `/tmp/nt837-post-migration-binaries` before merging
master `1a0d88f80` into the issue worktree (32 newer commits).
All 30 scratch-draft source and output hashes were checked before use.
The 14 conflicts were resolved, preserving the newer humanoid/VRMA
playback, Character and Stage authoring, Save Contract, focused preview
and thumbnail behavior. New JSON operations use jsoncons with explicit
map/array construction and iterator ranges. Updated the current VRM
ADR and roadmap dependency references; historical before-profile
references remain unchanged. No schema/protocol version change was
introduced by this reconciliation.

The merged Linux Debug configuration succeeded. All 21 affected
translation units in the initial targeted syntax batch passed after
fixing the three failing units (explicit array traversal, iterator
lifetimes, object construction) and rechecking them. The pinned
formatter completed 927 files. JSON and module boundary policies,
schema-version policy and all three checker self-tests passed.
The first bounded linked rebuild completed 159/251 steps with no
compile errors before the four-minute cutoff
(`/tmp/nt837-merged-build1.log`); content, domain, runtime,
presentation and Lua libraries linked. A subsequent focused build
completed all 13 remaining content/domain test steps, and both full
suites passed: content 202 cases/4,847 assertions, domain 66
cases/1,424 assertions
(`/tmp/nt837-merged-content-domain-build.log`,
`/tmp/nt837-merged-content-tests.log`,
`/tmp/nt837-merged-domain-tests.log`).

The merge is still in progress on the issue branch; master was not
changed. Complete the linked runtime/presentation/tooling/CLI rebuild,
VRM/preview integration tests and merged-state Web/Release checks
before closing or integrating. The earlier byte-identical package
comparison certifies the original-base migration, not the combined
32-commit feature delta.

The second bounded Debug build completed 67/81 steps, then the
remaining 14 linked successfully. Full runtime (143 cases/3,739
assertions), presentation (321/68,868) and tooling (59/1,569)
suites passed. The new humanoid audition certification initially
terminated because synthetic project record insertion relocated the
sorted DOM members referenced by preview settings. Retaining copies
of settings and resolution fixes the lifetime; the existing
humanoid audition regression now passes. The seven post-fix focused
preparation, narrative metrics/routes/coverage, humanoid audition,
working validation worker and working VRM certifications all passed
(`/tmp/nt837-merged-postfix-certs.log`).

The additional Debug host/script/asset build identified missing
direct jsoncons include dependencies in test targets. Asset, asset
telemetry (optional profiler), render backend, UI and UI backend
tests now link the shared JSON interface privately; a refreshed
compilation-database scan found no missing direct JSON header
include paths. The host suite's first attempt without Xvfb failed
SDL initialization. Under Xvfb it exposed a legacy negative test
fixture which implicitly created a missing array; explicit array
construction preserves the malformed-input rejection assertion.
The full corrected host suite passed 229 cases/26,577 assertions,
Lua execution 279/9,279 and assets 259/7,467. All eight Debug
suites together passed 1,558 cases and 123,770 assertions.
The editor typecheck and production-closure checker unit tests
(13/13) passed with Node 24.18.0. Logs are retained as
`/tmp/nt837-merged-{runtime,presentation,tooling,script,assets}-tests.log`,
`/tmp/nt837-merged-host-retest.log`,
`/tmp/nt837-merged-editor-typecheck2.log` and
`/tmp/nt837-merged-closure.log`.

The completed C++ runtime source-policy check and checker self-test
both passed (`/tmp/nt837-merged-cxx-policy-final.log`). The Linux
dependency compiler-policy check passed for 388 first-party, 476
dependency and 240 fetched RmlUi compilation commands
(`/tmp/nt837-merged-dependency-policy.log`).

The reconciled source at merge commit `b2a6aa9ff` also built the Web
player and public-header probes successfully. The first bounded pass
completed 202/243 steps; the resumed pass completed all 41 remaining
steps, including the WebAssembly player link
(`/tmp/nt837-merged-web-build{,2}.log`). Browser execution was not
tested. The merged Debug public CLI contract run passed relocation,
physical mutation, lifecycle, validation, narrative references and
unbound export rejection, but exceeded its 115-second overall bound
before the entire suite finished
(`/tmp/nt837-merged-full-cli-contract.log`).

The merged-state optimized Release rebuild and Feature Lab
recheck, remaining certification targets and complete cold
compiler/runtime artifact certification remain outstanding.
The original-base package/validation comparison remains the matched
before/after migration evidence; it does not certify subsequent
master feature changes. The issue branch contains master
`1a0d88f80`; master itself has not been modified.

## Reconciled Release and remaining compiler verification

The normal production staging script completed the 211-step incremental
Release rebuild over four sequential bounded invocations (85, 69, 50 and
7 steps), with no compilation errors. It emitted the v3 production seal,
verified the relocated CLI/worker/media-tool closure, and passed the
installed CLI candidate closure check. The clean source identity was
`git:921e1461096b547a25ad0203c4a2cfc320ce0ca8`; the executable was
77,182,120 bytes with SHA-256
`eb4af65bced5982118a728c8d9fe136d827bbf1896ccfbf01579dd2ad74a8d8c`.
The new worker SHA-256 is
`a66f2d0d5724fa157677a65b1299d1d782e8a361c67613d4cb19a4b701068cad`.
The Release recheck uses the same unchanged tracked Feature Lab sources;
it confirms normalized validation bytes and the entire package, including
the pinned game/manifest hashes and Save Contract above. It is not a new
isolated parser speed comparison. Logs: `/tmp/nt837-merged-release-build{1,2,3,4}.log`,
`/tmp/nt837-merged-installed-closure.log`, `/tmp/nt837-merged-release-compare.log`;
artifact: `/tmp/nt837-merged-release-feature-lab-ph8ld14w/merged.ntpkg`.

The full public CLI contract passed using the bound Release executable,
including actual narrative-only-reference package identity. Release daemon
owner and portable/external validation cache certifications passed again.
The rebuilt Debug addon, mode-isolation witness and compiler witness
passed all five addon/editor/map/exception-mode certifications. The full
cold Compiled Project corpus completed all 11 complete-wire cases plus
the negative admission cases. The complete logical runtime artifact
certification passed (locale/source closure, repeatable assembly and
native gameplay execution). The merged Feature Lab Debug validation also
matches the earlier Release baseline after project-root normalization.
Logs: `/tmp/nt837-merged-release-public-contract.log`,
`/tmp/nt837-merged-release-daemon.log`, `/tmp/nt837-merged-release-portable-cache.log`,
`/tmp/nt837-merged-addon-compiler-certs.log`, `/tmp/nt837-merged-cold-compiler.log`,
`/tmp/nt837-merged-runtime-artifact.log`.

All three regenerated compilation databases have zero nlohmann command
references (Linux Debug 764 entries, Release 1959, Web 769). Native
production qualification unit tests passed 25/25. The aggregate editor
build failed only as far as the existing #607 coverage guard reported;
the editor sources and coverage snapshot are identical to master. Direct
renderer and Electron bundling succeeded, and the actual emitted-bundle
policy and production-closure checks passed. No guard or snapshot was
weakened. Logs: `/tmp/nt837-merged-production-unit.log`,
`/tmp/nt837-merged-editor-build.log`, `/tmp/nt837-merged-renderer-build.log`,
`/tmp/nt837-merged-electron-build.log`, `/tmp/nt837-merged-editor-bundle-policy.log`,
`/tmp/nt837-merged-editor-production-closure.log`.

The standalone generated schema/type certification was not completed;
its large generated translation unit exceeded the local build bound.
The linked authoring, schema-version policy, addon and full cold compiler
checks are separate passing evidence, not a claim that this target passed.
Additional platform, browser execution and extended rendering gates remain
with their existing qualification owners.

The physical runtime certification initially exposed two migration defects:
its synthetic media artifact lacked an explicit diagnostics array, and
reassembly of a locale-projected wire accessed missing map entries as
arrays. The witness now initializes diagnostics and asserts the high-bit-depth
alpha-media warning, and the native artifact assembler retains source-message
fallback when a selected locale catalog is absent. The preserved failing
reassembly request returned `prepared` after the fix. The rebuilt Debug
physical certification passed in full (31.61 seconds), including alpha media,
package assembly/readback, source revision and cancellation checks
(`/tmp/nt837-physical-final.log`). This final host-only correction requires
an incremental Release rebuild before the final production seal is current.

## Final Release refresh and verification disposition

The normal production CLI staging script rebuilt all ten outstanding steps
against clean `dedc40036172fb796ea42dfd676f07232d7dad7c`, including the
locale-fallback correction and production seal. The installed closure,
relocated smoke checks and complete public CLI contract passed. Cold/warm
Feature Lab validation remained identical after root normalization; the
entire 5,750,393-byte Runtime Package, all ZIP members and their order,
compiled game, manifest and Save Contract again matched the pinned original
baseline. CLI executable SHA-256:
`c5b8a9c8f8e64dd2b749ee4186bcde8f6cfe62974ad1d4cacbc7edafcb9ad1ae`;
size 77,182,120 bytes. The worker hash is unchanged from the preceding
reconciled Release. Logs: `/tmp/nt837-final-release-build.log`,
`/tmp/nt837-final-cli-closure.log`, `/tmp/nt837-final-release-compare.log`,
`/tmp/nt837-final-release-public-contract.log`.

The logical runtime-artifact certification passed again after the final
locale-fallback fix (`/tmp/nt837-final-runtime-artifact.log`). The pinned
clang-format 18.1.8 check passed for 927 files; JSON and module boundary
policies and their self-tests, and schema-version policy and its self-test,
completed successfully (`/tmp/nt837-final-format.log`,
`/tmp/nt837-final-boundary-policies.log`).

The standalone `noveltea-schema-certify` target was attempted again in the
existing Linux Debug preset. Its single outstanding generated type-assertion
translation unit consumed the full 330-second local build bound, with
approximately 5.6 GiB peak observed compiler RSS and no reported diagnostic.
The build was intentionally interrupted; neither the full target nor its
CTest is counted as passed (`/tmp/nt837-final-schema-build.log`). Its
`types_compile.cpp` source has no delta relative to master. Complete this
unchanged expensive gate in CI rather than repeatedly interrupting it or
removing the type assertions. All other completed verification and the
existing unrelated #607 editor-control coverage failure remain as documented
above. This final documentation-only commit does not change the certified
native or editor source inputs.

## Approved retirement of the unused generated C++ authoring types

The maintainer subsequently approved removing the unused generated type
hierarchy rather than spending further build time on its compile-only
witness. `project_types.hpp` (71,327 lines, approximately 2.3 MB), its
generator and `types_compile.cpp` are retired. The native schema
certification executable and all behavioral tests remain. Existing generated
directories are cleaned on regeneration; `--check` still rejects unexpected
artifacts without modifying files. All three retained generated artifacts
(`contracts.json`, `operations.hpp`, `runtime-user-settings.schema.json`)
matched their pre-cleanup SHA-256 values exactly. No schema or protocol
version changed.

Focused V1 verification: regenerated contracts and `--check` passed;
the existing Linux Debug target reconfigured and linked in one build step;
`native_authoring_contracts` passed (0.30 seconds); all 27 native schema
generation and differential parity tests passed, including retired-artifact
cleanup and exact literal semantics; editor typecheck and targeted formatter
checks passed. Feature Lab is not applicable to this build-only cleanup;
the generated production contracts are byte-identical. The preceding
Release seal still identifies the previously certified native source
revision; no new production staging or full platform qualification is
claimed for this cleanup. The prior generated-type compilation caveat is
resolved by the explicitly approved retirement, not by weakening any
retained behavioral validation gate.
