const assert = require('node:assert/strict');
const { createHash } = require('node:crypto');
const fs = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');
const { app, BrowserWindow } = require('electron');

const root = path.resolve(
  process.argv[2] ?? path.join(__dirname, '../../build/web-editor-preview/apps/editor_preview'),
);
const userData = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-stage-delta-'));
app.setPath('userData', userData);
app.commandLine.appendSwitch('use-gl', 'angle');
app.commandLine.appendSwitch('use-angle', 'swiftshader');
app.commandLine.appendSwitch('enable-unsafe-swiftshader');
const sha = (value) => 'sha256:' + createHash('sha256').update(value).digest('hex');
const address = { compositionInstances: [], terminal: ['sprite'] };
const makeDocument = (space) => {
  const world = space === 'world-3d';
  return {
    kind: 'stage-preview',
    recordId: 'hall',
    revision: sha(space),
    projectInstanceId: 'viewport-cert',
    projectRevision: 1,
    inputRevision: sha('input'),
    resourceRevision: sha('[]'),
    resources: [],
    data: {
      schema: 'noveltea.stage-preview',
      environment: {
        profile: {
          name: 'project',
          nativeResolution: { width: 1920, height: 1080 },
          scalePolicy: { ui: 'inherit', text: 'inherit' },
        },
        project: {
          referenceResolution: { width: 1920, height: 1080 },
          worldRasterPolicy: 'capped',
          barColor: '#000000',
          accessibility: {
            uiScale: { enabled: true, minimum: 1, maximum: 2 },
            textScale: { enabled: true, minimum: 1, maximum: 2 },
          },
        },
      },
      stages: [
        {
          id: 'hall',
          space,
          outputs: [
            {
              camera: { compositionInstances: [], terminal: ['camera'] },
              target: { kind: 'viewport' },
            },
          ],
          nodes: [
            {
              id: 'camera',
              camera: world
                ? { projection: 'perspective-3d', fovDeg: 60, near: 1, far: 20 }
                : { projection: 'canvas-2d', referenceSize: [1920, 1080] },
            },
            world
              ? {
                  id: 'sprite',
                  transform: { position: [0, 0, -4] },
                  mesh: { primitive: 'plane', size: [2, 2, 1] },
                }
              : {
                  id: 'sprite',
                  transform: { position: [960, 540, 0] },
                  bounds: { x: -100, y: -100, width: 200, height: 200 },
                },
            world
              ? {
                  id: 'other',
                  transform: { position: [-2, 0, -4] },
                  mesh: { primitive: 'plane', size: [0.5, 0.5, 1] },
                }
              : {
                  id: 'other',
                  transform: { position: [480, 540, 0] },
                  bounds: { x: -60, y: -60, width: 120, height: 120 },
                },
          ],
        },
      ],
      compositions: [],
      mounts: ['hall'],
      animations: [],
      layouts: [],
      shaderMaterials: { schema: 'noveltea.shader-materials', shaders: {}, materials: {} },
      sampleTimeMs: 0,
    },
  };
};

const server = http.createServer((req, res) => {
  res.setHeader('Cross-Origin-Opener-Policy', 'same-origin');
  res.setHeader('Cross-Origin-Embedder-Policy', 'require-corp');
  const url = new URL(req.url, 'http://127.0.0.1');
  if (url.pathname === '/parent') {
    res.setHeader('Content-Type', 'text/html');
    return res.end(`<style>html,body,iframe{margin:0;width:100%;height:100%;border:0}</style>
      <script>window.messages=[];window.addEventListener('message',e=>{
        if(e.data?.type==='noveltea-preview-hello'&&!window.port){
          const ch=new MessageChannel();window.port=ch.port1;port.onmessage=e=>messages.push(e.data);
          e.source.postMessage({type:'noveltea-preview-connect',version:1,sessionToken:'cert'},'*',[ch.port2]);
        }
      })</script><iframe src="/index.html?sessionToken=cert"></iframe>`);
  }
  const file = path.resolve(root, '.' + url.pathname);
  if (!file.startsWith(root + path.sep) || !fs.existsSync(file) || !fs.statSync(file).isFile()) {
    res.statusCode = 404;
    return res.end();
  }
  res.setHeader(
    'Content-Type',
    {
      '.wasm': 'application/wasm',
      '.js': 'text/javascript',
      '.html': 'text/html',
      '.data': 'application/octet-stream',
    }[path.extname(file)] || 'application/octet-stream',
  );
  fs.createReadStream(file).pipe(res);
});

async function main() {
  await app.whenReady();
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  const win = new BrowserWindow({
    width: 960,
    height: 540,
    useContentSize: true,
    webPreferences: { backgroundThrottling: false },
  });
  const evaluate = (source) => win.webContents.executeJavaScript(source);
  await win.loadURL('http://127.0.0.1:' + server.address().port + '/parent');
  const wait = async (predicate, label) => {
    for (let i = 0; i < 600; i++) {
      const messages = await evaluate('window.messages');
      const match = messages.find(predicate);
      if (match) return match;
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
    throw new Error('Timed out: ' + label);
  };
  let sequence = 0;
  const send = async (message, accepted = true) => {
    const requestId = 'cert-' + ++sequence;
    await evaluate(
      'port.postMessage(' +
        JSON.stringify({ version: 1, requestId, applySequence: sequence, ...message }) +
        ')',
    );
    const result = await wait(
      (m) => m.type === 'command-result' && m.requestId === requestId,
      requestId,
    );
    assert.equal(result.ok, accepted, JSON.stringify(result));
    if (!accepted) return result;
    if (
      message.type === 'apply-focused-editor-document' ||
      message.type === 'apply-stage-transform-delta'
    ) {
      const ack = await wait(
        (m) => m.type === 'focused-document-applied' && m.requestId === requestId,
        requestId,
      );
      assert.equal(ack.result.disposition, 'applied');
      assert.equal(ack.result.revision, message.delta?.nextRevision ?? message.document.revision);
      assert.equal(ack.result.recordId, 'hall');
      return ack.result;
    }
    return result;
  };
  await wait((m) => m.type === 'ready', 'ready');
  await send({ type: 'set-preview-mode', mode: 'stage' });
  await evaluate(`(() => {
    const frame = document.querySelector('iframe').contentWindow;
    const module = frame.Module;
    const ccall = module.ccall;
    window.samples = [];
    window.gestureSamples = [];
    module.ccall = function (name, ...args) {
      if (name === 'noveltea_viewport_edit_update') {
        const start = performance.now();
        const result = ccall.call(this, name, ...args);
        if (result) window.gestureSamples.push(performance.now() - start);
        return result;
      }
      if (name !== 'noveltea_preview_apply_stage_transform_delta') return ccall.call(this, name, ...args);
      const start = performance.now();
      const result = ccall.call(this, name, ...args);
      if (result) window.samples.push(performance.now() - start);
      return result;
    };
  })()`);
  for (const space of ['canvas-2d', 'world-3d']) {
    const document = makeDocument(space);
    const full = await send({ type: 'apply-focused-editor-document', document });
    let revision = full.revision;
    await evaluate('window.samples=[]');
    const delta = (transform, retiredOverlayIds = []) => ({
      type: 'apply-stage-transform-delta',
      delta: {
        projectInstanceId: document.projectInstanceId,
        recordId: document.recordId,
        baseRevision: revision,
        nextRevision: sha(revision + sequence),
        retiredOverlayIds,
        transforms: [{ nodeAddress: address, transform }],
      },
    });
    const world = space === 'world-3d';
    for (let i = 0; i < 110; i++) {
      const ack = await send(
        delta({ position: world ? [i % 2 ? 0.1 : 0, 0, -4] : [960 + (i % 2), 540, 0] }),
      );
      assert.equal(ack.resourceStageGeneration, full.resourceStageGeneration);
      revision = ack.revision;
    }
    const durations = (await evaluate('window.samples')).slice(10).sort((a, b) => a - b);
    assert.equal(durations.length, 100);
    const p95 = durations[94];
    console.log(
      JSON.stringify({
        space,
        samples: durations.length,
        p50Ms: durations[49],
        p95Ms: p95,
        maxMs: durations[99],
      }),
    );
    assert.ok(p95 < 5, space + ' native WASM delta p95 exceeded 5 ms');
    const invalid = delta({ position: [0, 0, 0] });
    invalid.delta.baseRevision = sha('stale');
    assert.equal((await send(invalid, false)).errorCode, 'focused-preview.delta-rejected');
    const current = await send(delta({ position: world ? [0, 0, -4] : [960, 540, 0] }));
    assert.equal(current.resourceStageGeneration, full.resourceStageGeneration);
    // Real widget input exercises the exported release and retirement ABI.
    revision = current.revision;
    await send({
      type: 'set-stage-viewport-edit',
      configuration: {
        configurationId: space,
        routeId: 'cert-route',
        projectInstanceId: document.projectInstanceId,
        recordId: document.recordId,
        revision,
        nodePath: ['sprite'],
        selectionPath: ['sprite'],
        tool: 'move',
        axis: 'free',
      },
    });
    win.focus();
    await new Promise((resolve) => setTimeout(resolve, 150));
    const [width, height] = win.getContentSize();
    const x = Math.floor(width / 2),
      y = Math.floor(height / 2);
    // Measure the actual active native sampling ABI, independently of the
    // Chromium event/frame scheduler and native authoring acknowledgment.
    await evaluate(`window.gestureSamples=[]`);
    win.webContents.sendInputEvent({ type: 'mouseDown', x, y, button: 'left', clickCount: 1 });
    await wait(
      (m) => m.type === 'stage-viewport-drag' && m.configurationId === space && m.phase === 'begin',
      space + ' begin',
    );
    win.webContents.sendInputEvent({
      type: 'mouseMove',
      x: x + 40,
      y: y + 20,
      modifiers: ['leftButtonDown'],
    });
    await wait(
      (m) =>
        m.type === 'stage-viewport-drag' && m.configurationId === space && m.phase === 'update',
      space + ' update',
    );
    // Directly sample the active gesture at alternating coordinates through
    // the same WASM export as the widget. Restore its last pointer before up.
    await evaluate(`(() => {
      const frame = document.querySelector('iframe').contentWindow;
      const module = frame.Module;
      const canvas = frame.document.querySelector('canvas');
      const rect = canvas.getBoundingClientRect();
      const dx = 40 / rect.width;
      const dy = 20 / rect.height;
      for (let i=0;i<110;i++)
        module.ccall('noveltea_viewport_edit_update','string',['number','number'],[0.5+dx+(i%2?0:0.001),0.5+dy]);
      module.ccall('noveltea_viewport_edit_update','string',['number','number'],[0.5+dx,0.5+dy]);
    })()`);
    const sampling = (await evaluate('window.gestureSamples')).slice(10).sort((a, b) => a - b);
    assert.ok(sampling.length >= 100);
    const samplingP95 = sampling[Math.ceil(sampling.length * 0.95) - 1];
    console.log(
      JSON.stringify({
        space,
        phase: 'active-native-gesture-sampling',
        samples: sampling.length,
        p50Ms: sampling[Math.ceil(sampling.length * 0.5) - 1],
        p95Ms: samplingP95,
        maxMs: sampling.at(-1),
      }),
    );
    assert.ok(samplingP95 < 1, space + ' active WASM gesture sampling p95 exceeded 1 ms');
    win.webContents.sendInputEvent({
      type: 'mouseUp',
      x: x + 40,
      y: y + 20,
      button: 'left',
      clickCount: 1,
    });
    const released = await wait(
      (m) =>
        m.type === 'stage-viewport-drag' && m.configurationId === space && m.phase === 'release',
      space + ' release',
    );
    const transform = released.transform ?? { position: released.position };
    // No native acknowledgment or reconfiguration is sent here. A subsequent
    // pointer-down must sample the released pose, not the committed base.
    const dragAgain = async (fromX, fromY, dx, dy, earlier, label) => {
      win.webContents.sendInputEvent({
        type: 'mouseDown',
        x: fromX,
        y: fromY,
        button: 'left',
        clickCount: 1,
      });
      const began = await wait(
        (m) =>
          m.type === 'stage-viewport-drag' &&
          m.configurationId === space &&
          m.phase === 'begin' &&
          Number(m.dragId) > Number(earlier),
        label + ' begin without acknowledgment',
      );
      win.webContents.sendInputEvent({
        type: 'mouseMove',
        x: fromX + dx,
        y: fromY + dy,
        modifiers: ['leftButtonDown'],
      });
      await wait(
        (m) =>
          m.type === 'stage-viewport-drag' && m.dragId === began.dragId && m.phase === 'update',
        label + ' update',
      );
      win.webContents.sendInputEvent({
        type: 'mouseUp',
        x: fromX + dx,
        y: fromY + dy,
        button: 'left',
        clickCount: 1,
      });
      return wait(
        (m) =>
          m.type === 'stage-viewport-drag' && m.dragId === began.dragId && m.phase === 'release',
        label + ' release',
      );
    };
    const second = await dragAgain(x + 40, y + 20, 20, 10, released.dragId, space + ' same node');
    const secondTransform = second.transform ?? { position: second.position };
    const basePosition = world ? [0, 0, -4] : [960, 540, 0];
    for (let axis = 0; axis < 2; axis++) {
      const firstDisplacement = transform.position[axis] - basePosition[axis];
      const secondDisplacement = secondTransform.position[axis] - basePosition[axis];
      assert.ok(
        Math.abs(secondDisplacement - 1.5 * firstDisplacement) < 0.01,
        space + ' second drag must accumulate from the first displayed pose',
      );
    }
    // The Canvas fixture has bounds but no image resource. Select the second
    // node through the ordinary Edit configuration (same lease and revision).
    await send({
      type: 'set-stage-viewport-edit',
      configuration: {
        configurationId: space,
        routeId: 'cert-route',
        projectInstanceId: document.projectInstanceId,
        recordId: document.recordId,
        revision,
        nodePath: ['other'],
        selectionPath: ['other'],
        tool: 'move',
        axis: 'free',
      },
    });
    const otherX = world
      ? Math.round(x - height / (2 * Math.tan(Math.PI / 6)) / 2)
      : Math.round(width / 4);
    const third = await dragAgain(otherX, y, -10, 10, second.dragId, space + ' different node');
    const thirdTransform = third.transform ?? { position: third.position };
    assert.notDeepEqual(
      thirdTransform.position,
      document.data.stages[0].nodes[2].transform.position,
    );
    // A base update without retirement must not discard the pending speculative sample.
    // A retirement of an unknown ID must fail without consuming it.
    const unrelated = await send(delta({ position: world ? [0, 0, -4] : [960, 540, 0] }));
    revision = unrelated.revision;
    assert.equal(
      (await send(delta(transform, ['unknown-overlay']), false)).errorCode,
      'focused-preview.delta-rejected',
    );
    const applied = await send(delta(transform, [released.dragId]));
    assert.equal(applied.resourceStageGeneration, full.resourceStageGeneration);
    revision = applied.revision;
    const appliedSecond = await send(delta(secondTransform, [second.dragId]));
    revision = appliedSecond.revision;
    // Compatible full replacement retires the last queued overlay by identity.
    document.revision = sha(revision + 'compatible');
    document.data.stages[0].nodes[1].transform = secondTransform;
    document.data.stages[0].nodes[2].transform = thirdTransform;
    await send({
      type: 'apply-focused-editor-document',
      document,
      retiredOverlayIds: [third.dragId],
    });
    revision = document.revision;
    // A previously retired overlay cannot be retired again.
    assert.equal(
      (await send(delta(transform, [released.dragId]), false)).errorCode,
      'focused-preview.delta-rejected',
    );
    // Full document replacement remains usable after a rejected delta.
    document.revision = sha(revision + 'fallback');
    document.data.stages[0].nodes[1].transform = secondTransform;
    await send({ type: 'apply-focused-editor-document', document });
    revision = document.revision;
    const abandoned = await dragAgain(
      otherX - 10,
      y + 10,
      -10,
      10,
      third.dragId,
      space + ' lease loss',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    assert.equal(
      (
        await send(
          delta(abandoned.transform ?? { position: abandoned.position }, [abandoned.dragId]),
          false,
        )
      ).errorCode,
      'focused-preview.delta-rejected',
      'lease loss must clear the old speculative overlay',
    );
  }
  console.log('PASS: optimized Electron/WASM Stage transform delta certification');
  win.destroy();
}

main().then(
  () => {
    server.close();
    app.exit(0);
  },
  (error) => {
    console.error(error);
    server.close();
    app.exit(1);
  },
);
app.on('quit', () => fs.rmSync(userData, { recursive: true, force: true }));
