#!/usr/bin/env node

import { createHash } from 'node:crypto';
import { createReadStream } from 'node:fs';
import fs from 'node:fs/promises';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import process from 'node:process';
import { fileURLToPath } from 'node:url';
import { certifyProfilePersistence } from './web-player-profile-witness.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

function parseArgs(argv) {
  const options = { buildDir: 'build/web-debug' };
  for (let index = 0; index < argv.length; ++index) {
    if (argv[index] === '--build-dir') {
      if (index + 1 >= argv.length) throw new Error('--build-dir requires a value');
      options.buildDir = argv[++index];
    } else if (argv[index] === '--package') {
      if (index + 1 >= argv.length) throw new Error('--package requires a value');
      options.packagePath = path.resolve(argv[++index]);
    } else if (argv[index] === '--video') {
      options.video = true;
    } else if (argv[index] === '--alpha') {
      options.alpha = true;
    } else if (argv[index] === '--start-via-title') {
      options.startViaTitle = true;
    } else if (argv[index] === '--imgui') {
      options.imgui = true;
    } else if (argv[index] === '--profile-persistence') {
      options.profilePersistence = true;
    } else if (argv[index] === '--fixture-d-textures') {
      if (index + 1 >= argv.length) throw new Error('--fixture-d-textures requires an output directory');
      options.fixtureDTextures = path.resolve(argv[++index]);
    } else if (argv[index] === '--fixture-g-icons') {
      if (index + 1 >= argv.length) throw new Error('--fixture-g-icons requires an output directory');
      options.fixtureGIcons = path.resolve(argv[++index]);
    } else {
      throw new Error(`unknown argument: ${argv[index]}`);
    }
  }
  if (options.startViaTitle && !options.video) throw new Error('--start-via-title requires --video');
  if (options.alpha && !options.video) throw new Error('--alpha requires --video');
  if (options.imgui && options.video) throw new Error('--imgui and --video are separate smoke modes');
  if (options.profilePersistence && (!options.packagePath || options.video || options.imgui ||
      options.startViaTitle || options.fixtureDTextures || options.fixtureGIcons))
    throw new Error('--profile-persistence requires its authored fixture package and is a separate smoke mode');
  if (options.fixtureDTextures && (!options.packagePath || options.video || options.imgui || options.startViaTitle))
    throw new Error('--fixture-d-textures requires an explicit package and is a separate Debug player mode');
  if (options.fixtureGIcons && (!options.packagePath || options.video || options.imgui ||
      options.startViaTitle || options.fixtureDTextures))
    throw new Error('--fixture-g-icons requires its explicit startup package and is a separate player mode');
  options.buildDir = path.resolve(root, options.buildDir);
  return options;
}

function contentType(filePath) {
  switch (path.extname(filePath)) {
    case '.html': return 'text/html; charset=utf-8';
    case '.js': return 'text/javascript; charset=utf-8';
    case '.wasm': return 'application/wasm';
    case '.json': return 'application/json; charset=utf-8';
    default: return 'application/octet-stream';
  }
}

const options = parseArgs(process.argv.slice(2));
const startupTimeoutMs = Math.max(
  1,
  Number.parseInt(process.env.NOVELTEA_WEB_PLAYER_SMOKE_TIMEOUT_MS || '120000', 10) || 120000,
);
const playerRoot = path.join(options.buildDir, 'apps', 'player');
const packageSource = options.packagePath || path.join(
  options.buildDir,
  'runtime-assets',
  'project',
  'projects',
  'runtime_presentation_package.ntpkg',
);
const stage = await fs.mkdtemp(path.join(os.tmpdir(), 'noveltea-web-player-smoke-'));
const required = ['player.html', 'player.js', 'player.wasm', 'player.data'];
const fileHash = async (file) => {
  const hash = createHash('sha256');
  for await (const chunk of createReadStream(file)) hash.update(chunk);
  return hash.digest('hex');
};

try {
  for (const file of required) {
    await fs.copyFile(path.join(playerRoot, file), path.join(stage, file));
  }
  const packageBytes = await fs.readFile(packageSource);
  await fs.writeFile(path.join(stage, 'game.ntpkg'), packageBytes);
  const checksum = createHash('sha256').update(packageBytes).digest('hex');
  const config = {
    format: 'noveltea.player-config',
    formatVersion: 1,
    displayName: 'NovelTea Web Package Smoke',
    applicationId: 'org.noveltea.web-package-smoke',
    saveNamespace: 'org.noveltea.web-package-smoke',
    versionName: '1.0.0',
    package: {
      path: 'game.ntpkg',
      sha256: checksum,
    },
    capabilities: [],
    display: {
      referenceResolution: { width: 1920, height: 1080 },
      worldRasterPolicy: 'capped',
      barColor: '#000000',
    },
    accessibility: {
      uiScale: { enabled: true, minimum: 1, maximum: 2 },
      textScale: { enabled: true, minimum: 1, maximum: 2 },
    },
  };
  await fs.writeFile(path.join(stage, 'player.json'), `${JSON.stringify(config)}\n`);

  const requests = new Map();
  const server = http.createServer(async (request, response) => {
    response.setHeader('Cross-Origin-Opener-Policy', 'same-origin');
    response.setHeader('Cross-Origin-Embedder-Policy', 'require-corp');
    response.setHeader('Cross-Origin-Resource-Policy', 'same-origin');
    const requestUrl = new URL(request.url || '/', 'http://localhost');
    const relative = decodeURIComponent(requestUrl.pathname).replace(/^\/+/, '') || 'player.html';
    requests.set(`/${relative}`, (requests.get(`/${relative}`) || 0) + 1);
    const filePath = path.normalize(path.join(stage, relative));
    if (!filePath.startsWith(stage + path.sep)) {
      response.writeHead(403);
      response.end('forbidden');
      return;
    }
    try {
      const body = await fs.readFile(filePath);
      response.writeHead(200, {
        'content-type': contentType(filePath),
        'content-length': body.byteLength,
        'cache-control': 'no-store',
      });
      response.end(body);
    } catch {
      response.writeHead(404);
      response.end('not found');
    }
  });
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  const address = server.address();
  if (!address || typeof address === 'string') throw new Error('smoke server failed to bind');

  const { chromium } = await import('playwright');
  const browser = await chromium.launch({
    headless: true,
    args: ['--autoplay-policy=no-user-gesture-required',
      ...(process.env.NOVELTEA_WEB_SMOKE_ANGLE_BACKEND
        ? ['--use-gl=angle', `--use-angle=${process.env.NOVELTEA_WEB_SMOKE_ANGLE_BACKEND}`] : []),
      ...(process.env.NOVELTEA_WEB_SMOKE_ANGLE_BACKEND === 'swiftshader'
        ? ['--enable-unsafe-swiftshader'] : [])],
  });
  try {
    const page = await browser.newPage({
      viewport: options.fixtureDTextures || options.fixtureGIcons
        ? { width: 1280, height: 720 } : { width: 960, height: 540 },
      deviceScaleFactor: 1,
    });
    const pageErrors = [];
    const consoleErrors = [];
    const profileErrors = [];
    page.on('pageerror', (error) => pageErrors.push(String(error)));
    page.on('crash', () => pageErrors.push('Browser page crashed'));
    page.on('console', (message) => {
      const line = message.text();
      const nativeFailure = /(?:^|\n)(?:ERROR|CRITICAL|FATAL):|player\.web_storage_sync_failed|Aborted\(|Uncaught|RuntimeError|player_bootstrap|startup failed|initialization failed/i.test(line);
      if (message.type() === 'error' || (options.profilePersistence && nativeFailure))
        consoleErrors.push(line);
      if (options.profilePersistence) {
        // Emscripten routes ordinary native stderr logs through console.error.
        // Judge those by native severity, but still reject actual JS errors.
        // The unfinalized template deliberately has no target license index.
        const optional404 = /404 \(Not Found\)/.test(line) &&
          /\/(?:assets\/system\/licenses\/index\.json|favicon\.ico)(?:$|[?#])/.test(message.location().url);
        const nativeLog = /^(?:\[[^\]\n]+\]|(?:DEBUG|INFO|WARNING):)/.test(line);
        if (nativeFailure || (message.type() === 'error' && !optional404 && !nativeLog &&
            !line.includes('AudioContext was not allowed')))
          profileErrors.push(line);
      }
    });
    await page.addInitScript(({ videoSmoke, startViaTitle, alphaSmoke, fixtureDTextures }) => {
      globalThis.__novelteaStartViaTitle = startViaTitle;
      globalThis.__novelteaAlphaMode = alphaSmoke;
      globalThis.__novelteaLoadingRecords = [];
      globalThis.__novelteaVideoSamples = [];
      globalThis.__novelteaR8Uploads = [];
      const upload = WebGL2RenderingContext.prototype.texSubImage2D;
      const occurrences = new WeakMap();
      const seeks = new WeakMap();
      const currentTime = Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, 'currentTime');
      Object.defineProperty(HTMLMediaElement.prototype, 'currentTime', {
        ...currentTime,
        set(value) {
          const timing = { began: performance.now(), ready: null };
          seeks.set(this, timing);
          this.addEventListener('seeked', () => { timing.ready = performance.now(); }, { once: true });
          currentTime.set.call(this, value);
        },
      });
      let nextOccurrence = 1;
      WebGL2RenderingContext.prototype.texSubImage2D = function(...args) {
        const source = args.at(-1);
        if (args.some((value) => value === this.RED) && args.some((value) => value === this.UNSIGNED_BYTE))
          globalThis.__novelteaR8Uploads.push({ at: performance.now(), args: args.length });
        if (source instanceof HTMLVideoElement) {
          if (!occurrences.has(source)) occurrences.set(source, nextOccurrence++);
          globalThis.__novelteaVideoSamples.push({
            occurrence: occurrences.get(source),
            seekToUploadMs: performance.now() - (seeks.get(source)?.began || performance.now()),
            readyToUploadMs: performance.now() - (seeks.get(source)?.ready || performance.now()),
            time: source.currentTime, paused: source.paused,
            width: source.videoWidth, height: source.videoHeight,
            blob: source.currentSrc.startsWith('blob:'),
          });
        }
        return upload.apply(this, args);
      };
      const drawImage = CanvasRenderingContext2D.prototype.drawImage;
      CanvasRenderingContext2D.prototype.drawImage = function(source, ...args) {
        if (source instanceof HTMLVideoElement) throw new Error('Video CPU raster fallback is forbidden');
        return drawImage.call(this, source, ...args);
      };
      let moduleValue;
      Object.defineProperty(globalThis, 'Module', {
        configurable: true,
        get() { return moduleValue; },
        set(value) {
          if (value && !value.__novelteaProgressCaptureInstalled) {
            if ((videoSmoke && !globalThis.__novelteaStartViaTitle) || fixtureDTextures)
              value.arguments = ['--smoke-run-runtime'];
            const original = value.onNovelTeaLoadingProgress;
            value.onNovelTeaLoadingProgress = (record) => {
              globalThis.__novelteaLoadingRecords.push({
                operation: record.operation.value,
                phase: record.phase,
                state: record.state,
                completedUnits: record.completedUnits,
                totalUnits: record.totalUnits,
                retryable: record.retryable,
                diagnostics: record.diagnostics.map((item) => item.message),
              });
              if (typeof original === 'function') original(record);
            };
            Object.defineProperty(value, '__novelteaProgressCaptureInstalled', { value: true });
          }
          moduleValue = value;
        },
      });
    }, { videoSmoke: Boolean(options.video), startViaTitle: Boolean(options.startViaTitle), alphaSmoke: Boolean(options.alpha),
      fixtureDTextures: Boolean(options.fixtureDTextures || options.fixtureGIcons) });

    const waitForStartup = async () => {
      try {
        await page.waitForFunction(() =>
          globalThis.__novelteaLoadingRecords.some((record) =>
            record.phase === 'LoadingStartupContent' && record.state === 'Completed'),
        undefined, { timeout: startupTimeoutMs });
      } catch (error) {
        const timeoutState = await page.evaluate(() => ({
          records: globalThis.__novelteaLoadingRecords,
          calledRun: Boolean(globalThis.Module && globalThis.Module.calledRun),
          loadingTitle: document.getElementById('loading-title')?.textContent,
          loadingPhase: document.getElementById('loading-phase')?.textContent,
          loadingDetail: document.getElementById('loading-detail')?.textContent,
        }));
        throw new Error(
          `startup timeout: ${JSON.stringify(timeoutState)}; page errors: ${pageErrors.join(' | ')}; ` +
          `console errors: ${consoleErrors.join(' | ')}; requests: ${JSON.stringify([...requests])}`,
          { cause: error },
        );
      }
    };
    await page.goto(`http://127.0.0.1:${address.port}/player.html`, { waitUntil: 'load' });
    await waitForStartup();

    if (options.profilePersistence) {
      try {
        const evidence = await certifyProfilePersistence(page, {
          waitForStartup, timeoutMs: startupTimeoutMs,
        });
        console.log('[web-player-profile-witness] ' + JSON.stringify(evidence));
      } catch (error) {
        const screenshot = process.env.NOVELTEA_WEB_PROFILE_FAILURE_SCREENSHOT;
        if (screenshot) {
          try {
            await page.screenshot({ path: screenshot });
          } catch (captureError) {
            console.error('Could not capture profile witness failure: ' + String(captureError));
          }
        }
        throw new Error(
          `Profile persistence witness failed: ${String(error)}; page errors: ${pageErrors.join(' | ')}; ` +
          `console errors: ${consoleErrors.join(' | ')}; requests: ${JSON.stringify([...requests])}`,
          { cause: error },
        );
      }
    }

    if (options.imgui) {
      // Verify the standalone Web player's devtools-enabled ImGui frontend renders,
      // not just that F10 reaches an input handler. Two toggles must restore the scene.
      await page.locator('#canvas').focus();
      await page.waitForTimeout(500);
      const before = await page.screenshot();
      await page.keyboard.press('F10');
      await page.waitForTimeout(600);
      const shown = await page.screenshot();
      await page.keyboard.press('F10');
      await page.waitForTimeout(600);
      const hidden = await page.screenshot();
      const differences = await page.evaluate(async (screenshots) => {
        const pixels = async (base64) => {
          const bitmap = await createImageBitmap(
            await (await fetch(`data:image/png;base64,${base64}`)).blob(),
          );
          const canvas = document.createElement('canvas');
          canvas.width = bitmap.width;
          canvas.height = bitmap.height;
          const context = canvas.getContext('2d');
          context.drawImage(bitmap, 0, 0);
          bitmap.close();
          return context.getImageData(0, 0, canvas.width, canvas.height).data;
        };
        const [baseline, visible, restored] = await Promise.all(screenshots.map(pixels));
        const fractionChanged = (left, right) => {
          let changed = 0;
          for (let index = 0; index < left.length; index += 4) {
            const rgbDelta = Math.abs(left[index] - right[index]) +
              Math.abs(left[index + 1] - right[index + 1]) +
              Math.abs(left[index + 2] - right[index + 2]);
            if (rgbDelta > 60) ++changed;
          }
          return changed / (left.length / 4);
        };
        return {
          visible: fractionChanged(baseline, visible),
          restored: fractionChanged(baseline, restored),
        };
      }, [before, shown, hidden].map((screenshot) => screenshot.toString('base64')));
      if (differences.visible < 0.03 || differences.restored > differences.visible * 0.25) {
        throw new Error(`ImGui F10 show/hide did not change and restore the Web frame: ${JSON.stringify(differences)}`);
      }
      console.log(`[web-player-package-smoke] F10 opens and closes ImGui: changed ${(differences.visible * 100).toFixed(1)}%, restored ${(differences.restored * 100).toFixed(1)}%`);
    }

    if (options.startViaTitle) {
      // Release builds have no debug direct-start switch. The package uses the default title UI.
      await page.waitForTimeout(1500);
      await page.mouse.click(480, 248);
    }
    if (options.video) {
      // The package isolates Feature Lab's opaque panel in a neutral-camera World Composition Room.
      const colors = new Set();
      const alphaSamples = [];
      const deadline = Date.now() + startupTimeoutMs;
      while (Date.now() < deadline && (options.alpha ? alphaSamples.length < 36 : colors.size < 3)) {
        const image = (await page.screenshot({ type: 'png' })).toString('base64');
        const color = await page.evaluate(async (encoded) => {
          const bitmap = await createImageBitmap(await (await fetch(`data:image/png;base64,${encoded}`)).blob());
          const canvas = document.createElement('canvas');
          canvas.width = bitmap.width;
          canvas.height = bitmap.height;
          const context = canvas.getContext('2d');
          context.drawImage(bitmap, 0, 0);
          // Center of the authored video-gameplay panel, away from its bounds/letterbox edges.
          const pixel = context.getImageData(Math.floor(bitmap.width * (globalThis.__novelteaAlphaMode ? 0.724 : 0.685)), Math.floor(bitmap.height * 0.415), 1, 1).data;
          bitmap.close();
          const channels = Array.from(pixel).slice(0, 3);
          const strongest = channels.indexOf(Math.max(...channels));
          return channels[strongest] > 80 && channels.every((value, index) => index === strongest || value < channels[strongest] / 2) ? strongest : -1;
        }, image);
        if (color >= 0) colors.add(color);
        if (options.alpha) {
          const samples = await page.evaluate(async (encoded) => {
            const bitmap = await createImageBitmap(await (await fetch(`data:image/png;base64,${encoded}`)).blob());
            const canvas = document.createElement('canvas');
            canvas.width = bitmap.width; canvas.height = bitmap.height;
            const ctx = canvas.getContext('2d');
            ctx.drawImage(bitmap, 0, 0);
            const y = Math.floor(bitmap.height * 0.415);
            const pixels = Array.from({ length: 26 }, (_, index) => 0.60 + index * 0.01).map((x) =>
              Array.from(ctx.getImageData(Math.floor(bitmap.width * x), y, 1, 1).data).slice(0, 3));
            bitmap.close();
            return pixels;
          }, image);
          alphaSamples.push(samples);
        }
        await page.waitForTimeout(250);
      }
      const samples = await page.evaluate(() => globalThis.__novelteaVideoSamples);
      if ((!options.alpha && colors.size !== 3) || samples.length < 2 || samples.some((sample) => !sample.paused || !sample.blob || sample.width !== 96 || sample.height !== 64)) {
        if (process.env.NOVELTEA_WEB_VIDEO_SMOKE_CAPTURE) {
          await page.screenshot({ path: process.env.NOVELTEA_WEB_VIDEO_SMOKE_CAPTURE });
        }
        throw new Error(`opaque browser video did not reach ordinary raster rendering: colors=${[...colors]}, samples=${JSON.stringify(samples.slice(-10))}; page errors=${pageErrors.join(' | ')}; console=${consoleErrors.join(' | ')}`);
      }
      console.log(`[web-player-package-smoke] browser video: ${samples.length} time-directed samples; color video reached raster Visual panel`);
      if (options.alpha) {
        // The camera/framing and colored scene can change between screenshots.
        // Within one image, the authored Material's transparent/half/opaque
        // strips must satisfy premultiplied-alpha compositing. These three
        // positions are interior to the Feature Lab video's left/middle/right
        // thirds after its World camera transform.
        const valid = alphaSamples.slice(-12).map((row) => {
          const clear = row[5]; // x=.65, 0% alpha
          const half = row[7];  // x=.67, 50% alpha
          const full = row[12]; // x=.72, 100% alpha
          return full.some((value, channel) => Math.abs(value - clear[channel]) > 90) &&
            half.every((value, channel) =>
              Math.abs(value - (clear[channel] + full[channel]) * 0.5) < 27);
        });
        const uploads = await page.evaluate(() => globalThis.__novelteaR8Uploads.length);
        if (uploads < 1 || valid.filter(Boolean).length < Math.min(3, valid.length))
          throw new Error(`Web transparent video compositing failed: R8Uploads=${uploads}, matched=${valid.filter(Boolean).length}/${valid.length}, samples=${JSON.stringify(alphaSamples.slice(-3))}`);
        console.log(`[web-player-package-smoke] transparent R8 compositing confirmed: uploads=${uploads}, matched=${valid.filter(Boolean).length}/${valid.length}`);
      }
    }

    if (options.fixtureDTextures) {
      // This authored Room has two static, differently textured glyph spans.
      // Compare actual browser-composited pixels rather than a second focused
      // preview or a WebGL readback after preserveDrawingBuffer has expired.
      await fs.mkdir(options.fixtureDTextures, { recursive: false });
      const deadline = Date.now() + startupTimeoutMs;
      let previous = null;
      let stable = 0;
      let counts = null;
      while (Date.now() < deadline) {
        const screenshot = await page.screenshot({ type: 'png' });
        const sample = await page.evaluate(async (encoded) => {
          const bitmap = await createImageBitmap(await (await fetch(`data:image/png;base64,${encoded}`)).blob());
          const canvas = document.createElement('canvas');
          canvas.width = bitmap.width;
          canvas.height = bitmap.height;
          const ctx = canvas.getContext('2d');
          ctx.drawImage(bitmap, 0, 0);
          bitmap.close();
          if (canvas.width !== 1280 || canvas.height !== 720)
            throw new Error('Fixture D capture dimensions differ from native target');
          const pixels = ctx.getImageData(0, 0, canvas.width, canvas.height).data;
          let red = 0;
          let green = 0;
          for (let y = 180; y < 360; ++y) {
            for (let x = 150; x < 1100; ++x) {
              const i = (y * canvas.width + x) * 4;
              const r = pixels[i], g = pixels[i + 1], b = pixels[i + 2];
              if (r > 120 && r > 1.5 * Math.max(g, b)) ++red;
              if (g > 120 && g > 1.5 * Math.max(r, b)) ++green;
            }
          }
          // Transfer raw RGBA, not a PNG whose browser encoder may choose RGB.
          let bytes = '';
          for (let i = 0; i < pixels.length; i += 16384)
            bytes += String.fromCharCode(...pixels.subarray(i, i + 16384));
          return { red, green, rgba: btoa(bytes) };
        }, screenshot.toString('base64'));
        const pixels = Buffer.from(sample.rgba, 'base64');
        counts = { red: sample.red, green: sample.green };
        stable = previous?.equals(pixels) ? stable + 1 : 0;
        previous = pixels;
        if (stable >= 3 && Math.min(sample.red, sample.green) > 100) {
          await fs.writeFile(path.join(options.fixtureDTextures, 'player.rgba'), pixels);
          await fs.writeFile(path.join(options.fixtureDTextures, 'player.png'), screenshot);
          break;
        }
        await page.waitForTimeout(100);
      }
      if (stable < 3 || !counts || Math.min(counts.red, counts.green) <= 100)
        throw new Error(`Fixture D Web player did not present both stable sampler spans: ${JSON.stringify(counts)}`);
      const cdp = await browser.newBrowserCDPSession();
      const gpu = await cdp.send('SystemInfo.getInfo');
      await cdp.detach();
      const files = {};
      for (const name of required) files[name] = await fileHash(path.join(stage, name));
      await fs.writeFile(path.join(options.fixtureDTextures, 'renderer.json'), JSON.stringify({
        backend: 'WebGL2',
        requestedAngleBackend: process.env.NOVELTEA_WEB_SMOKE_ANGLE_BACKEND ?? null,
        browser: browser.version(),
        gpu: gpu.gpu,
        packageSha256: checksum,
        files,
        counts,
      }, null, 2) + '\n');
    }

    if (options.fixtureGIcons) {
      await fs.mkdir(options.fixtureGIcons, { recursive: false });
      const deadline = Date.now() + startupTimeoutMs;
      let counts = null;
      let stable = 0;
      let previous;
      while (Date.now() < deadline) {
        const screenshot = await page.screenshot({ type: 'png' });
        const sample = await page.evaluate(async (encoded) => {
          const bitmap = await createImageBitmap(
            await (await fetch(`data:image/png;base64,${encoded}`)).blob());
          const canvas = document.createElement('canvas');
          canvas.width = bitmap.width;
          canvas.height = bitmap.height;
          const context = canvas.getContext('2d');
          context.drawImage(bitmap, 0, 0);
          bitmap.close();
          if (canvas.width !== 1280 || canvas.height !== 720)
            throw new Error('Fixture G capture dimensions differ from native target');
          const pixels = context.getImageData(0, 0, canvas.width, canvas.height).data;
          const count = (color, [x0, y0, x1, y1]) => {
            let total = 0;
            for (let y = y0; y < y1; ++y) {
              for (let x = x0; x < x1; ++x) {
                const offset = (y * canvas.width + x) * 4;
                if (color.every((channel, i) => Math.abs(pixels[offset + i] - channel) <= 3))
                  ++total;
              }
            }
            return total;
          };
          return {
            canvas: count([224, 32, 32], [50, 35, 350, 260]),
            world: count([32, 224, 32], [400, 150, 800, 450]),
            dialogue: count([224, 32, 32], [180, 530, 1100, 640]),
          };
        }, screenshot.toString('base64'));
        counts = sample;
        const good = Object.values(counts).every((count) => count >= 100);
        stable = good && JSON.stringify(counts) === JSON.stringify(previous) ? stable + 1 : 0;
        previous = counts;
        if (stable >= 2) {
          await fs.writeFile(path.join(options.fixtureGIcons, 'player.png'), screenshot);
          break;
        }
        await page.waitForTimeout(100);
      }
      if (stable < 2)
        throw new Error(`Fixture G Web icon surfaces did not settle: ${JSON.stringify(counts)}`);
      const files = {};
      for (const name of required) files[name] = await fileHash(path.join(stage, name));
      await fs.writeFile(path.join(options.fixtureGIcons, 'renderer.json'), JSON.stringify({
        backend: 'WebGL2', browser: browser.version(), packageSha256: checksum, files, counts,
      }, null, 2) + '\n');
      console.log('[web-player-package-smoke] Fixture G icon pixels: ' + JSON.stringify(counts));
    }

    const result = await page.evaluate(() => ({
      records: globalThis.__novelteaLoadingRecords,
      calledRun: Boolean(globalThis.Module && globalThis.Module.calledRun),
      retainedBootstrapBytes: globalThis.Module._noveltea_player_retained_package_bytes(),
      pendingBrowserPackage: globalThis.Module.novelteaCompletedPackageBytes,
      packageInVfs: globalThis.Module.FS.analyzePath('/game.ntpkg').exists,
      configInVfs: globalThis.Module.FS.analyzePath('/player.json').exists,
      loadingHidden: document.getElementById('loading').style.display === 'none',
    }));

    const phases = [...new Set(result.records.map((record) => record.phase))];
    for (const phase of [
      'DownloadingPackage',
      'VerifyingPackage',
      'OpeningPackageIndex',
      'LoadingStartupContent',
    ]) {
      if (!phases.includes(phase)) throw new Error(`startup did not report ${phase}`);
    }
    const knownDownload = result.records.find((record) =>
      record.phase === 'DownloadingPackage' &&
      record.completedUnits === packageBytes.byteLength &&
      record.totalUnits === packageBytes.byteLength);
    if (!knownDownload) throw new Error('startup did not report final package byte progress');
    if (!result.calledRun) throw new Error('Emscripten runtime did not start');
    if (result.retainedBootstrapBytes !== 0) {
      throw new Error(`browser handoff retained ${result.retainedBootstrapBytes} duplicate bytes`);
    }
    if (result.pendingBrowserPackage !== null) {
      throw new Error('browser retained the completed package after native handoff');
    }
    if (result.packageInVfs) throw new Error('game.ntpkg was written into Emscripten VFS');
    if (!result.configInVfs) throw new Error('player.json bootstrap metadata is missing from VFS');
    if (!result.loadingHidden) throw new Error('loading shell did not dismiss after startup');
    if (requests.get('/game.ntpkg') !== (options.profilePersistence ? 2 : 1)) {
      throw new Error(`game.ntpkg request count was ${requests.get('/game.ntpkg') || 0}`);
    }
    if (pageErrors.length > 0) throw new Error(`page errors: ${pageErrors.join(' | ')}`);
    const relevantConsoleErrors = options.profilePersistence ? profileErrors : consoleErrors.filter((line) =>
      !line.includes('favicon.ico') &&
      !line.includes('AudioContext was not allowed') &&
      /(?:Aborted|Uncaught|RuntimeError|player_bootstrap|startup failed|initialization failed)/i.test(line));
    if (relevantConsoleErrors.length > 0) {
      throw new Error(`console errors: ${relevantConsoleErrors.join(' | ')}`);
    }
    console.log(
      `[web-player-package-smoke] ok: ${packageBytes.byteLength} package bytes, phases ${phases.join(' -> ')}`,
    );
  } finally {
    await browser.close();
    await new Promise((resolve) => server.close(resolve));
  }
} finally {
  await fs.rm(stage, { recursive: true, force: true });
}
