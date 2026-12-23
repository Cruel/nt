# CLI validation benchmark

Measures how long `noveltea validate` takes and how much work it does after each kind of change. Run it by
hand before and after changing validation, its caches or the daemon. CI does not run it, and it has no time
limits. The rules for that code are in [CLI daemon](../editor/CLI_DAEMON.md).

```sh
pnpm -C editor run noveltea:build
node editor/scripts/build-native-authoring-addon.mjs --addon-only
python3 tests/native_cli/validation_performance.py build/cli/linux/noveltea . \
  --issue <number> --output build/reports/cli-validation.json
```

It needs the Release CLI, the native editor addon and Node. It works on temporary copies of Feature Lab and of
generated Projects with 1, 101 and 501 Rooms. `--size feature-lab`, `1`, `101` or `501` runs only one of them.
`--machine <name>` labels the host. `--offline-reconciliation` adds restarts after several Rooms changed while
no daemon was running.

| State in the output | Measures |
| --- | --- |
| `uncached-start` | First request, with no daemon and no cache |
| `unchanged-resident` | The same request again |
| `warm-saved-label`, `warm-saved-lua` | One saved edit while the daemon runs. The median of three edits is the main number |
| `cached-restart`, `uncached-restart` | A new daemon with and without the cache on disk |
| `no-daemon` | A run without the daemon |

The editor's in-memory validation and the time of its edits are listed separately.

- Read the work counters first. An unchanged Project must recheck 0 records and a label edit 1. The script
  fails if that is wrong. Times only help on the same idle host.
- "Uncached" means no NovelTea cache. The operating system may still have the files in memory.
- The profile turns off the daemon's shortcut for repeated requests, so `unchanged-resident` is slower here
  than in normal use.
- The report records the commit, build options and file hashes. Compare only Release builds, and post results
  on the issue.

To compare two CLI builds against a limit, use
[the comparison on one host](../architecture/certifications/cli-focused-rendering.md#performance-on-one-host).
Do not use `certify-native-cli-performance.mjs` without `--matched-host` or `--matched-cli` for that, because
it then runs the same CLI against itself.

<!-- not-in-repo: build/ -->
