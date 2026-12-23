# Coverage

Coverage shows code that no test reaches. It does not prove that covered code is tested well. Use it with the
[test policy](../agents/development.md#meaningful-tests), and never add empty assertions to raise a number.
There is no required percentage, and C++ and editor numbers are never combined.

## What is measured

| Report | Measures | Does not cover |
| --- | --- | --- |
| Native | C++ in `engine/`, `apps/` and `tools/editor_tool/`, on Linux with GCC. Filters: `cmake/gcovr.cfg` | Tests, dependencies, generated code, stubs, the rest of `tools/`, and anything run on Web or Android |
| Editor | TypeScript in `editor/src/`, run by Vitest. Filters: `editor/vite.config.ts` | Tests, declarations, generated routes and UI primitives, and the packaged Electron app |

- Files that no test loads count as 0% in the editor report. The native report shows only compiled files.
- `cmake/` builds the native code with `-Og -g0` and atomic counters. Threads would corrupt ordinary
  counters, and `-O0` makes Project validation far too slow. Compare only reports with the same flags.
- Dependencies are not instrumented.

## In CI

The `Coverage` workflow runs on pull requests and pushes to `master`. It is separate from `Build` and not
required for merging.

1. One job builds the instrumented code and shares the exact files with the others.
2. Two native CTest shards, three CLI shards and Feature Lab run at the same time, each with its own counters.
   `linux-native-shards.py --profile coverage` picks the shards.
3. A last job merges the six native reports. Overlapping lines count once. The editor job runs on its own
   once the build is ready.

Results are in the job summary, on Codecov (flags `native` and `editor`), and in two artifacts:

| Artifact | Contents |
| --- | --- |
| `noveltea-coverage-cpp` | `ctest-1`, `ctest-2`, `ctest-cli-1` to `-3`, `feature-lab`, and `combined` with the total. Each has HTML, JSON and Cobertura |
| `noveltea-coverage-editor` | HTML, JSON and LCOV |

- A failed test or report fails the job. A failed Codecov upload does not. Pull requests from forks skip the
  upload.
- If one native suite fails, `combined` is only for diagnosis and is not sent to Codecov.
- Percentage checks and pull request comments are set up in Codecov, not in this repository.
- Compiler caches come only from successful `master` runs. Cache limits are in
  [Release candidates](RELEASE_CANDIDATES.md).

### Counters and killed processes

gcov writes its counters when a process exits, so a process that is killed can leave a broken file.

- Each CLI process writes to its own folder, and the folders are merged after every process has ended.
- Tests that kill a process on purpose must record its PID, as the daemon tests do. Only those counters are
  left out.
- Any other broken counter file fails the job. The file is kept in the shard's `diagnostics/` folder.
- Run Feature Lab with `--no-daemon`. A daemon that is still running can change counters while they are read.

## Run it locally

You need GCC, `uv`, the [normal Linux setup](BUILD_AND_VERIFY.md#linux-c) and a built host CLI. Use a separate
build folder, because instrumented objects and counters must not mix with normal builds.

For the editor only:

```sh
pnpm -C editor exec vp pack
pnpm -C editor run test:coverage
node scripts/coverage-summary.mjs editor editor/coverage/coverage-summary.json
```

For C++, build once:

```sh
cmake --preset linux-debug -B build/linux-coverage \
  -DNOVELTEA_ENABLE_COVERAGE=ON -DNOVELTEA_BUILD_HOST_TOOLS=ON
cmake --build build/linux-coverage
cmake --build build/linux-coverage --target noveltea-cli-native-certify
```

To see what one test program covers, reset the counters, run it and make a report:

```sh
node scripts/native-coverage.mjs reset build/linux-coverage
./build/linux-coverage/tests/<target>
node scripts/native-coverage.mjs report build/linux-coverage build/reports/coverage/cpp/<name>
```

For the whole set, as CI does it:

```sh
python3 scripts/ci/linux-native-shards.py --build build/linux-coverage \
  --plan build/linux-coverage/ci-native-shards.json --profile coverage plan

for shard in native-1 native-2 cli-1 cli-2 cli-3; do
  report="build/reports/coverage/cpp/ctest-${shard#native-}"
  node scripts/native-coverage.mjs reset build/linux-coverage
  mkdir -p "$report"
  test ! -e build/linux-coverage.gcov-cli
  xvfb-run -a python3 scripts/ci/linux-native-shards.py \
    --build build/linux-coverage --plan build/linux-coverage/ci-native-shards.json \
    --profile coverage run "$shard" --junit "$PWD/$report/test-results.xml"
  if [[ "$shard" == cli-* ]]; then
    node scripts/native-coverage.mjs restore-isolated build/linux-coverage "$report/diagnostics"
    mv build/linux-coverage.gcov-cli "$(mktemp -d build/coverage-frozen.XXXXXXXX)/gcov-cli"
  fi
  node scripts/native-coverage.mjs report build/linux-coverage "$report"
done

node editor/scripts/private-media-tools.mjs build/coverage-media
node scripts/native-coverage.mjs reset build/linux-coverage
mkdir -p build/reports/coverage/cpp/feature-lab
NOVELTEA_FFMPEG="$PWD/build/coverage-media/tools/ffmpeg/bin/ffmpeg" \
NOVELTEA_ENGINE_WORKER="$PWD/build/linux-coverage/tools/editor_tool/noveltea-engine-worker" \
  xvfb-run -a build/linux-coverage/tools/editor_tool/native-cli/noveltea \
    --no-daemon --project tests/projects/feature-lab --json test run \
    > build/reports/coverage/cpp/feature-lab/test-results.json
node scripts/native-coverage.mjs report build/linux-coverage build/reports/coverage/cpp/feature-lab
node scripts/native-coverage.mjs merge build/reports/coverage/cpp
```

Open `index.html` in a report folder, or `editor/coverage/index.html`.

- Wait until every test process has ended before you reset, report or merge.
- Do not run other instrumented programs between a reset and its report.
- Do not mix reports from different revisions or settings.

<!-- not-in-repo: build/ editor/coverage/ -->
