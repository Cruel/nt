// #534: independent installed native CLI contracts. No imported Project
// validator, TypeScript reference executable, differential or candidate flag.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdir, mkdtemp, readFile, rm, stat, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import {
  assertProductionInputs,
  checkProductionJsonCommand,
  isolatedProductionEnvironment,
} from './native-production-qualification.mjs';
import { assertInstalledNativeCliBuild } from './native-production-qualification.mjs';

if (process.argv.length !== 3 && (process.argv.length !== 4 || process.argv[3] !== '--production'))
  throw new Error(
    'Usage: certify-native-cli-public-contracts.mjs <installed-native-cli> [--production]',
  );
const cli = path.resolve(process.argv[2]);
await assertProductionInputs(cli);
await assertInstalledNativeCliBuild(cli);

const scratch = await mkdtemp(path.join(os.tmpdir(), 'noveltea-534-public-contracts-'));
const project = path.join(scratch, 'project');
const home = path.join(scratch, 'home');
const environment = isolatedProductionEnvironment(process.env, home);
const exactRevision = (revision, name) => {
  assert.match(
    revision,
    /^xxh3-128:[0-9a-f]{32}$/,
    `${name} must carry an XXH3-128 source revision.`,
  );
  return revision;
};
let checked = 0;

function json(args, { daemon = false, projectRoot = project, env = {} } = {}) {
  const response = checkProductionJsonCommand(
    cli,
    [
      ...(daemon ? [] : ['--no-daemon']),
      '--json',
      ...(projectRoot ? ['--project', projectRoot] : []),
      ...args,
    ],
    { env: { ...environment, ...env }, timeout: 180_000 },
  );
  assert.equal(
    response.diagnostics.some((item) => item.code === 'CLI_NATIVE_CANDIDATE_UNCLAIMED'),
    false,
    `Unimplemented native route: ${args.join(' ')}`,
  );
  checked += 1;
  return response;
}

function success(response, label) {
  assert.equal(response.success, true, `${label}: ${JSON.stringify(response.diagnostics)}`);
  assert.equal(response.exitCode, 0);
  return response;
}

function error(response, exitCode, expectedCode, expectedPath) {
  assert.equal(response.success, false);
  assert.equal(response.exitCode, exitCode);
  assert.ok(
    response.diagnostics.some(
      (item) =>
        item.code === expectedCode &&
        item.severity === 'error' &&
        (expectedPath === undefined || item.path === expectedPath),
    ),
    `Missing golden diagnostic ${expectedCode}: ${JSON.stringify(response.diagnostics)}`,
  );
}

try {
  await mkdir(path.join(home, 'runtime'), { recursive: true, mode: 0o700 });
  const help = spawnSync(cli, ['--help'], { env: environment, encoding: 'utf8', timeout: 30_000 });
  assert.ifError(help.error);
  assert.equal(help.status, 0);
  // The Windows CRT translates the native CLI's LF help text to CRLF.
  // Normalize presentation line endings, not the actual command output contract.
  const helpText = help.stdout.replace(/\r\n/g, '\n');
  assert.match(helpText, /^NovelTea headless CLI\n\nUsage:/);
  assert.match(helpText, /\bcomfyui workflows\b/);
  assert.match(helpText, /\bplatform export\b/);
  assert.equal(help.stderr, '');
  assert.doesNotMatch(helpText, /__editor-native/);
  // The packaged Electron editor uses the same installed native CLI for its
  // private operations; this is not a public command in the public inventory.
  const internal = (operation, payload) => {
    const invocation = spawnSync(cli, ['__editor-native', operation], {
      env: environment,
      encoding: 'utf8',
      input: JSON.stringify(payload),
      timeout: 30_000,
    });
    assert.ifError(invocation.error);
    assert.equal(invocation.status, 0, `${operation}: ${invocation.stderr}`);
    assert.equal(invocation.stderr, '', `${operation}: unexpected stderr`);
    return JSON.parse(invocation.stdout);
  };
  assert.deepEqual(internal('path-metadata', { path: path.join(scratch, 'absent') }), {
    ok: true,
    kind: 'missing',
  });
  assert.deepEqual(internal('path-metadata', {}), {
    ok: false,
    error: 'Path metadata request requires path.',
  });
  assert.deepEqual(internal('unsupported-internal-operation', {}), {
    ok: false,
    error: 'unknown native operation',
  });
  const narrativeAcceptance = spawnSync(
    process.env.PYTHON ?? (process.platform === 'win32' ? 'python' : 'python3'),
    [
      path.resolve(import.meta.dirname, '../../tests/native_cli/narrative.py'),
      cli,
      path.resolve(import.meta.dirname, '../..'),
    ],
    { env: environment, encoding: 'utf8', timeout: 180_000 },
  );
  assert.ifError(narrativeAcceptance.error);
  assert.equal(
    narrativeAcceptance.status,
    0,
    `Installed narrative CLI acceptance failed: ${narrativeAcceptance.stdout}\n${narrativeAcceptance.stderr}`,
  );
  const metricsAcceptance = spawnSync(
    process.env.PYTHON ?? (process.platform === 'win32' ? 'python' : 'python3'),
    [
      path.resolve(import.meta.dirname, '../../tests/native_cli/narrative_metrics.py'),
      cli,
      path.resolve(import.meta.dirname, '../..'),
    ],
    { env: environment, encoding: 'utf8', timeout: 180_000 },
  );
  assert.ifError(metricsAcceptance.error);
  assert.equal(
    metricsAcceptance.status,
    0,
    `Installed narrative metrics acceptance failed: ${metricsAcceptance.stdout}\n${metricsAcceptance.stderr}`,
  );
  const routesAcceptance = spawnSync(
    process.env.PYTHON ?? (process.platform === 'win32' ? 'python' : 'python3'),
    [
      path.resolve(import.meta.dirname, '../../tests/native_cli/narrative_routes.py'),
      cli,
      path.resolve(import.meta.dirname, '../..'),
    ],
    { env: environment, encoding: 'utf8', timeout: 180_000 },
  );
  assert.ifError(routesAcceptance.error);
  assert.equal(
    routesAcceptance.status,
    0,
    `Installed route-aware narrative metrics failed: ${routesAcceptance.stdout}\n${routesAcceptance.stderr}`,
  );
  // Public command inventory owns executable coverage certification as well
  // as Story validation/context/readiness. Exercise the installed CLI, not a
  // separately built test-only executable.
  const coverageAcceptance = spawnSync(
    process.env.PYTHON ?? (process.platform === 'win32' ? 'python' : 'python3'),
    [
      path.resolve(import.meta.dirname, '../../tests/native_cli/narrative_coverage.py'),
      cli,
      path.resolve(import.meta.dirname, '../..'),
    ],
    { env: environment, encoding: 'utf8', timeout: 180_000 },
  );
  assert.ifError(coverageAcceptance.error);
  assert.equal(
    coverageAcceptance.status,
    0,
    `Installed narrative coverage acceptance failed: ${coverageAcceptance.stdout}\n${coverageAcceptance.stderr}`,
  );
  const repairAcceptance = spawnSync(
    process.env.PYTHON ?? (process.platform === 'win32' ? 'python' : 'python3'),
    [path.resolve(import.meta.dirname, '../../tests/native_cli/repair_project.py'), cli],
    { env: environment, encoding: 'utf8', timeout: 180_000 },
  );
  assert.ifError(repairAcceptance.error);
  assert.equal(
    repairAcceptance.status,
    0,
    `Installed repair project certification failed: ${repairAcceptance.stdout}\n${repairAcceptance.stderr}`,
  );
  error(json(['--not-a-global-option'], { projectRoot: null }), 2, 'CLI_USAGE', '/');
  error(json(['validate', '--invalid'], { projectRoot: null }), 2, 'CLI_USAGE', '/');

  const created = success(
    json(['project', 'create', project, '--name', 'Contract Fixture'], { projectRoot: null }),
    'Project creation',
  );
  assert.equal(created.projectId, 'contract-fixture');
  assert.equal(created.projectRoot, project);
  assert.equal(created.projectFilePath, path.join(project, 'project.yaml'));
  assert.equal((await stat(created.projectFilePath)).isFile(), true);
  const originalManifest = await readFile(created.projectFilePath, 'utf8');
  assert.match(originalManifest, /^schemaVersion: 1$/m);
  error(json(['validate']), 4, 'COMPILER_ENTRYPOINT_REQUIRED', '/entrypoint');

  const create = success(json(['entity', 'create', 'rooms', 'start']), 'Room creation');
  assert.deepEqual(create.plan.writes, ['records/rooms/start.yaml']);
  assert.deepEqual(create.plan.deletes, []);
  assert.equal(create.dryRun, false);
  const roomFile = path.join(project, 'records/rooms/start.yaml');
  assert.match(await readFile(roomFile, 'utf8'), /^id: start$/m);
  const inspect = success(json(['entity', 'inspect', 'rooms', 'start']), 'Room inspection');
  assert.equal(inspect.record.id, 'start');
  assert.equal(inspect.record.data.kind, 'room');
  assert.ok(Array.isArray(inspect.record.data.stages));
  assert.equal(Object.hasOwn(inspect.record.data, 'presentationSpace'), false);
  assert.equal(Object.hasOwn(inspect.record.data, 'background'), false);
  assert.equal(inspect.record.data.description.source.text, '');
  error(
    json(['entity', 'inspect', 'rooms', 'absent']),
    4,
    'authoring.entity.not_found',
    '/rooms/absent',
  );
  error(json(['entity', 'inspect', 'bogus', 'start']), 2, 'CLI_USAGE', '/');

  await writeFile(
    created.projectFilePath,
    `${originalManifest}\nentrypoint:\n  kind: room\n  id: start\n`,
  );
  const cold = success(json(['validate']), 'Cold native validation');
  assert.deepEqual(success(json(['validate'])).diagnostics, cold.diagnostics);
  // Do not acquire a resident daemon writer lease before testing that a
  // standalone CLI process can independently recover a corrupt disk ledger.
  const cacheFile = path.join(project, '.noveltea/cache/authoring/native-clean-current.json');
  const cache = JSON.parse(await readFile(cacheFile, 'utf8'));
  assert.equal(cache.contract, 'noveltea.native-clean-validation.v1');
  const manifestRevision = exactRevision(cache.sources['project.yaml'].revision, 'project.yaml');
  const roomRevision = exactRevision(
    cache.sources['records/rooms/start.yaml'].revision,
    'rooms/start',
  );
  await writeFile(cacheFile, '{not a native cache');
  success(json(['validate']), 'Rejected corrupt disposable cache');
  assert.equal(JSON.parse(await readFile(cacheFile, 'utf8')).contract, cache.contract);
  const needsFormat = json(['fmt', 'project.yaml', '--check']);
  assert.equal(needsFormat.success, false);
  assert.notEqual(needsFormat.exitCode, 0);
  assert.ok(
    needsFormat.diagnostics.some(
      (item) =>
        item.code === 'FMT_CHANGE' && item.path === '/project.yaml' && item.severity === 'warning',
    ),
  );
  success(json(['fmt', 'project.yaml']), 'Native format write');
  success(json(['validate']), 'Validation after formatting');
  const formattedCache = JSON.parse(await readFile(cacheFile, 'utf8'));
  assert.notEqual(
    exactRevision(formattedCache.sources['project.yaml'].revision, 'formatted project.yaml'),
    manifestRevision,
    'Formatting a source must invalidate its previous cached revision.',
  );
  assert.equal(
    exactRevision(
      formattedCache.sources['records/rooms/start.yaml'].revision,
      'unchanged rooms/start',
    ),
    roomRevision,
    'Unchanged sources retain their exact cached revisions.',
  );
  // The standalone writer must publish its formatted generation before a
  // long-lived daemon acquires the exclusive clean-cache publication lease.
  const warm = success(json(['validate'], { daemon: true }), 'Daemon native validation');
  assert.deepEqual(warm.diagnostics, cold.diagnostics, 'Local and daemon diagnostics diverged.');
  const fmt = success(json(['fmt', 'project.yaml', '--check']), 'Formatting check');
  assert.deepEqual(
    { checked: fmt.checked, changed: fmt.changed, files: fmt.files },
    { checked: 1, changed: 0, files: [] },
  );
  assert.deepEqual(success(json(['asset', 'audit'])).untrackedFiles, []);
  assert.deepEqual(success(json(['platform', 'profiles'], { daemon: true })).profiles, []);
  const dryRun = success(json(['localization', 'sync', '--dry-run']));
  assert.equal(dryRun.changed, false);
  assert.deepEqual(dryRun.writes, []);
  const workflows = success(json(['comfyui', 'workflows']));
  assert.ok(workflows.workflows.some((item) => item.id === 'flux2-klein-text-to-image'));
  assert.ok(workflows.workflows.some((item) => item.id === 'flux2-klein-image-edit'));
  error(json(['test', 'run', 'not-found']), 6, 'native.test.spec', '/tests/not-found');

  const renamed = success(json(['entity', 'rename', 'rooms', 'start', 'renamed']), 'Native rename');
  assert.equal(renamed.id ?? renamed.toId ?? 'renamed', 'renamed');
  await assert.rejects(readFile(roomFile), { code: 'ENOENT' });
  const renamedFile = path.join(project, 'records/rooms/renamed.yaml');
  assert.match(await readFile(renamedFile, 'utf8'), /^id: renamed$/m);
  const referencedDelete = json(['entity', 'delete', 'rooms', 'renamed']);
  error(referencedDelete, 4, 'authoring.entity.delete', '/rooms/renamed');
  assert.equal((await stat(renamedFile)).isFile(), true, 'Rejected delete altered disk.');
  // An explicit author decision to remove the entrypoint reference makes
  // deletion legal; the native transaction must not silently do that for us.
  await writeFile(created.projectFilePath, originalManifest);
  success(json(['entity', 'delete', 'rooms', 'renamed']), 'Native delete');
  await assert.rejects(readFile(renamedFile), { code: 'ENOENT' });
  error(json(['validate'], { daemon: true }), 4, 'COMPILER_ENTRYPOINT_REQUIRED', '/entrypoint');

  await writeFile(created.projectFilePath, 'schemaVersion: [invalid\n');
  const invalid = json(['validate']);
  assert.equal(invalid.success, false, 'Malformed required Project owner was admitted.');
  assert.ok(
    invalid.diagnostics.some((item) => item.severity === 'error' && item.code && item.path),
  );
  await writeFile(created.projectFilePath, originalManifest);
  error(json(['validate']), 4, 'COMPILER_ENTRYPOINT_REQUIRED', '/entrypoint');
  console.log(
    `Native candidate public golden/semantic/filesystem contracts PASSED (${checked} JSON commands, human help).`,
  );
} finally {
  try {
    json(['daemon', 'stop'], { projectRoot: null, daemon: true });
  } catch {
    /* Retain first error. */
  }
  await rm(scratch, { recursive: true, force: true });
}
