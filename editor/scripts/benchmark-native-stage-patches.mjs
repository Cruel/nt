// Reproducible #670 patch and #672 resident graph benchmark. Copy Feature Lab and supplement
// it with independent, valid Stage records; never modify the checked-in fixture.
// Run on an idle host with the Release addon and optionally
// NOVELTEA_AUTHORING_PROFILE=1 for native work counters on stderr.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { createRequire } from 'node:module';
import { cp, mkdir, mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { performance } from 'node:perf_hooks';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const addon = path.resolve(
  process.argv[2] ?? path.join(root, 'build/native-authoring-host/noveltea-authoring-node.node'),
);
const recordCounts = (process.argv[3] ?? '500,5000').split(',').map(Number);
const additionalInspected = Number(process.argv[4] ?? 12);
const workload = process.argv[5] ?? 'stage-transform';
assert.ok(['stage-transform', 'room-label'].includes(workload));
assert.ok(recordCounts.every((n) => Number.isSafeInteger(n) && n > 0));
assert.ok(Number.isSafeInteger(additionalInspected) && additionalInspected >= 0);
const binding = createRequire(import.meta.url)(addon);
const temporary = await mkdtemp(path.join(os.tmpdir(), 'noveltea-stage-patches-'));
const stageOwner = 'stages/patch-benchmark';
const owner = workload === 'stage-transform' ? stageOwner : 'rooms/properties-and-traits';
const pointer =
  '/' + owner + (workload === 'stage-transform' ? '/data/nodes/1/transform/position' : '/label');

function stage(id) {
  return `id: ${id}
label: Patch benchmark ${id}
data:
  space: world-3d
  nodes:
    - id: camera
      camera:
        projection: perspective-3d
    - id: box
      transform:
        position: [0, 0, 0]
      mesh:
        primitive: box
`;
}

function accept(text) {
  const result = JSON.parse(text);
  assert.equal(result.accepted, true, result.error);
  return result;
}

function quantile(sorted, p) {
  return sorted[Math.ceil(sorted.length * p) - 1];
}

async function measure(count) {
  const project = path.join(temporary, 'feature-lab-' + count);
  await cp(path.join(root, 'tests/projects/feature-lab'), project, {
    recursive: true,
    filter: (file) => !file.split(path.sep).includes('.noveltea'),
  });
  const base = (
    await readdir(path.join(project, 'records'), {
      recursive: true,
      withFileTypes: true,
    })
  ).filter((entry) => entry.isFile() && entry.name.endsWith('.yaml')).length;
  const directory = path.join(project, 'records/stages');
  await mkdir(directory, { recursive: true });
  await writeFile(path.join(directory, 'patch-benchmark.yaml'), stage('patch-benchmark'));
  const extra = count - base - 1;
  assert.ok(extra >= additionalInspected, 'Need sufficient synthetic independent owners.');
  for (let start = 0; start < extra; start += 64) {
    await Promise.all(
      Array.from({ length: Math.min(64, extra - start) }, (_, i) => {
        const id = 'patch-extra-' + (start + i);
        return writeFile(path.join(directory, id + '.yaml'), stage(id));
      }),
    );
  }

  const started = performance.now();
  const handle = binding.open(project);
  try {
    const opened = JSON.parse(binding.snapshot(handle));
    assert.equal(opened.valid, true, JSON.stringify(opened.diagnostics));
    const admitted = accept(binding.inspect(handle, owner));
    let revision = admitted.snapshot.workingRevision;
    for (let i = 0; i < additionalInspected; i++) {
      const record = accept(binding.inspect(handle, 'stages/patch-extra-' + i));
      revision = record.snapshot.workingRevision;
    }
    const openAndInspectMs = performance.now() - started;
    const initialRawGraph = binding.semanticGraph(handle, revision);
    const initialGraph = JSON.parse(initialRawGraph);
    assert.equal(initialGraph.mode, 'full');
    // Independently time verbatim full replies at the same working revision.
    // Do not include JSON parsing in the native query measurement.
    const fullGraphTimes = [];
    for (let i = 0; i < 55; i++) {
      const start = performance.now();
      const raw = binding.semanticGraph(handle, revision);
      const elapsed = performance.now() - start;
      assert.equal(raw, initialRawGraph);
      if (i >= 5) fullGraphTimes.push(elapsed);
    }
    fullGraphTimes.sort((a, b) => a - b);
    let graphGeneration = initialGraph.graphGeneration;
    const times = [];
    const graphTimes = [];
    const bytes = [];
    let last;
    const sourcePath = path.join(project, 'records', owner + '.yaml');
    const original = await readFile(sourcePath, 'utf8');
    const baselineValue =
      workload === 'stage-transform'
        ? [0, 0, 0]
        : admitted.snapshot.recordSnapshots[owner].source.label;
    const cpuStarted = process.cpuUsage();
    const memoryBefore = process.memoryUsage().rss;
    for (let i = 0; i < 55; i++) {
      const patchStarted = performance.now();
      const raw = binding.patch(
        handle,
        revision,
        JSON.stringify([
          {
            operation: 'replace',
            path: pointer,
            value: workload === 'stage-transform' ? [i + 1, 2, 3] : 'Patch benchmark label ' + i,
          },
        ]),
      );
      const ack = accept(raw);
      const elapsed = performance.now() - patchStarted;
      assert.equal(ack.baseWorkingRevision, revision);
      assert.equal(ack.workingRevision, revision + 1);
      assert.deepEqual(ack.affectedRecords, [owner]);
      assert.deepEqual(Object.keys(ack.affectedSnapshots), [owner]);
      assert.equal('snapshot' in ack, false);
      assert.equal(ack.projectDirty, true);
      assert.equal(ack.projectValid, true, JSON.stringify(ack.projectDiagnostics));
      assert.ok(Number.isSafeInteger(ack.graphProof.graphGeneration), 'Missing native graph proof');
      const graphStarted = performance.now();
      const graph = JSON.parse(binding.semanticGraph(handle, ack.workingRevision, graphGeneration));
      const graphElapsed = performance.now() - graphStarted;
      assert.equal(graph.graphGeneration, ack.graphProof.graphGeneration);
      assert.equal(graph.workingRevision, ack.workingRevision);
      if (workload === 'stage-transform') {
        assert.equal(graph.mode, 'unchanged');
        assert.equal(graph.graphGeneration, graphGeneration);
        assert.equal('nodes' in graph, false);
      } else {
        assert.equal(graph.mode, 'delta');
        assert.equal(graph.baseGraphGeneration, graphGeneration);
        assert.ok(graph.graphGeneration > graphGeneration);
      }
      graphGeneration = graph.graphGeneration;
      revision = ack.workingRevision;
      last = ack;
      if (i >= 5) {
        times.push(elapsed);
        graphTimes.push(graphElapsed);
        bytes.push(Buffer.byteLength(raw));
      }
    }
    const cpu = process.cpuUsage(cpuStarted);
    const memoryAfter = process.memoryUsage().rss;
    times.sort((a, b) => a - b);
    graphTimes.sort((a, b) => a - b);
    const fresh = JSON.parse(binding.snapshot(handle));
    assert.deepEqual(last.affectedSnapshots[owner], fresh.recordSnapshots[owner]);
    assert.deepEqual(last.projectDiagnostics, fresh.diagnostics);
    assert.equal(last.projectValid, fresh.valid);
    assert.equal(last.projectDirty, fresh.dirty);
    const undone = accept(
      binding.patch(
        handle,
        revision,
        JSON.stringify([{ operation: 'replace', path: pointer, value: baselineValue }]),
      ),
    );
    assert.equal(undone.projectDirty, false, 'Undo last dirty owner must clean Project.');
    assert.equal(await readFile(sourcePath, 'utf8'), original);
    return {
      physicalRecords: count,
      admittedRecords: additionalInspected + 1,
      openAndInspectMs,
      warmSamples: times.length,
      p50Ms: quantile(times, 0.5),
      p95Ms: quantile(times, 0.95),
      graphQueryP95Ms: quantile(graphTimes, 0.95),
      cachedFullGraphQueryP95Ms: quantile(fullGraphTimes, 0.95),
      maxMs: times.at(-1),
      maxAckBytes: Math.max(...bytes),
      measuredBatchCpuMs: (cpu.user + cpu.system) / 1000,
      measuredBatchRssDeltaBytes: memoryAfter - memoryBefore,
      fullSnapshotParity: true,
    };
  } finally {
    binding.close(handle);
  }
}

try {
  const results = [];
  for (const count of recordCounts) results.push(await measure(count));
  console.log(
    JSON.stringify(
      {
        addonSha256: createHash('sha256')
          .update(await readFile(addon))
          .digest('hex'),
        host: { platform: process.platform, arch: process.arch, node: process.version },
        workload,
        results,
      },
      null,
      2,
    ),
  );
} finally {
  await rm(temporary, { recursive: true, force: true });
}
