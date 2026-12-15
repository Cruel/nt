# Working runtime Play cutover (#830)

## Feature Lab witness

Linux Debug native CLI, existing native authoring addon, Node 24.16.0,
AMD Ryzen 7 5700G, 310 records. Pinned FFmpeg was supplied through
`NOVELTEA_FFMPEG`. Measured with
`editor/scripts/benchmark-native-working-validation-transport.mjs` in `play`
mode on `tests/projects/feature-lab`. Times are preparation request wall time,
not time to first rendered frame. This is one witness run, not a latency budget.

| Request | Total ms | Request bytes | Response bytes | Semantic compilations | Artifact preparations | Full transfers |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Cold Play | 19973.54 | 1512304 | 3950 | 1 | 1 | 1 |
| Warm Play | 39.01 | 402 | 3728 | 0 | 0 | 0 |
| New pseudo locale | 5813.80 | 421 | 3730 | 0 | 1 | 0 |
| Warm pseudo locale | 39.19 | 426 | 3735 | 0 | 0 | 0 |
| Dirty project name | 7703.86 | 40031 | 3907 | 1 | 1 | 0 |
| Equivalent Save | 160.88 | 437 | 3740 | 0 | 0 | 0 |

The equivalent Save reused the dirty artifact identity. The warm responses
contain a bounded diagnostic preview and count rather than retransmitting
all 3839 artifact findings. Full findings remain in the private artifact's
diagnostics file. Cold and changed preparation still have significant physical
work; the overall artifact key conservatively includes admitted loose sources.

## Lifetime and delivery witnesses

### Physical preparation profile

Follow-up on `e8a1e1495` using the same Debug CLI configuration and fixture,
with opt-in `includeWorkCounters` timing/byte counters. No rendering is
included. Stage times below are inclusive; do not add the nested I/O times
to their enclosing stages.

| Stage (ms) | Cold Play | New pseudo locale | Dirty project name |
| --- | ---: | ---: | ---: |
| Entire request | 20106 | 5405 | 6486 |
| Artifact total | 8086 | 5374 | 5174 |
| Assembly | 1439 | 1472 | 1410 |
| Initial source proof | 867 | 864 | 873 |
| Physical shaders | 2574 | 245 | 247 |
| Models | 0.06 | 0.06 | 0.06 |
| Media | 558 | 5 | 5 |
| File-entry proof | 862 | 873 | 862 |
| Package-entry proof | 865 | 867 | 863 |
| Immutable staging | 669 | 676 | 656 |
| Pseudo projection | 0 | 70 | 0 |

Both misses after cold Play performed 118 physical reads and SHA-256 calls
over 26,072,347 bytes, plus staging reads of 8,694,447 bytes. The physical
read helper consumed about 0.95 s and the physical SHA helper about 1.64 s;
staging SHA consumed another 0.68–0.70 s (includes gameplay/metadata digest).
All three source proof passes are charged in the stage timings above. The
stream-iterator reader contributes substantial Debug CPU cost. Despite 47
content-cache hits and only one miss, staging still reads/hashes the source
before checking its immutable content entry. Media hit its verified cache
and launched no FFmpeg process in either changed request; cold Play used
five FFmpeg calls (524 ms). This fixture does not meaningfully exercise model
preparation. Warm Play took 34.15 ms total (2.70 ms artifact lookup); warm
pseudo took 34.51 ms and equivalent Save took 119.96 ms, with zero physical
reads, writes, SHA work or FFmpeg calls on each hit.

Priority: reuse independently pinned physical resources across compatible
semantic/profile changes, consolidate redundant source checks while retaining
authoritative before/after fences and cryptographic output proofs, and then
profile pure assembly. A bounded bulk reader could also reduce Debug overhead.
These are not measured Release timings. No performance fix was applied in
this profiling change. Related #835 is standalone focused rendering's repeated
admission/reproof, not this Play artifact miss. Full optimized comparison
remains #832's responsibility.

The opt-in native worker witness verifies nonzero cold I/O counters and zero
warm I/O; it passed on the minimal and spatial-reference fixtures.

### Optimization follow-up

Same Feature Lab and Linux Debug CLI benchmark after the one-pass resource
proof and assembly changes (compare the preceding instrumented run, not an
optimized-build latency budget):

| Request (ms) | Profile baseline | Optimized Debug path |
| --- | ---: | ---: |
| Cold Play | 20106.05 | 16991.56 |
| Warm Play | 34.15 | 36.34 |
| New pseudo locale | 5405.34 | 1636.74 |
| Warm pseudo locale | 34.51 | 43.17 |
| Dirty project name | 6485.52 | 2730.74 |
| Equivalent Save | 119.96 | 138.60 |

| Artifact phase (ms) | Baseline pseudo | Optimized pseudo |
| --- | ---: | ---: |
| Entire artifact | 5373.61 | 1604.67 |
| Assembly | 1472.06 | 857.78 |
| Physical preparation | 2884.58 | 304.60 |
| Immutable staging | 675.85 | 93.75 |

Ordinary working package sources are now read against the admitted revision
once, after derived preparation, and the exact bytes are pinned at proof time.
Both manifests share the proof; the main process still fences publication.
Across changed generations, SHA-256 reuse requires byte equality with the
retained immutable content, not just matching the fast admission revision.
The package and shader output proofs allow direct links to already verified
private content; new content is independently hashed. Standalone physical
preparation retains its original before/after checks. Both physical/media
readers use bounded bulk reads and reject truncation or growth.

Pseudo locale preparation now reads 8.71 MB in the physical helper (62 calls
including shader dependencies), versus 26.07 MB (118 calls). Physical reads
take 3.71 ms versus 948.55 ms; the private-content equality checks read another
8.68 MB in 3.06 ms. Physical and artifact SHA work combined hashes 1.97 MB
versus 37.31 MB; 47 resource hits and one miss, no FFmpeg calls. Initial and
duplicate package source proofs are eliminated. The unchanged requests still
perform no physical artifact work; observed differences in the tens-of-ms
warm wall times are run-to-run variation, not a new budget.

Assembly reuses the three compact native message workflow products retained
with semantic compilation, rather than lowering the entire Project and
locale catalogs again. Typography root lookup uses admitted typed-ID indexes;
diagnostics sort precomputed string keys instead of allocating/looking up
keys on every comparison. The wire is still decoded and the locale/resource
projection is still evaluated. The focused cache-publish witness compares
the complete artifact from retained workflow evidence with the independent
native assembly path. It also exercises the one-pass proof callback for a
dirty overlay, stale revision and deletion. The native working-validation
witness checks each leased resource against its manifest SHA-256 and size.

Linux Debug CLI and both native focused certification targets rebuilt;
native_runtime_cache_publish, native_focused_preview_preparation, worker
witness, and existing Web Debug Chromium/WASM saved/dirty two-lease witness
all passed. No wire or schema version changes. Cold admission/validation,
first physical shader compilation, and actual semantic recompilation remain
separate costs. This benchmark has no meaningful model import workload;
see the Model Reference witness below. No Release/RelWithDebInfo
measurements were made here.

### Independent Model preparation witness

Model Reference, Linux Debug, the real retained worker and native addon.
Run the same transport harness with fixture `tests/projects/model-reference`,
workload `model-reference`, mode `model-play`.

| Request | Total ms | Physical Model ms | Model imports | Model cache hits | Semantic compilations |
| --- | ---: | ---: | ---: | ---: | ---: |
| Cold Play | 240.68 | 18.62 | 2 | 0 | 1 |
| Pseudo locale | 71.70 | 1.63 | 0 | 2 | 0 |
| Shader variant | 58.67 | 1.71 | 0 | 2 | 0 |
| Unrelated project-name edit | 66.09 | 1.78 | 0 | 2 | 1 |
| One changed GLB | 97.10 | 7.89 | 1 | 1 | 1 |

The witness hashes every prepared Model file, including embedded texture
outputs, verifies that only the changed Model payload changes, and checks
the older lease's complete Model resources after the edit. The native
cache-publish certification also converts a real fixture GLB into glTF with
an external buffer; it rejects stale and deleted dependencies, imports the
changed buffer generation, reuses the new result and regenerates outputs
after physical cache eviction. The independent Model cache is owned by the
worker and limited to 256 indexed Assets, subject to the existing physical
cache byte/file budgets. The counters concern physical packaging, not
the semantic compiler's Model binding/selector validation during a new
semantic compilation. Feature Lab is already covered for ordinary Play;
Model Reference is the appropriate authored fixture for this Model
incremental reuse invariant.

Final IPC review moved capability publication into one main-owned helper shared
by the production handler and real authenticated IPC witness. The focused
minimal-project saved/dirty Play test passed, including rejected untrusted
calls, stale revision rejection, handle-only replies and explicit revocation.
The CLI inventory includes the new release route. The broader Feature Lab
Open/Save/Validate/reopen/Play/Test/export/Close IPC test timed out at its
existing 120-second limit on the concurrently loaded Debug host, without a
reported assertion failure. That full cross-consumer witness remains
unverified; its timeout was not relaxed. It belongs to the integrated #832
certification boundary. The separate Play-only and native Model witnesses
passed.

### Existing certification

- Native Linux Debug runtime-cache certification and working-validation worker
  certification passed, including dirty source proofs and sparse-file cache
  budget rollover while an artifact remained leased.
- Six focused editor suites passed (89 tests), including overlapping loads,
  crash recovery and capability revocation.
- Fresh Web Debug preview build and opt-in Chromium WASM witness passed. The
  witness uses a same-origin test parent, actual preview server, native worker
  and two independent iframes. It verifies staged gameplay and resource bytes,
  saved/dirty loads and continued operation after releasing an older handle.
  This is not a full cross-origin Electron UI or platform matrix witness.

The physical cache budget currently rolls over the entire disposable cache
after a cold preparation at 1 GiB or 16384 files. It does not evict leased
artifact storage. Worker crashes are reclaimed by the supervising main process;
orphan cleanup after a whole-editor crash is not established by this witness.
Broader comparative performance certification belongs to #832.
