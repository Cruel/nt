// Linux packaged-editor witness. The final Settings consumer is #698, so
// mount the proof component through the isolated test-only DevTools connection.
// All acquisition, authorization, iframe loading and native work use the
// packaged application's actual main process, preload, CSP and engine files.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { build } from 'vite';
import react from '@vitejs/plugin-react';

const editor = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const pointer = JSON.parse(
  await readFile(path.join(editor, 'out/electron-builder/latest-package.json'), 'utf8'),
);
const executable = process.argv[2] ?? pointer.executable;
const scratch = await mkdtemp(path.join(os.tmpdir(), 'noveltea-packaged-viewport-'));
const projectDirectory = path.join(scratch, 'Viewport Project');
const port = 19000 + (process.pid % 1500);
const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
function killProcessGroup(pid) {
  if (typeof pid !== 'number') return;
  try {
    process.kill(-pid, 'SIGKILL');
  } catch (error) {
    if (error.code !== 'ESRCH') throw error;
  }
}
const bundle = await build({
  root: editor,
  configFile: false,
  logLevel: 'error',
  define: { 'process.env.NODE_ENV': JSON.stringify('production') },
  plugins: [react()],
  resolve: { alias: { '@': path.join(editor, 'src/renderer') } },
  build: {
    write: false,
    minify: false,
    lib: {
      entry: path.join(editor, 'scripts/certify-builtin-viewport-host.tsx'),
      name: 'PackagedViewportWitness',
      formats: ['iife'],
    },
  },
});
const chunks = (Array.isArray(bundle) ? bundle.flatMap((r) => r.output) : bundle.output).filter(
  (item) => item.type === 'chunk',
);
assert.equal(chunks.length, 1);
const child = spawn(
  'xvfb-run',
  [
    '-a',
    executable,
    '--no-sandbox',
    '--ozone-platform=x11',
    '--use-gl=angle',
    '--use-angle=swiftshader',
    '--enable-unsafe-swiftshader',
    `--remote-debugging-port=${port}`,
  ],
  {
    cwd: scratch,
    detached: true,
    env: {
      ...process.env,
      XDG_CONFIG_HOME: path.join(scratch, 'config'),
      XDG_CACHE_HOME: path.join(scratch, 'cache'),
    },
    stdio: ['ignore', 'ignore', 'pipe'],
  },
);
let stderr = '';
child.stderr.on('data', (chunk) => {
  stderr = (stderr + chunk).slice(-6000);
});
let socket;
try {
  let target;
  for (let attempt = 0; attempt < 150; attempt++) {
    if (child.exitCode !== null) throw new Error('Packaged editor exited: ' + stderr);
    try {
      const pages = await fetch(`http://127.0.0.1:${port}/json/list`).then((r) => r.json());
      target = pages.find((page) => page.url === 'noveltea-editor://app/index.html');
      if (target) break;
    } catch {}
    await pause(200);
  }
  assert.ok(target, 'Packaged editor not found: ' + stderr);
  socket = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => {
    socket.addEventListener('open', resolve, { once: true });
    socket.addEventListener('error', reject, { once: true });
  });
  const pending = new Map();
  let nextId = 0;
  socket.addEventListener('message', (event) => {
    const message = JSON.parse(event.data);
    pending.get(message.id)?.(message);
    pending.delete(message.id);
  });
  const send = (method, params = {}) =>
    new Promise((resolve, reject) => {
      const id = ++nextId;
      const timer = setTimeout(() => {
        pending.delete(id);
        reject(new Error('CDP timeout: ' + method));
      }, 30000);
      pending.set(id, (message) => {
        clearTimeout(timer);
        if (message.error) reject(new Error(JSON.stringify(message.error)));
        else resolve(message.result);
      });
      socket.send(JSON.stringify({ id, method, params }));
    });
  const evaluate = async (expression) => {
    const result = await send('Runtime.evaluate', {
      expression,
      returnByValue: true,
      awaitPromise: true,
      allowUnsafeEvalBlockedByCSP: false,
    });
    if (result.exceptionDetails) throw new Error(JSON.stringify(result.exceptionDetails));
    return result.result.value;
  };
  const wait = async (expression, label) => {
    const end = Date.now() + 30000;
    while (Date.now() < end) {
      try {
        if (await evaluate(expression)) return;
      } catch (error) {
        if (!String(error).includes('Cannot find default execution context')) throw error;
      }
      await pause(100);
    }
    throw new Error(
      label + ': ' + (await evaluate('document.body.innerText.slice(0,2000)')) + '\n' + stderr,
    );
  };
  await wait(
    'typeof window.noveltea?.getBuiltinPreviewSession === "function" && document.body?.innerText?.length > 0',
    'packaged preload ready',
  );
  assert.equal(
    await evaluate(
      `window.noveltea.getBuiltinPreviewSession('arbitrary').then(() => false, () => true)`,
    ),
    true,
  );
  assert.equal(
    await evaluate(
      `window.noveltea.getEnginePreviewSession('11111111-1111-4111-8111-111111111111').then(() => false, () => true)`,
    ),
    true,
  );
  await evaluate(`(() => {
    const host = document.createElement('div');
    host.id = 'host';
    host.style.cssText = 'position:fixed;left:10px;top:10px;width:640px;background:#222;color:white;z-index:2147483647';
    document.body.append(host);
  })()`);
  const start = Date.now();
  await evaluate(chunks[0].code);
  await wait('!!document.querySelector("#host #mount")', 'lazy proof host available');
  assert.equal(await evaluate('document.querySelectorAll("#host iframe").length'), 0);
  await evaluate('document.querySelector("#host #mount").click()');
  const ready = '!!document.querySelector(\'[data-builtin-viewport-ready="true"]\')';
  await wait(ready, 'packaged no-Project native Stage');
  const firstReadyMs = Date.now() - start;
  const originalFrame = await evaluate('document.querySelector("#host iframe").src');
  const builtinSession = await evaluate(
    'window.noveltea.getBuiltinPreviewSession("viewport-demo")',
  );
  assert.ok(originalFrame.startsWith(builtinSession.origin));
  const opened = await evaluate(`(async () => {
    const created = await window.noveltea.createProject({projectName:'Viewport Project',projectDirectory:${JSON.stringify(projectDirectory)}});
    if (!created.success) throw new Error(created.error);
    const opened = await window.noveltea.openProject(created.projectPath);
    if (!opened.success) throw new Error(opened.error);
    return {id:opened.projectSessionId, revision:opened.nativeWorkingRevision, manifest:opened.projectFilePath};
  })()`);
  const before = await readFile(opened.manifest);
  const project = await evaluate(
    `window.noveltea.getEnginePreviewSession(${JSON.stringify(opened.id)})`,
  );
  assert.notEqual(project.origin, builtinSession.origin);
  assert.equal(new URL(project.origin).port, new URL(builtinSession.origin).port);
  assert.equal(await evaluate('document.querySelector("#host iframe").src'), originalFrame);
  assert.equal(await evaluate('builtinWitness.storesUnchanged()'), true);
  // Mount a concurrent ordinary native Project preview on the same real listener.
  await evaluate(`(() => {
    const frame = document.createElement('iframe');
    frame.id = 'cert-project-preview';
    frame.style.cssText = 'position:fixed;right:0;bottom:0;width:240px;height:135px;z-index:2147483646';
    frame.setAttribute('sandbox','allow-scripts allow-same-origin');
    frame.setAttribute('allow','cross-origin-isolated');
    frame.src = ${JSON.stringify(project.url + '&audio=0&demo=none&noImgui=1')};
    window.addEventListener('message', event => {
      if (event.source !== frame.contentWindow || event.origin !== ${JSON.stringify(project.origin)} ||
          event.data?.type !== 'noveltea-preview-hello' || event.data.sessionToken !== ${JSON.stringify(project.sessionToken)} ||
          window.certProjectPort) return;
      const channel = new MessageChannel();
      window.certProjectPort = channel.port1;
      channel.port1.onmessage = e => { if(e.data.type === 'ready') window.certProjectReady = true; };
      event.source.postMessage({type:'noveltea-preview-connect',version:1,sessionToken:event.data.sessionToken},event.origin,[channel.port2]);
    });
    document.body.append(frame);
  })()`);
  await wait('window.certProjectReady', 'packaged concurrent Project preview');
  // Exercise the native top-level input path while the real Project is admitted.
  const rect = await evaluate(
    '(() => { const r=document.querySelector("#host [data-stage-viewport-input]").getBoundingClientRect(); return {x:r.x,y:r.y,w:r.width,h:r.height}; })()',
  );
  const initialRevision = await evaluate(
    'document.querySelector("#host [data-builtin-viewport-ready]").dataset.builtinViewportRevision',
  );
  const point = (x, y) => ({
    x: Math.round(rect.x + rect.w * x),
    y: Math.round(rect.y + rect.h * y),
  });
  let hit;
  for (const y of [0.5, 0.45, 0.55, 0.4, 0.6]) {
    for (const x of [0.5, 0.53, 0.47, 0.56, 0.44, 0.59, 0.41]) {
      await send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...point(x, y) });
      await pause(100);
      const cursor = await evaluate(
        'document.querySelector("#host [data-stage-viewport-input]").style.cursor',
      );
      if (cursor === 'move' || cursor === 'grab') {
        hit = [x, y];
        break;
      }
    }
    if (hit) break;
  }
  assert.ok(hit, 'packaged native gizmo hover not found');
  const from = point(...hit),
    to = point(hit[0] + 0.08, hit[1] + 0.025);
  await send('Input.dispatchMouseEvent', {
    type: 'mousePressed',
    ...from,
    button: 'left',
    buttons: 1,
    clickCount: 1,
  });
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...to, button: 'left', buttons: 1 });
  await send('Input.dispatchMouseEvent', {
    type: 'mouseReleased',
    ...to,
    button: 'left',
    buttons: 0,
    clickCount: 1,
  });
  await wait(
    `document.querySelector("#host [data-builtin-viewport-ready]").dataset.builtinViewportRevision !== ${JSON.stringify(initialRevision)}`,
    'packaged native transform acknowledgment',
  );
  assert.equal(await evaluate('builtinWitness.storesUnchanged()'), true);
  assert.deepEqual(await readFile(opened.manifest), before);
  await evaluate(
    `window.noveltea.nativeProjectValidate(${JSON.stringify(opened.id)},${opened.revision})`,
  );
  const reloaded = await evaluate(
    `window.noveltea.reloadEnginePreview(${JSON.stringify(opened.id)})`,
  );
  assert.deepEqual(reloaded, project);
  await evaluate('window.noveltea.closeActiveProject()');
  assert.equal(
    await evaluate(
      `window.noveltea.getEnginePreviewSession(${JSON.stringify(opened.id)}).then(() => false, () => true)`,
    ),
    true,
  );
  assert.equal(await evaluate('document.querySelector("#host iframe").src'), originalFrame);
  await evaluate('document.querySelector("#host #mount").click()');
  await wait('!document.querySelector("#host iframe")', 'packaged built-in disposed');
  console.log(
    JSON.stringify({
      firstReadyMs,
      packagedNoProject: true,
      actualProjectAdmission: true,
      concurrentProjectHost: true,
      nativeGesture: true,
      projectRevisionUnchanged: true,
      projectBytesUnchanged: true,
      projectRevocation: true,
      disposed: true,
    }),
  );
} finally {
  socket?.close();
  killProcessGroup(child.pid);
  await pause(300);
  await rm(scratch, { recursive: true, force: true });
}
