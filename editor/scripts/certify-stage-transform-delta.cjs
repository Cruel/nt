const assert = require('node:assert/strict');
const { createHash } = require('node:crypto');
const fs = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');
const { app, BrowserWindow, protocol, net } = require('electron');
const { pathToFileURL } = require('node:url');

const root = path.resolve(
  process.argv[2] ?? path.join(__dirname, '../../build/web-editor-preview/apps/editor_preview'),
);
assert.ok(fs.existsSync(path.join(root, 'index.html')), `Preview index.html missing in ${root}`);
// Optional extracted native package export of tests/projects/spatial-reference-b.
// Use the real compiled Stage, image resources and diegetic monitor, without
// maintaining another handwritten representation of its spatial geometry.
const fixtureRoot =
  process.argv[3] && !process.argv[3].startsWith('--') ? path.resolve(process.argv[3]) : null;
if (fixtureRoot)
  protocol.registerSchemesAsPrivileged([
    {
      scheme: 'noveltea-asset',
      privileges: { standard: true, secure: true, supportFetchAPI: true, corsEnabled: true },
    },
  ]);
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
  const fixtureResource = fixtureRoot && url.pathname.startsWith('/project-assets/');
  const fileRoot = fixtureResource ? fixtureRoot : root;
  const file = path.resolve(
    fileRoot,
    '.' + (fixtureResource ? url.pathname.slice('/project-assets'.length) : url.pathname),
  );
  if (
    !file.startsWith(fileRoot + path.sep) ||
    !fs.existsSync(file) ||
    !fs.statSync(file).isFile()
  ) {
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
  if (fixtureRoot)
    protocol.handle('noveltea-asset', async (request) => {
      const url = new URL(request.url);
      const file = path.resolve(fixtureRoot, '.' + decodeURIComponent(url.pathname));
      if (url.host !== 'source' || !file.startsWith(fixtureRoot + path.sep) || !fs.existsSync(file))
        return new Response(null, { status: 404 });
      const response = await net.fetch(pathToFileURL(file).href);
      return new Response(response.body, {
        headers: {
          'Access-Control-Allow-Origin': '*',
          'Cross-Origin-Resource-Policy': 'cross-origin',
        },
      });
    });
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  const win = new BrowserWindow({
    width: 960,
    height: 540,
    useContentSize: true,
    webPreferences: { backgroundThrottling: false },
  });
  const evaluate = (source) => win.webContents.executeJavaScript(source);
  win.webContents.on('console-message', (event) => {
    if (event.level === 'error' || event.level === 'warning')
      console.error('preview:', event.message);
  });
  await win.loadURL('http://127.0.0.1:' + server.address().port + '/parent');
  const wait = async (predicate, label) => {
    for (let i = 0; i < 600; i++) {
      const messages = await evaluate('window.messages');
      const match = messages.find(predicate);
      if (match) return match;
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
    const diagnostics = await evaluate(`(() => {
      const frame = document.querySelector('iframe').contentWindow;
      return {messages: window.messages.slice(-10), status: frame.document.getElementById('status')?.textContent,
        module: !!frame.Module, connected: !!window.port, isolated: frame.crossOriginIsolated,
        href: frame.location.href, body: frame.document.body?.textContent?.slice(0, 200)};
    })()`);
    throw new Error('Timed out: ' + label + '\n' + JSON.stringify(diagnostics));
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
      assert.ok(['applied', 'unchanged'].includes(ack.result.disposition));
      assert.equal(ack.result.revision, message.delta?.nextRevision ?? message.document.revision);
      assert.equal(ack.result.recordId, message.delta?.recordId ?? message.document.recordId);
      return ack.result;
    }
    return result;
  };
  await wait((m) => m.type === 'ready', 'ready');
  await send({ type: 'set-preview-mode', mode: 'stage' });
  // Capture compositor output (not WebGL's non-preserved drawing buffer).
  // The fixture meshes are neutral; cyan pixels are the existing selection overlay.
  const cyanPixels = async () => {
    const bitmap = (await win.webContents.capturePage()).toBitmap();
    let count = 0;
    for (let i = 0; i < bitmap.length; i += 4) {
      const b = bitmap[i],
        g = bitmap[i + 1],
        r = bitmap[i + 2];
      if (b > 145 && g > 100 && r < g * 0.65 && b >= g) count++;
    }
    return count;
  };
  const waitForPixels = async (predicate, label, readPixels = cyanPixels) => {
    for (let i = 0; i < 50; i++) {
      const count = await readPixels();
      if (predicate(count)) return count;
      await new Promise((resolve) => setTimeout(resolve, 50));
    }
    throw new Error(label + ': actual pixels=' + (await readPixels()));
  };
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
    const config = {
      configurationId: space,
      routeId: 'cert-route',
      projectInstanceId: document.projectInstanceId,
      recordId: document.recordId,
      revision,
      nodePath: ['sprite'],
      selectionPath: ['sprite'],
      tool: 'move',
      axis: 'free',
    };
    const baselineCyan = await cyanPixels();
    await send({ type: 'set-stage-viewport-edit', configuration: { ...config, hostInput: true } });
    const selectedCyan = await waitForPixels(
      (count) => count > baselineCyan + 40,
      space + ' Layers selection is rendered',
    );
    const hover = {
      version: 1,
      type: 'stage-viewport-input',
      kind: 'hover',
      configurationId: space,
      routeId: config.routeId,
      point: [0.5, 0.5],
      hoverEpoch: 1,
      shiftKey: false,
      ctrlKey: false,
      altKey: false,
      metaKey: false,
      spaceKey: false,
    };
    await evaluate('port.postMessage(' + JSON.stringify(hover) + ')');
    const hoverReply = await wait(
      (m) => m.type === 'stage-viewport-hover' && m.configurationId === space && m.hoverEpoch === 1,
      space + ' native hover',
    );
    assert.equal(hoverReply.cursor, 'move');
    // Reject a candidate before admission. The currently visible overlay must remain.
    const invalidDocument = structuredClone(document);
    invalidDocument.revision = sha(revision + 'invalid');
    invalidDocument.data.stages[0].outputs[0].camera.terminal = ['missing-camera'];
    await send({ type: 'apply-focused-editor-document', document: invalidDocument }, false);
    await waitForPixels(
      (count) => count > baselineCyan + 40,
      space + ' rejected candidate preserves overlay',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    await waitForPixels((count) => count <= baselineCyan + 15, space + ' Preview hides overlay');
    await send({ type: 'set-stage-viewport-edit', configuration: config });
    await waitForPixels((count) => count > baselineCyan + 40, space + ' Edit restores overlay');
    console.log(JSON.stringify({ space, phase: 'overlay-readback', baselineCyan, selectedCyan }));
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
    // A full same-revision replay preserves unretired releases, while a
    // successful unrelated full revision must discard them without losing
    // the admitted selection or preventing a subsequent gesture.
    const pending = await dragAgain(
      otherX - 10,
      y + 10,
      -10,
      10,
      third.dragId,
      space + ' pending external replacement',
    );
    await send({ type: 'apply-focused-editor-document', document });
    const pendingTransform = pending.transform ?? { position: pending.position };
    document.revision = sha(revision + 'external');
    await send({ type: 'apply-focused-editor-document', document });
    revision = document.revision;
    assert.equal(
      (await send(delta(pendingTransform, [pending.dragId]), false)).errorCode,
      'focused-preview.delta-rejected',
      'external full replacement must invalidate unretired releases',
    );
    const abandoned = await dragAgain(
      otherX - 10,
      y + 10,
      -10,
      10,
      pending.dragId,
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
  {
    // Exercise the actual Composition owner, sample-time export, qualified
    // input handle paths, and full-publication retirement through the widget.
    const document = makeDocument('canvas-2d');
    document.kind = 'composition-preview';
    document.recordId = 'panel';
    document.revision = sha('composition-initial');
    const { stages, mounts: _mounts, ...data } = document.data;
    document.data = {
      ...data,
      schema: 'noveltea.composition-preview',
      compositionContext: {
        compositionId: 'panel',
        space: 'canvas-2d',
        inputs: { offset: [1200, 540] },
      },
      compositions: [
        {
          id: 'panel',
          inputs: { offset: { type: 'vec2', default: [960, 540], viewportHandle: true } },
          nodes: [
            {
              id: 'free',
              transform: { position: [480, 540, 0] },
              bounds: { x: -80, y: -80, width: 160, height: 160 },
            },
            {
              id: 'bound',
              bindings: { 'transform.position': 'offset' },
              bounds: { x: -80, y: -80, width: 160, height: 160 },
            },
          ],
        },
      ],
    };
    const applied = await send({ type: 'apply-focused-editor-document', document });
    const generation = sequence;
    const appliedCount = await evaluate(
      "window.messages.filter(m=>m.type==='focused-document-applied').length",
    );
    const scrub = (requestSeq, sampleTimeMs, accepted = true, gen = generation) =>
      send(
        { type: 'set-focused-preview-sample-time', generation: gen, requestSeq, sampleTimeMs },
        accepted,
      );
    await scrub(1, 250);
    await scrub(3, 50);
    await scrub(2, 100, false);
    await scrub(4, null);
    assert.equal(
      await evaluate("window.messages.filter(m=>m.type==='focused-document-applied').length"),
      appliedCount,
    );
    const config = {
      configurationId: 'composition-cert',
      routeId: 'composition-cert',
      projectInstanceId: document.projectInstanceId,
      recordId: document.recordId,
      ownerKind: document.kind,
      revision: applied.revision,
      nodePath: ['free'],
      selectionPath: ['free'],
      tool: 'move',
      axis: 'free',
      space: 'canvas-2d',
      hostInput: true,
    };
    const drag = async (config, point, label) => {
      await send({ type: 'set-stage-viewport-edit', configuration: config });
      const input = (kind, position, buttons) =>
        evaluate(
          'port.postMessage(' +
            JSON.stringify({
              version: 1,
              type: 'stage-viewport-input',
              configurationId: config.configurationId,
              routeId: config.routeId,
              kind,
              point: position,
              pointerId: 27,
              button: 0,
              buttons,
              shiftKey: false,
            }) +
            ')',
        );
      await input('down', point, 1);
      const began = await wait(
        (m) =>
          m.type === 'stage-viewport-drag' &&
          m.configurationId === config.configurationId &&
          m.phase === 'begin',
        label + ' begin',
      );
      assert.deepEqual(began.nodePath, config.nodePath);
      const end = [point[0] + 0.025, point[1] + 0.025];
      await input('move', end, 1);
      await wait(
        (m) =>
          m.type === 'stage-viewport-drag' && m.dragId === began.dragId && m.phase === 'update',
        label + ' update',
      );
      await input('up', end, 0);
      const released = await wait(
        (m) =>
          m.type === 'stage-viewport-drag' && m.dragId === began.dragId && m.phase === 'release',
        label + ' release',
      );
      return { id: released.dragId, position: released.transform?.position ?? released.position };
    };
    const free = await drag(config, [0.25, 0.5], 'standalone Composition');
    assert.ok(Math.abs(free.position[0] - 528) < 1);
    document.data.compositions[0].nodes[0].transform.position = free.position;
    document.revision = sha('composition-edited');
    await send({ type: 'apply-focused-editor-document', document, retiredOverlayIds: [free.id] });
    await scrub(5, 10, false);
    const pick = async (point) =>
      JSON.parse(
        await evaluate(
          'document.querySelector("iframe").contentWindow.Module.ccall(' +
            JSON.stringify('noveltea_viewport_edit_pick') +
            ',"string",["number","number"],' +
            JSON.stringify(point) +
            ')',
        ),
      );
    assert.deepEqual(
      await pick([0.625, 0.5]),
      ['bound'],
      'ephemeral input is visible at its test position',
    );
    // Switch to a Stage with a same-ID record to exercise the distinct owner.
    document.kind = 'stage-preview';
    document.revision = sha('mounted-panel');
    delete document.data.compositionContext;
    document.data.schema = 'noveltea.stage-preview';
    document.data.mounts = ['panel'];
    document.data.stages = [
      {
        id: 'panel',
        space: 'canvas-2d',
        outputs: stages[0].outputs,
        nodes: [
          stages[0].nodes[0],
          { id: 'mount', composition: { kind: 'composition', id: 'panel' } },
          {
            id: 'sibling',
            composition: { kind: 'composition', id: 'panel' },
            inputs: { offset: [1440, 540] },
          },
        ],
      },
    ];
    await send({ type: 'apply-focused-editor-document', document });
    const handlePath = ['mount', 'composition:', 'bound'];
    const handle = await drag(
      {
        ...config,
        configurationId: 'mounted-cert',
        ownerKind: 'stage-preview',
        revision: document.revision,
        nodePath: handlePath,
        selectionPath: handlePath,
      },
      [0.5, 0.5],
      'mounted input handle',
    );
    assert.ok(Math.abs(handle.position[0] - 1008) < 1);
    document.data.stages[0].nodes[1].inputs = { offset: handle.position.slice(0, 2) };
    document.revision = sha('mounted-override');
    await send({ type: 'apply-focused-editor-document', document, retiredOverlayIds: [handle.id] });
    assert.deepEqual(
      await pick([handle.position[0] / 1920, handle.position[1] / 1080]),
      handlePath,
    );
    assert.deepEqual(await pick([0.75, 0.5]), ['sibling', 'composition:', 'bound']);
    // Reset one mount, change the shared default, and confirm its explicit
    // sibling still displays the value stored by the mounting Stage.
    delete document.data.stages[0].nodes[1].inputs;
    document.data.compositions[0].inputs.offset.default = [1152, 540];
    document.revision = sha('mounted-default-refresh');
    await send({ type: 'apply-focused-editor-document', document });
    assert.deepEqual(await pick([0.6, 0.5]), handlePath);
    assert.deepEqual(await pick([0.75, 0.5]), ['sibling', 'composition:', 'bound']);
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    console.log(
      'PASS: standalone Composition scrub, native gesture, mounted handle and retirement',
    );
  }
  if (fixtureRoot) {
    const game = JSON.parse(fs.readFileSync(path.join(fixtureRoot, 'game'), 'utf8'));
    assert.equal(game.project.id, 'spatial-reference-b');
    const stage = game.stages.find((item) => item.id === 'world');
    const material = JSON.parse(
      fs.readFileSync(path.join(fixtureRoot, 'shader-materials.json'), 'utf8'),
    );
    const document = makeDocument('world-3d');
    document.recordId = 'world';
    document.projectInstanceId = 'spatial-reference-b';
    document.data.stages = [stage];
    document.data.mounts = ['world'];
    document.data.shaderMaterials = material;
    document.data.layouts = game.resources.layouts.map((layout) => ({
      schema: 'noveltea.layout-preview',
      contentMode: 'layout',
      layoutId: layout.id,
      layoutKind: layout.kind,
      templateId: null,
      sourceUrl: `project:/records/layouts/${layout.id}/layout.rml`,
      defaultParent: layout.mount.defaultParent,
      scopedStyles: layout.mount.scopedStyles,
      script: layout.script,
      rml: layout.rml,
      rcss: layout.rcss,
      lua: layout.lua,
      scalePolicy: layout.scalePolicy,
      contract: { inputs: [], signals: [], state: null },
      sampleState: {},
      environment: document.data.environment,
      cursors: {
        defaultCursor: 'default',
        pointerCursor: 'pointer',
        hotspotCursor: 'pointer',
        named: [],
      },
      shaderMaterials: { schema: 'noveltea.shader-materials', shaders: {}, materials: {} },
    }));
    document.resources = game.resources.assets.map((asset) => {
      const bytes = fs.readFileSync(path.join(fixtureRoot, asset.path));
      return {
        resourceId: `asset:${asset.id}`,
        sourceKind: 'authoring-asset',
        assetId: asset.id,
        usageRoles: ['stage-preview'],
        fetchUrl: `noveltea-asset://source/${asset.path}`,
        logicalPath: `project:/${asset.path}`,
        contentHash: sha(bytes),
        byteSize: bytes.length,
        kind: asset.kind,
        sampling: asset.sampling,
      };
    });
    for (const [shaderId, shader] of Object.entries(material.shaders)) {
      for (const [shaderStage, stageData] of Object.entries(shader.stages)) {
        const shaderVariant = 'essl-300';
        const output = stageData.compiled[shaderVariant];
        document.resources.push({
          resourceId: `shader:${shaderId}:${shaderStage}:${shaderVariant}`,
          sourceKind: 'shader-compiled-output',
          shaderId,
          shaderStage,
          shaderVariant,
          usageRoles: ['material-shader'],
          fetchProjectRelativePath: output.runtimePath.slice('project:/'.length),
          logicalPath: output.runtimePath,
          contentHash: output.byteHash,
          byteSize: output.byteSize,
          kind: 'shader-binary',
        });
      }
    }
    document.resourceRevision = sha(JSON.stringify(document.resources));
    document.revision = sha(JSON.stringify(document.data));
    await send({ type: 'apply-focused-editor-document', document });
    const base = await cyanPixels();
    const redPixels = async () => {
      const bitmap = (await win.webContents.capturePage()).toBitmap();
      let count = 0;
      for (let i = 0; i < bitmap.length; i += 4)
        if (bitmap[i + 2] > 145 && bitmap[i + 1] < 80 && bitmap[i] < 80) count++;
      return count;
    };
    const authoredRed = await waitForPixels(
      (count) => count > 1000,
      'reference B red box',
      redPixels,
    );
    const config = {
      configurationId: 'reference-b',
      routeId: 'reference-b',
      projectInstanceId: document.projectInstanceId,
      recordId: document.recordId,
      revision: document.revision,
      nodePath: ['box'],
      selectionPath: ['box'],
      tool: 'move',
      axis: 'free',
      space: 'world-3d',
      hostInput: true,
    };
    await send({ type: 'set-stage-viewport-edit', configuration: config });
    const selected = await waitForPixels(
      (count) => count > base + 40,
      'reference B box Layers selection',
    );
    await send({ type: 'apply-focused-editor-document', document });
    await waitForPixels(
      (count) => count > base + 40,
      'reference B same revision preserves selection',
    );
    await evaluate(
      'port.postMessage(' +
        JSON.stringify({
          version: 1,
          type: 'stage-viewport-input',
          configurationId: config.configurationId,
          routeId: config.routeId,
          kind: 'wheel',
          point: [0.5, 0.5],
          delta: -400,
        }) +
        ')',
    );
    await waitForPixels(
      (count) => Math.abs(count - authoredRed) > 1000,
      'reference B workspace camera changes box coverage',
      redPixels,
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    await waitForPixels((count) => count <= base + 15, 'reference B Preview hides selection');
    await waitForPixels(
      (count) => Math.abs(count - authoredRed) < 50,
      'reference B Preview restores authored camera',
      redPixels,
    );
    await send({
      type: 'set-stage-viewport-edit',
      configuration: { ...config, nodePath: [], selectionPath: [] },
    });
    const point = [0.5 - 1 / (2 * 6 * Math.tan((25 * Math.PI) / 180) * (16 / 9)), 0.5];
    const hostInput = (kind, extra) =>
      evaluate(
        'port.postMessage(' +
          JSON.stringify({
            version: 1,
            type: 'stage-viewport-input',
            configurationId: config.configurationId,
            routeId: config.routeId,
            kind,
            point,
            pointerId: 17,
            button: 0,
            buttons: kind === 'down' ? 1 : 0,
            shiftKey: false,
            ...extra,
          }) +
          ')',
      );
    await hostInput('down');
    const began = await wait(
      (message) =>
        message.type === 'stage-viewport-drag' &&
        message.configurationId === config.configurationId &&
        message.phase === 'begin',
      'reference B viewport pick',
    );
    assert.deepEqual(began.nodePath, ['box']);
    await waitForPixels((count) => count > base + 40, 'reference B viewport selection renders');
    await hostInput('up');
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    await waitForPixels((count) => count <= base + 15, 'reference B returns to Preview');
    console.log(
      JSON.stringify({
        fixture: 'spatial-reference-b/world',
        baselineCyan: base,
        selectedCyan: selected,
        authoredRed,
      }),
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
