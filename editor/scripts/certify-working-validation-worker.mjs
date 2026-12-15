import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { once } from 'node:events';
import {
  cp,
  mkdir,
  mkdtemp,
  readFile,
  readdir,
  realpath,
  rm,
  stat,
  truncate,
  writeFile,
} from 'node:fs/promises';
import { createHash } from 'node:crypto';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { WorkingValidationResponseFrames } from '../src/main/services/working-validation-response-frames.ts';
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
  workingTestResponseSchema,
  workingTestProgressSchema,
  workingValidationOfferSchema,
  workingValidationRequestParts,
  workingValidationRequestSchema,
} from '../src/shared/working-validation-worker-contract.ts';

const [cli, addonPath, fixture, spatialFixture, uiFixture] = process.argv
  .slice(2)
  .map((value) => path.resolve(value));
assert.ok(cli && addonPath && fixture, 'Expected CLI, addon, and Project fixture paths.');
const require = createRequire(import.meta.url);
const native = require(addonPath);
const args = ['__editor-native', 'working-validation-worker'];
function decodeResponses(stdout) {
  const frames = new WorkingValidationResponseFrames(WORKING_VALIDATION_MAX_RESPONSE_BYTES);
  const replies = Array.from(frames.push(stdout), ({ payload }) =>
    workingValidationAckSchema.parse(JSON.parse(payload)),
  );
  frames.finish();
  return replies;
}
const capture = (handle, revision, baseProjectionId) => {
  const offer = native.workingValidationGeneration(handle, revision, baseProjectionId);
  return workingValidationOfferSchema.parse({
    ...JSON.parse(offer.metadata),
    payload: offer.payload,
  });
};
const changes = (offer) => JSON.parse(Buffer.from(offer.payload).toString());
// Test-only decoded requests allow intentional contract corruption below.
// Production and the measurement harness never decode the payload.
const workingValidationRequest = (id, target, base, counters, diagnosticsId) => {
  assert.equal(target.baseProjectionId, base?.projectionId ?? null);
  assert.equal(target.status, 'ok');
  return JSON.parse(
    Buffer.concat(workingValidationRequestParts(id, target, counters, diagnosticsId)),
  );
};
const pointer = (domain, path) =>
  '/' + domain + '/' + path.replaceAll('~', '~0').replaceAll('/', '~1');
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

async function* responses(stdout, onProgress) {
  const frames = new WorkingValidationResponseFrames(WORKING_VALIDATION_MAX_RESPONSE_BYTES);
  let progress = [];
  for await (const chunk of stdout) {
    for (const { payload } of frames.push(chunk)) {
      const message = JSON.parse(payload.toString());
      if (message.type === 'testProgress') {
        const event = workingTestProgressSchema.parse(message);
        progress.push(event);
        onProgress?.(event);
        continue;
      }
      const ack = workingValidationAckSchema.parse(message);
      if (progress.length) {
        assert.ok(progress.every((event) => event.requestId === ack.requestId));
        ack.progress = progress;
        progress = [];
      }
      if (ack.testResult?.status === 'executed') {
        const responsePath = ack.testResult.responsePath;
        ack.testResult.response = workingTestResponseSchema.parse(
          JSON.parse(await readFile(responsePath, 'utf8')),
        );
        await rm(responsePath);
      }
      yield ack;
    }
  }
  frames.finish();
}

const temp = await mkdtemp(path.join(tmpdir(), 'nt-working-validation-日本語-'));
const root = path.join(temp, 'project');
const artifactRoot = path.join(temp, 'préparation-世界');
await mkdir(artifactRoot);
await cp(fixture, root, { recursive: true });
const staleStage = path.join(root, '.noveltea/cache/editor-working-shaders/staging/999999-0');
await mkdir(staleStage, { recursive: true });
await writeFile(path.join(staleStage, 'abandoned.sc'), 'abandoned');
let handle;
let child;
try {
  handle = native.open(root);
  const snapshot = () => JSON.parse(native.snapshot(handle));
  let acknowledged = null;
  const projection = (base = acknowledged) =>
    capture(handle, snapshot().workingRevision, base?.projectionId ?? null);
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
  child = spawn(cli, args, {
    stdio: ['pipe', 'pipe', 'pipe'],
    env: { ...process.env, NOVELTEA_WORKING_RUNTIME_ROOT: artifactRoot },
  });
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
    if (request.type === 'validate' && value.status === 'ok')
      acknowledged = { projectionId: value.acknowledgedProjectionId };
    if (value.status === 'error') acknowledged = null;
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
  const unchanged = projection();
  assert.deepEqual(changes(unchanged), { replacements: {}, removals: [] });
  assert.equal(cold.prediction, undefined, 'Undemanded validation must not transfer prediction');
  const warm = await send({
    ...workingValidationRequest('warm', unchanged, initial, true),
    includePrediction: true,
  });
  assert.equal(warm.status, 'ok');
  assert.deepEqual(warm.diagnostics, cold.diagnostics);
  assert.ok(warm.prediction, 'Demanded admitted prediction must come from native compilation');
  if (process.env.NOVELTEA_REQUIRE_WORK_COUNTERS)
    assert.ok(warm.work, 'Missing warm work counters');
  if (warm.work) {
    assert.equal(warm.work.spatialCompilerReuses, 1);
    assert.equal(warm.work.semanticCompilations, 0);
    assert.equal(warm.work.semanticCompilationReuses, 1);
    assert.equal(warm.work.fontCoverageRuns, 0);
    assert.equal(warm.work.shaderCompileRuns, 0);
    assert.equal(warm.work.portableSourceReuses, 1);
    assert.equal(warm.work.noticeValidationRuns, 0);
    assert.equal(warm.work.dropMaskInspections, 0);
  }
  // The actual native response writer must split a logical acknowledgment
  // beyond 16 MiB without revoking the admitted projection or retained wire.
  // An opaque echoed ID isolates framing from large-project compilation cost.
  const largeResponseId = 'é'.repeat(WORKING_VALIDATION_MAX_RESPONSE_BYTES / 2) + '終';
  const largeResponse = await send({
    ...workingValidationRequest(largeResponseId, projection(), initial, true),
    includePrediction: true,
  });
  assert.equal(largeResponse.status, 'ok');
  assert.equal(largeResponse.requestId, largeResponseId);
  assert.deepEqual(largeResponse.prediction, warm.prediction);
  if (largeResponse.work) assert.equal(largeResponse.work.semanticCompilations, 0);
  const runtimePreparation = { shaderVariant: 'glsl-330', previewLocale: null };
  const play = async (id, target, base, options = runtimePreparation) => {
    const result = await send({
      ...workingValidationRequest(id, target, base, true),
      runtimePreparation: options,
    });
    assert.equal(result.status, 'ok', JSON.stringify(result));
    assert.equal(result.runtimeArtifact.status, 'prepared', JSON.stringify(result.runtimeArtifact));
    const lease = result.runtimeArtifact;
    const allDiagnostics = JSON.parse(await readFile(lease.diagnosticsPath, 'utf8'));
    assert.equal(lease.diagnosticCount, allDiagnostics.length);
    assert.deepEqual(
      lease.diagnostics,
      allDiagnostics.filter((diagnostic, index) => index < 6 || diagnostic.severity === 'error'),
    );
    const manifest = JSON.parse(await readFile(lease.manifestPath, 'utf8'));
    const bytes = await readFile(path.join(lease.root, manifest.gameplayPath));
    assert.equal(bytes.length, manifest.gameplayByteSize);
    assert.equal(
      'sha256:' + createHash('sha256').update(bytes).digest('hex'),
      manifest.gameplaySha256,
    );
    assert.equal(JSON.parse(bytes).schema, 'noveltea.compiled.project');
    for (const file of manifest.files) {
      const payload = await readFile(path.join(lease.root, 'resources', file.runtimePath));
      assert.equal(payload.length, file.byteSize);
      assert.equal('sha256:' + createHash('sha256').update(payload).digest('hex'), file.sha256);
    }
    assert.equal('compiledProject' in lease, false);
    return { result, lease, manifest, bytes };
  };
  const savedPlay = await play('saved-play', projection(), initial);
  assert.equal(
    path.dirname(path.dirname(path.dirname(path.resolve(savedPlay.lease.root)))),
    await realpath(artifactRoot),
  );
  if (savedPlay.result.work) {
    const counters = savedPlay.result.work;
    assert.ok(counters.runtimeArtifactTotalMicros > 0);
    assert.ok(counters.runtimePhysicalReadBytes > 0);
    assert.ok(counters.runtimePhysicalShaBytes + counters.runtimeArtifactShaBytes > 0);
    assert.ok(counters.runtimeArtifactWriteBytes > 0);
  }
  const warmPlay = await play('warm-play', projection(), initial);
  assert.notEqual(savedPlay.lease.leaseId, warmPlay.lease.leaseId);
  if (unchanged.sourceWatchEpoch !== 0) {
    assert.equal(savedPlay.lease.artifactId, warmPlay.lease.artifactId);
    if (warmPlay.result.work) {
      assert.equal(warmPlay.result.work.semanticCompilations, 0);
      assert.equal(warmPlay.result.work.runtimeArtifactPreparations, 0);
      assert.equal(warmPlay.result.work.runtimeArtifactReuses, 1);
      for (const counter of [
        'runtimeArtifactPhysicalMicros',
        'runtimePhysicalReadBytes',
        'runtimePhysicalShaBytes',
        'runtimeArtifactReadBytes',
        'runtimeArtifactWriteBytes',
        'runtimeMediaFfmpegCalls',
      ])
        assert.equal(warmPlay.result.work[counter], 0, counter);
    }
  }
  // Exercise budget rollover without consuming a GiB of physical storage.
  const physicalRoot = path.resolve(savedPlay.lease.root, '../../physical');
  const overBudget = path.join(physicalRoot, 'certification-sparse-cache-entry');
  await writeFile(overBudget, '');
  await truncate(overBudget, 1024 * 1024 * 1024 + 1);
  const pseudoPlay = await play('pseudo-play', projection(), initial, {
    ...runtimePreparation,
    previewLocale: '__noveltea_pseudo__',
  });
  const pseudo = JSON.parse(pseudoPlay.bytes).localization;
  assert.equal(pseudo.defaultLocale, 'en-x-noveltea-pseudo');
  assert.ok(
    pseudo.catalogs
      .find((catalog) => catalog.locale === pseudo.defaultLocale)
      .entries.some((entry) => entry.value.startsWith('⟦')),
  );
  if (pseudoPlay.result.work) {
    assert.equal(pseudoPlay.result.work.semanticCompilations, 0);
    assert.ok(pseudoPlay.result.work.runtimeArtifactContentHits > 0);
  }
  assert.equal(
    (await readdir(physicalRoot)).length,
    0,
    'Over-budget physical cache was not reclaimed.',
  );
  assert.deepEqual(
    await readFile(path.join(savedPlay.lease.root, savedPlay.manifest.gameplayPath)),
    savedPlay.bytes,
  );
  const pseudoReleased = await send({
    protocolVersion: 1,
    type: 'releaseRuntimeArtifact',
    requestId: 'release-pseudo',
    leaseId: pseudoPlay.lease.leaseId,
  });
  assert.equal(pseudoReleased.releasedRuntimeArtifact, true);
  const mismatched = workingValidationRequest('wrong-base', unchanged, initial, true);
  mismatched.baseProjectionId = 'not-acknowledged';
  const rejected = await send(mismatched);
  assert.equal(rejected.status, 'resync-required');
  assert.equal(rejected.acknowledgedProjectionId, initial.projectionId);
  const room = path.join(root, 'records/rooms/unrelated.yaml');
  const saved = await readFile(room, 'utf8');
  patch([{ operation: 'replace', path: '/rooms/unrelated/label', value: 'Unsaved label' }]);
  const dirty = projection();
  assert.notEqual(dirty.projectionId, initial.projectionId);
  assert.match(
    changes(dirty).replacements[pointer('overlays', 'records/rooms/unrelated.yaml')],
    /Unsaved label/,
  );
  assert.ok(changes(dirty).replacements['/project/rooms/unrelated']);
  assert.ok(!changes(dirty).replacements['/project/rooms/start']);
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
  // Test catalog lowering is independently demand-driven. A change to an
  // enabled Test step cannot invalidate the admitted gameplay or prediction.
  const demand = async (id, base) => {
    const target = projection();
    const reply = await send({
      ...workingValidationRequest(id, target, base, true),
      includePrediction: true,
      includeTestCatalog: true,
    });
    assert.equal(reply.status, 'ok', JSON.stringify(reply));
    assert.deepEqual(reply.prediction, warm.prediction);
    if (reply.work) assert.equal(reply.work.semanticCompilations, 0, id);
    return { target, reply };
  };
  const catalog = await demand('first-test-catalog', dirty);
  assert.equal(catalog.reply.testCatalog.schema, 'noveltea.runtime-test-catalog');
  if (catalog.reply.work) assert.equal(catalog.reply.work.testCatalogCompilations, 1);
  const testOperation = async (id, testId, execute) => {
    const base = acknowledged;
    const target = projection();
    const reply = await send({
      ...workingValidationRequest(id, target, base, true),
      testOperation: { testId, execute },
    });
    assert.equal(reply.status, 'ok', JSON.stringify(reply));
    assert.equal(reply.runtimeArtifact, undefined);
    assert.equal(reply.testCatalog, undefined);
    if (reply.work) assert.equal(reply.work.semanticCompilations, 0, id);
    return { target, reply };
  };
  const readiness = await testOperation('test-readiness', 'probe-smoke', false);
  assert.deepEqual(readiness.reply.testResult, { status: 'ready' });
  const missing = await testOperation('missing-test', 'nonexistent', false);
  assert.equal(missing.reply.testResult.status, 'blocked');
  assert.match(missing.reply.testResult.diagnostics[0].message, /does not exist/);
  const savedRun = await testOperation('saved-test-execution', 'probe-smoke', true);
  assert.equal(savedRun.reply.testResult.status, 'executed');
  assert.equal(
    savedRun.reply.testResult.response.ok,
    true,
    JSON.stringify(savedRun.reply.testResult),
  );
  assert.equal(savedRun.reply.testResult.response.report.passed, true);
  assert.deepEqual(
    savedRun.reply.progress.map(({ completed, total, testId }) => ({ completed, total, testId })),
    [
      { completed: 0, total: 1, testId: 'probe-smoke' },
      { completed: 1, total: 1, testId: null },
    ],
  );
  if (savedRun.reply.work) {
    assert.equal(savedRun.reply.work.runtimeArtifactPreparations, 0);
    assert.equal(savedRun.reply.work.testCatalogCompilations, 0);
  }
  const testPath = path.join(root, 'records/tests/probe-smoke.yaml');
  const savedTestBytes = await readFile(testPath, 'utf8');
  patch([
    {
      operation: 'replace',
      path: '/tests/probe-smoke/data/steps/0/expectations/0/currentRoom/roomId',
      value: 'unrelated',
    },
  ]);
  const dirtyRun = await testOperation('dirty-test-execution', 'probe-smoke', true);
  assert.equal(dirtyRun.reply.testResult.status, 'executed');
  assert.equal(dirtyRun.reply.testResult.response.ok, true);
  assert.equal(dirtyRun.reply.testResult.response.report.passed, false);
  assert.equal(await readFile(testPath, 'utf8'), savedTestBytes);
  if (dirtyRun.reply.work) {
    assert.equal(dirtyRun.reply.work.runtimeArtifactPreparations, 0);
    assert.equal(dirtyRun.reply.work.testCatalogCompilations, 1);
  }
  const suiteRun = await testOperation('dirty-test-suite', null, true);
  assert.equal(suiteRun.reply.testResult.status, 'executed');
  assert.equal(suiteRun.reply.testResult.response.ok, true);
  assert.equal(suiteRun.reply.testResult.response.success, false);
  assert.equal(
    suiteRun.reply.progress.at(-1).completed,
    suiteRun.reply.testResult.response.report.counts.total,
  );
  if (suiteRun.reply.work) assert.equal(suiteRun.reply.work.runtimeArtifactPreparations, 0);
  patch([
    {
      operation: 'replace',
      path: '/tests/probe-smoke/data/steps/0/expectations/0/currentRoom/roomId',
      value: 'start',
    },
  ]);
  patch([{ operation: 'replace', path: '/tests/probe-smoke/data/steps/0/enabled', value: false }]);
  const changedTest = await demand('test-only-edit', suiteRun.target);
  assert.notDeepEqual(changedTest.reply.testCatalog, catalog.reply.testCatalog);
  if (changedTest.reply.work) assert.equal(changedTest.reply.work.testCatalogCompilations, 1);
  const savedTest = JSON.parse(
    native.saveOwners(
      handle,
      snapshot().workingRevision,
      JSON.stringify(['tests/probe-smoke']),
      false,
      'keep',
    ),
  );
  assert.equal(savedTest.accepted, true, JSON.stringify(savedTest));
  const equivalentSave = await demand('equivalent-test-save', changedTest.target);
  assert.deepEqual(equivalentSave.reply.testCatalog, changedTest.reply.testCatalog);
  if (equivalentSave.reply.work) assert.equal(equivalentSave.reply.work.testCatalogCompilations, 0);
  patch([
    {
      operation: 'add',
      path: '/editor/tags/records/probe',
      value: { name: 'Probe', color: '#112233' },
    },
  ]);
  const metadata = await demand('editor-metadata-only', equivalentSave.target);
  assert.deepEqual(metadata.reply.testCatalog, equivalentSave.reply.testCatalog);
  if (metadata.reply.work) assert.equal(metadata.reply.work.testCatalogCompilations, 0);
  const dataPath = path.join(root, 'assets/data/probe.txt');
  await writeFile(dataPath, (await readFile(dataPath, 'utf8')) + '\nChanged runtime data.\n');
  const data = await demand('unrelated-physical-data', metadata.target);
  assert.deepEqual(data.reply.testCatalog, metadata.reply.testCatalog);
  if (data.reply.work) assert.equal(data.reply.work.testCatalogCompilations, 0);
  // The child receives the obsolete request and cancellation on the same
  // framed stream. Its fully applied generation is acknowledged even when
  // native validation is interrupted, and a repair needs no resynchronization.
  patch([
    { operation: 'replace', path: '/rooms/unrelated/data/displayName', value: 'Cancelled Room' },
  ]);
  const obsolete = projection();
  child.stdin.write(
    Buffer.concat([
      frame({
        ...workingValidationRequest('cancelled-generation', obsolete, data.target, true),
        includePrediction: true,
      }),
      frame({ protocolVersion: 1, type: 'cancel', requestId: 'cancelled-generation' }),
    ]),
  );
  const cancelled = (await reply.next()).value;
  assert.equal(cancelled.status, 'superseded', JSON.stringify(cancelled));
  assert.equal(cancelled.acknowledgedProjectionId, obsolete.projectionId);
  assert.equal(cancelled.prediction, undefined);
  acknowledged = { projectionId: obsolete.projectionId };
  patch([
    { operation: 'replace', path: '/rooms/unrelated/data/displayName', value: 'Unrelated Room' },
  ]);
  const afterCancel = await demand('repair-cancelled-generation', obsolete);
  assert.equal(afterCancel.target.baseProjectionId, obsolete.projectionId);
  const fullOffer = projection(null);
  const full = await send(workingValidationRequest('full-resync', fullOffer, null, true));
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
  const [beforeShift, locationless] = locate(fullOffer, [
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
  const repeatedLocations = locate(fullOffer, repeated);
  assert.equal(repeatedLocations.length, repeated.length);
  for (const [index, diagnostic] of repeatedLocations.entries()) {
    assert.equal(diagnostic.message, repeated[index].message);
    assert.equal(diagnostic.sourcePath, beforeShift.sourcePath);
    assert.equal(diagnostic.line, beforeShift.line);
    assert.equal(diagnostic.column, beforeShift.column);
  }
  assert.throws(() => locate({ ...fullOffer, projectionId: 'wrong-projection' }, [origin]));
  await writeFile(scene, '# Shifted source coordinates\n' + sceneSource);
  // Same working revision is not enough: the old physical generation must
  // not authorize publishing a worker result against newly observed bytes.
  assert.throws(() => locate(fullOffer, [origin]), /sources changed|source proof unavailable/);
  const shifted = projection();
  const [afterShift] = locate(shifted, [origin]);
  assert.equal(afterShift.line, beforeShift.line + 1);
  assert.equal(afterShift.column, beforeShift.column);
  const shiftResult = await send(workingValidationRequest('shifted', shifted, fullOffer, true));
  assert.equal(shiftResult.status, 'ok', JSON.stringify(shiftResult));
  assert.deepEqual(shiftResult.diagnostics, full.diagnostics);
  const shiftedWarm = projection();
  const conflicting = workingValidationRequest('conflicting', shiftedWarm, shifted, true);
  conflicting.changes.replacements['/project/rooms/unrelated'] = {
    label: 'Not the admitted label',
  };
  const conflict = await send(conflicting);
  assert.equal(conflict.status, 'error');
  assert.equal(conflict.acknowledgedProjectionId, null);
  const restart = await send(workingValidationRequest('after-error', shiftedWarm, shifted, true));
  assert.equal(restart.status, 'resync-required');
  const recoveredOffer = projection(null);
  const recovered = await send(workingValidationRequest('recover', recoveredOffer, null, true));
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
  assert.equal(
    changes(deleted).replacements[pointer('deletions', 'records/rooms/unrelated.yaml')],
    true,
  );
  assert.equal(
    changes(deleted).replacements[pointer('sourceRevisions', 'records/rooms/unrelated.yaml')],
    'absent',
  );
  assert.match(
    changes(deleted).replacements[pointer('overlays', scriptPath)],
    /Unsaved source line/,
  );
  assert.ok(changes(deleted).removals.includes('/project/rooms/unrelated'));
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
  const dirtyPlay = await play('dirty-play', deleted, recoveredOffer);
  assert.notEqual(dirtyPlay.lease.artifactId, savedPlay.lease.artifactId);
  assert.equal(
    await readFile(path.join(dirtyPlay.lease.root, 'resources', scriptPath), 'utf8'),
    '-- Unsaved source line\n' + script,
  );
  assert.equal(
    await readFile(path.join(savedPlay.lease.root, 'resources', scriptPath), 'utf8'),
    script,
  );
  assert.deepEqual(
    await readFile(path.join(savedPlay.lease.root, savedPlay.manifest.gameplayPath)),
    savedPlay.bytes,
  );
  for (const { lease } of [savedPlay, warmPlay, dirtyPlay]) {
    const released = await send({
      protocolVersion: 1,
      type: 'releaseRuntimeArtifact',
      requestId: 'release-' + lease.leaseId,
      leaseId: lease.leaseId,
    });
    assert.equal(released.releasedRuntimeArtifact, true);
    assert.equal(released.acknowledgedProjectionId, deleted.projectionId);
  }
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
    changes(changedLocationSource).replacements[pointer('sourceRevisions', 'i18n/messages.yaml')],
    changes(missingGlyphProjection).replacements[pointer('sourceRevisions', 'i18n/messages.yaml')],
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

  // Missing entrypoint still admits independent downstream font validation.
  patch([{ operation: 'replace', path: '/entrypoint', value: null }]);
  const noEntry = projection();
  assert.equal(noEntry.semanticValid, true);
  assert.equal(noEntry.entrypointConfigured, false);
  const noEntryAck = await send(
    workingValidationRequest('no-entrypoint', noEntry, changedLocationSource, true),
  );
  assert.equal(noEntryAck.status, 'ok', JSON.stringify(noEntryAck));
  assert.ok(noEntryAck.diagnostics.some((item) => item.code === 'localization.font_coverage'));

  // Retired full-domain DTOs must not be accepted under the unchanged V1.
  const legacy = workingValidationRequest('retired-shape', projection(), noEntry, true);
  delete legacy.changes;
  legacy.domains = {
    completeProject: 'unchanged',
    sourceRevisions: 'unchanged',
    overlays: 'unchanged',
    deletions: 'unchanged',
  };
  child.stdin.write(frames(Buffer.from(JSON.stringify(legacy))));
  const legacyResponse = await reply.next();
  assert.equal(legacyResponse.value.status, 'error');
  assert.equal(legacyResponse.value.acknowledgedProjectionId, null);
  assert.equal(
    (await send(workingValidationRequest('recover-current-shape', projection(null), null, true)))
      .status,
    'ok',
  );
  child.stdin.end(frame({ protocolVersion: 1, type: 'shutdown' }));
  assert.deepEqual(await exited, [0, null], stderr);
  assert.equal((await reply.next()).done, true);

  const oversized = Buffer.alloc(4);
  oversized.writeUInt32BE(WORKING_VALIDATION_MAX_REQUEST_BYTES + 1);
  const overflow = spawnSync(cli, args, { input: oversized });
  assert.equal(overflow.status, 2);
  const [overflowAck] = decodeResponses(overflow.stdout);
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
  assert.equal(decodeResponses(large.stdout)[0].status, 'ok');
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
    const requests = [
      { protocolVersion: 1, type: 'init', projectRoot, sessionId: 'spatial-witness' },
    ];
    let spatialBase = null;
    const project = (name, warmName) => {
      const offer = capture(spatialHandle, revision(), spatialBase?.projectionId ?? null);
      if (name) {
        requests.push(workingValidationRequest(name, offer, spatialBase, true));
        spatialBase = offer;
        if (warmName) {
          const warm = capture(spatialHandle, revision(), spatialBase.projectionId);
          requests.push(workingValidationRequest(warmName, warm, spatialBase, true));
          spatialBase = warm;
        }
      }
      return offer;
    };
    const edit = (patches) => {
      const changed = JSON.parse(native.patch(spatialHandle, revision(), JSON.stringify(patches)));
      assert.equal(changed.accepted, true, JSON.stringify(changed));
    };
    edit([{ operation: 'replace', path: '/rooms/hall/label', value: 'Dirty before init' }]);
    const partial = project('partial');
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
    // Skip the intervening bad projection, as the main-process coalescer will.
    project('later', 'same-error');
    edit([{ operation: 'remove', path: '/stages/layered/data/nodes/2' }]);
    project('repaired');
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
    const missingInclude = project('missing-include', 'retain-missing-include');
    assert.equal(missingInclude.semanticValid, true);
    const repairedShader = JSON.parse(
      native.stageShaderSource(spatialHandle, revision(), shaderPath, shaderSaved),
    );
    assert.equal(repairedShader.accepted, true, JSON.stringify(repairedShader));
    project('repair-include');
    edit([{ operation: 'replace', path: fontTranslationPath, value: missingGlyph }]);
    const fontInvalid = project('invalid-font', 'warm-invalid-font');
    assert.equal(fontInvalid.semanticValid, true);
    edit([{ operation: 'replace', path: fontTranslationPath, value: fontTranslation }]);
    const fontRepaired = project('repair-font');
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
    const maskInvalid = project('invalid-mask', 'warm-invalid-mask');
    assert.equal(maskInvalid.semanticValid, true);
    edit([
      {
        operation: 'replace',
        path: '/stages/layered/data/nodes/2/dropSurface/mask',
        value: { $ref: { collection: 'assets', id: 'white' } },
      },
    ]);
    const maskRepaired = project('repair-mask');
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
    const shadow = project('shadow-include', 'warm-shadow-include');
    assert.equal(shadow.semanticValid, true);
    const shadowRemoval = JSON.parse(
      native.stageShaderSource(spatialHandle, revision(), shadowPath, ''),
    );
    assert.equal(shadowRemoval.accepted, true, JSON.stringify(shadowRemoval));
    project('remove-shadow-include');
    edit([
      {
        operation: 'replace',
        path: '/stages/layered-pan/data/nodes/0/transform/position/0',
        value: 140,
      },
    ]);
    const transformed = project('transform');
    edit([{ operation: 'replace', path: '/assets/blue/label', value: 'Renamed Blue' }]);
    project('asset-label');
    edit([{ operation: 'replace', path: fontTranslationPath, value: missingGlyph }]);
    project('text-change');
    edit([{ operation: 'replace', path: fontTranslationPath, value: fontTranslation }]);
    project('text-restore');
    requests.push({ protocolVersion: 1, type: 'shutdown' });
    const run = spawnSync(cli, args, {
      input: Buffer.concat(requests.map(frame)),
      maxBuffer: WORKING_VALIDATION_MAX_RESPONSE_BYTES,
      timeout: 90000,
    });
    assert.equal(run.status, 0, run.stderr.toString());
    const acks = decodeResponses(run.stdout);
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
      // The invalid candidate cannot displace the last successful semantic
      // compilation. Restoring equivalent content reuses that exact wire.
      assert.equal(fixed.work.spatialCompilerReuses, 1);
      assert.equal(fixed.work.semanticCompilations, 0);
      assert.equal(missing.work.shaderCompileRuns, 1);
      // #795 includes shader sources in compiled semantic identity, since
      // reflection can alter model channel compatibility. A changed shader
      // must not inherit the previous spatial compilation proof.
      assert.equal(missing.work.spatialCompilerReuses, 0);
      assert.equal(missing.work.fontCoverageRuns, 0);
      assert.equal(retainedMissing.work.shaderCompileRuns, 0);
      assert.equal(retainedMissing.work.spatialCompilerReuses, 1);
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
      assert.equal(shadowed.work.spatialCompilerReuses, 0);
      assert.equal(shadowed.work.fontCoverageRuns, 0);
      assert.equal(shadowed.work.dropMaskInspections, 0);
      assert.equal(retainedShadow.work.shaderCompileRuns, 0);
      assert.equal(retainedShadow.work.spatialCompilerReuses, 1);
      // The shadow is itself a successful compilation, unlike an invalid
      // candidate. Removing it changes the currently retained generation.
      assert.equal(fixedShadow.work.spatialCompilerReuses, 0);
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
      const [, fallback] = decodeResponses(cold.stdout);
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

if (uiFixture) {
  const scratch = await mkdtemp(path.join(tmpdir(), 'nt-working-ui-test-'));
  const projectRoot = path.join(scratch, 'project');
  let uiHandle;
  let uiWorker;
  try {
    await cp(uiFixture, projectRoot, { recursive: true });
    uiHandle = native.open(projectRoot);
    const revision = () => JSON.parse(native.snapshot(uiHandle)).workingRevision;
    uiWorker = spawn(cli, args, { stdio: ['pipe', 'pipe', 'pipe'] });
    const exited = once(uiWorker, 'exit');
    let cancelledDuringExecution = false;
    const replies = responses(uiWorker.stdout, (event) => {
      if (event.requestId === 'cancel-ui-test' && event.testId === 'ui-probe') {
        cancelledDuringExecution = true;
        uiWorker.stdin.write(
          frame({ protocolVersion: 1, type: 'cancel', requestId: event.requestId }),
        );
      }
    });
    let stderr = '';
    uiWorker.stderr.on('data', (chunk) => (stderr += chunk));
    const send = async (request) => {
      uiWorker.stdin.write(frame(request));
      const { value, done } = await replies.next();
      assert.equal(done, false, stderr);
      assert.equal(value.status, 'ok', JSON.stringify(value));
      return value;
    };
    await send({ protocolVersion: 1, type: 'init', projectRoot, sessionId: 'ui-witness' });
    let base = null;
    const run = async (id, passed) => {
      const target = capture(uiHandle, revision(), base?.projectionId ?? null);
      const result = await send({
        ...workingValidationRequest(id, target, base, true),
        testOperation: { testId: 'ui-probe', execute: true },
      });
      assert.equal(result.testResult.status, 'executed', JSON.stringify(result));
      assert.equal(result.testResult.response.ok, true, JSON.stringify(result.testResult));
      assert.equal(
        result.testResult.response.report.passed,
        passed,
        JSON.stringify(result.testResult),
      );
      base = target;
      return result;
    };
    await run('saved-ui-test', true);
    const luaPath = 'records/layouts/ui-probe/layout.lua';
    const lua = await readFile(path.join(projectRoot, luaPath), 'utf8');
    const dirtyLua = JSON.parse(
      native.stageTextSource(uiHandle, revision(), luaPath, lua.replace('+ 1', '+ 2')),
    );
    assert.equal(dirtyLua.accepted, true, JSON.stringify(dirtyLua));
    await run('dirty-ui-lua', false);
    const changed = JSON.parse(
      native.patch(
        uiHandle,
        revision(),
        JSON.stringify([
          {
            operation: 'replace',
            path: '/tests/ui-probe/data/steps/2/expectations/0/property/value',
            value: 2,
          },
        ]),
      ),
    );
    assert.equal(changed.accepted, true, JSON.stringify(changed));
    const repaired = await run('dirty-ui-test', true);
    if (repaired.work) {
      assert.equal(repaired.work.semanticCompilations, 0);
      assert.equal(repaired.work.runtimeArtifactPreparations, 0);
    }
    assert.equal(await readFile(path.join(projectRoot, luaPath), 'utf8'), lua);
    const cancelledTarget = capture(uiHandle, revision(), base.projectionId);
    uiWorker.stdin.write(
      frame({
        ...workingValidationRequest('cancel-ui-test', cancelledTarget, base, true),
        testOperation: { testId: 'ui-probe', execute: true },
      }),
    );
    const cancelled = (await replies.next()).value;
    assert.equal(cancelledDuringExecution, true);
    assert.equal(cancelled.status, 'superseded', JSON.stringify(cancelled));
    assert.equal(cancelled.acknowledgedProjectionId, cancelledTarget.projectionId);
    assert.equal(cancelled.testResult, undefined);
    base = cancelledTarget;
    await run('after-cancelled-ui-test', true);
    uiWorker.stdin.end(frame({ protocolVersion: 1, type: 'shutdown' }));
    assert.equal((await exited)[0], 0);
    console.log('Retained UI Test execution used dirty Lua and Test-only edits.');
  } finally {
    uiWorker?.kill();
    if (uiHandle) native.close(uiHandle);
    await rm(scratch, { recursive: true, force: true });
  }
}
