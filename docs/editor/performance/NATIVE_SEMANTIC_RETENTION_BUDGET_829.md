# Native semantic retention: provisional latency budget (#829)

The pre-cutover #828 transport baseline is the comparison point, not a
statistically certified latency target. Its Feature Lab Debug samples were
744.97 ms warm saved and 863.87 ms warm dirty end-to-end, of which 403.43 ms
and 415.74 ms respectively were worker time. Cold validation was 37,480.45 ms.
Dirty validation was 13,288.81 ms and repair 1,610.86 ms.

For a matched Feature Lab workload, the provisional warm end-to-end budgets
are 745 ms saved and 864 ms dirty. A prediction-only request with already
admitted, compatible semantic evidence should consume no more than the
previous entire warm worker time (404 ms saved / 416 ms dirty, rounded up).
These are comparison budgets, not new hard CI timeouts. Measure actual
prediction latency separately from validation, transport and renderer work;
the baseline did not measure prediction directly.

The structural gates are zero additional semantic compilations for repeated
compatible requests, no whole-Project serialization/hash for cache lookup,
and no healthy worker restart for ordinary supersession. Compare editing
command latency against matched baseline operations rather than interpreting
the synchronous patch sample as frame latency. In particular, #828 observed
4,840.64 ms for a text patch, 1,272.85 ms for invalidation and 1,149.36 ms
for repair. Those are not acceptable UI frame budgets.

No large-Project latency threshold can be derived from an incomplete run.
The original 500-record/10 MB run exceeded its whole-run budget, the 5,000
record/10 MB run timed out during admission, and the 50 MB fixture was
rejected by the record limit. #832 must collect matched complete runs and
distributions before final certification. Do not treat those baseline
limitations as passes or weaken any existing performance gate.

## Native #805 evidence

The native-only `native_semantic_prediction` test passed on the rebuilt
linux-debug Feature Lab compiler. It asserts exactly one `pilot-button-sprite`
Asset dependency at the ActiveText `notice` / `diff` presentation point,
the five PBR model texture channels, and the addition of an actual texture
Asset binding to the Material interface and resulting Save Contract change.
This explains the native-only evidence omitted by the retired TypeScript
lowering; the old differential tests have not been suppressed. It does not
certify #805's independent performance gate or the #832 integrated matrix.

An independent comparison of the same admitted Feature Lab source and
revisions against the still-present TypeScript reference reproduced 91 native
versus 90 TypeScript dependency groups and 1244 slices on both sides. At the
ActiveText point above, both contain the pilot-guide character dependency,
but only native contains the inline sprite dependency. The native PBR
interface declares all five Model texture channels and an empty textureAssets
array; the TypeScript interface omits both fields. The resulting Save
Contracts were respectively `sc2:9f3ce26570183f77a2a144b5d6c8aaeb` and
`sc2:defd0b06b969594016ed9af6d87fc8ec`. These are observed results, not
new hard-coded wire golden values. The focused native witness also exercises
a custom fragment that removes the emissive sampler, ensuring saved
runtime compilation uses four reflected channels instead of five inherited
preset channels.

## Feature Lab targeted post-cutover sample

Measured on lawdeep, Linux 6.1.0-35-amd64, Ryzen 7 5700G (16 logical
CPUs), Node 24.18.0, Linux Debug. The binaries include the dependency-key
and Test catalog changes based on `156202203`, before cooperative cancellation.
CLI SHA-256: `571cfd76261595c25b707545322797415b55057fef17585be42fb6c1b41a0337`;
addon SHA-256: `d9a488487a2e9b47bce51d40bbfe1f7668e4d2d68890d765dceed80a578fcc1c`.

```sh
node editor/scripts/benchmark-native-working-validation-transport.mjs \
  build/linux-debug/tools/editor_tool/native-cli/noveltea \
  build/linux-debug/tools/project_authoring/noveltea-authoring-node.node \
  tests/projects/feature-lab feature-lab prediction
```

| State | Total ms | Worker ms | Request bytes | Semantic compilations |
| --- | ---: | ---: | ---: | ---: |
| Cold saved | 24036.03 | 18960.29 | 1512234 | 1 |
| Warm saved | 175.51 | 164.09 | 332 | 0 |
| Warm saved prediction | 179.77 | 168.04 | 368 | 0 |
| Dirty text edit | 7493.87 | 7476.48 | 3717 | 1 |
| Warm dirty | 162.04 | 150.93 | 332 | 0 |
| Warm dirty prediction | 173.30 | 162.40 | 368 | 0 |
| Invalid-reference repair | 528.87 | 146.29 | 328 | 0 |
| Equivalent scoped Save | 6760.33 | 2153.06 | 391 | 0 |

Both demanded predictions returned 1244 slices and 371830 response bytes
including framing. Normal warm validation remained diagnostics-only. No
ordinary update sent a complete Project. Synchronous text patch, invalid
reference patch, repair patch and scoped Save took 2419.42, 507.13, 545.11
and 282.22 ms respectively. These improved on the matching pre-cutover
single samples but the text patch remains slow; these are not renderer frame
or keystroke-to-paint measurements. Post-Save validation spent 4585.34 ms
in Stage 1 despite zero gameplay compilations, and the baseline had no
comparable post-Save measurement. Warm prediction and validation samples
are inside the provisional budgets; this is not statistical certification
and does not establish the large-project or interactive responsiveness gates.

## Matched CLI and editor startup investigation

Follow-up to the unexpectedly slow cold measurements. Source base `9dc0181d5`,
with observational stage timing added; same Linux Debug host, Node and fixture
as above. CLI SHA-256 `fe468c933f064634aa17e8c3381887f4ea8821c695110240a3ec7153320d4a82`;
addon SHA-256 `ceedd2e96ac6fd3bbd867f1fca19c9860dff2415db5a5ef3f1c0a8d7e9ea493e`.
Both harness modes use a disposable identical Feature Lab copy and delete
`.noveltea` before the first operation. `startup` first runs CLI validation
in new standalone processes, then in an isolated private daemon, stops that
daemon, and starts a new editor session/worker with the saved cache intact.
`startup-cold` starts the editor directly with no persisted evidence. Neither
mode uses the maintainer's running daemon or modifies the original fixture.

```sh
node editor/scripts/benchmark-native-working-validation-transport.mjs \
  build/linux-debug/tools/editor_tool/native-cli/noveltea \
  build/linux-debug/tools/project_authoring/noveltea-authoring-node.node \
  tests/projects/feature-lab feature-lab startup-cold
# Repeat with startup instead of startup-cold for the matched CLI/cache comparison.
```

| Operation | ms | Shader compiles | Font locale runs | Semantic compilation |
| --- | ---: | ---: | ---: | --- |
| CLI disk-cold standalone | 28944.16 | 17 | 5 | executed |
| CLI cache-preserving standalone | 11759.45 | 0 | 0 | diagnostic reuse |
| CLI cache-preserving standalone repeat | 11794.51 | 0 | 0 | diagnostic reuse |
| CLI new daemon, saved cache | 9247.56 | 0 | 0 | diagnostic reuse |
| CLI resident daemon | 268.16 | 0 | 0 | diagnostic reuse |
| CLI resident daemon repeat | 262.50 | 0 | 0 | diagnostic reuse |
| Editor disk-cold validation | 22320.37 | 17 | 5 | 1 |
| Editor cache-preserving first validation | 10605.32 | 0 | 0 | 1 |
| Editor resident worker (saved cache run) | 162.56 | 0 | 0 | 0 |
| Editor resident worker prediction (saved cache run) | 175.88 | 0 | 0 | 0 |

Editor Open and worker init are reported separately from validation: disk-cold
2079.77 ms and 2.36 ms; cache-preserving 2040.14 ms and 3123.68 ms. This
serial benchmark's full startup totals are 24402.50 ms and 15769.14 ms;
they are not measured UI blocking times. Two earlier matched standalone
cache-preserving CLI samples were 11864.81 and 11924.52 ms. A pre-existing
older Release binary aborted with `free(): invalid pointer` on the cold
profiled fixture; no matched optimized-build conclusion can be drawn.

| Editor validation stage | Disk-cold ms | Saved cache, fresh worker ms |
| --- | ---: | ---: |
| Native Stage 1 | 3943.66 | 3948.99 |
| Initial projection | 128.28 | 128.29 |
| Font inputs | 2200.89 | 2167.20 |
| Font coverage | 4869.87 | 2029.90 |
| Shader validation | 8960.13 | 131.51 |
| Material inputs | 427.57 | 434.68 |
| Semantic compilation stage | 1315.51 | 1307.94 |
| Pinned Save Contract finalization | 67.29 | 64.58 |
| Mask and model diagnostics | 0.94 | 0.92 |
| Total downstream exchange | 18248.16 | 6527.79 |

The first saved-cache editor request had five locale cache hits and 17 shader
program cache hits. Nevertheless, building font inputs and checking those
cached font requests cost 4197 ms. The saved validation ledger generated by
the matched CLI run is 23555972 bytes: the font ledger is approximately
9.97 MB, the external-stage projection approximately 8.62 MB (almost entirely
font inputs), and the resident semantic evidence approximately 4.33 MB.
Each of the five locale coverage request strings is about 1.72 MB. Worker
init reads the entire saved ledger, extracts/reserializes stages, reparses
the stage JSON and reserializes/parses font evidence before the first request.
The timings identify font projection/key construction and saved evidence
hydration as startup priorities, together with Stage 1 admission. Cold shader
compilation is the dominant disk-cold stage; gameplay lowering is not.
No optimization to the validation/cache authority or acceptance budgets was
made in this investigation. Repeat optimized builds and actual UI startup
measurements during certification; do not equate these Debug single samples
to normal warm CLI behavior or renderer input latency.

The startup, font evidence, cold Stage 1 and equivalent-Save optimization work
belongs to #834, which blocks #832. The retained-semantic and prediction cutover
does not require changing those measured baselines or relaxing their gates.
