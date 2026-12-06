// #698: exercise the actual packaged Settings tab and resident project editors,
// not a separately mounted React proof host. Observe production port messages
// without substituting commands, replies, stores, or native rendering.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { cp, mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const editor = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const pointer = JSON.parse(
  await readFile(path.join(editor, 'out/electron-builder/latest-package.json'), 'utf8'),
);
const executable = process.argv[2] ?? pointer.executable;
const scratch = await mkdtemp(path.join(os.tmpdir(), 'noveltea-packaged-settings-'));
const projectDirectory = path.join(scratch, 'spatial-reference-b');
const basePort = 19000 + (process.pid % 1500);
const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
function killProcessGroup(pid) {
  if (typeof pid !== 'number') return;
  try {
    process.kill(-pid, 'SIGKILL');
  } catch (error) {
    if (error.code !== 'ESRCH') throw error;
  }
}
const fixture = path.resolve(editor, '../tests/projects/spatial-reference-b');
await cp(fixture, projectDirectory, {
  recursive: true,
  filter: (file) => !file.split(path.sep).includes('.noveltea'),
});
const compositionFile = path.join(projectDirectory, 'records/compositions/settings-witness.yaml');
await mkdir(path.dirname(compositionFile), { recursive: true });
await writeFile(
  compositionFile,
  `id: settings-witness
label: Settings Witness
data:
  nodes:
    - id: box
      mesh: {primitive: box, size: [1, 1, 1]}
`,
);
const stageFile = path.join(projectDirectory, 'records/stages/world.yaml');
const before = await Promise.all(
  [stageFile, compositionFile].map((file) => readFile(file, 'utf8')),
);
let child;
let socket;
let launches = 0;
async function stopApp() {
  socket?.close();
  socket = undefined;
  if (child) {
    const stopped = new Promise((resolve) => child.once('close', resolve));
    if (child.exitCode === null && child.signalCode === null) {
      killProcessGroup(child.pid);
      await stopped;
    }
    child = undefined;
  }
}
async function launch() {
  const port = basePort + launches++;
  child = spawn(
    'xvfb-run',
    [
      '-a',
      '-s',
      '-screen 0 1600x1200x24',
      executable,
      '--no-sandbox',
      '--ozone-platform=x11',
      '--password-store=basic',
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
        NOVELTEA_USER_CONFIG_ROOT: path.join(scratch, 'noveltea-config'),
        XDG_CACHE_HOME: path.join(scratch, 'cache'),
      },
      stdio: ['ignore', 'ignore', 'pipe'],
    },
  );
  let stderr = '';
  child.stderr.on('data', (chunk) => {
    stderr = (stderr + chunk).slice(-6000);
  });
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
    'typeof window.noveltea?.loadUserPreferences === "function" && document.body?.innerText?.length > 0',
    'packaged renderer',
  );
  return { send, evaluate, wait };
}
try {
  let { send, evaluate, wait } = await launch();
  await evaluate(`(() => {
    const ports = new WeakMap();
    const records = [];
    window.viewportWitness = records;
    const post = MessagePort.prototype.postMessage;
    const close = MessagePort.prototype.close;
    MessagePort.prototype.close = function(...args) {
      const record=ports.get(this);
      if (record) record.closed=true;
      return Reflect.apply(close,this,args);
    };
    MessagePort.prototype.postMessage = function(message, ...args) {
      let record = ports.get(this);
      if (!record) {
        record = {kind:null, events:[], replies:[]};
        ports.set(this, record); records.push(record);
        this.addEventListener('message', event => {
          if (event.data?.type === 'command-result' || event.data?.type === 'focused-editor-document-applied') {
            record.replies.push({type:event.data.type, requestId:event.data.requestId, ok:event.data.ok});
          }
        });
      }
      const type = message?.type;
      if (type === 'apply-focused-editor-document' || type === 'load-preview-document' || type === 'update-preview-document') {
        if (message.document?.kind) {
          record.kind = message.document.kind;
          record.demo = message.document.recordId === 'viewport-demo';
        }
        record.events.push({type, revision:message.document?.revision, requestId:message.requestId});
      } else if (type === 'set-stage-viewport-style') {
        record.events.push({type, style:message.style, showHitRegions:message.showHitRegions, fadeHitRegions:message.fadeHitRegions, requestId:message.requestId});
      } else if (['reset-stage-workspace-camera','set-stage-viewport-edit','set-preview-activity','apply-stage-transform-delta'].includes(type)) {
        record.events.push({type, active:message.active, requestId:message.requestId, configurationId:message.configuration?.configurationId});
      }
      return Reflect.apply(post, this, [message, ...args]);
    };
  })()`);
  const click = async (selector) => {
    await wait(`!!document.querySelector(${JSON.stringify(selector)})`, selector);
    await evaluate(`document.querySelector(${JSON.stringify(selector)}).click(); true`);
  };
  const buttonText = async (label) => {
    const find = `Array.from(document.querySelectorAll('button')).find(b=>b.textContent.trim()===${JSON.stringify(label)} && b.getClientRects().length)`;
    await wait(`!!(${find})`, label);
    await evaluate(`(${find}).click(); true`);
  };
  const tab = async (id) => click(`[data-workbench-tab-id="${id}"] button:first-child`);
  const settings = async () => {
    if (!(await evaluate(`!!document.querySelector('[data-workbench-tab-id="tab:settings"]')`)))
      await buttonText('Settings');
    else await tab('tab:settings');
    if (
      !(await evaluate(`!!document.querySelector('[data-workbench-anchor="settings.viewport3d"]')`))
    )
      await buttonText('Viewport');
    await wait(
      `!!document.querySelector('[data-builtin-viewport-ready="true"]')`,
      'actual Settings native demo',
    );
  };
  const snapshot = () => evaluate('JSON.stringify(window.viewportWitness)').then(JSON.parse);
  const changeRange = async (label, key) => {
    const selector = `[data-workbench-anchor="settings.viewport3d"] input[aria-label="${label}"]`;
    await wait(`!!document.querySelector(${JSON.stringify(selector)})`, label);
    await evaluate(`document.querySelector(${JSON.stringify(selector)}).focus(); true`);
    await send('Input.dispatchKeyEvent', {
      type: 'keyDown',
      key,
      code: key,
      windowsVirtualKeyCode: key === 'End' ? 35 : 36,
    });
    await send('Input.dispatchKeyEvent', {
      type: 'keyUp',
      key,
      code: key,
      windowsVirtualKeyCode: key === 'End' ? 35 : 36,
    });
  };
  await settings();
  console.log('Actual no-Project Settings ready');
  assert.equal(
    await evaluate(`document.querySelector('input[aria-label="Gizmo size"]')?.value`),
    '80',
  );
  assert.equal(
    await evaluate(`document.querySelector('input[aria-label="Handle pick tolerance"]')?.value`),
    '10',
  );
  await evaluate(
    `window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', {detail:{command:'open-project',projectPath:${JSON.stringify(projectDirectory)}}})); true`,
  );
  await wait("document.body.textContent?.includes('Project loaded') === true", 'Project admission');
  async function reveal(selector) {
    await wait('!!document.querySelector("[data-explorer-scroll-viewport]")', 'Explorer');
    const found = await evaluate(`(async()=>{
      const viewport=document.querySelector('[data-explorer-scroll-viewport]');
      const find=()=>document.querySelector(${JSON.stringify(selector)});
      viewport.scrollTop=0;
      const frame=()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve)));
      await frame();
      while(!find() && viewport.scrollTop<viewport.scrollHeight-viewport.clientHeight){
        const prev=viewport.scrollTop;
        viewport.scrollTop+=Math.max(28,viewport.clientHeight-28);
        await frame();
        if(viewport.scrollTop===prev)break;
      }
      return !!find();
    })()`);
    assert.ok(found, 'Missing explorer row ' + selector);
  }
  const openRecord = async (collection, id) => {
    const category = `button[data-explorer-node-id="collection:${collection}"]`;
    await reveal(category);
    await evaluate(
      `document.querySelector(${JSON.stringify(category + '[aria-expanded="false"]')})?.click(); true`,
    );
    const selector = `button[data-explorer-node-id^="record:${collection}:${id}"]`;
    await reveal(selector);
    await click(selector);
    if (collection === 'compositions') {
      await wait(
        `!!document.querySelector('select[aria-label="Preview space"]')`,
        'Composition editor',
      );
      await evaluate(
        `(() => { const select=document.querySelector('select[aria-label="Preview space"]'); select.value='world-3d'; select.dispatchEvent(new Event('change',{bubbles:true})); return true; })()`,
      );
    }
    await wait(
      '!!document.querySelector("[data-stage-viewport-input]")',
      collection + ' native input',
    );
    const owner = await evaluate(
      'document.querySelector("[data-preview-host-visible=true]")?.dataset.previewHostOwnerTabId',
    );
    assert.ok(owner, 'visible native host owner');
    return owner;
  };
  const stage = await openRecord('stages', 'world');
  console.log('Stage ready', stage);
  await evaluate(
    "Array.from(document.querySelectorAll('[data-workbench-editor-pane]:not([data-hidden]) aside button')).find(b=>b.textContent.trim()==='box')?.click(); true",
  );
  await pause(400);
  const composition = await openRecord('compositions', 'settings-witness');
  console.log('Composition ready', composition);
  await wait(
    `document.querySelector('select[aria-label="Preview space"]')?.value==="world-3d"`,
    'World Composition',
  );
  await evaluate(
    "Array.from(document.querySelectorAll('[data-workbench-editor-pane]:not([data-hidden]) aside button')).find(b=>b.textContent.trim()==='box')?.click(); true",
  );
  await pause(800);
  assert.notEqual(stage, composition);
  const hostIds = () =>
    evaluate(
      `[...document.querySelectorAll('[data-preview-host-owner-tab-id]')].map(e=>({owner:e.dataset.previewHostOwnerTabId,id:e.dataset.previewHostId,src:e.querySelector('iframe')?.src}))`,
    );
  const hosts = await hostIds();
  assert.ok(
    hosts.some((h) => h.owner === stage) && hosts.some((h) => h.owner === composition),
    'both actual project viewport hosts resident',
  );
  await settings();
  await pause(600);
  const old = await snapshot();
  const actual = old.filter((p) => p.kind === 'stage-preview' || p.kind === 'composition-preview');
  assert.ok(
    actual.some((p) => p.kind === 'stage-preview') &&
      actual.some((p) => p.kind === 'composition-preview'),
    'both real document kinds observed',
  );
  const docs = (p) =>
    p.events.filter((e) =>
      [
        'apply-focused-editor-document',
        'load-preview-document',
        'update-preview-document',
        'reset-stage-workspace-camera',
        'apply-stage-transform-delta',
      ].includes(e.type),
    ).length;
  const projectPorts = old
    .map((p, i) => ({ p, i }))
    .filter(
      ({ p }) =>
        !p.closed && !p.demo && (p.kind === 'composition-preview' || p.kind === 'stage-preview'),
    );
  assert.equal(projectPorts.length, 2, 'exactly two active project document ports');
  assert.ok(
    projectPorts.some(({ p }) => p.kind === 'stage-preview') &&
      projectPorts.some(({ p }) => p.kind === 'composition-preview'),
  );
  await changeRange('Gizmo size', 'End');
  await changeRange('Handle pick tolerance', 'End');
  console.log('Style changed');
  const ready = `window.viewportWitness.filter(p=>!p.closed&&(p.kind==='stage-preview'||p.kind==='composition-preview')).filter(p=>p.events.some(e=>e.type==='set-stage-viewport-style'&&e.style.gizmoSize===200&&e.style.pickTolerance===.25&&p.replies.some(r=>r.requestId===e.requestId&&r.ok===true))).length>=3`;
  await wait(ready, 'all three native style acknowledgments');
  console.log('Three native acknowledgments');
  await wait(
    `window.viewportWitness.some(p=>!p.closed&&p.demo&&p.events.some(e=>e.showHitRegions)&&p.events.some(e=>e.fadeHitRegions))`,
    'demo diagnostic and fade',
  );

  const after = await snapshot();
  const demoIndex = after.findIndex(
    (p) =>
      !p.closed &&
      p.demo &&
      p.events.some((e) => e.type === 'set-stage-viewport-style' && e.showHitRegions) &&
      p.events.some((e) => e.fadeHitRegions),
  );
  const demo = after[demoIndex];
  assert.ok(demo, 'temporary diagnostic and fade observed');
  for (const { p, i } of projectPorts) {
    const q = after[i];
    assert.equal(q.closed, undefined, 'project port remains connected');
    assert.equal(docs(q), docs(p), 'style alone must not rebuild, reset camera or edit');
    const changes = q.events
      .slice(p.events.length)
      .filter((e) => e.type === 'set-stage-viewport-style');
    assert.ok(
      changes.some((e) => e.style.gizmoSize === 200 && e.style.pickTolerance === 0.25),
      'resident project port gets latest style',
    );
    assert.ok(
      changes.every((e) => !e.showHitRegions && !e.fadeHitRegions),
      'no project diagnostic',
    );
  }
  assert.deepEqual(
    (await hostIds()).filter((h) => [stage, composition].includes(h.owner)),
    hosts.filter((h) => [stage, composition].includes(h.owner)),
    'same resident project hosts',
  );
  const demoRevision = await evaluate(
    'document.querySelector("[data-builtin-viewport-ready=true]")?.dataset.builtinViewportRevision',
  );
  await tab(stage);
  await wait(
    `!!document.querySelector('[data-workbench-editor-pane="${stage}"]:not([data-hidden]) aside button[aria-pressed=true]')`,
    'Stage selection retained',
  );
  await wait(
    '!document.querySelector("[data-builtin-viewport] [data-stage-viewport-input]")',
    'hidden demo input removed',
  );
  await wait(
    `!window.viewportWitness[${demoIndex}].closed && window.viewportWitness[${demoIndex}].events.some(e=>e.type==='set-preview-activity'&&e.active===false&&window.viewportWitness[${demoIndex}].replies.some(r=>r.requestId===e.requestId&&r.ok===true))`,
    'demo suspended and retained when hidden',
  );
  await tab(composition);
  await wait(
    `!!document.querySelector('[data-workbench-editor-pane="${composition}"]:not([data-hidden]) aside button[aria-pressed=true]')`,
    'Composition selection retained',
  );
  await settings();
  await wait(
    '!!document.querySelector("[data-builtin-viewport] [data-stage-viewport-input]")',
    'retained Settings input resumed',
  );
  assert.equal(
    await evaluate(
      'document.querySelector("[data-builtin-viewport-ready=true]")?.dataset.builtinViewportRevision',
    ),
    demoRevision,
  );
  assert.equal((await snapshot())[demoIndex].closed, undefined, 'same Settings demo transport');
  await click('[data-workbench-tab-id="tab:settings"] button[aria-label="Close Settings"]');
  await wait(
    '!document.querySelector("[data-builtin-viewport] iframe")',
    'Settings preview disposed',
  );
  await wait(
    'window.noveltea.loadUserPreferences().then(p=>p?.worldViewportStyle?.gizmoSize===200&&p?.worldViewportStyle?.pickTolerance===.25)',
    'preferences saved through real preload',
  );
  assert.deepEqual(
    await Promise.all([stageFile, compositionFile].map((file) => readFile(file, 'utf8'))),
    before,
  );
  // Restart the process with the same isolated on-disk preferences.
  // This proves startup reload rather than reuse of the renderer store.
  await stopApp();
  ({ send, evaluate, wait } = await launch());
  // Workspace restoration can replace the active tab during startup.
  await wait(
    "document.body.textContent?.includes('Project loaded') === true",
    'restored Project admission',
  );
  await settings();
  assert.equal(
    await evaluate(`document.querySelector('input[aria-label="Gizmo size"]')?.value`),
    '200',
  );
  assert.equal(
    await evaluate(`document.querySelector('input[aria-label="Handle pick tolerance"]')?.value`),
    '25',
  );
  console.log(
    JSON.stringify({
      actualSettings: true,
      stage,
      composition,
      projectPorts: projectPorts.length,
      styleAck: true,
      isolatedDiagnostic: true,
      documentsUnchanged: true,
      persistedAcrossRestart: true,
      suspended: true,
      disposed: true,
    }),
  );
} finally {
  await stopApp();
  await pause(300);
  await rm(scratch, { recursive: true, force: true });
}
