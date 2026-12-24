/** Cold video authoring in the real Linux editor (#894). Imports a clip that needs conversion into a
 * Project without Animations, then places, edits, saves and reopens it while FFmpeg is still running.
 * Run after building the CLI, editor bundles, engine preview and native authoring addon:
 *   xvfb-run -a node editor/scripts/certify-video-authoring-editor.mjs [--clip <file>] [--shots <dir>] */
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { chmod, mkdir, mkdtemp, readdir, readFile, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { _electron as electron } from 'playwright';

const editor = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const repository = path.dirname(editor);
const option = (name) => {
  const index = process.argv.indexOf(name);
  return index < 0 ? null : path.resolve(process.argv[index + 1]);
};
const shots = option('--shots');
const cli = process.env.NOVELTEA_CLI ?? path.join(repository, 'build/cli/linux/noveltea');
const ffmpeg = path.join(path.dirname(cli), 'tools/ffmpeg/bin/ffmpeg');
const temp = await mkdtemp(path.join(os.tmpdir(), 'noveltea-video-authoring-'));
const traceLog = path.join(temp, 'ffmpeg.tsv');
const tracer = path.join(temp, 'ffmpeg');
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// Every FFmpeg call goes through this script, so encodes are counted rather than inferred. While the
// hold file exists an encode runs normally but does not exit, so a test can choose when it completes.
const hold = path.join(temp, 'hold');
await writeFile(traceLog, '');
await writeFile(
  tracer,
  `#!/bin/bash
kind=other
[[ " $* " == *" -c:v libvpx-vp9 "* && ( " $* " == *" -crf "* || " $* " == *" -lossless 1 "* ) ]] && kind=encode
printf '%s\\t%s\\t%s\\n' "$(date +%s%3N)" "$kind" "$$" >> '${traceLog}'
if [[ $kind == encode && -e '${hold}' ]]; then
  '${ffmpeg}' "$@"
  status=$?
  printf '%s\\tdone\\t%s\\n' "$(date +%s%3N)" "$$" >> '${traceLog}'
  while [[ -e '${hold}' ]]; do sleep 0.05; done
  exit $status
fi
exec '${ffmpeg}' "$@"
`,
);
await chmod(tracer, 0o755);
const encodes = async () =>
  (await readFile(traceLog, 'utf8'))
    .split('\n')
    .filter((line) => line.includes('\tencode\t'))
    .map((line) => ({ at: Number(line.split('\t')[0]), pid: Number(line.split('\t')[2]) }));

let clip = option('--clip');
if (!clip) {
  clip = path.join(temp, 'hd.mp4');
  const made = spawnSync(
    ffmpeg,
    // prettier-ignore
    ['-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', 'testsrc2=s=1920x1080:r=30:d=20',
     '-c:v', 'mpeg4', '-q:v', '2', clip],
    { encoding: 'utf8' },
  );
  assert.equal(made.status, 0, made.stderr);
}

let app;
let page;
// A relaunched editor reopens its last Project by itself.
const launch = async () => {
  app = await electron.launch({
    executablePath: path.join(editor, 'node_modules/electron/dist/electron'),
    args: [
      path.join(editor, 'dist-electron/main/main.cjs'),
      '--no-sandbox',
      '--enable-unsafe-swiftshader',
      '--certify-native-authoring-lifecycle',
    ],
    cwd: editor,
    env: {
      ...process.env,
      XDG_CONFIG_HOME: path.join(temp, 'config'),
      XDG_CACHE_HOME: path.join(temp, 'cache'),
      NOVELTEA_CLI: cli,
      NOVELTEA_FFMPEG: tracer,
      NOVELTEA_AUTHORING_NODE_ADDON:
        process.env.NOVELTEA_AUTHORING_NODE_ADDON ||
        path.join(repository, 'build/native-authoring-host/noveltea-authoring-node.node'),
    },
  });
  await app.evaluate(({ ipcMain }) => {
    for (const [channel, handler] of ipcMain._invokeHandlers)
      ipcMain._invokeHandlers.set(channel, (event, ...args) => {
        const session = args[0]?.projectSessionId ?? args[0];
        if (typeof session === 'string' && /^[\w:-]{16,}$/.test(session))
          globalThis.certifiedSession = session;
        return handler(event, ...args);
      });
  });
  page = await app.firstWindow();
  page.setDefaultTimeout(30000);
  await page.waitForFunction(
    () => typeof window.noveltea?.createProject === 'function' && Boolean(document.body?.innerText),
  );
};
const shot = async (name) => {
  if (!shots) return;
  await mkdir(shots, { recursive: true });
  await page.screenshot({ path: path.join(shots, `${name}.png`) });
};
const toolbar = (detail) =>
  page.evaluate(
    (value) =>
      window.dispatchEvent(
        new CustomEvent('noveltea-workspace-toolbar-command', { detail: value }),
      ),
    detail,
  );
const until = async (predicate, description, timeout = 30000) => {
  const end = Date.now() + timeout;
  for (;;) {
    const value = await predicate();
    if (value) return value;
    if (Date.now() > end) throw new Error(`Timed out: ${description}`);
    await sleep(50);
  }
};
const explorer = (name) =>
  page.locator('[data-explorer-node-id]').filter({ hasText: new RegExp(`^${name}(?:\\s*\\d+)?$`) });
const openStage = async () => {
  const stage = explorer('Populated Stage').first();
  const category = explorer('Stages').first();
  await category.waitFor();
  if (!(await stage.isVisible())) await category.click();
  await stage.click();
  await page.locator('[data-stage-viewport-input]').waitFor();
};
// The renderer keeps its session id private, so read it from the requests it already makes.
const status = (assetId) => invoke('videoPreparationStatus', assetId, false);
// A new Asset has no status until the Project admits it.
const state = async (assetId) => (await status(assetId).catch(() => null))?.state;
const invoke = async (method, assetId, ...rest) => {
  const session = await app.evaluate(() => globalThis.certifiedSession);
  if (!session) return null;
  return page.evaluate(
    ([name, ...args]) => window.noveltea[name](...args),
    [method, session, assetId, ...rest],
  );
};
const assetFiles = async () =>
  (await readdir(path.join(project, 'records/assets')).catch(() => [])).filter((file) =>
    file.endsWith('.yaml'),
  );
const importClip = async (file) => {
  await app.evaluate(({ dialog }, filePath) => {
    dialog.showOpenDialog = async () => ({ canceled: false, filePaths: [filePath] });
  }, file);
  const before = await assetFiles();
  await toolbar({ command: 'import-assets' });
  const added = await until(
    async () => (await assetFiles()).find((name) => !before.includes(name)),
    'import publishes the Asset',
  );
  return added.slice(0, -5);
};
// The clip has a pure yellow bar, which nothing else in the editor or the player draws.
const yellowPixels = async (clipArea) => {
  const image = (await page.screenshot({ clip: clipArea })).toString('base64');
  return page.evaluate(async (data) => {
    const bitmap = new Image();
    bitmap.src = `data:image/png;base64,${data}`;
    await bitmap.decode();
    const context = new OffscreenCanvas(bitmap.width, bitmap.height).getContext('2d');
    context.drawImage(bitmap, 0, 0);
    const pixels = context.getImageData(0, 0, bitmap.width, bitmap.height).data;
    let count = 0;
    for (let index = 0; index < pixels.length; index += 4)
      if (pixels[index] > 220 && pixels[index + 1] > 220 && pixels[index + 2] < 40) count += 1;
    return count;
  }, image);
};
const report = {};
const stageFile = () => path.join(project, 'records/stages/populated.yaml');
let project;

try {
  await launch();
  const created = await page.evaluate(
    (directory) =>
      window.noveltea.createProject({ projectName: 'Video Cold', projectDirectory: directory }),
    path.join(temp, 'Project'),
  );
  assert.equal(created.success, true, JSON.stringify(created));
  project = created.projectPath;
  await mkdir(path.join(project, 'records/stages'), { recursive: true });
  const blocks = Array.from({ length: 24 }, (_, index) => {
    const x = 40 + (index % 8) * 235;
    const y = 60 + Math.floor(index / 8) * 340;
    return `    - id: block-${index}
      visualColor: "#${(0x203040 + index * 0x050403).toString(16).padStart(6, '0')}"
      bounds: { x: ${x}, "y": ${y}, width: 190, height: 260 }\n`;
  }).join('');
  await writeFile(
    stageFile(),
    `id: populated
label: Populated Stage
data:
  space: canvas-2d
  nodes:
    - id: camera
      camera:
        projection: canvas-2d
        referenceSize: [1920, 1080]
${blocks}  outputs:
    - camera: { compositionInstances: [], terminal: [camera] }
      target: { kind: viewport }
`,
  );
  await mkdir(path.join(project, 'records/rooms'), { recursive: true });
  await mkdir(path.join(project, 'records/assets'), { recursive: true });
  await mkdir(path.join(project, 'assets/data'), { recursive: true });
  await writeFile(path.join(project, 'assets/data/notes.txt'), 'Notes');
  await writeFile(
    path.join(project, 'records/assets/notes.yaml'),
    'id: notes\nlabel: Notes\ndata:\n  kind: text\n  source: { type: project-file, path: assets/data/notes.txt }\n  imageMetadata: null\n  attachments: []\n  aliases: []\n',
  );
  await writeFile(
    path.join(project, 'records/rooms/hall.yaml'),
    `id: hall
label: Hall
data:
  displayName: Hall
  stages:
    - { slotId: world, stage: populated }
`,
  );
  const projectFile = path.join(project, 'project.yaml');
  await writeFile(
    projectFile,
    `${await readFile(projectFile, 'utf8')}\nentrypoint: { kind: room, id: hall }\n`,
  );
  await toolbar({ command: 'open-project', projectPath: project });
  await openStage();
  await sleep(4000);
  await shot('1-populated');
  const animations = await readdir(path.join(project, 'records/animations')).catch(() => []);
  assert.deepEqual(animations, [], 'The Project must start without Animations.');

  // Record renderer stalls for the whole session.
  await page.evaluate(() => {
    window.stalls = [];
    let last = performance.now();
    const tick = () => {
      const now = performance.now();
      window.stalls.push(now - last);
      last = now;
      setTimeout(tick, 16);
    };
    tick();
    window.videoEvents = [];
    window.noveltea.onVideoPreparationEvent(({ tasks }) => {
      const [task] = tasks;
      const last = window.videoEvents.at(-1);
      if (task && (last?.state !== task.state || last?.phase !== task.phase))
        window.videoEvents.push({ at: Date.now(), state: task.state, phase: task.phase });
    });
  });

  await writeFile(hold, '');
  const start = Date.now();
  const assetId = await importClip(clip);
  report.importToAssetMs = Date.now() - start;
  // Placed and edited while FFmpeg is still working on the clip.
  await openStage();
  const viewport = page.locator('[data-stage-viewport-input]').first();
  await viewport.waitFor();
  report.importToEditableStageMs = Date.now() - start;
  await page.getByRole('button', { name: 'Add Stage node' }).first().click();
  await page.getByPlaceholder('Search node types…').fill('video');
  await page.getByRole('menuitem').filter({ hasText: 'Video' }).first().click();
  await page.getByRole('dialog').getByText(assetId, { exact: true }).first().click();
  const position = page.getByLabel('Position X', { exact: true }).first();
  await position.waitFor();
  report.importToPlacedMs = Date.now() - start;
  await shot('2-placed');
  const type = async (value) => {
    await position.fill(String(value));
    await position.press('Enter');
  };
  const placed = await position.inputValue();
  await type(300);
  await toolbar({ command: 'undo' });
  await until(async () => (await position.inputValue()) === placed, 'undo restores the placement');
  await toolbar({ command: 'redo' });
  await until(async () => Number(await position.inputValue()) === 300, 'redo restores the edit');
  await toolbar({ command: 'save' });
  await until(async () => /video/.test(await readFile(stageFile(), 'utf8')), 'the edit is saved');
  report.importToSavedMs = Date.now() - start;
  report.stateWhenSaved = await state(assetId);
  assert.notEqual(report.stateWhenSaved, 'ready', 'The edits must not wait for preparation.');

  // Hold a viewport drag until preparation finishes underneath it.
  const box = await viewport.boundingBox();
  const readout = () => position.inputValue().then(Number);
  // The clip covers the upper left of the viewport.
  const grip = { x: box.x + box.width * 0.35, y: box.y + box.height * 0.4 };
  let step = 0;
  const drag = async (from, steps) => {
    for (let index = 0; index < steps; index += 1) {
      await page.mouse.move(grip.x + from + index, grip.y + 30);
      await sleep(50);
    }
  };
  // The preview may still be applying the last edit, so grab again until the clip follows.
  report.dragAttempts = 0;
  while ((await readout()) === 300) {
    await page.mouse.up();
    report.dragAttempts += 1;
    assert(report.dragAttempts < 20, 'The clip cannot be dragged before the picture exists.');
    await page.mouse.move(grip.x, grip.y);
    await sleep(500);
    await page.mouse.down();
    await drag(20, 20);
  }
  assert.notEqual(await state(assetId), 'ready');
  const encoded = await until(
    async () => /^(\d+)\tdone/m.exec(await readFile(traceLog, 'utf8'))?.[1],
    'the encode finishes',
    600000,
  );
  report.importToEncodedMs = Number(encoded) - start;
  report.encodeMs = Number(encoded) - (await encodes())[0].at;
  const held = await readout();
  await rm(hold);
  const released = Date.now();
  while ((await state(assetId)) !== 'ready') {
    step += 1;
    await page.mouse.move(grip.x + 40 + (step % 20), grip.y + 30);
    await sleep(50);
    assert(Date.now() - released < 60000, 'Preparation did not finish.');
  }
  report.encodedToReadyMs = Date.now() - released;
  await drag(60, 20);
  await shot('3-prepared-during-drag');
  await page.mouse.up();
  await sleep(1000);
  report.positionAfterDrag = await readout();
  assert(
    report.positionAfterDrag > held,
    `The drag must survive the finished picture (${held}, ${report.positionAfterDrag}).`,
  );
  await toolbar({ command: 'undo' });
  await until(async () => (await readout()) === 300, 'one undo reverts the whole drag');
  await toolbar({ command: 'redo' });
  await until(async () => (await readout()) === report.positionAfterDrag, 'redo restores the drag');
  await toolbar({ command: 'save' });
  await sleep(1500);
  report.stalls = await page.evaluate(() => {
    const sorted = [...window.stalls].sort((left, right) => left - right);
    return {
      samples: sorted.length,
      p50: sorted[Math.floor(sorted.length * 0.5)],
      p99: sorted[Math.floor(sorted.length * 0.99)],
      max: sorted.at(-1),
    };
  });
  report.events = await page.evaluate(
    (from) => window.videoEvents.map((event) => ({ ...event, at: event.at - from })),
    start,
  );
  assert.deepEqual(await readdir(path.join(project, 'records/animations')).catch(() => []), []);
  report.coldEncodes = (await encodes()).length;
  assert.equal(report.coldEncodes, 1, 'One import must cost one encode.');

  // Warm reopen, another placement and Play must all reuse that picture.
  await app.close();
  const warm = Date.now();
  await launch();
  await explorer('Stages').first().waitFor();
  await openStage();
  await until(async () => (await status(assetId))?.state === 'ready', 'warm reopen is ready');
  report.warmReadyMs = Date.now() - warm;
  await sleep(4000);
  await shot('4-warm-reopen');
  await toolbar({ command: 'play-game' });
  // Resident previews keep hidden or clipped frames, so take the visible part of the largest one.
  const playArea = () =>
    page.evaluate(() => {
      const areas = [...document.querySelectorAll('iframe')]
        .filter((frame) => frame.checkVisibility({ visibilityProperty: true }))
        .map((frame) => frame.getBoundingClientRect())
        .map(({ x, y, right, bottom }) => ({
          x: Math.max(x, 0),
          y: Math.max(y, 0),
          width: Math.min(right, innerWidth) - Math.max(x, 0),
          height: Math.min(bottom, innerHeight) - Math.max(y, 0),
        }))
        .filter((area) => area.width > 100 && area.height > 100);
      return areas.sort((left, right) => right.width * right.height - left.width * left.height)[0];
    });
  await until(playArea, 'Play opens');
  // The title screen keeps Start just above the middle.
  await until(
    async () => {
      const frame = await playArea();
      if (!frame) return false;
      await page.mouse.click(frame.x + frame.width / 2, frame.y + frame.height * 0.46);
      await sleep(1000);
      return (await yellowPixels(frame)) > 1000;
    },
    'Play shows the video',
    120000,
  );
  await shot('5-play');
  report.encodesAfterReopenAndPlay = (await encodes()).length;
  assert.equal(report.encodesAfterReopenAndPlay, 1, 'Reopen and Play must reuse the picture.');

  // Interrupted work resumes on reopen. Cancelled work waits for the author.
  const second = path.join(temp, 'second.mp4');
  const third = path.join(temp, 'third.mp4');
  const web = path.join(temp, 'ready-made.webm');
  const variant = (file, filter, ...codec) => {
    const input = ['-loglevel', 'error', '-y', '-i', clip, '-vf', filter];
    const made = spawnSync(ffmpeg, [...input, ...codec, file], { encoding: 'utf8' });
    assert.equal(made.status, 0, made.stderr);
  };
  variant(second, 'hflip', '-c:v', 'mpeg4', '-q:v', '2');
  variant(third, 'vflip', '-c:v', 'mpeg4', '-q:v', '2');
  const bt709 = 'setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv';
  const tags = ['-color_primaries', 'bt709', '-color_trc', 'bt709', '-colorspace', 'bt709'];
  variant(
    web,
    `scale=640:360:out_color_matrix=bt709:out_range=tv,setsar=1,format=yuv420p,trim=duration=2,${bt709}`,
    '-c:v',
    'libvpx-vp9',
    '-g',
    '15',
    ...tags,
    '-color_range',
    'tv',
    '-map_metadata',
    '-1',
    '-an',
  );
  const interrupted = await importClip(second);
  await until(async () => (await encodes()).length === 2, 'the second encode starts');
  await app.close();
  await launch();
  await explorer('Stages').first().waitFor();
  await until(
    async () => (await encodes()).length === 3,
    'interrupted work resumes on reopen',
    60000,
  );
  await until(async () => (await state(interrupted)) === 'ready', 'resumed work finishes', 600000);

  const cancelled = await importClip(third);
  await until(async () => (await encodes()).length === 4, 'the third encode starts');
  await invoke('cancelVideoPreparation', cancelled);
  await until(async () => (await state(cancelled)) === 'cancelled', 'cancel stops the work');
  await app.close();
  await launch();
  await explorer('Stages').first().waitFor();
  await sleep(8000);
  report.cancelledAfterReopen = await state(cancelled);
  assert.equal(report.cancelledAfterReopen, 'cancelled');
  assert.equal((await encodes()).length, 4, 'Cancelled work must not restart by itself.');
  await invoke('resumeVideoPreparation', cancelled);
  await until(async () => (await state(cancelled)) === 'ready', 'resume finishes', 600000);
  assert.equal((await encodes()).length, 5);

  // A source the runtime can already play is not encoded again.
  const readyMade = await importClip(web);
  await until(
    async () => (await state(readyMade)) === 'ready',
    'a compatible source is ready',
    60000,
  );
  assert.equal((await encodes()).length, 5, 'A compatible source must not be encoded.');
  report.result = 'passed';
  console.log(JSON.stringify(report, null, 1));
} catch (error) {
  await shot('failure');
  console.error(
    (
      await page
        ?.locator('body')
        .innerText()
        .catch(() => '')
    )?.slice(0, 3000),
  );
  throw error;
} finally {
  await app?.close();
  if (!process.env.NOVELTEA_KEEP_CERTIFICATION) await rm(temp, { recursive: true, force: true });
  else console.log(`Kept ${temp}`);
}
