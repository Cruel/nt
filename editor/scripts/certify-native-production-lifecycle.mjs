// Independent native command contracts. Production additionally certifies
// every emitted editor JS root, never a CLI scripting island.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { cp, mkdir, mkdtemp, readFile, readdir, rm, stat, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { createCertificationRoot } from './certification-temp-root.mjs';
import { verifyNativeProductionClosure } from './native-production-closure.mjs';
import {
  assertInstalledNativeCliBuild,
  assertProductionInputs,
  checkProductionJsonCommand,
  isolatedProductionEnvironment,
  readProductionSourceRevision,
  readPortableZipMembers,
} from './native-production-qualification.mjs';

const editorRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const repositoryRoot = path.resolve(editorRoot, '..');
// Generate an independent certification inventory rather than depending on
// an obsolete checked-in build artifact or importing renderer authority at runtime.
const schemaScratch = await mkdtemp(path.join(tmpdir(), 'noveltea-certify-schema-'));
let generatedContracts;
try {
  execFileSync(
    process.execPath,
    [path.join(editorRoot, 'scripts/generate-native-schema.mjs'), '--output', schemaScratch],
    { cwd: repositoryRoot, stdio: 'pipe' },
  );
  generatedContracts = JSON.parse(
    await readFile(path.join(schemaScratch, 'contracts.json'), 'utf8'),
  );
} finally {
  await rm(schemaScratch, { recursive: true, force: true });
}
const authoringCollectionKeys = [
  'assets',
  ...Object.keys(generatedContracts.entityRecordSources),
].sort();
assert.deepEqual(
  authoringCollectionKeys,
  [
    'animations',
    'archetypes',
    'assets',
    'characters',
    'compositions',
    'dialogues',
    'interactables',
    'interactions',
    'layouts',
    'maps',
    'materials',
    'motion-tracks',
    'rooms',
    'scenes',
    'scripts',
    'stages',
    'tests',
    'variables',
    'verbs',
  ],
  'Generated record family inventory changed.',
);
const candidateMode = process.argv[3] === '--candidate';
const executable = process.argv[2];
if (!executable || process.argv.length > (candidateMode ? 4 : 3))
  throw new Error(
    'Usage: node certify-native-production-lifecycle.mjs <installed-cli> [--candidate]',
  );
const cli = path.resolve(executable);
await assertProductionInputs(cli);
const sourceRevision = readProductionSourceRevision(repositoryRoot);
const cliSha256 = createHash('sha256')
  .update(await readFile(cli))
  .digest('hex');

const artifacts = candidateMode
  ? []
  : ['main', 'preload', 'authoring-worker', 'tools', 'renderer'].map((name) =>
      path.join(editorRoot, 'dist-electron', name),
    );
// No production eligibility can be inferred from a candidate-only run, or a
// build which omits a provenance artifact for a lazy/worker chunk.
for (const artifact of artifacts) {
  assert.ok(
    (
      await stat(path.join(artifact, 'native-production-provenance.json')).catch(() => null)
    )?.isFile(),
    `Missing current production module evidence: ${artifact}`,
  );
}
await assertInstalledNativeCliBuild(cli);
const violations = await verifyNativeProductionClosure(artifacts, {
  requireManifestRoots: artifacts,
});
assert.deepEqual(
  violations,
  [],
  `Native ${candidateMode ? 'candidate' : 'production'} provenance is incomplete:\n${violations.join('\n')}`,
);

const scratch = await createCertificationRoot('noveltea-522-production-');
const home = path.join(scratch, 'home');
const environment = isolatedProductionEnvironment(process.env, home);
const project = path.join(scratch, 'feature-lab');
const imported = path.join(scratch, 'reimported');
const stages = [];
const sha = (bytes) => `sha256:${createHash('sha256').update(bytes).digest('hex')}`;
const exactRevision = (revisions, relative) => {
  const revision = revisions[relative]?.revision;
  assert.match(revision, /^xxh3-128:[0-9a-f]{32}$/, `${relative} lacks an exact source revision.`);
  return revision;
};

function run(projectRoot, command, daemon = false) {
  const argv = [
    ...(daemon ? [] : ['--no-daemon']),
    '--json',
    ...(projectRoot ? ['--project', projectRoot] : []),
    ...command,
  ];
  const began = performance.now();
  const result = checkProductionJsonCommand(cli, argv, {
    env: environment,
    cwd: scratch,
    timeout: 300_000,
  });
  stages.push({
    command: command.join(' '),
    daemon,
    milliseconds: Math.round(performance.now() - began),
  });
  return result;
}

function expectSuccess(result, label) {
  assert.equal(result.success, true, `${label}: ${JSON.stringify(result.diagnostics)}`);
  return result;
}

function assertArchiveSources(members) {
  const manifest = JSON.parse(members.get('ntproject.json')?.toString('utf8') ?? 'null');
  assert.equal(manifest?.schema, 'noveltea.project.bundle');
  assert.equal(manifest.version, 1);
  assert.deepEqual(
    [...members.keys()].sort((a, b) => a.localeCompare(b)),
    ['ntproject.json', ...manifest.files.map((item) => item.path)].sort((a, b) =>
      a.localeCompare(b),
    ),
    'Portable Project members must equal the explicit source inventory.',
  );
  for (const item of manifest.files)
    assert.equal(sha(members.get(item.path)), item.sha256, `Portable source changed: ${item.path}`);
  assert.equal(
    [...members.keys()].some((name) => name.startsWith('.noveltea/') || name.startsWith('.git/')),
    false,
    'Local recovery, cache or VCS metadata leaked into editable transport.',
  );
}

try {
  await mkdir(path.join(home, 'runtime'), { recursive: true, mode: 0o700 });
  await cp(path.join(repositoryRoot, 'tests/projects/feature-lab'), project, { recursive: true });
  // A fresh cold admission must not borrow an existing Project cache from the
  // fixture checkout; the copied Project alone is writable.
  await rm(path.join(project, '.noveltea/cache'), { recursive: true, force: true });

  const cold = expectSuccess(run(project, ['validate']), 'cold Feature Lab validation');
  const cacheFile = path.join(project, '.noveltea/cache/authoring/native-clean-current.json');
  const cache = JSON.parse(await readFile(cacheFile, 'utf8'));
  assert.equal(cache.contract, 'noveltea.native-clean-validation.v1');
  assert.ok(cache.semanticKey && cache.semanticFingerprint);
  const initialManifestRevision = exactRevision(cache.sources, 'project.yaml');
  const initialYamlRevision = exactRevision(cache.sources, 'records/rooms/world-composition.yaml');
  const initialLuaRevision = exactRevision(cache.sources, 'scripts/feature-lab-bootstrap.lua');
  // Exercise standalone cache recovery before starting a long-lived daemon
  // that may retain the exclusive Project cache writer lease.
  expectSuccess(run(project, ['validate']), 'reused native clean validation');
  await writeFile(cacheFile, '{ corrupt disposable cache');
  expectSuccess(run(project, ['validate']), 'corrupt native clean-cache regeneration');
  assert.equal(JSON.parse(await readFile(cacheFile, 'utf8')).contract, cache.contract);

  // Incremental validation uses exact source evidence for both sparse YAML
  // records and directly tracked Lua without changing semantic gameplay.
  const yamlPath = path.join(project, 'records/rooms/world-composition.yaml');
  const yamlBefore = await readFile(yamlPath);
  await writeFile(yamlPath, `${yamlBefore.toString('utf8')}\n# qualification YAML source edit\n`);
  expectSuccess(run(project, ['validate']), 'changed Room YAML validation');
  const changedYamlCache = JSON.parse(await readFile(cacheFile, 'utf8'));
  assert.notEqual(
    exactRevision(changedYamlCache.sources, 'records/rooms/world-composition.yaml'),
    initialYamlRevision,
    'A changed Room record must invalidate its exact source revision.',
  );
  assert.equal(exactRevision(changedYamlCache.sources, 'project.yaml'), initialManifestRevision);
  assert.equal(
    exactRevision(changedYamlCache.sources, 'scripts/feature-lab-bootstrap.lua'),
    initialLuaRevision,
  );
  await writeFile(yamlPath, yamlBefore);

  const luaPath = path.join(project, 'scripts/feature-lab-bootstrap.lua');
  const luaBefore = await readFile(luaPath);
  await writeFile(luaPath, `${luaBefore.toString('utf8')}\n-- qualification Lua source edit\n`);
  expectSuccess(run(project, ['validate']), 'changed Lua source validation');
  const changedLuaCache = JSON.parse(await readFile(cacheFile, 'utf8'));
  assert.notEqual(
    exactRevision(changedLuaCache.sources, 'scripts/feature-lab-bootstrap.lua'),
    initialLuaRevision,
    'A changed Lua script must invalidate its exact source revision.',
  );
  assert.equal(
    exactRevision(changedLuaCache.sources, 'records/rooms/world-composition.yaml'),
    initialYamlRevision,
    'Restored Room bytes must recover the original exact source revision.',
  );
  await writeFile(luaPath, luaBefore);
  expectSuccess(run(project, ['validate']), 'restored tracked source validation');
  const restoredCache = JSON.parse(await readFile(cacheFile, 'utf8'));
  for (const [relative, expected] of [
    ['project.yaml', initialManifestRevision],
    ['records/rooms/world-composition.yaml', initialYamlRevision],
    ['scripts/feature-lab-bootstrap.lua', initialLuaRevision],
  ])
    assert.equal(
      exactRevision(restoredCache.sources, relative),
      expected,
      `Restoring ${relative} must recover its original source revision.`,
    );

  const warm = expectSuccess(
    run(project, ['validate'], true),
    'warm independent daemon validation',
  );
  assert.deepEqual(
    warm.diagnostics,
    cold.diagnostics,
    'Local and daemon Project diagnostics differ.',
  );

  const included = [];
  const missing = [];
  for (const collection of authoringCollectionKeys) {
    const ownerDir = path.join(project, 'records', collection);
    const entries = await readdir(ownerDir, { withFileTypes: true }).catch((error) => {
      if (error.code === 'ENOENT') return [];
      throw error;
    });
    const sample = entries.find((entry) =>
      collection === 'layouts'
        ? entry.isDirectory()
        : entry.isFile() && entry.name.endsWith('.yaml'),
    );
    if (!sample) {
      missing.push(collection);
      continue;
    }
    const id = collection === 'layouts' ? sample.name : sample.name.slice(0, -'.yaml'.length);
    const inspected = expectSuccess(
      run(project, ['entity', 'inspect', collection, id]),
      `Feature Lab ${collection}/${id} inspect`,
    );
    assert.equal(inspected.record?.id, id, `Wrong public ${collection} record.`);
    included.push(collection);
  }
  assert.ok(included.length >= 14, 'Feature Lab record-family inventory unexpectedly shrank.');
  // Feature Lab intentionally lacks some source families (currently Maps).
  // Certify their real public create/inspect/source-read path in an independent
  // disposable Project instead of reporting an incomplete family inventory as
  // if the CLI had passed every family.
  if (missing.length > 0) {
    const supplemental = path.join(scratch, 'supplemental-record-families');
    expectSuccess(
      run(null, ['project', 'create', supplemental, '--name', 'Supplemental Families']),
      'supplemental Project creation',
    );
    for (const collection of missing) {
      const id = `certification-${collection}`;
      expectSuccess(
        run(supplemental, ['entity', 'create', collection, id]),
        `supplemental ${collection} create`,
      );
      const inspected = expectSuccess(
        run(supplemental, ['entity', 'inspect', collection, id]),
        `supplemental ${collection} inspect`,
      );
      assert.equal(inspected.record?.id, id);
      included.push(collection);
    }
  }
  assert.deepEqual(
    included.sort(),
    authoringCollectionKeys,
    'Native production CLI did not exercise every generated record family.',
  );

  const archive = path.join(scratch, 'feature-lab.ntproject');
  expectSuccess(
    run(project, ['project', 'export', '--output', archive]),
    'editable Project export',
  );
  assertArchiveSources(readPortableZipMembers(await readFile(archive)));
  expectSuccess(run(null, ['project', 'import', archive, imported]), 'editable Project import');
  expectSuccess(run(imported, ['validate']), 'imported Project reopen and validation');
  const originalManifest = await readFile(path.join(project, 'project.yaml'));
  assert.deepEqual(await readFile(path.join(imported, 'project.yaml')), originalManifest);

  const packagePath = path.join(scratch, 'feature-lab.ntpkg');
  const publication = expectSuccess(
    run(project, ['package', 'export', '--allow-localization-warnings', '--output', packagePath]),
    'Feature Lab Runtime Package export',
  );
  assert.ok(publication.native?.manifest && publication.native?.checksums);
  const compiled = JSON.parse(
    readPortableZipMembers(await readFile(packagePath))
      .get('game')
      ?.toString('utf8') ?? 'null',
  );
  assert.equal(compiled?.project?.name, 'Feature Lab', 'Runtime Package gameplay readback failed.');

  // These are real authored native runtime and UI Test runner invocations,
  // not schema-only Test-record validation.
  expectSuccess(
    run(project, ['test', 'run', 'script-and-data-flow']),
    'Feature Lab authored runtime Test playback',
  );
  expectSuccess(
    run(project, ['test', 'run', 'layout-counter-ui']),
    'Feature Lab authored UI Test playback',
  );

  // A malformed required source must never use a validated warm cache. Its
  // repaired exact bytes should recover without adopting the invalid data.
  await writeFile(path.join(project, 'project.yaml'), 'schemaVersion: [invalid\n');
  const rejected = run(project, ['validate']);
  assert.equal(rejected.success, false, 'Malformed required manifest unexpectedly admitted.');
  assert.ok(
    rejected.diagnostics.some((diagnostic) => diagnostic.code && diagnostic.path),
    'Malformed Project had no structured source diagnostics.',
  );
  await writeFile(path.join(project, 'project.yaml'), originalManifest);
  expectSuccess(run(project, ['validate']), 'recovered Project after invalid required source');

  console.log(
    JSON.stringify({
      contract: candidateMode
        ? 'noveltea.native-candidate-contracts'
        : 'noveltea.native-production-smoke',
      version: 1,
      status: 'passed-smoke-not-complete-qualification',
      sourceRevision,
      cliSha256,
      host: { platform: process.platform, arch: process.arch, node: process.version },
      recordFamiliesCovered: included,
      recordFamiliesMissingFromFixture: missing,
      stages,
    }),
  );
} finally {
  // Daemon control is a real production command, scoped to the disposable
  // HOME and runtime root. Never stop the user's ordinary resident daemon.
  try {
    run(null, ['daemon', 'stop'], true);
  } catch {
    // Preserve the primary qualification error.
  }
  await rm(scratch, { recursive: true, force: true });
}
