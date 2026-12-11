// #519: small, repeatable installed-CLI Project authority timing gate.
// This is deliberately independent of Feature Lab and shader compilation.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { cp, mkdir, readFile, readdir, rm, stat, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { createCertificationRoot } from './certification-temp-root.mjs';
import {
  assertPackagedEditorRevision,
  readProductionSourceRevision,
} from './native-production-qualification.mjs';
import { performance } from 'node:perf_hooks';

// #716 compares independently built, explicitly identified artifacts on one
// host. Keep the #519 compatibility gate below unchanged for its callers.
async function matchedHost(args, cliOnly = false) {
  assert.equal(
    args.length,
    cliOnly ? 5 : 10,
    cliOnly
      ? 'Usage: --matched-cli BASE_CLI_SHA CANDIDATE_SHA BASE_CLI CANDIDATE_CLI REPORT'
      : 'Usage: --matched-host BASE_CLI_SHA CANDIDATE_SHA BASE_EDITOR_SHA BASE_CLI CANDIDATE_CLI BASE_EDITOR CANDIDATE_EDITOR BASE_STAGE_MANIFEST CANDIDATE_STAGE_MANIFEST REPORT',
  );
  const [baselineSha, candidateSha] = args;
  const baselineEditorSha = cliOnly ? undefined : args[2];
  const paths = cliOnly ? args.slice(2, 4) : args.slice(3, -1);
  assert.match(baselineSha, /^[a-f0-9]{40}$/);
  assert.match(candidateSha, /^[a-f0-9]{40}$/);
  if (!cliOnly) assert.match(baselineEditorSha, /^[a-f0-9]{40}$/);
  assert.notEqual(baselineSha, candidateSha);
  const [
    baselineCli,
    candidateCli,
    baselineEditor,
    candidateEditor,
    baselineManifest,
    candidateManifest,
  ] = paths.map((p) => path.resolve(p));
  const reportPath = path.resolve(args.at(-1));
  const repository = path.resolve(import.meta.dirname, '../..');
  assert.equal(readProductionSourceRevision(repository), candidateSha);
  const scratch = await createCertificationRoot('nt-716-');
  const cleanEnv = Object.fromEntries(
    Object.entries(process.env).filter(
      ([key]) => !key.startsWith('NOVELTEA_') && !key.startsWith('LD_'),
    ),
  );
  const report = {
    format: 'noveltea.focused-render.performance.v1',
    scope: cliOnly ? 'cli-only' : 'cli-and-packaged-editor',
    host: {
      platform: process.platform,
      arch: process.arch,
      cpu: os.cpus()[0]?.model,
      logicalCpus: os.cpus().length,
      memory: os.totalmem(),
      release: os.release(),
    },
    sides: [],
    comparisons: [],
  };
  const sha256 = async (file) =>
    createHash('sha256')
      .update(await readFile(file))
      .digest('hex');
  async function size(directory) {
    let bytes = 0;
    for (const entry of await readdir(directory, { withFileTypes: true })) {
      const file = path.join(directory, entry.name);
      if (entry.isDirectory()) bytes += await size(file);
      else if (entry.isFile()) bytes += (await stat(file)).size;
    }
    return bytes;
  }
  function invoke(side, args) {
    const start = performance.now();
    const run = spawnSync(side.cli, ['--json', ...args], {
      cwd: scratch,
      env: side.env,
      encoding: 'utf8',
      timeout: 120_000,
      maxBuffer: 16 * 1024 * 1024,
    });
    const milliseconds = performance.now() - start;
    assert.ifError(run.error);
    assert.equal(run.stderr, '');
    const value = JSON.parse(run.stdout);
    assert.equal(run.status, 0, run.stdout);
    assert.equal(value.success, true, run.stdout);
    assert.equal(value.exitCode, 0);
    return { milliseconds, value };
  }
  const summarize = (values) => {
    const sorted = [...values].sort((a, b) => a - b);
    return {
      count: sorted.length,
      medianMs: sorted[Math.floor(sorted.length / 2)],
      p95Ms: sorted[Math.ceil(sorted.length * 0.95) - 1],
    };
  };
  const sides = [];
  try {
    for (const [label, sha, cli, editor, editorSha, manifest] of [
      ['baseline', baselineSha, baselineCli, baselineEditor, baselineEditorSha, baselineManifest],
      ['candidate', candidateSha, candidateCli, candidateEditor, candidateSha, candidateManifest],
    ]) {
      const home = path.join(scratch, label);
      const project = path.join(home, 'project');
      const runtime = path.join(home, 'runtime');
      await mkdir(runtime, { recursive: true, mode: 0o700 });
      await cp(
        path.join(
          repository,
          'editor/src/renderer/test/fixtures/project-compiler-cli/minimal-project',
        ),
        project,
        { recursive: true, filter: (file) => path.basename(file) !== '.noveltea' },
      );
      const side = {
        cli,
        editor,
        project,
        env: {
          ...cleanEnv,
          HOME: home,
          XDG_CONFIG_HOME: path.join(home, 'config'),
          XDG_CACHE_HOME: path.join(home, 'cache'),
          XDG_RUNTIME_DIR: runtime,
        },
        result: { label, sha, cli, editor, warmMs: [] },
      };
      sides.push(side);
      report.sides.push(side.result);
      assert.equal(
        invoke(side, ['--no-daemon', 'daemon', 'status']).value.daemon.build,
        'git:' + sha,
      );
      side.result.cliSha256 = await sha256(cli);
      if (!cliOnly) {
        side.result.editorProof = await assertPackagedEditorRevision(editor, manifest, editorSha);
        side.result.editorManifest = manifest;
      }
      side.result.packageBytes = await size(path.dirname(cli));
      side.result.coldStandaloneMs = invoke(side, [
        '--no-daemon',
        '--project',
        project,
        'validate',
      ]).milliseconds;
      await rm(path.join(project, '.noveltea/cache'), { recursive: true, force: true });
      side.result.coldDaemonMs = invoke(side, ['--project', project, 'validate']).milliseconds;
      for (let i = 0; i < 5; i++) invoke(side, ['--project', project, 'validate']);
    }
    for (let i = 0; i < 30; i++) {
      for (const side of i % 2 ? [...sides].reverse() : sides) {
        side.result.warmMs.push(invoke(side, ['--project', side.project, 'validate']).milliseconds);
      }
    }
    for (const side of sides) {
      side.result.validation = summarize(side.result.warmMs);
      invoke(side, ['daemon', 'stop']);
      if (cliOnly) continue;
      const run = spawnSync(
        process.execPath,
        [path.join(import.meta.dirname, 'benchmark-packaged-project-fields.mjs'), side.editor],
        {
          cwd: repository,
          encoding: 'utf8',
          timeout: 600_000,
          maxBuffer: 16 * 1024 * 1024,
          env: {
            ...cleanEnv,
            NOVELTEA_FIELD_BENCHMARK_STAGE: '1',
            NOVELTEA_FIELD_BENCHMARK_RECORDS: '5000',
            NOVELTEA_FIELD_BENCHMARK_DISPLAY: 'xvfb',
          },
        },
      );
      assert.ifError(run.error);
      side.result.editorLog = run.stdout;
      side.result.editorStderr = run.stderr;
      assert.equal(run.status, 0, run.stderr);
      const marker = 'NOVELTEA_FIELD_BENCHMARK_RESULT=';
      const line = run.stdout.split('\n').find((line) => line.startsWith(marker));
      assert.ok(line, 'Missing packaged editor benchmark result');
      const evidence = JSON.parse(line.slice(marker.length));
      assert.equal(evidence.success, true);
      assert.equal(evidence.stage.graphCalls, 0);
      side.result.editorEnvironment = evidence.environment;
      side.result.stage = evidence.stage.phases['noveltea.project-edit.stage-release-to-ack'];
      assert.ok(side.result.stage.count >= 30);
    }
    if (!cliOnly) {
      assert.deepEqual(
        sides[0].result.editorEnvironment,
        sides[1].result.editorEnvironment,
        'Packaged editor benchmark environments differ',
      );
    }
    for (const workload of cliOnly ? ['validation'] : ['validation', 'stage']) {
      for (const metric of ['medianMs', 'p95Ms']) {
        const [baseline, candidate] = sides.map((side) => side.result[workload][metric]);
        assert.ok(Number.isFinite(baseline) && Number.isFinite(candidate));
        const limit = baseline + Math.max(baseline * 0.1, 1);
        report.comparisons.push({
          workload,
          metric,
          baseline,
          candidate,
          limit,
          pass: candidate <= limit,
        });
      }
    }
    assert.ok(
      report.comparisons.every((row) => row.pass),
      'Matched-host performance regression',
    );
  } catch (error) {
    report.error = String(error);
    throw error;
  } finally {
    for (const side of sides) {
      try {
        invoke(side, ['daemon', 'stop']);
      } catch {
        /* preserve the gate result */
      }
    }
    await mkdir(path.dirname(reportPath), { recursive: true });
    await writeFile(reportPath, JSON.stringify(report, null, 2) + '\n');
    await rm(scratch, { recursive: true, force: true });
  }
}

if (['--matched-host', '--matched-cli'].includes(process.argv[2])) {
  const cliOnly = process.argv[2] === '--matched-cli';
  await matchedHost(process.argv.slice(3), cliOnly);
  console.log(
    cliOnly
      ? 'Matched-host CLI validation portion PASSED; packaged editor comparison remains required.'
      : 'Matched-host focused-render performance gate PASSED.',
  );
  process.exit(0);
}

const cli = path.resolve(process.argv[2] ?? 'build/cli/linux/noveltea');
const root = await createCertificationRoot('noveltea-519-performance-');
const baseline = path.join(root, 'legacy');
const native = path.join(root, 'native');
const envBase = { ...process.env, NOVELTEA_CLI_CERTIFICATION: '1' };

function execute(project, candidate, args, daemon = true) {
  const started = performance.now();
  const effectiveArgs = [...args];
  const output = effectiveArgs.indexOf('--output');
  if (output >= 0)
    effectiveArgs[output + 1] = path.join(
      root,
      candidate ? 'native-export.ntproject' : 'legacy-export.ntproject',
    );
  const run = spawnSync(
    cli,
    [
      ...(daemon ? [] : ['--no-daemon']),
      '--json',
      ...(project ? ['--project', project] : []),
      ...effectiveArgs,
    ],
    {
      cwd: root,
      encoding: 'utf8',
      timeout: 120_000,
      maxBuffer: 16 * 1024 * 1024,
      env: {
        ...envBase,
        NOVELTEA_CLI_CERTIFICATION_NATIVE_LIFECYCLE: candidate ? '1' : '0',
        NOVELTEA_CLI_CERTIFICATION_POISON_LEGACY_WORKSPACE: candidate ? '1' : '0',
        NOVELTEA_CLI_CERTIFICATION_DAEMON_ID: `noveltea-519-benchmark-${process.pid}-${candidate ? 'native' : 'legacy'}`,
        NOVELTEA_CLI_CERTIFICATION_DAEMON_RUNTIME_ROOT: path.join(
          root,
          candidate ? 'native-daemon' : 'legacy-daemon',
        ),
      },
    },
  );
  assert.ifError(run.error);
  assert.equal(run.stderr, '', `JSON command emitted stderr: ${args.join(' ')}`);
  const payload = JSON.parse(run.stdout);
  assert.equal(run.status, payload.exitCode, `${args.join(' ')} failed: ${run.stdout}`);
  return { milliseconds: performance.now() - started, payload };
}

const measurements = [];
function compare(label, args, daemon = true) {
  const legacy = execute(baseline, false, args, daemon);
  const current = execute(native, true, args, daemon);
  assert.equal(current.payload.success, legacy.payload.success, `${label} semantic result changed`);
  assert.equal(current.payload.exitCode, legacy.payload.exitCode, `${label} exit category changed`);
  assert.equal(
    current.payload.success,
    true,
    `${label}: ${JSON.stringify(current.payload.diagnostics)}`,
  );
  const ratio = current.milliseconds / Math.max(legacy.milliseconds, 1);
  // Busy shared CI hosts and first-time daemon/bootstrap work have large fixed
  // jitter. Flag only *both* a 3x slowdown and >500 ms of extra wall time.
  // This detects material regressions without falsely failing tiny sub-ms
  // local work when whole-process startup dominates.
  assert.ok(
    ratio <= 3 || current.milliseconds - legacy.milliseconds <= 500,
    `${label} material regression: ${current.milliseconds.toFixed(1)}ms native vs ` +
      `${legacy.milliseconds.toFixed(1)}ms legacy (${ratio.toFixed(2)}x).`,
  );
  const row = {
    label,
    oracleMs: Math.round(legacy.milliseconds),
    nativeMs: Math.round(current.milliseconds),
    ratio: Number(ratio.toFixed(2)),
  };
  measurements.push(row);
  console.log(`  ${label}: oracle=${row.oracleMs}ms candidate=${row.nativeMs}ms (${row.ratio}x)`);
}

try {
  const created = execute(
    null,
    false,
    ['project', 'create', baseline, '--name', 'Performance Fixture'],
    false,
  );
  assert.equal(created.payload.success, true);
  await cp(baseline, native, { recursive: true });
  for (const project of [baseline, native]) {
    const room = execute(
      project,
      project === native,
      ['entity', 'create', 'rooms', 'performance'],
      false,
    );
    assert.equal(room.payload.success, true);
    const manifest = path.join(project, 'project.yaml');
    await writeFile(
      manifest,
      `${await readFile(manifest, 'utf8')}\nentrypoint:\n  kind: room\n  id: performance\n`,
    );
  }

  compare('cold standalone validation', ['validate'], false);
  // A standalone validation may persist the exact-result cache. Remove it
  // before daemon cold admission so the oracle cannot return a 20 ms cached
  // result against the candidate's actual first native Project admission.
  for (const project of [baseline, native])
    await rm(path.join(project, '.noveltea/cache'), { recursive: true, force: true });
  compare('cold daemon admission', ['validate']);
  compare('unchanged warm validation', ['validate']);

  for (const project of [baseline, native]) {
    const room = path.join(project, 'records/rooms/performance.yaml');
    await writeFile(room, `${await readFile(room, 'utf8')}\n# benchmark changed Room source\n`);
  }
  compare('one-record YAML change', ['validate']);

  for (const project of [baseline, native]) {
    const lua = path.join(project, 'scripts/bootstrap.lua');
    await writeFile(lua, `${await readFile(lua, 'utf8')}\n-- benchmark changed Lua source\n`);
  }
  compare('one-source Lua change', ['validate']);
  // No platform template or external signing credentials are necessary for
  // the Project-export admission+serialization boundary.
  compare(
    'Project export preparation',
    ['project', 'export', '--output', 'export.ntproject'],
    false,
  );
  console.log(`Native CLI performance gate PASSED: ${measurements.length} stages.`);
  console.log(JSON.stringify({ format: 'noveltea.native-cli-performance', measurements }));
} finally {
  for (const candidate of [false, true]) {
    try {
      execute(null, candidate, ['daemon', 'stop']);
    } catch {
      /* preserve the original error */
    }
  }
  await rm(root, { recursive: true, force: true });
}
