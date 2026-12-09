import { clipboard, type BrowserWindow } from 'electron';
import assert from 'node:assert/strict';
import { readFile, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { parse as parseYaml, stringify as stringifyYaml } from 'yaml';

/** Only entered with the explicit packaged benchmark flag and an isolated fixture. */
export const FIELD_BENCHMARK_FLAG = '--noveltea-field-benchmark';
export const FIELD_BENCHMARK_PREFIX = 'NOVELTEA_FIELD_BENCHMARK_RESULT=';

interface BenchmarkControls {
  setAcknowledgmentDelay: (milliseconds: number) => void;
  patchCalls: () => number;
  graphCalls: () => number;
  rejectNextPatch: () => void;
}

interface SampleSummary {
  count: number;
  medianMs: number | null;
  p95Ms: number | null;
  maxMs: number | null;
}

interface RunResult {
  surface: string;
  field: string;
  delayMs: number;
  baseline: boolean;
  inputMode: 'typing' | 'selection-replacement' | 'paste' | 'numeric-selection-replacement';
  idleFrame: SampleSummary;
  input: SampleSummary;
  acknowledgment: SampleSummary;
  patchCalls: number;
  exactPresentation: boolean;
}

export interface FieldBenchmarkResult {
  success: boolean;
  diagnosticOnly: boolean;
  fixture: 'feature-lab-copy';
  host: string;
  environment: {
    node: string;
    electron: string;
    chromium: string;
    cpu: string;
    display: 'xvfb-software' | 'ci-headless' | 'desktop-automated';
  };
  measurement: 'next-frame-after-React-commit-proxy';
  cases: RunResult[];
  savedReadback: boolean;
  stage?: {
    phases: Record<string, SampleSummary>;
    patchCalls: number;
    graphCalls: number;
    pixelChange: boolean;
    slowQueueReadoutChanged: boolean;
    cancellationPreserved: boolean;
    undoRedoPreserved: boolean;
    certification?: {
      differentNodeQueue: boolean;
      rejectionRestored: boolean;
      externalEditCanceled: boolean;
      cameraPixelsPreserved: boolean;
      cameraPixelEvidence: {
        pixels: number;
        changed: number;
        whitePixels: number;
        whiteMaskChanged: number;
      };
      closeReopenPreserved: boolean;
      crashRecoveryPrepared: boolean;
    };
  };
  recoveredAfterCrash?: boolean;
  error?: string;
}

const sleep = (ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms));

async function evaluate<T>(window: BrowserWindow, expression: string): Promise<T> {
  return (await window.webContents.executeJavaScript(expression, true)) as T;
}

async function waitUntil(
  window: BrowserWindow,
  expression: string,
  description: string,
  timeoutMs = 45_000,
): Promise<void> {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    if (await evaluate<boolean>(window, expression)) return;
    await sleep(200);
  }
  throw new Error(`Timed out waiting for ${description}`);
}

// The Explorer mounts only its viewport range. Navigate the real scroll
// surface, rather than assuming that every expanded record has a DOM node.
async function revealExplorerRow(window: BrowserWindow, selector: string): Promise<boolean> {
  return evaluate<boolean>(
    window,
    `(async () => {
      const viewport = document.querySelector('[data-explorer-scroll-viewport]');
      if (!viewport) return false;
      const find = () => document.querySelector(${JSON.stringify(selector)});
      const frame = () => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
      if (!find()) {
        viewport.scrollTop = 0;
        await frame();
        while (!find() && viewport.scrollTop < viewport.scrollHeight - viewport.clientHeight) {
          const previous = viewport.scrollTop;
          viewport.scrollTop += Math.max(28, viewport.clientHeight - 28);
          await frame();
          if (viewport.scrollTop === previous) break;
        }
      }
      const row = find();
      if (!row) return false;
      row.scrollIntoView({block:'nearest'});
      await frame();
      return Boolean(find());
    })()`,
  );
}

function summarize(milliseconds: number[]): SampleSummary {
  const sorted = milliseconds.toSorted((a, b) => a - b);
  const round = (value: number | undefined) =>
    value === undefined ? null : Math.round(value * 100) / 100;
  return {
    count: sorted.length,
    medianMs: round(sorted[Math.floor(sorted.length / 2)]),
    p95Ms: round(sorted[Math.ceil(sorted.length * 0.95) - 1]),
    maxMs: round(sorted.at(-1)),
  };
}

/**
 * Real packaged BrowserWindow, Chromium text input events, React and native
 * ProjectSession. The metric is the first post-commit rAF, not physical scanout.
 * The fixture is copied by the launch script; never modify the source Project.
 */
export async function runPackagedFieldBenchmark(
  window: BrowserWindow,
  controls: BenchmarkControls,
): Promise<FieldBenchmarkResult> {
  const result: FieldBenchmarkResult = {
    success: false,
    diagnosticOnly: process.env.NOVELTEA_FIELD_BENCHMARK_DIAGNOSTIC === 'records',
    fixture: 'feature-lab-copy',
    host: `${process.platform}-${process.arch}`,
    environment: {
      node: process.versions.node,
      electron: process.versions.electron ?? '',
      chromium: process.versions.chrome ?? '',
      cpu: os.cpus()[0]?.model ?? 'unknown',
      display:
        process.platform === 'linux' && process.env.NOVELTEA_FIELD_BENCHMARK_DISPLAY === 'xvfb'
          ? 'xvfb-software'
          : process.env.CI
            ? 'ci-headless'
            : 'desktop-automated',
    },
    measurement: 'next-frame-after-React-commit-proxy',
    cases: [],
    savedReadback: false,
  };
  const fixture = process.env.NOVELTEA_FIELD_BENCHMARK_PROJECT;
  if (!fixture || !path.isAbsolute(fixture)) {
    result.error = 'Isolated absolute fixture path required.';
    return result;
  }

  try {
    await waitUntil(window, "document.querySelector('#root') !== null", 'renderer root');
    await evaluate(
      window,
      `window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', { detail: {
        command: 'open-project', projectPath: ${JSON.stringify(fixture)}
      } })); true`,
    );
    // This is the production UI command path, not a direct native test mutation.
    await waitUntil(
      window,
      "document.body.textContent?.includes('Project loaded') === true",
      'Project admission',
    );
    if (process.env.NOVELTEA_FIELD_BENCHMARK_STAGE === '1') {
      const selector = 'button[data-explorer-node-id^="record:stages:patch-benchmark"]';
      const stageFile = path.join(fixture, 'records/stages/patch-benchmark.yaml');
      const readStage = async () =>
        parseYaml(await readFile(stageFile, 'utf8')) as {
          data: { nodes: { id: string; transform?: { position?: number[] } }[] };
        };
      const savedPosition = async (id: string) =>
        (await readStage()).data.nodes
          .find((node) => node.id === id)
          ?.transform?.position?.map((value) => Number(value.toFixed(3)))
          .join(', ');
      const openStage = async () => {
        if (!(await revealExplorerRow(window, 'button[data-explorer-node-id="collection:stages"]')))
          throw new Error('Missing Stages collection');
        await evaluate(
          window,
          `document.querySelector('button[data-explorer-node-id="collection:stages"][aria-expanded="false"]')?.click(); true`,
        );
        if (!(await revealExplorerRow(window, selector)))
          throw new Error('Missing benchmark Stage');
        await evaluate(window, `document.querySelector(${JSON.stringify(selector)}).click(); true`);
        await waitUntil(
          window,
          "Array.from(document.querySelectorAll('header button[aria-pressed]')).some(b=>b.textContent.trim()==='Edit')",
          'Stage Edit button',
        );
        await evaluate(
          window,
          "Array.from(document.querySelectorAll('header button[aria-pressed]')).find(b=>b.textContent.trim()==='Edit' && b.getAttribute('aria-pressed')!=='true')?.click(); true",
        );
        await waitUntil(
          window,
          "Boolean(document.querySelector('[data-stage-viewport-input]'))",
          'Stage input surface',
        );
        await evaluate(
          window,
          "Array.from(document.querySelectorAll('aside button')).find(b=>b.textContent.trim()==='box').click(); true",
        );
        await waitUntil(
          window,
          "performance.getEntriesByName('noveltea.project-edit.stage-edit-configure').length > 0",
          'native Edit configuration',
        );
        // The combined Transform gizmo can pick a rotation ring at the
        // benchmark's projected center. Measure the same translation workload
        // as #669, independent of the current combined-gizmo geometry.
        const configurationCount = await evaluate<number>(
          window,
          "performance.getEntriesByName('noveltea.project-edit.stage-edit-configure').length",
        );
        const moveTool =
          "Array.from(document.querySelectorAll('header button[aria-pressed]')).find(b=>b.textContent.trim().toLowerCase()==='move')";
        await waitUntil(window, `Boolean(${moveTool})`, 'Stage Move button');
        const moveActive = await evaluate<boolean>(
          window,
          `${moveTool}?.getAttribute('aria-pressed')==='true'`,
        );
        if (!moveActive) {
          await evaluate(window, `${moveTool}.click(); true`);
          await waitUntil(
            window,
            `${moveTool}?.getAttribute('aria-pressed')==='true' && performance.getEntriesByName('noveltea.project-edit.stage-edit-configure').length > ${configurationCount}`,
            'native Move configuration',
          );
        }
        await sleep(500);
      };
      await openStage();
      const position = () =>
        evaluate<string>(
          window,
          "document.querySelector('aside dl dd')?.textContent?.trim() ?? ''",
        );
      const bounds = await evaluate<{ x: number; y: number; width: number; height: number }>(
        window,
        `(() => { const r=document.querySelector('[data-stage-viewport-input]').getBoundingClientRect(); return {x:Math.round(r.x),y:Math.round(r.y),width:Math.round(r.width),height:Math.round(r.height)}; })()`,
      );
      const x = Math.floor(bounds.x + bounds.width / 2);
      const y = Math.floor(bounds.y + bounds.height / 2);
      const waitFast = async (predicate: () => Promise<boolean>, label: string) => {
        const deadline = Date.now() + 10000;
        while (Date.now() < deadline) {
          if (await predicate()) return;
          await sleep(10);
        }
        throw new Error('Timed out: ' + label);
      };
      const ackCount = () =>
        evaluate<number>(
          window,
          "performance.getEntriesByName('noveltea.project-edit.stage-release-to-ack').length",
        );
      const selected = () =>
        evaluate<string>(
          window,
          "document.querySelector('aside button[aria-pressed=true]')?.textContent?.trim() ?? ''",
        );
      const command = async (detail: string | { command: string; projectPath?: string }) => {
        await evaluate(
          window,
          `window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', {detail:${JSON.stringify(detail)}})); true`,
        );
      };
      const reopen = async () => {
        await command('close-project');
        await waitUntil(
          window,
          "document.body.textContent?.includes('No project loaded') === true",
          'Project close',
        );
        await command({ command: 'open-project', projectPath: fixture });
        await waitUntil(
          window,
          "document.body.textContent?.includes('Project loaded') === true",
          'Project reopen',
        );
        await openStage();
      };
      const move = async (fromX: number, toX: number) => {
        const prior = await position();
        window.webContents.sendInputEvent({
          type: 'mouseDown',
          x: fromX,
          y,
          button: 'left',
          clickCount: 1,
        });
        window.webContents.sendInputEvent({
          type: 'mouseMove',
          x: toX,
          y,
          modifiers: ['leftbuttondown'],
        });
        await waitFast(
          async () => (await position()) !== prior,
          `live Stage Inspector transform (pointer ${fromX} → ${toX}, prior ${prior})`,
        );
        return position();
      };
      const release = (toX: number) => {
        window.webContents.sendInputEvent({
          type: 'mouseUp',
          x: toX,
          y,
          button: 'left',
          clickCount: 1,
        });
      };
      const drag = async (fromX: number, toX: number, cancel = false) => {
        const active = await move(fromX, toX);
        if (cancel) {
          window.webContents.sendInputEvent({ type: 'keyDown', keyCode: 'Escape' });
          window.webContents.sendInputEvent({ type: 'keyUp', keyCode: 'Escape' });
        }
        release(toX);
        return active;
      };
      if (process.env.NOVELTEA_FIELD_BENCHMARK_CRASH_PHASE === 'recover') {
        const expected = (
          await readFile(path.join(fixture, '..', 'expected-recovery.txt'), 'utf8')
        ).trim();
        await waitFast(async () => (await position()) === expected, 'Recovered Stage transform');
        assert.notEqual(await savedPosition('box'), expected, 'Recovery must not already be saved');
        await command('save');
        await waitFast(
          async () => (await savedPosition('box')) === expected,
          'Recovered Save readback',
        );
        result.savedReadback = true;
        result.recoveredAfterCrash = true;
        result.success = true;
        return result;
      }
      const original = await position();
      const beforePixels = (await window.webContents.capturePage(bounds)).toPNG();
      await evaluate(window, 'performance.clearMeasures(); true');
      const patchesBefore = controls.patchCalls();
      const graphsBefore = controls.graphCalls();
      for (let i = 0; i < 55; i++) {
        const count = await ackCount();
        await drag(i % 2 ? x + 12 : x, i % 2 ? x : x + 12);
        await waitFast(async () => (await ackCount()) === count + 1, 'durable Stage ack');
        await sleep(20);
      }
      // Capture production renderer measures, excluding five warmup gestures.
      const phases = await evaluate<Record<string, number[]>>(
        window,
        `(() => {
        const result={};
        for (const entry of performance.getEntriesByType('measure')) {
          if (!entry.name.startsWith('noveltea.project-edit.')) continue;
          (result[entry.name] ??= []).push(entry.duration);
        }
        return result;
      })()`,
      );
      const warmPatches = controls.patchCalls() - patchesBefore;
      const warmGraphs = controls.graphCalls() - graphsBefore;
      const afterWarm = await position();
      controls.setAcknowledgmentDelay(500);
      const slowStart = await ackCount();
      const first = await drag(x + 12, x + 24);
      const second = await drag(x + 24, x + 36);
      const unacknowledged = (await ackCount()) === slowStart;
      const afterPixels = (await window.webContents.capturePage(bounds)).toPNG();
      await waitFast(async () => (await ackCount()) === slowStart + 2, 'FIFO slow acknowledgments');
      controls.setAcknowledgmentDelay(0);
      const settled = await position();
      const callsBeforeCancel = controls.patchCalls();
      await drag(x + 36, x + 24, true);
      await waitFast(async () => (await position()) === settled, 'Escape cancellation');
      const cancellationPreserved = controls.patchCalls() === callsBeforeCancel;
      await command('undo');
      await waitFast(async () => (await position()) !== settled, 'Undo');
      await command('redo');
      await waitFast(async () => (await position()) === settled, 'Redo');
      await command('save');
      await waitFast(async () => (await savedPosition('box')) === settled, 'Stage Save readback');
      const pixelChange = !beforePixels.equals(afterPixels);
      result.stage = {
        phases: Object.fromEntries(
          Object.entries(phases).map(([name, values]) => [name, summarize(values.slice(5))]),
        ),
        patchCalls: warmPatches,
        graphCalls: warmGraphs,
        pixelChange,
        slowQueueReadoutChanged:
          unacknowledged && first !== second && second !== afterWarm && settled === second,
        cancellationPreserved,
        undoRedoPreserved: true,
      };
      result.savedReadback = true;
      result.success =
        original !== settled &&
        warmPatches === 55 &&
        warmGraphs === 0 &&
        pixelChange &&
        result.stage.slowQueueReadoutChanged &&
        cancellationPreserved;
      if (process.env.NOVELTEA_FIELD_BENCHMARK_CRASH_PHASE === 'prepare') {
        assert.ok(result.success, 'Warm benchmark failed before certification');
        // Save may refresh focused leases. Exercise the next sequence from
        // the actual reopened, saved Project and its initialized viewport.
        await reopen();
        assert.equal(await position(), settled);
        const fittedHeight = Math.min(bounds.height, (bounds.width * 9) / 16);
        const otherX = Math.round(x - (fittedHeight * Math.sqrt(3)) / 4);
        const select = async (id: string) => {
          await evaluate(
            window,
            `Array.from(document.querySelectorAll('aside button')).find(b=>b.textContent.trim()===${JSON.stringify(id)}).click(); true`,
          );
          await waitFast(async () => (await selected()) === id, 'Select ' + id);
          await sleep(150);
        };
        // The camera is still the authored perspective camera. Begin the next
        // drag on the other plane while the previous release is unacknowledged.
        controls.setAcknowledgmentDelay(1000);
        const crossStart = await ackCount();
        const boxNext = await drag(x + 36, x + 48);
        const otherNext = await drag(otherX, otherX + 10);
        assert.equal(await selected(), 'other');
        assert.equal(await ackCount(), crossStart, 'Cross-node gesture waited on prior ack');
        await waitFast(
          async () => (await ackCount()) === crossStart + 2,
          'Cross-node acknowledgments',
        );
        controls.setAcknowledgmentDelay(0);
        assert.equal(await position(), otherNext);
        await select('box');
        assert.equal(await position(), boxNext);

        // Real native rejection: no new history entry and authoritative pose
        // restored after the speculative release.
        const rejectedStart = await ackCount();
        controls.rejectNextPatch();
        await drag(x + 48, x + 60);
        await waitFast(
          async () => (await ackCount()) === rejectedStart + 1,
          'Native rejection acknowledgment',
        );
        await waitFast(async () => (await position()) === boxNext, 'Rejected pose restoration');
        await command('undo');
        await select('other');
        await waitFast(
          async () => (await position()) === '-2, 0, -4',
          'Rejected transform added no history',
        );
        await command('redo');
        await waitFast(async () => (await position()) === otherNext, 'Cross-node redo');
        await select('box');
        await command('save');
        await waitFast(
          async () =>
            (await savedPosition('box')) === boxNext &&
            (await savedPosition('other')) === otherNext,
          'Save both node poses',
        );
        await reopen();
        assert.equal(await position(), boxNext);
        await select('other');
        assert.equal(await position(), otherNext);
        await select('box');

        // External authored YAML changes invalidate an active speculative
        // gesture. Move the other plane on disk while a box drag is held.
        const externalStart = controls.patchCalls();
        await move(x + 48, x + 60);
        const external = await readStage();
        const other = external.data.nodes.find((node) => node.id === 'other')!;
        other.transform!.position = [-1.8, 0, -4];
        await writeFile(stageFile, stringifyYaml(external));
        await waitFast(
          async () => (await position()) === boxNext,
          'External edit cancels active gesture',
        );
        release(x + 60);
        assert.equal(controls.patchCalls(), externalStart);
        await select('other');
        await waitFast(async () => (await position()) === '-1.8, 0, -4', 'External edit admitted');
        await select('box');

        // Pan workspace camera a few pixels, then compare settled pixels
        // before and after durable acknowledgement of a further drag.
        const beforePan = (await window.webContents.capturePage(bounds)).toBitmap();
        window.webContents.sendInputEvent({
          type: 'mouseDown',
          x,
          y,
          button: 'middle',
          clickCount: 1,
        });
        window.webContents.sendInputEvent({
          type: 'mouseMove',
          x: x + 6,
          y,
          modifiers: ['middlebuttondown'],
        });
        window.webContents.sendInputEvent({
          type: 'mouseUp',
          x: x + 6,
          y,
          button: 'middle',
          clickCount: 1,
        });
        await sleep(250);
        const afterPan = (await window.webContents.capturePage(bounds)).toBitmap();
        const white = (p: Buffer, i: number) => p[i]! > 220 && p[i + 1]! > 220 && p[i + 2]! > 220;
        assert.equal(beforePan.length, afterPan.length);
        assert.ok(
          afterPan.some((_, i) => i % 4 === 0 && white(beforePan, i) !== white(afterPan, i)),
          'Camera pan did not move visible white plane pixels',
        );
        controls.setAcknowledgmentDelay(1500);
        const cameraStart = await ackCount();
        const recoveryPose = await drag(x + 48, x + 60);
        await sleep(150);
        const speculative = await window.webContents.capturePage(bounds);
        assert.equal(await ackCount(), cameraStart);
        await waitFast(
          async () => (await ackCount()) === cameraStart + 1,
          'Camera continuity acknowledgment',
        );
        controls.setAcknowledgmentDelay(0);
        await sleep(250);
        const durable = await window.webContents.capturePage(bounds);
        const a = speculative.toBitmap();
        const b = durable.toBitmap();
        assert.equal(a.length, b.length, 'Viewport dimensions changed during acknowledgment');
        const size = durable.getSize();
        let changed = 0;
        let maxChannelDelta = 0;
        let whiteA = 0;
        let whiteB = 0;
        let whiteMaskChanged = 0;
        for (let i = 0; i < a.length; i += 4) {
          const delta = Math.max(
            Math.abs(a[i]! - b[i]!),
            Math.abs(a[i + 1]! - b[i + 1]!),
            Math.abs(a[i + 2]! - b[i + 2]!),
          );
          if (delta) changed++;
          maxChannelDelta = Math.max(maxChannelDelta, delta);
          const wa = white(a, i),
            wb = white(b, i);
          whiteA += Number(wa);
          whiteB += Number(wb);
          whiteMaskChanged += Number(wa !== wb);
        }
        // The fixture's two opaque white planes provide a strict pixel mask
        // for the rendered world pose. Permit a small difference in colored
        // edit-only overlay pixels (gizmo rendering is tracked separately).
        assert.ok(
          whiteA > 0 && whiteMaskChanged === 0 && changed <= (a.length / 4) * 0.005,
          'Viewport changed between released and durable poses: ' +
            JSON.stringify({ size, changed, maxChannelDelta, whiteA, whiteB, whiteMaskChanged }),
        );
        assert.equal(await position(), recoveryPose);
        assert.notEqual(await savedPosition('box'), recoveryPose);
        await writeFile(path.join(fixture, '..', 'expected-recovery.txt'), recoveryPose);
        result.stage.certification = {
          differentNodeQueue: true,
          rejectionRestored: true,
          externalEditCanceled: true,
          cameraPixelsPreserved: true,
          cameraPixelEvidence: {
            pixels: a.length / 4,
            changed,
            whitePixels: whiteB,
            whiteMaskChanged,
          },
          closeReopenPreserved: true,
          crashRecoveryPrepared: true,
        };
      }
      return result;
    }
    // Opt into an isolated, ordinary React controlled input in the same
    // packaged renderer. It intentionally has no Project/native work.
    await evaluate(
      window,
      "sessionStorage.setItem('noveltea-field-benchmark-baseline', 'enabled'); true",
    );
    await evaluate(
      window,
      "window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', { detail: 'project-settings' })); true",
    );
    await waitUntil(
      window,
      "document.querySelector('#project-title') !== null",
      'Project Settings input',
    );

    const expectedByField = new Map<string, string>();
    async function sampleInput({
      surface,
      field,
      selector,
      path: fieldPath,
      delayMs,
      baseline = false,
      inputMode = 'typing',
      readbackKey = field,
    }: {
      surface: string;
      field: string;
      selector: string;
      path?: string;
      delayMs: number;
      baseline?: boolean;
      inputMode?: 'typing' | 'selection-replacement' | 'paste';
      readbackKey?: string;
    }) {
      controls.setAcknowledgmentDelay(delayMs);
      const beforeCalls = controls.patchCalls();
      // Separate the host's idle compositor/virtual-display cadence from the
      // editing path. Under Xvfb, frames can miss 16-ms slots without input.
      const idleFrame = await evaluate<number[]>(
        window,
        `(async () => {
          const frames = [];
          let previous = null;
          for (let i = 0; i < 25; i++) {
            const frame = await new Promise(requestAnimationFrame);
            if (previous !== null) frames.push(frame - previous);
            previous = frame;
          }
          return frames;
        })()`,
      );
      const beforeValue = await evaluate<string>(
        window,
        `document.querySelector(${JSON.stringify(selector)})?.value`,
      );
      if (typeof beforeValue !== 'string') throw new Error(`Missing editable ${surface} ${field}`);
      await evaluate(
        window,
        `(() => {
          performance.clearMeasures('noveltea.project-edit.input-to-paint-ready');
          performance.clearMeasures('noveltea.project-edit.baseline-input-to-paint-ready');
          performance.clearMeasures('noveltea.project-edit.flush-to-native-ack');
          const input = document.querySelector(${JSON.stringify(selector)});
          input.focus();
          if (${JSON.stringify(inputMode)} === 'typing') {
            input.setSelectionRange(input.value.length, input.value.length);
          } else {
            input.setSelectionRange(0, input.value.length);
          }
        })(); true`,
      );
      // Chromium insertText or paste routes through the real focused control,
      // not an artificial DOM value assignment or synthetic React callback.
      const characters =
        inputMode === 'typing'
          ? 'abcde12345fghij67890'
          : inputMode === 'selection-replacement'
            ? 'replaced609'
            : 'pasted609';
      if (inputMode === 'paste') {
        // Only run this against the private Xvfb clipboard: even restoring
        // text on a physical desktop would discard the user's rich formats.
        if (result.environment.display !== 'xvfb-software') {
          throw new Error('OS clipboard paste needs an isolated Xvfb clipboard.');
        }
        const previousClipboard = clipboard.readText();
        try {
          clipboard.writeText(characters);
          window.webContents.paste();
          await waitUntil(
            window,
            `document.querySelector(${JSON.stringify(selector)})?.value === ${JSON.stringify(characters)}`,
            'Chromium clipboard paste',
            5000,
          );
        } finally {
          clipboard.writeText(previousClipboard);
        }
      } else if (inputMode === 'selection-replacement') {
        await window.webContents.insertText(characters);
      } else {
        // Interleave enough insertions to cross the native max coalescing
        // window and observe acks while the author is still typing.
        for (const character of characters) {
          await window.webContents.insertText(character);
          await sleep(30);
        }
      }
      const expected = inputMode === 'typing' ? beforeValue + characters : characters;
      await sleep(baseline ? 150 : Math.max(2600, delayMs * 3 + 500));
      const metrics = await evaluate<{
        input: number[];
        acknowledgment: number[];
        exactPresentation: boolean;
      }>(
        window,
        `(async () => {
          await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
          return {
            input: performance.getEntriesByName(${JSON.stringify(
              baseline
                ? 'noveltea.project-edit.baseline-input-to-paint-ready'
                : 'noveltea.project-edit.input-to-paint-ready',
            )}, 'measure')
              .filter((entry) => ${baseline ? 'true' : `entry.detail?.path === ${JSON.stringify(fieldPath)}`})
              .map((entry) => entry.duration),
            acknowledgment: performance.getEntriesByName('noveltea.project-edit.flush-to-native-ack', 'measure')
              .filter((entry) => entry.detail?.path === ${JSON.stringify(fieldPath)})
              .map((entry) => entry.duration),
            exactPresentation: document.querySelector(${JSON.stringify(selector)})?.value === ${JSON.stringify(expected)}
          };
        })()`,
      );
      const entry: RunResult = {
        surface,
        field,
        delayMs,
        baseline,
        inputMode,
        idleFrame: summarize(idleFrame),
        input: summarize(metrics.input),
        acknowledgment: summarize(metrics.acknowledgment),
        patchCalls: controls.patchCalls() - beforeCalls,
        exactPresentation: metrics.exactPresentation,
      };
      result.cases.push(entry);
      if (
        !metrics.exactPresentation ||
        metrics.input.length !== (inputMode === 'typing' ? characters.length : 1) ||
        (!baseline && metrics.acknowledgment.length === 0) ||
        (baseline ? entry.patchCalls !== 0 : entry.patchCalls < 1 || entry.patchCalls > 8)
      ) {
        throw new Error(
          `${surface}/${field}: presentation, measured events, or bounded native requests failed at ${delayMs} ms delay: ${JSON.stringify(entry)}`,
        );
      }
      if (!baseline) expectedByField.set(readbackKey, expected);
    }

    if (!result.diagnosticOnly) {
      await waitUntil(
        window,
        "document.querySelector('#field-benchmark-react-baseline') !== null",
        'controlled React baseline',
      );
      await sampleInput({
        surface: 'baseline',
        field: 'controlled-react-input',
        selector: '#field-benchmark-react-baseline',
        delayMs: 0,
        baseline: true,
      });
      for (const [field, selector, fieldPath] of [
        ['title', '#project-title', '/project/name'],
        ['version', '#project-version', '/project/version'],
        ['author', '#project-author', '/project/author'],
        ['description', '#project-description', '/project/description'],
      ]) {
        for (const delayMs of [0, 500, 1000]) {
          await sampleInput({
            surface: 'project-settings',
            field,
            selector,
            path: fieldPath,
            delayMs,
          });
        }
      }
      for (const [field, inputMode, delayMs] of [
        ['title-selection-replacement', 'selection-replacement', 1000],
        ['title-paste', 'paste', 500],
      ] as const) {
        if (inputMode === 'paste' && result.environment.display !== 'xvfb-software') continue;
        await sampleInput({
          surface: 'project-settings',
          field,
          selector: '#project-title',
          path: '/project/name',
          delayMs,
          inputMode,
          readbackKey: 'title',
        });
      }
      controls.setAcknowledgmentDelay(0);
      await evaluate(
        window,
        "window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', { detail: 'save' })); true",
      );
    }
    async function verifySaved(relativePath: string, expected: string) {
      const deadline = Date.now() + 20_000;
      while (Date.now() < deadline) {
        if ((await readFile(path.join(fixture!, relativePath), 'utf8')).includes(expected)) return;
        await sleep(250);
      }
      throw new Error(`Native Save readback mismatch in ${relativePath}`);
    }
    if (!result.diagnosticOnly) {
      for (const field of ['title', 'version', 'author', 'description']) {
        await verifySaved('project.yaml', expectedByField.get(field)!);
      }
    }

    // Drive the actual Explorer and record editor rather than bypassing
    // native ProjectSession via a scripted patch.
    async function openRecord(
      collection: 'rooms' | 'characters' | 'interactables' | 'scenes' | 'dialogues' | 'tests',
      entityId: string,
    ) {
      if (collection === 'tests') {
        // Tests are a collective Explorer node, not individually expandable
        // record nodes. Enter the normal suite and open the selected test.
        if (!(await revealExplorerRow(window, 'button[data-explorer-node-id="collection:tests"]')))
          throw new Error('Missing Tests collection');
        await evaluate(
          window,
          `document.querySelector('button[data-explorer-node-id="collection:tests"]').click(); true`,
        );
        const suiteSelector = `[data-testid="suite-test-${entityId}"] button`;
        await waitUntil(
          window,
          `document.querySelector(${JSON.stringify(suiteSelector)}) !== null`,
          `Tests suite entry ${entityId}`,
        );
        await evaluate(
          window,
          `document.querySelector(${JSON.stringify(suiteSelector)}).click(); true`,
        );
        return;
      }
      const selector = `button[data-explorer-node-id^="record:${collection}:${entityId}"]`;
      const categorySelector = `button[data-explorer-node-id="collection:${collection}"]`;
      if (!(await revealExplorerRow(window, categorySelector)))
        throw new Error(`Missing Explorer collection ${collection}`);
      if (
        await evaluate<boolean>(
          window,
          `document.querySelector(${JSON.stringify(categorySelector)})?.getAttribute('aria-expanded') === 'false'`,
        )
      ) {
        await evaluate(
          window,
          `document.querySelector(${JSON.stringify(categorySelector)})?.click(); true`,
        );
        await sleep(350);
      }
      if (!(await revealExplorerRow(window, selector))) {
        await revealExplorerRow(window, categorySelector);
        await evaluate(
          window,
          `(() => {
            for (const chapter of document.querySelectorAll('button[data-explorer-node-id^="chapter:${collection}:"][aria-expanded="false"]')) chapter.click();
          })(); true`,
        );
        await sleep(350);
        await revealExplorerRow(window, selector);
      }
      const available = await evaluate<{ found: boolean; nodes: string[] }>(
        window,
        `(() => ({
          found: Boolean(document.querySelector(${JSON.stringify(selector)})),
          nodes: [...document.querySelectorAll('[data-explorer-node-id]')]
            .map((element) => element.getAttribute('data-explorer-node-id')).filter(Boolean).slice(0, 35),
        }))()`,
      );
      if (!available.found) {
        throw new Error(
          `Missing Explorer record ${collection}/${entityId}; visible node IDs: ${JSON.stringify(available.nodes)}`,
        );
      }
      await evaluate(window, `document.querySelector(${JSON.stringify(selector)}).click(); true`);
    }
    for (const record of [
      {
        collection: 'rooms' as const,
        entityId: 'feature-lab-home',
        fields: [
          {
            selector: 'input[aria-label="Room display name"]',
            field: 'room-display-name',
            path: '/rooms/feature-lab-home/data/displayName',
            saveFile: 'records/rooms/feature-lab-home.yaml',
          },
        ],
      },
      {
        collection: 'characters' as const,
        entityId: 'pilot-guide',
        fields: [
          {
            selector: '[data-workbench-anchor="character.summary"] input',
            field: 'character-display-name',
            path: '/characters/pilot-guide/data/displayName',
            saveFile: 'records/characters/pilot-guide.yaml',
          },
          {
            selector: '[data-workbench-anchor="character.summary"] > div:nth-child(2) input',
            field: 'character-dialogue-name',
            path: '/characters/pilot-guide/data/dialogue/name',
            saveFile: 'records/characters/pilot-guide.yaml',
          },
        ],
      },
      {
        collection: 'scenes' as const,
        entityId: 'director-blank',
        fields: [
          {
            selector: 'section.border-r label input',
            field: 'scene-display-name',
            path: '/scenes/director-blank/data/displayName',
            saveFile: 'records/scenes/director-blank.yaml',
          },
        ],
      },
      {
        collection: 'dialogues' as const,
        entityId: 'active-text',
        fields: [
          {
            selector: '[data-workbench-anchor="dialogue.summary"] input',
            field: 'dialogue-display-name',
            path: '/dialogues/active-text/data/displayName',
            saveFile: 'records/dialogues/active-text.yaml',
          },
        ],
      },
      {
        collection: 'tests' as const,
        entityId: 'sound-desk-flow',
        fields: [
          {
            selector: '[data-workbench-anchor="test.summary"] section input',
            field: 'test-display-name',
            path: '/tests/sound-desk-flow/data/displayName',
            saveFile: 'records/tests/sound-desk-flow.yaml',
          },
        ],
      },
      {
        collection: 'interactables' as const,
        entityId: 'gate-lever',
        fields: [
          {
            selector: '[data-workbench-anchor="interactable.summary"] input',
            field: 'interactable-display-name',
            path: '/interactables/gate-lever/data/displayName',
            saveFile: 'records/interactables/gate-lever.yaml',
          },
          {
            selector: '#interactable-editor-label-gate-lever-1',
            field: 'exact-instance-editor-label',
            path: '/interactableInstances/gate-lever-1/editorLabel',
            saveFile: 'project.yaml',
          },
        ],
      },
      {
        collection: 'interactables' as const,
        entityId: 'lab-supply',
        fields: [],
      },
    ]) {
      await openRecord(record.collection, record.entityId);
      if (record.collection === 'rooms') {
        // Room opens on its Composition category; the name lives under General.
        await waitUntil(
          window,
          `document.querySelector('nav[aria-label="Room editor categories"] button[aria-label="General"]') !== null`,
          'Room category navigation',
        );
        await evaluate(
          window,
          `document.querySelector('nav[aria-label="Room editor categories"] button[aria-label="General"]').click(); true`,
        );
      }
      for (const field of record.fields) {
        await waitUntil(
          window,
          `document.querySelector(${JSON.stringify(field.selector)}) !== null`,
          `${record.collection}/${field.field} editor`,
        );
        for (const delayMs of result.diagnosticOnly ? [0] : [0, 500, 1000]) {
          await sampleInput({
            surface: record.collection,
            field: field.field,
            selector: field.selector,
            path: field.path,
            delayMs,
          });
        }
      }
      if (record.entityId === 'lab-supply' && !result.diagnosticOnly) {
        // The numeric control has a different parser and buffered-input
        // contract. Replace its selected contents with one valid numeric
        // insertion instead of sending nonsensical alphabetic characters.
        const numericSelector = '#interactable-quantity-supply-aggregate-a';
        await waitUntil(
          window,
          `document.querySelector(${JSON.stringify(numericSelector)}) !== null`,
          'Stackable Instance quantity numeric input',
        );
        for (const delayMs of [0, 1000]) {
          controls.setAcknowledgmentDelay(delayMs);
          const patchCallsBefore = controls.patchCalls();
          await evaluate(
            window,
            `(() => {
              performance.clearMeasures('noveltea.project-edit.input-to-paint-ready');
              performance.clearMeasures('noveltea.project-edit.flush-to-native-ack');
              const input = document.querySelector(${JSON.stringify(numericSelector)});
              input.focus();
            })(); true`,
          );
          // Number inputs do not support setSelectionRange/select(). Exercise
          // the actual Chromium keyboard selection path instead.
          const selectionModifier = process.platform === 'darwin' ? 'meta' : 'control';
          window.webContents.sendInputEvent({
            type: 'keyDown',
            keyCode: 'A',
            modifiers: [selectionModifier],
          });
          window.webContents.sendInputEvent({
            type: 'keyUp',
            keyCode: 'A',
            modifiers: [selectionModifier],
          });
          const next = delayMs === 0 ? '3' : '4';
          await window.webContents.insertText(next);
          await sleep(Math.max(2600, delayMs * 3 + 500));
          const numericPath = '/interactableInstances/supply-aggregate-a/quantity';
          const measurements = await evaluate<{
            input: number[];
            acknowledgment: number[];
            exactPresentation: boolean;
          }>(
            window,
            `(() => ({
              input: performance.getEntriesByName('noveltea.project-edit.input-to-paint-ready', 'measure')
                .filter((entry) => entry.detail?.path === ${JSON.stringify(numericPath)})
                .map((entry) => entry.duration),
              acknowledgment: performance.getEntriesByName('noveltea.project-edit.flush-to-native-ack', 'measure')
                .filter((entry) => entry.detail?.path === ${JSON.stringify(numericPath)})
                .map((entry) => entry.duration),
              exactPresentation: document.querySelector(${JSON.stringify(numericSelector)})?.value === ${JSON.stringify(next)}
            }))()`,
          );
          const entry: RunResult = {
            surface: 'interactables',
            field: 'instance-quantity-selection-replacement',
            delayMs,
            baseline: false,
            inputMode: 'numeric-selection-replacement',
            idleFrame: summarize([]),
            input: summarize(measurements.input),
            acknowledgment: summarize(measurements.acknowledgment),
            patchCalls: controls.patchCalls() - patchCallsBefore,
            exactPresentation: measurements.exactPresentation,
          };
          result.cases.push(entry);
          if (
            !entry.exactPresentation ||
            entry.input.count !== 1 ||
            entry.acknowledgment.count === 0 ||
            entry.patchCalls < 1 ||
            entry.patchCalls > 3
          ) {
            throw new Error(
              `Instance numeric selection replacement failed: ${JSON.stringify(entry)}`,
            );
          }
        }
      }
      controls.setAcknowledgmentDelay(0);
      await evaluate(
        window,
        "window.dispatchEvent(new CustomEvent('noveltea-workspace-toolbar-command', { detail: 'save' })); true",
      );
      for (const field of record.fields) {
        await verifySaved(field.saveFile, expectedByField.get(field.field)!);
      }
      if (record.entityId === 'lab-supply' && !result.diagnosticOnly) {
        const manifest = await readFile(path.join(fixture!, 'project.yaml'), 'utf8');
        const instance = manifest
          .split(/\n  supply-aggregate-a:\s*\n/u)[1]
          ?.split(/\n  [^ \n]+:/u)[0];
        if (!instance?.includes('quantity: 4'))
          throw new Error('Saved exact Instance quantity did not match the numeric edit.');
      }
    }
    result.savedReadback = true;
    result.success = result.cases.every((entry) => entry.exactPresentation);
  } catch (error) {
    result.success = false;
    result.error = error instanceof Error ? error.message : String(error);
    if (process.env.NOVELTEA_FIELD_BENCHMARK_STAGE === '1') {
      const diagnostics = await evaluate<string>(
        window,
        'document.body.innerText.slice(-4000)',
      ).catch(() => '');
      result.error += ' | Stage UI: ' + diagnostics;
    }
  } finally {
    controls.setAcknowledgmentDelay(0);
    if (!(result.success && process.env.NOVELTEA_FIELD_BENCHMARK_CRASH_PHASE === 'prepare')) {
      try {
        await evaluate(window, 'window.noveltea.closeActiveProject()');
      } catch {
        // A failed renderer is already reported above.
      }
    }
  }
  return result;
}
