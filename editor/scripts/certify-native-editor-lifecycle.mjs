/** Linux Xvfb smoke of the assembled Electron renderer -> preload -> trusted
 * main-process IPC -> real native Project worker path. Not a production gate.
 * Usage: node editor/scripts/certify-native-editor-lifecycle.mjs
 */
import { spawn } from 'node:child_process';
import { cp, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const editor = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const repository = path.resolve(editor, '..');
const addon =
  process.env.NOVELTEA_AUTHORING_NODE_ADDON ||
  path.join(repository, 'build/native-authoring-host/noveltea-authoring-node.node');
const port = 19000 + (process.pid % 1500);
const temp = await mkdtemp(path.join(os.tmpdir(), 'noveltea-native-editor-gui-'));
const project = path.join(temp, 'GUI Smoke Project');
const command = spawn(
  'xvfb-run',
  [
    '-a',
    path.join(editor, 'node_modules/electron/dist/electron'),
    path.join(editor, 'dist-electron/main/main.cjs'),
    '--no-sandbox',
    '--disable-gpu',
    `--remote-debugging-port=${port}`,
    '--certify-native-authoring-lifecycle',
  ],
  {
    cwd: editor,
    detached: true,
    env: {
      ...process.env,
      // Main deliberately overrides Electron's --user-data-dir with the
      // appData-derived NovelTea profile. XDG_CONFIG_HOME therefore supplies
      // the isolated profile on this Linux/Xvfb certification host.
      XDG_CONFIG_HOME: path.join(temp, 'config'),
      XDG_CACHE_HOME: path.join(temp, 'cache'),
      NOVELTEA_AUTHORING_NODE_ADDON: addon,
      ELECTRON_DISABLE_SECURITY_WARNINGS: '1',
    },
    stdio: ['ignore', 'ignore', 'pipe'],
  },
);
let stderr = '';
command.stderr.setEncoding('utf8');
command.stderr.on('data', (value) => {
  stderr = (stderr + value).slice(-5000);
});
const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
let socket;
try {
  let target;
  for (let attempt = 0; attempt < 50; attempt++) {
    if (command.exitCode !== null) throw new Error(`Electron exited: ${stderr}`);
    try {
      const pages = await fetch(`http://127.0.0.1:${port}/json/list`).then((response) =>
        response.json(),
      );
      target = pages.find((page) => page.url === 'noveltea-editor://app/index.html');
      if (target) break;
    } catch {
      /* The debugger has not started yet. */
    }
    await pause(200);
  }
  if (!target) throw new Error(`Electron editor renderer did not load: ${stderr}`);
  socket = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => {
    socket.addEventListener('open', resolve, { once: true });
    socket.addEventListener('error', reject, { once: true });
  });
  const pending = new Map();
  let nextId = 1;
  socket.addEventListener('message', (message) => {
    const reply = JSON.parse(message.data);
    if (reply.method === 'Runtime.exceptionThrown') {
      console.error('Renderer exception:', JSON.stringify(reply.params.exceptionDetails));
    }
    if (reply.method === 'Runtime.consoleAPICalled' && reply.params.type === 'error') {
      console.error('Renderer console error:', JSON.stringify(reply.params.args));
    }
    if (!pending.has(reply.id)) return;
    const resolve = pending.get(reply.id);
    pending.delete(reply.id);
    resolve(reply);
  });
  const send = (method, params) =>
    new Promise((resolve) => {
      const id = nextId++;
      pending.set(id, resolve);
      socket.send(JSON.stringify({ id, method, params }));
    });
  const evaluate = async (code) => {
    const response = await send('Runtime.evaluate', {
      expression: code,
      awaitPromise: true,
      returnByValue: true,
    });
    if (response.error || response.result?.exceptionDetails)
      throw new Error(`Renderer evaluation failed: ${JSON.stringify(response)}`);
    return response.result.result.value;
  };
  await send('Runtime.enable', {});
  let ready = false;
  let lastProbe;
  for (let attempt = 0; attempt < 40; attempt++) {
    try {
      lastProbe = await evaluate(`({
      page: document.readyState,
      rendered: Boolean(document.body?.innerText?.length),
      preload: typeof window.noveltea,
      create: typeof window.noveltea?.createProject,
      open: typeof window.noveltea?.openProject,
      validate: typeof window.noveltea?.nativeProjectValidate,
    })`);
    } catch (error) {
      // DevTools may publish the page target before the first renderer world
      // exists. Retrying a read-only readiness probe is safe; never repeat
      // a submitted IPC mutation after an ambiguous transport failure.
      if (!String(error).includes('Cannot find default execution context')) throw error;
      await pause(200);
      continue;
    }
    ready =
      lastProbe.rendered &&
      lastProbe.create === 'function' &&
      lastProbe.open === 'function' &&
      lastProbe.validate === 'function';
    if (ready) break;
    await pause(200);
  }
  if (!ready)
    throw new Error(`Editor preload/renderer not ready: ${JSON.stringify(lastProbe)}; ${stderr}`);
  const result = await evaluate(`(async () => {
    const rendered = document.body?.innerText?.length > 0;
    const api = window.noveltea;
    if (!rendered || !api?.createProject || !api?.openProject || !api?.nativeProjectValidate)
      throw new Error('Renderer or preload API is missing.');
    const created = await api.createProject({
      projectName: 'GUI Smoke Project',
      projectDirectory: ${JSON.stringify(project)},
    });
    if (!created.success) throw new Error('GUI Create failed: ' + created.error);
    const opened = await api.openProject(created.projectPath);
    if (!opened.success || !opened.projectSessionId || opened.nativeWorkingRevision === undefined)
      throw new Error('GUI Open failed: ' + opened.error);
    const validation = await api.nativeProjectValidate(
      opened.projectSessionId,
      opened.nativeWorkingRevision,
    );
    const fullValidation = await api.nativeProjectValidate(
      opened.projectSessionId,
      opened.nativeWorkingRevision,
      true,
    );
    const sources = await api.listProjectSourceFiles({ projectSessionId: opened.projectSessionId });
    return {
      projectSessionId: opened.projectSessionId,
      workingRevision: opened.nativeWorkingRevision,
      rendered,
      nativeSession: Boolean(opened.nativeWorkingRevision !== undefined),
      validated: Boolean(validation),
      fullValidated: Boolean(fullValidation),
      sourceInventory: Array.isArray(sources.files),
    };
  })()`);
  if (
    !result.rendered ||
    !result.nativeSession ||
    !result.validated ||
    !result.fullValidated ||
    !result.sourceInventory
  )
    throw new Error(`Incomplete Electron candidate smoke: ${JSON.stringify(result)}`);
  // Exercise the actual Electron working-source watcher and native admission
  // with an external tool that only writes Project-local files (no editor IPC).
  const staged = await evaluate(`(async () => {
    const api = window.noveltea;
    window.__novelteaWorkingObserved = 0;
    window.__novelteaWorkingUnsubscribe = api.onProjectWorkspaceChanged((event) => {
      if (event.projectSessionId === ${JSON.stringify(result.projectSessionId)} &&
          event.workingSourceChanged) window.__novelteaWorkingObserved++;
    });
    const watcher = await api.startProjectWorkspaceWatcher(${JSON.stringify(result.projectSessionId)});
    if (!watcher.success) throw new Error('Host working-file watcher rejected: ' + watcher.error);
    const result = await api.nativeProjectPatch(
      ${JSON.stringify(result.projectSessionId)},
      ${result.workingRevision},
      [{ op: 'replace', path: '/project/name', value: 'Uncommitted Host Editor' }],
    );
    if (!result.accepted) throw new Error('Host native patch rejected: ' + result.error);
    await api.nativeProjectFlushWorkingSources(${JSON.stringify(result.projectSessionId)});
    return { revision: result.workingRevision };
  })()`);
  const savedProjectPath = path.join(project, 'project.yaml');
  const workingProjectPath = path.join(project, '.noveltea/editor/working/files/project.yaml');
  const savedBefore = await readFile(savedProjectPath, 'utf8');
  const priorWorking = await readFile(workingProjectPath, 'utf8');
  if (!priorWorking.includes('Uncommitted Host Editor'))
    throw new Error('Electron host did not publish unsaved working Project bytes.');
  await pause(350); // Let chokidar register before external replacement.
  await writeFile(
    workingProjectPath,
    priorWorking.replace('Uncommitted Host Editor', 'Agent Host Repair'),
  );
  let observed = false;
  for (let attempt = 0; attempt < 35; attempt++) {
    observed = await evaluate('window.__novelteaWorkingObserved > 0');
    if (observed) break;
    await pause(200);
  }
  if (!observed) throw new Error('Electron host missed the external working-source change.');
  const admittedWorking = await evaluate(`(async () => {
    const api = window.noveltea;
    const admitted = await api.nativeProjectImportWorkingSources(
      ${JSON.stringify(result.projectSessionId)}, ${staged.revision});
    if (!admitted.result.accepted || admitted.warnings.length ||
        admitted.result.snapshot.source?.project?.name !== 'Agent Host Repair')
      throw new Error('Host agent-file import failed: ' + JSON.stringify(admitted));
    await api.stopProjectWorkspaceWatcher(${JSON.stringify(result.projectSessionId)});
    window.__novelteaWorkingUnsubscribe?.();
    await api.closeActiveProject();
    return { imported: true, workingRevision: admitted.result.snapshot.workingRevision };
  })()`);
  if (!admittedWorking.imported || (await readFile(savedProjectPath, 'utf8')) !== savedBefore)
    throw new Error('Host working-file import incorrectly saved Project YAML.');
  result.liveWorkingFileObserved = observed;
  result.liveWorkingFileImported = admittedWorking.imported;
  result.liveWorkingFileUnsaved = true;
  // Exercise the React workspace's *own* New Project command as well as the
  // preload boundary above: this must admit the native Project into the
  // renderer's inspector, Explorer and command state, not just into main.
  await evaluate(`(() => {
    const button = Array.from(document.querySelectorAll('button'))
      .find((candidate) => candidate.textContent.trim() === 'New Project');
    if (!button) throw new Error('New Project button is missing.');
    button.click();
    return true;
  })()`);
  let formReady = false;
  for (let attempt = 0; attempt < 30; attempt++) {
    formReady = await evaluate(`Boolean(document.getElementById('new-project-name') &&
      document.getElementById('new-project-directory'))`);
    if (formReady) break;
    await pause(100);
  }
  if (!formReady) {
    const view = await evaluate(`({
      text: document.body?.innerText?.slice(0, 1200),
      buttons: Array.from(document.querySelectorAll('button')).slice(0, 20)
        .map((node) => node.textContent),
    })`);
    throw new Error(`The renderer did not open the New Project form: ${JSON.stringify(view)}`);
  }
  const guiProject = path.join(temp, 'GUI Routed Project');
  await evaluate(`(() => {
    for (const [id, value] of [
      ['new-project-name', 'GUI Routed Project'],
      ['new-project-directory', ${JSON.stringify(guiProject)}],
    ]) {
      const input = document.getElementById(id);
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set.call(input, value);
      input.dispatchEvent(new Event('input', { bubbles: true }));
    }
    return true;
  })()`);
  await pause(150);
  const enabled = await evaluate(`(() => {
    const form = document.getElementById('new-project-name').closest('form');
    return !form.querySelector('button[type="submit"]').disabled;
  })()`);
  if (!enabled) throw new Error('The real New Project form did not accept valid input.');
  await evaluate(
    `document.getElementById('new-project-name').closest('form').requestSubmit(); true`,
  );
  let uiRouted = false;
  for (let attempt = 0; attempt < 60; attempt++) {
    uiRouted = await evaluate(`(() => {
      const text = document.body?.innerText || '';
      return text.includes('GUI Routed Project') && !document.getElementById('new-project-name');
    })()`);
    if (uiRouted) break;
    await pause(200);
  }
  if (!uiRouted) throw new Error('The renderer did not present its newly opened native Project.');
  const uiText = await evaluate(`document.body.innerText.slice(0, 700)`);
  if (uiText.includes('Unable to open Project'))
    throw new Error(`The GUI smoke displayed an unexpected Project Open failure: ${uiText}`);
  // Optional integration witness on the actual Feature Lab editing surface.
  // Do not equate addon acknowledgment duration with renderer paint readiness.
  if (process.env.NOVELTEA_EDITOR_RESPONSIVENESS_WITNESS === '1') {
    const fixture = path.join(temp, 'feature-lab');
    await cp(path.join(repository, 'tests/projects/feature-lab'), fixture, {
      recursive: true,
      filter: (file) => !file.split(path.sep).includes('.noveltea'),
    });
    const waitFor = async (expression, description) => {
      for (let attempt = 0; attempt < 300; attempt++) {
        if (await evaluate(expression)) return;
        await pause(100);
      }
      throw new Error(
        `Responsiveness witness timed out: ${description}; ${JSON.stringify(await evaluate(`({text:document.body.innerText.slice(0,1600),validation:window.__certificationValidation?.validationStatus,title:document.querySelector('#project-title')?.value})`))}`,
      );
    };
    await evaluate(`(() => {
      window.__certificationValidation = null;
      window.__certificationUnsubscribe = window.noveltea.onNativeProjectValidation(result => {
        window.__certificationValidation = result;
      });
      window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', {
        detail: {command:'open-project',projectPath:${JSON.stringify(fixture)}}
      }));
      return true;
    })()`);
    await waitFor(
      "document.body.innerText.includes('FEATURE LAB') && document.body.innerText.includes('Project loaded')",
      'Feature Lab UI admission',
    );
    // The admission progress event precedes React's workspace installation.
    // Opening a settings tab is idempotent; retry only that UI command until
    // the admitted workspace has mounted its input, never a native mutation.
    for (let attempt = 0; attempt < 20; attempt++) {
      if (await evaluate("document.querySelector('#project-title')?.value === 'Feature Lab'"))
        break;
      await evaluate(
        `window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', {detail:'project-settings'})); true`,
      );
      await pause(250);
    }
    await waitFor(
      "document.querySelector('#project-title')?.value === 'Feature Lab'",
      'real Project Settings field',
    );
    await evaluate(
      `window.__certificationValidation = null; window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', {detail:'validate'})); true`,
    );
    const awaitValidation = async (priorRevision = -1) => {
      for (let attempt = 0; attempt < 5; attempt++) {
        await waitFor(
          `window.__certificationValidation?.workingRevision > ${priorRevision}`,
          'native validation progress for the admitted revision',
        );
        const complete = await evaluate(`(async () => {
        const {projectSessionId,workingRevision} = window.__certificationValidation;
        try {
        const response = await window.noveltea.nativeProjectValidate(projectSessionId,workingRevision,true);
        if (response.validationStatus === 'complete' && response.compiledEligible)
          window.__certificationValidation = response;
        return {status: response.validationStatus,eligible:response.compiledEligible,revision:response.workingRevision};
        } catch (error) {
          if (!String(error).includes('Stale native validation working revision')) throw error;
          return {status:'stale',revision:workingRevision};
        }
      })()`);
        if (complete.status === 'complete' && complete.eligible) return complete.revision;
        if (complete.status !== 'stale' && complete.status !== 'superseded')
          throw new Error(`Feature Lab validation failed: ${JSON.stringify(complete)}`);
        priorRevision = Math.max(priorRevision, complete.revision);
        await pause(250);
        await evaluate(
          `window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', {detail:'validate'})); true`,
        );
      }
      throw new Error('Feature Lab validation repeatedly superseded by newer revisions');
    };
    let validatedRevision = await awaitValidation();
    const summary = (samples) => {
      const sorted = [...samples].sort((a, b) => a - b);
      const percentile = (p) => sorted[Math.max(0, Math.ceil(p * sorted.length) - 1)] ?? null;
      return {
        count: sorted.length,
        p50: percentile(0.5),
        p95: percentile(0.95),
        max: sorted.at(-1) ?? null,
      };
    };
    const sample = async (underLoad) => {
      // Save/Validate can select the Problems panel instead of the settings
      // tab. Re-select the real editing surface before the next sample.
      for (let attempt = 0; attempt < 20; attempt++) {
        if (await evaluate("Boolean(document.querySelector('#project-title'))")) break;
        await evaluate(
          `window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', {detail:'project-settings'})); true`,
        );
        await pause(250);
      }
      await waitFor(
        "Boolean(document.querySelector('#project-title'))",
        'Project Settings field for input sample',
      );
      const before = await evaluate(`(() => {
        const input = document.querySelector('#project-title');
        performance.clearMeasures('noveltea.project-edit.input-to-paint-ready');
        performance.clearMeasures('noveltea.project-edit.flush-to-native-ack');
        input.focus();
        input.setSelectionRange(input.value.length,input.value.length);
        window.__certificationOverlap = 0;
        window.__certificationInput = () => {
          if (window.__certificationPreparing) window.__certificationOverlap++;
        };
        input.addEventListener('input', window.__certificationInput);
        if (${underLoad}) {
          const {projectSessionId,workingRevision} = window.__certificationValidation;
          window.__certificationPreparing = true;
          window.__certificationPreparation = window.noveltea.nativeProjectPrepareRuntime(
            projectSessionId,workingRevision,'essl-300',null
          ).then(async reply => {
            if (reply.status === 'prepared') await window.noveltea.nativeProjectReleaseRuntime(projectSessionId,reply.artifactHandle);
            return reply.status;
          }).catch(error => 'rejected: '+String(error)).finally(() => {
            window.__certificationPreparing = false;
          });
        }
        return input.value;
      })()`);
      const text = underLoad ? ' load832abcdefghij' : ' idle832abcdefghij';
      for (const character of text) {
        const response = await send('Input.insertText', { text: character });
        if (response.error) throw new Error(JSON.stringify(response.error));
        await pause(30);
      }
      const expected = before + text;
      await waitFor(
        `document.querySelector('#project-title')?.value === ${JSON.stringify(expected)} && performance.getEntriesByName('noveltea.project-edit.flush-to-native-ack').some(entry => entry.detail?.path === '/project/name' && entry.detail?.ok !== false)`,
        'exact typed value and native acknowledgment',
      );
      const sample = await evaluate(`(async () => {
        await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
        const input = document.querySelector('#project-title');
        input.removeEventListener('input',window.__certificationInput);
        const measures = phase => performance.getEntriesByName('noveltea.project-edit.'+phase)
          .filter(entry => entry.detail?.path === '/project/name').map(entry => entry.duration);
        return {
          input:measures('input-to-paint-ready'), acknowledgment:measures('flush-to-native-ack'),
          overlap:window.__certificationOverlap, exact:input.value === ${JSON.stringify(expected)},
          preparation:${underLoad} ? await window.__certificationPreparation : null,
        };
      })()`);
      if (
        !sample.exact ||
        sample.input.length !== text.length ||
        !sample.acknowledgment.length ||
        (underLoad && !sample.overlap)
      )
        throw new Error(`Incomplete real-input witness: ${JSON.stringify(sample)}`);
      // Flush the final coalesced edit through normal UI Save All before the
      // next operation; the source readback is independent of DOM presentation.
      await evaluate(
        `window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', {detail:'save-all'})); true`,
      );
      let persisted = false;
      for (let attempt = 0; attempt < 300; attempt++) {
        persisted = (await readFile(path.join(fixture, 'project.yaml'), 'utf8')).includes(expected);
        if (persisted) break;
        await pause(100);
      }
      if (!persisted) throw new Error('Native Save All did not persist exact typed value.');
      await evaluate(
        `window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', {detail:'validate'})); true`,
      );
      validatedRevision = await awaitValidation(validatedRevision);
      return {
        ...sample,
        input: summary(sample.input),
        acknowledgment: summary(sample.acknowledgment),
        persisted,
      };
    };
    const idle = await sample(false);
    const concurrent = await sample(true);
    await evaluate('window.__certificationUnsubscribe(); true');
    result.responsiveness = {
      measurement: 'next-frame-after-React-commit-proxy',
      display: 'Xvfb software',
      idle,
      concurrent,
    };
  }
  process.stdout.write(
    `Native editor Electron/Xvfb smoke passed: ${JSON.stringify({
      ...result,
      rendererProjectOpen: uiRouted,
      view: uiText,
    })}\n`,
  );
} finally {
  socket?.close();
  if (command.pid) {
    try {
      process.kill(-command.pid, 'SIGTERM');
    } catch {
      /* Already exited. */
    }
  }
  await rm(temp, { recursive: true, force: true });
}
