/** Focused Linux Electron/Xvfb smoke for #774. Run after building the editor
 * bundles and native authoring addon: xvfb-run -a node editor/scripts/certify-audio-loop-editor.mjs */
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { mkdir, mkdtemp, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { _electron as electron } from 'playwright';

const editor = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const repository = path.dirname(editor);
const temp = await mkdtemp(path.join(os.tmpdir(), 'noveltea-audio-loop-smoke-'));
let app;

try {
  app = await electron.launch({
    executablePath: path.join(editor, 'node_modules/electron/dist/electron'),
    args: [
      path.join(editor, 'dist-electron/main/main.cjs'),
      '--no-sandbox',
      '--disable-gpu',
      '--certify-native-authoring-lifecycle',
    ],
    cwd: editor,
    env: {
      ...process.env,
      XDG_CONFIG_HOME: path.join(temp, 'config'),
      XDG_CACHE_HOME: path.join(temp, 'cache'),
      NOVELTEA_AUTHORING_NODE_ADDON:
        process.env.NOVELTEA_AUTHORING_NODE_ADDON ||
        path.join(repository, 'build/native-authoring-host/noveltea-authoring-node.node'),
    },
  });
  const page = await app.firstWindow();
  page.setDefaultTimeout(15000);
  await page.waitForFunction(
    () => typeof window.noveltea?.createProject === 'function' && Boolean(document.body?.innerText),
  );
  const created = await page.evaluate(
    async (directory) =>
      window.noveltea.createProject({
        projectName: 'Audio Loop Smoke',
        projectDirectory: directory,
      }),
    path.join(temp, 'Project'),
  );
  assert.equal(created.success, true, JSON.stringify(created));
  const project = created.projectPath;
  const sampleRate = 48000;
  const sampleCount = sampleRate * 10;
  const wav = Buffer.alloc(44 + sampleCount * 2);
  wav.write('RIFF', 0);
  wav.writeUInt32LE(wav.length - 8, 4);
  wav.write('WAVEfmt ', 8);
  wav.writeUInt32LE(16, 16);
  wav.writeUInt16LE(1, 20);
  wav.writeUInt16LE(1, 22);
  wav.writeUInt32LE(sampleRate, 24);
  wav.writeUInt32LE(sampleRate * 2, 28);
  wav.writeUInt16LE(2, 32);
  wav.writeUInt16LE(16, 34);
  wav.write('data', 36);
  wav.writeUInt32LE(sampleCount * 2, 40);
  for (let i = 0; i < sampleCount; i++)
    wav.writeInt16LE(Math.round(6000 * Math.sin((i * 2 * Math.PI * 220) / sampleRate)), 44 + i * 2);
  await mkdir(path.join(project, 'assets/audio'), { recursive: true });
  await mkdir(path.join(project, 'records/assets'), { recursive: true });
  await writeFile(path.join(project, 'assets/audio/waveform.wav'), wav);
  await writeFile(
    path.join(project, 'records/assets/waveform-smoke.yaml'),
    `id: waveform-smoke\nlabel: Waveform Smoke\ndata:\n  kind: audio\n  source:\n    type: project-file\n    path: assets/audio/waveform.wav\n  aliases: []\n  mimeType: audio/wav\n  extension: .wav\n  byteSize: ${wav.length}\n  contentHash: sha256:${createHash('sha256').update(wav).digest('hex')}\n  imageMetadata: null\n  preview:\n    durationSeconds: 10\n  audioLoop:\n    startMs: 2000\n    endMs: 8000\n`,
  );
  await page.evaluate(() => {
    const Original = window.AudioContext;
    window.audioLoopSmoke = { decoded: 0, closed: 0, stopped: 0, started: [] };
    window.AudioContext = class extends Original {
      async decodeAudioData(...args) {
        const buffer = await super.decodeAudioData(...args);
        window.audioLoopSmoke.decoded++;
        return buffer;
      }
      async close() {
        await super.close();
        window.audioLoopSmoke.closed++;
      }
      createBufferSource() {
        const source = super.createBufferSource();
        const start = source.start.bind(source);
        const stop = source.stop.bind(source);
        source.start = (when, offset) => {
          start(when, offset);
          window.audioLoopSmoke.started.push({
            offset,
            loop: source.loop,
            start: source.loopStart,
            end: source.loopEnd,
          });
        };
        source.stop = (...args) => {
          stop(...args);
          window.audioLoopSmoke.stopped++;
        };
        return source;
      }
    };
  });
  const toolbar = (detail) =>
    page.evaluate(
      (value) =>
        window.dispatchEvent(
          new CustomEvent('noveltea-workspace-toolbar-command', { detail: value }),
        ),
      detail,
    );
  await toolbar({ command: 'open-project', projectPath: project });
  await page
    .locator('[data-explorer-node-id]')
    .filter({ hasText: /^Assets(?:\s*\d+)?$/ })
    .first()
    .click();
  const library = page.getByRole('button', { name: 'Waveform Smoke', exact: true });
  await library.click();
  const controls = page.getByTestId('audio-loop-editor');
  const canvas = controls.locator('canvas');
  await canvas.waitFor().catch(async (error) => {
    throw new Error(`${error.message}\nRenderer: ${await page.locator('body').innerText()}`);
  });
  await page.waitForFunction(
    () => document.querySelector('[data-testid="audio-loop-editor"] audio')?.readyState >= 1,
  );
  const end = controls.getByLabel('End (ms)');
  assert.equal(await end.inputValue(), '8000');
  await canvas.scrollIntoViewIfNeeded();
  const box = await canvas.boundingBox();
  assert.ok(box);
  await canvas.hover({ position: { x: box.width * 0.8, y: box.height / 2 } });
  await page.mouse.move(box.x + box.width * 0.8, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width * 0.6, box.y + box.height / 2, { steps: 8 });
  await page.mouse.up();
  await page.waitForFunction(
    () =>
      Number([...document.querySelectorAll('[data-testid="audio-loop-editor"] input')][1]?.value) <
      6200,
  );
  const draggedEnd = Number(await end.inputValue());
  assert.ok(draggedEnd > 5800 && draggedEnd < 6200, `Dragged to ${draggedEnd}`);
  await toolbar('undo');
  await page.waitForFunction(
    () => document.querySelectorAll('[data-testid="audio-loop-editor"] input')[1]?.value === '8000',
  );
  await toolbar('redo');
  await page.waitForFunction(
    (value) =>
      document.querySelectorAll('[data-testid="audio-loop-editor"] input')[1]?.value ===
      String(value),
    draggedEnd,
  );
  await controls.getByRole('button', { name: 'Test Loop', exact: true }).click();
  await controls.getByRole('button', { name: 'Stop test', exact: true }).waitFor();
  const state = await page.evaluate(() => window.audioLoopSmoke);
  assert.equal(state.decoded, 1);
  assert.deepEqual(state.started, [
    { offset: (draggedEnd - 3000) / 1000, loop: true, start: 2, end: draggedEnd / 1000 },
  ]);
  await page.getByRole('button', { name: 'Close Waveform Smoke', exact: true }).click();
  const save = page.getByRole('dialog').getByRole('button', { name: 'Save', exact: true });
  await save.click();
  await controls.waitFor({ state: 'detached' });
  await page.waitForFunction(
    () => window.audioLoopSmoke.closed === 1 && window.audioLoopSmoke.stopped === 1,
  );
  console.log(
    'PASS: real WAV, authorized waveform, media playback, drag, undo/redo, loop audition and tab cleanup',
  );
} finally {
  if (app) await app.close();
  await rm(temp, { recursive: true, force: true });
}
