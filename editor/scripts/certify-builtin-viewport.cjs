const assert = require('node:assert/strict');
const fs = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');
const { app, BrowserWindow, ipcMain } = require('electron');

// Real Electron / native WASM witness. The test parent server exists only in
// this certification; both actual previews share the production loopback server.
const scriptIndex = process.argv.findIndex((arg) => arg.endsWith('certify-builtin-viewport.cjs'));
const root = path.resolve(
  process.argv.slice(scriptIndex + 1).find((arg) => !arg.startsWith('--')) ||
    path.join(__dirname, '../../build/web-editor-preview/apps/editor_preview'),
);
const scratch = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-builtin-viewport-'));
app.setPath('userData', scratch);
app.commandLine.appendSwitch('use-gl', 'angle');
app.commandLine.appendSwitch('use-angle', 'swiftshader');
app.commandLine.appendSwitch('enable-unsafe-swiftshader');
process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = root;

async function run() {
  const { build } = await import('vite');
  const { default: react } = await import('@vitejs/plugin-react');
  const editorRoot = path.join(__dirname, '..');
  async function bundle(entry, format, external = []) {
    const result = await build({
      root: editorRoot,
      configFile: false,
      logLevel: 'error',
      define: { 'process.env.NODE_ENV': JSON.stringify('production') },
      plugins: [react()],
      resolve: { alias: { '@': path.join(editorRoot, 'src/renderer') } },
      build: {
        write: false,
        minify: false,
        lib: { entry, name: 'BuiltinViewportWitness', formats: [format] },
        rollupOptions: { external },
      },
    });
    const output = (Array.isArray(result) ? result.flatMap((r) => r.output) : result.output).filter(
      (item) => item.type === 'chunk',
    );
    assert.equal(output.length, 1);
    return output[0].code;
  }
  const mainModule = path.join(scratch, 'preview-server.cjs');
  fs.writeFileSync(
    mainModule,
    await bundle(
      path.join(editorRoot, 'src/main/engine-preview-server.ts'),
      'cjs',
      (id) => id === 'electron' || id.startsWith('node:'),
    ),
  );
  const { EnginePreviewServer } = require(mainModule);
  const preview = new EnginePreviewServer();
  const parentBundle = await bundle(
    path.join(__dirname, 'certify-builtin-viewport-host.tsx'),
    'iife',
  );
  const preload = path.join(scratch, 'preload.cjs');
  fs.writeFileSync(
    preload,
    await bundle(path.join(editorRoot, 'src/preload.ts'), 'cjs', ['electron']),
  );
  ipcMain.handle('noveltea:get-builtin-preview-session', (_event, scene) => {
    assert.equal(scene, 'viewport-demo');
    return preview.getBuiltinSession(scene);
  });
  const parent = http.createServer((req, res) => {
    res.setHeader('Cross-Origin-Opener-Policy', 'same-origin');
    res.setHeader('Cross-Origin-Embedder-Policy', 'require-corp');
    if (req.url === '/bundle.js') {
      res.setHeader('Content-Type', 'text/javascript; charset=utf-8');
      return res.end(parentBundle);
    }
    res.setHeader('Content-Type', 'text/html; charset=utf-8');
    res.end(`<!doctype html><style>
      body{margin:0;background:#222;color:white;font:14px sans-serif}
      [data-builtin-viewport-ready]{position:relative;width:640px;height:360px;overflow:hidden}
      [data-builtin-viewport-ready]>div:first-child,[data-stage-viewport-input]{position:absolute;inset:0}
      iframe{width:100%;height:100%;border:0}
      [data-stage-viewport-input]{z-index:10}
      [data-builtin-viewport-ready]>div:last-child:not([data-stage-viewport-input]){position:absolute;inset:0;pointer-events:none}
      [data-builtin-viewport-ready="true"]>div:first-child{pointer-events:none}
      </style><div id="host"></div><script src="/bundle.js"></script>`);
  });
  await new Promise((resolve) => parent.listen(0, '127.0.0.1', resolve));
  const win = new BrowserWindow({
    width: 900,
    height: 720,
    show: true,
    webPreferences: { preload, contextIsolation: true, sandbox: true },
  });
  win.webContents.on('console-message', (details) => {
    if (details.level === 'error' || details.level === 'warning') console.error(details.message);
  });
  const evaluate = (code) => win.webContents.executeJavaScript(code);
  const metrics = () => ({
    frames: win.webContents.mainFrame.framesInSubtree.length,
    processes: app
      .getAppMetrics()
      .map(({ type, memory }) => ({ type, workingSetKiB: memory.workingSetSize })),
  });
  const wait = async (expression, label) => {
    const end = Date.now() + 30000;
    while (Date.now() < end) {
      if (await evaluate(expression)) return;
      await new Promise((resolve) => setTimeout(resolve, 100));
    }
    throw new Error(
      label +
        ': ' +
        (await evaluate('document.body.innerText + JSON.stringify(window.projectMessages || [])')),
    );
  };
  try {
    await win.loadURL('http://127.0.0.1:' + parent.address().port);
    await wait('!!document.querySelector("#mount")', 'lazy proof host available');
    assert.equal(await evaluate('document.querySelectorAll("iframe").length'), 0);
    const baselineMetrics = metrics();
    const start = Date.now();
    await evaluate('document.querySelector("#mount").click()');
    await wait(
      '!!document.querySelector(\'[data-builtin-viewport-ready="true"]\')',
      'built-in native document admission',
    );
    assert.equal(
      await evaluate('new URL(document.querySelector("iframe").src).searchParams.get("builtin")'),
      'viewport-demo',
    );
    const firstReadyMs = Date.now() - start;
    const admittedMetrics = metrics();
    const revision = () =>
      evaluate(
        'document.querySelector("[data-builtin-viewport-ready]").dataset.builtinViewportRevision',
      );
    const firstRevision = await revision();
    const bounds = await evaluate(
      '(() => { const r = document.querySelector("[data-stage-viewport-input]").getBoundingClientRect(); return {x:r.x,y:r.y,w:r.width,h:r.height}; })()',
    );
    const pixels = async () => {
      await new Promise((resolve) => setTimeout(resolve, 150));
      return (
        await win.webContents.capturePage({
          x: Math.round(bounds.x),
          y: Math.round(bounds.y),
          width: Math.round(bounds.w),
          height: Math.round(bounds.h),
        })
      ).toBitmap();
    };
    const changedPixels = (a, b) => {
      assert.equal(a.length, b.length);
      let changed = 0;
      for (let i = 0; i < a.length; i += 4)
        if (
          Math.abs(a[i] - b[i]) + Math.abs(a[i + 1] - b[i + 1]) + Math.abs(a[i + 2] - b[i + 2]) >
          40
        )
          changed++;
      return changed;
    };
    const styleMessages =
      'builtinWitness.outgoing.filter(m => m.type === "set-stage-viewport-style")';
    await wait(styleMessages + '.length > 0', 'initial native style');
    const styleAcknowledged = `builtinWitness.incoming.some(m => m.type === "command-result" && m.requestId === ${styleMessages}.at(-1)?.requestId && m.ok === true)`;
    await wait(styleAcknowledged, 'initial style admitted by the built-in widget');
    const beforeStyle = await pixels();
    const documentCount = await evaluate(
      'builtinWitness.outgoing.filter(m => m.type === "apply-focused-editor-document").length',
    );
    await evaluate(`document.querySelector('input[aria-label="Gizmo size"]').focus()`);
    win.webContents.sendInputEvent({ type: 'keyDown', keyCode: 'End' });
    win.webContents.sendInputEvent({ type: 'keyUp', keyCode: 'End' });
    await wait(
      styleMessages + '.at(-1)?.style.gizmoSize === 200',
      'slider publishes live native size',
    );
    await wait(styleAcknowledged, 'native size acknowledged');
    const sizedPixels = await pixels();
    const styleChangedPixels = changedPixels(beforeStyle, sizedPixels);
    assert.ok(styleChangedPixels > 100, 'size preference changes real native pixels');
    assert.equal(await revision(), firstRevision);
    await evaluate(
      `Array.from(document.querySelectorAll('label')).find(l => l.textContent.trim() === 'Show hit regions').querySelector('input').click()`,
    );
    await wait(styleMessages + '.at(-1)?.showHitRegions === true', 'native hit region diagnostic');
    await wait(styleAcknowledged, 'native diagnostic acknowledged');
    const diagnosticChangedPixels = changedPixels(await pixels(), sizedPixels);
    assert.ok(diagnosticChangedPixels > 100);
    await evaluate(
      `Array.from(document.querySelectorAll('label')).find(l => l.textContent.trim() === 'Show hit regions').querySelector('input').click()`,
    );
    await evaluate(
      `Array.from(document.querySelectorAll('button')).find(b => b.textContent === 'Restore defaults').click()`,
    );
    await wait(
      styleMessages +
        '.at(-1)?.style.gizmoSize === 80 && !' +
        styleMessages +
        '.at(-1)?.showHitRegions',
      'restore viewport defaults',
    );
    await wait(styleAcknowledged, 'restored style acknowledged');
    const beforeTolerance = await pixels();
    await evaluate('document.querySelector(\'input[aria-label="Handle pick tolerance"]\').focus()');
    win.webContents.sendInputEvent({ type: 'keyDown', keyCode: 'End' });
    win.webContents.sendInputEvent({ type: 'keyUp', keyCode: 'End' });
    await wait(
      styleMessages +
        '.at(-1)?.style.pickTolerance === .25 && ' +
        styleMessages +
        '.at(-1)?.showHitRegions',
      'tolerance adjustment reveals native diagnostic',
    );
    await wait(styleAcknowledged, 'temporary tolerance diagnostic acknowledged');
    const toleranceFrame = await pixels();
    const toleranceChangedPixels = changedPixels(toleranceFrame, beforeTolerance);
    let fullToleranceEnergy = 0;
    for (let i = 0; i < toleranceFrame.length; i += 4)
      fullToleranceEnergy +=
        Math.abs(toleranceFrame[i] - beforeTolerance[i]) +
        Math.abs(toleranceFrame[i + 1] - beforeTolerance[i + 1]) +
        Math.abs(toleranceFrame[i + 2] - beforeTolerance[i + 2]);
    assert.ok(toleranceChangedPixels > 100, 'temporary tolerance diagnostic changes native pixels');
    await wait(
      styleMessages +
        '.at(-1)?.style.pickTolerance === .25 && !' +
        styleMessages +
        '.at(-1)?.showHitRegions && ' +
        styleMessages +
        '.at(-1)?.fadeHitRegions === true',
      'tolerance diagnostic begins native fade',
    );
    await wait(styleAcknowledged, 'tolerance fade acknowledged');
    // Sample several presented frames instead of assuming that the first
    // screenshot after the acknowledgment lands in the middle of the fade.
    // Measure total color difference, not just pixels above a fixed threshold.
    const fadeEnergy = (image) => {
      let total = 0;
      for (let i = 0; i < image.length; i += 4)
        total +=
          Math.abs(image[i] - beforeTolerance[i]) +
          Math.abs(image[i + 1] - beforeTolerance[i + 1]) +
          Math.abs(image[i + 2] - beforeTolerance[i + 2]);
      return total;
    };
    const energies = [];
    const fadeEnd = Date.now() + 550;
    do {
      const image = (
        await win.webContents.capturePage({
          x: Math.round(bounds.x),
          y: Math.round(bounds.y),
          width: Math.round(bounds.w),
          height: Math.round(bounds.h),
        })
      ).toBitmap();
      energies.push(fadeEnergy(image));
      await new Promise((resolve) => setTimeout(resolve, 25));
    } while (Date.now() < fadeEnd);
    assert.ok(
      energies.some((energy) => energy > 0 && energy < fullToleranceEnergy * 0.95),
      'diagnostic must be partially visible during fade: ' +
        JSON.stringify({ fullToleranceEnergy, energies }),
    );
    await new Promise((resolve) => setTimeout(resolve, 500));
    assert.ok(
      changedPixels(await pixels(), beforeTolerance) < 100,
      'diagnostic disappears without changing visible gizmo',
    );
    // Exercise Chromium's actual range control, not synthetic change events.
    // A stationary hold must survive both the hold delay and fade duration.
    const toleranceBounds = await evaluate(`(() => {
      const r = document.querySelector('input[aria-label="Handle pick tolerance"]').getBoundingClientRect();
      return { x: r.x, y: r.y, w: r.width, h: r.height };
    })()`);
    const sliderPoint = (fraction) => ({
      x: Math.round(toleranceBounds.x + fraction * toleranceBounds.w),
      y: Math.round(toleranceBounds.y + toleranceBounds.h / 2),
    });
    win.webContents.sendInputEvent({
      type: 'mouseDown',
      button: 'left',
      clickCount: 1,
      ...sliderPoint(0.3),
    });
    await wait(
      styleMessages +
        '.at(-1)?.showHitRegions && ' +
        styleMessages +
        '.at(-1)?.style.pickTolerance < .25',
      'pointer press reveals tolerance',
    );
    win.webContents.sendInputEvent({
      type: 'mouseMove',
      ...sliderPoint(0.7),
      modifiers: ['leftButtonDown'],
    });
    await wait(
      styleMessages + '.at(-1)?.style.pickTolerance > .12',
      'native range drag changes tolerance',
    );
    await wait(styleAcknowledged, 'drag style acknowledged');
    await new Promise((resolve) => setTimeout(resolve, 3000));
    assert.equal(
      await evaluate(styleMessages + '.at(-1)?.showHitRegions'),
      true,
      'stationary pointer hold keeps diagnostic visible',
    );
    win.webContents.sendInputEvent({
      type: 'mouseUp',
      button: 'left',
      clickCount: 1,
      ...sliderPoint(0.7),
    });
    await wait(styleMessages + '.at(-1)?.fadeHitRegions === true', 'release starts tolerance fade');
    await wait(styleAcknowledged, 'release fade acknowledged');
    await new Promise((resolve) => setTimeout(resolve, 500));
    await evaluate(
      `Array.from(document.querySelectorAll('button')).find(b => b.textContent === 'Restore defaults').click()`,
    );
    await wait(styleMessages + '.at(-1)?.style.pickTolerance === .1', 'restore default tolerance');
    await wait(styleAcknowledged, 'default tolerance acknowledged');
    assert.equal(await revision(), firstRevision);
    assert.equal(
      await evaluate(
        'builtinWitness.outgoing.filter(m => m.type === "apply-focused-editor-document").length',
      ),
      documentCount,
    );
    const initialPixels = await pixels();
    const point = (x, y) => ({
      x: Math.round(bounds.x + bounds.w * x),
      y: Math.round(bounds.y + bounds.h * y),
    });
    const move = async (x, y) => {
      win.webContents.sendInputEvent({ type: 'mouseMove', ...point(x, y) });
      await new Promise((resolve) => setTimeout(resolve, 100));
      return evaluate('document.querySelector("[data-stage-viewport-input]").style.cursor');
    };
    // Seek a native hit on the initial selected box; the actual cursor comes
    // back through the coalesced StageViewportInputSurface hover route.
    async function seek(center = 0.5) {
      for (const y of [0.5, 0.45, 0.55, 0.4, 0.6]) {
        for (const dx of [0, 0.03, -0.03, 0.06, -0.06, 0.09, -0.09, 0.12, -0.12]) {
          const x = center + dx;
          const cursor = await move(x, y);
          if (cursor === 'move' || cursor === 'grab') return [x, y];
        }
      }
      throw new Error('No native transform handle hit in the demo');
    }
    async function drag(hit, cancel = false) {
      const from = point(...hit);
      const to = point(hit[0] + 0.07, hit[1] + 0.025);
      win.webContents.sendInputEvent({ type: 'mouseDown', ...from, button: 'left', clickCount: 1 });
      await new Promise((resolve) => setTimeout(resolve, 80));
      win.webContents.sendInputEvent({ type: 'mouseMove', ...to, modifiers: ['leftButtonDown'] });
      await new Promise((resolve) => setTimeout(resolve, 100));
      if (cancel) {
        win.webContents.sendInputEvent({ type: 'keyDown', keyCode: 'Escape' });
        win.webContents.sendInputEvent({ type: 'keyUp', keyCode: 'Escape' });
      }
      win.webContents.sendInputEvent({ type: 'mouseUp', ...to, button: 'left', clickCount: 1 });
    }
    const releases =
      'builtinWitness.incoming.filter(m => m.type === "stage-viewport-drag" && m.phase === "release")';
    const deltas = 'builtinWitness.outgoing.filter(m => m.type === "apply-stage-transform-delta")';
    await evaluate('builtinWitness.holdDelta = true');
    await drag(await seek());
    await wait('!!builtinWitness.held', 'first real release held before admission');
    assert.equal(await revision(), firstRevision);
    await drag(await seek(0.57));
    await wait(releases + '.length === 2', 'second real release before first acknowledgment');
    assert.equal(await evaluate(deltas + '.length'), 1);
    assert.equal(await revision(), firstRevision);
    const speculativePixels = await pixels();
    const speculativeChangedPixels = changedPixels(initialPixels, speculativePixels);
    assert.ok(
      speculativeChangedPixels > 100,
      'speculative gesture must affect rendered pixels before acknowledgment',
    );
    await evaluate('builtinWitness.held()');
    await wait(deltas + '.length === 2', 'second delta sent after first acknowledgment');
    const secondDelta = await evaluate(deltas + '[1].delta');
    await wait(
      `document.querySelector("[data-builtin-viewport-ready]").dataset.builtinViewportRevision === ${JSON.stringify(secondDelta.nextRevision)}`,
      'both real released transforms acknowledged',
    );
    const firstDelta = await evaluate(deltas + '[0].delta');
    assert.equal(secondDelta.baseRevision, firstDelta.nextRevision);
    assert.notDeepEqual(firstDelta.transforms, secondDelta.transforms);
    assert.notDeepEqual(firstDelta.retiredOverlayIds, secondDelta.retiredOverlayIds);
    assert.ok(await revision());
    const transformedRevision = await revision();
    await drag(await seek(0.64), true);
    await wait(
      'builtinWitness.incoming.some(m => m.type === "stage-viewport-drag" && m.phase === "cancel")',
      'real gesture cancellation',
    );
    assert.equal(await revision(), transformedRevision);
    assert.equal(await evaluate(deltas + '.length'), 2);
    const beforeOrbit = await pixels();
    const orbitFrom = point(0.5, 0.5);
    const orbitTo = point(0.61, 0.57);
    win.webContents.sendInputEvent({
      type: 'mouseDown',
      ...orbitFrom,
      button: 'right',
      clickCount: 1,
    });
    await new Promise((resolve) => setTimeout(resolve, 80));
    win.webContents.sendInputEvent({
      type: 'mouseMove',
      ...orbitTo,
      modifiers: ['rightButtonDown'],
    });
    win.webContents.sendInputEvent({ type: 'mouseUp', ...orbitTo, button: 'right', clickCount: 1 });
    assert.ok(
      changedPixels(beforeOrbit, await pixels()) > 100,
      'native orbit changes rendered pixels',
    );
    assert.equal(await revision(), transformedRevision);
    assert.equal(await evaluate(deltas + '.length'), 2);
    const builtin = await preview.getBuiltinSession('viewport-demo');
    const originalFrame = await evaluate('document.querySelector("iframe").src');
    assert.ok(originalFrame.startsWith(builtin.origin));
    const projectRoot = path.join(scratch, 'project');
    fs.mkdirSync(projectRoot);
    fs.writeFileSync(path.join(projectRoot, 'private.txt'), 'private');
    preview.setProjectFilePath(path.join(projectRoot, 'project.yaml'));
    const project = await preview.getSession();
    assert.notEqual(builtin.origin, project.origin);
    assert.equal(new URL(builtin.origin).port, new URL(project.origin).port);
    await evaluate(`window.projectReady = false; window.projectMessages = [];
      const frame = document.createElement('iframe');
      frame.style.cssText = 'width:240px;height:135px';
      frame.setAttribute('sandbox', 'allow-scripts allow-same-origin');
      frame.setAttribute('allow', 'cross-origin-isolated');
      frame.src = ${JSON.stringify(project.url + '&audio=0&demo=none&noImgui=1')};
      window.addEventListener('message', event => {
        if (event.source === frame.contentWindow) window.projectMessages.push([event.origin,event.data?.type]);
        if (event.source !== frame.contentWindow || event.origin !== ${JSON.stringify(project.origin)} ||
          event.data?.type !== 'noveltea-preview-hello' ||
          event.data?.sessionToken !== ${JSON.stringify(project.sessionToken)} || window.projectPort) return;
        const channel = new MessageChannel();
        window.projectPort = channel.port1;
        channel.port1.onmessage = e => {
          window.projectMessages.push(e.data.type);
          if (e.data.type === 'ready') window.projectReady = true;
        };
        event.source.postMessage({ type:'noveltea-preview-connect', version:1, sessionToken:event.data.sessionToken }, event.origin, [channel.port2]);
      });
      document.body.append(frame);`);
    await wait('window.projectReady', 'concurrent native Project host');
    const concurrentMetrics = metrics();
    assert.equal(
      (
        await fetch(
          builtin.origin + '/project-assets/private.txt?sessionToken=' + project.sessionToken,
        )
      ).status,
      403,
    );
    // Leave the viewport before capturing so transient hover cannot affect
    // the before/after comparison. Wait for the native fade to settle.
    win.webContents.sendInputEvent({ type: 'mouseMove', x: 5, y: 5 });
    await new Promise((resolve) => setTimeout(resolve, 350));
    const retainedFrame = await pixels();
    const activityCount = await evaluate(
      'builtinWitness.outgoing.filter(m=>m.type==="set-preview-activity").length',
    );
    await evaluate('document.querySelector("#visibility").click()');
    await wait('!document.querySelector("[data-stage-viewport-input]")', 'hidden input surface');
    await wait(
      'builtinWitness.outgoing.some(m => m.type === "set-preview-activity" && m.active === false)',
      'native activity suspended',
    );
    await evaluate('document.querySelector("#visibility").click()');
    await wait('!!document.querySelector("[data-stage-viewport-input]")', 'retained input surface');
    assert.equal(await revision(), transformedRevision);
    await wait(
      `builtinWitness.outgoing.filter(m=>m.type==="set-preview-activity").slice(${activityCount}).some(m=>m.active===true&&m.visible===true&&builtinWitness.incoming.some(r=>r.requestId===m.requestId&&r.ok===true))`,
      'native activity resumed',
    );
    await new Promise((resolve) => setTimeout(resolve, 350));
    const resumedFrame = await pixels();
    // Changing tabs legitimately moves keyboard focus and removes the
    // viewport's border. Compare the actual rendered interior, excluding
    // that two-pixel UI decoration.
    const interior = (bytes) => {
      const width = Math.round(bounds.w);
      const height = Math.round(bounds.h);
      return Buffer.concat(
        Array.from({ length: height - 4 }, (_, row) =>
          bytes.subarray(((row + 2) * width + 2) * 4, ((row + 3) * width - 2) * 4),
        ),
      );
    };
    const retainedDifference = changedPixels(interior(retainedFrame), interior(resumedFrame));
    console.log(JSON.stringify({ phase: 'retained-demo-pixels', changed: retainedDifference }));
    assert.equal(
      retainedDifference,
      0,
      'same camera, selection and temporary scene after hide/resume',
    );
    preview.setProjectFilePath(null);
    assert.equal(
      (
        await fetch(
          project.origin + '/project-assets/private.txt?sessionToken=' + project.sessionToken,
        )
      ).status,
      403,
    );
    assert.equal(await evaluate('document.querySelector("iframe").src'), originalFrame);
    await evaluate(
      'Array.from(document.querySelectorAll("button")).find(b => b.textContent === "Reset scene").click()',
    );
    await wait(
      '!!document.querySelector(\'[data-builtin-viewport-ready="true"]\')',
      'reset native document',
    );
    assert.notEqual(await revision(), transformedRevision);
    const resetRevision = await revision();
    await evaluate('document.querySelector("#mount").click()');
    await wait('!document.querySelector("[data-builtin-viewport]")', 'built-in host disposal');
    await wait('document.querySelectorAll("iframe").length === 1', 'only Project iframe remains');
    const teardownDeadline = Date.now() + 10000;
    while (metrics().frames !== 2 && Date.now() < teardownDeadline)
      await new Promise((resolve) => setTimeout(resolve, 100));
    assert.equal(metrics().frames, 2, 'built-in native frame detached');
    await new Promise((resolve) => setTimeout(resolve, 500));
    const disposedMetrics = metrics();
    const remountStart = Date.now();
    await evaluate('document.querySelector("#mount").click()');
    await wait(
      '!!document.querySelector(\'[data-builtin-viewport-ready="true"]\')',
      'fresh native host after remount',
    );
    assert.notEqual(await revision(), resetRevision);
    assert.equal(await evaluate('builtinWitness.storesUnchanged()'), true);
    assert.equal(await evaluate('window.projectReady'), true);
    const remountReadyMs = Date.now() - remountStart;
    const worldSize = await evaluate(
      `Number(document.querySelector('input[aria-label="Gizmo size"]').value)`,
    );
    const canvasReady = '[data-viewport-space="canvas-2d"] [data-builtin-viewport-ready="true"]';
    await evaluate(
      'Array.from(document.querySelectorAll("button")).find(b => b.textContent === "Canvas2D").click()',
    );
    await wait(
      `!!document.querySelector(${JSON.stringify(canvasReady)})`,
      'Canvas2D demo admission',
    );
    assert.equal(
      await evaluate('document.querySelectorAll("[data-builtin-viewport] iframe").length'),
      1,
    );
    const canvasRevision = await revision();
    await evaluate(`document.querySelector('input[aria-label="Gizmo size"]').focus()`);
    win.webContents.sendInputEvent({ type: 'keyDown', keyCode: 'End' });
    win.webContents.sendInputEvent({ type: 'keyUp', keyCode: 'End' });
    await wait(
      `builtinWitness.outgoing.some(m=>m.type==="set-stage-viewport-style"&&m.style.gizmoSize===${worldSize}&&m.canvasStyle?.gizmoSize===200&&builtinWitness.incoming.some(r=>r.requestId===m.requestId&&r.ok===true))`,
      'independent Canvas native style acknowledgment',
    );
    assert.equal(await revision(), canvasRevision);
    await evaluate(
      'Array.from(document.querySelectorAll("button")).find(b => b.textContent === "World3D").click()',
    );
    await wait(
      `!!document.querySelector('[data-viewport-space="world-3d"] [data-builtin-viewport-ready="true"]')`,
      'World3D demo readmission',
    );
    assert.equal(
      await evaluate(`Number(document.querySelector('input[aria-label="Gizmo size"]').value)`),
      worldSize,
    );
    assert.equal(
      await evaluate('document.querySelectorAll("[data-builtin-viewport] iframe").length'),
      1,
    );
    console.log(
      JSON.stringify({
        firstReadyMs,
        realGesture: true,
        twoReleasesBeforeAck: true,
        canceledGesture: true,
        nativeCameraOrbit: true,
        storesUnchanged: true,
        remountReadyMs,
        baselineMetrics,
        speculativeChangedPixels,
        styleChangedPixels,
        diagnosticChangedPixels,
        toleranceChangedPixels,
        admittedMetrics,
        concurrentMetrics,
        disposedMetrics,
        independentViewportProfiles: true,
        retainedRevision: true,
        concurrentProjectHost: true,
        projectRevocation: true,
        hostDisposed: true,
      }),
    );
  } finally {
    win.destroy();
    await preview.stop();
    await new Promise((resolve) => parent.close(resolve));
  }
}

app
  .whenReady()
  .then(run)
  .then(
    () => app.exit(0),
    (error) => {
      console.error(error);
      app.exit(1);
    },
  );
