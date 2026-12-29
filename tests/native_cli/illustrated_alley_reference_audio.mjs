// Plays the Illustrated Alley package in a browser and saves what reaches the speakers in each phase.
// Used by illustrated_alley_reference_audio.py.
import fs from 'node:fs/promises';
import http from 'node:http';
import path from 'node:path';
import { chromium } from 'playwright';

const [site, output, phasesText] = process.argv.slice(2);
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm', '.json': 'application/json' };
const server = http.createServer(async (request, response) => {
  const file = path.join(site, path.normalize(decodeURIComponent(new URL(request.url, 'http://x').pathname)));
  response.setHeader('Cross-Origin-Opener-Policy', 'same-origin');
  response.setHeader('Cross-Origin-Embedder-Policy', 'require-corp');
  try {
    const body = await fs.readFile(file);
    response.writeHead(200, { 'content-type': TYPES[path.extname(file)] ?? 'application/octet-stream' }).end(body);
  } catch {
    response.writeHead(404).end();
  }
});
await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
const browser = await chromium.launch({
  args: ['--autoplay-policy=no-user-gesture-required', '--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader'],
});
try {
  const page = await browser.newPage({ viewport: { width: 640, height: 360 } });
  const log = [];
  page.on('console', (message) => log.push(message.text()));
  page.on('pageerror', (error) => log.push(`page error: ${error}`));
  await page.addInitScript(() => {
    // The analyser runs on the audio thread, so a slow software-rendered frame leaves no gap in a window.
    const connect = AudioNode.prototype.connect;
    AudioNode.prototype.connect = function (target, ...rest) {
      if (target instanceof AudioDestinationNode && !globalThis.speakers) {
        globalThis.speakers = new AnalyserNode(this.context, { fftSize: 32768 });
        connect.call(this, globalThis.speakers);
      }
      return connect.call(this, target, ...rest);
    };
    let value;
    Object.defineProperty(globalThis, 'Module', {
      configurable: true,
      get: () => value,
      set(module) {
        module.arguments = ['--smoke-run-runtime'];
        const report = module.onNovelTeaLoadingProgress;
        module.onNovelTeaLoadingProgress = (record) => {
          if (record.phase === 'LoadingStartupContent' && record.state === 'Completed') globalThis.started = true;
          report?.(record);
        };
        value = module;
      },
    });
  });
  try {
    await page.goto(`http://127.0.0.1:${server.address().port}/player.html`);
    await page.waitForFunction(() => globalThis.started && globalThis.speakers, undefined, { timeout: 120000 });
    const rates = {};
    // A software-rendered Debug player loads slowly, so each phase waits for the voices that it needs.
    for (const { name, clicks = [], voices, settleMs } of JSON.parse(phasesText)) {
      for (const click of clicks) {
        await page.mouse.move(...click);
        await page.waitForTimeout(1000);
        await page.mouse.click(...click, { delay: 300 });
        await page.waitForTimeout(1500);
      }
      const deadline = Date.now() + 120000;
      while (log.filter((line) => line.includes('started voice')).length < voices) {
        if (Date.now() > deadline) throw new Error(`${name}: fewer than ${voices} voices started`);
        await page.waitForTimeout(200);
      }
      await page.waitForTimeout(settleMs);
      const windows = [];
      for (let index = 0; index < 5; ++index) {
        await page.waitForTimeout(700);
        windows.push(await page.evaluate(() => {
          const samples = new Float32Array(speakers.fftSize);
          speakers.getFloatTimeDomainData(samples);
          return Array.from(samples);
        }));
      }
      rates[name] = await page.evaluate(() => speakers.context.sampleRate);
      await fs.writeFile(path.join(output, `web-${name}.json`), JSON.stringify({ rate: rates[name], windows }));
      await page.screenshot({ path: path.join(output, `web-${name}.png`), timeout: 120000 });
    }
  } finally {
    await fs.writeFile(path.join(output, 'web.log'), log.join('\n'));
  }
} finally {
  await browser.close();
  server.close();
}
