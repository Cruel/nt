import { strict as assert } from 'node:assert';
import fs from 'node:fs/promises';
import { createRequire } from 'node:module';
import os from 'node:os';
import path from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import {
  assertToolExecutable,
  CertificationPhaseError,
  classifyCliExportError,
  computeSampledFramingRegions,
  configureNeutralInlineStageCamera,
  createVideoCertificationProject,
  findStageNodeByPath,
  formatCertificationError,
  phaseError,
  resolveCertificationTools,
} from './video-package-certification-fixture.mjs';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const { parse } = createRequire(path.join(repo, 'editor/package.json'))('yaml');

test('createVideoCertificationProject normalizes the active inline Stage camera without modifying Feature Lab on disk', async () => {
  const checkedInRoomPath = path.join(repo, 'tests/projects/feature-lab/records/rooms/world-composition.yaml');
  const beforeCheckedIn = await fs.readFile(checkedInRoomPath, 'utf8');
  const work = await fs.mkdtemp(path.join(os.tmpdir(), 'nt867-fixture-test-'));
  try {
    const { dir, projectFile, roomFile, camera } = await createVideoCertificationProject(work, 'opaque-check');
    assert.equal(path.dirname(roomFile), path.join(dir, 'records/rooms'));
    assert.deepEqual(camera.cameraPath, ['camera']);
    assert.equal(camera.nodeId, 'camera');
    assert.deepEqual(camera.position, [0, 0, 0]);
    assert.deepEqual(camera.rotationDeg, [0, 0, 0]);
    assert.equal(camera.zoom, 1);
    assert.deepEqual(camera.referenceSize, [2400, 1350]);

    const project = parse(await fs.readFile(projectFile, 'utf8'));
    assert.deepEqual(project.entrypoint, { kind: 'room', id: 'world-composition' });
    assert.deepEqual(project.settings.ui.systemLayouts, {});

    const room = parse(await fs.readFile(roomFile, 'utf8'));
    assert.equal(room.data.presentationSpace, undefined);
    const stageNodes = room.data.stages[0].inline.nodes;
    const activeCamera = findStageNodeByPath(stageNodes, ['camera']);
    assert.ok(activeCamera, 'active viewport camera node should exist');
    assert.deepEqual(activeCamera.transform.position, [0, 0, 0]);
    assert.deepEqual(activeCamera.transform.rotationDeg, [0, 0, 0]);
    assert.equal(activeCamera.camera.projection, 'canvas-2d');
    assert.equal(activeCamera.camera.zoom, 1);
    assert.deepEqual(activeCamera.camera.referenceSize, [2400, 1350]);
    assert.deepEqual(activeCamera.camera.containment, { x: 0, y: 0, width: 2400, height: 1350 });

    // Sibling cameras on the inline Stage remain intact.
    assert.equal(findStageNodeByPath(stageNodes, ['wide'])?.camera?.zoom, 0.8);
    assert.equal(findStageNodeByPath(stageNodes, ['detail'])?.camera?.zoom, 1.6);

    // Sampled framing region for video-gameplay matches the Web player smoke probe coordinates.
    const framing = computeSampledFramingRegions(room);
    assert.ok(framing.videoGameplay.x0 <= 0.65 && framing.videoGameplay.x1 >= 0.724,
      `expected video-gameplay x range to cover alpha/opaque probes: ${JSON.stringify(framing.videoGameplay)}`);
    assert.ok(framing.videoGameplay.y0 <= 0.415 && framing.videoGameplay.y1 >= 0.415,
      `expected video-gameplay y range to cover y=0.415: ${JSON.stringify(framing.videoGameplay)}`);
    assert.equal(framing.probesInsidePanel.opaque, true);
    assert.equal(framing.probesInsidePanel.alphaClear, true);
    assert.equal(framing.probesInsidePanel.alphaHalf, true);
    assert.equal(framing.probesInsidePanel.alphaFull, true);

    const afterCheckedIn = await fs.readFile(checkedInRoomPath, 'utf8');
    assert.equal(afterCheckedIn, beforeCheckedIn, 'checked-in Feature Lab Room must remain intact');
  } finally {
    await fs.rm(work, { recursive: true, force: true });
  }
});

test('configureNeutralInlineStageCamera fails with a setup phase error on stale or malformed Room contracts', () => {
  const staleRoom = {
    data: {
      presentationSpace: {
        defaultView: { center: { x: 1200, y: 675 }, zoom: 1.15, rotationDegrees: 4 },
      },
    },
  };
  assert.throws(
    () => configureNeutralInlineStageCamera(staleRoom),
    (error) => error instanceof CertificationPhaseError && error.phase === 'setup',
  );

  const missingViewportOutput = {
    data: {
      stages: [{ inline: { nodes: [{ id: 'camera', camera: { projection: 'canvas-2d', zoom: 1.15 } }], outputs: [] } }],
    },
  };
  assert.throws(
    () => configureNeutralInlineStageCamera(missingViewportOutput),
    (error) => error instanceof CertificationPhaseError && error.phase === 'setup',
  );

  const nonCanvasCamera = {
    data: {
      stages: [{
        inline: {
          nodes: [{ id: 'camera', camera: { projection: 'perspective-3d' } }],
          outputs: [{ camera: { compositionInstances: [], terminal: ['camera'] }, target: { kind: 'viewport' } }],
        },
      }],
    },
  };
  assert.throws(
    () => configureNeutralInlineStageCamera(nonCanvasCamera),
    (error) => error instanceof CertificationPhaseError && error.phase === 'setup',
  );
});

test('classifyCliExportError separates setup failures from encoder failures', () => {
  const encoderError = classifyCliExportError({
    success: false,
    diagnostics: [{
      code: 'runtime-artifact.physical-preparation.failed',
      severity: 'error',
      message: 'FFmpeg video preparation failed for opaque-colors',
    }],
  }, '', { scenario: 'corrupt-media' });
  assert.ok(encoderError instanceof CertificationPhaseError);
  assert.equal(encoderError.phase, 'encoder');
  assert.equal(encoderError.scenario, 'corrupt-media');

  const setupError = classifyCliExportError({
    success: false,
    diagnostics: [{
      code: 'authoring.room.invalid',
      severity: 'error',
      message: 'Unknown field presentationSpace on Room world-composition',
    }],
  }, '', { scenario: 'source' });
  assert.ok(setupError instanceof CertificationPhaseError);
  assert.equal(setupError.phase, 'setup');
  assert.equal(setupError.scenario, 'source');
});

test('assertToolExecutable and formatCertificationError surface setup, encoder, package, and player phases distinctly', async () => {
  await assert.rejects(
    () => assertToolExecutable('/nonexistent/noveltea-cli', 'NovelTea CLI', { scenario: 'source' }),
    (error) => error instanceof CertificationPhaseError && error.phase === 'setup' && error.scenario === 'source',
  );

  assert.match(
    formatCertificationError(phaseError('setup', 'missing fixture', { scenario: 'source' })),
    /^CERTIFICATION_FAILURE phase=setup scenario=source:/,
  );
  assert.match(
    formatCertificationError(phaseError('encoder', 'ffmpeg failed', { scenario: 'alpha' })),
    /^CERTIFICATION_FAILURE phase=encoder scenario=alpha:/,
  );
  assert.match(
    formatCertificationError(phaseError('player', 'native player exited early', { scenario: 'alpha' })),
    /^CERTIFICATION_FAILURE phase=player scenario=alpha:/,
  );

  const previousCli = process.env.NOVELTEA_CLI;
  const previousFfmpeg = process.env.NOVELTEA_FFMPEG;
  try {
    process.env.NOVELTEA_CLI = '/tmp/custom-cli/noveltea';
    delete process.env.NOVELTEA_FFMPEG;
    const tools = resolveCertificationTools('/tmp/repo');
    assert.equal(tools.cli, '/tmp/custom-cli/noveltea');
    assert.equal(tools.ffmpeg, '/tmp/custom-cli/tools/ffmpeg/bin/ffmpeg');
  } finally {
    if (previousCli === undefined) delete process.env.NOVELTEA_CLI;
    else process.env.NOVELTEA_CLI = previousCli;
    if (previousFfmpeg === undefined) delete process.env.NOVELTEA_FFMPEG;
    else process.env.NOVELTEA_FFMPEG = previousFfmpeg;
  }
});
