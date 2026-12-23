# Extended Qualification

The [Extended Qualification workflow](../../.github/workflows/extended-qualification.yml) runs nightly on
`master` and by manual dispatch. It is not a pull request gate, but Release needs its receipt.

It holds the slow or repeated checks that Build leaves out:

- sanitizers and parser fuzz smoke
- repeated Windows daemon, source-cache and worker-lifetime checks
- builds without threads on Linux and Android
- the Web benchmark in Chromium and Firefox
- Android export and update on API 24 and 35 emulators
- native CLI timing and render transport stress

Compiling shipping targets, ordinary CTest, Feature Lab, and package and export checks stay in Build.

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

A manual run accepts an exact lowercase 40-character `sha`, or uses the current `master` commit. The
`source` job requires that commit to be on `master` with a successful `master` push Build. A pull request,
branch or manually started Build is refused, and every other job is then skipped.

All jobs check out the selected commit. The emulator, CLI timing, render transport and Windows stress jobs
reuse files from the selected Build run, after checking where they came from. Those files expire; the
Windows test build lasts seven days. If one is missing, rerun Build. Extended never rebuilds them.

## The receipt

The `qualification` job runs even when other jobs fail. It writes a `noveltea-extended-qualification` artifact only if every job in
`scripts/ci/extended-qualification-contract.json` succeeded; a skipped or cancelled job counts as a
failure. The receipt records the commit, both workflow runs and the contract hash.

**The receipt alone does not authorize a release.** `scripts/ci/release-promotion.mjs` downloads it from the
exact run and checks that run with GitHub, including that it used the selected Build. See
[Release candidates](RELEASE_CANDIDATES.md#how-release-decides).

When you add or remove a job, update the contract file and the `qualification` job's `needs` together.

## Caches

Extended only reads the shared Actions caches. Its own compiler caches are seven-day workflow artifacts,
restored after a checksum from a successful `master` run. A missing one means a slower run, never a skipped
test. See [Release candidates and CI caches](RELEASE_CANDIDATES.md#caches).

## Checking a change

```sh
node --test tests/ci/extended_qualification_tests.mjs tests/ci/cache_budget_tests.mjs
```

<!-- not-in-repo: build/linux-sanitize/ -->
