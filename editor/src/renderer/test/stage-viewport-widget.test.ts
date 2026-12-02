import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { describe, expect, it, vi } from 'vite-plus/test';

function harness() {
  const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
  const start = widget.indexOf('let stageEditConfiguration = null;');
  const end = widget.indexOf('\n    let ', widget.indexOf('function stagePointerUp', start));
  expect(start).toBeGreaterThanOrEqual(0);
  expect(end).toBeGreaterThan(start);
  const send = vi.fn();
  const ccall = vi.fn((name: string) => {
    if (name.endsWith('_begin') || name.endsWith('_configure') || name.endsWith('_camera'))
      return 1;
    if (name.endsWith('_update') || name.endsWith('_release')) return '{"position":[30,40,0]}';
    return undefined;
  });
  const capture = new Set<number>();
  const canvas = {
    focus: vi.fn(),
    setPointerCapture: (id: number) => capture.add(id),
    hasPointerCapture: (id: number) => capture.has(id),
    releasePointerCapture: (id: number) => capture.delete(id),
  };
  let now = 100;
  const context = vm.createContext({
    send,
    Module: { ccall },
    runtimeReady: true,
    nativeExportAvailable: () => true,
    protocolVersion: 1,
    previewActivityActive: true,
    previewActivityVisible: true,
    document: { getElementById: () => canvas },
    window: {
      innerWidth: 100,
      innerHeight: 100,
      location: { href: 'http://localhost/?sessionToken=token' },
      history: { replaceState: vi.fn() },
    },
    URL,
    performance: { now: () => now },
  });
  vm.runInContext(
    widget.slice(start, end) +
      '\nthis.api = { setStageEditConfiguration, stagePointerDown, stagePointerMove, stagePointerUp, cancelStageDrag };',
    context,
  );
  const api = context.api as {
    setStageEditConfiguration(configuration: unknown): void;
    stagePointerDown(event: unknown): void;
    stagePointerMove(event: unknown): void;
    stagePointerUp(event: unknown): void;
    cancelStageDrag(notify?: boolean): void;
  };
  const event = () => ({
    preventDefault: vi.fn(),
    stopImmediatePropagation: vi.fn(),
    clientX: 50,
    clientY: 50,
    button: 0,
    isPrimary: true,
    pointerId: 2,
  });
  const configure = () =>
    api.setStageEditConfiguration({
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      nodePath: ['sprite'],
    });
  return {
    api,
    send,
    ccall,
    event,
    configure,
    advance: (ms: number) => {
      now += ms;
    },
  };
}

describe('Stage viewport widget gesture transport', () => {
  it('keeps moves local, throttles readouts, and sends exactly one correlated release', () => {
    const h = harness();
    const preview = h.event();
    h.api.stagePointerDown(preview);
    expect(preview.preventDefault).not.toHaveBeenCalled();
    h.configure();
    const edit = h.event();
    h.api.stagePointerDown(edit);
    expect(edit.preventDefault).toHaveBeenCalled();
    h.api.stagePointerMove(h.event());
    h.advance(10);
    h.api.stagePointerMove(h.event());
    h.advance(50);
    h.api.stagePointerMove(h.event());
    h.api.stagePointerUp(h.event());
    h.api.stagePointerUp(h.event());
    expect(h.ccall.mock.calls.filter(([name]) => name.endsWith('_update'))).toHaveLength(3);
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual([
      'begin',
      'update',
      'update',
      'release',
    ]);
    expect(
      h.send.mock.calls.every(
        ([event]) => event.configurationId === 'config' && event.dragId === '1',
      ),
    ).toBe(true);
    h.api.cancelStageDrag(false);
    expect(h.send).toHaveBeenCalledTimes(4);
  });

  it('discards an active gesture without release when canceled', () => {
    const h = harness();
    h.configure();
    h.api.stagePointerDown(h.event());
    h.api.cancelStageDrag();
    h.api.stagePointerUp(h.event());
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual(['begin', 'cancel']);
    expect(h.ccall.mock.calls.filter(([name]) => name.endsWith('_release'))).toHaveLength(0);
  });

  it('navigates the workspace locally without creating a transform transaction', () => {
    const h = harness();
    h.configure();
    h.api.stagePointerDown({ ...h.event(), button: 1 });
    h.api.stagePointerMove({ ...h.event(), clientX: 70, clientY: 60 });
    h.api.stagePointerUp({ ...h.event(), button: 1 });
    expect(h.ccall.mock.calls.some(([name]) => name.endsWith('_camera'))).toBe(true);
    expect(h.send).not.toHaveBeenCalled();
  });
});
