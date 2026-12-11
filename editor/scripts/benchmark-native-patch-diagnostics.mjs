// #669: compare exact aggregate diagnostic publication with a known generation.
// Uses disposable Feature Lab copies; unresolved RML stylesheets are real,
// non-fatal native warnings with distinct messages and physical locations.
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { cp, mkdir, mkdtemp, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { performance } from 'node:perf_hooks';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const addon = path.resolve(
  process.argv[2] ?? path.join(root, 'build/native-authoring-host/noveltea-authoring-node.node'),
);
const binding = createRequire(import.meta.url)(addon);
const counts = (process.argv[3] ?? '0,500,5000').split(',').map(Number);
assert.ok(counts.every((count) => Number.isSafeInteger(count) && count >= 0));
const temp = await mkdtemp(path.join(os.tmpdir(), 'noveltea-patch-diagnostics-'));
const owner = 'stages/diag-bench';
const rml = 'records/layouts/counter-fragment/layout.rml';
const results = [];
try {
  for (const count of counts) {
    const project = path.join(temp, String(count));
    await cp(path.join(root, 'tests/projects/feature-lab'), project, {
      recursive: true,
      filter: (file) => !file.split(path.sep).includes('.noveltea'),
    });
    await mkdir(path.join(project, 'records/stages'), { recursive: true });
    await writeFile(
      path.join(project, 'records/stages/diag-bench.yaml'),
      'id: diag-bench\nlabel: Benchmark\ndata:\n  space: world-3d\n  nodes:\n    - id: camera\n      camera:\n        projection: perspective-3d\n    - id: box\n      transform:\n        position: [0, 0, 0]\n      mesh:\n        primitive: box\n',
    );
    const warnings =
      Array.from(
        { length: count },
        (_, i) => `<link type="text/rcss" href="absent-${i}.rcss"/>`,
      ).join('\n') + '\n<div>Counter</div>\n';
    await writeFile(path.join(project, rml), warnings);
    const handle = binding.open(project);
    try {
      const inspected = JSON.parse(binding.inspect(handle, owner));
      assert.equal(inspected.accepted, true, inspected.error);
      let revision = inspected.snapshot.workingRevision;
      let index = 0;
      const patch = (known) => {
        const operations = JSON.stringify([
          {
            operation: 'replace',
            path: '/' + owner + '/data/nodes/1/transform/position',
            value: [++index, 2, 3],
          },
        ]);
        const start = performance.now();
        const raw =
          known === undefined
            ? binding.patch(handle, revision, operations)
            : binding.patch(handle, revision, operations, '{}', '{}', known);
        const ms = performance.now() - start;
        const ack = JSON.parse(raw);
        assert.equal(ack.accepted, true, ack.error);
        assert.equal(ack.projectValid, true, JSON.stringify(ack.projectDiagnostics));
        assert.equal(ack.baseWorkingRevision, revision);
        revision = ack.workingRevision;
        return { ack, bytes: Buffer.byteLength(raw), ms };
      };
      const first = patch();
      const entries = first.ack.projectDiagnostics;
      const generation = first.ack.diagnosticsGeneration;
      assert.equal(
        entries.filter((issue) => issue.code === 'authoring.rml.external_stylesheet_unresolved')
          .length,
        count,
      );
      const unchanged = [];
      const full = [];
      for (let i = 0; i < 25; ++i) {
        const known = patch(generation);
        assert.equal(known.ack.projectDiagnostics, null);
        assert.equal(known.ack.diagnosticsGeneration, generation);
        assert.deepEqual(known.ack.diagnosticsAdded, []);
        assert.deepEqual(known.ack.diagnosticsRemoved, []);
        // A caller with no matching proof must receive the complete exact list.
        const unknown = patch(0);
        assert.deepEqual(unknown.ack.projectDiagnostics, entries);
        assert.equal(unknown.ack.diagnosticsGeneration, generation);
        if (i >= 5) {
          unchanged.push(known);
          full.push(unknown);
        }
      }
      assert.deepEqual(JSON.parse(binding.snapshot(handle)).diagnostics, entries);
      if (count) {
        // Only physical positions change; logical identity is unchanged.
        const staged = JSON.parse(binding.stageTextSource(handle, revision, rml, '\n' + warnings));
        assert.equal(staged.accepted, true, staged.error);
        revision = staged.snapshot.workingRevision;
        const changed = patch(generation).ack;
        assert.ok(changed.diagnosticsGeneration > generation);
        assert.notEqual(changed.projectDiagnostics, null);
        const shifted = changed.projectDiagnostics.filter(
          (issue) => issue.code === 'authoring.rml.external_stylesheet_unresolved',
        );
        const original = entries.filter(
          (issue) => issue.code === 'authoring.rml.external_stylesheet_unresolved',
        );
        assert.deepEqual(
          shifted,
          original.map((issue) => ({ ...issue, line: issue.line + 1 })),
        );
        assert.deepEqual(
          changed.projectDiagnostics,
          JSON.parse(binding.snapshot(handle)).diagnostics,
        );
        assert.equal(patch(changed.diagnosticsGeneration).ack.projectDiagnostics, null);
      }
      const summary = (samples) => {
        const times = samples.map((sample) => sample.ms).sort((a, b) => a - b);
        return {
          p95Ms: times[Math.ceil(times.length * 0.95) - 1],
          maxBytes: Math.max(...samples.map((sample) => sample.bytes)),
        };
      };
      results.push({ warnings: count, unchanged: summary(unchanged), full: summary(full) });
    } finally {
      binding.close(handle);
    }
  }
  console.log(JSON.stringify(results, null, 2));
} finally {
  await rm(temp, { recursive: true, force: true });
}
