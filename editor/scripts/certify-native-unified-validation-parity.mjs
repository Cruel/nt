// #747: main-process controller + real Node addon + persistent CLI worker.
// The independently saved oracle is never used as the editor's working tree.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { createRequire, isBuiltin } from 'node:module';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { build } from 'vite';

const editor = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const repository = path.dirname(editor);
const sharpEntry = createRequire(path.join(editor, 'package.json')).resolve('sharp');
const cli = path.resolve(
  process.env.NOVELTEA_CLI ||
    path.join(repository, 'build/linux-debug/tools/editor_tool/native-cli/noveltea'),
);
const addon = path.resolve(
  process.env.NOVELTEA_AUTHORING_NODE_ADDON ||
    path.join(repository, 'build/linux-debug/tools/project_authoring/noveltea-authoring-node.node'),
);
const scratch = await mkdtemp(
  path.join(process.platform === 'darwin' ? '/tmp' : os.tmpdir(), 'nt747-'),
);
try {
  const output = await build({
    root: editor,
    configFile: false,
    logLevel: 'error',
    // Sharp resolves its native binary relative to its installed ESM entry.
    // Bundling it into a temporary CJS host removes import.meta.url and
    // breaks loading before any validation can run.
    plugins: [
      {
        name: 'external-native-sharp',
        enforce: 'pre',
        resolveId(id) {
          if (id === 'sharp') return { id: sharpEntry, external: true };
        },
      },
    ],
    build: {
      write: false,
      minify: false,
      lib: {
        entry: path.join(editor, 'scripts/certify-native-unified-validation-parity-host.ts'),
        formats: ['cjs'],
      },
      rollupOptions: {
        external: (id) => isBuiltin(id) || id === 'electron',
        output: { codeSplitting: false },
      },
    },
  });
  const chunks = (
    Array.isArray(output) ? output.flatMap((item) => item.output) : output.output
  ).filter((item) => item.type === 'chunk');
  assert.equal(chunks.length, 1);
  const host = path.join(scratch, 'host.cjs');
  await writeFile(host, chunks[0].code);
  const env = {
    ...process.env,
    NOVELTEA_CLI: cli,
    NOVELTEA_CLI_CERTIFICATION: '1',
    NOVELTEA_CLI_CERTIFICATION_DAEMON_ID: 'nt747-' + process.pid,
    NOVELTEA_CLI_CERTIFICATION_DAEMON_RUNTIME_ROOT: path.join(scratch, 'd'),
    NOVELTEA_CLI_CERTIFICATION_IDLE_QUIET_MS: '300',
    NOVELTEA_VALIDATION_WORK_PROFILE: '1',
  };
  delete env.NOVELTEA_NO_DAEMON;
  // Trace only the editor-owned CLI subprocesses, not the independent saved
  // oracle or daemon. Merely comparing lock contents cannot prove that the
  // working worker never attempted to acquire a saved writer lease.
  if (process.platform === 'linux') {
    const tracer = spawnSync('strace', ['-V'], { encoding: 'utf8' });
    assert.equal(tracer.status, 0, 'Linux certification requires strace');
    const wrapper = path.join(scratch, 'trace-working-cli');
    await writeFile(
      wrapper,
      '#!/bin/sh\nexec strace -ff -e trace=open,openat,openat2,creat,flock,fcntl -o "$NOVELTEA_CERT_TRACE" "$NOVELTEA_CERT_REAL_CLI" "$@"\n',
      { mode: 0o700 },
    );
    env.NOVELTEA_CLI = wrapper;
    env.NOVELTEA_CERT_REAL_CLI = cli;
    env.NOVELTEA_CERT_TRACE = path.join(scratch, 'working-trace');
  }
  try {
    const result = spawnSync(process.execPath, [host, scratch, repository, cli, addon], {
      cwd: editor,
      env,
      encoding: 'utf8',
      timeout: 900_000,
      maxBuffer: 16 * 1024 * 1024,
    });
    console.log(result.stdout.trim());
    assert.equal(result.status, 0, result.error?.message ?? result.stderr);
    if (process.platform === 'linux') {
      const traces = (await readdir(scratch)).filter((name) => name.startsWith('working-trace.'));
      assert.ok(traces.length > 0, 'No working subprocess syscall evidence');
      for (const trace of traces) {
        const operations = await readFile(path.join(scratch, trace), 'utf8');
        assert.doesNotMatch(operations, /native-clean-writer\.lock.*(?:O_CREAT|O_WRONLY|O_RDWR)/u);
      }
      console.log('Working subprocesses never opened a saved writer lease for writing.');
    }
  } finally {
    const stop = spawnSync(cli, ['--json', 'daemon', 'stop'], { env, timeout: 20_000 });
    assert.equal(stop.status, 0, stop.stderr?.toString());
  }
  // The framed protocol witness requests counters explicitly. Keep it as a
  // separate process so the editor controller remains a production caller.
  const counters = spawnSync(
    process.execPath,
    [
      path.join(editor, 'scripts/certify-working-validation-worker.mjs'),
      cli,
      addon,
      path.join(editor, 'src/renderer/test/fixtures/project-compiler-cli/minimal-project'),
      path.join(repository, 'tests/projects/spatial-reference-a'),
    ],
    {
      cwd: editor,
      env: { ...process.env, NOVELTEA_REQUIRE_WORK_COUNTERS: '1' },
      encoding: 'utf8',
      timeout: 180_000,
      maxBuffer: 8 * 1024 * 1024,
    },
  );
  console.log(counters.stdout.trim());
  assert.equal(counters.status, 0, counters.error?.message ?? counters.stderr);
} finally {
  await rm(scratch, { recursive: true, force: true });
}
