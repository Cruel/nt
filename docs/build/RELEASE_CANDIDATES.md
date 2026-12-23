# Release candidates and CI caches

Release never compiles shipping binaries. Every CLI, player and editor that ships is built once by the
[Build workflow](../../.github/workflows/build.yml), and the
[Release workflow](../../.github/workflows/release.yml) promotes those exact files.

The merge to `master` is done. The remaining acceptance evidence is tracked in
[#646](https://github.com/Cruel/nt/issues/646).

## The candidate catalog

`scripts/ci/release-candidates.json` lists every candidate: target, variant, preset, compiler, ABI floor,
artifact name and pinned inputs. Workflows read these values from it instead of repeating them, and
`tests/ci/production_candidate_tests.mjs` checks that they agree.

| Candidates | Compatibility floor |
| --- | --- |
| `linux-host-cli-x64` | glibc 2.39. For development snapshots and CI only, never the Release CLI. |
| `linux-release-cli-x64` | Debian 12: glibc 2.36, GLIBCXX 3.4.30 |
| `windows-release-cli-x64` | Windows 10, built with MinGW GNU, not MSVC |
| `macos-release-cli-arm64` | macOS 14 |
| `linux-player-x64-*` | glibc 2.28, built in a pinned container |
| `windows-player-x64-*` | Windows 10 1809, built with MSVC |
| `macos-player-arm64-*` | macOS 11 |
| `web-player-{threads,no-threads}-*` | Pinned Emscripten SDK, `MinSizeRel` |
| `android-player-arm64-*` | Android API 24, 16 KiB ELF alignment |
| `android-player-x64-debug` | Diagnostic only. It can never be promoted. |
| `linux-editor-x64`, `windows-editor-x64`, `macos-editor-arm64` | Installers, with a native addon at the host's floor |

`*` stands for the `release` and `devtools` variants.

To add a shipped binary:

1. Add its preset, and a vcpkg triplet if it needs a new one.
2. Add its catalog row, then a Build job or matrix entry that produces it, and one that launches it.
3. Add it to the matching Release job, and to `.github/verify-release-inventory.mjs` and
   `.github/generate-template-registry.mjs`.
4. For a new player platform, also update the export code and certification contract in
   [Platforms](PLATFORM_EXPORT_SUPPORT.md).
5. Extend the tests in `tests/ci/`.

## Producing and checking a candidate

Producers use `.github/actions/produce-candidate`, which runs `scripts/ci/release-candidate.mjs produce`.
It writes `noveltea-candidate.json` beside the files. The manifest records the source commit, the producing
run, compiler, flags and ABI floor, hashes of the pinned inputs and generated schemas, and the size and hash
of every file.

`release-candidate.mjs verify` has three stages:

- `qualify`: used inside the same Build run, before a job uses another job's candidate.
- `promote`: used by Release. It also asks GitHub to confirm that the producer was a successful `master`
  push Build of the same commit.
- `diagnose`: used only for the Android x86_64 Debug candidate.

Verification fails on an unknown version, a missing, extra or hidden file, a symbolic link, or a path
outside the candidate. A CLI must also report `git:<commit>` as its own build identity, without a dirty
suffix.

Android is checked against its real compiler commands, because Gradle may choose `Release`,
`RelWithDebInfo` or `MinSizeRel`. A Debug or unoptimized build is rejected.

Desktop launch jobs combine the player and CLI candidates and run a real export, without rebuilding
either. The Windows and macOS CLI are uploaded before their full certification job runs, so one candidate
on its own proves nothing: the whole Build must succeed.

## How Release decides

1. `node scripts/ci/release-promotion.mjs authorize <commit>` selects a successful `master` push Build of
   that exact commit with every required artifact present and unexpired.
2. It looks for an [Extended Qualification](EXTENDED_QUALIFICATION.md) receipt for the same commit **and**
   that Build run. If there is none, it starts Extended and waits for it.
3. It writes `build/release-authority.json` with the run IDs and attempts of both.
4. Jobs restore candidates with `.github/actions/restore-release-candidate`, then run each platform's
   export, launch, dependency and installer checks.
5. `release-inventory` and `publish` check the same runs and attempts again.

Rules:

- If any evidence is missing, expired or invalid, Release fails. Run Build and Extended again for that
  commit. Never add a Release-only rebuild.
- A pull request, fork, branch or manually started Build never authorizes a release.
- Only a pushed `v*` tag that matches `VERSION` publishes. A manually started Release can qualify but not
  publish.
- `scripts/ci/promote-release-template.mjs` may change only release metadata in descriptors, SBOMs and
  detached-symbol build IDs. `scripts/ci/promote-editor-candidate.mjs` may only verify and rename
  installers. Compiled files keep their hashes.
- `release-examples` must pass before the release inventory, with the same catalog, player and CLI.

## Workflows that follow Build

These run separately, so a failure in one never turns Build red:

- `development-snapshot.yml`: see [Development snapshots](DEVELOPMENT_SNAPSHOTS.md). Only `master` pushes
  publish.
- `site-after-build.yml`: deploys the Website from a successful Build. Pull requests get a preview.
- `site-release.yml`: deploys after a published Release and ignores manual Release runs.

Keep the workflow name `Build` and the artifact names `noveltea-host-cli-linux-x64`,
`noveltea-web-player-threads-release` and `noveltea-development-examples`. Other workflows look them up.

## Caches

A cache may only make a run faster. It never replaces a source pin, a check or a test.

### Compiler objects

`.github/actions/setup-ccache` and `save-ccache` key each cache by runner, purpose, build mode, compiler
and the CMake and vcpkg inputs.

- Pull requests restore only. Trusted pushes save, and only after misses: when nothing was restored, or
  with at least eight misses or a 5% miss rate.
- The size limit is `CCACHE_MAXSIZE` in the workflow, 256M unless a job sets its own. Each job's summary
  shows its hits and misses. Raise it in measured steps, because
  old and new generations exist together for a while.
- MSVC and the Android NDK are identified by content, not by timestamps, which change with runner images.
- Coverage and Extended keep their compiler caches as seven-day workflow artifacts, outside the shared
  quota. Coverage needs the pinned newer ccache installed by `scripts/ci/install-coverage-ccache.sh`.

### vcpkg

- Cache compiled packages, never the vcpkg checkout. `scripts/ci/pin-vcpkg.mjs` checks out the commit
  pinned in `vcpkg-configuration.json`, and a restored cache cannot change it.
- Linux caches rotate weekly for each configuration. The Windows GNU CLI saves a new generation when its
  package list changes.
- MSVC and MinGW outputs never share a cache.

### Quota

```sh
node scripts/ci/cache-budget.mjs report      # occupancy and what could be removed
node scripts/ci/cache-budget.mjs allocation  # room left under the 10 GiB limit
node scripts/ci/cache-budget.mjs apply       # remove superseded generations
```

These need a `gh` with the `cache` command. `cache-maintenance.yml` runs `apply` daily and after trusted
runs. It keeps the newest generation of every configuration on each ref, and fails rather than deleting a
unique cache to reach its 9.5 GiB ceiling.

To measure a cold build, invalidate one scope in a development run. Do not delete production caches.

## Package installation on runners

Linux jobs install host packages with `scripts/ci/install-apt-packages.sh`. It retries index refreshes and
downloads across mirrors, then installs once from what it downloaded. Compiling, installing and testing are
never retried.

## Checking a change

```sh
node --test tests/ci/*.mjs
```

This covers the catalog, trust rules, workflows and cache policy. Run `pnpm install --frozen-lockfile`
first, and have `uv`, CMake and Python 3.12 available. These tests cannot show that hosted runners pass.

<!-- not-in-repo: build/release-authority.json -->
