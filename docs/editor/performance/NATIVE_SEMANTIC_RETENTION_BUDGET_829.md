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
