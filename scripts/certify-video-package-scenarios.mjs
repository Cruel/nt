#!/usr/bin/env node
// #407 / #867: real CLI -> package -> player scenarios. Writes only temporary Projects.
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  assertToolExecutable,
  certifiedVideo,
  changeVideoSource,
  createVideoCertificationProject,
  editYaml,
  formatCertificationError,
  phaseError,
  resolveCertificationTools,
  runCliPackageExport,
} from './video-package-certification-fixture.mjs';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const usage = 'Usage: node scripts/certify-video-package-scenarios.mjs [--web] [--native] [--scenario <label>[,<label>...]]';

function parseArgs(argv) {
  let web = false;
  let native = false;
  const scenarios = [];
  for (let index = 0; index < argv.length; ++index) {
    const arg = argv[index];
    if (arg === '--web') {
      web = true;
    } else if (arg === '--native') {
      native = true;
    } else if (arg === '--scenario') {
      if (index + 1 >= argv.length) throw phaseError('setup', `--scenario requires a value. ${usage}`);
      for (const label of argv[++index].split(',').map((item) => item.trim()).filter(Boolean)) {
        scenarios.push(label);
      }
    } else {
      throw phaseError('setup', `Unknown argument '${arg}'. ${usage}`);
    }
  }
  return { web, native, scenarios };
}

const hash = (bytes) => createHash('sha256').update(bytes).digest('hex');
const save = async (p, obj) => fs.writeFile(p, JSON.stringify(obj, null, 2) + '\n');
const sourcePath = (dir) => path.join(dir, 'assets/video/opaque-colors.mp4');
const ffArgs = ['-hide_banner', '-loglevel', 'error', '-nostdin', '-y'];

function execPhase(phase, file, args, options = {}) {
  const { scenario, withStderr, ...spawnOptions } = options;
  const result = spawnSync(file, args, {
    encoding: 'utf8', maxBuffer: 128 * 1024 * 1024, timeout: 120_000, ...spawnOptions,
  });
  if (result.error || result.status !== 0) {
    const detail = (result.error?.message || result.stderr || result.stdout || result.status)
      .toString().slice(-6000);
    throw phaseError(phase, `${file} failed: ${detail}`, { scenario });
  }
  return withStderr ? result.stdout + result.stderr : result.stdout;
}

const work = await fs.mkdtemp(path.join(os.tmpdir(), 'nt407-package-cert-'));

try {
  const { web, native, scenarios: requestedScenarios } = parseArgs(process.argv.slice(2));
  const { cli, ffmpeg, player, webBuildDir } = resolveCertificationTools(repo);

  await assertToolExecutable(cli, 'NovelTea CLI');
  await assertToolExecutable(ffmpeg, 'Pinned FFmpeg');
  if (native) await assertToolExecutable(player, 'Native player');
  if (web) {
    try {
      await fs.access(path.join(webBuildDir, 'apps', 'player', 'player.wasm'));
    } catch (cause) {
      throw phaseError('setup', `Web player build is missing player.wasm under ${webBuildDir}`, { cause });
    }
  }

  const transcode = (dir, filename, filters, params, scenario) =>
    execPhase('setup', ffmpeg, [...ffArgs, '-i', sourcePath(dir), '-map', '0:v:0',
      '-an', '-vf', filters, ...params, path.join(dir, 'assets/video', filename)], { scenario });

  async function projectFor(label, sampling, modify) {
    const { dir, projectFile, animationFile } = await createVideoCertificationProject(work, label);
    await editYaml(animationFile, (animation) => {
      animation.data.motions[0].frameSampling = sampling;
    }, { scenario: label });
    if (modify) await modify({ dir, projectFile, animationFile });
    return dir;
  }

  const allSpecs = [
    { label: 'source', sampling: { mode: 'source' }, endpoint: 2000 },
    { label: 'target-30000-1001',
      sampling: { mode: 'target-fps', fps: { numerator: 30000, denominator: 1001 } },
      endpoint: 2000, frames: 60 },
    { label: 'retain-50', sampling: { mode: 'retain-percent', percent: 50 },
      endpoint: 2000, frames: 30 },
    { label: 'vfr-source', sampling: { mode: 'source' }, endpoint: 2000,
      modify: async ({ dir }) => {
        transcode(dir, 'vfr.webm', 'select=not(mod(n\\,7))',
          ['-fps_mode', 'vfr', '-c:v', 'libvpx-vp9', '-threads', '1'], 'vfr-source');
        await changeVideoSource(dir, 'vfr.webm', 'video/webm', '.webm', { scenario: 'vfr-source' });
      } },
    { label: 'upsample-10-to-24',
      sampling: { mode: 'target-fps', fps: { numerator: 24, denominator: 1 } },
      endpoint: 2000, frames: 48,
      modify: async ({ dir }) => {
        transcode(dir, 'ten.webm', 'fps=10',
          ['-fps_mode', 'cfr', '-c:v', 'libvpx-vp9', '-threads', '1'], 'upsample-10-to-24');
        await changeVideoSource(dir, 'ten.webm', 'video/webm', '.webm', { scenario: 'upsample-10-to-24' });
      } },
    { label: 'full-range', sampling: { mode: 'source' }, endpoint: 3000, frames: 90,
      modify: async ({ animationFile }) => {
        await editYaml(animationFile, (animation) => {
          animation.data.motions[0].sourceRange = { startMs: 0, endMs: 3000 };
        }, { scenario: 'full-range' });
      } },
    { label: 'locale-fr', sampling: { mode: 'source' }, endpoint: 2000,
      modify: async ({ projectFile }) => {
        await editYaml(projectFile, (project) => {
          project.export.runtime.localization.defaultLocale = 'fr';
        }, { scenario: 'locale-fr' });
      } },
    { label: 'source-revision', sampling: { mode: 'source' }, endpoint: 2000,
      modify: async ({ dir }) => {
        // The clip is solid color, so the edit rotates the colors to change every frame.
        transcode(dir, 'revised.mp4', 'colorchannelmixer=rr=0:rb=1:gg=0:gr=1:bb=0:bg=1', ['-c:v', 'mpeg4', '-q:v', '2'], 'source-revision');
        await changeVideoSource(dir, 'revised.mp4', 'video/mp4', '.mp4', { scenario: 'source-revision' });
      } },
    ...['smpte2084', 'arib-std-b67'].map((transfer) => ({
      label: 'hdr-' + transfer, sampling: { mode: 'source' }, endpoint: 2000,
      modify: async ({ dir }) => {
        const filters = [
          'format=yuv444p10le',
          'setparams=range=tv:color_primaries=bt709:color_trc=bt709:colorspace=bt709',
          'zscale=p=bt2020:t=' + transfer + ':m=bt2020nc:r=tv',
          'format=yuv422p10le',
          'setparams=range=tv:color_primaries=bt2020:color_trc=' + transfer + ':colorspace=bt2020nc',
        ].join(',');
        transcode(dir, 'hdr.mov', filters, ['-c:v', 'prores_ks', '-profile:v', '3',
          '-pix_fmt', 'yuv422p10le', '-color_primaries', 'bt2020',
          '-color_trc', transfer, '-colorspace', 'bt2020nc',
          '-color_range', 'tv', '-movflags', '+write_colr'], 'hdr-' + transfer);
        await changeVideoSource(dir, 'hdr.mov', 'video/quicktime', '.mov', { scenario: 'hdr-' + transfer });
      },
    })),
  ];

  const knownLabels = new Set(allSpecs.map((spec) => spec.label));
  for (const label of requestedScenarios) {
    if (!knownLabels.has(label)) {
      throw phaseError('setup', `Unknown scenario '${label}'. Available: ${[...knownLabels].join(', ')}`);
    }
  }
  const specs = requestedScenarios.length > 0
    ? allSpecs.filter((spec) => requestedScenarios.includes(spec.label))
    : allSpecs;

  function fromZip(archive, item, encoding = 'utf8', scenario) {
    return execPhase('package', 'unzip', ['-p', archive, item], { encoding, scenario });
  }

  async function nativeSmoke(archive, label) {
    const dir = path.join(work, label, 'native');
    await fs.mkdir(dir, { recursive: true });
    const bytes = await fs.readFile(archive);
    await fs.writeFile(path.join(dir, 'game.ntpkg'), bytes);
    await save(path.join(dir, 'player.json'), {
      format: 'noveltea.player-config', formatVersion: 1,
      displayName: 'NovelTea Video Certification',
      applicationId: 'org.noveltea.video-certification',
      saveNamespace: 'org.noveltea.video-certification',
      versionName: '1.0.0',
      package: { path: 'game.ntpkg', sha256: hash(bytes) }, capabilities: [],
      display: { referenceResolution: { width: 1920, height: 1080 },
        worldRasterPolicy: 'capped', barColor: '#000000' },
      accessibility: {
        uiScale: { enabled: true, minimum: 1, maximum: 2 },
        textScale: { enabled: true, minimum: 1, maximum: 2 },
      },
    });
    const log = execPhase('player', 'xvfb-run', ['-a', player, '--player-config', path.join(dir, 'player.json'),
      '--smoke-run-runtime'], {
      scenario: label,
      env: { ...process.env, SDL_AUDIODRIVER: 'dummy',
        NOVELTEA_PLAYER_SMOKE_FRAMES: '150',
        XDG_DATA_HOME: path.join(work, label, 'native-data') },
      timeout: 100_000,
      withStderr: true,
    });
    if (!log.includes('NOVELTEA_PLAYER_READY') ||
        !/\[video\] backend=(?:libvpx-vp9|nvdec-vp9|va-api-vp9)\b/u.test(log) ||
        !log.includes('frame limit reached: 150') ||
        !log.includes('shutdown complete')) {
      throw phaseError('player', `native player did not finish: ${log.slice(-4000)}`, { scenario: label });
    }
  }

  async function browserSmoke(archive, label) {
    execPhase('player', process.execPath, [path.join(repo, 'scripts/web-player-package-smoke.mjs'),
      '--build-dir', webBuildDir, '--video',
      '--start-via-title', '--package', archive], {
      scenario: label,
      cwd: repo, timeout: 110_000,
      env: { ...process.env,
        NOVELTEA_WEB_SMOKE_ANGLE_BACKEND: process.env.NOVELTEA_WEB_SMOKE_ANGLE_BACKEND || 'swiftshader',
        NOVELTEA_WEB_PLAYER_SMOKE_TIMEOUT_MS: '75000' },
    });
  }

  const reports = [];
  for (const { label, sampling, endpoint, frames: expectedFrames, modify } of specs) {
    const dir = await projectFor(label, sampling, modify);
    const archive = path.join(work, label, 'game.ntpkg');
    runCliPackageExport({ cli, ffmpeg, cwd: repo, projectDir: dir, archivePath: archive, scenario: label, timeout: 120_000 });
    const manifest = JSON.parse(fromZip(archive, 'assets/.prepared-media/manifest.json', 'utf8', label));
    const video = certifiedVideo(manifest);
    if (video?.representation !== 'opaque-vp9-webm') {
      throw phaseError('package', 'missing canonical VP9 representation', { scenario: label });
    }
    const durations = video.samples.map((s) => s.durationMs);
    if (!durations.length || durations.some((v) => !Number.isInteger(v) || v <= 0) ||
        durations.reduce((a, b) => a + b, 0) < endpoint) {
      throw phaseError('package', 'invalid samples or endpoint', { scenario: label });
    }
    const contentHash = hash(fromZip(archive, video.browserVideo.path, 'buffer', label));
    if (label === 'target-30000-1001') {
      const repeatedArchive = path.join(work, label, 'game-repeated.ntpkg');
      runCliPackageExport({ cli, ffmpeg, cwd: repo, projectDir: dir, archivePath: repeatedArchive, scenario: label, timeout: 120_000 });
      if (fromZip(archive, 'assets/.prepared-media/manifest.json', 'utf8', label) !==
            fromZip(repeatedArchive, 'assets/.prepared-media/manifest.json', 'utf8', label) ||
          contentHash !== hash(fromZip(repeatedArchive, video.browserVideo.path, 'buffer', label))) {
        throw phaseError('package', 'Rational FPS re-export produced non-deterministic prepared media.', { scenario: label });
      }
    }
    if (web) await browserSmoke(archive, label);
    if (native) await nativeSmoke(archive, label);
    const report = { label, frames: durations.length, endpointMs: endpoint, hash: contentHash.slice(0, 16) };
    reports.push({ ...report, fullHash: contentHash, preparedIdentity: video.contentHash });
    process.stdout.write(JSON.stringify(report) + '\n');
  }

  const found = (name) => reports.find((item) => item.label === name);
  if (found('source') && found('locale-fr') && found('source').fullHash !== found('locale-fr').fullHash) {
    throw phaseError('package', 'Changing export locale changed unchanged source video.', { scenario: 'locale-fr' });
  }
  if (found('source') && found('source-revision') &&
      (found('source').preparedIdentity === found('source-revision').preparedIdentity ||
       found('source').fullHash === found('source-revision').fullHash)) {
    throw phaseError('package', 'Edited source reused the previous prepared media.', { scenario: 'source-revision' });
  }

  if (requestedScenarios.length === 0) {
    const broken = await projectFor('corrupt-media', { mode: 'source' }, async ({ dir }) => {
      await fs.writeFile(sourcePath(dir), Buffer.from('not a video container'));
      await changeVideoSource(dir, 'opaque-colors.mp4', 'video/mp4', '.mp4', { scenario: 'corrupt-media' });
    });
    const failedArchive = path.join(work, 'corrupt-media', 'should-not-publish.ntpkg');
    const failure = spawnSync(cli, [
      '--no-daemon', '--json', '--project', broken, 'package', 'export',
      '--output', failedArchive, '--allow-localization-warnings',
    ], {
      cwd: repo,
      env: { ...process.env, NOVELTEA_FFMPEG: ffmpeg },
      encoding: 'utf8',
      maxBuffer: 128 * 1024 * 1024,
      timeout: 120_000,
    });
    let rejected;
    try {
      rejected = JSON.parse(failure.stdout);
    } catch (cause) {
      throw phaseError('setup', `Corrupt-media check did not return JSON diagnostics: ${(failure.stderr || failure.stdout || '').slice(-2000)}`, {
        scenario: 'corrupt-media',
        cause,
      });
    }
    if (failure.status === 0 || rejected.success ||
        !rejected.diagnostics.some((diagnostic) =>
          diagnostic.code === 'runtime-artifact.physical-preparation.failed' &&
          diagnostic.message.includes('FFmpeg video preparation failed') &&
          diagnostic.severity === 'error')) {
      throw phaseError('encoder', 'Corrupt source was not rejected with the typed video-preparation diagnostic.', {
        scenario: 'corrupt-media',
      });
    }
    try {
      await fs.stat(failedArchive);
      throw phaseError('package', 'Corrupt source published a partial runtime package.', { scenario: 'corrupt-media' });
    } catch (error) {
      if (error.code !== 'ENOENT') throw error;
    }
    console.log('VIDEO_PACKAGE_CORRUPT_SOURCE_REJECTED');
  }
  console.log('VIDEO_PACKAGE_CERTIFICATION_PASSED cases=' + reports.length +
    ' web=' + web + ' native=' + native);
} catch (error) {
  console.error(formatCertificationError(error));
  process.exitCode = 1;
} finally {
  await fs.rm(work, { recursive: true, force: true });
}
