const assert = require('node:assert/strict');
const { createHash } = require('node:crypto');
const fs = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');
const { app, BrowserWindow, protocol, net, nativeImage, ipcMain } = require('electron');
const { pathToFileURL } = require('node:url');

const applicationIndex = process.argv.findIndex((arg) =>
  /certify-(stage-transform-delta|editor-viewport-pixels)\.cjs$/.test(arg),
);
const positional = process.argv.slice(applicationIndex + 1).filter((arg) => !arg.startsWith('--'));
const root = path.resolve(
  positional[0] ?? path.join(__dirname, '../../build/web-editor-preview/apps/editor_preview'),
);
assert.ok(fs.existsSync(path.join(root, 'index.html')), `Preview index.html missing in ${root}`);
// Optional extracted native package export of tests/projects/spatial-reference-b.
// Use the real compiled Stage, image resources and diegetic monitor, without
// maintaining another handwritten representation of its spatial geometry.
let fixtureRoot = positional[1] ? path.resolve(positional[1]) : null;
const outlineMode = process.argv.includes('--outline-pixels');
const stageTextParity = process.argv.includes('--stage-text-parity');
const fixtureDParity = process.argv.includes('--fixture-d-parity');
const fixtureGParity = process.argv.includes('--fixture-g-parity');
const modelReferenceParity = process.argv.includes('--model-reference-parity');
const animatedModelReferenceParity = process.argv.includes('--animated-model-reference-parity');
const lightingReferenceParity = process.argv.includes('--lighting-reference-parity');
const compositingReferenceParity = process.argv.includes('--compositing-reference-parity');
const hdrReferenceParity = process.argv.includes('--hdr-reference-parity');
if (fixtureRoot || outlineMode)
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
// Software rendering on a busy machine outlasts the GPU watchdog, which then kills the process and loses the context.
app.commandLine.appendSwitch('disable-gpu-watchdog');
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
      mounts: [{ slotId: 'hall', stageId: 'hall' }],
      animations: [],
      layouts: [],
      shaderMaterials: { schema: 'noveltea.shader-materials', shaders: {}, materials: {} },
      sampleTimeMs: 0,
    },
  };
};

let hostBundle;
const server = http.createServer((req, res) => {
  res.setHeader('Cross-Origin-Opener-Policy', 'same-origin');
  res.setHeader('Cross-Origin-Embedder-Policy', 'require-corp');
  const url = new URL(req.url, 'http://127.0.0.1');
  if (url.pathname === '/host-parent') {
    res.setHeader('Content-Type', 'text/html');
    return res.end(`<style>html,body,#host,iframe{margin:0;width:100%;height:100%;border:0}
      [data-stage-viewport-input]{position:absolute;inset:0;z-index:10}</style>
      <div id="host"></div><script src="/host-bundle.js"></script>`);
  }
  if (url.pathname === '/host-bundle.js') {
    res.setHeader('Content-Type', 'text/javascript');
    return res.end(hostBundle);
  }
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
  // Hiding the extensions reaches the renderer's own capability probe, unlike a test override.
  const hiddenFloatTargets = process.argv.includes('--hide-float-targets')
    ? '/^(EXT|WEBGL)_color_buffer_(half_)?float$/'
    : process.argv.includes('--hide-full-float-targets') && '/^EXT_color_buffer_float$/';
  if (url.pathname === '/index.html' && hiddenFloatTargets) {
    res.setHeader('Content-Type', 'text/html');
    return res.end(
      `<script>{
        const hidden = ${hiddenFloatTargets};
        const context = WebGL2RenderingContext.prototype;
        const { getExtension, getSupportedExtensions } = context;
        context.getExtension = function (name) {
          return hidden.test(name) ? null : getExtension.call(this, name);
        };
        context.getSupportedExtensions = function () {
          return getSupportedExtensions.call(this)?.filter((name) => !hidden.test(name)) ?? null;
        };
      }</script>` + fs.readFileSync(path.join(root, 'index.html'), 'utf8'),
    );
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

async function certifyHostHover() {
  // Bundle the same renderer input/transport components and production preload
  // used by the editor. No mock IPC API is substituted for the production one.
  const { build } = await import('vite');
  const { default: react } = await import('@vitejs/plugin-react');
  const editorRoot = path.join(__dirname, '..');
  const bundle = async (entry, format, external = []) => {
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
        lib: { entry, name: 'ViewportCertification', formats: [format] },
        rollupOptions: { external },
      },
    });
    const outputs = Array.isArray(result) ? result.flatMap((item) => item.output) : result.output;
    const chunks = outputs.filter((item) => item.type === 'chunk');
    assert.equal(chunks.length, 1);
    return chunks[0].code;
  };
  hostBundle = await bundle(path.join(__dirname, 'certify-stage-hover-host.tsx'), 'iife');
  const preload = path.join(userData, 'cert-hover-preload.cjs');
  fs.writeFileSync(
    preload,
    (await bundle(path.join(editorRoot, 'src/preload.ts'), 'cjs', ['electron'])) +
      `\n;(() => {
        const { contextBridge, ipcRenderer } = require('electron');
        contextBridge.exposeInMainWorld('certHoverProbe', {
          send: () => ipcRenderer.send('cert-hover-send'),
          sync: () => ipcRenderer.sendSync('cert-hover-sync')
        });
      })();`,
  );
  const host = new BrowserWindow({
    width: 960,
    height: 540,
    useContentSize: true,
    webPreferences: { preload, backgroundThrottling: false },
  });
  const observed = [];
  const record = (_event, channel) => observed.push(channel);
  host.webContents.on('ipc-message', record);
  host.webContents.on('ipc-message-sync', record);
  // Handle every production invoke channel, including the session and project
  // channels. The real preload getAppInfo invocation is the positive control.
  const { IPC_CHANNELS } = await import('../src/shared/ipc-channels.ts');
  const appInfo = IPC_CHANNELS.GET_APP_INFO;
  const channels = [...new Set(Object.values(IPC_CHANNELS))];
  for (const channel of channels) {
    ipcMain.handle(channel, () => {
      observed.push(channel);
      if (channel === appInfo) return { certification: true };
      throw new Error('Unexpected production IPC: ' + channel);
    });
  }
  const syncProbe = (event) => {
    event.returnValue = true;
  };
  ipcMain.on('cert-hover-sync', syncProbe);
  try {
    await host.loadURL('http://127.0.0.1:' + server.address().port + '/host-parent');
    const run = (source) => host.webContents.executeJavaScript(source);
    for (let i = 0; i < 300 && !(await run('!!window.hostWitness?.ready')); i++)
      await new Promise((resolve) => setTimeout(resolve, 50));
    assert.ok(
      await run('!!window.hostWitness?.ready'),
      'real renderer handshake: ' + JSON.stringify(await run('window.hostWitness?.errors ?? null')),
    );
    assert.deepEqual(await run('window.noveltea.getAppInfo()'), { certification: true });
    assert.equal(await run('window.certHoverProbe.sync()'), true);
    await run('window.certHoverProbe.send()');
    for (let i = 0; i < 50 && !observed.includes('cert-hover-send'); i++)
      await new Promise((resolve) => setTimeout(resolve, 20));
    for (const channel of [appInfo, 'cert-hover-sync', 'cert-hover-send'])
      assert.ok(observed.includes(channel), 'IPC positive control: ' + channel);
    await run("hostWitness.transport.setPreviewMode('stage')");
    const document = makeDocument('world-3d');
    const ack = await run(
      'hostWitness.transport.applyFocusedEditorDocument(' + JSON.stringify(document) + ', 1)',
    );
    const configuration = {
      configurationId: 'host-sweep',
      routeId: 'cert-host-route',
      projectInstanceId: document.projectInstanceId,
      recordId: document.recordId,
      revision: ack.revision,
      nodePath: ['sprite'],
      selectionPath: ['sprite'],
      space: 'world-3d',
      tool: 'move',
      showGrid: false,
    };
    await run('hostWitness.transport.setStageViewportEdit(' + JSON.stringify(configuration) + ')');
    for (
      let i = 0;
      i < 100 && !(await run("!!document.querySelector('[data-stage-viewport-input]')"));
      i++
    )
      await new Promise((resolve) => setTimeout(resolve, 20));
    const before = observed.length;
    const samples = await run(`(async () => {
      const element = document.querySelector('[data-stage-viewport-input]');
      const frame = () => new Promise(requestAnimationFrame);
      hostWitness.inputs.length = 0;
      for (let i = 0; i < 120; i++) {
        const x = 300 + i * 3;
        for (let j = 0; j < 3; j++) {
          element.dispatchEvent(new PointerEvent('pointermove', {
            clientX: x + j, clientY: 270, pointerId: 1, isPrimary: true, bubbles: true
          }));
        }
        await frame();
      }
      await frame();
      return hostWitness.inputs.filter(sample => sample.kind === 'hover');
    })()`);
    assert.equal(samples.length, 120, '360 pointer events coalesce to 120 native samples');
    for (let i = 0; i < samples.length; i++) {
      assert.ok(Math.abs(samples[i].point[0] - (302 + i * 3) / 960) < 0.0001);
      if (i) assert.ok(samples[i].hoverEpoch > samples[i - 1].hoverEpoch);
    }
    // The native response must cross the real transport back to the host.
    const last = samples.at(-1).hoverEpoch;
    for (let i = 0; i < 100; i++) {
      if (
        await run(
          `hostWitness.messages.some(m => m.type === 'stage-viewport-hover' && m.hoverEpoch === ${last})`,
        )
      )
        break;
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
    assert.ok(
      await run(
        `hostWitness.messages.some(m => m.type === 'stage-viewport-hover' && m.hoverEpoch === ${last})`,
      ),
    );
    assert.equal(observed.length, before, 'zero Electron main IPC during sustained hover');
    assert.deepEqual(await run('hostWitness.errors'), []);
    // Exercise real Chromium focus and mouse events, not a key dispatched
    // directly at the viewport regardless of its current focus.
    const waitFor = async (predicate, label) => {
      for (let i = 0; i < 100; i++) {
        if (await run(predicate)) return;
        await new Promise((resolve) => setTimeout(resolve, 20));
      }
      throw new Error('Timed out: ' + label);
    };
    const surface = "document.querySelector('[data-stage-viewport-input]')";
    const preferences = 'hostWitness.cameraPreferences.at(-1)';
    const hit = (x, y) =>
      `document.querySelector('iframe').contentWindow.Module.ccall('noveltea_viewport_camera_preview_input','number',['string','number','number','number'],['hit',${x},${y},0])===1`;
    const pressP = () => {
      host.webContents.sendInputEvent({ type: 'keyDown', keyCode: 'P' });
      host.webContents.sendInputEvent({ type: 'keyUp', keyCode: 'P' });
    };
    host.focus();
    await run(surface + '.focus()');
    pressP();
    await waitFor('!!' + preferences + ' && ' + hit(0.83, 0.83), 'camera inset enabled');
    await run('hostWitness.inputs.length = 0');
    host.webContents.sendInputEvent({
      type: 'mouseDown',
      x: 800,
      y: 450,
      button: 'left',
      clickCount: 1,
    });
    host.webContents.sendInputEvent({
      type: 'mouseMove',
      x: 400,
      y: 250,
      movementX: -400,
      movementY: -200,
      modifiers: ['leftbuttondown'],
    });
    await waitFor(
      hit(0.416, 0.463) + ' && !(' + hit(0.83, 0.83) + ')',
      'native inset moves while mouse held',
    );
    host.webContents.sendInputEvent({
      type: 'mouseUp',
      x: 400,
      y: 250,
      button: 'left',
      clickCount: 1,
    });
    await waitFor('document.activeElement === ' + surface, 'viewport retains focus');
    await waitFor(
      hit(0.416, 0.1) + " && hostWitness.savedCameraPreferences().edge === 'top'",
      'native inset snaps to top edge and persists placement',
    );
    assert.ok(
      await run(
        "hostWitness.inputs.some(m=>m.kind==='down') && hostWitness.inputs.some(m=>m.kind==='move') && hostWitness.inputs.some(m=>m.kind==='up')",
      ),
      'ordinary input reaches native gesture routing',
    );
    assert.ok(
      !(await run(
        "hostWitness.messages.some(m=>m.type==='stage-viewport-drag' || m.type==='stage-viewport-selection')",
      )),
      'inset never changes scene selection',
    );

    // A real wheel event over the inset changes saved size without an
    // editor-generated placement command or Stage camera navigation.
    const beforeWheelCommands = await run('hostWitness.cameraPreferences.length');
    // Electron's injected wheel delta has the opposite sign to the DOM event.
    host.webContents.sendInputEvent({ type: 'mouseWheel', x: 400, y: 70, deltaX: 0, deltaY: 100 });
    await waitFor(
      'hostWitness.savedCameraPreferences().size===35',
      'native wheel preference report',
    );
    assert.equal(
      await run('hostWitness.cameraPreferences.length'),
      beforeWheelCommands,
      'no preference echo',
    );
    pressP();
    await waitFor(
      preferences + ' === null && !(' + hit(0.416, 0.1) + ')',
      'P hides inset after mouse release',
    );
    console.log(
      JSON.stringify({
        phase: 'production-host-camera-inset',
        liveDrag: true,
        focusRetained: true,
        toggleAfterDrag: true,
      }),
    );
    console.log(
      JSON.stringify({
        phase: 'production-host-hover',
        pointerEvents: 360,
        samples: samples.length,
        mainIpc: observed.length - before,
      }),
    );
  } finally {
    for (const channel of channels) ipcMain.removeHandler(channel);
    ipcMain.removeListener('cert-hover-sync', syncProbe);
    host.destroy();
  }
}

async function main() {
  await app.whenReady();
  const cutoutPixels = Buffer.alloc(32 * 32 * 4);
  for (let y = 0; y < 32; y++)
    for (let x = 0; x < 32; x++)
      if (x < 8 || x >= 24 || y < 8 || y >= 24)
        cutoutPixels.fill(255, (y * 32 + x) * 4, (y * 32 + x + 1) * 4);
  const cutout = nativeImage.createFromBitmap(cutoutPixels, { width: 32, height: 32 }).toPNG();
  if (fixtureRoot || outlineMode)
    protocol.handle('noveltea-asset', async (request) => {
      const url = new URL(request.url);
      if (outlineMode && url.host === 'source' && url.pathname === '/outline-cutout.png')
        return new Response(cutout, {
          headers: {
            'Content-Type': 'image/png',
            'Access-Control-Allow-Origin': '*',
            'Cross-Origin-Resource-Policy': 'cross-origin',
          },
        });
      if (!fixtureRoot) return new Response(null, { status: 404 });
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
  if (process.argv.includes('--host-hover-only')) {
    await certifyHostHover();
    return;
  }
  const parityResolution =
    stageTextParity ||
    fixtureDParity ||
    fixtureGParity ||
    modelReferenceParity ||
    animatedModelReferenceParity ||
    lightingReferenceParity ||
    compositingReferenceParity ||
    hdrReferenceParity;
  const win = new BrowserWindow({
    width: parityResolution ? 1280 : 960,
    height: parityResolution ? 720 : 540,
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
    // Software WebGL compiles every HDR program while several of these run side by side.
    for (let i = 0; i < (hdrReferenceParity ? 4000 : 600); i++) {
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
    // This harness drives pointer commands, not keyboard shortcuts.
    if (message.type === 'set-stage-viewport-edit' && message.configuration) {
      message = {
        ...message,
        configuration: {
          viewportShortcuts: {
            'viewport.select': [],
            'viewport.move': [],
            'viewport.rotate': [],
            'viewport.scale': [],
            'viewport.orientation': [],
            'viewport.pivot': [],
            'viewport.frame': [],
            'viewport.cancel': [],
            'viewport.toggleCameraPreview': [],
          },
          ...message.configuration,
        },
      };
    }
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
  const verifyCameraPreview = async () => {
    const settle = () => new Promise((resolve) => setTimeout(resolve, 500));
    const read = async () => {
      await settle();
      const image = await win.webContents.capturePage();
      return { ...image.getSize(), bytes: image.toBitmap() };
    };
    const pixel = (image, x, y) =>
      Array.from(image.bytes.subarray(4 * (y * image.width + x), 4 * (y * image.width + x) + 3));
    const verifyNativeBorder = (image, rect, label) => {
      const left = Math.round(rect.x * image.width);
      const top = Math.round(rect.y * image.height);
      const right = Math.round((rect.x + rect.width) * image.width);
      const bottom = Math.round((rect.y + rect.height) * image.height);
      // Probe the middle quarter of each edge away from the authored geometry.
      const qx = Math.round(left + (right - left) * 0.25);
      const qy = Math.round(top + (bottom - top) * 0.25);
      const pairs = [
        [
          [qx, top],
          [qx, top + 3],
        ],
        [
          [qx, bottom - 1],
          [qx, bottom - 4],
        ],
        [
          [left, qy],
          [left + 3, qy],
        ],
        [
          [right - 1, qy],
          [right - 4, qy],
        ],
      ];
      for (const [edge, inside] of pairs) {
        const a = pixel(image, ...edge),
          b = pixel(image, ...inside);
        assert.ok(
          a.every((v, i) => v > b[i] + 40),
          label + ' native border aligns with inset edge: ' + JSON.stringify({ edge, a, b }),
        );
      }
    };
    const inset = { x: 0.65, y: 0.7, width: 0.3, height: 0.3 };
    for (const space of ['canvas-2d', 'world-3d']) {
      const document = makeDocument(space);
      if (space === 'canvas-2d') {
        document.data.stages[0].nodes[1].visualColor = '#f02030';
        document.data.stages[0].nodes[1].bounds = { x: -300, y: -200, width: 600, height: 400 };
      }
      document.revision = sha(JSON.stringify(document.data));
      const ack = await send({ type: 'apply-focused-editor-document', document });
      const configuration = {
        configurationId: 'camera-preview-' + space,
        routeId: 'camera-preview',
        projectInstanceId: document.projectInstanceId,
        recordId: document.recordId,
        revision: ack.revision,
        space,
        nodePath: [],
        selectionPath: [],
        tool: 'select',
        hostInput: true,
        showGrid: false,
      };
      await send({ type: 'set-stage-viewport-edit', configuration });
      await send({ type: 'reset-stage-workspace-camera' });
      const before = await read();
      await send({
        type: 'set-stage-camera-preview',
        preferences: { size: 30, edge: 'bottom', offset: inset.x / 0.7 },
      });
      const enabled = await read();
      verifyNativeBorder(enabled, inset, space + ' initial');
      const x = Math.round(enabled.width * 0.8),
        y = Math.round(enabled.height * 0.85);
      const baseline = pixel(before, x, y),
        center = pixel(enabled, x, y);
      console.log(JSON.stringify({ phase: 'camera-preview', space, baseline, center }));
      assert.notDeepEqual(center, baseline, space + ' authored output appears inside inset');
      if (space === 'canvas-2d')
        assert.ok(
          center[2] > 180 && center[2] > center[1] * 2,
          'Canvas authored red sprite visible',
        );
      else assert.ok(Math.min(...center) > 150, 'World authored white mesh visible');
      const moved = await evaluate(`(() => {
        const m = document.querySelector('iframe').contentWindow.Module;
        return m.ccall('noveltea_viewport_camera','number',['string','number','number','number','number','number'],['pan',.5,.5,.2,0,0]);
      })()`);
      assert.equal(moved, 1);
      assert.deepEqual(
        pixel(await read(), x, y),
        center,
        'Workspace navigation does not change authored inset',
      );
      await send({ type: 'set-stage-camera-preview', preferences: null });
      const withoutInset = await read();
      await send({
        type: 'set-stage-camera-preview',
        preferences: { size: 30, edge: 'top', offset: 0.05 / 0.7 },
      });
      const repositioned = await read();
      verifyNativeBorder(repositioned, { ...inset, x: 0.05, y: 0 }, space + ' repositioned');
      const oldEdgeX = Math.round(repositioned.width * 0.725);
      const oldEdgeY = Math.round(repositioned.height * 0.7);
      assert.deepEqual(
        pixel(repositioned, oldEdgeX, oldEdgeY),
        pixel(withoutInset, oldEdgeX, oldEdgeY),
        'Old inset border leaves no residue',
      );

      assert.deepEqual(
        pixel(
          repositioned,
          Math.round(repositioned.width * 0.2),
          Math.round(repositioned.height * 0.15),
        ),
        center,
        'Inset moves with normalized rectangle',
      );
      // Native hit-testing witnesses intermediate geometry without reporting
      // any per-frame rectangle to the editor. Wheel uses the ordinary input port.
      await send({
        type: 'set-stage-camera-preview',
        preferences: { size: 30, edge: 'bottom', offset: 1 },
      });
      await read();
      const hit = (x, y) =>
        evaluate(
          `document.querySelector('iframe').contentWindow.Module.ccall('noveltea_viewport_camera_preview_input','number',['string','number','number','number'],['hit',${x},${y},0])`,
        );
      const wheel = (delta) =>
        evaluate(
          `port.postMessage(${JSON.stringify({ version: 1, type: 'stage-viewport-input', configurationId: configuration.configurationId, routeId: configuration.routeId, kind: 'wheel', point: [0.9, 0.9], delta })})`,
        );
      const samplesStart = await evaluate('messages.length');
      await wheel(-400);
      await wait(
        (m) =>
          m.type === 'stage-camera-preview-preferences' &&
          m.configurationId === configuration.configurationId &&
          m.preferences.size === 50,
        'native wheel target',
      );
      assert.equal(await hit(0.51, 0.9), 0, 'native size does not jump directly to target');
      for (let i = 0; i < 100; i++) {
        if (await hit(0.67, 0.9)) break;
        await new Promise((resolve) => setTimeout(resolve, 10));
      }
      assert.equal(await hit(0.67, 0.9), 1, 'native hit area grows during animation');
      await wheel(600);
      await wait(
        (m) =>
          m.type === 'stage-camera-preview-preferences' &&
          m.configurationId === configuration.configurationId &&
          m.preferences.size === 20,
        'native wheel reversal',
      );
      const finalScale = await read();
      verifyNativeBorder(
        finalScale,
        { x: 0.8, y: 0.8, width: 0.2, height: 0.2 },
        space + ' animated final',
      );
      assert.equal(await hit(0.79, 0.9), 0);
      assert.equal(await hit(0.81, 0.9), 1);
      const reports = await evaluate(
        `messages.slice(${samplesStart}).filter(m=>m.type==='stage-camera-preview-preferences')`,
      );
      assert.deepEqual(
        reports.map((m) => m.preferences.size),
        [50, 20],
        'only persistent targets cross the port',
      );
      console.log(
        JSON.stringify({
          phase: 'camera-preview-native-wheel',
          space,
          reports: reports.length,
          final: 20,
        }),
      );
      await send({ type: 'set-stage-camera-preview', preferences: null });
      await send({ type: 'set-stage-viewport-edit', configuration: null });
      const cleared = await read();
      assert.notDeepEqual(
        pixel(cleared, Math.round(cleared.width * 0.2), Math.round(cleared.height * 0.2)),
        center,
        'Inset disappears in Preview',
      );
    }
  };
  if (process.argv.includes('--workspace-wheel-pause-only')) {
    const document = makeDocument('world-3d');
    // Keep the object visible even after a large dolly away from it.
    document.data.stages[0].nodes[0].camera.near = 0.1;
    document.data.stages[0].nodes[0].camera.far = 1000;
    document.revision = sha(JSON.stringify(document.data));
    const ack = await send({ type: 'apply-focused-editor-document', document });
    const configuration = {
      configurationId: 'workspace-wheel-pause',
      routeId: 'workspace-wheel-pause',
      projectInstanceId: document.projectInstanceId,
      recordId: document.recordId,
      revision: ack.revision,
      space: 'world-3d',
      nodePath: [],
      selectionPath: [],
      tool: 'select',
      hostInput: true,
      showGrid: false,
    };
    await send({ type: 'set-stage-viewport-edit', configuration });
    await send({ type: 'reset-stage-workspace-camera' });
    const settle = () => new Promise((resolve) => setTimeout(resolve, 1300));
    const measure = async () => {
      await settle();
      const image = await win.webContents.capturePage();
      const { width, height } = image.getSize();
      const bytes = image.toBitmap();
      let count = 0;
      // Count the central white mesh, excluding other geometry.
      for (let y = Math.round(height * 0.15); y < height * 0.85; y++)
        for (let x = Math.round(width * 0.25); x < width * 0.75; x++) {
          const i = 4 * (y * width + x);
          if (Math.min(bytes[i], bytes[i + 1], bytes[i + 2]) > 200) count++;
        }
      return count;
    };
    const burst = async (delta, count) => {
      const input = {
        version: 1,
        type: 'stage-viewport-input',
        configurationId: configuration.configurationId,
        routeId: configuration.routeId,
        kind: 'wheel',
        point: [0.5, 0.5],
        delta,
      };
      await evaluate(`for(let i=0;i<${count};i++)port.postMessage(${JSON.stringify(input)})`);
    };
    const initial = await measure();
    assert.ok(initial > 1000, 'initial mesh visible');
    await burst(100, 12);
    const distant = await measure();
    assert.ok(distant > 0 && distant < initial / 10, 'large scroll-out changes camera distance');
    // The animation has fully settled before the reverse burst, forcing
    // creation of a new Twink controller with the same native dolly reference.
    await burst(-100, 12);
    const returned = await measure();
    console.log(JSON.stringify({ phase: 'workspace-wheel-pause', initial, distant, returned }));
    assert.ok(
      Math.abs(returned - initial) / initial < 0.02,
      'opposite wheel burst restores original magnification after pause',
    );
    await burst(100, 6);
    const halfway = await measure();
    await burst(100, 6);
    const distantAgain = await measure();
    assert.ok(
      Math.abs(distantAgain - distant) <= Math.max(2, distant * 0.05),
      'splitting a wheel burst does not change its final zoom',
    );
    await burst(-100, 12);
    const returnedAgain = await measure();
    assert.ok(
      Math.abs(returnedAgain - initial) / initial < 0.02,
      'second paused reversal restores original magnification',
    );
    console.log(
      JSON.stringify({
        phase: 'workspace-wheel-split',
        initial,
        halfway,
        distantAgain,
        returnedAgain,
      }),
    );
    win.destroy();
    return;
  }
  if (process.argv.includes('--camera-preview-only')) {
    await verifyCameraPreview();
    win.destroy();
    return;
  }
  const verifyOverlayResize = async () => {
    const style = {
      gizmoSize: 36,
      gizmoThickness: 1,
      gizmoOpacity: 1,
      pickTolerance: 0.1,
      selectionStyle: 'silhouette',
      outlineWidth: 2,
      editableColor: '#ff9d32',
      readOnlyColor: '#b38aff',
      occludedBounds: true,
    };
    const settle = () => new Promise((resolve) => setTimeout(resolve, 700));
    const read = async () => {
      await settle();
      const image = await win.webContents.capturePage();
      return { ...image.getSize(), bytes: image.toBitmap() };
    };
    const corner = (image) =>
      Array.from(
        image.bytes.subarray((20 * image.width + 20) * 4, (20 * image.width + 20) * 4 + 3),
      );
    const failures = [];
    for (const space of ['canvas-2d', 'world-3d']) {
      win.setContentSize(960, 540);
      const document = makeDocument(space);
      const nodes = document.data.stages[0].nodes;
      if (space === 'canvas-2d') {
        nodes[1].bounds = { x: -800, y: -400, width: 1600, height: 800 };
        nodes[2].transform.position = [2100, 540, 0];
      } else {
        nodes[0].camera = { projection: 'orthographic-3d', verticalSize: 5.4, near: 0.1, far: 20 };
        nodes[1] = {
          id: 'sprite',
          transform: { position: [0, 0, -4] },
          camera: { projection: 'orthographic-3d', verticalSize: 4.5, near: 0.1, far: 2 },
        };
        nodes[2].transform.position = [5.5, 0, -4];
      }
      document.revision = sha(JSON.stringify(document.data));
      const ack = await send({ type: 'apply-focused-editor-document', document });
      await send({
        type: 'set-stage-viewport-style',
        style,
        canvasStyle: style,
        showHitRegions: false,
      });
      const configuration = {
        configurationId: 'overlay-resize-' + space,
        routeId: 'overlay-resize',
        projectInstanceId: document.projectInstanceId,
        recordId: document.recordId,
        revision: ack.revision,
        space,
        nodePath: ['sprite'],
        selectionPath: ['sprite'],
        tool: 'move',
        axis: 'free',
        hostInput: true,
        showGrid: false,
      };
      await send({ type: 'set-stage-viewport-edit', configuration });
      await send({ type: 'reset-stage-workspace-camera' });
      let baseline;
      for (const [w, h] of [
        [960, 540],
        [1280, 540],
        [960, 740],
        [960, 540],
      ]) {
        win.setContentSize(w, h);
        const image = await read();
        const { width, height, bytes } = image;
        const dpr = width / w;
        let right = -1,
          bottom = -1;
        for (let y = 0; y < height; ++y) {
          for (let x = 0; x < width; ++x) {
            const i = (y * width + x) * 4;
            const [b, g, r] = bytes.subarray(i, i + 3);
            if (r - b > 90 && g > b + 20) {
              right = Math.max(right, x);
              bottom = Math.max(bottom, y);
            }
          }
        }
        // Canvas uses the contain scale without clipping at the reference guide.
        // World keeps its vertical lens, expanding the horizontal FOV with width.
        const x = right / dpr - w / 2;
        const y = bottom / dpr - h / 2;
        if (!baseline) {
          assert.ok(x > 340 && y > 180, space + ' fixture reaches far edges');
          baseline = [x, y];
        }
        const scale = space === 'world-3d' ? h / 540 : Math.min(w / 960, h / 540);
        // The selected orthographic Camera helper itself visualizes the output
        // aspect, so its width scales with host width, independent of vertical FOV.
        const expectedX = Math.min(
          w / 2 - 1,
          baseline[0] * (space === 'world-3d' ? w / 960 : scale),
        );
        const expectedY = Math.min(h / 2 - 1, baseline[1] * scale);
        const background = corner(image);
        console.log(
          JSON.stringify({
            phase: 'overlay-resize',
            space,
            w,
            h,
            x,
            y,
            expectedX,
            expectedY,
            background,
          }),
        );
        if (
          Math.abs(x - expectedX) > 4 ||
          Math.abs(y - expectedY) > 4 ||
          Math.max(...background) < 15
        )
          failures.push({ space, w, h, x, y, expectedX, expectedY, background });
        if (w === 1280) {
          // This node lies in the former right presentation bar.
          const u = (space === 'canvas-2d' ? 1210 : 1190) / w;
          const picked = await evaluate(`(() => {
            const m = document.querySelector('iframe').contentWindow.Module;
            return m.ccall('noveltea_viewport_edit_pick', 'string', ['number','number'], [${u},0.5]);
          })()`);
          if (picked !== '["other"]') failures.push({ space, outsideFramePick: picked });
          await send({ type: 'set-stage-viewport-edit', configuration: null });
          const preview = await read();
          if (Math.max(...corner(preview)) > 5)
            failures.push({ space, previewBar: corner(preview) });
          await send({ type: 'set-stage-viewport-edit', configuration });
          const restored = await read();
          if (Math.max(...corner(restored)) < 15)
            failures.push({ space, restoredEditBar: corner(restored) });
          // A structural publication must not silently restore the fitted
          // Preview viewport while the same Edit lease remains active.
          const replacement = structuredClone(document);
          replacement.data.stages[0].nodes[2].transform.scale = [1.1, 1.1, 1];
          replacement.revision = sha(JSON.stringify(replacement.data));
          const replaced = await send({
            type: 'apply-focused-editor-document',
            document: replacement,
          });
          configuration.revision = replaced.revision;
          const republished = await read();
          if (Math.max(...corner(republished)) < 15)
            failures.push({ space, republishedEditBar: corner(republished) });
        }
      }
      await send({ type: 'set-stage-viewport-edit', configuration: null });
    }
    assert.deepEqual(
      failures,
      [],
      'Edit fills the host, preserves projection and picks beyond the reference; Preview restores bars',
    );
  };
  if (process.argv.includes('--overlay-resize-only')) {
    await verifyOverlayResize();
    win.destroy();
    return;
  }
  if (process.argv.includes('--native-prepared-only')) {
    assert.ok(fixtureRoot, 'Native prepared witness requires its temporary artifact directory');
    const envelope = JSON.parse(
      fs.readFileSync(path.join(fixtureRoot, 'focused-document.json'), 'utf8'),
    );
    const document = {
      kind: envelope.kind,
      recordId: envelope.recordId,
      projectInstanceId: 'native-prepared-cert',
      projectRevision: 1,
      inputRevision: sha('native-prepared-input'),
      revision: envelope.revision,
      resourceRevision: envelope.resourceRevision,
      resources: envelope.resources.map((entry, i) => {
        const pinnedFetchPath = `__focused-prepared/${'a'.repeat(32)}/${i}`;
        const bytes = fs.readFileSync(path.join(fixtureRoot, pinnedFetchPath));
        assert.equal(sha(bytes), entry.contentHash);
        assert.equal(bytes.length, entry.byteSize);
        return { ...entry, usageRoles: [], pinnedFetchPath };
      }),
      data: envelope.data,
    };
    const ack = await send({
      type: 'apply-focused-editor-document',
      document,
      ...(['model-preview', 'character-preview'].includes(document.kind)
        ? {}
        : { retiredOverlayIds: [] }),
    });
    assert.equal(ack.disposition, 'applied');
    assert.equal(ack.projectInstanceId, document.projectInstanceId);
    if (process.argv.includes('--feature-lab-vrm-scrub')) {
      assert.equal(document.recordId, 'lab-humanoid-models');
      const generation = sequence;
      let requestSeq = 0;
      const inspect = async () => {
        const result = await send({ type: 'devtools-request-debug-report' });
        return (
          await wait(
            (m) => m.type === 'devtools-debug-report' && m.requestId === result.requestId,
            'Feature Lab debug report',
          )
        ).report;
      };
      const base = {
        projectInstanceId: document.projectInstanceId,
        recordId: document.recordId,
        baseRevision: document.revision,
        generation,
      };
      await send({
        type: 'set-stage-viewport-edit',
        configuration: {
          configurationId: 'feature-lab-vrm-edit',
          routeId: 'feature-lab-vrm',
          projectInstanceId: document.projectInstanceId,
          recordId: document.recordId,
          revision: document.revision,
          space: 'world-3d',
          nodePath: ['constraint-twist'],
          selectionPath: ['constraint-twist'],
          tool: 'select',
          axis: 'free',
          hostInput: true,
          showGrid: false,
        },
      });
      await send({
        type: 'set-focused-controller-mode',
        generation,
        requestSeq: 1,
        action: 'play',
      });
      const before = await inspect();
      const verify = async () => {
        const current = await inspect();
        assert.equal(current.snapshot.stage.controllerMode, 'live-play');
        assert.equal(current.snapshot.host.hostGeneration, before.snapshot.host.hostGeneration);
        assert.deepEqual(current.snapshot.stage.nodes, before.snapshot.stage.nodes);
      };
      assert.equal(before.snapshot.stage.controllerMode, 'live-play');
      assert.ok(
        before.snapshot.stage.nodes.some((node) => node.authored?.path?.[0] === 'constraint-twist'),
      );
      for (const value of [0.1, 0.4, 0.9]) {
        await send({
          type: 'apply-stage-transient-patch',
          patch: {
            ...base,
            requestSeq: ++requestSeq,
            nodePath: ['constraint-twist'],
            ops: [{ op: 'replace', path: '/model/expressionWeights/happy', value }],
          },
        });
        await verify();
      }
      await verify();
      await send({
        type: 'apply-stage-transient-patch',
        patch: {
          ...base,
          requestSeq: ++requestSeq,
          nodePath: ['constraint-twist'],
          ops: [
            {
              op: 'add',
              path: '/model/morphWeights',
              value: {
                'Face_Blendshape.Fcl_EYE_Close': 0.8,
              },
            },
          ],
        },
      });
      await verify();
      await send({
        type: 'clear-stage-transient-patch',
        clear: {
          ...base,
          requestSeq: ++requestSeq,
        },
      });
      await verify();
      // Publish the final authored value, then the undo and redo documents.
      // The editor CommandBus history itself is covered by StageEditor Vitest.
      const committed = structuredClone(document);
      committed.data.stages[0].nodes.find(
        (node) => node.id === 'constraint-twist',
      ).model.expressionWeights.happy = 0.9;
      committed.revision = sha(JSON.stringify(committed.data));
      await send({
        type: 'apply-stage-transient-patch',
        patch: {
          ...base,
          requestSeq: ++requestSeq,
          nodePath: ['constraint-twist'],
          ops: [{ op: 'replace', path: '/model/expressionWeights/happy', value: 0.9 }],
        },
      });
      await send({
        type: 'mark-stage-transient-committed',
        clear: {
          ...base,
          requestSeq: ++requestSeq,
        },
      });
      for (const next of [committed, document, committed]) {
        const applied = await send({
          type: 'apply-focused-editor-document',
          document: next,
          retiredOverlayIds: [],
        });
        assert.equal(applied.resourceStageGeneration, ack.resourceStageGeneration);
        await verify();
      }
      console.log('PASS: Feature Lab VRM transient patch transport and occurrence continuity');
      win.destroy();
      return;
    }
    if (
      process.argv.includes('--model-audition') ||
      process.argv.includes('--character-audition')
    ) {
      const generation = ack.sampleGeneration ?? sequence;
      let sampleSequence = 0;
      let controllerSequence = 0;
      const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
      const read = async () => {
        const image = await win.webContents.capturePage();
        const pixels = image.toBitmap();
        const { width, height } = image.getSize();
        let count = 0;
        let x = 0;
        let y = 0;
        for (let i = 0; i < pixels.length; i += 4) {
          const [b, g, r] = [pixels[i], pixels[i + 1], pixels[i + 2]];
          if (b > r + 40 && g > r + 30) {
            count++;
            x += (i / 4) % width;
            y += Math.floor(i / 4 / width);
          }
        }
        return {
          count,
          x: count ? x / count : 0,
          point: count ? [x / count / width, y / count / height] : [0, 0],
        };
      };
      const stable = async () => {
        let last = null;
        let repeats = 0;
        for (let i = 0; i < 100; i++) {
          await sleep(50);
          const current = await read();
          repeats =
            last &&
            current.count > 100 &&
            Math.abs(current.x - last.x) < 0.05 &&
            Math.abs(current.count - last.count) < 5
              ? repeats + 1
              : 0;
          if (i >= 5 && repeats >= 3) return current;
          last = current;
        }
        throw new Error(
          'Model audition did not produce a stable visible sample: ' + JSON.stringify(last),
        );
      };
      const sample = async (time) => {
        await send({
          type: 'set-focused-preview-sample-time',
          generation,
          requestSeq: ++sampleSequence,
          sampleTimeMs: time,
        });
        return stable();
      };
      const mode = async (action, expected) => {
        const start = await evaluate('window.messages.length');
        await send({
          type: 'set-focused-controller-mode',
          generation,
          requestSeq: ++controllerSequence,
          action,
        });
        await wait(
          (m, i) =>
            i >= start &&
            m.type === 'focused-controller-state' &&
            m.generation === generation &&
            m.mode === expected,
          'Model preview ' + expected,
        );
      };
      const neutral = await stable();
      const zero = await sample(0);
      const half = await sample(500);
      const end = await sample(1000);
      const repeated = await sample(500);
      if (document.kind === 'character-preview') {
        assert.ok(Math.abs(neutral.x - half.x) < 1, 'Initial Character scrub matches 500 ms');
        assert.ok(half.x > zero.x + 10, 'Character Gesture/Pose changes visible geometry');
        assert.ok(end.x > half.x + 10, 'Character Pose remains after the Gesture ends');
        assert.ok(Math.abs(repeated.x - half.x) < 0.1, 'Repeated Character scrub is deterministic');
        console.log(
          JSON.stringify({
            phase: 'character-audition-wasm',
            zero: zero.x,
            half: half.x,
            end: end.x,
            repeated: repeated.x,
          }),
        );
        win.destroy();
        return;
      }
      assert.ok(Math.abs(neutral.x - zero.x) < 1, 'Neutral pose matches authored rest');
      assert.ok(half.x > zero.x + 10, 'Model clip visibly translates at 500 ms');
      assert.ok(end.x > half.x + 10, 'Model clip visibly translates at 1000 ms');
      assert.ok(Math.abs(repeated.x - half.x) < 0.1, 'Repeated scrub is deterministic');
      const restored = await sample(null);
      assert.ok(Math.abs(restored.x - neutral.x) < 1, 'Neutral restores authored rest');
      if (document.kind === 'stage-preview') {
        await mode('play', 'live-play');
        let moved = null;
        for (let i = 0; i < 30; i++) {
          await sleep(50);
          moved = await read();
          if (moved.x > neutral.x + 10) break;
        }
        assert.ok(moved && moved.x > neutral.x + 10, 'Live Model clock advances');
        await mode('pause', 'live-paused');
        const paused = await stable();
        await sleep(250);
        assert.ok(Math.abs((await read()).x - paused.x) < 1, 'Paused Model clock is stable');
        await mode('reset', 'neutral');
        assert.ok(Math.abs((await stable()).x - neutral.x) < 1, 'Live reset returns to Neutral');
        const configuration = {
          configurationId: 'model-audition-edit',
          routeId: 'model-audition',
          projectInstanceId: document.projectInstanceId,
          recordId: document.recordId,
          revision: ack.revision,
          space: 'world-3d',
          nodePath: [],
          selectionPath: [],
          tool: 'select',
          axis: 'free',
          hostInput: true,
          showGrid: false,
        };
        await send({ type: 'set-stage-viewport-edit', configuration });
        const { point } = await stable();
        const picked = await evaluate(`(() => {
          const m = document.querySelector('iframe').contentWindow.Module;
          return JSON.parse(m.ccall('noveltea_viewport_edit_pick','string',
            ['number','number'], ${JSON.stringify(point)}));
        })()`);
        assert.deepEqual(picked, ['first'], 'Model surface selects its owning Stage Node');
        const start = await evaluate('window.messages.length');
        await evaluate(
          'port.postMessage(' +
            JSON.stringify({
              version: 1,
              type: 'stage-viewport-input',
              kind: 'down',
              point,
              configurationId: configuration.configurationId,
              routeId: configuration.routeId,
              pointerId: 99,
              button: 0,
              buttons: 1,
              altKey: true,
            }) +
            ')',
        );
        const drilled = await wait(
          (m, i) =>
            i >= start &&
            m.type === 'stage-viewport-selection' &&
            m.configurationId === configuration.configurationId &&
            m.modelNode !== undefined,
          'Model Node drill selection',
        );
        assert.deepEqual(drilled.selectionPath, ['first']);
        assert.equal(drilled.modelNode, 0);
        await send({ type: 'set-stage-viewport-edit', configuration: null });
      }
      console.log(
        JSON.stringify({
          phase: 'model-audition-wasm',
          kind: document.kind,
          zero: zero.x,
          half: half.x,
          end: end.x,
          repeated: repeated.x,
        }),
      );
      win.destroy();
      return;
    }
    if (document.kind === 'model-preview') {
      assert.equal(ack.kind, 'model-preview');
      assert.equal(ack.recordId, document.recordId);
      const nextRoot = positional[2];
      if (nextRoot) {
        // This witness uses two differently sampled slots from the same
        // texture. Require visible geometry, not merely successful protocol
        // acknowledgments. Exact cross-target pixels are certified separately.
        const visibleScene = async (blue) => {
          for (let attempt = 0; attempt < 60; attempt++) {
            await new Promise((resolve) => setTimeout(resolve, 50));
            const pixels = (await win.webContents.capturePage()).toBitmap();
            let expected = 0;
            let other = 0;
            for (let i = 0; i < pixels.length; i += 4) {
              const [b, g, r] = [pixels[i], pixels[i + 1], pixels[i + 2]];
              const isBlue = b > r + 40 && g > r + 30;
              const isOrange = r > b + 50 && r > g + 20;
              expected += Number(blue ? isBlue : isOrange);
              other += Number(blue ? isOrange : isBlue);
            }
            if (expected > 100 && expected > other * 4) return expected;
          }
          throw new Error(
            `Model scene did not render the expected ${blue ? 'blue' : 'orange'} texture.`,
          );
        };
        const firstPixels = await visibleScene(true);
        // Switch scenes in the same live focused host, without creating a
        // new Project identity or relying on Stage edit overlays.
        fixtureRoot = path.resolve(nextRoot);
        const nextEnvelope = JSON.parse(
          fs.readFileSync(path.join(fixtureRoot, 'focused-document.json'), 'utf8'),
        );
        assert.equal(nextEnvelope.kind, 'model-preview');
        assert.equal(nextEnvelope.recordId, document.recordId);
        assert.notEqual(nextEnvelope.revision, document.revision);
        const next = {
          ...document,
          inputRevision: sha('second-model-scene'),
          revision: nextEnvelope.revision,
          resourceRevision: nextEnvelope.resourceRevision,
          resources: nextEnvelope.resources.map((entry, i) => {
            const pinnedFetchPath = `__focused-prepared/${'a'.repeat(32)}/${i}`;
            const bytes = fs.readFileSync(path.join(fixtureRoot, pinnedFetchPath));
            assert.equal(sha(bytes), entry.contentHash);
            assert.equal(bytes.length, entry.byteSize);
            return { ...entry, usageRoles: [], pinnedFetchPath };
          }),
          data: nextEnvelope.data,
        };
        const switched = await send({ type: 'apply-focused-editor-document', document: next });
        assert.equal(switched.disposition, 'applied');
        assert.equal(switched.kind, 'model-preview');
        assert.equal(switched.revision, next.revision);
        assert.equal(switched.recordId, document.recordId);
        assert.equal(switched.projectInstanceId, document.projectInstanceId);
        const secondPixels = await visibleScene(false);
        console.log(
          JSON.stringify({
            phase: 'model-scene-switch-wasm',
            first: ack.revision,
            second: switched.revision,
            firstPixels,
            secondPixels,
          }),
        );
      }
      win.destroy();
      return;
    }
    if (process.argv.includes('--controller-playback')) {
      const generation = sequence;
      let requestSeq = 0;
      const inspect = async () => {
        const result = await send({ type: 'devtools-request-debug-report' });
        return (
          await wait(
            (m) => m.type === 'devtools-debug-report' && m.requestId === result.requestId,
            'Controller DevTools report',
          )
        ).report;
      };
      const mode = async (action, expected, inputs, settlement) => {
        const start = await evaluate('window.messages.length');
        await send({
          type: 'set-focused-controller-mode',
          generation,
          requestSeq: ++requestSeq,
          action,
          ...(inputs === undefined ? {} : { inputs }),
        });
        return await wait(
          (m, index) =>
            index >= start &&
            m.type === 'focused-controller-state' &&
            m.generation === generation &&
            m.mode === expected &&
            (settlement === undefined || m.settlement?.kind === settlement),
          'Controller ' + expected,
        );
      };
      const initial = await inspect();
      assert.equal(initial.snapshot.stage.controllerMode, 'neutral');
      assert.ok(!initial.snapshot.stage.nodes.some((node) => node.transient));
      await mode('play', 'live-play', { count: 7 });
      // Publication and engine ticks are asynchronous relative to the port
      // acknowledgment. Wait for the native transient witness.
      let live;
      for (let i = 0; i < 100; i++) {
        live = await inspect();
        if (live.snapshot.stage.nodes.some((node) => node.transient)) break;
        await new Promise((resolve) => setTimeout(resolve, 20));
      }
      assert.ok(
        live.snapshot.stage.nodes.some((node) => node.transient),
        'Live transient witness',
      );
      assert.equal(live.snapshot.stage.controllerMode, 'live-play');
      await mode('pause', 'live-paused');
      const paused = await inspect();
      assert.equal(paused.snapshot.stage.controllerMode, 'live-paused');
      assert.ok(paused.snapshot.stage.nodes.some((node) => node.transient));
      await mode('reset', 'neutral');
      assert.ok(!(await inspect()).snapshot.stage.nodes.some((node) => node.transient));
      const finished = await mode('play', 'live-paused', { count: 9 }, 'finished');
      assert.deepEqual(finished.settlement, { kind: 'finished', outcome: 'done', payload: 9 });
      await send({
        type: 'set-focused-preview-sample-time',
        generation,
        requestSeq: 1,
        sampleTimeMs: 250,
      });
      const scrubbed = await inspect();
      assert.equal(scrubbed.snapshot.stage.controllerMode, 'neutral');
      assert.ok(!scrubbed.snapshot.stage.nodes.some((node) => node.transient));
      console.log(JSON.stringify({ phase: 'focused-controller-wasm', passed: true }));
      win.destroy();
      return;
    }
    if (hdrReferenceParity) {
      const plan = JSON.parse(fs.readFileSync(path.join(fixtureRoot, 'hdr-plan.json'), 'utf8'));
      // Screenshots of software WebGL are slow, so wait for real frames instead of sampling often.
      const drawn = () =>
        evaluate(`new Promise((done) => {
          const frame = document.querySelector('iframe').contentWindow;
          let left = 3;
          const next = () => (left-- ? frame.requestAnimationFrame(next) : done());
          next();
        })`);
      const captureStable = async (label) => {
        let previous = null;
        let stable = 0;
        for (let attempt = 0; attempt < 60; ++attempt) {
          await drawn();
          const image = await win.webContents.capturePage();
          assert.deepEqual(image.getSize(), { width: 1280, height: 720 });
          const bitmap = image.toBitmap();
          stable = previous?.equals(bitmap) ? stable + 1 : 0;
          previous = bitmap;
          if (stable >= 2) return bitmap;
        }
        throw new Error(`HDR Reference ${document.recordId}: unstable ${label}`);
      };
      const samples = new Map();
      const generation = sequence;
      for (const [index, time] of plan.times.entries()) {
        if (document.kind === 'room-preview') {
          // A Room preview is live, so only its still regions are comparable.
          let bitmap;
          for (let attempt = 0; attempt < 60; ++attempt) {
            await drawn();
            bitmap = (await win.webContents.capturePage()).toBitmap();
            if (attempt >= 5 && bitmap.some((value, i) => i % 4 < 3 && value > 100)) break;
          }
          fs.writeFileSync(path.join(fixtureRoot, `wasm-${time}.bgra`), bitmap);
          continue;
        }
        await send({
          type: 'set-focused-preview-sample-time',
          generation,
          requestSeq: index + 1,
          sampleTimeMs: time,
        });
        const bitmap = await captureStable(`${time} ms`);
        if (samples.has(time)) {
          assert.ok(samples.get(time).equals(bitmap), `Repeated ${time} ms sample changed`);
        } else {
          samples.set(time, bitmap);
          fs.writeFileSync(path.join(fixtureRoot, `wasm-${time}.bgra`), bitmap);
        }
      }
      const inspections = {};
      if (plan.modes.length) {
        // Inspection applies only while the Stage is being edited.
        await send({
          type: 'set-stage-viewport-edit',
          configuration: {
            configurationId: 'hdr-inspection',
            routeId: 'hdr-inspection',
            projectInstanceId: document.projectInstanceId,
            recordId: document.recordId,
            revision: document.revision,
            space: document.data.stages[0].space,
            nodePath: [],
            selectionPath: [],
            tool: 'select',
            axis: 'free',
            hostInput: false,
            showGrid: false,
          },
        });
        const base = await captureStable('uninspected');
        for (const [index, mode] of plan.modes.entries()) {
          const start = await evaluate('window.messages.length');
          const request = await send({
            type: 'set-stage-viewport-inspection',
            inspection: {
              projectInstanceId: document.projectInstanceId,
              recordId: document.recordId,
              revision: document.revision,
              requestSeq: index + 1,
              selectionPath: [],
              mode: 'final',
              weightChannel: 'all',
              showNeutralGrid: false,
              showDisplacedGrid: false,
              showConservativeBounds: false,
              showRenderSurfacePreview: false,
              output: { index: plan.output ?? 0, mode },
            },
          });
          const bitmap = await captureStable(mode);
          const reply = await wait(
            (m, i) =>
              i >= start &&
              m.type === 'stage-viewport-inspection' &&
              m.requestId === request.requestId,
            `Output inspection ${mode}`,
          );
          inspections[mode] = reply.snapshot;
          fs.writeFileSync(path.join(fixtureRoot, `wasm-inspect-${mode}.bgra`), bitmap);
        }
        await send({ type: 'set-stage-viewport-inspection', inspection: null });
        assert.ok(
          (await captureStable('restored')).equals(base),
          'Inspection changed the ordinary picture',
        );
      }
      fs.writeFileSync(
        path.join(fixtureRoot, 'wasm-hdr.json'),
        JSON.stringify(
          {
            inspections,
            gpu: await app.getGPUInfo('complete'),
            electron: process.versions.electron,
            chrome: process.versions.chrome,
          },
          null,
          2,
        ),
      );
      win.destroy();
      return;
    }
    if (
      fixtureDParity ||
      fixtureGParity ||
      modelReferenceParity ||
      animatedModelReferenceParity ||
      lightingReferenceParity ||
      compositingReferenceParity
    ) {
      const gallery = document.recordId === 'gallery';
      const times = compositingReferenceParity
        ? document.kind === 'room-preview'
          ? [0]
          : document.recordId === 'character-rig'
            ? [0, 500, 1000, 1500, 500, 0]
            : document.recordId === 'window-environment'
              ? [0, 1000, 0]
              : document.recordId === 'world-fabric-foliage'
                ? [0, 500, 0]
                : [0, 0]
        : lightingReferenceParity
          ? ['toon', 'six-axis'].includes(document.recordId)
            ? [0, 500, 1500, 500, 0]
            : [0, 0]
          : animatedModelReferenceParity
            ? [500, 1200, 500]
            : modelReferenceParity
              ? document.recordId === 'static-multimaterial'
                ? [0, 0]
                : [500, 1200, 500]
              : gallery || fixtureGParity
                ? [0, 1000, 500, 1000, 500]
                : [1000, 0, 1000];
      const fixtureName = compositingReferenceParity
        ? 'Compositing & Deformation Reference'
        : lightingReferenceParity
          ? 'Lighting Reference'
          : animatedModelReferenceParity
            ? 'Animated Model Reference'
            : modelReferenceParity
              ? 'Model Reference'
              : fixtureGParity
                ? 'G'
                : 'D';
      const samples = new Map();
      const generation = sequence;
      const foreground = (bitmap, full = false) => {
        let count = 0;
        const box = gallery ? [50, 20, 1100, 90] : [0, 0, 1280, 720];
        for (let y = box[1]; y < box[3]; ++y) {
          for (let x = box[0]; x < box[2]; ++x) {
            const i = (y * 1280 + x) * 4;
            const [b, g, r] = [bitmap[i], bitmap[i + 1], bitmap[i + 2]];
            if (fixtureGParity) {
              const channel = document.recordId === 'canvas' ? r : g;
              const others = document.recordId === 'canvas' ? Math.max(g, b) : Math.max(r, b);
              if (channel > (full ? 200 : 20) && channel > others * 1.5) ++count;
            } else if (
              gallery
                ? Math.min(r, g, b) > 180
                : Math.max(r, g, b) >
                  (lightingReferenceParity || compositingReferenceParity
                    ? 40
                    : animatedModelReferenceParity
                      ? 80
                      : 180)
            )
              ++count;
          }
        }
        return count;
      };
      let fullCount = 0;
      for (const [index, time] of times.entries()) {
        if (!(compositingReferenceParity && document.kind === 'room-preview')) {
          await send({
            type: 'set-focused-preview-sample-time',
            generation,
            requestSeq: index + 1,
            sampleTimeMs: time,
          });
        }
        let previous = null;
        let stable = 0;
        let bitmap;
        for (let attempt = 0; attempt < 240; ++attempt) {
          await new Promise((resolve) => setTimeout(resolve, 25));
          const image = await win.webContents.capturePage();
          assert.deepEqual(image.getSize(), { width: 1280, height: 720 });
          bitmap = image.toBitmap();
          stable = previous?.equals(bitmap) ? stable + 1 : 0;
          previous = bitmap;
          const count = foreground(bitmap);
          const ready = fixtureGParity
            ? time === 0
              ? count === 0
              : time === 1000
                ? foreground(bitmap, true) > 100
                : count > 100 && foreground(bitmap, true) === 0
            : gallery
              ? time === 0
                ? count === 0
                : time === 1000
                  ? count > 100
                  : count > 100 && count < fullCount
              : count > 100;
          // Live room-preview may animate continuously (e.g., rain/blur), so accept once rendered.
          const roomReady =
            compositingReferenceParity && document.kind === 'room-preview' && attempt >= 8 && ready;
          if ((attempt >= 5 && stable >= 3 && ready) || roomReady) break;
          if (attempt === 239)
            throw new Error(
              `Fixture ${fixtureName} ${document.recordId}: unstable ${time} ms sample (${count})`,
            );
        }
        if (gallery && time === 1000) fullCount = foreground(bitmap);
        if (samples.has(time)) {
          assert.ok(
            samples.get(time).equals(bitmap),
            `Fixture ${fixtureName} repeated ${time} ms sample changed`,
          );
        } else {
          samples.set(time, bitmap);
          fs.writeFileSync(path.join(fixtureRoot, `wasm-${time}.bgra`), bitmap);
        }
      }
      const inspectionPlanPath = path.join(fixtureRoot, 'inspection-plan.json');
      if (compositingReferenceParity && fs.existsSync(inspectionPlanPath)) {
        const plan = JSON.parse(fs.readFileSync(inspectionPlanPath, 'utf8'));
        const space = document.data?.stages?.[0]?.space ?? 'canvas-2d';
        const captureStable = async () => {
          let prev = null;
          let stableCount = 0;
          let bmp = null;
          for (let attempt = 0; attempt < 120; ++attempt) {
            await new Promise((resolve) => setTimeout(resolve, 25));
            bmp = (await win.webContents.capturePage()).toBitmap();
            stableCount = prev?.equals(bmp) ? stableCount + 1 : 0;
            prev = bmp;
            if (attempt >= 4 && stableCount >= 3) break;
          }
          return bmp;
        };
        const countChangedPixels = (a, b) => {
          let changed = 0;
          for (let i = 0; i < a.length; i += 4) {
            if (
              Math.abs(a[i] - b[i]) > 3 ||
              Math.abs(a[i + 1] - b[i + 1]) > 3 ||
              Math.abs(a[i + 2] - b[i + 2]) > 3
            ) {
              ++changed;
            }
          }
          return changed;
        };
        // Native #922 viewport inspection applies while Stage Edit mode is active.
        await send({
          type: 'set-stage-viewport-edit',
          configuration: {
            configurationId: `inspect-cert-${document.recordId}`,
            routeId: `inspect-cert-${document.recordId}`,
            projectInstanceId: document.projectInstanceId,
            recordId: document.recordId,
            revision: document.revision,
            space,
            nodePath: plan[0]?.selectionPath ?? [],
            selectionPath: plan[0]?.selectionPath ?? [],
            tool: 'select',
            axis: 'free',
            hostInput: false,
            showGrid: false,
          },
        });
        const editBaseBitmap = await captureStable();
        const results = [];
        const neutralCoverage = new Map();
        let inspectSeq = 0;
        for (const step of plan) {
          const msgStart = await evaluate('window.messages.length');
          const req = await send({
            type: 'set-stage-viewport-inspection',
            inspection: {
              projectInstanceId: document.projectInstanceId,
              recordId: document.recordId,
              revision: document.revision,
              requestSeq: ++inspectSeq,
              selectionPath: step.selectionPath,
              mode: step.mode ?? 'final',
              weightChannel: step.weightChannel ?? 'all',
              showNeutralGrid: Boolean(step.showNeutralGrid),
              showDisplacedGrid: Boolean(step.showDisplacedGrid),
              showConservativeBounds: Boolean(step.showConservativeBounds),
              showRenderSurfacePreview: Boolean(step.showRenderSurfacePreview),
            },
          });
          const reply = await wait(
            (m, idx) =>
              idx >= msgStart &&
              m.type === 'stage-viewport-inspection' &&
              m.requestId === req.requestId,
            `Inspection reply ${step.label}`,
          );
          const bmp = await captureStable();
          let gridCoverage = null;
          if (step.showNeutralGrid !== step.showDisplacedGrid && !step.showConservativeBounds) {
            const key = JSON.stringify(step.selectionPath);
            const coverage = new Set();
            for (let i = 0; i < bmp.length; i += 4) {
              if (
                Math.abs(bmp[i] - editBaseBitmap[i]) > 3 ||
                Math.abs(bmp[i + 1] - editBaseBitmap[i + 1]) > 3 ||
                Math.abs(bmp[i + 2] - editBaseBitmap[i + 2]) > 3
              )
                coverage.add(i);
            }
            if (step.showNeutralGrid) neutralCoverage.set(key, coverage);
            else {
              const neutral = neutralCoverage.get(key);
              const shared = [...coverage].filter((pixel) => neutral.has(pixel)).length;
              gridCoverage = {
                neutralOnly: neutral.size - shared,
                displacedOnly: coverage.size - shared,
                shared,
              };
            }
          }
          results.push({
            label: step.label,
            gridCoverage,
            changedPixelsVsBase: editBaseBitmap ? countChangedPixels(editBaseBitmap, bmp) : null,
            snapshot: reply.snapshot,
          });
        }
        await send({ type: 'set-stage-viewport-inspection', inspection: null });
        const restoredEdit = await captureStable();
        const restoredEditDiff = editBaseBitmap
          ? countChangedPixels(editBaseBitmap, restoredEdit)
          : 0;
        await send({ type: 'set-stage-viewport-edit', configuration: null });
        const restoredPreview = await captureStable();
        const baseBitmap = samples.get(0);
        const restoredDiff = baseBitmap ? countChangedPixels(baseBitmap, restoredPreview) : 0;
        fs.writeFileSync(
          path.join(fixtureRoot, 'wasm-inspection.json'),
          JSON.stringify(
            {
              results,
              restoredEditDiffPixelsVsBase: restoredEditDiff,
              restoredDiffPixelsVsBase: restoredDiff,
            },
            null,
            2,
          ),
        );
      }
      const gpu = await app.getGPUInfo('complete');
      fs.writeFileSync(
        path.join(fixtureRoot, 'wasm-renderer.json'),
        JSON.stringify(
          {
            backend: 'WebGL2',
            requestedAngleBackend: 'swiftshader',
            gpu,
            documentRevision: document.revision,
            resourceRevision: document.resourceRevision,
            electron: process.versions.electron,
            chrome: process.versions.chrome,
          },
          null,
          2,
        ),
      );
      win.destroy();
      return;
    }
    if (stageTextParity) {
      // Capture the actual widget at the same logical dimensions and time
      // as the native witness. Do not use the delta fixture's transforms.
      const generation = sequence;
      const whitePixels = (bitmap) => {
        let count = 0;
        for (let i = 0; i < bitmap.length; i += 4)
          if (Math.min(bitmap[i], bitmap[i + 1], bitmap[i + 2]) > 180) ++count;
        return count;
      };
      if (document.data.textStylePlayback) {
        const commands = [
          [1000, 'advance'],
          [1000, 'click'],
          [1000, 'click'],
          [1100, 'click'],
          [1800, 'advance'],
          [1800, 'click'],
          [2800, 'advance'],
        ];
        for (const [index, [sampleTimeMs, textPlaybackAction]] of commands.entries())
          await send({
            type: 'set-focused-preview-sample-time',
            generation,
            requestSeq: index + 1,
            sampleTimeMs,
            textPlaybackAction,
          });
        let previous = null;
        let stable = 0;
        let bitmap;
        for (let attempt = 0; attempt < 120; ++attempt) {
          await new Promise((resolve) => setTimeout(resolve, 25));
          const image = await win.webContents.capturePage();
          assert.deepEqual(image.getSize(), { width: 1280, height: 720 });
          bitmap = image.toBitmap();
          stable = previous?.equals(bitmap) ? stable + 1 : 0;
          previous = bitmap;
          if (attempt >= 5 && stable >= 3 && whitePixels(bitmap) > 100) break;
          if (attempt === 119) throw new Error('Typography playback sample was not presented.');
        }
        fs.writeFileSync(path.join(fixtureRoot, 'wasm-playback.bgra'), bitmap);
        console.log(
          JSON.stringify({ phase: 'typography-playback-wasm', count: whitePixels(bitmap) }),
        );
        win.destroy();
        return;
      }
      const samples = [];
      for (const [index, time] of [0, 1000, 500, 1000, 500].entries()) {
        await send({
          type: 'set-focused-preview-sample-time',
          generation,
          requestSeq: index + 1,
          sampleTimeMs: time,
        });
        // The acknowledgement is a native command acknowledgement, not a
        // compositor presentation fence. Wait for a stable rendered sample.
        let previous = null;
        let stable = 0;
        let bitmap;
        for (let attempt = 0; attempt < 120; ++attempt) {
          await new Promise((resolve) => setTimeout(resolve, 25));
          const image = await win.webContents.capturePage();
          assert.deepEqual(image.getSize(), { width: 1280, height: 720 });
          bitmap = image.toBitmap();
          stable = previous?.equals(bitmap) ? stable + 1 : 0;
          previous = bitmap;
          const count = whitePixels(bitmap);
          const ready =
            time === 0
              ? count === 0
              : time === 1000
                ? count > 100 && (index !== 3 || count === samples[1].count)
                : count > 0 && count < samples[1].count;
          if (attempt >= 5 && stable >= 3 && ready) break;
          if (attempt === 119)
            throw new Error(`Unstable Text sample ${time}: ${count} white pixels`);
        }
        samples.push({ time, count: whitePixels(bitmap), bitmap });
      }
      assert.ok(
        samples[1].bitmap.equals(samples[3].bitmap),
        'World clock independent full-reveal sample',
      );
      assert.ok(
        samples[2].bitmap.equals(samples[4].bitmap),
        'Deterministic repeated half-reveal sample',
      );
      fs.writeFileSync(path.join(fixtureRoot, 'wasm-500.bgra'), samples[2].bitmap);
      console.log(
        JSON.stringify({
          phase: 'stage-text-wasm',
          counts: samples.map(({ time, count }) => ({ time, count })),
        }),
      );
      win.destroy();
      return;
    }
    const again = await send({
      type: 'apply-focused-editor-document',
      document,
      retiredOverlayIds: [],
    });
    assert.equal(again.resourceStageGeneration, ack.resourceStageGeneration);
    if (document.kind === 'stage-preview') {
      // The initial revision comes from the real host, not the synthetic
      // Stage used by the low-level delta timing fixture below.
      const stage = document.data.stages.find((item) => item.id === document.recordId);
      const node = stage?.nodes.find((item) => !item.camera);
      assert.ok(node, 'Native Stage witness requires a non-Camera root node');
      let baseRevision = again.revision;
      for (let i = 0; i < 2; i++) {
        const transforms = [
          {
            nodeAddress: { compositionInstances: [], terminal: [node.id] },
            transform: { ...node.transform, position: [i + 1, 0, 0] },
          },
        ];
        const nextRevision = sha(
          JSON.stringify({ baseRevision, projectRevision: i + 2, transforms }),
        );
        const delta = {
          projectInstanceId: document.projectInstanceId,
          recordId: document.recordId,
          baseRevision,
          nextRevision,
          retiredOverlayIds: [],
          transforms,
        };
        const applied = await send({ type: 'apply-stage-transform-delta', delta });
        assert.equal(applied.resourceStageGeneration, ack.resourceStageGeneration);
        assert.equal(applied.revision, nextRevision);
        assert.equal(
          (await send({ type: 'apply-stage-transform-delta', delta }, false)).errorCode,
          'focused-preview.delta-rejected',
        );
        baseRevision = applied.revision;
      }
    }
    console.log(
      JSON.stringify({
        phase: 'native-prepared-wasm',
        kind: document.kind,
        recordId: document.recordId,
        resources: document.resources.length,
        revision: ack.revision,
      }),
    );
    win.destroy();
    return;
  }
  if (process.argv.includes('--room-viewport-only')) {
    const seed = makeDocument('canvas-2d');
    delete seed.data.environment.profile.scalePolicy;
    const bounds = (x, y, width, height) => ({ x, y, width, height });
    const document = {
      ...seed,
      kind: 'room-preview',
      data: {
        schema: 'noveltea.room-preview',
        environment: seed.data.environment,
        room: {
          roomId: 'hall',
          recordLabel: 'Hall',
          displayName: 'Hall',
          visit: { visitIndex: 1, sourceRoomId: null, entryExitId: null },
        },
        luaAdmission: {
          definitions: [],
          variableIds: [],
          properties: [],
          interactableLocationIds: [],
          compositionDraftCharacterIds: [],
          compositionDraftInteractableIds: [],
        },
        queryState: { variables: [], properties: [], definitions: [], interactableLocations: [] },
        shaderMaterials: seed.data.shaderMaterials,
        cursors: {
          defaultCursor: 'default',
          pointerCursor: 'pointer',
          hotspotCursor: 'pointer',
          named: [],
        },
        world: {
          presentationSpace: {
            size: { width: 1920, height: 1080 },
            bounds: null,
            edgePolicy: 'contain',
            view: { center: { x: 960, y: 540 }, zoom: 1, rotationDegrees: 0 },
          },
          animations: [],
          anchors: [{ id: 'anchor', bounds: bounds(0.2, 0.2, 0.1, 0.1) }],
          background: {
            assetId: null,
            materialId: null,
            fit: 'cover',
            color: '#202020',
            materialParameters: [],
            materialTextures: [],
          },
          placements: [
            {
              id: 'empty',
              bounds: bounds(0.65, 0.65, 0.15, 0.15),
              layoutOrder: null,
              label: null,
              layoutId: null,
            },
          ],
          persistentCharacters: [],
          cast: [],
          interactables: [],
          props: [],
          environments: [],
          overlays: [],
          hotspots: [],
        },
        layouts: [],
        ui: { description: { markup: 'plain', source: { kind: 'resolved', text: '' } }, exits: [] },
        composition: null,
      },
    };
    const publish = async (retiredOverlayIds = []) => {
      document.revision = sha(JSON.stringify(document.data));
      document.projectRevision++;
      return send({ type: 'apply-focused-editor-document', document, retiredOverlayIds });
    };
    const ack = await publish();
    const config = {
      ownerKind: 'room-preview',
      roomSemantics: true,
      roomSelection: [],
      hostInput: true,
      configurationId: 'room-cert',
      routeId: 'room-cert-route',
      projectInstanceId: document.projectInstanceId,
      recordId: document.recordId,
      revision: ack.revision,
      nodePath: [],
      tool: 'select',
    };
    await send({ type: 'set-stage-viewport-edit', configuration: config });
    const input = (kind, point, extra = {}) =>
      evaluate(
        'port.postMessage(' +
          JSON.stringify({
            version: 1,
            type: 'stage-viewport-input',
            configurationId: config.configurationId,
            routeId: config.routeId,
            kind,
            point,
            pointerId: 71,
            button: 0,
            buttons: kind === 'up' ? 0 : 1,
            ...extra,
          }) +
          ')',
      );
    const next = async (phase, action) => {
      const count = await evaluate('window.messages.length');
      await action();
      for (let i = 0; i < 300; i++) {
        const events = await evaluate(`window.messages.slice(${count})`);
        const event = events.find((m) => m.type === 'room-viewport-semantic' && m.phase === phase);
        if (event) return event;
        await new Promise((resolve) => setTimeout(resolve, 20));
      }
      throw new Error('Missing Room event: ' + phase);
    };
    const near = (actual, expected) =>
      assert.ok(Math.abs(actual - expected) < 0.002, `${actual} != ${expected}`);
    const drag = (from, to) =>
      next('release', async () => {
        await input('down', from);
        await input('move', to);
        await input('up', to);
      });
    const project = (point) => next('project-point', () => input('room-project-point', point));
    const click = (point) =>
      next('selection', async () => {
        await input('down', point);
        await input('up', point);
      });
    assert.deepEqual((await click([0.25, 0.25])).selection, [{ kind: 'anchor', id: 'anchor' }]);
    const first = await drag([0.25, 0.25], [0.35, 0.25]);
    const second = await drag([0.35, 0.25], [0.45, 0.25]);
    assert.equal(first.intent.kind, 'translate');
    assert.equal(second.intent.kind, 'translate');
    near(first.intent.delta.x, 0.1);
    near(second.intent.delta.x, 0.1);
    const zoom = await next('camera', () => input('wheel', [0.5, 0.5], { delta: -120 }));
    assert.ok(zoom.zoom > 1);
    const before = (await project([0.4, 0.4])).point;
    document.data.world.anchors[0].bounds.x += first.intent.delta.x;
    const firstAck = await publish([first.gestureId]);
    const after = await project([0.4, 0.4]);
    assert.equal(after.revision, firstAck.revision);
    near(after.point[0], before[0]);
    near(after.point[1], before[1]);
    const fit = await next('camera', () => input('room-fit', undefined, { fitSignal: 5 }));
    near(fit.zoom, 1);
    assert.equal(fit.fitSignal, 5);
    assert.deepEqual((await click([0.45, 0.25])).selection, [{ kind: 'anchor', id: 'anchor' }]);
    document.data.world.anchors[0].bounds.x += second.intent.delta.x;
    await publish([second.gestureId]);
    const resized = await drag([0.5, 0.3], [0.55, 0.35]);
    assert.equal(resized.intent.kind, 'resize');
    near(resized.intent.bounds.width, 0.15);
    near(resized.intent.bounds.height, 0.15);
    document.data.world.anchors[0].bounds = resized.intent.bounds;
    await publish([resized.gestureId]);
    assert.deepEqual((await click([0.72, 0.72])).selection, [{ kind: 'placement', id: 'empty' }]);
    const began = await next('begin', async () => {
      await input('down', [0.72, 0.72]);
      await input('move', [0.8, 0.8]);
    });
    const canceled = await next('cancel', () => input('cancel'));
    assert.equal(canceled.gestureId, began.gestureId);
    assert.deepEqual((await click([0.72, 0.72])).selection, [{ kind: 'placement', id: 'empty' }]);
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    const stage = makeDocument('world-3d').data.stages[0];
    document.data.spatial = {
      stages: [stage],
      mounts: [
        { slotId: 'back', stageId: stage.id },
        { slotId: 'front', stageId: stage.id },
      ],
      compositions: [],
      animations: [],
      layouts: [],
    };
    document.data.world.anchors[0].bounds = bounds(0.43, 0.4, 0.05, 0.05);
    document.data.world.overlays = [
      {
        overlayId: 'overlay',
        condition: { kind: 'always' },
        layoutId: 'overlay-layout',
        visible: true,
        order: 0,
      },
    ];
    document.data.layouts = [
      {
        instanceId: 'overlay-instance',
        layoutId: 'overlay-layout',
        mount: { kind: 'room-overlay', overlayId: 'overlay', order: 0, visible: true },
        source: {
          kind: 'authored',
          layoutKind: 'document',
          templateId: null,
          sourceUrl: 'project:/layouts/overlay.rml',
          defaultParent: null,
          scopedStyles: false,
          scriptNamespace: null,
          rml: {
            kind: 'inline',
            text: '<rml><head></head><body><div style="position: absolute; left: 48%; top: 48%; width: 4%; height: 4%; background-color: #ff0000;"></div></body></rml>',
          },
          rcss: { kind: 'inline', text: '' },
          lua: { kind: 'inline', text: '' },
        },
        scriptEnabled: false,
        containsDedicatedLuaSource: false,
        containsExecutableRmlLua: false,
        contract: { inputs: [], signals: [], state: null },
        scalePolicy: { ui: 'inherit', text: 'inherit' },
      },
    ];
    const explicitAck = await publish();
    const { roomSemantics: _roomSemantics, roomSelection: _roomSelection, ...readOnly } = config;
    await send({
      type: 'set-stage-viewport-edit',
      configuration: { ...readOnly, revision: explicitAck.revision },
    });
    const pick = async (point) => {
      const count = await evaluate('window.messages.length');
      await input('down', point);
      await input('up', point);
      for (let i = 0; i < 300; i++) {
        const events = await evaluate(`window.messages.slice(${count})`);
        const event = events.find((m) => m.type === 'room-viewport-selection');
        if (event) return event;
        await new Promise((resolve) => setTimeout(resolve, 20));
      }
      throw new Error('Missing explicit Room pick');
    };
    assert.deepEqual((await pick([0.455, 0.425])).target, { kind: 'anchor', id: 'anchor' });
    assert.deepEqual((await pick([0.5, 0.5])).target, { kind: 'overlay', id: 'overlay' });
    assert.deepEqual((await pick([0.55, 0.5])).mount, { slotId: 'front', stageId: stage.id });
    assert.equal((await pick([0.55, 0.5])).open, true);
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    console.log(
      'PASS: native Room anchor/placement selection, rapid FIFO release, prefix retirement, zoom retention, Fit acknowledgment, resize, Escape cancellation, explicit Overlay priority and repeated Stage mount drill-in',
    );
    return;
  }
  await send({ type: 'set-preview-mode', mode: 'stage' });
  if (process.argv.includes('--translation-tracking-only')) {
    const doc = makeDocument('world-3d');
    const original = [1.2, 0.4, -4];
    const yaw = (35 * Math.PI) / 180;
    const xAxis = [Math.cos(yaw), 0, -Math.sin(yaw)];
    const focal = 270 / Math.tan((100 * Math.PI) / 360);
    const project = ([x, y, z]) => [480 + (focal * x) / -z, 270 - (focal * y) / -z];
    const pivot = project(original);
    doc.data.stages[0].nodes[0].camera.fovDeg = 100;
    doc.data.stages[0].nodes[1].transform = { position: original, rotationDeg: [0, 35, 0] };
    doc.revision = sha(JSON.stringify(doc.data));
    const ack = await send({ type: 'apply-focused-editor-document', document: doc });
    await send({
      type: 'set-stage-viewport-style',
      style: {
        gizmoSize: 80,
        gizmoThickness: 1.5,
        gizmoOpacity: 1,
        pickTolerance: 0.1,
        selectionStyle: 'silhouette',
        outlineWidth: 2,
        editableColor: '#ff9d32',
        readOnlyColor: '#b38aff',
        occludedBounds: true,
      },
      showHitRegions: false,
    });
    for (const axis of ['XY', 'X']) {
      const config = {
        configurationId: 'tracking-' + axis,
        routeId: 'tracking-route',
        projectInstanceId: doc.projectInstanceId,
        recordId: doc.recordId,
        revision: ack.revision,
        space: 'world-3d',
        nodePath: ['sprite'],
        selectionPath: ['sprite'],
        tool: 'move',
        axis: 'free',
        orientation: 'local',
        hostInput: true,
        showGrid: false,
      };
      await send({ type: 'set-stage-viewport-edit', configuration: config });
      await send({ type: 'reset-stage-workspace-camera' });
      await new Promise((resolve) => setTimeout(resolve, 300));
      const offset = axis === 'XY' ? [80 * 0.225 * xAxis[0], -80 * 0.225] : [80 * xAxis[0], 0];
      const start = [pivot[0] + offset[0], pivot[1] + offset[1]];
      const expectedAxisPosition = original.map((v, i) => v + 1.5 * xAxis[i]);
      const axisPoint = project(expectedAxisPosition);
      const displacement =
        axis === 'XY' ? [95, -48] : [axisPoint[0] - pivot[0], axisPoint[1] - pivot[1]];
      // Add perpendicular motion for the one-dimensional axis constraint.
      const cursorDelta =
        axis === 'XY'
          ? displacement
          : [displacement[0] - displacement[1] * 0.4, displacement[1] + displacement[0] * 0.4];
      const end = start.map((v, i) => v + cursorDelta[i]);
      const input = (kind, point, buttons) =>
        evaluate(
          'port.postMessage(' +
            JSON.stringify({
              version: 1,
              type: 'stage-viewport-input',
              kind,
              point: [point[0] / 960, point[1] / 540],
              buttons,
              button: 0,
              pointerId: 88,
              configurationId: config.configurationId,
              routeId: config.routeId,
            }) +
            ')',
        );
      await input('down', start, 1);
      const began = await wait(
        (m) =>
          m.type === 'stage-viewport-drag' &&
          m.configurationId === config.configurationId &&
          m.phase === 'begin',
        'translation ' + axis + ' admission',
      );
      assert.equal(began.handle, 'Move · ' + axis);
      await input('move', end, 1);
      await input('up', end, 0);
      const released = await wait(
        (m) =>
          m.type === 'stage-viewport-drag' &&
          m.configurationId === config.configurationId &&
          m.dragId === began.dragId &&
          m.phase === 'release',
        'translation ' + axis + ' release',
      );
      const position = released.transform?.position ?? released.position;
      const projected = project(position);
      const error = Math.hypot(
        projected[0] - pivot[0] - displacement[0],
        projected[1] - pivot[1] - displacement[1],
      );
      const delta = position.map((v, i) => v - original[i]);
      const planeError = Math.abs(delta[0] * Math.sin(yaw) + delta[2] * Math.cos(yaw));
      console.log(
        JSON.stringify({ phase: 'translation-tracking', axis, error, planeError, position }),
      );
      assert.ok(error < 0.1, 'projected grab offset follows cursor: ' + error);
      assert.ok(planeError < 0.0001, 'local constraint is preserved');
      if (axis === 'X') assert.ok(Math.abs(delta[1]) < 0.0001, 'axis does not move in Y');
      await send({ type: 'set-stage-viewport-edit', configuration: null });
    }
    console.log('PASS: perspective plane and axis translation tracking');
    win.destroy();
    return;
  }
  if (process.argv.includes('--wheel-zoom-only')) {
    const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
    const capture = async () => (await win.webContents.capturePage()).toBitmap();
    for (const space of ['canvas-2d', 'world-3d']) {
      const doc = makeDocument(space);
      const ack = await send({ type: 'apply-focused-editor-document', document: doc });
      const configuration = {
        configurationId: 'wheel-zoom-' + space,
        routeId: 'wheel-zoom-route',
        projectInstanceId: doc.projectInstanceId,
        recordId: doc.recordId,
        revision: ack.revision,
        space,
        nodePath: ['sprite'],
        selectionPath: ['sprite'],
        tool: 'move',
        axis: 'free',
        hostInput: true,
        showGrid: false,
      };
      await send({ type: 'set-stage-viewport-edit', configuration });
      await send({ type: 'reset-stage-workspace-camera' });
      await delay(300);
      const before = await capture();
      const wheel = async (deltas) => {
        await evaluate(`(() => { for (const delta of ${JSON.stringify(deltas)}) {
          port.postMessage({... ${JSON.stringify({
            version: 1,
            type: 'stage-viewport-input',
            configurationId: configuration.configurationId,
            routeId: configuration.routeId,
            kind: 'wheel',
            point: [0.5, 0.5],
          })}, delta});
        } })()`);
      };
      await wheel(Array(60).fill(-5));
      const hashes = new Set();
      for (let i = 0; i < 12; i++) {
        await delay(35);
        hashes.add(sha(await capture()));
      }
      await delay(650);
      const zoomed = await capture();
      assert.notEqual(sha(zoomed), sha(before), space + ' wheel changes camera');
      assert.ok(hashes.size >= 2, space + ' renders intermediate zoom frames');
      await delay(250);
      assert.equal(sha(await capture()), sha(zoomed), space + ' settles exactly');
      await wheel(Array(60).fill(5));
      await delay(900);
      // Compare geometry with one-pixel tolerance: subpixel rounding in the
      // accumulated float camera transform may change boundary rasterization.
      const reversed = await capture();
      const difference = (a, b) => {
        let count = 0;
        for (let i = 0; i < a.length; i += 4)
          if (
            Math.max(
              Math.abs(a[i] - b[i]),
              Math.abs(a[i + 1] - b[i + 1]),
              Math.abs(a[i + 2] - b[i + 2]),
            ) > 24
          )
            count++;
        return count;
      };
      const motionPixels = difference(before, zoomed);
      const reversedPixels = difference(before, reversed);
      assert.ok(
        motionPixels > 100 && reversedPixels < Math.max(40, motionPixels * 0.025),
        space +
          ' reverses the accumulated zoom: ' +
          JSON.stringify({ motionPixels, reversedPixels }),
      );
      await wheel([-300]);
      await send({ type: 'reset-stage-workspace-camera' });
      await delay(700);
      assert.equal(sha(await capture()), sha(before), space + ' reset cancels pending zoom');
      await send({ type: 'set-stage-viewport-edit', configuration: null });
      console.log(
        JSON.stringify({
          phase: 'smooth-wheel-zoom',
          space,
          intermediateFrames: hashes.size,
          motionPixels,
          reversedPixels,
        }),
      );
    }
    console.log('PASS: smooth wheel zoom, reversal and reset cancellation');
    win.destroy();
    return;
  }
  if (process.argv.includes('--motion-pose-only')) {
    assert.ok(fixtureRoot, 'Motion pose witness requires the compiled b-motion fixture');
    const game = JSON.parse(fs.readFileSync(path.join(fixtureRoot, 'game'), 'utf8'));
    const stage = game.stages.find((item) => item.id === 'foreground');
    const composition = game.compositions.find((item) => item.id === 'panel');
    const track = game.motionTracks.find((item) => item.id === 'drift');
    const asset = game.resources.assets.find((item) => item.id === 'white');
    assert.ok(stage && composition && track && asset);
    const bytes = fs.readFileSync(path.join(fixtureRoot, asset.path));
    const document = makeDocument('canvas-2d');
    document.recordId = stage.id;
    document.data.stages = [stage];
    document.data.mounts = [{ slotId: stage.id, stageId: stage.id }];
    document.data.compositions = [composition];
    document.data.motionTracks = [track];
    document.resources = [
      {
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
      },
    ];
    document.resourceRevision = sha(JSON.stringify(document.resources));
    await evaluate(`(() => {
      const module = document.querySelector('iframe').contentWindow.Module;
      const ccall = module.ccall;
      window.motionScrubSamples = [];
      module.ccall = function(name, ...args) {
        if (name !== 'noveltea_preview_set_focused_sample_time') return ccall.call(this, name, ...args);
        const start = performance.now();
        const result = ccall.call(this, name, ...args);
        if (result) window.motionScrubSamples.push(performance.now() - start);
        return result;
      };
    })()`);
    const whiteAt = (image, x, y) => {
      const { width, height } = image.getSize();
      const bitmap = image.toBitmap();
      const px = Math.round((x / 1920) * width);
      const py = Math.round((y / 1080) * height);
      for (let row = py - 2; row <= py + 2; row++)
        for (let col = px - 2; col <= px + 2; col++) {
          const i = (row * width + col) * 4;
          if (Math.min(bitmap[i], bitmap[i + 1], bitmap[i + 2]) < 220) return false;
        }
      return true;
    };
    const verifyScrub = async (doc, ys) => {
      doc.revision = sha(JSON.stringify(doc.data));
      await send({ type: 'apply-focused-editor-document', document: doc });
      const generation = sequence;
      let requestSeq = 0;
      const times = [0, 500, 1000, 250, 750, 0, 1000];
      const ackSamples = [];
      for (const time of times) {
        const started = performance.now();
        await send({
          type: 'set-focused-preview-sample-time',
          generation,
          requestSeq: ++requestSeq,
          sampleTimeMs: time,
        });
        ackSamples.push(performance.now() - started);
        const x = 300 + 1.2 * time;
        let matched = false;
        for (let retry = 0; retry < 100; retry++) {
          const image = await win.webContents.capturePage();
          if (
            ys.every((y) => whiteAt(image, x, y)) &&
            ys.every((y) =>
              [300, 600, 900, 1200, 1500].every(
                (other) => other === x || !whiteAt(image, other, y),
              ),
            )
          ) {
            matched = true;
            break;
          }
          await new Promise((resolve) => setTimeout(resolve, 25));
        }
        assert.ok(matched, `${doc.kind}: sampled pose at ${time} ms (x=${x}, ys=${ys})`);
      }
      // Measure actual native scrub calls separately from message polling and
      // compositor readback. The pose witness above is intentionally separate.
      await evaluate('window.motionScrubSamples = []');
      const loopStarted = performance.now();
      for (let i = 0; i < 64; i++) {
        await send({
          type: 'set-focused-preview-sample-time',
          generation,
          requestSeq: ++requestSeq,
          sampleTimeMs: (137 * i) % 1001,
        });
      }
      const loopMs = performance.now() - loopStarted;
      const nativeSamples = await evaluate('window.motionScrubSamples');
      assert.equal(nativeSamples.length, 64, 'each scrub must exercise the native evaluator');
      console.log(
        JSON.stringify({
          phase: 'motion-pose',
          kind: doc.kind,
          times,
          ackSamples,
          loopMs,
          nativeSamples,
        }),
      );
    };
    await verifyScrub(document, [200, 600]);
    const compositionDocument = structuredClone(document);
    compositionDocument.kind = 'composition-preview';
    compositionDocument.recordId = composition.id;
    const { stages: _stages, mounts: _mounts, ...data } = compositionDocument.data;
    compositionDocument.data = {
      ...data,
      schema: 'noveltea.composition-preview',
      compositionContext: { compositionId: composition.id, space: 'canvas-2d', inputs: {} },
    };
    await verifyScrub(compositionDocument, [200]);
    console.log('PASS: compiled Motion Track Stage and Composition pixel scrubs');
    win.destroy();
    return;
  }
  if (outlineMode) {
    const document = makeDocument('world-3d');
    const stage = document.data.stages[0];
    // A foreground plane covers only the right edge of the selected plane.
    // The selected plane's left edge is outside both meshes, while the right
    // edge lies inside the foreground mesh. Neither region contains handles.
    stage.nodes.push({
      id: 'occluder',
      transform: { position: [0.7, 0, -3] },
      mesh: { primitive: 'plane', size: [0.8, 2.4, 1] },
    });
    const full = await send({ type: 'apply-focused-editor-document', document });
    const defaultStyle = {
      gizmoSize: 80,
      gizmoThickness: 1.5,
      gizmoOpacity: 1,
      pickTolerance: 0.1,
      selectionStyle: 'both',
      outlineWidth: 2,
      editableColor: '#ff9d32',
      readOnlyColor: '#b38aff',
      occludedBounds: true,
    };
    const style = (overrides = {}, showHitRegions = false, canvasOverrides) =>
      send({
        type: 'set-stage-viewport-style',
        style: { ...defaultStyle, ...overrides },
        ...(canvasOverrides ? { canvasStyle: { ...defaultStyle, ...canvasOverrides } } : {}),
        showHitRegions,
      });
    // Isolate the silhouette classification from the independently tested
    // bounds and keep the legacy fixture's explicitly sampled handle radius.
    await style({ selectionStyle: 'silhouette', gizmoSize: 36 });
    const config = {
      configurationId: 'outline-pixels',
      routeId: 'outline-route',
      projectInstanceId: document.projectInstanceId,
      recordId: document.recordId,
      revision: full.revision,
      space: 'world-3d',
      nodePath: ['sprite'],
      selectionPath: ['sprite'],
      tool: 'move',
      axis: 'free',
      hostInput: true,
      showGrid: false,
    };
    const capture = async () => {
      const image = await win.webContents.capturePage();
      return { ...image.getSize(), bytes: image.toBitmap() };
    };
    const settle = () => new Promise((resolve) => setTimeout(resolve, 350));
    const verifyRingOpacity = async (background) => {
      await settle();
      const opaqueRing = await capture();
      await style({ selectionStyle: 'silhouette', gizmoOpacity: 0.25 });
      await settle();
      const translucentRing = await capture();
      // The outer ring lies entirely inside the white plane. Its nearest
      // surface should blend exactly once, regardless of tessellation order.
      const samples = [];
      let ringSamples = 0,
        incorrectBlend = 0;
      const dpr = opaqueRing.width / 960;
      for (let y = 0; y < opaqueRing.height; y++) {
        for (let x = 0; x < opaqueRing.width; x++) {
          const radius = Math.hypot(x / dpr - 480, y / dpr - 270);
          if (radius < 66 || radius > 70) continue;
          const i = (y * opaqueRing.width + x) * 4;
          if (Math.abs(opaqueRing.bytes[i] - background.bytes[i]) < 16) continue;
          ringSamples++;
          const expected = background.bytes[i] + 0.25 * (opaqueRing.bytes[i] - background.bytes[i]);
          if (Math.abs(translucentRing.bytes[i] - expected) > 5) {
            incorrectBlend++;
            if (samples.length < 12)
              samples.push([
                x,
                y,
                background.bytes[i],
                opaqueRing.bytes[i],
                translucentRing.bytes[i],
                expected,
              ]);
          }
        }
      }
      console.log(JSON.stringify({ phase: 'ring-opacity', ringSamples, incorrectBlend, samples }));
      assert.ok(
        ringSamples > 100 && incorrectBlend / ringSamples < 0.03,
        'translucent ring must blend only its visible surface',
      );
      await style({ selectionStyle: 'silhouette' });
    };
    const verifyStableGizmoAndCamera = async () => {
      // Rotate through the formerly animated angle range. A stationary
      // camera must now render the same gizmo immediately and after settling.
      const ortho = makeDocument('world-3d');
      ortho.data.stages[0].nodes[0].camera = {
        projection: 'orthographic-3d',
        verticalSize: 4,
        near: 1,
        far: 20,
      };
      ortho.revision = sha(JSON.stringify(ortho.data));
      const ack = await send({ type: 'apply-focused-editor-document', document: ortho });
      await style({ selectionStyle: 'silhouette', gizmoSize: 120, gizmoThickness: 2.5 });
      const stableConfig = {
        ...config,
        configurationId: 'stable-gizmo',
        revision: ack.revision,
        tool: 'select',
      };
      await send({ type: 'set-stage-viewport-edit', configuration: stableConfig });
      await send({ type: 'reset-stage-workspace-camera' });
      const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
      const orbit = async (degrees) => {
        const input = (kind, point, buttons) => ({
          version: 1,
          type: 'stage-viewport-input',
          kind,
          point,
          buttons,
          button: 2,
          pointerId: 81,
          configurationId: stableConfig.configurationId,
          routeId: stableConfig.routeId,
        });
        await evaluate('port.postMessage(' + JSON.stringify(input('down', [0.5, 0.5], 2)) + ')');
        await evaluate(
          'port.postMessage(' + JSON.stringify(input('move', [0.5 + degrees / 180, 0.5], 2)) + ')',
        );
        await evaluate(
          'port.postMessage(' + JSON.stringify(input('up', [0.5 + degrees / 180, 0.5], 0)) + ')',
        );
      };
      await settle();
      await orbit(15);
      await settle();
      const previous = await capture();
      await orbit(-7.5);
      // Wait for a compositor frame reflecting the second orbit, rather
      // than assuming a fixed 55 ms delay fences native rendering at 2x.
      let immediate = await capture();
      for (let i = 0; i < 50 && immediate.bytes.equals(previous.bytes); i++) {
        await delay(20);
        immediate = await capture();
      }
      assert.ok(!immediate.bytes.equals(previous.bytes), 'second camera orbit renders');
      await delay(350);
      const steady = await capture();
      assert.equal(
        immediate.bytes.compare(steady.bytes),
        0,
        'gizmo geometry does not animate after camera stops',
      );
      console.log(JSON.stringify({ phase: 'stable-gizmo', changed: 0 }));
      // Tab reclaim creates a new route. Retain camera-only workspace
      // state while revoking all old gesture/input authority.
      const reclaimed = {
        ...stableConfig,
        configurationId: 'stable-reclaimed',
        routeId: 'reclaimed-route',
      };
      await send({ type: 'set-preview-activity', active: false, visible: false });
      await send({ type: 'set-preview-activity', active: true, visible: true });
      await send({ type: 'set-stage-viewport-edit', configuration: reclaimed });
      await settle();
      assert.equal(
        (await capture()).bytes.compare(steady.bytes),
        0,
        'camera survives a new viewport route',
      );
      await send({ type: 'set-stage-viewport-edit', configuration: null });
      await settle();
      assert.notEqual(
        (await capture()).bytes.compare(steady.bytes),
        0,
        'Preview removes editor camera and overlay',
      );
      await send({
        type: 'set-stage-viewport-edit',
        configuration: {
          ...reclaimed,
          configurationId: 'stable-restored',
          routeId: 'restored-route',
        },
      });
      await settle();
      assert.equal(
        (await capture()).bytes.compare(steady.bytes),
        0,
        'camera survives viewport deconfiguration',
      );
      console.log(
        JSON.stringify({ phase: 'workspace-camera-retention', reclaimed: true, restored: true }),
      );
      await send({ type: 'reset-stage-workspace-camera' });
      await send({ type: 'set-stage-viewport-edit', configuration: null });
      await style({ selectionStyle: 'silhouette' });
    };
    if (process.argv.includes('--gizmo-stable-only')) {
      await verifyStableGizmoAndCamera();
      win.destroy();
      return;
    }
    if (process.argv.includes('--gizmo-opacity-only')) {
      const ortho = makeDocument('world-3d');
      ortho.data.stages[0].nodes[0].camera = {
        projection: 'orthographic-3d',
        verticalSize: 4,
        near: 1,
        far: 20,
      };
      ortho.revision = sha(JSON.stringify(ortho.data));
      const ack = await send({ type: 'apply-focused-editor-document', document: ortho });
      await settle();
      const base = await capture();
      await style({ selectionStyle: 'silhouette' });
      await send({
        type: 'set-stage-viewport-edit',
        configuration: {
          ...config,
          configurationId: 'opacity-only',
          revision: ack.revision,
          tool: 'select',
        },
      });
      await verifyRingOpacity(base);
      win.destroy();
      return;
    }
    await settle();
    const baseline = await capture();
    const region = (image, x0, x1, base = baseline, y0 = 0.35, y1 = 0.65) => {
      let changed = 0,
        strong = 0,
        dim = 0,
        violet = 0,
        dimViolet = 0;
      const colors = {};
      for (let y = Math.floor(image.height * y0); y < image.height * y1; y++) {
        for (let x = Math.floor(image.width * x0); x < image.width * x1; x++) {
          const i = (y * image.width + x) * 4;
          const [b, g, r] = image.bytes.subarray(i, i + 3);
          const [bb, bg, br] = base.bytes.subarray(i, i + 3);
          if (Math.max(Math.abs(b - bb), Math.abs(g - bg), Math.abs(r - br)) <= 12) continue;
          changed++;
          const key = `${br},${bg},${bb} -> ${r},${g},${b}`;
          colors[key] = (colors[key] ?? 0) + 1;
          if (r - b > 95 && g > b) strong++;
          if (r - b > 12 && r - b < 95 && g > b) dim++;
          if (b - g > 75 && r > g) violet++;
          if (b - g > 10 && b - g < 75 && r > g) dimViolet++;
        }
      }
      return { changed, strong, dim, violet, dimViolet, colors };
    };
    await send({ type: 'set-stage-viewport-edit', configuration: config });
    await settle();
    const selected = await capture();
    // Exercise both validation boundaries, including a call that deliberately
    // bypasses the widget's wire validation. Neither can mutate appearance.
    await send(
      {
        type: 'set-stage-viewport-style',
        style: { ...defaultStyle, gizmoSize: 201 },
        showHitRegions: false,
      },
      false,
    );
    const nativeInvalid =
      await evaluate(`document.querySelector('iframe').contentWindow.Module.ccall(
      'noveltea_viewport_edit_style', 'number', ['string', 'number'],
      [${JSON.stringify(JSON.stringify({ ...defaultStyle, editableColor: '#oops' }))}, 0])`);
    assert.equal(nativeInvalid, 0);
    await settle();
    assert.equal(
      region(await capture(), 0, 1, selected, 0, 1).changed,
      0,
      'rejected style does not change the admitted frame',
    );
    await style({ gizmoSize: 200, gizmoThickness: 0.25, outlineWidth: 10 });
    await settle();
    assert.ok(
      region(await capture(), 0, 1, selected, 0, 1).changed > 100,
      'expanded viewport style limits reach the native renderer',
    );
    await style(defaultStyle);
    await settle();
    const visible = region(selected, 0.365, 0.395);
    const hidden = region(selected, 0.605, 0.635);
    console.log(JSON.stringify({ phase: 'depth-feasibility', visible, hidden }));
    assert.ok(visible.strong > 80, 'visible silhouette must be solid orange');
    // The exterior-only silhouette must retain its logical width at any DPR.
    const logicalCoverage = visible.strong / (selected.width / 960) ** 2;
    assert.ok(
      logicalCoverage >= 250 && logicalCoverage <= 420,
      'outline logical width must be independent of DPR: ' + logicalCoverage,
    );
    assert.ok(hidden.dim > 30, 'occluded silhouette must retain dim orange coverage');
    assert.ok(hidden.strong < visible.strong / 4, 'occluded outline must not be solid');
    // Measure the actual colored stroke on both sides of the authored edge,
    // without counting the exterior dark contrast border as outline width.
    const dpr = selected.width / 960;
    const row = Math.floor(selected.height * 0.4);
    const rgbAt = (image, x) => {
      const i = (row * image.width + x) * 4;
      const [b, g, r] = image.bytes.subarray(i, i + 3);
      return [r, g, b];
    };
    const edge = Array.from(
      { length: Math.floor(selected.width * 0.045) },
      (_, i) => Math.floor(selected.width * 0.35) + i,
    ).find((x) => rgbAt(baseline, x).every((v) => v > 240));
    assert.ok(edge, 'authored left silhouette edge');
    for (const width of [2, 4, 10]) {
      await style({ selectionStyle: 'silhouette', outlineWidth: width, gizmoSize: 36 }, false, {
        outlineWidth: width === 2 ? 10 : 2,
        gizmoSize: 150,
      });
      await settle();
      const image = await capture();
      const counts = [0, 0];
      for (
        let x = edge - Math.ceil((width + 2) * dpr);
        x < edge + Math.ceil((width + 2) * dpr);
        x++
      ) {
        const [r, g, b] = rgbAt(image, x);
        if (r - b > 95 && g > b) counts[x < edge ? 0 : 1]++;
      }
      console.log(
        JSON.stringify({
          phase: 'world-exterior-outline-width',
          width,
          dpr,
          exterior: counts[0] / dpr,
          interior: counts[1] / dpr,
        }),
      );
      assert.ok(Math.abs(counts[0] / dpr - width) <= 1, 'exterior stroke width');
      assert.equal(counts[1], 0, 'no interior silhouette stroke');
    }
    await style(defaultStyle);
    await settle();
    // Apply appearance without changing the focused document or edit configuration.
    await style({ selectionStyle: 'bounds', gizmoSize: 36 });
    await settle();
    const boundsOnly = await capture();
    assert.ok(region(boundsOnly, 0.365, 0.395).changed > 30, 'bounds-only visible edge');
    await style({ selectionStyle: 'bounds', gizmoSize: 36, occludedBounds: false });
    await settle();
    const visibleBounds = await capture();
    assert.ok(
      region(visibleBounds, 0.605, 0.635, boundsOnly).changed > 15,
      'occluded bounds toggle',
    );
    await style({ selectionStyle: 'both', gizmoSize: 36 });
    await settle();
    const both = await capture();
    assert.ok(region(both, 0.365, 0.395).strong > 80, 'Both retains the strong silhouette');
    await style({ selectionStyle: 'both', gizmoSize: 36 }, true);
    await settle();
    assert.ok(
      region(await capture(), 0.45, 0.55, both, 0.4, 0.6).changed > 15,
      'native hit region diagnostic changes visible pixels',
    );
    await style({ selectionStyle: 'silhouette', gizmoSize: 36 });
    await settle();
    const hoverAt = async (configuration, point, epoch) => {
      await evaluate(
        'port.postMessage(' +
          JSON.stringify({
            version: 1,
            type: 'stage-viewport-input',
            kind: 'hover',
            configurationId: configuration.configurationId,
            routeId: configuration.routeId,
            point,
            hoverEpoch: epoch,
            shiftKey: false,
            ctrlKey: false,
            altKey: false,
            metaKey: false,
            spaceKey: false,
          }) +
          ')',
      );
      const reply = await wait(
        (m) =>
          m.type === 'stage-viewport-hover' &&
          m.hoverEpoch === epoch &&
          m.configurationId === configuration.configurationId,
        'outline hover',
      );
      await settle();
      return reply;
    };
    await hoverAt(config, [0.42, 0.4], 1);
    const combined = await capture();
    const combinedVisible = region(combined, 0.365, 0.395, selected);
    assert.ok(combinedVisible.changed > 80, 'selected hover must increase intensity');
    await send({
      type: 'set-stage-viewport-edit',
      configuration: {
        ...config,
        nodePath: [],
        selectionPath: [],
      },
    });
    await hoverAt(config, [0.42, 0.4], 2);
    const hoverOnly = region(await capture(), 0.365, 0.395);
    assert.ok(
      hoverOnly.changed > 80 && hoverOnly.dim > 80 && hoverOnly.strong === 0,
      'unselected hover must retain a subtle ownership silhouette',
    );
    await evaluate(
      'port.postMessage(' +
        JSON.stringify({
          version: 1,
          type: 'stage-viewport-input',
          kind: 'hover-clear',
          configurationId: config.configurationId,
          routeId: config.routeId,
        }) +
        ')',
    );
    await settle();
    assert.equal(region(await capture(), 0.365, 0.395).changed, 0);
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    await settle();
    const preview = await capture();
    assert.equal(region(preview, 0.365, 0.395).changed, 0);
    assert.equal(region(preview, 0.605, 0.635).changed, 0);

    // Put a different renderable directly under the X handle. Its outline
    // must not light up while the foreground gizmo owns the pointer.
    const overlap = makeDocument('world-3d');
    overlap.data.stages[0].nodes.push({
      id: 'under-handle',
      transform: { position: [0.2, 0, -3] },
      mesh: { primitive: 'plane', size: [0.6, 1.6, 1] },
    });
    overlap.revision = sha(JSON.stringify(overlap.data));
    const overlapAck = await send({ type: 'apply-focused-editor-document', document: overlap });
    const overlapConfig = {
      ...config,
      configurationId: 'gizmo-hover-precedence',
      revision: overlapAck.revision,
    };
    await send({ type: 'set-stage-viewport-edit', configuration: overlapConfig });
    await settle();
    const overlapSelected = await capture();
    assert.equal((await hoverAt(overlapConfig, [0.5 + 72 / 1920, 0.5], 1)).cursor, 'move');
    const overlapHovered = await capture();
    const handleRegion = region(overlapHovered, 0.52, 0.55, overlapSelected, 0.47, 0.53);
    assert.ok(handleRegion.changed > 5, 'hover must change the gizmo handle pixels');
    const underHandleEdge = (image, base) => region(image, 0.47, 0.59, base, 0.25, 0.3);
    assert.equal(
      underHandleEdge(overlapHovered, overlapSelected).changed,
      0,
      'gizmo hover must not highlight the renderable underneath it',
    );
    await send({
      type: 'set-stage-viewport-edit',
      configuration: { ...overlapConfig, nodePath: [], selectionPath: [] },
    });
    await settle();
    const overlapUnselected = await capture();
    await hoverAt(overlapConfig, [0.5 + 60 / 1920, 0.5], 2);
    assert.ok(
      underHandleEdge(await capture(), overlapUnselected).changed > 20,
      'the same ray must highlight the underlying renderable without a gizmo',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });

    const nested = structuredClone(document);
    const nestedStage = nested.data.stages[0];
    const nestedSprite = nestedStage.nodes.find((node) => node.id === 'sprite');
    nestedStage.nodes = nestedStage.nodes.filter((node) => node.id !== 'sprite');
    nestedStage.nodes.push({ id: 'instance', composition: { kind: 'composition', id: 'nested' } });
    nested.data.compositions = [{ id: 'nested', nodes: [nestedSprite] }];
    nested.revision = sha(JSON.stringify(nested.data));
    const nestedAck = await send({ type: 'apply-focused-editor-document', document: nested });
    await settle();
    const nestedBaseline = await capture();
    const nestedConfig = {
      ...config,
      configurationId: 'nested-outline',
      revision: nestedAck.revision,
      nodePath: [],
      selectionPath: ['instance', 'composition:', 'sprite'],
    };
    await send({ type: 'set-stage-viewport-edit', configuration: nestedConfig });
    await settle();
    const nestedSelected = await capture();
    const violetVisible = region(nestedSelected, 0.365, 0.395, nestedBaseline);
    const violetHidden = region(nestedSelected, 0.605, 0.635, nestedBaseline);
    console.log(JSON.stringify({ phase: 'read-only', violetVisible, violetHidden }));
    assert.ok(
      violetVisible.violet > 80 && violetHidden.dimViolet > 30 && violetHidden.violet === 0,
    );
    await hoverAt(nestedConfig, [0.42, 0.4], 3);
    const violetCombined = region(await capture(), 0.365, 0.395, nestedSelected);
    assert.ok(violetCombined.changed > 80 && violetCombined.violet > 80);
    // Select the read-only rear plane and hover a distinct, overlapping writable
    // foreground plane. The two occurrences must retain independent ownership.
    await hoverAt(nestedConfig, [0.61, 0.42], 4);
    const mixed = await capture();
    const mixedRear = region(mixed, 0.365, 0.395, nestedBaseline);
    const mixedFront = region(mixed, 0.667, 0.692, nestedBaseline);
    assert.ok(mixedRear.violet > 80, 'selected rear plane must remain violet');
    assert.ok(
      mixedFront.dim > 20 && mixedFront.violet === 0,
      'hovered foreground plane must be orange: ' + JSON.stringify(mixedFront),
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });

    // A second screen output has its own depth and covers only the right half
    // of the first output. Its opaque plane must cover the first output's mask.
    const stacked = structuredClone(document);
    const stackedStage = stacked.data.stages[0];
    stackedStage.nodes.push(
      {
        id: 'camera-two',
        transform: { position: [100, 0, 0] },
        camera: { projection: 'perspective-3d', fovDeg: 60, near: 1, far: 20 },
      },
      {
        id: 'second-plane',
        transform: { position: [100, 0, -3] },
        mesh: { primitive: 'plane', size: [8, 8, 1] },
      },
    );
    stackedStage.outputs.push({
      camera: { compositionInstances: [], terminal: ['camera-two'] },
      target: { kind: 'viewport', bounds: { x: 0.5, y: 0, width: 0.5, height: 1 } },
    });
    stacked.revision = sha(JSON.stringify(stacked.data));
    const stackAck = await send({ type: 'apply-focused-editor-document', document: stacked });
    await settle();
    const stackBaseline = await capture();
    await send({
      type: 'set-stage-viewport-edit',
      configuration: {
        ...config,
        configurationId: 'stacked-outline',
        revision: stackAck.revision,
      },
    });
    await settle();
    const stackPixels = await capture();
    assert.ok(region(stackPixels, 0.365, 0.395, stackBaseline).strong > 80);
    assert.equal(
      region(stackPixels, 0.605, 0.635, stackBaseline).changed,
      0,
      'later opaque World output must cover the earlier outline',
    );
    const stackConfig = {
      ...config,
      configurationId: 'stacked-outline',
      revision: stackAck.revision,
    };
    const handlePoint = [0.5 + 72 / 1920, 0.5];
    const earlierHandle = (image, base) => region(image, 0.52, 0.55, base, 0.47, 0.53);
    const rightEdge = (image, base) => region(image, 0.605, 0.635, base, 0.42, 0.58);
    assert.ok(earlierHandle(selected, baseline).changed > 5, 'unstacked X handle control');
    assert.equal(
      earlierHandle(stackPixels, stackBaseline).changed,
      0,
      'opaque stack clips X handle',
    );

    // Exercise the same host-input point used for the pixel witness, without
    // bypassing widget routing or inferring ownership from cursor alone.
    const clickAt = async (configuration, point) => {
      const start = await evaluate('window.messages.length');
      for (const kind of ['down', 'up']) {
        await evaluate(
          'port.postMessage(' +
            JSON.stringify({
              version: 1,
              type: 'stage-viewport-input',
              configurationId: configuration.configurationId,
              routeId: configuration.routeId,
              point,
              kind,
              pointerId: 27,
              button: 0,
              buttons: kind === 'down' ? 1 : 0,
              shiftKey: false,
            }) +
            ')',
        );
      }
      await settle();
      return evaluate('window.messages.slice(' + start + ')');
    };
    const assertLaterPick = async (configuration, point) => {
      const events = await clickAt(configuration, point);
      const began = events.find((m) => m.type === 'stage-viewport-drag' && m.phase === 'begin');
      assert.deepEqual(began?.nodePath, ['second-plane'], 'later World mesh owns the click');
      assert.ok(events.some((m) => m.type === 'stage-viewport-drag' && m.phase === 'cancel'));
    };
    assert.equal((await hoverAt(stackConfig, handlePoint, 5)).cursor, 'move');
    await assertLaterPick(stackConfig, handlePoint);
    await send({ type: 'set-stage-viewport-edit', configuration: null });

    const clearStack = structuredClone(stacked);
    clearStack.data.stages[0].nodes = clearStack.data.stages[0].nodes.filter(
      (node) => node.id !== 'second-plane',
    );
    clearStack.revision = sha(JSON.stringify(clearStack.data));
    const clearAck = await send({ type: 'apply-focused-editor-document', document: clearStack });
    await settle();
    const clearBase = await capture();
    const clearConfig = {
      ...config,
      configurationId: 'stacked-clear',
      revision: clearAck.revision,
    };
    await send({ type: 'set-stage-viewport-edit', configuration: clearConfig });
    await settle();
    const clearPixels = await capture();
    assert.equal(
      rightEdge(clearBase, baseline).changed,
      0,
      'later clear preserves authored pixels',
    );
    assert.ok(
      rightEdge(clearPixels, clearBase).dim > 15,
      'rear outline survives transparent clear',
    );
    assert.ok(
      earlierHandle(clearPixels, clearBase).changed > 5,
      'transparent later output preserves earlier handle',
    );
    assert.equal((await hoverAt(clearConfig, handlePoint, 6)).cursor, 'move');
    assert.ok(
      earlierHandle(await capture(), clearPixels).changed > 5,
      'visible earlier handle responds to hover',
    );
    const clearEvents = await clickAt(clearConfig, handlePoint);
    assert.equal(
      clearEvents.some((m) => m.type === 'stage-viewport-drag' && m.phase === 'begin'),
      true,
      'transparent later viewport admits the earlier gizmo',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });

    const alpha = makeDocument('world-3d');
    alpha.data.stages[0].nodes[1].mesh.texture = { kind: 'asset', id: 'cutout' };
    alpha.resources = [
      {
        resourceId: 'asset:cutout',
        sourceKind: 'authoring-asset',
        assetId: 'cutout',
        usageRoles: ['stage-preview'],
        fetchUrl: 'noveltea-asset://source/outline-cutout.png',
        logicalPath: 'project:/outline-cutout.png',
        contentHash: sha(cutout),
        byteSize: cutout.length,
        kind: 'image',
        sampling: 'nearest',
        retainAlphaCoverage: true,
      },
    ];
    alpha.resourceRevision = sha(JSON.stringify(alpha.resources));
    alpha.revision = sha(JSON.stringify(alpha.data));
    const alphaAck = await send({ type: 'apply-focused-editor-document', document: alpha });
    await settle();
    const alphaBaseline = await capture();
    await send({
      type: 'set-stage-viewport-edit',
      configuration: {
        ...config,
        configurationId: 'alpha-outline',
        revision: alphaAck.revision,
      },
    });
    await settle();
    const alphaPixels = await capture();
    // The texture's 50%-width transparent central hole introduces a real
    // silhouette edge at x ~= .439, away from the selected pivot and gizmo.
    assert.ok(
      region(alphaPixels, 0.43, 0.45, alphaBaseline, 0.41, 0.47).strong > 15,
      'the alpha cutout must produce an internal silhouette',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });

    const cutoutStack = structuredClone(stacked);
    cutoutStack.resources = alpha.resources;
    cutoutStack.resourceRevision = alpha.resourceRevision;
    const laterPlane = cutoutStack.data.stages[0].nodes.find((node) => node.id === 'second-plane');
    laterPlane.transform.position = [99, 0, -3];
    laterPlane.mesh.size = [2.2, 1.8, 1];
    laterPlane.mesh.texture = { kind: 'asset', id: 'cutout' };
    laterPlane.mesh.transparent = true;
    cutoutStack.revision = sha(JSON.stringify(cutoutStack.data));
    const cutoutStackAck = await send({
      type: 'apply-focused-editor-document',
      document: cutoutStack,
    });
    await settle();
    const cutoutStackBase = await capture();
    const cutoutStackConfig = {
      ...config,
      configurationId: 'stacked-cutout',
      revision: cutoutStackAck.revision,
    };
    await send({ type: 'set-stage-viewport-edit', configuration: cutoutStackConfig });
    await settle();
    const cutoutStackPixels = await capture();
    const hole = rightEdge(cutoutStackPixels, cutoutStackBase);
    const stripe = region(cutoutStackPixels, 0.605, 0.635, cutoutStackBase, 0.31, 0.35);
    assert.equal(
      rightEdge(cutoutStackBase, clearBase).changed,
      0,
      'cutout hole preserves the rear',
    );
    assert.ok(hole.dim > 15, 'rear outline survives a later alpha hole');
    assert.equal(stripe.changed, 0, 'opaque cutout stripe covers the earlier outline');
    assert.equal(
      earlierHandle(cutoutStackBase, clearBase).changed,
      0,
      'X handle lies in alpha hole',
    );
    assert.ok(
      earlierHandle(cutoutStackPixels, cutoutStackBase).changed > 5,
      'earlier gizmo remains visible through the alpha hole',
    );
    assert.equal((await hoverAt(cutoutStackConfig, handlePoint, 7)).cursor, 'move');
    const holeEvents = await clickAt(cutoutStackConfig, handlePoint);
    assert.deepEqual(
      holeEvents.find((m) => m.type === 'stage-viewport-drag' && m.phase === 'begin')?.nodePath,
      ['sprite'],
      'alpha hole admits the earlier gizmo',
    );
    console.log(JSON.stringify({ phase: 'stacked-cutout', hole, stripe }));
    await send({ type: 'set-stage-viewport-edit', configuration: null });

    const cutoutOccluder = structuredClone(document);
    cutoutOccluder.resources = alpha.resources;
    cutoutOccluder.resourceRevision = alpha.resourceRevision;
    const cutoutMesh = cutoutOccluder.data.stages[0].nodes.find((n) => n.id === 'occluder').mesh;
    cutoutMesh.size = [0.8, 1.8, 1];
    cutoutMesh.texture = { kind: 'asset', id: 'cutout' };
    cutoutMesh.transparent = true;
    cutoutOccluder.revision = sha(JSON.stringify(cutoutOccluder.data));
    const cutoutAck = await send({
      type: 'apply-focused-editor-document',
      document: cutoutOccluder,
    });
    await settle();
    const cutoutBase = await capture();
    await send({
      type: 'set-stage-viewport-edit',
      configuration: {
        ...config,
        configurationId: 'cutout-occluder',
        revision: cutoutAck.revision,
      },
    });
    await settle();
    const cutoutOutline = await capture();
    const throughHole = region(cutoutOutline, 0.605, 0.635, cutoutBase, 0.42, 0.58);
    const behindStripe = region(cutoutOutline, 0.605, 0.635, cutoutBase, 0.31, 0.35);
    console.log(JSON.stringify({ phase: 'cutout-occluder', throughHole, behindStripe }));
    assert.ok(throughHole.strong > 50, 'rear outline is visible through an alpha hole');
    assert.ok(
      behindStripe.dim > 15 && behindStripe.strong === 0,
      'opaque texels in blended foreground occlude the rear outline',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });

    const grid = makeDocument('world-3d');
    grid.data.stages[0].nodes[0].transform = { position: [0, 3, 0], rotationDeg: [-25, 0, 0] };
    grid.revision = sha(JSON.stringify(grid.data));
    const gridAck = await send({ type: 'apply-focused-editor-document', document: grid });
    await settle();
    const gridBaseline = await capture();
    const gridConfig = {
      ...config,
      configurationId: 'grid-outline',
      revision: gridAck.revision,
      nodePath: [],
      selectionPath: [],
    };
    await send({
      type: 'set-stage-viewport-edit',
      configuration: { ...gridConfig, showGrid: true },
    });
    await settle();
    assert.ok(
      region(await capture(), 0.1, 0.9, gridBaseline, 0.65, 0.95).changed > 500,
      'visible XZ grid with an elevated camera',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: gridConfig });
    await settle();
    assert.equal(
      region(await capture(), 0.1, 0.9, gridBaseline, 0.65, 0.95).changed,
      0,
      'grid disabled must restore authored pixels',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });

    // Orthographic height must not affect the grid, and a decade of zoom
    // must select new subdivisions rather than compressing the same cells.
    const gridSample = async (height, zoom) => {
      const doc = makeDocument('world-3d');
      doc.data.stages[0].nodes = [
        {
          id: 'camera',
          transform: { position: [5 * zoom, height, 5 * zoom], rotationDeg: [-90, 0, 0] },
          camera: { projection: 'orthographic-3d', verticalSize: 12 * zoom, near: 0.1, far: 120 },
        },
      ];
      doc.revision = sha(JSON.stringify(doc.data));
      const ack = await send({ type: 'apply-focused-editor-document', document: doc });
      await settle();
      const base = await capture();
      await send({
        type: 'set-stage-viewport-edit',
        configuration: {
          ...gridConfig,
          configurationId: 'grid-scale-' + height + '-' + zoom,
          revision: ack.revision,
          showGrid: true,
        },
      });
      await settle();
      const pixels = await capture();
      await send({ type: 'set-stage-viewport-edit', configuration: null });
      return { base, pixels };
    };
    const gridDifference = (a, b) => {
      let energy = 0;
      for (let i = 0; i < a.bytes.length; i += 4)
        for (let channel = 0; channel < 3; channel++)
          energy += Math.abs(a.bytes[i + channel] - b.bytes[i + channel]);
      return energy;
    };
    const nearGrid = await gridSample(5, 1);
    const farGrid = await gridSample(1500, 1);
    const wideGrid = await gridSample(5, 100);
    const nearEnergy = gridDifference(nearGrid.pixels, nearGrid.base);
    const farDifference = gridDifference(nearGrid.pixels, farGrid.pixels);
    const wideDifference = gridDifference(nearGrid.pixels, wideGrid.pixels);
    console.log(JSON.stringify({ phase: 'grid-scale', nearEnergy, farDifference, wideDifference }));
    assert.ok(
      nearEnergy > 10000 && farDifference < nearEnergy * 0.1 && wideDifference < nearEnergy * 0.1,
      'orthographic grid survives distant cameras and adapts across decades of zoom',
    );

    // Non-renderable nodes and billboards are witnessed in the same native
    // Stage overlay. Keep pixel regions away from the pivot and axis handles.
    const helpers = makeDocument('world-3d');
    helpers.data.stages[0].nodes = [
      helpers.data.stages[0].nodes[0],
      {
        id: 'camera-helper',
        transform: { position: [0, 0, -4] },
        camera: { projection: 'perspective-3d', fovDeg: 60, near: 0.1, far: 20 },
      },
      {
        id: 'ortho-helper',
        transform: { position: [0, 0, -4] },
        camera: { projection: 'orthographic-3d', verticalSize: 2, near: 0.1, far: 2 },
      },
      { id: 'empty', transform: { position: [0, 0, -4] } },
      {
        id: 'region',
        transform: { position: [0, 0, -4] },
        inputRegion: { shape: 'box', minimum: [-1, -1, -0.5], maximum: [1, 1, 0.5] },
      },
      {
        id: 'billboard',
        transform: { position: [0, 0, -4], rotationDeg: [0, 85, 0], billboard: 'full' },
        mesh: { primitive: 'plane', size: [2, 2, 1] },
      },
    ];
    helpers.revision = sha(JSON.stringify(helpers.data));
    const helperAck = await send({ type: 'apply-focused-editor-document', document: helpers });
    await settle();
    const helperBaseline = await capture();
    for (const [node, x0, x1, y0, y1, count] of [
      ['camera-helper', 0.43, 0.46, 0.4, 0.6, 8],
      ['ortho-helper', 0.3, 0.43, 0.3, 0.7, 20],
      ['empty', 0.49, 0.51, 0.46, 0.54, 8],
      ['region', 0.35, 0.42, 0.35, 0.65, 20],
      ['billboard', 0.365, 0.395, 0.35, 0.65, 80],
    ]) {
      await send({
        type: 'set-stage-viewport-edit',
        configuration: {
          ...config,
          configurationId: 'helper-' + node,
          revision: helperAck.revision,
          nodePath: [node],
          selectionPath: [node],
        },
      });
      await settle();
      const result = region(await capture(), x0, x1, helperBaseline, y0, y1);
      assert.ok(result.changed > count, node + ' helper coverage: ' + JSON.stringify(result));
    }
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    // A wide-FOV perspective camera and an off-axis pivot previously
    // stretched the colored arcs past the fixed view ring. The scene stays
    // perspective, but the gizmo must have the same screen-space radius.
    const perspectiveGizmo = makeDocument('world-3d');
    const perspectiveCamera = perspectiveGizmo.data.stages[0].nodes[0];
    perspectiveCamera.camera.fovDeg = 100;
    perspectiveGizmo.data.stages[0].nodes[1].transform.position = [1.2, 0.4, -4];
    perspectiveGizmo.data.stages[0].nodes[1].transform.rotationDeg = [0, 35, 20];
    perspectiveGizmo.revision = sha(JSON.stringify(perspectiveGizmo.data));
    const perspectiveAck = await send({
      type: 'apply-focused-editor-document',
      document: perspectiveGizmo,
    });
    await send({
      type: 'set-stage-viewport-edit',
      configuration: {
        ...config,
        configurationId: 'perspective-gizmo-proportions',
        revision: perspectiveAck.revision,
        tool: 'rotate',
        orientation: 'local',
      },
    });
    await send({ type: 'reset-stage-workspace-camera' });
    await style({ selectionStyle: 'silhouette', gizmoSize: 120, gizmoThickness: 2.5 });
    await settle();
    const perspectiveFrame = await capture();
    const perspectiveDpr = perspectiveFrame.width / 960;
    const focal = 270 / Math.tan((100 * Math.PI) / 360);
    const center = [480 + (focal * 1.2) / 4, 270 - (focal * 0.4) / 4];
    let maxArcRadius = 0,
      arcPixels = 0;
    for (
      let y = Math.floor((center[1] - 108) * perspectiveDpr);
      y <= Math.ceil((center[1] + 108) * perspectiveDpr);
      ++y
    ) {
      for (
        let x = Math.floor((center[0] - 108) * perspectiveDpr);
        x <= Math.ceil((center[0] + 108) * perspectiveDpr);
        ++x
      ) {
        const i = (y * perspectiveFrame.width + x) * 4;
        const [b, g, r] = perspectiveFrame.bytes.subarray(i, i + 3);
        // Saturated blue arc, excluding the neutral ring and orange outline.
        if (!(b > 130 && b > r + 50 && b > g + 35)) continue;
        maxArcRadius = Math.max(
          maxArcRadius,
          Math.hypot(x / perspectiveDpr - center[0], y / perspectiveDpr - center[1]),
        );
        arcPixels++;
      }
    }
    console.log(
      JSON.stringify({ phase: 'perspective-gizmo-proportions', arcPixels, maxArcRadius }),
    );
    assert.ok(
      arcPixels > 100 && maxArcRadius <= 96,
      'colored arc stays within fixed 102px roll radius under wide-FOV perspective',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    await style({ selectionStyle: 'silhouette', gizmoSize: 36 });
    // The indexed Move mesh must retain its screen-space handle size under
    // orthographic projection, rather than falling back to a 2D line.
    const ortho = makeDocument('world-3d');
    ortho.data.stages[0].nodes[0].camera = {
      projection: 'orthographic-3d',
      verticalSize: 4,
      near: 1,
      far: 20,
    };
    ortho.revision = sha(JSON.stringify(ortho.data));
    const orthoAck = await send({ type: 'apply-focused-editor-document', document: ortho });
    await settle();
    const orthoBase = await capture();
    const orthoConfig = { ...config, configurationId: 'ortho-gizmo', revision: orthoAck.revision };
    await send({ type: 'set-stage-viewport-edit', configuration: orthoConfig });
    await settle();
    const orthoEdit = await capture();
    const orthoHandle = earlierHandle(orthoEdit, orthoBase);
    assert.ok(orthoHandle.changed > 5, 'orthographic indexed X handle');
    assert.equal((await hoverAt(orthoConfig, handlePoint, 8)).cursor, 'move');
    assert.ok(
      earlierHandle(await capture(), orthoEdit).changed > 5,
      'orthographic hover highlight',
    );
    // The combined Transform tool must admit its outer view-roll ring. A
    // style update during capture must not change the admitted gizmo or
    // cancel the gesture, and must take effect after release.
    await style({ selectionStyle: 'silhouette' });
    const rollConfig = { ...orthoConfig, configurationId: 'transform-roll', tool: 'select' };
    await send({ type: 'set-stage-viewport-edit', configuration: rollConfig });
    await verifyRingOpacity(orthoBase);
    // Sample away from the projected axes, which now extend past the roll ring.
    const rollDiagonal = 68 / Math.sqrt(2);
    const startRoll = [0.5 + rollDiagonal / 960, 0.5 - rollDiagonal / 540];
    assert.equal((await hoverAt(rollConfig, startRoll, 9)).cursor, 'grab');
    const rollInput = async (kind, point, buttons) =>
      evaluate(
        'port.postMessage(' +
          JSON.stringify({
            version: 1,
            type: 'stage-viewport-input',
            kind,
            point,
            buttons,
            button: 0,
            pointerId: 72,
            configurationId: rollConfig.configurationId,
            routeId: rollConfig.routeId,
            shiftKey: false,
            ctrlKey: false,
            altKey: false,
            metaKey: false,
          }) +
          ')',
      );
    await rollInput('down', startRoll, 1);
    const rollBegin = await wait(
      (m) =>
        m.type === 'stage-viewport-drag' &&
        m.configurationId === rollConfig.configurationId &&
        m.phase === 'begin',
      'Transform view-roll begin',
    );
    await settle();
    const frozen = await capture();
    await style({ selectionStyle: 'silhouette', gizmoSize: 36, gizmoOpacity: 0.25 });
    await settle();
    assert.equal(
      region(await capture(), 0, 1, frozen, 0, 1).changed,
      0,
      'active roll retains admitted appearance',
    );
    const endRoll = [0.5 + rollDiagonal / 960, 0.5 + rollDiagonal / 540];
    await rollInput('move', endRoll, 1);
    await rollInput('up', endRoll, 0);
    const rollRelease = await wait(
      (m) =>
        m.type === 'stage-viewport-drag' && m.dragId === rollBegin.dragId && m.phase === 'release',
      'Transform view-roll release',
    );
    assert.ok(
      Math.abs(Math.abs(rollRelease.transform.rotationDeg[2]) - 90) < 0.1,
      'style update must preserve view-roll math',
    );
    await settle();
    const deferred = await capture();
    await style({ selectionStyle: 'silhouette' });
    await settle();
    assert.ok(
      region(await capture(), 0.43, 0.57, deferred, 0.3, 0.7).changed > 100,
      'deferred appearance becomes active after release',
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    await settle();
    assert.equal(region(await capture(), 0, 1, orthoBase, 0, 1).changed, 0);
    console.log(JSON.stringify({ phase: 'orthographic-gizmo', changed: orthoHandle.changed }));
    await verifyStableGizmoAndCamera();

    // Canvas bounds fixture has a 200-reference-pixel square, or 100
    // logical pixels. Sample away from the resize/pivot handles.
    const canvasOutlineDoc = makeDocument('canvas-2d');
    const canvasOutlineAck = await send({
      type: 'apply-focused-editor-document',
      document: canvasOutlineDoc,
    });
    await send({
      type: 'set-stage-viewport-edit',
      configuration: {
        ...config,
        space: 'canvas-2d',
        tool: 'rotate',
        configurationId: 'canvas-outline-width',
        revision: canvasOutlineAck.revision,
      },
    });
    for (const width of [2, 4, 10]) {
      await style({ outlineWidth: width === 2 ? 10 : 2, gizmoSize: 150 }, false, {
        outlineWidth: width,
        gizmoSize: 36,
      });
      await settle();
      const image = await capture();
      const dpr = image.width / 960;
      const row = Math.floor(image.height / 2 - 20 * dpr);
      const boundary = Math.round(430 * dpr);
      const counts = [0, 0];
      for (
        let x = boundary - Math.ceil((width + 2) * dpr);
        x < boundary + Math.ceil((width + 2) * dpr);
        ++x
      ) {
        const [b, g, r] = image.bytes.subarray(
          (row * image.width + x) * 4,
          (row * image.width + x) * 4 + 3,
        );
        if (r - b > 95 && g > b) counts[x < boundary ? 0 : 1]++;
      }
      console.log(
        JSON.stringify({
          phase: 'canvas-centered-outline-width',
          width,
          dpr,
          exterior: counts[0] / dpr,
          interior: counts[1] / dpr,
        }),
      );
      for (const count of counts)
        assert.ok(Math.abs(count / dpr - width / 2) <= 0.5, 'Canvas half stroke width');
      assert.equal((counts[0] + counts[1]) / dpr, width, 'Canvas total stroke width');
    }
    await send({
      type: 'set-stage-viewport-edit',
      configuration: {
        ...config,
        space: 'canvas-2d',
        tool: 'move',
        configurationId: 'canvas-resize-marker-contrast',
        revision: canvasOutlineAck.revision,
      },
    });
    // The lowest thickness/size and widest outline used to swallow the markers.
    await style({ outlineWidth: 2, gizmoSize: 150, gizmoThickness: 2.5 }, false, {
      outlineWidth: 10,
      gizmoSize: 36,
      gizmoThickness: 0.25,
    });
    await settle();
    const resizeImage = await capture();
    const markerDpr = resizeImage.width / 960;
    const pixel = (x, y) => {
      const i = (Math.floor(y * markerDpr) * resizeImage.width + Math.floor(x * markerDpr)) * 4;
      return resizeImage.bytes.subarray(i, i + 3);
    };
    const corners = [
      [430, 220],
      [480, 220],
      [530, 220],
      [530, 270],
      [530, 320],
      [480, 320],
      [430, 320],
      [430, 270],
    ];
    for (const [x, y] of corners) {
      assert.ok(
        pixel(x, y).every((c) => c >= 225),
        'resize handle has bright center at ' + [x, y],
      );
      assert.ok(
        pixel(x - 3.5, y).every((c) => c < 45),
        'resize handle has dark contrast border at ' + [x, y],
      );
    }
    console.log(
      JSON.stringify({
        phase: 'canvas-resize-marker-contrast',
        count: corners.length,
        dpr: markerDpr,
      }),
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    await style(defaultStyle);
    await settle();

    // Exercise an actual image under a nontrivial parallax zoom, with a
    // camera whose rotation is frozen for the pivot gesture.
    const canvas = makeDocument('canvas-2d');
    const canvasStage = canvas.data.stages[0];
    canvasStage.nodes[0].camera.parallaxReferenceDistance = 1000;
    canvasStage.nodes[0].camera.zoom = 1.2;
    canvasStage.nodes[0].transform = { rotationDeg: [0, 0, 20] };
    Object.assign(canvasStage.nodes[1], {
      visual: { kind: 'image', image: { kind: 'asset', id: 'cutout' } },
      zpos: 1000,
      zzoom: false,
    });
    canvasStage.nodes[1].transform.rotationDeg = [0, 0, 30];
    canvas.resources = alpha.resources;
    canvas.resourceRevision = alpha.resourceRevision;
    const withoutImage = structuredClone(canvas);
    delete withoutImage.data.stages[0].nodes[1].visual;
    withoutImage.revision = sha(JSON.stringify(withoutImage.data));
    await send({ type: 'apply-focused-editor-document', document: withoutImage });
    await settle();
    const emptyCanvas = await capture();
    canvas.revision = sha(JSON.stringify(canvas.data));
    const canvasAck = await send({ type: 'apply-focused-editor-document', document: canvas });
    await settle();
    const canvasBase = await capture();
    assert.ok(
      region(canvasBase, 0.45, 0.55, emptyCanvas, 0.41, 0.59).changed > 100,
      'Canvas parallax fixture must render its image',
    );
    const canvasConfig = {
      ...config,
      space: 'canvas-2d',
      configurationId: 'canvas-parallax',
      revision: canvasAck.revision,
    };
    await send({ type: 'set-stage-viewport-edit', configuration: canvasConfig });
    await settle();
    const canvasEdit = await capture();
    const bounds = region(canvasEdit, 0.45, 0.55, canvasBase, 0.41, 0.59);
    assert.ok(bounds.changed > 40, 'Canvas parallax bounds');
    await send({
      type: 'set-stage-viewport-edit',
      configuration: { ...canvasConfig, pivotEdit: true },
    });
    await settle();
    const pivot = region(await capture(), 0.48, 0.52, canvasEdit, 0.46, 0.54);
    assert.ok(pivot.changed > 5, 'Canvas parallax pivot crosshair');
    const dragInput = async (kind, point, buttons) =>
      evaluate(
        'port.postMessage(' +
          JSON.stringify({
            version: 1,
            type: 'stage-viewport-input',
            kind,
            point,
            buttons,
            button: 0,
            pointerId: 71,
            configurationId: canvasConfig.configurationId,
            routeId: canvasConfig.routeId,
            shiftKey: false,
            ctrlKey: false,
            altKey: false,
            metaKey: false,
          }) +
          ')',
      );
    await dragInput('down', [0.5, 0.5], 1);
    const pivotBegin = await wait(
      (m) =>
        m.type === 'stage-viewport-drag' &&
        m.configurationId === canvasConfig.configurationId &&
        m.phase === 'begin',
      'parallax pivot begin',
    );
    await dragInput('move', [0.54, 0.53], 1);
    await dragInput('up', [0.54, 0.53], 0);
    const pivotRelease = await wait(
      (m) =>
        m.type === 'stage-viewport-drag' && m.dragId === pivotBegin.dragId && m.phase === 'release',
      'parallax pivot release',
    );
    assert.deepEqual(Object.keys(pivotRelease.transform).sort(), ['pivot', 'position']);
    // The gesture emits a sparse pair; StageTransformDelta carries the full
    // authored transform, as constructed by directStageTransforms.
    const pivotAck = await send({
      type: 'apply-stage-transform-delta',
      delta: {
        projectInstanceId: canvas.projectInstanceId,
        recordId: canvas.recordId,
        baseRevision: canvasAck.revision,
        nextRevision: sha(canvasAck.revision + 'pivot'),
        retiredOverlayIds: [pivotRelease.dragId],
        transforms: [
          {
            nodeAddress: address,
            transform: { ...canvasStage.nodes[1].transform, ...pivotRelease.transform },
          },
        ],
      },
    });
    assert.equal(pivotAck.resourceStageGeneration, canvasAck.resourceStageGeneration);
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    await settle();
    const canvasAfter = await capture();
    const canvasDifference = region(canvasAfter, 0, 1, canvasBase, 0, 1);
    console.log(
      JSON.stringify({
        phase: 'canvas-parallax-pivot',
        bounds: bounds.changed,
        crosshair: pivot.changed,
        transform: pivotRelease.transform,
        difference: canvasDifference,
      }),
    );
    assert.equal(
      canvasDifference.changed,
      0,
      'compensated parallax image must remain stationary in Preview',
    );
    await verifyOverlayResize();
    console.log(
      'PASS: visible/occluded World3D outlines, hover precedence, read-only hue, stacked outputs, alpha cutouts, grid, helpers, billboard, orthographic gizmos, Canvas parallax pivot and Preview clearance',
    );
    win.destroy();
    return;
  }
  // Capture compositor output (not WebGL's non-preserved drawing buffer).
  // Both viewport profiles use orange; the classifier also accepts the
  // historic cyan witnesses. Fixture geometry is neutral. The rejected
  // document witness intentionally displays an HTML error banner; exclude
  // only its occupied rectangle, not any portion of the rendered gizmo.
  const selectionPixels = async () => {
    const banner = await evaluate(`(() => {
      const frame = document.querySelector('iframe');
      const status = frame.contentDocument.getElementById('status');
      if (!status || getComputedStyle(status).display === 'none') return null;
      const r = status.getBoundingClientRect(), f = frame.getBoundingClientRect();
      return [r.left + f.left, r.top + f.top, r.right + f.left, r.bottom + f.top];
    })()`);
    const image = await win.webContents.capturePage();
    const bitmap = image.toBitmap();
    const { width, height } = image.getSize();
    const scaleX = width / 960,
      scaleY = height / 540;
    let count = 0;
    for (let i = 0; i < bitmap.length; i += 4) {
      const x = (i / 4) % width,
        y = Math.floor(i / 4 / width);
      if (
        banner &&
        x >= banner[0] * scaleX &&
        x < banner[2] * scaleX &&
        y >= banner[1] * scaleY &&
        y < banner[3] * scaleY
      )
        continue;
      const b = bitmap[i],
        g = bitmap[i + 1],
        r = bitmap[i + 2];
      if (
        (b > 145 && g > 100 && r < g * 0.65 && b >= g) ||
        (r > 145 && g > 80 && r - b > 95 && g > b)
      )
        count++;
    }
    return count;
  };
  const gizmoPixels = async (highlight = false) => {
    const image = await win.webContents.capturePage();
    const bitmap = image.toBitmap();
    const { width, height } = image.getSize();
    let count = 0;
    for (let i = 0; i < bitmap.length; i += 4) {
      const b = bitmap[i],
        g = bitmap[i + 1],
        r = bitmap[i + 2];
      const x = (i / 4) % width;
      const y = Math.floor(i / 4 / width);
      const radius = 105 * (width / 960);
      if (Math.abs(x - width / 2) > radius || Math.abs(y - height / 2) > radius) continue;
      if (
        highlight
          ? r > 145 && g > 125 && b < g * 0.65 && r >= g
          : (r > 130 && g < r * 0.6 && b < r * 0.6) || (g > 130 && r < g * 0.6 && b < g * 0.6)
      )
        count++;
    }
    return count;
  };
  const waitForPixels = async (predicate, label, readPixels = selectionPixels) => {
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
    // A publication acknowledgement does not fence the Electron compositor.
    // Establish the authored baseline after it has actually rendered.
    await new Promise((resolve) => setTimeout(resolve, 350));
    const baselineCyan = await selectionPixels();
    console.log(JSON.stringify({ space, phase: 'authored-baseline', baselineCyan }));
    const baselineGizmo = world ? await gizmoPixels() : 0;
    const config = {
      configurationId: space,
      routeId: 'cert-route',
      projectInstanceId: document.projectInstanceId,
      recordId: document.recordId,
      revision,
      nodePath: ['sprite'],
      selectionPath: ['sprite'],
      space,
      tool: 'move',
      orientation: 'world',
      axis: 'free',
      showGrid: false,
    };
    await send({ type: 'set-stage-viewport-edit', configuration: { ...config, hostInput: true } });
    await waitForPixels((count) => count > baselineCyan + 40, space + ' timing overlay active');
    const timingHover = {
      version: 1,
      type: 'stage-viewport-input',
      kind: 'hover',
      configurationId: space,
      routeId: config.routeId,
      point: [0.5, 0.5],
      hoverEpoch: 1000,
      shiftKey: false,
      ctrlKey: false,
      altKey: false,
      metaKey: false,
      spaceKey: false,
    };
    for (let i = 0; i < 110; i++) {
      const sample = { ...timingHover, hoverEpoch: 1000 + i, point: [0.48 + (i % 5) * 0.01, 0.5] };
      await evaluate('port.postMessage(' + JSON.stringify(sample) + ')');
      await wait(
        (m) =>
          m.type === 'stage-viewport-hover' &&
          m.configurationId === space &&
          m.hoverEpoch === sample.hoverEpoch,
        space + ' timing hover ' + i,
      );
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
    config.revision = revision;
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
    if (world) {
      const visible = await waitForPixels(
        (count) => count > baselineGizmo + 15,
        'World indexed-mesh gizmo pixels',
        gizmoPixels,
      );
      const baselineHighlight = await gizmoPixels(true);
      const axisHover = { ...hover, hoverEpoch: 2, point: [0.5 + 140 / 1920, 0.5] };
      await evaluate('port.postMessage(' + JSON.stringify(axisHover) + ')');
      assert.equal(
        (
          await wait(
            (m) =>
              m.type === 'stage-viewport-hover' &&
              m.configurationId === space &&
              m.hoverEpoch === 2,
            'World axis hover',
          )
        ).cursor,
        'move',
      );
      const highlighted = await waitForPixels(
        (count) => count > baselineHighlight + 5,
        'World native handle highlight',
        () => gizmoPixels(true),
      );
      await evaluate(
        'port.postMessage(' +
          JSON.stringify({
            ...hover,
            kind: 'hover-clear',
          }) +
          ')',
      );
      await waitForPixels(
        (count) => count <= baselineHighlight + 3,
        'World highlight clears on leave',
        () => gizmoPixels(true),
      );
      console.log(
        JSON.stringify({ space, phase: 'gizmo-readback', baselineGizmo, visible, highlighted }),
      );
    }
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
    if (world)
      await waitForPixels(
        (count) => count <= baselineGizmo + 5,
        'Preview hides indexed-mesh gizmo',
        gizmoPixels,
      );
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
        module.ccall('noveltea_viewport_edit_update','string',['number','number','number'],[0.5+dx+(i%2?0:0.001),0.5+dy,0]);
      module.ccall('noveltea_viewport_edit_update','string',['number','number','number'],[0.5+dx,0.5+dy,0]);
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
    if (!world) {
      // Exercise the real native hover/resize/rotation routing (not a mock
      // of the WASM exports). Clear each disposable release before the next
      // independent witness so the authored bounds remain the same.
      const manipulatorDocument = makeDocument(space);
      manipulatorDocument.revision = sha(revision + 'manipulator');
      revision = (
        await send({
          type: 'apply-focused-editor-document',
          document: manipulatorDocument,
        })
      ).revision;
      const configureManipulator = () =>
        send({
          type: 'set-stage-viewport-edit',
          configuration: { ...config, revision, hostInput: true, space, tool: 'select' },
        });
      await configureManipulator();
      const rx = 100 / 1920,
        ry = 100 / 1080;
      const handles = [
        [-rx, -ry, 'nwse-resize'],
        [0, -ry, 'ns-resize'],
        [rx, -ry, 'nesw-resize'],
        [rx, 0, 'ew-resize'],
        [rx, ry, 'nwse-resize'],
        [0, ry, 'ns-resize'],
        [-rx, ry, 'nesw-resize'],
        [-rx, 0, 'ew-resize'],
      ];
      const postInput = (input) =>
        evaluate('port.postMessage(' + JSON.stringify({ ...hover, ...input }) + ')');
      let hoverEpoch = 100;
      for (const [dx, dy, cursor] of handles) {
        const epoch = ++hoverEpoch;
        await postInput({ point: [0.5 + dx, 0.5 + dy], hoverEpoch: epoch });
        const reply = await wait(
          (m) =>
            m.type === 'stage-viewport-hover' &&
            m.configurationId === space &&
            m.hoverEpoch === epoch,
          'Canvas resize handle ' + cursor,
        );
        assert.equal(reply.cursor, cursor);
      }
      const hostDrag = async (start, end, modifiers, previous, label) => {
        const input = { ...modifiers, pointerId: 77, button: 0 };
        await postInput({ ...input, kind: 'down', point: start, buttons: 1 });
        const began = await wait(
          (m) =>
            m.type === 'stage-viewport-drag' &&
            m.configurationId === space &&
            m.phase === 'begin' &&
            Number(m.dragId) > Number(previous),
          label + ' begin',
        );
        await postInput({ ...input, kind: 'move', point: end, buttons: 1 });
        await wait(
          (m) =>
            m.type === 'stage-viewport-drag' && m.dragId === began.dragId && m.phase === 'update',
          label + ' update',
        );
        await postInput({ ...input, kind: 'up', point: end, buttons: 0 });
        return wait(
          (m) =>
            m.type === 'stage-viewport-drag' && m.dragId === began.dragId && m.phase === 'release',
          label + ' release',
        );
      };
      const edge = await hostDrag(
        [0.5 + rx, 0.5],
        [0.5 + rx + 40 / 1920, 0.5],
        {},
        abandoned.dragId,
        'Canvas east edge',
      );
      assert.equal(edge.intent.kind, 'bounds');
      assert.ok(Math.abs(edge.intent.bounds.width - 240) < 0.01);
      assert.ok(Math.abs(edge.intent.bounds.height - 200) < 0.01);
      await send({ type: 'set-stage-viewport-edit', configuration: null });
      await configureManipulator();
      const corner = await hostDrag(
        [0.5 + rx, 0.5 + ry],
        [0.5 + rx + 40 / 1920, 0.5 + ry + 10 / 1080],
        { shiftKey: true, altKey: true },
        edge.dragId,
        'Canvas symmetric aspect lock',
      );
      assert.equal(corner.intent.kind, 'bounds');
      for (const [key, expected] of Object.entries({ x: -140, y: -140, width: 280, height: 280 }))
        assert.ok(Math.abs(corner.intent.bounds[key] - expected) < 0.01, key);
      await send({ type: 'set-stage-viewport-edit', configuration: null });
      await configureManipulator();
      // Exterior rotation zones sit 18 logical pixels outward from the corner.
      const dx = rx + 18 / Math.SQRT2 / width;
      const dy = ry + 18 / Math.SQRT2 / height;
      const rotation = await hostDrag(
        [0.5 + dx, 0.5 + dy],
        [0.5 - (dy * height) / width, 0.5 + (dx * width) / height],
        {},
        corner.dragId,
        'Canvas exterior rotation',
      );
      assert.deepEqual(Object.keys(rotation.transform), ['rotationDeg']);
      assert.ok(Math.abs(rotation.transform.rotationDeg[2] - 90) < 0.01);
      console.log(
        JSON.stringify({
          space,
          phase: 'canvas-manipulator',
          handles: handles.length,
          edge: edge.intent.bounds,
          symmetric: corner.intent.bounds,
          rotation: rotation.transform.rotationDeg,
        }),
      );
      await send({ type: 'set-stage-viewport-edit', configuration: null });
      const pivotDocument = makeDocument(space);
      pivotDocument.revision = sha(revision + 'pivot');
      const pivotBase = await send({
        type: 'apply-focused-editor-document',
        document: pivotDocument,
      });
      revision = pivotBase.revision;
      await send({
        type: 'set-stage-viewport-edit',
        configuration: { ...config, revision, pivotEdit: true },
      });
      const firstPivot = await dragAgain(x, y, 24, 12, rotation.dragId, 'pivot first');
      assert.deepEqual(Object.keys(firstPivot.transform).sort(), ['pivot', 'position']);
      const secondPivot = await dragAgain(x + 24, y + 12, 12, 6, firstPivot.dragId, 'pivot queued');
      assert.deepEqual(Object.keys(secondPivot.transform).sort(), ['pivot', 'position']);
      for (let axis = 0; axis < 3; axis++) {
        assert.ok(
          Math.abs(
            secondPivot.transform.position[axis] -
              basePosition[axis] -
              secondPivot.transform.pivot[axis],
          ) < 0.01,
        );
        assert.ok(
          Math.abs(secondPivot.transform.pivot[axis] - 1.5 * firstPivot.transform.pivot[axis]) <
            0.01,
        );
      }
      const firstAck = await send(delta(firstPivot.transform, [firstPivot.dragId]));
      revision = firstAck.revision;
      const secondAck = await send(delta(secondPivot.transform, [secondPivot.dragId]));
      assert.equal(secondAck.resourceStageGeneration, pivotBase.resourceStageGeneration);
      console.log(
        JSON.stringify({
          space,
          phase: 'paired-pivot-retirement',
          transform: secondPivot.transform,
        }),
      );
      await send({ type: 'set-stage-viewport-edit', configuration: null });
    }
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
    document.data.mounts = [{ slotId: 'panel', stageId: 'panel' }];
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
    document.data.mounts = [{ slotId: 'world', stageId: 'world' }];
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
    const base = await selectionPixels();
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
    // Re-entering Edit now intentionally restores the retained workspace
    // camera. These next witness points are defined in the authored view.
    await send({ type: 'reset-stage-workspace-camera' });
    await waitForPixels(
      (count) => Math.abs(count - authoredRed) < 50,
      'reference B reset restores authored camera',
      redPixels,
    );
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
    // Hover-only on the real, material-sampled LayoutSurface: no selected
    // Input Region helper or gizmo may account for the changed pixels.
    const monitorBase = await win.webContents.capturePage();
    const monitorConfig = {
      ...config,
      configurationId: 'reference-b-monitor',
      nodePath: [],
      selectionPath: [],
      showGrid: false,
    };
    await send({ type: 'set-stage-viewport-edit', configuration: monitorConfig });
    await evaluate(
      'port.postMessage(' +
        JSON.stringify({
          version: 1,
          type: 'stage-viewport-input',
          configurationId: monitorConfig.configurationId,
          routeId: monitorConfig.routeId,
          kind: 'hover',
          point: [0.68, 0.23],
          hoverEpoch: 10000,
          shiftKey: false,
          ctrlKey: false,
          altKey: false,
          metaKey: false,
          spaceKey: false,
        }) +
        ')',
    );
    await wait(
      (message) =>
        message.type === 'stage-viewport-hover' &&
        message.configurationId === monitorConfig.configurationId &&
        message.hoverEpoch === 10000,
      'reference B LayoutSurface hover',
    );
    const monitorPixels = async () => {
      const image = await win.webContents.capturePage();
      const { width, height } = image.getSize();
      const before = monitorBase.toBitmap(),
        after = image.toBitmap();
      let count = 0;
      for (let y = Math.floor(height * 0.14); y < height * 0.32; y++)
        for (let x = Math.floor(width * 0.6); x < width * 0.77; x++) {
          const i = (y * width + x) * 4;
          if (
            Math.abs(after[i + 2] - before[i + 2]) > 10 &&
            after[i + 2] > after[i] + 10 &&
            after[i + 1] > after[i]
          )
            count++;
        }
      return count;
    };
    const monitorHover = await waitForPixels(
      (count) => count > 30,
      'reference B LayoutSurface hover silhouette',
      monitorPixels,
    );
    await send({ type: 'set-stage-viewport-edit', configuration: null });
    await waitForPixels(
      (count) => count === 0,
      'reference B LayoutSurface Preview clearance',
      monitorPixels,
    );
    console.log(
      JSON.stringify({
        fixture: 'spatial-reference-b/world',
        baselineCyan: base,
        selectedCyan: selected,
        authoredRed,
        monitorHover,
      }),
    );
  }
  await certifyHostHover();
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
