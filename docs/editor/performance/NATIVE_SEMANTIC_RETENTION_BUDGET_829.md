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
