# Linux focused rendering qualification

How to show that `noveltea render` works in the installed Linux CLI without a display, a GPU or graphics
libraries, and that it did not make the CLI or editor slower. Use it for V2 or V3 work that changes the
renderer worker or the CLI's packaging. CI runs the first part in every Build. Record results on the owning
issue ([#716](https://github.com/Cruel/nt/issues/716) has the original ones), not in Git.

How rendering works is in the [CLI guide](../../editor/CLI.md). Windows and macOS cannot render yet.

## Installed Release check

Work from a clean checkout. `noveltea:build` configures, builds and stages the Release CLI and its private
renderer worker. Never combine the CLI with a worker or resources from another build.

```sh
pnpm -C editor run noveltea:build
node editor/scripts/check-native-cli-closure.mjs
mkdir -p build/reports/cli-focused-rendering
python3 tests/native_cli/focused_render_isolation.py --cpu-only \
  --cli build/cli/linux/noveltea --source-root . \
  --report build/reports/cli-focused-rendering/cpu-render.log
python3 tests/native_cli/focused_render_isolation.py \
  --cli build/cli/linux/noveltea --source-root . \
  --report build/reports/cli-focused-rendering/no-graphics.json
pnpm -C editor run noveltea:certify -- "$PWD/build/cli/linux/noveltea" --cli-only
```

- `--cpu-only` hides the display and the GPU. Software and automatic rendering must succeed, and a request
  for hardware must fail with a clear error.
- Without it, the test uses a folder tree that has no graphics libraries. Ordinary commands must work there,
  even without the worker.
- If the system does not allow unprivileged namespaces, run the isolation test with `sudo -n` and `--sudo`.
- To check the prebuilt shader compiler too, repeat with `NOVELTEA_PREBUILT_SHADERC_ROOT` set, after
  clearing `build/linux-authoring-release`.
- A hardware rendering pass depends on the machine. Report it as not checked when there is no GPU.

The expected results are in `tests/native_cli/focused_render.py`: small pixel regions at 1280×720 with a
tolerance of 3 per channel, identical pixels when repeated, clear failures, unchanged source files and
complete output files. Do not relax them.

The other pixel checks are in [spatial qualification](../../build/SPATIAL_QUALIFICATION.md#reference-fixtures).

## Performance on one host

Build the baseline and the candidate separately, each from its own exact revision, and run both on the same
idle host. The CLI and editor baselines may be different revisions.

```sh
node editor/scripts/certify-native-cli-performance.mjs --matched-host \
  "$BASE_CLI_SHA" "$CANDIDATE_SHA" "$BASE_EDITOR_SHA" "$BASE_CLI" "$CANDIDATE_CLI" \
  "$BASE_EDITOR" "$CANDIDATE_EDITOR" \
  "$BASE_STAGE_MANIFEST" "$CANDIDATE_STAGE_MANIFEST" \
  build/reports/cli-focused-rendering/performance.json
```

- It checks the revision inside each CLI and packaged editor first.
- It then compares 30 pairs of warm `validate` runs, and the editor's Stage edits with 5,000 records.
- The candidate's median and p95 may each exceed the baseline by 10% or 1 ms, whichever is larger.
- `--matched-cli BASE_CLI_SHA CANDIDATE_SHA BASE_CLI CANDIDATE_CLI REPORT` compares only the CLI. It does not
  cover the editor part.
- Do not compare times from different hosts, and do not skip a missing build.

<!-- not-in-repo: build/ -->
