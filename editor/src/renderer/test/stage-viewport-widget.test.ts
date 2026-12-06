import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { describe, expect, it, vi } from 'vite-plus/test';

function harness(previewMode = 'stage') {
  const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
  const start = widget.indexOf('let stageEditConfiguration = null;');
  const end = widget.indexOf('\n    let ', widget.indexOf('function stagePointerUp', start));
  const appliedStart = widget.indexOf('focusedDocumentApplied(completion) {');
  const appliedEnd = widget.indexOf('\n    };\n\n    window.addEventListener', appliedStart);
  expect(start).toBeGreaterThanOrEqual(0);
  expect(end).toBeGreaterThan(start);
  expect(appliedStart).toBeGreaterThan(end);
  expect(appliedEnd).toBeGreaterThan(appliedStart);
  const send = vi.fn();
  const ccall = vi.fn((name: string, ..._args: unknown[]): number | string | undefined => {
    if (name.endsWith('_begin') || name.endsWith('_configure') || name.endsWith('_camera'))
      return 1;
    if (name.endsWith('_set_selection') || name.endsWith('_rebase')) return 1;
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
  const focusedPendingRequests = new Map<
    string,
    { message: Record<string, unknown>; document: unknown }
  >();
  const context = vm.createContext({
    send,
    Module: { ccall },
    runtimeReady: true,
    nativeExportAvailable: () => true,
    protocolVersion: 1,
    previewActivityActive: true,
    previewActivityVisible: true,
    previewMode,
    focusedPendingRequests,
    focusedApplySequence: 0,
    replaceFocusedDiagnostics: vi.fn(),
    hideFailure: vi.fn(),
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
      '\nconst bridge = {\n      ' +
      widget.slice(appliedStart, appliedEnd) +
      '\n    };' +
      '\nthis.api = { setStageEditConfiguration, rebaseStageEditConfiguration, stagePointerDown, stagePointerMove, stagePointerUp, cancelStageDrag, stageLostPointerCapture, applyStageHostInput, releasedIds: () => [...stageReleasedIds], previewMode: () => previewMode, completeFocusedDocument: (completion, message = {}) => { focusedApplySequence = completion.applySequence; focusedPendingRequests.set(completion.requestId, { message, document: {} }); bridge.focusedDocumentApplied(completion); } };',
    context,
  );
  const api = context.api as {
    setStageEditConfiguration(configuration: unknown): void;
    rebaseStageEditConfiguration(
      revision: string,
      retiredOverlayIds?: string[],
      disposition?: string,
    ): boolean;
    releasedIds(): string[];
    previewMode(): string;
    completeFocusedDocument(
      completion: {
        requestId: string;
        hostGeneration: number;
        applySequence: number;
        projectInstanceId: string;
        resourceStageGeneration: number;
        kind: string;
        recordId: string;
        revision: string;
        disposition: string;
        diagnostics?: unknown[];
      },
      message?: Record<string, unknown>,
    ): void;
    stagePointerDown(event: unknown): void;
    stagePointerMove(event: unknown): void;
    stagePointerUp(event: unknown): void;
    cancelStageDrag(notify?: boolean): void;
    stageLostPointerCapture(event: unknown): void;
    applyStageHostInput(message: unknown): boolean;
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
  const configure = (hostInput = false) =>
    api.setStageEditConfiguration({
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      nodePath: ['sprite'],
      hostInput,
    });
  return {
    api,
    send,
    ccall,
    capture,
    event,
    configure,
    advance: (ms: number) => {
      now += ms;
    },
  };
}

describe('Stage viewport widget gesture transport', () => {
  it('aligns previewMode on focused Room admission so Room Edit works from default runtime boot', () => {
    const h = harness('runtime');
    const revision = 'sha256:' + 'a'.repeat(64);
    const semanticConfig = {
      configurationId: 'room-semantic',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision,
      ownerKind: 'room-preview',
      nodePath: [],
      tool: 'select',
      hostInput: true,
      roomSemantics: true,
      roomSelection: [],
    };
    const mountConfig = {
      configurationId: 'room-mounts',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision,
      ownerKind: 'room-preview',
      nodePath: [],
      tool: 'select',
      hostInput: true,
    };
    h.ccall.mockImplementation((name) =>
      name === 'noveltea_room_viewport_gesture'
        ? 'true'
        : name === 'noveltea_room_viewport_pick'
          ? 'null'
          : 1,
    );
    // Before focused Room publication, the widget is still in runtime mode.
    expect(() => h.api.setStageEditConfiguration(semanticConfig)).toThrow(
      'Invalid read-only Room viewport configuration.',
    );
    // Admitting a focused room-preview document switches previewMode to 'room'
    // without requiring a separate legacy set-preview-mode command.
    h.api.completeFocusedDocument({
      requestId: 'req-1',
      hostGeneration: 1,
      applySequence: 1,
      projectInstanceId: 'project',
      resourceStageGeneration: 1,
      kind: 'room-preview',
      recordId: 'hall',
      revision,
      disposition: 'applied',
    });
    expect(h.api.previewMode()).toBe('room');
    expect(() => h.api.setStageEditConfiguration(semanticConfig)).not.toThrow();
    expect(() => h.api.setStageEditConfiguration(mountConfig)).not.toThrow();
    // Switching the pooled host to a focused stage-preview updates previewMode
    // and tears down the prior Room edit configuration.
    h.api.completeFocusedDocument({
      requestId: 'req-2',
      hostGeneration: 1,
      applySequence: 2,
      projectInstanceId: 'project',
      resourceStageGeneration: 1,
      kind: 'stage-preview',
      recordId: 'stage-1',
      revision,
      disposition: 'applied',
    });
    expect(h.api.previewMode()).toBe('stage');
    expect(() => h.api.setStageEditConfiguration(semanticConfig)).toThrow(
      'Invalid read-only Room viewport configuration.',
    );
  });
  it('suspends Room Edit on publication, retaining only its same-lease workspace until reconfiguration', () => {
    const h = harness('room');
    const config = {
      configurationId: 'room-config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      ownerKind: 'room-preview',
      nodePath: [],
      tool: 'select',
      hostInput: true,
      roomSemantics: true,
      roomSelection: [],
    };
    const actions: string[] = [];
    h.ccall.mockImplementation((name, ...args) => {
      if (name === 'noveltea_room_viewport_gesture') {
        actions.push(JSON.parse((args[2] as string[])[4]!).action);
        return 'true';
      }
      return 1;
    });
    h.api.setStageEditConfiguration(config);
    h.ccall.mockClear();
    // Same-revision unchanged replay keeps the active lease; full applied
    // replacement with the same revision suspends so the new generation rebinds.
    expect(h.api.rebaseStageEditConfiguration(config.revision, undefined, 'unchanged')).toBe(true);
    expect(actions).toEqual(['configure']);
    expect(h.api.rebaseStageEditConfiguration(config.revision, undefined, 'applied')).toBe(true);
    expect(actions).toEqual(['configure', 'suspend']);
    h.api.setStageEditConfiguration(config);
    expect(actions).toEqual(['configure', 'suspend', 'suspend', 'configure']);
    actions.length = 1;
    actions[0] = 'configure';
    const revision = 'sha256:' + 'b'.repeat(64);
    expect(h.api.rebaseStageEditConfiguration(revision)).toBe(true);
    expect(actions).toEqual(['configure', 'suspend']);
    h.api.applyStageHostInput({
      version: 1,
      type: 'stage-viewport-input',
      kind: 'room-fit',
      configurationId: config.configurationId,
      routeId: config.routeId,
    });
    expect(actions).toEqual(['configure', 'suspend']);
    h.api.setStageEditConfiguration({ ...config, configurationId: 'new-config', revision });
    expect(actions).toEqual(['configure', 'suspend', 'suspend', 'configure']);
    expect(h.ccall.mock.calls.every(([name]) => name.startsWith('noveltea_room_'))).toBe(true);
    expect(h.api.rebaseStageEditConfiguration('sha256:' + 'c'.repeat(64))).toBe(true);
    h.api.setStageEditConfiguration(null);
    expect(actions.slice(-2)).toEqual(['suspend', 'deconfigure']);
  });
  it('routes implicit Room gestures through live native samples and multiple retained releases', () => {
    const h = harness('room');
    const selection = [{ kind: 'placement', id: 'seat' }];
    const config = {
      configurationId: 'room-config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      ownerKind: 'room-preview',
      nodePath: [],
      tool: 'select',
      hostInput: true,
      roomSemantics: true,
      roomSelection: selection,
    };
    const state: { corner?: string } = {};
    const requests: Record<string, unknown>[] = [];
    h.ccall.mockImplementation((name, ...args) => {
      if (name === 'noveltea_room_viewport_semantics')
        return JSON.stringify({
          candidates: selection,
          defaultIndex: 0,
          resizeCorner: state.corner,
        });
      if (name === 'noveltea_room_viewport_gesture') {
        const request = JSON.parse((args[2] as string[])[4]!);
        requests.push(request);
        if (request.action === 'release')
          return JSON.stringify(
            state.corner
              ? { kind: 'resize', bounds: { x: 0.1, y: 0.1, width: 0.3, height: 0.4 } }
              : { kind: 'translate', delta: { x: 0.2, y: 0.1 } },
          );
        return 'true';
      }
      return 1;
    });
    h.api.setStageEditConfiguration(config);
    const input = (kind: string, point = [0.4, 0.4]) =>
      h.api.applyStageHostInput({
        version: 1,
        type: 'stage-viewport-input',
        kind,
        point,
        configurationId: config.configurationId,
        routeId: config.routeId,
        pointerId: 2,
        button: 0,
        buttons: kind === 'up' ? 0 : 1,
      });
    h.ccall.mockClear();
    input('down');
    input('move', [0.6, 0.5]);
    input('move', [0.7, 0.5]);
    input('up', [0.7, 0.5]);
    expect(requests.map((r) => r.action)).toEqual([
      'configure',
      'select',
      'begin',
      'update',
      'update',
      'release',
    ]);
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual([
      'selection',
      'begin',
      'release',
    ]);
    expect(h.send).toHaveBeenLastCalledWith(
      expect.objectContaining({
        type: 'room-viewport-semantic',
        phase: 'release',
        intent: { kind: 'translate', delta: { x: 0.2, y: 0.1 } },
      }),
    );
    expect(h.ccall.mock.calls.every(([name]) => name.startsWith('noveltea_room_'))).toBe(true);
    input('down');
    input('move', [0.9, 0.9]);
    input('up', [0.9, 0.9]);
    expect(requests).toHaveLength(10);
    expect(requests.filter((r) => r.action === 'begin').map((r) => r.id)).toEqual([
      'room-1',
      'room-2',
    ]);
    input('down');
    input('move', [0.8, 0.8]);
    input('cancel');
    expect(requests.at(-1)?.action).toBe('cancel');
    state.corner = 'se';
    input('down');
    input('move', [0.6, 0.6]);
    input('up', [0.6, 0.6]);
    expect(requests.findLast((r) => r.action === 'begin')).toMatchObject({
      corner: 'se',
      selection,
    });
    expect(h.send).toHaveBeenLastCalledWith(
      expect.objectContaining({
        phase: 'release',
        intent: { kind: 'resize', bounds: { x: 0.1, y: 0.1, width: 0.3, height: 0.4 } },
      }),
    );
    h.api.setStageEditConfiguration(null);
    expect(requests.at(-1)?.action).toBe('deconfigure');
  });
  it('supports Room semantic wheel zoom, Space/middle pan, Fit, live marquee, drop projection, and selection sync', () => {
    const h = harness('room');
    const config = {
      configurationId: 'room-nav',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      ownerKind: 'room-preview',
      nodePath: [],
      tool: 'select',
      hostInput: true,
      roomSemantics: true,
      roomSelection: [],
    };
    const requests: Record<string, unknown>[] = [];
    h.ccall.mockImplementation((name, ...args) => {
      if (name === 'noveltea_room_viewport_semantics')
        return JSON.stringify({
          candidates: [{ kind: 'anchor', id: 'focus' }],
          defaultIndex: null,
          point: [0.35, 0.65],
        });
      if (name === 'noveltea_room_viewport_gesture') {
        const request = JSON.parse((args[2] as string[])[4]!);
        requests.push(request);
        if (request.action === 'camera')
          return JSON.stringify({ zoom: request.mode === 'reset' ? 1 : 1.5 });
        return 'true';
      }
      return 1;
    });
    h.api.setStageEditConfiguration(config);
    const base = {
      version: 1,
      type: 'stage-viewport-input',
      configurationId: config.configurationId,
      routeId: config.routeId,
    };
    h.api.applyStageHostInput({ ...base, kind: 'wheel', point: [0.5, 0.5], delta: -120 });
    expect(requests.at(-1)).toMatchObject({ action: 'camera', mode: 'zoom', x: 0.5, y: 0.5 });
    expect(h.send).toHaveBeenLastCalledWith(
      expect.objectContaining({ type: 'room-viewport-semantic', phase: 'camera', zoom: 1.5 }),
    );
    h.api.applyStageHostInput({
      ...base,
      kind: 'down',
      point: [0.5, 0.5],
      pointerId: 3,
      button: 1,
      buttons: 4,
    });
    h.api.applyStageHostInput({
      ...base,
      kind: 'move',
      point: [0.75, 0.625],
      pointerId: 3,
      button: 1,
      buttons: 4,
    });
    h.api.applyStageHostInput({
      ...base,
      kind: 'up',
      point: [0.75, 0.625],
      pointerId: 3,
      button: 1,
      buttons: 0,
    });
    expect(requests.at(-1)).toMatchObject({ action: 'camera', mode: 'pan', dx: 25, dy: 12.5 });
    h.api.applyStageHostInput({ ...base, kind: 'room-fit' });
    expect(requests.at(-1)).toMatchObject({ action: 'camera', mode: 'reset' });
    expect(h.send).toHaveBeenLastCalledWith(
      expect.objectContaining({ type: 'room-viewport-semantic', phase: 'camera', zoom: 1 }),
    );
    // Live marquee drag draws native marquee box and selects matching targets on release.
    h.api.applyStageHostInput({
      ...base,
      kind: 'down',
      point: [0.1, 0.1],
      pointerId: 4,
      button: 0,
      buttons: 1,
    });
    h.api.applyStageHostInput({
      ...base,
      kind: 'move',
      point: [0.4, 0.4],
      pointerId: 4,
      button: 0,
      buttons: 1,
    });
    h.api.applyStageHostInput({
      ...base,
      kind: 'up',
      point: [0.4, 0.4],
      pointerId: 4,
      button: 0,
      buttons: 0,
    });
    expect(requests.filter((r) => r.action === 'marquee').map((r) => r.mode)).toEqual([
      'begin',
      'update',
      'end',
    ]);
    expect(h.send).toHaveBeenLastCalledWith(
      expect.objectContaining({
        type: 'room-viewport-semantic',
        phase: 'selection',
        selection: [{ kind: 'anchor', id: 'focus' }],
      }),
    );
    // Drop uses native Room normalized-point projection.
    h.api.applyStageHostInput({
      ...base,
      kind: 'drop',
      point: [0.2, 0.3],
      record: { projectInstanceId: 'project', collection: 'characters', id: 'hero' },
    });
    expect(h.send).toHaveBeenLastCalledWith(
      expect.objectContaining({
        type: 'stage-viewport-drop',
        point: [0.35, 0.65],
        record: { projectInstanceId: 'project', collection: 'characters', id: 'hero' },
      }),
    );
    // Selection sync updates native overlay without tearing down the lease.
    h.api.applyStageHostInput({
      ...base,
      kind: 'room-select',
      selection: [{ kind: 'placement', id: 'seat' }],
    });
    expect(requests.at(-1)).toEqual({
      action: 'select',
      selection: [{ kind: 'placement', id: 'seat' }],
    });
  });
  it('routes Room click and double-click to read-only native mount picking', () => {
    const h = harness('room');
    const config = {
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      ownerKind: 'room-preview',
      nodePath: [],
      tool: 'select',
      hostInput: true,
    };
    const mount = { slotId: 'front', stageId: 'shared', compositionId: 'panel' };
    h.ccall.mockImplementation((name) =>
      name === 'noveltea_room_viewport_pick' ? JSON.stringify(mount) : 1,
    );
    h.api.setStageEditConfiguration(config);
    h.ccall.mockClear();
    const input = (kind: string, point = [0.5, 0.5]) => ({
      version: 1,
      type: 'stage-viewport-input',
      configurationId: config.configurationId,
      routeId: config.routeId,
      kind,
      point,
      pointerId: 2,
      button: 0,
      buttons: kind === 'up' ? 0 : 1,
    });
    const click = () => {
      h.api.applyStageHostInput(input('down'));
      h.api.applyStageHostInput(input('up'));
    };
    click();
    expect(h.send).toHaveBeenLastCalledWith(
      expect.objectContaining({
        type: 'room-viewport-selection',
        mount,
        open: false,
        revision: config.revision,
      }),
    );
    h.advance(100);
    click();
    expect(h.send).toHaveBeenLastCalledWith(expect.objectContaining({ mount, open: true }));
    // Room-owned semantic target takes priority over mounted Stage slots.
    h.ccall.mockImplementation((name) =>
      name === 'noveltea_room_viewport_pick'
        ? JSON.stringify({ target: { kind: 'hotspot', id: 'door' } })
        : 1,
    );
    click();
    expect(h.send).toHaveBeenLastCalledWith(
      expect.objectContaining({
        type: 'room-viewport-selection',
        mount: null,
        target: { kind: 'hotspot', id: 'door' },
        open: false,
      }),
    );
    expect(h.ccall.mock.calls.map(([name]) => name)).toEqual([
      'noveltea_room_viewport_pick',
      'noveltea_room_viewport_pick',
      'noveltea_room_viewport_pick',
    ]);
    h.send.mockClear();
    h.api.applyStageHostInput(input('down'));
    h.api.applyStageHostInput(input('move', [0.8, 0.8]));
    h.api.applyStageHostInput(input('up', [0.8, 0.8]));
    h.api.applyStageHostInput({ ...input('down'), routeId: 'old' });
    h.api.applyStageHostInput(input('up'));
    h.api.applyStageHostInput(input('drop'));
    h.api.applyStageHostInput(input('wheel'));
    expect(h.send).not.toHaveBeenCalled();
    expect(h.ccall.mock.calls.map(([name]) => name)).toEqual([
      'noveltea_room_viewport_pick',
      'noveltea_room_viewport_pick',
      'noveltea_room_viewport_pick',
    ]);
    expect(() => h.api.setStageEditConfiguration({ ...config, tool: 'move' })).toThrow();
  });
  it('forwards orientation and reports native Local fallback on gesture admission', () => {
    const h = harness();
    h.api.setStageEditConfiguration({
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      nodePath: ['sprite'],
      space: 'world-3d',
      tool: 'rotate',
      orientation: 'world',
    });
    expect(h.ccall.mock.calls.find(([name]) => name.endsWith('_configure'))?.[3]).toEqual(
      expect.arrayContaining(['world']),
    );
    h.ccall.mockImplementation((name) => (name.endsWith('_begin') ? 3 : 1));
    h.api.stagePointerDown(h.event());
    expect(h.send).toHaveBeenCalledWith(
      expect.objectContaining({
        phase: 'begin',
        localFallback: true,
      }),
    );
  });
  it('forwards the snap contract and never falls back to a single-node gesture after group rejection', () => {
    const h = harness();
    const snap = { enabled: true, moveStep: 0.25, rotateStepDeg: 15, scaleStep: 0.1 };
    const config = {
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      nodePath: ['sprite'],
      selectionPaths: [['other'], ['sprite']],
      space: 'world-3d',
      tool: 'rotate',
      axis: 'z',
      hostInput: true,
      snap,
    };
    h.api.setStageEditConfiguration(config);
    expect(h.ccall.mock.calls.find(([name]) => name.endsWith('_configure'))?.[3]).toEqual(
      expect.arrayContaining([JSON.stringify(snap)]),
    );
    expect(() =>
      h.api.setStageEditConfiguration({
        ...config,
        snap: { ...snap, scaleStep: 0 },
      }),
    ).toThrow('Invalid Stage snap settings.');
    h.ccall.mockImplementation((name) => {
      if (name.endsWith('_begin_group')) return 0;
      if (name.endsWith('_pick')) return '["sprite"]';
      if (name.endsWith('_begin')) return 1;
      return undefined;
    });
    h.api.stagePointerDown(h.event());
    expect(h.ccall).toHaveBeenCalledWith(
      'noveltea_viewport_edit_begin_group',
      'number',
      ['number', 'number', 'string', 'number'],
      [0.5, 0.5, 'free', 0],
    );
    expect(h.ccall.mock.calls.some(([name]) => name === 'noveltea_viewport_edit_begin')).toBe(
      false,
    );
    expect(h.send).not.toHaveBeenCalled();
  });
  it('clears unproven releases only after a changed full document is published', () => {
    const h = harness();
    h.configure();
    const release = () => {
      h.api.stagePointerDown(h.event());
      h.api.stagePointerUp({ ...h.event(), clientX: 70 });
    };
    release();
    release();
    expect(h.api.releasedIds()).toEqual(['1', '2']);
    h.ccall.mockClear();
    // A same-revision replay must retain the released suffix.
    expect(h.api.rebaseStageEditConfiguration('sha256:' + 'a'.repeat(64))).toBe(true);
    expect(h.api.releasedIds()).toEqual(['1', '2']);
    expect(h.ccall.mock.calls.some(([name]) => name.endsWith('_clear'))).toBe(false);
    // Recognized retirement consumes only the acknowledged prefix.
    expect(h.api.rebaseStageEditConfiguration('sha256:' + 'b'.repeat(64), ['1'])).toBe(true);
    expect(h.api.releasedIds()).toEqual(['2']);
    expect(h.ccall.mock.calls.some(([name]) => name.endsWith('_clear'))).toBe(false);
    // An unrelated changed document must clear the suffix before rebinding.
    h.ccall.mockClear();
    expect(h.api.rebaseStageEditConfiguration('sha256:' + 'c'.repeat(64), ['unknown'])).toBe(true);
    expect(h.api.releasedIds()).toEqual([]);
    expect(h.ccall.mock.calls.map(([name]) => name)).toEqual([
      'noveltea_viewport_edit_cancel',
      'noveltea_viewport_edit_clear',
      'noveltea_viewport_edit_rebase',
    ]);
    expect(h.ccall.mock.lastCall?.[3]).toEqual([
      'project',
      'hall',
      'sha256:' + 'c'.repeat(64),
      '[]',
      'lease',
    ]);
  });

  it('forwards only valid scoped hover samples and emits a closed cursor reply', () => {
    const h = harness();
    h.configure(true);
    h.ccall.mockReturnValue('grab');
    const input = {
      version: 1,
      type: 'stage-viewport-input',
      kind: 'hover',
      configurationId: 'config',
      routeId: 'lease',
      point: [0.25, 0.75],
      hoverEpoch: 4,
      shiftKey: false,
      ctrlKey: false,
      altKey: false,
      metaKey: false,
      spaceKey: true,
    };
    h.ccall.mockClear();
    for (const bad of [
      { ...input, routeId: 'old' },
      { ...input, configurationId: 'old' },
      { ...input, point: [NaN, 0] },
      { ...input, point: [-0.1, 1] },
      { ...input, hoverEpoch: 0 },
      { ...input, hoverEpoch: 1.5 },
      { ...input, shiftKey: 'yes' },
    ])
      h.api.applyStageHostInput(bad);
    expect(h.ccall).not.toHaveBeenCalled();
    expect(h.send).not.toHaveBeenCalled();
    h.api.applyStageHostInput(input);
    expect(h.ccall).toHaveBeenLastCalledWith(
      'noveltea_viewport_edit_hover',
      'string',
      ['number', 'number', 'number'],
      [0.25, 0.75, 16],
    );
    expect(h.send).toHaveBeenLastCalledWith({
      version: 1,
      type: 'stage-viewport-hover',
      configurationId: 'config',
      routeId: 'lease',
      hoverEpoch: 4,
      cursor: 'grab',
    });
    h.send.mockClear();
    h.ccall.mockReturnValue('url(unsafe)');
    h.api.applyStageHostInput({ ...input, hoverEpoch: 5 });
    expect(h.send).not.toHaveBeenCalled();
    h.api.applyStageHostInput({ ...input, kind: 'hover-clear', routeId: 'stale' });
    expect(h.ccall).not.toHaveBeenLastCalledWith(
      'noveltea_viewport_edit_hover',
      'string',
      ['number', 'number', 'number'],
      [-1, -1, 0],
    );
    h.api.applyStageHostInput({ ...input, kind: 'hover-clear' });
    expect(h.ccall).toHaveBeenLastCalledWith(
      'noveltea_viewport_edit_hover',
      'string',
      ['number', 'number', 'number'],
      [-1, -1, 0],
    );
  });
  it('routes Shift toggle, marquee, grouped release, and the next bounds gesture through native exports', () => {
    const h = harness();
    h.configure(true);
    const group = {
      kind: 'group',
      transforms: [
        { nodePath: ['sprite'], transform: { position: [10, 20, 0] } },
        { nodePath: ['other'], transform: { position: [30, 40, 0] } },
      ],
    };
    const bounds = { kind: 'bounds', bounds: { x: 0, y: 0, width: 50, height: 30 } };
    let picked: string[] = ['other'];
    let resizing = false;
    let groupAdmitted = true;
    h.ccall.mockImplementation((name, ...args) => {
      if (name.endsWith('_pick')) return JSON.stringify(picked);
      if (name.endsWith('_marquee'))
        return (args[2] as unknown[])[0] === 'release' ? '[["sprite"],["other"]]' : '[]';
      if (name.endsWith('_begin_group')) return groupAdmitted && picked.length ? 1 : 0;
      if (name.endsWith('_begin')) return resizing ? 2 : 0;
      if (name.endsWith('_update') || name.endsWith('_release'))
        return JSON.stringify(resizing ? bounds : group);
      return 1;
    });
    const input = (kind: string, point: number[], shiftKey = false, button = 0) => ({
      version: 1,
      type: 'stage-viewport-input',
      configurationId: 'config',
      routeId: 'lease',
      kind,
      point,
      pointerId: 2,
      button,
      buttons: kind === 'up' ? 0 : 1,
      shiftKey,
    });
    h.api.applyStageHostInput(input('down', [0.4, 0.4], true));
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({
      type: 'stage-viewport-selection',
      selectionPaths: [['sprite'], ['other']],
    });
    h.api.applyStageHostInput(input('down', [0.4, 0.4], true));
    h.api.applyStageHostInput(input('up', [0.4, 0.4], true));
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({ selectionPaths: [['sprite']] });
    picked = [];
    h.api.applyStageHostInput(input('down', [0.1, 0.1]));
    h.api.applyStageHostInput(input('move', [0.8, 0.9]));
    h.api.applyStageHostInput(input('up', [0.8, 0.9], false, 2));
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({ selectionPaths: [['sprite']] });
    h.api.applyStageHostInput(input('up', [0.8, 0.9]));
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({
      selectionPaths: [['sprite'], ['other']],
    });
    picked = ['sprite'];
    groupAdmitted = false;
    const sent = h.send.mock.calls.length;
    h.api.applyStageHostInput(input('down', [0.4, 0.4]));
    expect(h.send).toHaveBeenCalledTimes(sent);
    groupAdmitted = true;
    h.api.applyStageHostInput(input('down', [0.4, 0.4]));
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({
      phase: 'begin',
      intentKind: 'group',
      nodePaths: [['sprite'], ['other']],
    });
    h.api.applyStageHostInput(input('move', [0.5, 0.5]));
    h.api.applyStageHostInput(input('up', [0.5, 0.5]));
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({ phase: 'release', intent: group });
    picked = ['other'];
    h.api.applyStageHostInput(input('down', [0.4, 0.4], true));
    h.api.applyStageHostInput(input('up', [0.4, 0.4], true));
    resizing = true;
    picked = ['sprite'];
    h.api.applyStageHostInput(input('down', [0.4, 0.4]));
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({ phase: 'begin', intentKind: 'bounds' });
    h.api.applyStageHostInput(input('move', [0.6, 0.6]));
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({ phase: 'update', intent: bounds });
    h.api.applyStageHostInput(input('up', [0.6, 0.6]));
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({ phase: 'release', intent: bounds });
    // Neither release required a configuration update or acknowledgement.
    expect(h.ccall.mock.calls.filter(([name]) => name.endsWith('_configure'))).toHaveLength(1);
  });

  it('passes live Shift and Alt resize constraints through movement and release', () => {
    const h = harness();
    h.configure(true);
    const bounds = { kind: 'bounds', bounds: { x: 0, y: 0, width: 50, height: 30 } };
    h.ccall.mockImplementation((name) => {
      if (name.endsWith('_pick')) return '["sprite"]';
      if (name.endsWith('_begin')) return 2;
      if (name.endsWith('_update') || name.endsWith('_release')) return JSON.stringify(bounds);
      return 1;
    });
    const input = (kind: string, point: number[], shiftKey: boolean, altKey: boolean) => ({
      version: 1,
      type: 'stage-viewport-input',
      configurationId: 'config',
      routeId: 'lease',
      kind,
      point,
      pointerId: 2,
      button: 0,
      buttons: kind === 'up' ? 0 : 1,
      shiftKey,
      altKey,
    });
    h.api.applyStageHostInput(input('down', [0.4, 0.4], true, false));
    h.api.applyStageHostInput(input('move', [0.6, 0.6], true, false));
    h.api.applyStageHostInput(input('move', [0.6, 0.6], true, true));
    h.api.applyStageHostInput(input('up', [0.6, 0.6], false, true));
    expect(
      h.ccall.mock.calls.filter(([name]) => name.endsWith('_update')).map((call) => call[3]),
    ).toEqual([
      [0.6, 0.6, 1],
      [0.6, 0.6, 3],
    ]);
    expect(h.ccall).toHaveBeenCalledWith(
      'noveltea_viewport_edit_release',
      'string',
      ['number', 'number', 'string', 'number'],
      [0.6, 0.6, '1', 2],
    );
    expect(h.send.mock.calls.at(-1)?.[0]).toMatchObject({ phase: 'release', intent: bounds });
  });

  it('projects Canvas record drops in native code and rejects stale or unprojectable input', () => {
    const h = harness();
    h.configure(true);
    h.ccall.mockImplementation((name) =>
      name === 'noveltea_viewport_project_canvas_point' ? '[125.5,-20]' : 1,
    );
    const drop = {
      type: 'stage-viewport-input',
      version: 1,
      routeId: 'lease',
      configurationId: 'config',
      kind: 'drop',
      point: [0.2, 0.4],
      record: { collection: 'assets', id: 'sprite', projectInstanceId: 'project' },
    };
    h.api.applyStageHostInput({ ...drop, routeId: 'stale' });
    h.api.applyStageHostInput({ ...drop, record: { ...drop.record, projectInstanceId: 'wrong' } });
    expect(h.send).not.toHaveBeenCalled();
    h.api.applyStageHostInput(drop);
    expect(h.ccall).toHaveBeenCalledWith(
      'noveltea_viewport_project_canvas_point',
      'string',
      ['number', 'number'],
      [0.2, 0.4],
    );
    expect(h.send).toHaveBeenCalledWith({
      version: 1,
      type: 'stage-viewport-drop',
      configurationId: 'config',
      routeId: 'lease',
      revision: 'sha256:' + 'a'.repeat(64),
      record: drop.record,
      point: [125.5, -20],
    });
    h.ccall.mockReturnValue('');
    h.api.applyStageHostInput(drop);
    expect(h.send).toHaveBeenCalledTimes(1);
  });

  it('acknowledges a native transform delta without staging resources or cancelling a newer drag', () => {
    const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
    const start = widget.indexOf('function applyStageTransformDelta(');
    const end = widget.indexOf('async function applyPreviewDocument(', start);
    const send = vi.fn();
    const ccall = vi.fn((_name: string, ..._args: unknown[]) => 1);
    const base = 'sha256:' + 'a'.repeat(64);
    const next = 'sha256:' + 'b'.repeat(64);
    const context = vm.createContext({
      send,
      Module: { ccall },
      TextEncoder,
      protocolVersion: 1,
      nativeHostGeneration: 3,
      focusedApplySequence: 5,
      focusedProjectInstanceId: 'project',
      focusedResourceStageGeneration: 7,
      focusedStagingControllers: new Map([['delta', { signal: { aborted: false } }]]),
      focusedDocumentLimits: { maxRequestBytes: 10000 },
      validateFocusedWireValue: vi.fn(),
      nativeExportAvailable: () => true,
      releaseFocusedStagingController: vi.fn(),
      rejectSupersededFocusedCommand: vi.fn(),
      stageDrag: { dragId: 'active' },
      stageReleasedIds: ['older', 'newer'],
      stageEditConfiguration: { projectInstanceId: 'project', recordId: 'hall', revision: base },
    });
    vm.runInContext(widget.slice(start, end), context);
    const message = {
      requestId: 'delta',
      applySequence: 5,
      delta: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: base,
        nextRevision: next,
        retiredOverlayIds: ['older'],
        transforms: [
          {
            nodeAddress: { compositionInstances: [], terminal: ['sprite'] },
            transform: { position: [5, 6, 0] },
          },
        ],
      },
    };
    context.applyStageTransformDelta(message);
    expect(ccall).toHaveBeenCalledTimes(1);
    expect(ccall.mock.calls[0]?.[0]).toBe('noveltea_preview_apply_stage_transform_delta');
    expect(send.mock.calls[0]?.[0]).toMatchObject({
      type: 'focused-document-applied',
      requestId: 'delta',
      hostGeneration: 3,
      applySequence: 5,
      result: { disposition: 'applied', revision: next, resourceStageGeneration: 7 },
    });
    expect(context.stageDrag.dragId).toBe('active');
    expect(context.stageReleasedIds).toEqual(['newer']);
    expect(context.stageEditConfiguration.revision).toBe(next);
    ccall.mockReturnValue(0);
    send.mockClear();
    context.applyStageTransformDelta(message);
    expect(send).toHaveBeenCalledTimes(1);
    expect(send.mock.calls[0]?.[0]).toMatchObject({
      type: 'command-result',
      ok: false,
      errorCode: 'focused-preview.delta-rejected',
    });
    expect(context.stageDrag.dragId).toBe('active');
  });

  it('samples parent-owned input without ever capturing the pointer in the iframe', () => {
    const h = harness();
    h.configure(true);
    const input = (kind: string, point: number[], button = 0, buttons = 1, shiftKey = false) => ({
      version: 1,
      type: 'stage-viewport-input',
      configurationId: 'config',
      routeId: 'lease',
      kind,
      point,
      pointerId: 2,
      button,
      buttons,
      shiftKey,
    });
    h.api.applyStageHostInput(input('down', [0.5, 0.5]));
    h.api.applyStageHostInput({ ...input('move', [0.6, 0.5]), routeId: 'stale-lease' });
    h.api.applyStageHostInput(input('move', [0.7, 0.6]));
    expect(h.capture.size).toBe(0);
    expect(h.ccall).toHaveBeenCalledWith(
      'noveltea_viewport_edit_update',
      'string',
      ['number', 'number', 'number'],
      [0.7, 0.6, 0],
    );
    expect(h.ccall.mock.calls.filter(([name]) => name.endsWith('_update'))).toHaveLength(1);
    h.api.applyStageHostInput(input('up', [0.7, 0.6], 0, 0));
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual(['begin', 'update', 'release']);
    h.api.cancelStageDrag(false);
    h.api.applyStageHostInput(input('down', [0.5, 0.5], 2, 2));
    h.api.applyStageHostInput(input('move', [0.6, 0.5], -1, 2));
    h.api.applyStageHostInput(input('up', [0.6, 0.5], 2, 0));
    h.api.applyStageHostInput(input('down', [0.5, 0.5], 2, 2, true));
    h.api.applyStageHostInput(input('move', [0.6, 0.6], -1, 2, true));
    h.api.applyStageHostInput({ ...input('fly', [0.6, 0.6]), delta: [0, 0, -1] });
    h.api.applyStageHostInput(input('up', [0.6, 0.6], 2, 0, true));
    expect(
      h.ccall.mock.calls
        .filter(([name]) => name.endsWith('_camera'))
        .map((call) => (call[3] as unknown[])[0]),
    ).toEqual(['stop-zoom', 'stop-zoom', 'orbit', 'stop-zoom', 'look', 'fly']);
    expect(h.capture.size).toBe(0);
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual(['begin', 'update', 'release']);
  });
  it('picks an unselected writable node and immediately begins its gesture', () => {
    const h = harness();
    h.configure();
    h.ccall.mockImplementation((name, ...args: unknown[]) => {
      if (name.endsWith('_begin')) return (args[2] as unknown[])[3] === '["other"]' ? 1 : 0;
      if (name.endsWith('_pick')) return '["other"]';
      if (name.endsWith('_update') || name.endsWith('_release')) return '{"position":[30,40,0]}';
      return 1;
    });
    h.api.stagePointerDown(h.event());
    expect(h.send.mock.calls[0]?.[0]).toMatchObject({ phase: 'begin', nodePath: ['other'] });
    h.api.stagePointerMove({ ...h.event(), clientX: 60 });
    h.api.stagePointerUp({ ...h.event(), clientX: 60 });
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual(['begin', 'update', 'release']);
  });

  it('selects Composition children without starting a writable gesture', () => {
    const h = harness();
    h.configure();
    h.ccall.mockImplementation((name) => {
      if (name.endsWith('_begin')) return 0;
      if (name.endsWith('_pick')) return '["instance","composition:","child"]';
      return 1;
    });
    h.api.stagePointerDown(h.event());
    expect(h.send.mock.calls[0]?.[0]).toMatchObject({
      type: 'stage-viewport-selection',
      selectionPath: ['instance', 'composition:', 'child'],
    });
    // Native admission distinguishes an exposed handle from a private node.
    expect(h.ccall.mock.calls.filter(([name]) => name.endsWith('_begin'))).toHaveLength(2);
    expect(h.capture.size).toBe(0);
  });
  it('routes a native-admitted exposed Composition input handle as a qualified single-node gesture', () => {
    const h = harness();
    h.configure();
    h.ccall.mockImplementation((name, ...args: unknown[]) => {
      if (name.endsWith('_begin'))
        return (args[2] as unknown[])[3] === '["instance","composition:","child"]' ? 1 : 0;
      if (name.endsWith('_pick')) return '["instance","composition:","child"]';
      if (name.endsWith('_update') || name.endsWith('_release')) return '{"position":[30,40,0]}';
      return 1;
    });
    h.api.stagePointerDown(h.event());
    expect(h.send.mock.calls[0]?.[0]).toMatchObject({
      phase: 'begin',
      nodePath: ['instance', 'composition:', 'child'],
    });
    h.api.stagePointerMove({ ...h.event(), clientX: 60 });
    h.api.stagePointerUp({ ...h.event(), clientX: 60 });
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual(['begin', 'update', 'release']);
  });
  it('recovers a transient capture loss only while the same pointer remains pressed', () => {
    const h = harness();
    h.configure();
    h.api.stagePointerDown(h.event());
    h.capture.delete(2);
    h.api.stageLostPointerCapture({ pointerId: 2, buttons: 1 });
    expect(h.capture.has(2)).toBe(true);
    h.api.stagePointerMove({ ...h.event(), clientX: 60 });
    h.api.stageLostPointerCapture({ pointerId: 3, buttons: 0 });
    h.api.stagePointerUp({ ...h.event(), clientX: 60 });
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual(['begin', 'update', 'release']);
    h.api.cancelStageDrag(false);
    h.api.stagePointerDown(h.event());
    h.capture.delete(2);
    h.api.stageLostPointerCapture({ pointerId: 2, buttons: 0 });
    expect(h.send.mock.calls.at(-1)?.[0].phase).toBe('cancel');
  });

  it('uses captured screen displacement even if Chromium retargets client coordinates to the parent', () => {
    const h = harness();
    h.configure();
    h.api.stagePointerDown({ ...h.event(), screenX: 600, screenY: 300 });
    h.api.stagePointerMove({
      ...h.event(),
      clientX: 570,
      clientY: 270,
      screenX: 620,
      screenY: 310,
    });
    h.api.stagePointerUp({ ...h.event(), clientX: 590, clientY: 280, screenX: 640, screenY: 320 });
    expect(h.ccall).toHaveBeenCalledWith(
      'noveltea_viewport_edit_update',
      'string',
      ['number', 'number', 'number'],
      [0.7, 0.6, 0],
    );
    expect(h.ccall).toHaveBeenCalledWith(
      'noveltea_viewport_edit_release',
      'string',
      ['number', 'number', 'string', 'number'],
      [0.9, 0.7, '1', 0],
    );
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual(['begin', 'update', 'release']);
  });

  it('keeps moves local, throttles readouts, and sends exactly one correlated release', () => {
    const h = harness();
    const preview = h.event();
    h.api.stagePointerDown(preview);
    expect(preview.preventDefault).not.toHaveBeenCalled();
    h.configure();
    const edit = h.event();
    h.api.stagePointerDown(edit);
    expect(edit.preventDefault).toHaveBeenCalled();
    h.api.stagePointerMove({ ...h.event(), clientX: 60 });
    h.advance(10);
    h.api.stagePointerMove({ ...h.event(), clientX: 65 });
    h.advance(50);
    h.api.stagePointerMove({ ...h.event(), clientX: 70 });
    h.api.stagePointerUp({ ...h.event(), clientX: 70 });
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

  it('uses local movement when a remote compositor reports stationary screen coordinates', () => {
    const h = harness();
    h.configure();
    h.api.stagePointerDown({ ...h.event(), screenX: 0, screenY: 0 });
    h.api.stagePointerMove({ ...h.event(), clientX: 65, clientY: 60, screenX: 0, screenY: 0 });
    expect(h.ccall).toHaveBeenCalledWith(
      'noveltea_viewport_edit_update',
      'string',
      ['number', 'number', 'number'],
      [0.65, 0.6, 0],
    );
    h.api.stagePointerUp({ ...h.event(), clientX: 65, clientY: 60, screenX: 0, screenY: 0 });
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual(['begin', 'update', 'release']);
  });

  it('keeps a click-only selection without issuing a transform release', () => {
    const h = harness();
    h.configure();
    h.api.stagePointerDown(h.event());
    h.api.stagePointerUp(h.event());
    expect(h.send.mock.calls.map(([event]) => event.phase)).toEqual(['begin', 'cancel']);
    expect(h.ccall.mock.calls.filter(([name]) => name.endsWith('_release'))).toHaveLength(0);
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

  it('accumulates wheel input natively and interrupts zoom before a captured camera gesture', () => {
    const h = harness();
    h.configure(true);
    const wheel = (delta: number) =>
      h.api.applyStageHostInput({
        version: 1,
        type: 'stage-viewport-input',
        configurationId: 'config',
        routeId: 'lease',
        kind: 'wheel',
        point: [0.5, 0.5],
        delta,
      });
    h.ccall.mockClear();
    for (const delta of [-4, -6, 2]) expect(wheel(delta)).toBe(true);
    const actions = () =>
      h.ccall.mock.calls.filter(([name]) => name.endsWith('_camera')).map((call) => call[3]);
    expect(actions()).toEqual([
      ['zoom', 0.5, 0.5, 0, 0, 0.008],
      ['zoom', 0.5, 0.5, 0, 0, 0.012],
      ['zoom', 0.5, 0.5, 0, 0, -0.004],
    ]);
    h.api.stagePointerDown({ ...h.event(), button: 1 });
    expect((actions().at(-1) as unknown[])[0]).toBe('stop-zoom');
    const count = actions().length;
    expect(wheel(-120)).toBe(true);
    expect(actions()).toHaveLength(count);
    h.api.stagePointerUp({ ...h.event(), button: 1 });
    expect(h.send).not.toHaveBeenCalled();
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
