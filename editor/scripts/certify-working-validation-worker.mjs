import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { once } from 'node:events';
import { cp, mkdir, mkdtemp, readFile, readdir, rm, stat, writeFile } from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import path from 'node:path';
import {
  fontMessageId,
  fontTranslation,
  fontTranslationPath,
  missingGlyph,
  prepareUnifiedValidationFixture,
} from './unified-validation-fixture.ts';
import {
  WORKING_VALIDATION_MAX_REQUEST_BYTES,
  WORKING_VALIDATION_MAX_RESPONSE_BYTES,
  WORKING_VALIDATION_REQUEST_CONTINUATION,
  workingValidationAckSchema,
  workingValidationProjectionSchema,
  workingValidationRequest,
  workingValidationRequestSchema,
} from '../src/shared/working-validation-worker-contract.ts';

const [cli, addonPath, fixture, spatialFixture] = process.argv
  .slice(2)
  .map((value) => path.resolve(value));
assert.ok(cli && addonPath && fixture, 'Expected CLI, addon, and Project fixture paths.');
const require = createRequire(import.meta.url);
const native = require(addonPath);
const args = ['__editor-native', 'working-validation-worker'];
const frame = (request) => {
  const body = Buffer.from(JSON.stringify(workingValidationRequestSchema.parse(request)));
  return frames(body);
};

function frames(body, chunkSize = WORKING_VALIDATION_MAX_REQUEST_BYTES) {
  const chunks = [];
  for (let offset = 0; offset < body.length;) {
    const size = Math.min(chunkSize, body.length - offset);
    const header = Buffer.alloc(4);
    offset += size;
    header.writeUInt32BE(
      size + (offset < body.length ? WORKING_VALIDATION_REQUEST_CONTINUATION : 0),
    );
    chunks.push(header, body.subarray(offset - size, offset));
  }
  return Buffer.concat(chunks);
}

async function* responses(stdout) {
  let buffered = Buffer.alloc(0);
  for await (const chunk of stdout) {
    buffered = Buffer.concat([buffered, chunk]);
    while (buffered.length >= 4) {
      const size = buffered.readUInt32BE();
      assert.ok(
        size > 0 && size <= WORKING_VALIDATION_MAX_RESPONSE_BYTES,
        'Invalid response frame',
      );
      if (buffered.length < size + 4) break;
      yield workingValidationAckSchema.parse(JSON.parse(buffered.subarray(4, size + 4).toString()));
      buffered = buffered.subarray(size + 4);
    }
  }
  assert.equal(buffered.length, 0, 'Partial response frame');
}

const temp = await mkdtemp(path.join(tmpdir(), 'nt-working-validation-'));
const root = path.join(temp, 'project');
await cp(fixture, root, { recursive: true });
const staleStage = path.join(root, '.noveltea/cache/editor-working-shaders/staging/999999-0');
await mkdir(staleStage, { recursive: true });
await writeFile(path.join(staleStage, 'abandoned.sc'), 'abandoned');
let handle;
let child;
try {
  handle = native.open(root);
  const snapshot = () => JSON.parse(native.snapshot(handle));
  const projection = () =>
    workingValidationProjectionSchema.parse(
      JSON.parse(native.workingValidationProjection(handle, snapshot().workingRevision)),
    );
  const patch = (patches) => {
    const result = JSON.parse(
      native.patch(handle, snapshot().workingRevision, JSON.stringify(patches)),
    );
    assert.equal(result.accepted, true, JSON.stringify(result));
  };
  // A native validation fork must not own the command lane, or adopt evidence
  // after an intervening edit. On a platform without independent watcher proof
  // the native API deliberately uses the serialized exact-validation fallback.
  const roomBefore = await readFile(path.join(root, 'records/rooms/unrelated.yaml'), 'utf8');
  const firstDetached = native.validateWorkingDetached(handle, snapshot().workingRevision);
  if (typeof firstDetached?.then === 'function') {
    const obsolete = assert.rejects(firstDetached, {
      code: 'editor.native-validation.source-conflict',
    });
    patch([{ operation: 'replace', path: '/rooms/unrelated/label', value: 'Concurrent edit' }]);
    await obsolete;
    const edited = JSON.parse(
      await native.validateWorkingDetached(handle, snapshot().workingRevision),
    );
    const serial = JSON.parse(native.validateWorking(handle, snapshot().workingRevision));
    assert.equal(edited.semanticValid, serial.semanticValid);
    assert.deepEqual(edited.diagnostics, serial.diagnostics);
    assert.equal(
      await readFile(path.join(root, 'records/rooms/unrelated.yaml'), 'utf8'),
      roomBefore,
    );
    native.close(handle);
    handle = native.open(root);
  }
  const detached = JSON.parse(
    await native.validateWorkingDetached(handle, snapshot().workingRevision),
  );
  const serial = JSON.parse(native.validateWorking(handle, snapshot().workingRevision));
  assert.equal(detached.semanticValid, serial.semanticValid);
  assert.deepEqual(detached.diagnostics, serial.diagnostics);
  child = spawn(cli, args, { stdio: ['pipe', 'pipe', 'pipe'] });
  const exited = once(child, 'exit');
  const reply = responses(child.stdout);
  let stderr = '';
  child.stderr.on('data', (chunk) => (stderr += chunk));
  const send = async (request, split = false) => {
    // Exercise the actual worker's continuation parser as well as arbitrary
    // pipe fragmentation. A UTF-8 character may straddle frame boundaries.
    const bytes = split
      ? frames(Buffer.from(JSON.stringify(workingValidationRequestSchema.parse(request))), 127)
      : frame(request);
    if (split) {
      child.stdin.write(bytes.subarray(0, 2));
      await new Promise((resolve) => setImmediate(resolve));
      child.stdin.write(bytes.subarray(2, 11));
      await new Promise((resolve) => setImmediate(resolve));
      child.stdin.write(bytes.subarray(11));
    } else child.stdin.write(bytes);
    const { value, done } = await reply.next();
    assert.equal(done, false, stderr);
    return value;
  };
  assert.equal(
    (
      await send(
        { protocolVersion: 1, type: 'init', projectRoot: root, sessionId: 'witness' },
        true,
      )
    ).status,
    'ok',
  );
  await assert.rejects(stat(staleStage), { code: 'ENOENT' });
  const initial = projection();
  assert.equal(initial.semanticValid, true);
  const cold = await send(workingValidationRequest('cold', initial, null, true), true);
  assert.equal(cold.status, 'ok', JSON.stringify(cold));
  assert.deepEqual(cold.diagnostics, []);
  assert.equal(cold.acknowledgedProjectionId, initial.projectionId);
  const warm = await send(workingValidationRequest('warm', initial, initial, true));
  assert.equal(warm.status, 'ok');
  assert.deepEqual(warm.diagnostics, cold.diagnostics);
  if (process.env.NOVELTEA_REQUIRE_WORK_COUNTERS)
    assert.ok(warm.work, 'Missing warm work counters');
  if (warm.work) {
    assert.equal(warm.work.spatialCompilerReuses, 1);
    assert.equal(warm.work.fontCoverageRuns, 0);
    assert.equal(warm.work.shaderCompileRuns, 0);
    assert.equal(warm.work.portableSourceReuses, 1);
    assert.equal(warm.work.noticeValidationRuns, 0);
    assert.equal(warm.work.dropMaskInspections, 0);
  }
  const mismatched = workingValidationRequest('wrong-base', initial, initial, true);
  mismatched.baseProjectionId = 'not-acknowledged';
  const rejected = await send(mismatched);
  assert.equal(rejected.status, 'resync-required');
  assert.equal(rejected.acknowledgedProjectionId, initial.projectionId);
  const room = path.join(root, 'records/rooms/unrelated.yaml');
  const saved = await readFile(room, 'utf8');
  patch([{ operation: 'replace', path: '/rooms/unrelated/label', value: 'Unsaved label' }]);
  const dirty = projection();
  assert.notEqual(dirty.projectionId, initial.projectionId);
  assert.match(dirty.domains.overlays.data['records/rooms/unrelated.yaml'], /Unsaved label/);
  const label = await send(workingValidationRequest('label', dirty, initial, true));
  assert.equal(label.status, 'ok', JSON.stringify(label));
  assert.deepEqual(label.diagnostics, []);
  if (process.env.NOVELTEA_REQUIRE_WORK_COUNTERS)
    assert.ok(label.work, 'Missing label work counters');
  if (label.work) {
    assert.equal(label.work.spatialCompilerReuses, 1);
    assert.equal(label.work.fontCoverageRuns, 0);
    assert.equal(label.work.shaderCompileRuns, 0);
    assert.equal(label.work.portableSourceReuses, 1);
    assert.equal(label.work.noticeValidationRuns, 0);
    assert.equal(label.work.dropMaskInspections, 0);
  }
  const located = JSON.parse(
    native.locateWorkingDiagnostics(
      handle,
      dirty.workingRevision,
      dirty.projectionId,
      JSON.stringify([
        { path: '/rooms/unrelated/label', severity: 'error', code: 'test', message: 'test' },
      ]),
    ),
  );
  assert.equal(located[0].sourcePath, 'project:/records/rooms/unrelated.yaml');
  assert.equal(located[0].line, 2);
  assert.equal(await readFile(room, 'utf8'), saved);
  const full = await send(workingValidationRequest('full-resync', dirty, null, true));
  assert.equal(full.status, 'ok', JSON.stringify(full));
  assert.deepEqual(full.diagnostics, label.diagnostics);
  const finding = (path, extra = {}) => ({
    path,
    severity: 'error',
    code: 'test',
    message: 'test',
    ...extra,
  });
  const locate = (target, findings) =>
    JSON.parse(
      native.locateWorkingDiagnostics(
        handle,
        target.workingRevision,
        target.projectionId,
        JSON.stringify(findings),
      ),
    );
  const scene = path.join(root, 'records/scenes/probe-scene.yaml');
  const sceneSource = await readFile(scene, 'utf8');
  const origin = finding('/scenes/probe-scene/data/events/@brief-wait/durationMs');
  const [beforeShift, locationless] = locate(dirty, [
    origin,
    finding('/compiler', { line: 1, column: 1 }),
  ]);
  assert.equal(beforeShift.sourcePath, 'project:/records/scenes/probe-scene.yaml');
  assert.equal(beforeShift.line, 17);
  assert.equal(locationless.line, undefined);
  assert.equal(locationless.column, undefined);
  // A high-volume downstream diagnostic batch can repeatedly address the same
  // authored field. Preserve every finding, its order and exact coordinates.
  const repeated = Array.from({ length: 24_000 }, (_, index) =>
    finding(origin.path, { message: `Repeated finding ${index}` }),
  );
  const repeatedLocations = locate(dirty, repeated);
  assert.equal(repeatedLocations.length, repeated.length);
  for (const [index, diagnostic] of repeatedLocations.entries()) {
    assert.equal(diagnostic.message, repeated[index].message);
    assert.equal(diagnostic.sourcePath, beforeShift.sourcePath);
    assert.equal(diagnostic.line, beforeShift.line);
    assert.equal(diagnostic.column, beforeShift.column);
  }
  assert.throws(() => locate({ ...dirty, projectionId: 'wrong-projection' }, [origin]));
  await writeFile(scene, '# Shifted source coordinates\n' + sceneSource);
  // Same working revision is not enough: the old physical generation must
  // not authorize publishing a worker result against newly observed bytes.
  assert.throws(() => locate(dirty, [origin]), /sources changed|source proof unavailable/);
  const shifted = projection();
  const [afterShift] = locate(shifted, [origin]);
  assert.equal(afterShift.line, beforeShift.line + 1);
  assert.equal(afterShift.column, beforeShift.column);
  const shiftResult = await send(workingValidationRequest('shifted', shifted, dirty, true));
  assert.equal(shiftResult.status, 'ok', JSON.stringify(shiftResult));
  assert.deepEqual(shiftResult.diagnostics, full.diagnostics);
  const conflicting = workingValidationRequest('conflicting', shifted, shifted, true);
  conflicting.domains.completeProject = structuredClone(shifted.domains.completeProject);
  conflicting.domains.completeProject.data.rooms.unrelated.label = 'Not the admitted label';
  const conflict = await send(conflicting);
  assert.equal(conflict.status, 'error');
  assert.equal(conflict.acknowledgedProjectionId, null);
  const restart = await send(workingValidationRequest('after-error', shifted, shifted, true));
  assert.equal(restart.status, 'resync-required');
  const recovered = await send(workingValidationRequest('recover', shifted, null, true));
  assert.equal(recovered.status, 'ok', JSON.stringify(recovered));
  const scriptPath = 'scripts/bootstrap.lua';
  const script = await readFile(path.join(root, scriptPath), 'utf8');
  const staged = JSON.parse(
    native.stageTextSource(
      handle,
      snapshot().workingRevision,
      scriptPath,
      '-- Unsaved source line\n' + script,
    ),
  );
  assert.equal(staged.accepted, true, JSON.stringify(staged));
  patch([{ operation: 'remove', path: '/rooms/unrelated' }]);
  const deleted = projection();
  assert.equal(deleted.semanticValid, true);
  assert.ok(deleted.domains.deletions.data.includes('records/rooms/unrelated.yaml'));
  assert.equal(deleted.domains.sourceRevisions.data['records/rooms/unrelated.yaml'], 'absent');
  assert.match(deleted.domains.overlays.data[scriptPath], /Unsaved source line/);
  const [textLocation, tombstone] = locate(deleted, [
    finding('/scripts/bootstrap.lua', { sourcePath: scriptPath, line: 2, column: 1 }),
    finding('/rooms/unrelated/label', { line: 2, column: 1 }),
  ]);
  assert.equal(textLocation.sourcePath, 'project:/scripts/bootstrap.lua');
  assert.equal(textLocation.line, 2);
  assert.equal(textLocation.column, 1);
  assert.equal(tombstone.sourcePath, 'project:/records/rooms/unrelated.yaml');
  assert.equal(tombstone.line, undefined);
  assert.equal(tombstone.column, undefined);
  assert.equal(
    (await send(workingValidationRequest('deleted', deleted, shifted, true))).status,
    'ok',
  );
  assert.equal(await readFile(room, 'utf8'), saved);
  assert.equal(await readFile(path.join(root, scriptPath), 'utf8'), script);

  // A diagnostic result may be retained across unrelated unsaved edits,
  // but only if the sources consulted for its coordinates still agree.
  const messagesFile = path.join(root, 'i18n/messages.yaml');
  const coverageId = '17111111-1111-4111-8111-111111111111';
  const coveragePath = `/localization/messages/${coverageId}`;
  patch([
    {
      operation: 'add',
      path: coveragePath,
      value: { kind: 'named', key: 'coverage.probe', source: '珍' },
    },
  ]);
  const missingGlyphProjection = projection();
  assert.equal(missingGlyphProjection.semanticValid, true);
  const glyphBatch = await send(
    workingValidationRequest('glyph-batch', missingGlyphProjection, deleted, true, null),
  );
  assert.equal(glyphBatch.status, 'ok', JSON.stringify(glyphBatch));
  const glyph = glyphBatch.diagnostics.find((item) => item.code === 'localization.font_coverage');
  assert.ok(glyph);
  assert.equal(glyph.sourcePath, 'project:/i18n/messages.yaml');
  assert.ok(glyphBatch.diagnosticsId);
  patch([{ operation: 'replace', path: '/scenes/probe-scene/label', value: 'Unrelated edit' }]);
  const unrelated = projection();
  const retainedGlyph = await send(
    workingValidationRequest(
      'glyph-unrelated',
      unrelated,
      missingGlyphProjection,
      true,
      glyphBatch.diagnosticsId,
    ),
  );
  assert.equal(retainedGlyph.status, 'ok', JSON.stringify(retainedGlyph));
  if (
    unrelated.sourceWatchEpoch !== 0 &&
    unrelated.sourceWatchEpoch === missingGlyphProjection.sourceWatchEpoch
  ) {
    assert.equal(retainedGlyph.diagnosticsUnchanged, true);
    assert.equal(retainedGlyph.diagnosticsId, glyphBatch.diagnosticsId);
    assert.deepEqual(retainedGlyph.diagnostics, []);
  } else {
    assert.deepEqual(retainedGlyph.diagnostics, glyphBatch.diagnostics);
  }
  patch([{ operation: 'replace', path: `${coveragePath}/key`, value: 'coverage.renamed' }]);
  const changedLocationSource = projection();
  assert.notEqual(
    changedLocationSource.domains.sourceRevisions.data['i18n/messages.yaml'],
    unrelated.domains.sourceRevisions.data['i18n/messages.yaml'],
  );
  const changedGlyph = await send(
    workingValidationRequest(
      'glyph-changed-source',
      changedLocationSource,
      unrelated,
      true,
      retainedGlyph.diagnosticsId,
    ),
  );
  assert.equal(changedGlyph.status, 'ok', JSON.stringify(changedGlyph));
  assert.equal(changedGlyph.diagnosticsUnchanged, undefined);
  assert.notEqual(changedGlyph.diagnosticsId, retainedGlyph.diagnosticsId);
  assert.ok(changedGlyph.diagnostics.some((item) => item.code === 'localization.font_coverage'));
  assert.match(await readFile(messagesFile, 'utf8'), /messages: \{\}/);
  child.stdin.end(frame({ protocolVersion: 1, type: 'shutdown' }));
  assert.deepEqual(await exited, [0, null], stderr);
  assert.equal((await reply.next()).done, true);

  const oversized = Buffer.alloc(4);
  oversized.writeUInt32BE(WORKING_VALIDATION_MAX_REQUEST_BYTES + 1);
  const overflow = spawnSync(cli, args, { input: oversized });
  assert.equal(overflow.status, 2);
  const overflowAck = workingValidationAckSchema.parse(
    JSON.parse(overflow.stdout.subarray(4).toString()),
  );
  assert.equal(overflowAck.status, 'error');
  assert.equal(overflowAck.error, 'editor.native-validation.payload-too-large');
  const truncated = spawnSync(cli, args, { input: Buffer.from([0, 0]) });
  assert.equal(truncated.status, 2);
  const unfinished = Buffer.alloc(7);
  unfinished.writeUInt32BE(WORKING_VALIDATION_REQUEST_CONTINUATION + 3);
  unfinished.write('{"p', 4);
  const missingFinalFrame = spawnSync(cli, args, { input: unfinished });
  assert.equal(missingFinalFrame.status, 2);
  assert.equal(missingFinalFrame.stdout.length, 0);

  // Independently exercise logical request sizes beyond the previous cap.
  // Whitespace is valid JSON and isolates framing from expensive compilation.
  const largeInit = Buffer.concat([
    Buffer.alloc(WORKING_VALIDATION_MAX_REQUEST_BYTES, 0x20),
    Buffer.from(
      JSON.stringify({
        protocolVersion: 1,
        type: 'init',
        projectRoot: root,
        sessionId: 'large-frame-witness',
      }),
    ),
  ]);
  const large = spawnSync(cli, args, {
    input: Buffer.concat([frames(largeInit), frame({ protocolVersion: 1, type: 'shutdown' })]),
    timeout: 30000,
  });
  assert.equal(large.status, 0, large.stderr.toString());
  assert.equal(large.stdout.readUInt32BE(), large.stdout.length - 4);
  assert.equal(workingValidationAckSchema.parse(JSON.parse(large.stdout.subarray(4))).status, 'ok');
  console.log('Working validation wire contract, projection resync, and label-only reuse passed.');
} finally {
  if (child && child.exitCode === null && child.signalCode === null) {
    const stopped = once(child, 'exit');
    child.kill('SIGKILL');
    await stopped;
  }
  if (handle) native.close(handle);
  await rm(temp, { recursive: true, force: true });
}

// Start with a real saved shader/font ledger, then open a partially dirty
// editor generation. The worker may import independently proved stages but
// must never publish saved files, even on a compiler-only failure.
if (spatialFixture) {
  const scratch = await mkdtemp(path.join(tmpdir(), 'nt-working-spatial-'));
  const projectRoot = path.join(scratch, 'project');
  let spatialHandle;
  try {
    await cp(spatialFixture, projectRoot, {
      recursive: true,
      filter: (file) => !path.relative(spatialFixture, file).split(path.sep).includes('.noveltea'),
    });
    await prepareUnifiedValidationFixture(projectRoot);
    const saved = spawnSync(cli, ['--json', '--no-daemon', '--project', projectRoot, 'validate'], {
      encoding: 'utf8',
      timeout: 90000,
    });
    assert.equal(saved.status, 0, saved.stderr + saved.stdout);
    assert.equal(JSON.parse(saved.stdout).success, true);
    const protectedPaths = [
      '.noveltea/cache/authoring/native-clean-current.json',
      ...(await readdir(path.join(projectRoot, '.noveltea/build'), { recursive: true })).map(
        (file) => path.join('.noveltea/build', file),
      ),
    ];
    async function hashes() {
      const result = {};
      for (const relative of protectedPaths) {
        const file = path.join(projectRoot, relative);
        if ((await stat(file)).isFile())
          result[relative] = createHash('sha256')
            .update(await readFile(file))
            .digest('hex');
      }
      return result;
    }
    const before = await hashes();
    assert.ok(Object.keys(before).some((file) => file.endsWith('.bin')));
    const yaml = path.join(projectRoot, 'records/stages/layered.yaml');
    const stageSaved = await readFile(yaml, 'utf8');
    spatialHandle = native.open(projectRoot);
    const revision = () => JSON.parse(native.snapshot(spatialHandle)).workingRevision;
    const project = () =>
      workingValidationProjectionSchema.parse(
        JSON.parse(native.workingValidationProjection(spatialHandle, revision())),
      );
    const edit = (patches) => {
      const changed = JSON.parse(native.patch(spatialHandle, revision(), JSON.stringify(patches)));
      assert.equal(changed.accepted, true, JSON.stringify(changed));
    };
    edit([{ operation: 'replace', path: '/rooms/hall/label', value: 'Dirty before init' }]);
    const partial = project();
    assert.equal(partial.semanticValid, true);
    edit([
      {
        operation: 'add',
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
    ]);
    const bad = project();
    assert.equal(bad.semanticValid, true, 'Invalid ActiveText must reach the downstream compiler');
    edit([{ operation: 'replace', path: '/rooms/hall/label', value: 'Later label' }]);
    const later = project();
    edit([{ operation: 'remove', path: '/stages/layered/data/nodes/2' }]);
    const repaired = project();
    const shaderPath = 'shaders/tint.fs.sc';
    const shaderSaved = await readFile(path.join(projectRoot, shaderPath), 'utf8');
    const stagedShader = JSON.parse(
      native.stageShaderSource(
        spatialHandle,
        revision(),
        shaderPath,
        shaderSaved.replace(
          '#include "noveltea_shader.sc"',
          '#include "missing-working-include.sc"',
        ),
      ),
    );
    assert.equal(stagedShader.accepted, true, JSON.stringify(stagedShader));
    const missingInclude = project();
    assert.equal(missingInclude.semanticValid, true);
    const repairedShader = JSON.parse(
      native.stageShaderSource(spatialHandle, revision(), shaderPath, shaderSaved),
    );
    assert.equal(repairedShader.accepted, true, JSON.stringify(repairedShader));
    const includeRepaired = project();
    edit([{ operation: 'replace', path: fontTranslationPath, value: missingGlyph }]);
    const fontInvalid = project();
    assert.equal(fontInvalid.semanticValid, true);
    edit([{ operation: 'replace', path: fontTranslationPath, value: fontTranslation }]);
    const fontRepaired = project();
    assert.equal(fontRepaired.semanticValid, true);
    edit([
      {
        operation: 'add',
        path: '/stages/layered/data/nodes/2',
        value: {
          id: 'drop',
          dropSurface: {
            kind: 'canvas-region',
            bounds: { x: 0, y: 0, width: 100, height: 100 },
            mask: { $ref: { collection: 'assets', id: 'black' } },
          },
        },
      },
    ]);
    const maskInvalid = project();
    assert.equal(maskInvalid.semanticValid, true);
    edit([
      {
        operation: 'replace',
        path: '/stages/layered/data/nodes/2/dropSurface/mask',
        value: { $ref: { collection: 'assets', id: 'white' } },
      },
    ]);
    const maskRepaired = project();
    assert.equal(maskRepaired.semanticValid, true);
    const shadowPath = 'shaders/noveltea_shader.sc';
    const shadowEdit = JSON.parse(
      native.stageShaderSource(
        spatialHandle,
        revision(),
        shadowPath,
        'vec4 noveltea_premultiply_alpha(vec4 c) { return c; }\n',
      ),
    );
    assert.equal(shadowEdit.accepted, true, JSON.stringify(shadowEdit));
    const shadow = project();
    assert.equal(shadow.semanticValid, true);
    const shadowRemoval = JSON.parse(
      native.stageShaderSource(spatialHandle, revision(), shadowPath, ''),
    );
    assert.equal(shadowRemoval.accepted, true, JSON.stringify(shadowRemoval));
    const shadowRepaired = project();
    edit([
      {
        operation: 'replace',
        path: '/stages/layered-pan/data/nodes/0/transform/position/0',
        value: 140,
      },
    ]);
    const transformed = project();
    edit([{ operation: 'replace', path: '/assets/blue/label', value: 'Renamed Blue' }]);
    const assetRenamed = project();
    edit([{ operation: 'replace', path: fontTranslationPath, value: missingGlyph }]);
    const textChanged = project();
    edit([{ operation: 'replace', path: fontTranslationPath, value: fontTranslation }]);
    const textRestored = project();
    const requests = [
      { protocolVersion: 1, type: 'init', projectRoot, sessionId: 'spatial-witness' },
      workingValidationRequest('partial', partial, null, true),
      // Skip the intervening bad projection, as the main-process coalescer will.
      workingValidationRequest('later', later, partial, true),
      workingValidationRequest('same-error', later, later, true),
      workingValidationRequest('repaired', repaired, later, true),
      workingValidationRequest('missing-include', missingInclude, repaired, true),
      workingValidationRequest('retain-missing-include', missingInclude, missingInclude, true),
      workingValidationRequest('repair-include', includeRepaired, missingInclude, true),
      workingValidationRequest('invalid-font', fontInvalid, includeRepaired, true),
      workingValidationRequest('warm-invalid-font', fontInvalid, fontInvalid, true),
      workingValidationRequest('repair-font', fontRepaired, fontInvalid, true),
      workingValidationRequest('invalid-mask', maskInvalid, fontRepaired, true),
      workingValidationRequest('warm-invalid-mask', maskInvalid, maskInvalid, true),
      workingValidationRequest('repair-mask', maskRepaired, maskInvalid, true),
      workingValidationRequest('shadow-include', shadow, maskRepaired, true),
      workingValidationRequest('warm-shadow-include', shadow, shadow, true),
      workingValidationRequest('remove-shadow-include', shadowRepaired, shadow, true),
      workingValidationRequest('transform', transformed, shadowRepaired, true),
      workingValidationRequest('asset-label', assetRenamed, transformed, true),
      workingValidationRequest('text-change', textChanged, assetRenamed, true),
      workingValidationRequest('text-restore', textRestored, textChanged, true),
      { protocolVersion: 1, type: 'shutdown' },
    ];
    const run = spawnSync(cli, args, {
      input: Buffer.concat(requests.map(frame)),
      maxBuffer: WORKING_VALIDATION_MAX_RESPONSE_BYTES,
      timeout: 90000,
    });
    assert.equal(run.status, 0, run.stderr.toString());
    const acks = [];
    for (let offset = 0; offset < run.stdout.length;) {
      const size = run.stdout.readUInt32BE(offset);
      acks.push(
        workingValidationAckSchema.parse(
          JSON.parse(run.stdout.subarray(offset + 4, offset + 4 + size).toString()),
        ),
      );
      offset += size + 4;
    }
    assert.equal(acks.length, 21);
    for (const reply of acks) assert.equal(reply.status, 'ok', JSON.stringify(reply));
    const [
      ,
      hydrated,
      invalid,
      retained,
      fixed,
      missing,
      retainedMissing,
      fixedInclude,
      badFont,
      retainedFont,
      fixedFont,
      badMask,
      retainedMask,
      fixedMask,
      shadowed,
      retainedShadow,
      fixedShadow,
      transformAck,
      assetAck,
      changedTextAck,
      restoredTextAck,
    ] = acks;
    assert.deepEqual(transformAck.diagnostics, fixedShadow.diagnostics);
    assert.deepEqual(assetAck.diagnostics, transformAck.diagnostics);
    assert.ok(changedTextAck.diagnostics.some(({ severity }) => severity === 'error'));
    assert.deepEqual(restoredTextAck.diagnostics, assetAck.diagnostics);
    if (transformed.sourceWatchEpoch !== 0 && transformAck.work && assetAck.work) {
      assert.equal(transformAck.work.fontInputReuses, 1);
      assert.equal(assetAck.work.fontInputReuses, 1);
      assert.equal(changedTextAck.work.fontInputReuses, 0);
    }
    assert.equal(
      hydrated.diagnostics.some(({ severity }) => severity === 'error'),
      false,
    );
    assert.ok(
      invalid.diagnostics.some(({ code }) => code === 'rich_text.invalid_tag'),
      JSON.stringify(invalid),
    );
    assert.deepEqual(retained.diagnostics, invalid.diagnostics);
    assert.equal(
      fixed.diagnostics.some(({ code }) => code === 'rich_text.invalid_tag'),
      false,
    );
    if (process.env.NOVELTEA_REQUIRE_WORK_COUNTERS)
      assert.ok(hydrated.work, 'Missing spatial work counters');
    if (hydrated.work) {
      assert.equal(
        hydrated.work.shaderCompileRuns,
        0,
        'Dirty startup should hydrate untouched shaders',
      );
      assert.ok(hydrated.work.shaderProgramsReused > 0);
      assert.equal(hydrated.work.fontCoverageRuns, 0);
      assert.equal(invalid.work.spatialCompilerReuses, 0);
      assert.equal(invalid.work.shaderCompileRuns, 0);
      assert.equal(retained.work.spatialCompilerReuses, 1);
      assert.equal(retained.work.fontCoverageRuns, 0);
      assert.equal(fixed.work.spatialCompilerReuses, 0);
      assert.equal(missing.work.shaderCompileRuns, 1);
      assert.equal(missing.work.spatialCompilerReuses, 1);
      assert.equal(missing.work.fontCoverageRuns, 0);
      assert.equal(retainedMissing.work.shaderCompileRuns, 0);
      assert.equal(badFont.work.fontCoverageRuns, 1);
      assert.equal(badFont.work.fontCoverageReusedLocales, 1);
      assert.equal(badFont.work.shaderCompileRuns, 0);
      assert.equal(retainedFont.work.fontCoverageRuns, 0);
      assert.equal(fixedFont.work.shaderCompileRuns, 0);
      assert.equal(badMask.work.dropMaskInspections, 1);
      assert.equal(badMask.work.spatialCompilerReuses, 0);
      assert.equal(badMask.work.shaderCompileRuns, 0);
      assert.equal(retainedMask.work.dropMaskInspections, 0);
      assert.equal(fixedMask.work.dropMaskInspections, 1);
      assert.equal(shadowed.work.shaderCompileRuns, 1);
      assert.equal(shadowed.work.spatialCompilerReuses, 1);
      assert.equal(shadowed.work.fontCoverageRuns, 0);
      assert.equal(shadowed.work.dropMaskInspections, 0);
      assert.equal(retainedShadow.work.shaderCompileRuns, 0);
      assert.equal(fixedShadow.work.spatialCompilerReuses, 1);
    }
    const includeFinding = missing.diagnostics.find(
      ({ code }) => code === 'native.shader.missing_source',
    );
    assert.ok(includeFinding, JSON.stringify(missing));
    assert.equal(includeFinding.sourcePath, 'project:/shaders/tint.fs.sc');
    assert.equal(includeFinding.line, 3);
    assert.deepEqual(retainedMissing.diagnostics, missing.diagnostics);
    assert.ok(
      !fixedInclude.diagnostics.some(({ code }) => code === 'native.shader.missing_source'),
    );
    const fontFinding = badFont.diagnostics.find(
      ({ code, path }) =>
        code === 'localization.font_coverage' &&
        path === `/localization/messages/${fontMessageId}/source`,
    );
    assert.ok(fontFinding, JSON.stringify(badFont.diagnostics));
    assert.equal(fontFinding.sourcePath, 'project:/i18n/messages.yaml');
    assert.equal(fontFinding.line, 5);
    assert.equal(fontFinding.column, 13);
    assert.deepEqual(retainedFont.diagnostics, badFont.diagnostics);
    assert.ok(!fixedFont.diagnostics.some(({ code }) => code === 'localization.font_coverage'));
    assert.ok(badMask.diagnostics.some(({ code }) => code === 'spatial.drop_mask_invalid'));
    assert.deepEqual(retainedMask.diagnostics, badMask.diagnostics);
    assert.ok(!fixedMask.diagnostics.some(({ code }) => code === 'spatial.drop_mask_invalid'));
    assert.deepEqual(shadowed.diagnostics, fixedMask.diagnostics);
    assert.deepEqual(retainedShadow.diagnostics, shadowed.diagnostics);
    assert.deepEqual(fixedShadow.diagnostics, fixedMask.diagnostics);
    await assert.rejects(stat(path.join(projectRoot, shadowPath)), { code: 'ENOENT' });
    // Locating a diagnostic requires the latest admitted projection. Restore
    // the exact shader failure after the other revision witnesses.
    edit([{ operation: 'remove', path: '/stages/layered/data/nodes/2' }]);
    const restaged = JSON.parse(
      native.stageShaderSource(
        spatialHandle,
        revision(),
        shaderPath,
        shaderSaved.replace(
          '#include "noveltea_shader.sc"',
          '#include "missing-working-include.sc"',
        ),
      ),
    );
    assert.equal(restaged.accepted, true, JSON.stringify(restaged));
    const locatedMissing = project();
    const [includeLocation] = JSON.parse(
      native.locateWorkingDiagnostics(
        spatialHandle,
        locatedMissing.workingRevision,
        locatedMissing.projectionId,
        JSON.stringify([includeFinding]),
      ),
    );
    assert.equal(includeLocation.sourcePath, 'project:/shaders/tint.fs.sc');
    assert.equal(includeLocation.line, 3);
    assert.equal(await readFile(path.join(projectRoot, shaderPath), 'utf8'), shaderSaved);
    assert.deepEqual(await hashes(), before);
    assert.equal(await readFile(yaml, 'utf8'), stageSaved);
    // A damaged ledger is optional acceleration, not an admission failure.
    // It must neither prevent working validation nor be repaired by the worker.
    const ledger = path.join(projectRoot, '.noveltea/cache/authoring/native-clean-current.json');
    const ledgerBytes = await readFile(ledger);
    try {
      await writeFile(ledger, '{ broken saved ledger');
      const cold = spawnSync(cli, args, {
        input: Buffer.concat([
          frame({ protocolVersion: 1, type: 'init', projectRoot, sessionId: 'corrupt-ledger' }),
          frame(workingValidationRequest('cold-fallback', partial, null, true)),
          frame({ protocolVersion: 1, type: 'shutdown' }),
        ]),
        maxBuffer: WORKING_VALIDATION_MAX_RESPONSE_BYTES,
        timeout: 90000,
      });
      assert.equal(cold.status, 0, cold.stderr.toString());
      const offset = cold.stdout.readUInt32BE() + 4;
      const fallback = workingValidationAckSchema.parse(
        JSON.parse(cold.stdout.subarray(offset + 4).toString()),
      );
      assert.equal(fallback.status, 'ok', JSON.stringify(fallback));
      assert.deepEqual(fallback.diagnostics, hydrated.diagnostics);
      if (fallback.work) assert.ok(fallback.work.shaderCompileRuns > 0);
      assert.equal(await readFile(ledger, 'utf8'), '{ broken saved ledger');
    } finally {
      await writeFile(ledger, ledgerBytes);
    }
    assert.deepEqual(await hashes(), before);
    console.log(
      'Partially dirty saved-ledger hydration and coalesced ActiveText invalidation passed.',
    );
  } finally {
    if (spatialHandle) native.close(spatialHandle);
    await rm(scratch, { recursive: true, force: true });
  }
}
