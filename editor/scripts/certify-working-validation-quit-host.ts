import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { app } from 'electron';
import { createNativeEditorQuitDrain } from '../src/main/services/native-editor-quit-drain';
import { NativeWorkingValidationWorker } from '../src/main/services/native-working-validation-worker';
import type { AdmittedWorkingValidationOffer } from '../src/shared/working-validation-worker-contract';

const root = process.env.NOVELTEA_QUIT_CERT_ROOT!;
const marker = path.join(root, 'child-pid');
app.setPath('userData', path.join(root, 'user-data'));
// A real framed child that acknowledges initialization, then stalls a
// downstream pass and ignores EOF/TERM on Unix. Quit must reap it.
const child = String.raw`
const fs = require('node:fs');
process.on('SIGTERM', () => {});
let bytes = Buffer.alloc(0);
let parts = [];
process.stdin.on('data', chunk => {
  bytes = Buffer.concat([bytes, chunk]);
  while (bytes.length >= 4 && bytes.length >= 4 + (bytes.readUInt32BE() & 0x7fffffff)) {
    const word = bytes.readUInt32BE();
    const size = word & 0x7fffffff;
    parts.push(bytes.subarray(4, size + 4));
    bytes = bytes.subarray(size + 4);
    if (word & 0x80000000) continue;
    const request = JSON.parse(Buffer.concat(parts));
    parts = [];
    if (request.type === 'init') {
      const payload = Buffer.from(JSON.stringify({
        protocolVersion: 1, requestId: '', status: 'ok',
        acknowledgedProjectionId: null, diagnostics: [],
      }));
      const header = Buffer.alloc(4);
      header.writeUInt32BE(payload.length);
      process.stdout.write(Buffer.concat([header, payload]));
    } else {
      fs.writeFileSync(process.argv[1], String(process.pid));
      setInterval(() => {}, 1000);
    }
  }
});
`;
const worker = new NativeWorkingValidationWorker(root, 'quit-certification', {
  executable: process.env.NOVELTEA_QUIT_CERT_NODE!,
  args: ['-e', child, marker],
});
const projection: AdmittedWorkingValidationOffer = {
  status: 'ok',
  baseProjectionId: null,
  workingRevision: 1,
  projectionId: 'quit',
  semanticValid: true,
  entrypointConfigured: true,
  sourceWatchEpoch: 0,
  payload: new TextEncoder().encode('{"replacements":{},"removals":[]}'),
};
let pid = 0;
let drains = 0;
let failure: unknown;
const guard = createNativeEditorQuitDrain(
  async () => {
    drains++;
    await worker.close();
  },
  () => app.quit(),
  (error) => {
    failure = error;
  },
);
app.on('before-quit', (event) => {
  guard(event);
});
app.on('will-quit', () => {
  assert.ifError(failure);
  assert.equal(drains, 1);
  assert.ok(pid > 0);
  assert.throws(() => process.kill(pid, 0), { code: 'ESRCH' });
  writeFileSync(path.join(root, 'quit-proof.json'), JSON.stringify({ pid, drains }));
});
void app
  .whenReady()
  .then(async () => {
    void worker.validate(async () => projection, true).catch(() => undefined);
    const deadline = Date.now() + 10_000;
    while (!pid && Date.now() < deadline) {
      try {
        pid = Number(readFileSync(marker, 'utf8'));
      } catch {
        /* wait for actual child */
      }
      if (!pid) await new Promise((resolve) => setTimeout(resolve, 20));
    }
    assert.ok(pid > 0, 'Downstream child did not receive a validation request');
    app.quit();
    app.quit(); // repeated quit attempts must not bypass the existing drain
  })
  .catch(async (error) => {
    console.error(error);
    await worker.close();
    app.exit(1);
  });
