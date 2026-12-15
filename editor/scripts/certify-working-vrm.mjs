// The #820/#830/#831 boundary: native export requirements and prepared Model
// cache reuse must agree without importing the same VRM on a profile change.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { once } from 'node:events';
import { cp, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { tmpdir } from 'node:os';
import path from 'node:path';
import {
  workingValidationAckSchema,
  workingValidationOfferSchema,
  workingValidationRequestParts,
  WORKING_VALIDATION_MAX_RESPONSE_BYTES,
} from '../src/shared/working-validation-worker-contract.ts';

const [cli, addon, fixture, python, generator] = process.argv.slice(2).map((p) => path.resolve(p));
assert.ok(cli && addon && fixture && python && generator);
const native = createRequire(import.meta.url)(addon);
const scratch = await mkdtemp(path.join(tmpdir(), 'nt-working-vrm-'));
const root = path.join(scratch, 'project');
let handle;
let worker;
try {
  await cp(fixture, root, {
    recursive: true,
    filter: (file) => !path.relative(fixture, file).split(path.sep).includes('.noveltea'),
  });
  const generated = spawnSync(python, [generator, scratch], { encoding: 'utf8' });
  assert.equal(generated.status, 0, generated.stderr);
  const importModel = (file) => {
    const imported = spawnSync(
      cli,
      ['--json', '--no-daemon', '--project', root, 'asset', 'import', path.join(scratch, file)],
      { encoding: 'utf8', timeout: 60000 },
    );
    assert.equal(imported.status, 0, imported.stderr + imported.stdout);
    return JSON.parse(imported.stdout).assets[0].assetId;
  };
  const avatar = importModel('avatar.vrm');
  importModel('animation.vrma'); // Unreachable animation must not add Ozz.
  await writeFile(
    path.join(root, 'records/stages/vrm-world.yaml'),
    `id: vrm-world
label: VRM World
data:
  space: world-3d
  nodes:
    - id: camera
      transform: {position: [0, 0, 6]}
      camera: {projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100}
    - id: avatar
      model: {asset: ${avatar}}
`,
  );
  const room = path.join(root, 'records/rooms/hall.yaml');
  await writeFile(
    room,
    (await readFile(room, 'utf8')).replace(
      '  stages:\n',
      '  stages:\n    - {slotId: vrm, stage: vrm-world}\n',
    ),
  );
  handle = native.open(root);
  worker = spawn(cli, ['__editor-native', 'working-validation-worker'], {
    stdio: ['pipe', 'pipe', 'pipe'],
  });
  const exited = once(worker, 'exit');
  let stderr = '';
  worker.stderr.on('data', (chunk) => (stderr += chunk));
  async function* replies() {
    let pending = Buffer.alloc(0);
    for await (const chunk of worker.stdout) {
      pending = Buffer.concat([pending, chunk]);
      while (pending.length >= 4) {
        const size = pending.readUInt32BE();
        assert.ok(size > 0 && size <= WORKING_VALIDATION_MAX_RESPONSE_BYTES);
        if (pending.length < size + 4) break;
        const response = workingValidationAckSchema.parse(
          JSON.parse(pending.subarray(4, size + 4)),
        );
        pending = pending.subarray(size + 4);
        yield response;
      }
    }
    assert.equal(pending.length, 0);
  }
  const reply = replies();
  const writeFrame = (body) => {
    const header = Buffer.alloc(4);
    header.writeUInt32BE(body.length);
    worker.stdin.write(Buffer.concat([header, body]));
  };
  const exchange = async (body) => {
    writeFrame(body);
    const next = await reply.next();
    assert.equal(next.done, false, stderr);
    assert.equal(next.value.status, 'ok', JSON.stringify(next.value));
    return next.value;
  };
  await exchange(
    Buffer.from(
      JSON.stringify({
        protocolVersion: 1,
        type: 'init',
        projectRoot: root,
        sessionId: 'vrm-witness',
      }),
    ),
  );
  let base = null;
  const revision = () => JSON.parse(native.snapshot(handle)).workingRevision;
  const request = async (id, runtime, assessment) => {
    const offer = native.workingValidationGeneration(handle, revision(), base);
    const projection = workingValidationOfferSchema.parse({
      ...JSON.parse(offer.metadata),
      payload: offer.payload,
    });
    assert.equal(projection.status, 'ok');
    const result = await exchange(
      Buffer.concat(
        workingValidationRequestParts(
          id,
          projection,
          true,
          undefined,
          false,
          runtime,
          undefined,
          assessment,
        ),
      ),
    );
    assert.equal(result.acknowledgedProjectionId, projection.projectionId);
    base = projection.projectionId;
    return result;
  };
  const assessment = await request('assess', undefined, { profileId: null });
  assert.equal(assessment.exportAssessment.status, 'prepared', JSON.stringify(assessment));
  const features = assessment.exportAssessment.summary.requiredFeatures;
  assert.ok(
    features.includes('model-3d') && features.includes('model-3d-vrm'),
    JSON.stringify(features),
  );
  assert.ok(!features.includes('model-3d-ozz'), JSON.stringify(features));
  const play = async (id, options) => {
    const result = await request(id, options);
    const lease = result.runtimeArtifact;
    assert.equal(lease.status, 'prepared', JSON.stringify(lease));
    const findings = JSON.parse(await readFile(lease.diagnosticsPath, 'utf8'));
    const attribution = findings.filter((item) => item.code === 'model.vrm_attribution');
    assert.equal(attribution.length, 1, JSON.stringify(findings));
    assert.match(attribution[0].message, /Procedural Avatar.*NovelTea/);
    const manifest = JSON.parse(await readFile(lease.manifestPath, 'utf8'));
    const payload = manifest.files.find(
      (file) => file.runtimePath === `assets/.prepared-models/${avatar}/model.ntpm`,
    );
    assert.ok(payload);
    return { result, lease, attribution, payload };
  };
  const options = { shaderVariant: 'glsl-330', previewLocale: null };
  const cold = await play('cold', options);
  assert.equal(cold.result.work.runtimeModelImports, 1);
  const warm = await play('warm', { ...options, previewLocale: '__noveltea_pseudo__' });
  assert.equal(warm.result.work.runtimeModelImports, 0);
  assert.equal(warm.result.work.runtimeModelCacheHits, 1);
  assert.deepEqual(warm.attribution, cold.attribution);
  assert.equal(warm.payload.sha256, cold.payload.sha256);
  for (const { lease } of [cold, warm]) {
    const released = await exchange(
      Buffer.from(
        JSON.stringify({
          protocolVersion: 1,
          type: 'releaseRuntimeArtifact',
          requestId: lease.leaseId,
          leaseId: lease.leaseId,
        }),
      ),
    );
    assert.equal(released.releasedRuntimeArtifact, true);
  }
  writeFrame(Buffer.from(JSON.stringify({ protocolVersion: 1, type: 'shutdown' })));
  worker.stdin.end();
  assert.equal((await exited)[0], 0, stderr);
  console.log('Native VRM export feature summary and retained Model attribution verified.');
} finally {
  if (worker && worker.exitCode === null && worker.signalCode === null) {
    const stopped = once(worker, 'exit');
    worker.kill();
    await stopped;
  }
  if (handle) native.close(handle);
  await rm(scratch, { recursive: true, force: true });
}
