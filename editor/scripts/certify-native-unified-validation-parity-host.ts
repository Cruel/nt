import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { cp, mkdir, readFile, readdir, stat, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';
import { NativeAuthoringSessionBridge } from '../src/main/services/native-authoring-session-bridge';
import { NativeAuthoringWorkingProject } from '../src/main/services/native-authoring-working-project';
import { NativeEditorSessionController } from '../src/main/services/native-editor-session-controller';
import type { NativeProjectValidationResponse, ToolDiagnostic } from '../src/shared/editor-tooling';
import type { JsonPatchOperation } from '../src/renderer/project/json-patch';
import {
  fontTranslation,
  fontTranslationPath,
  missingGlyph,
  prepareUnifiedValidationFixture,
} from './unified-validation-fixture';

const [scratch, repository, cli, addon] = process.argv.slice(2);
const native = createRequire(addon)(addon);
type Diagnostic = ToolDiagnostic & { sourceUrl?: string };
type CliResult = {
  success: boolean;
  exitCode: number;
  diagnostics: Diagnostic[];
  validationWork: Record<string, number>;
};
const ledger = '.noveltea/cache/authoring/native-clean-current.json';

function runCli(root: string, local: boolean): CliResult {
  const run = spawnSync(
    cli,
    ['--json', ...(local ? ['--no-daemon'] : []), '--project', root, 'validate'],
    { encoding: 'utf8', timeout: 90_000, maxBuffer: 8 * 1024 * 1024 },
  );
  assert.ifError(run.error);
  assert.equal(run.stderr, '');
  const result = JSON.parse(run.stdout) as CliResult;
  assert.equal(run.status, result.exitCode, run.stdout);
  assert.ok([0, 3, 4, 6].includes(result.exitCode), run.stdout);
  assert.ok(result.validationWork, 'CLI validation profiling must be enabled');
  return result;
}

function daemonPublications(): number {
  const run = spawnSync(cli, ['--json', 'daemon', 'status'], {
    encoding: 'utf8',
    timeout: 20_000,
  });
  assert.ifError(run.error);
  assert.equal(run.status, 0, run.stdout + run.stderr);
  return JSON.parse(run.stdout).daemon.engineeringCounters?.idleValidationPublications ?? 0;
}

async function seedSavedOwner(root: string) {
  const previous = daemonPublications();
  runCli(root, false);
  // The saved owner may legitimately publish Stage 1 evidence and then the
  // complete ledger during quiet-window maintenance. Fence the immutable
  // byte baseline AFTER that publication, not after the foreground request.
  const deadline = Date.now() + 120_000;
  while (Date.now() < deadline) {
    await delay(1000);
    if (
      daemonPublications() > previous &&
      (await stat(path.join(root, ledger)).then(
        () => true,
        () => false,
      ))
    )
      return;
  }
  throw new Error('Saved daemon did not settle its initial validation publication: ' + root);
}

function sourcePath(d: Diagnostic) {
  const normalize = (value: string) => {
    const relative = value.replace(/^project:\//u, '').replaceAll('\\', '/');
    assert.ok(!path.posix.isAbsolute(relative) && !relative.split('/').includes('..'), value);
    return relative;
  };
  if (d.sourcePath && d.sourceUrl) assert.equal(normalize(d.sourcePath), normalize(d.sourceUrl));
  return d.sourcePath || d.sourceUrl ? normalize((d.sourcePath || d.sourceUrl)!) : '';
}

function canonical(d: Diagnostic) {
  return {
    code: d.code,
    severity: d.severity,
    path: d.path,
    source: sourcePath(d),
    line: d.line ?? null,
    column: d.column ?? null,
  };
}
type Canonical = ReturnType<typeof canonical>;
const sorted = (findings: Canonical[]) => findings.map((d) => JSON.stringify(d)).sort();

// The editor is the authority for whether a finding has a physical location;
// the CLI fills in 1:1 on otherwise locationless diagnostics. Do not normalize
// real editor coordinates away, even when they actually are 1:1.
function cliProjection(editor: Diagnostic[]) {
  return editor.flatMap((d) => {
    const finding = canonical(d);
    if (d.code === 'authoring.interaction.selector-conditional') return [];
    if (
      d.code === 'source.project' &&
      finding.source === 'project.yaml' &&
      d.message.startsWith('Invalid Project manifest YAML:')
    )
      return [{ ...finding, code: 'WORKSPACE_MANIFEST_INVALID', path: '/project.yaml' }];
    if (d.code === 'source.yaml' && finding.source.startsWith('records/'))
      return [{ ...finding, code: 'WORKSPACE_SOURCE_READ', path: '/' + finding.source }];
    if (d.code === 'source.portable') return [{ ...finding, code: 'WORKSPACE_SOURCE_READ' }];
    if (d.code === 'hotspot.authoring.target.none')
      return [finding, { ...finding, code: 'AUTHORING_HOTSPOT_AUTHORING_TARGET_NONE' }];
    return [finding];
  });
}

function compare(editor: Diagnostic[], cliFindings: Diagnostic[], label: string) {
  const expected = cliProjection(editor);
  const remaining = [...expected];
  for (const d of cliFindings) {
    const actual = canonical(d);
    const exact = remaining.findIndex((e) => JSON.stringify(e) === JSON.stringify(actual));
    const fallback =
      exact < 0 &&
      remaining.findIndex(
        (e) =>
          e.code === actual.code &&
          e.severity === actual.severity &&
          e.path === actual.path &&
          (e.source === actual.source || (!e.source && actual.source === 'project.yaml')) &&
          e.line === null &&
          e.column === null &&
          actual.line === 1 &&
          actual.column === 1,
      );
    const index = exact >= 0 ? exact : fallback;
    assert.ok(
      typeof index === 'number' && index >= 0,
      label +
        ': unexpected CLI finding ' +
        JSON.stringify(actual) +
        '\nexpected ' +
        JSON.stringify(remaining),
    );
    remaining.splice(index, 1);
  }
  assert.deepEqual(remaining, [], label + ': missing CLI findings');
}

async function hashes(root: string) {
  const result: Record<string, string> = {};
  async function walk(relative: string) {
    const absolute = path.join(root, relative);
    const info = await stat(absolute).catch((error: NodeJS.ErrnoException) => {
      if (error.code !== 'ENOENT') throw error;
      return null;
    });
    if (!info) return;
    if (info.isFile()) {
      result[relative] = createHash('sha256')
        .update(await readFile(absolute))
        .digest('hex');
      return;
    }
    for (const child of (await readdir(absolute)).sort()) {
      if (!relative && child === '.noveltea') continue;
      await walk(path.join(relative, child));
    }
  }
  await walk('');
  await walk('.noveltea/build');
  await walk(ledger);
  return result;
}

async function fixture(name: string, source: string) {
  const root = path.join(scratch, name, 'editor');
  const oracle = path.join(scratch, name, 'oracle');
  for (const destination of [root, oracle]) {
    await mkdir(destination, { recursive: true });
    await cp(source, destination, {
      recursive: true,
      filter: (file) => !path.relative(source, file).split(path.sep).includes('.noveltea'),
    });
    if (name === 'spatial') await prepareUnifiedValidationFixture(destination);
  }
  // Start each witness with its own daemon lifetime so the idle publication
  // count cannot be advanced by an unrelated previously certified Project.
  const stop = spawnSync(cli, ['--json', 'daemon', 'stop'], { encoding: 'utf8', timeout: 20_000 });
  assert.equal(stop.status, 0, stop.stderr);
  // Seed the saved ledger under a resident CLI owner, not under the editor.
  await seedSavedOwner(root);
  let baseline = await hashes(root);
  const sessionId = name;
  const authority = {
    isCurrent: (id: string) => id === sessionId,
    requireActiveProjectRoot: (id: string) => {
      assert.equal(id, sessionId);
      return root;
    },
  };
  const bridge = new NativeAuthoringSessionBridge(authority, {
    addonPath: addon,
    workerScript: path.join(
      repository,
      'editor/dist-electron/authoring-worker/native-authoring-worker.cjs',
    ),
    pollIntervalMs: 80,
  });
  const working = new NativeAuthoringWorkingProject(bridge);
  const controller = new NativeEditorSessionController(authority, bridge, working);
  const opened = await controller.admitFromNative(sessionId);
  let revision = opened.revision;
  const currentRevision = () => {
    const value = working.workingRevision();
    assert.notEqual(value, undefined);
    return value!;
  };
  let projection = 0;
  async function check(label: string, code?: string, absent?: string) {
    const events: NativeProjectValidationResponse[] = [];
    const validate = (explicit: boolean) =>
      controller.validate(sessionId, revision, explicit, ++projection, (event) =>
        events.push(event),
      );
    const automatic = await validate(false);
    assert.ok(
      ['complete', 'skipped-stage1'].includes(automatic.validationStatus),
      JSON.stringify(automatic),
    );
    assert.deepEqual(events.at(-1), automatic);
    if (automatic.semanticValid) assert.equal(events[0]?.validationStatus, 'pending');
    const explicit = await validate(true);
    assert.equal(explicit.validationStatus, automatic.validationStatus);
    assert.deepEqual(
      sorted(explicit.diagnostics.map(canonical)),
      sorted(automatic.diagnostics.map(canonical)),
    );
    if (code)
      assert.ok(
        automatic.diagnostics.some((d) => d.code === code),
        label + ': ' + JSON.stringify(automatic),
      );
    if (absent)
      assert.ok(!automatic.diagnostics.some((d) => d.code === absent), label + ': stale ' + absent);
    const saved = runCli(oracle, true);
    const resident = runCli(oracle, false);
    if (label === 'Feature Lab baseline') {
      // Both compatibility projections must actually be exercised, not
      // merely available in the oracle's comparison helper.
      assert.ok(automatic.diagnostics.some((d) => d.code === 'hotspot.authoring.target.none'));
      assert.ok(
        automatic.diagnostics.some((d) => d.code === 'authoring.interaction.selector-conditional'),
      );
      assert.ok(
        saved.diagnostics.some((d) => d.code === 'AUTHORING_HOTSPOT_AUTHORING_TARGET_NONE'),
      );
      assert.ok(
        !saved.diagnostics.some((d) => d.code === 'authoring.interaction.selector-conditional'),
      );
    }
    compare(automatic.diagnostics, saved.diagnostics, label + ' direct');
    compare(automatic.diagnostics, resident.diagnostics, label + ' daemon');
    const warm = runCli(oracle, false);
    compare(automatic.diagnostics, warm.diagnostics, label + ' daemon warm');
    if (automatic.semanticValid) {
      for (const key of ['fontCoverageRuns', 'shaderCompileRuns', 'dropMaskInspections'])
        assert.equal(warm.validationWork[key], 0, label + ': warm ' + key);
      // Invalid notices deliberately do not certify a reusable success.
      assert.equal(
        warm.validationWork.noticeValidationRuns,
        automatic.diagnostics.some((d) => d.code === 'authoring.distribution-notice.invalid')
          ? 1
          : 0,
        label + ': warm notice validation',
      );
    }
    assert.deepEqual(
      await hashes(root),
      baseline,
      label + ': working validation mutated saved bytes',
    );
    console.log(
      label +
        ': automatic / explicit / saved CLI parity; warm counters ' +
        JSON.stringify(
          Object.fromEntries(
            [
              'spatialCompilerReuses',
              'fontCoverageRuns',
              'shaderCompileRuns',
              'portableSourceReuses',
              'noticeValidationRuns',
              'dropMaskInspections',
            ].map((key) => [key, warm.validationWork[key]]),
          ),
        ),
    );
    return automatic;
  }
  async function edit(
    patches: JsonPatchOperation[],
    owner: string,
    rejectedOracle?: { relative: string; bytes: string },
  ) {
    const changed = await controller.applyRevisionedPatches(sessionId, revision, patches);
    assert.equal(changed.accepted, true, JSON.stringify(changed));
    revision = currentRevision();
    // The editor must accept semantic-invalid working mutations, but native
    // Save deliberately refuses them. Author the equivalent rejected oracle
    // directly rather than saving or copying the editor's working projection.
    if (rejectedOracle) {
      await writeFile(path.join(oracle, rejectedOracle.relative), rejectedOracle.bytes);
      return;
    }
    // Independent admission and actual Save of the same edit, not a copy
    // of the working projection's serialized bytes.
    const handle = native.open(oracle);
    try {
      const original = JSON.parse(native.snapshot(handle));
      const result = JSON.parse(
        native.patch(
          handle,
          original.workingRevision,
          JSON.stringify(patches.map(({ op, ...patch }) => ({ operation: op, ...patch }))),
        ),
      );
      assert.equal(result.accepted, true, JSON.stringify(result));
      const saved = JSON.parse(
        native.saveOwners(handle, result.workingRevision, JSON.stringify([owner]), false, 'keep'),
      );
      assert.equal(saved.accepted, true, JSON.stringify(saved));
    } finally {
      native.close(handle);
    }
  }
  async function text(relative: string, bytes: string) {
    const disk = await readFile(path.join(root, relative));
    const changed = await controller.stageText(
      sessionId,
      revision,
      relative,
      bridge.sourceRevision(disk),
      bytes,
    );
    assert.equal(changed.accepted, true, JSON.stringify(changed));
    revision = currentRevision();
    await writeFile(path.join(oracle, relative), bytes);
  }
  async function refreshSavedBaseline(relative: string) {
    // Only the elected daemon may refresh the saved ledger after a real Save
    // or external disk edit. All other authored/build bytes must stay put.
    const expected = native.sourceRevision(await readFile(path.join(root, relative)));
    runCli(root, false);
    const deadline = Date.now() + 120_000;
    while (Date.now() < deadline) {
      const saved = JSON.parse(await readFile(path.join(root, ledger), 'utf8'));
      if (saved.sources?.[relative]?.revision === expected && saved.stages) {
        const next = await hashes(root);
        const allowed = { ...baseline, [relative]: next[relative], [ledger]: next[ledger] };
        assert.deepEqual(next, allowed, 'Save or disk reconciliation modified unrelated bytes');
        baseline = next;
        return;
      }
      await delay(500);
    }
    throw new Error('Saved owner did not publish the changed source: ' + relative);
  }
  async function saveRoom(room: string) {
    const saved = await controller.saveUnit(sessionId, revision, 'record:rooms:' + room, {
      comments: 'keep',
    });
    assert.equal(saved.accepted, true, JSON.stringify(saved));
    revision = currentRevision();
    const relative = 'records/rooms/' + room + '.yaml';
    assert.deepEqual(
      await readFile(path.join(root, relative)),
      await readFile(path.join(oracle, relative)),
    );
    await refreshSavedBaseline(relative);
    await check('Save continuity');
  }
  async function conflictRoom(room: string) {
    const relative = 'records/rooms/' + room + '.yaml';
    const physical = path.join(root, relative);
    await edit(
      [{ op: 'replace', path: '/rooms/' + room + '/label', value: 'Local conflicting label' }],
      'rooms/' + room,
    );
    const external = (await readFile(physical, 'utf8')).replace(
      /^label:.*$/m,
      'label: External conflicting label',
    );
    await writeFile(physical, external);
    const reconciled = await controller.reconcile(sessionId, revision, 'rooms/' + room);
    assert.equal(reconciled.accepted, true, JSON.stringify(reconciled));
    revision = currentRevision();
    assert.ok(working.dirtyCheckpoint().conflicts['rooms/' + room]?.includes('/label'));
    const rejected = await controller.saveUnit(sessionId, revision, 'record:rooms:' + room, {});
    assert.equal(rejected.accepted, false, 'Conflicting Save unexpectedly succeeded');
    await refreshSavedBaseline(relative);
    await check('Retained working conflict');
    const resolved = await controller.useDiskUnit(sessionId, revision, 'record:rooms:' + room);
    assert.equal(resolved.accepted, true, JSON.stringify(resolved));
    revision = currentRevision();
    await writeFile(path.join(oracle, relative), external);
    await check('External conflict resolved');
  }
  return {
    root,
    oracle,
    check,
    edit,
    text,
    saveRoom,
    conflictRoom,
    close: () => controller.disposeAndWait(),
  };
}

async function certifyMalformedCompatibility() {
  const source = path.join(repository, 'tests/projects/spatial-reference-a');
  for (const [relative, owner, canonicalCode, cliCode] of [
    ['records/rooms/hall.yaml', 'rooms/hall', 'source.yaml', 'WORKSPACE_SOURCE_READ'],
    ['project.yaml', 'project', 'source.project', 'WORKSPACE_MANIFEST_INVALID'],
  ]) {
    const root = path.join(scratch, canonicalCode, 'editor');
    const oracle = path.join(scratch, canonicalCode, 'oracle');
    for (const destination of [root, oracle])
      await cp(source, destination, {
        recursive: true,
        filter: (file) => !path.relative(source, file).split(path.sep).includes('.noveltea'),
      });
    const handle = native.open(root);
    try {
      for (const destination of [root, oracle])
        await writeFile(path.join(destination, relative), 'key: [\n');
      // An already admitted editor retains the canonical native finding
      // even though a new Candidate cannot admit malformed manifest YAML.
      const rejected = JSON.parse(native.reconcile(handle, owner));
      assert.equal(rejected.accepted, false);
      const revision = JSON.parse(native.snapshot(handle)).workingRevision;
      const validation = JSON.parse(native.validateWorking(handle, revision));
      assert.equal(validation.semanticValid, false);
      assert.ok(validation.diagnostics.some((d: Diagnostic) => d.code === canonicalCode));
      for (const local of [true, false]) {
        const result = runCli(oracle, local);
        assert.ok(result.diagnostics.some((d) => d.code === cliCode));
        compare(validation.diagnostics, result.diagnostics, canonicalCode + ' compatibility');
      }
      console.log(canonicalCode + ': canonical editor / public CLI compatibility');
    } finally {
      native.close(handle);
    }
  }
}

async function main() {
  const only = process.env.NOVELTEA_PARITY_FIXTURE;
  assert.ok(!only || ['spatial', 'lab'].includes(only), 'Unknown parity fixture');
  if (!only || only === 'spatial') {
    const spatial = await fixture(
      'spatial',
      path.join(repository, 'tests/projects/spatial-reference-a'),
    );
    try {
      await spatial.check('Spatial baseline');
      await spatial.edit(
        [{ op: 'replace', path: '/rooms/hall/label', value: 'Parity label' }],
        'rooms/hall',
      );
      await spatial.check('Spatial Room label');
      await spatial.saveRoom('hall');
      await spatial.conflictRoom('hall');
      await spatial.edit(
        [
          {
            op: 'add',
            path: '/stages/layered/data/nodes/2',
            value: {
              id: 'bad-text',
              text: {
                content: {
                  markup: 'active-text',
                  source: { kind: 'inline', text: '[f=sys]Sample[/f]' },
                },
                bounds: { x: 0, y: 0, width: 400, height: 100 },
              },
            },
          },
        ],
        'stages/layered',
      );
      await spatial.check('Spatial ActiveText invalid', 'rich_text.invalid_tag');
      await spatial.edit(
        [{ op: 'remove', path: '/stages/layered/data/nodes/2' }],
        'stages/layered',
      );
      await spatial.check('Spatial ActiveText repaired', undefined, 'rich_text.invalid_tag');
      // Undo/Redo use the same revisioned native mutation boundary as the
      // renderer's forward and inverse history patches.
      const dropPointer = '/stages/layered/data/nodes/2';
      const badMask: JsonPatchOperation = {
        op: 'add',
        path: dropPointer,
        value: {
          id: 'drop',
          dropSurface: {
            kind: 'canvas-region',
            bounds: { x: 0, y: 0, width: 100, height: 100 },
            mask: { $ref: { collection: 'assets', id: 'black' } },
          },
        },
      };
      await spatial.edit([badMask], 'stages/layered');
      await spatial.check('Physical mask invalid', 'spatial.drop_mask_invalid');
      await spatial.edit([{ op: 'remove', path: dropPointer }], 'stages/layered');
      await spatial.check('Physical mask undo', undefined, 'spatial.drop_mask_invalid');
      await spatial.edit([badMask], 'stages/layered');
      await spatial.check('Physical mask redo', 'spatial.drop_mask_invalid');
      await spatial.edit(
        [
          {
            op: 'replace',
            path: dropPointer + '/dropSurface/mask',
            value: { $ref: { collection: 'assets', id: 'white' } },
          },
        ],
        'stages/layered',
      );
      await spatial.check('Physical mask repaired', undefined, 'spatial.drop_mask_invalid');
      await spatial.edit(
        [
          {
            op: 'replace',
            path: '/settings/distributionNotices',
            value: [{ path: 'notices/missing.txt' }],
          },
        ],
        'project',
      );
      await spatial.check('Missing portable notice', 'authoring.distribution-notice.invalid');
      await spatial.edit(
        [{ op: 'replace', path: '/settings/distributionNotices', value: [] }],
        'project',
      );
      await spatial.check('Notice repaired', undefined, 'authoring.distribution-notice.invalid');
      await spatial.edit(
        [{ op: 'replace', path: fontTranslationPath, value: missingGlyph }],
        'i18n/locales/fr.yaml',
      );
      await spatial.check('Single-locale font coverage', 'localization.font_coverage');
      await spatial.edit(
        [{ op: 'replace', path: fontTranslationPath, value: fontTranslation }],
        'i18n/locales/fr.yaml',
      );
      await spatial.check('Font coverage repaired', undefined, 'localization.font_coverage');
      const relative = 'shaders/tint.fs.sc';
      const original = await readFile(path.join(spatial.root, relative), 'utf8');
      const missing = original.replace(
        '#include "noveltea_shader.sc"',
        '#include "missing-working-include.sc"',
      );
      assert.notEqual(missing, original);
      await spatial.text(relative, missing);
      await spatial.check('Shader missing include', 'native.shader.missing_source');
      await spatial.text(relative, original);
      await spatial.check('Shader repaired', undefined, 'native.shader.missing_source');
    } finally {
      await spatial.close();
    }
    await certifyMalformedCompatibility();
  }
  if (!only || only === 'lab') {
    const lab = await fixture('lab', path.join(repository, 'tests/projects/feature-lab'));
    try {
      await lab.check('Feature Lab baseline');
      await lab.edit(
        [{ op: 'replace', path: '/rooms/active-text/label', value: 'Parity label' }],
        'rooms/active-text',
      );
      await lab.check('Room label');
      const roomSource = 'records/rooms/active-text.yaml';
      const validRoom = await readFile(path.join(lab.oracle, roomSource), 'utf8');
      const invalidRoom = validRoom.replace(
        'image: pilot-room-backdrop',
        'image: missing-validation-image',
      );
      assert.notEqual(validRoom, invalidRoom);
      const imagePointer = '/rooms/active-text/data/stages/0/inline/nodes/2/visual/image';
      await lab.edit(
        [{ op: 'replace', path: imagePointer, value: 'missing-validation-image' }],
        'rooms/active-text',
        { relative: roomSource, bytes: invalidRoom },
      );
      const rejected = await lab.check('Unsaved Stage 1 reference failure');
      assert.equal(rejected.validationStatus, 'skipped-stage1');
      const issue = rejected.diagnostics.find(
        (d) => d.severity === 'error' && d.path.startsWith(imagePointer),
      );
      assert.ok(issue, JSON.stringify(rejected.diagnostics));
      assert.equal(sourcePath(issue), roomSource);
      assert.ok(issue.line && issue.column, JSON.stringify(issue));
      await lab.edit(
        [{ op: 'replace', path: imagePointer, value: 'pilot-room-backdrop' }],
        'rooms/active-text',
        { relative: roomSource, bytes: validRoom },
      );
      assert.equal((await lab.check('Stage 1 reference repaired')).validationStatus, 'complete');
      const pointer = '/dialogues/active-text/data/blocks/0/segments/0/text/source/text';
      await lab.edit(
        [{ op: 'replace', path: pointer, value: '[f=sys]Invalid[/f]' }],
        'dialogues/active-text',
      );
      await lab.check('ActiveText invalid', 'rich_text.invalid_tag');
      await lab.edit(
        [{ op: 'replace', path: pointer, value: '[b]Repaired[/b]' }],
        'dialogues/active-text',
      );
      await lab.check('ActiveText repaired', undefined, 'rich_text.invalid_tag');
    } finally {
      await lab.close();
    }
  }
}
void main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
