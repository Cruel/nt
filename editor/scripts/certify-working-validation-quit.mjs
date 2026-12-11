import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { createRequire, isBuiltin } from 'node:module';
import os from 'node:os';
import path from 'node:path';
import { build } from 'vite';
import { editorRoot } from './editor-distribution-lib.mjs';

const require = createRequire(path.join(editorRoot, 'package.json'));
const electron = require('electron');
const root = await mkdtemp(path.join(os.tmpdir(), 'noveltea-validation-quit-'));
try {
  const output = await build({
    root: editorRoot,
    configFile: false,
    logLevel: 'error',
    build: {
      write: false,
      minify: false,
      lib: {
        entry: path.join(editorRoot, 'scripts/certify-working-validation-quit-host.ts'),
        formats: ['cjs'],
      },
      rollupOptions: {
        external: (id) => isBuiltin(id) || id === 'electron',
      },
    },
  });
  const chunks = (
    Array.isArray(output) ? output.flatMap((item) => item.output) : output.output
  ).filter((item) => item.type === 'chunk');
  assert.equal(chunks.length, 1);
  const host = path.join(root, 'host.cjs');
  await writeFile(host, chunks[0].code);
  const env = {
    ...process.env,
    NOVELTEA_QUIT_CERT_ROOT: root,
    NOVELTEA_QUIT_CERT_NODE: process.execPath,
  };
  delete env.ELECTRON_RUN_AS_NODE;
  const result = spawnSync(electron, [host, '--disable-gpu', '--no-sandbox'], {
    cwd: editorRoot,
    env,
    encoding: 'utf8',
    timeout: 30_000,
  });
  assert.equal(result.status, 0, result.error?.message ?? result.stderr);
  const proof = JSON.parse(await readFile(path.join(root, 'quit-proof.json'), 'utf8'));
  assert.equal(proof.drains, 1);
  assert.throws(() => process.kill(proof.pid, 0), { code: 'ESRCH' });
  console.log('Electron before-quit drained and reaped the working validation child.');
} finally {
  await rm(root, { recursive: true, force: true });
}
