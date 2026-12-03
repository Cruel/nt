import { spawn } from 'node:child_process';
import { cp, mkdir, mkdtemp, readFile, readdir, rm, stat, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import process from 'node:process';
import { fileURLToPath } from 'node:url';

import { distributionRoot, pathExists } from './editor-distribution-lib.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const pointerPath = path.join(distributionRoot, 'latest-package.json');
const executable = process.argv[2]
  ? path.resolve(process.argv[2])
  : JSON.parse(await readFile(pointerPath, 'utf8')).executable;
if (!(await pathExists(executable))) {
  throw new Error(`Packaged Electron executable not found: ${executable}`);
}

const displayMode = process.env.NOVELTEA_FIELD_BENCHMARK_DISPLAY ?? 'xvfb';
if (!['xvfb', 'physical'].includes(displayMode)) {
  throw new Error('NOVELTEA_FIELD_BENCHMARK_DISPLAY must be xvfb or physical.');
}
if (
  process.platform === 'linux' &&
  displayMode === 'physical' &&
  !process.env.DISPLAY &&
  !process.env.WAYLAND_DISPLAY
) {
  throw new Error('A running graphical desktop is required for the physical-display benchmark.');
}

const scratch = await mkdtemp(path.join(os.tmpdir(), 'noveltea-field-benchmark-'));
const project = path.join(scratch, 'feature-lab');
const marker = 'NOVELTEA_FIELD_BENCHMARK_RESULT=';

async function killTree(child) {
  if (child.exitCode !== null || child.signalCode !== null) return;
  if (process.platform === 'win32') {
    await new Promise((resolve) => {
      const killer = spawn('taskkill', ['/PID', String(child.pid), '/T', '/F'], {
        windowsHide: true,
        stdio: 'ignore',
      });
      killer.once('error', resolve);
      killer.once('exit', resolve);
    });
  } else {
    try {
      process.kill(-child.pid, 'SIGKILL');
    } catch (error) {
      if (error?.code !== 'ESRCH') throw error;
    }
  }
}

try {
  const fixture = path.join(root, 'tests/projects/feature-lab');
  if (!(await stat(fixture)).isDirectory())
    throw new Error('Feature Lab source fixture not found.');
  await cp(fixture, project, {
    recursive: true,
    filter: (file) => !file.split(path.sep).includes('.noveltea'),
  });
  if (process.env.NOVELTEA_FIELD_BENCHMARK_STAGE === '1') {
    const stageDir = path.join(project, 'records/stages');
    await mkdir(stageDir, { recursive: true });
    const stage = (id) => `id: ${id}
label: ${id}
data:
  space: world-3d
  nodes:
    - id: camera
      camera: {projection: perspective-3d, fovDeg: 60, near: 1, far: 20}
    - id: box
      transform: {position: [0, 0, -4]}
      mesh: {primitive: plane, size: [2, 2, 1]}
    - id: other
      transform: {position: [-2, 0, -4]}
      mesh: {primitive: plane, size: [0.5, 0.5, 1]}
  outputs:
    - camera: {compositionInstances: [], terminal: [camera]}
      target: {kind: viewport}
`;
    await writeFile(path.join(stageDir, 'patch-benchmark.yaml'), stage('patch-benchmark'));
    const physical = (
      await readdir(path.join(project, 'records'), { recursive: true, withFileTypes: true })
    ).filter((entry) => entry.isFile() && entry.name.endsWith('.yaml')).length;
    const count = Number(process.env.NOVELTEA_FIELD_BENCHMARK_RECORDS ?? physical);
    if (!Number.isSafeInteger(count) || count < physical)
      throw new Error('Invalid benchmark record count');
    for (let i = 0; i < count - physical; i++)
      await writeFile(path.join(stageDir, 'patch-extra-' + i + '.yaml'), stage('patch-extra-' + i));
    console.log('[stage-fixture]', JSON.stringify({ physicalRecords: count }));
  }

  const useXvfb = process.platform === 'linux' && displayMode === 'xvfb';
  const args = [
    '--noveltea-field-benchmark',
    // Disposable profiles must not trigger desktop keyring initialization.
    ...(process.platform === 'linux' ? ['--password-store=basic'] : []),
    ...(useXvfb ? ['--disable-gpu', '--ozone-platform=x11'] : []),
    `--user-data-dir=${path.join(scratch, 'user-data')}`,
    '--no-sandbox',
  ];
  const command = useXvfb ? 'dbus-run-session' : executable;
  const commandArgs = useXvfb ? ['--', 'xvfb-run', '-a', executable, ...args] : args;
  async function run(crashPhase = '') {
    const child = spawn(command, commandArgs, {
      cwd: scratch,
      env: {
        ...process.env,
        NOVELTEA_FIELD_BENCHMARK_PROJECT: project,
        NOVELTEA_FIELD_BENCHMARK_PROFILE: path.join(scratch, 'profile'),
        NOVELTEA_FIELD_BENCHMARK_DISPLAY: useXvfb ? 'xvfb' : 'physical',
        NOVELTEA_FIELD_BENCHMARK_CRASH_PHASE: crashPhase,
        ...(useXvfb ? { GDK_BACKEND: 'x11' } : {}),
      },
      stdio: ['ignore', 'pipe', 'pipe'],
      detached: process.platform !== 'win32',
      windowsHide: true,
    });
    let report;
    let crashRequested = false;
    for (const stream of [child.stdout, child.stderr]) {
      stream.setEncoding('utf8');
      let pending = '';
      stream.on('data', (chunk) => {
        pending += chunk;
        const lines = pending.split(/\r?\n/);
        pending = lines.pop() ?? '';
        for (const line of lines) {
          if (line.startsWith(marker)) {
            report = JSON.parse(line.slice(marker.length));
            process.stdout.write(line + '\n');
            if (
              crashPhase === 'prepare' &&
              report.success &&
              report.stage?.certification?.crashRecoveryPrepared
            ) {
              crashRequested = true;
              void killTree(child);
            }
          } else if (
            process.env.NOVELTEA_PROJECT_EDIT_PROFILE === '1' &&
            line.startsWith('[project-edit-profile] ')
          ) {
            process.stdout.write(line + '\n');
          }
        }
      });
    }
    let timedOut = false;
    const timeout = setTimeout(() => {
      timedOut = true;
      void killTree(child);
    }, 240_000);
    let status;
    try {
      status = await new Promise((resolve, reject) => {
        child.once('error', reject);
        child.once('close', (code, signal) => resolve({ code, signal }));
      });
    } finally {
      clearTimeout(timeout);
    }
    const { code, signal } = status;
    if (!report) {
      throw new Error(
        `Packaged benchmark produced no result (exit=${code}, signal=${signal}, timedOut=${timedOut}).`,
      );
    }
    if (
      !report.success ||
      timedOut ||
      (crashPhase === 'prepare' ? !crashRequested || code === 0 : code !== 0)
    )
      throw new Error(`Packaged benchmark failed: ${JSON.stringify(report)}`);
    console.log('[packaged-field-benchmark]', JSON.stringify(report, null, 2));
    return report;
  }
  if (process.env.NOVELTEA_FIELD_BENCHMARK_STAGE_CERTIFY === '1') {
    if (process.env.NOVELTEA_FIELD_BENCHMARK_STAGE !== '1')
      throw new Error('Stage certification requires Stage benchmark mode.');
    await run('prepare');
    const recovered = await run('recover');
    if (!recovered.recoveredAfterCrash) throw new Error('Missing crash recovery witness.');
  } else {
    await run();
  }
} finally {
  await rm(scratch, { recursive: true, force: true, maxRetries: 8, retryDelay: 250 });
}
