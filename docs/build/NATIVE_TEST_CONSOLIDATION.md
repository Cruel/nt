# Native test tiers and ownership

Which native tests run when, which test owns which contract, and how to keep the suite small. Read it before
adding, moving or removing an expensive test, or when choosing a tier. Commands for a single target are in
[Build and Verify](BUILD_AND_VERIFY.md#linux-c).

## Tiers

`scripts/ci/linux-native-shards.py` sorts the CTest inventory into tiers. There is no separate test list.

| Tier | Contents | Aim |
| --- | --- | --- |
| Quick | The main C++ test programs, listed in `QUICK_EXECUTABLES` | Under 60 seconds |
| Regression | Quick, plus everything else that is not certification | Under 5 more minutes |
| Certification | The six names in `LOCAL_CERTIFICATION` | Run against an optimized CLI |

The times are aims, not limits. A new CTest joins Regression unless its program or name is added to one of
the two lists.

```sh
xvfb-run -a ./scripts/run-tests.sh                # Quick, the default
xvfb-run -a ./scripts/run-tests.sh --regression
xvfb-run -a ./scripts/run-tests.sh --all          # every tier against Debug, for diagnosis only
python3 scripts/ci/linux-native-shards.py local quick --list-only
```

- `run-tests.sh` fetches the Feature Lab models, configures and builds the **whole** preset, then runs the
  tier. For one change, build and run the affected target instead.
- Leave out `xvfb-run -a` when there is a display.
- Native tests run in parallel (2 at a time, or `CTEST_PARALLEL_LEVEL`). CLI tests that use the shared daemon
  run one at a time.
- Any other argument goes to CTest. A tier and CTest arguments cannot be combined.
- `--release` uses `linux-release`. `--compat` and `--reference` select RmlUi renderer paths.

**In CI**, Build splits the Debug tests into shards with `linux-native-shards.py plan` and `run`. It leaves
five of the six certification tests out of the shards and runs them once against the Release CLI, in the
step "Certify optimized incremental, dependency mutation and external stage parity" and the ones after it.
The cold Feature Lab test still runs in a Debug shard. [Coverage](COVERAGE.md) uses the same split with small
`*_coverage` versions of the two largest matrices.

## Cold Feature Lab acceptance

`native_cli_feature_lab_cold` (`tests/native_cli/feature_lab_cold.py`) proves that the CLI works as shipped.
It copies the CLI, its system assets and pinned FFmpeg to a temporary installation, and Feature Lab without
its `.noveltea` folder. It then runs every authored Test, exports a package, starts it in the real player,
and interrupts preparation and publishing to check that the last good package survives.

- Test the exact CLI you built. Never depend on a warm cache, on Node, or on tools from the source checkout.
- Exit code 77 means **skipped**, not passed. It skips without a build identity or the pinned FFmpeg.
- A checkout with changes has no build identity. Set one with
  `-DNOVELTEA_NATIVE_CLI_BUILD_IDENTITY=dev:<unique-name>`.
- FFmpeg is found at `build/cli/linux/tools/ffmpeg/bin/ffmpeg`, or through
  `NOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG`. A system FFmpeg is not a substitute.
- The player part is reported as a skipped step when there is no player build or no `xvfb-run`.

```sh
cmake --build --preset linux-debug --target noveltea-native-cli noveltea-runtime-cache-publish-certify noveltea-player
ctest --test-dir build/linux-debug --output-on-failure \
  -R '^native_cli_(feature_lab_cold|cold_runtime|public_contract)$'
```

## Who owns which contract

Check here before adding a test, so that a contract has one owner. "Files" are in `tests/native_cli/` unless
a path is given.

| Contract | Owner | Keep separate because |
| --- | --- | --- |
| Reuse of validation results | `incremental_validation_certification.py` | Compares warm results with a cold run and counts work at 1, 101 and 501 Rooms and Feature Lab |
| What an edit affects | `dependency_mutation_certification.py` | Runs the fault matrix on four Rooms and checks bounded work at 101 and 501 Rooms. The instrumented coverage test selects two Rooms. |
| Validation cache files | `portable_validation_cache.py`, `shader_validation_cache.py` | Cold restarts, damaged caches, links and nested shader includes |
| Changes on disk during a check | `tests/tooling/native_disk_project_validation_tests.cpp` | Rejects each kind of change that lands mid-check |
| References and Project sessions | `tools/project_authoring/semantic_graph_certify.cpp`, `project_session_certify.cpp` | Graph shape and edit rules without the CLI |
| CLI arguments, JSON, exit codes | `contract.py` | Public contract, with independently written expected values |
| The CLI as shipped | `feature_lab_cold.py` | Relocation, package export and interrupted writes |
| Rendering | Catch2 programs, readback and [benchmark](GRAPHICS_BENCHMARK.md) tests | Pixels are the contract. Similar pictures may prove different things |

## Rules

**Adding a test**

- Use the smallest Project that shows the behavior: `minimal-project` in
  `editor/src/renderer/test/fixtures/project-compiler-cli/`, or `tests/projects/spatial-reference-a` for a
  Room with an image, font and shader. Copy Feature Lab only when its size or content is the point.
- Do not repeat every fault at every Project size. Cover the faults on a small Project and check scale
  separately, by counting work rather than time.
- A cold `--no-daemon` comparison is needed for the first state and for each changed result. A valid edit
  whose diagnostics already equal a cold-checked baseline does not need another.
- Prepare what the test needs in a temporary folder. Do not skip because a cache or tool output is missing
  from the checkout.
- Do not test source or workflow text with patterns when running the code can prove the same thing.
- Run valid compiled-Project golden fixtures through the public decoder that links and publishes
  the Project. Keep focused codec cases for field admission and diagnostic locations.
- Exercise terminal delivery through a real Job Executor. Queue multiple terminal results before
  checking FIFO order, dispatch limits or recursive dispatch.
- Do not wait out real delays. Cache tests shorten the daemon's idle wait with
  `NOVELTEA_CLI_CERTIFICATION_IDLE_QUIET_MS` (50 to 5000).
- Put editor tests that need no DOM in the Vitest `node` project. `.test.ts` files go there unless
  `editor/vite.config.ts` lists them for `jsdom`; `.test.tsx` files always use `jsdom`.

**Removing or merging a test**

- Before removing a hard contract witness, name the surviving owner and the assertion that proves it. If
  the assertion changes, verify it against a deliberate production mutation. Keep expensive hard
  contracts in the tier that owns them.
- Drop low-risk replays and stepping-stone tests when their cost outweighs the risk they cover.
  Keep the distinctive boundary checks, such as public validation completing without decoding media.
- Keep independent expected values, diagnostics with source positions, real process and relocation tests,
  concurrency failures and tests that must fail. Comparing two calls into the same code proves little.
- Post timings and the list of removed tests on the owning issue, not here.

<!-- not-in-repo: build/ -->
