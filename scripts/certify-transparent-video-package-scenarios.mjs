#!/usr/bin/env node
// #409 / #867: temporary alpha-bearing MOV -> actual CLI package -> native/Web player.
// Never changes the in-tree Feature Lab source fixture.
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  assertToolExecutable,
  changeVideoSource,
  createVideoCertificationProject,
  formatCertificationError,
  phaseError,
  resolveCertificationTools,
  runCliPackageExport,
} from './video-package-certification-fixture.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const usage = 'Usage: node scripts/certify-transparent-video-package-scenarios.mjs [--native] [--web] [--package-only]';

function parseArgs(argv) {
  const allowed = new Set(['--native', '--web', '--package-only']);
  for (const arg of argv) {
    if (!allowed.has(arg)) {
      throw phaseError('setup', `Unknown argument '${arg}'. ${usage}`);
    }
  }
  const browser = argv.includes('--web');
  const native = argv.includes('--native');
  const packageOnly = argv.includes('--package-only');
  if (!browser && !native && !packageOnly) {
    throw phaseError('setup', `Pass --native, --web, or --package-only. ${usage}`);
  }
  return { browser, native, packageOnly };
}

const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');

function execPhase(phase, file, args, options = {}) {
  const { withStderr, ...spawnOptions } = options;
  const result = spawnSync(file, args, {
    encoding: 'utf8', maxBuffer: 128 * 1024 * 1024, timeout: 180_000, ...spawnOptions,
  });
  if (result.error || result.status !== 0) {
    const detail = (result.error?.message || result.stderr || result.stdout || result.status)
      .toString().slice(-7000);
    throw phaseError(phase, `${file} failed: ${detail}`, { scenario: 'alpha' });
  }
  return withStderr ? result.stdout + result.stderr : result.stdout;
}

const work = await fs.mkdtemp(path.join(os.tmpdir(), 'noveltea-409-package-'));

try {
  const { browser, native } = parseArgs(process.argv.slice(2));
  const { cli, ffmpeg, player, webBuildDir } = resolveCertificationTools(root);

  await assertToolExecutable(cli, 'NovelTea CLI', { scenario: 'alpha' });
  await assertToolExecutable(ffmpeg, 'Pinned FFmpeg', { scenario: 'alpha' });
  if (native) await assertToolExecutable(player, 'Native player', { scenario: 'alpha' });
  if (browser) {
    try {
      await fs.access(path.join(webBuildDir, 'apps', 'player', 'player.wasm'));
    } catch (cause) {
      throw phaseError('setup', `Web player build is missing player.wasm under ${webBuildDir}`, {
        scenario: 'alpha',
        cause,
      });
    }
  }

  const fromPackage = (pkg, file, encoding = 'utf8') =>
    execPhase('package', 'unzip', ['-p', pkg, file], { encoding });

  const { dir: project } = await createVideoCertificationProject(work, 'alpha');

  const alphaSource = 'assets/video/transparent-colors.mov';
  const input = path.join(project, 'assets/video/opaque-colors.mp4');
  const output = path.join(project, alphaSource);
  execPhase('setup', ffmpeg, [
    '-hide_banner', '-loglevel', 'error', '-nostdin', '-y', '-i', input,
    '-an', '-vf',
    "format=yuva444p,geq=lum='lum(X,Y)':cb='cb(X,Y)':cr='cr(X,Y)':a='if(lt(Y,8),if(lt(mod(N,30),15),0,255),if(lt(X,32),0,if(lt(X,64),128,255)))'",
    '-c:v', 'prores_ks', '-profile:v', '4444', '-pix_fmt', 'yuva444p10le',
    '-alpha_bits', '16', '-threads', '2', output,
  ]);
  await changeVideoSource(project, 'transparent-colors.mov', 'video/quicktime', '.mov', { scenario: 'alpha' });

  const archive = path.join(work, 'transparent.ntpkg');
  runCliPackageExport({ cli, ffmpeg, cwd: root, projectDir: project, archivePath: archive, scenario: 'alpha', timeout: 180_000 });

  const manifest = JSON.parse(fromPackage(archive, 'assets/.prepared-media/manifest.json'));
  if (manifest.videos.length !== 1) {
    throw phaseError('package', 'Expected one prepared Video: ' + JSON.stringify(manifest), { scenario: 'alpha' });
  }
  const video = manifest.videos[0];
  const alphaPath = video.alphaWebp?.path;
  if (!alphaPath || !alphaPath.endsWith('/alpha.webp') || !video.browserVideo.path.endsWith('/opaque.webm')) {
    throw phaseError('package', 'Compiled transparent video is missing its paired WebP: ' + JSON.stringify(video), {
      scenario: 'alpha',
    });
  }
  const alpha = Buffer.from(fromPackage(archive, alphaPath, 'buffer'));
  if (alpha.toString('ascii', 0, 4) !== 'RIFF' || alpha.length < 40 ||
      !alpha.includes(Buffer.from('ANIM')) || !alpha.includes(Buffer.from('ANMF'))) {
    throw phaseError('package', 'Packaged alpha WebP must be an animated, lossless RIFF stream.', { scenario: 'alpha' });
  }
  const durations = video.samples.map((sample) => sample.durationMs);
  if (!durations.length || durations.reduce((sum, value) => sum + value, 0) < 2000) {
    throw phaseError('package', 'Source color/alpha timeline is shorter than expected.', { scenario: 'alpha' });
  }
  console.log('ALPHA_PACKAGE_OK frames=' + durations.length + ' webpBytes=' + alpha.length +
              ' packageBytes=' + (await fs.stat(archive)).size);

  if (native) {
    const staged = path.join(work, 'native');
    await fs.mkdir(staged);
    await fs.copyFile(archive, path.join(staged, 'game.ntpkg'));
    await fs.writeFile(path.join(staged, 'player.json'), JSON.stringify({
      format: 'noveltea.player-config', formatVersion: 1,
      displayName: 'Alpha Video Player', applicationId: 'org.noveltea.alpha',
      saveNamespace: 'org.noveltea.alpha', versionName: '1.0.0',
      package: { path: 'game.ntpkg', sha256: sha(await fs.readFile(archive)) },
      capabilities: [],
      display: { referenceResolution: { width: 1920, height: 1080 },
        worldRasterPolicy: 'capped', barColor: '#000000' },
      accessibility: { uiScale: { enabled: true, minimum: 1, maximum: 2 },
        textScale: { enabled: true, minimum: 1, maximum: 2 } },
    }));
    const log = execPhase('player', 'xvfb-run', ['-a', player, '--player-config', path.join(staged, 'player.json'),
      '--smoke-run-runtime'], {
      cwd: root, timeout: 130_000,
      withStderr: true,
      env: { ...process.env, SDL_AUDIODRIVER: 'dummy',
        XDG_DATA_HOME: path.join(work, 'native-data'), NOVELTEA_PLAYER_SMOKE_FRAMES: '150' },
    });
    if (!log.includes('NOVELTEA_PLAYER_READY') || !log.includes('frame limit reached')) {
      throw phaseError('player', 'Native packaged alpha playback did not complete: ' + log.slice(-4500), {
        scenario: 'alpha',
      });
    }
    console.log('ALPHA_NATIVE_PLAYER_OK');
  }
  if (browser) {
    execPhase('player', process.execPath, [path.join(root, 'scripts/web-player-package-smoke.mjs'),
      '--build-dir', webBuildDir, '--package', archive,
      '--video', '--alpha', '--start-via-title'], {
      cwd: root, timeout: 150_000,
      env: { ...process.env, NOVELTEA_WEB_PLAYER_SMOKE_TIMEOUT_MS: '110000',
        NOVELTEA_WEB_SMOKE_ANGLE_BACKEND:
          process.env.NOVELTEA_WEB_SMOKE_ANGLE_BACKEND || 'swiftshader' },
    });
    console.log('ALPHA_WEB_PLAYER_OK');
  }
} catch (error) {
  console.error(formatCertificationError(error));
  process.exitCode = 1;
} finally {
  if (!process.env.NOVELTEA_KEEP_ALPHA_PACKAGE_FIXTURE)
    await fs.rm(work, { recursive: true, force: true });
  else
    console.log('ALPHA_PACKAGE_FIXTURE=' + work);
}
