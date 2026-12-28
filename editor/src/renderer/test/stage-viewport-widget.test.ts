import { effectiveViewportShortcutBindings } from '../../shared/preview-protocol';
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
  // Native camera thumbnails only consume input inside their own surface.
  // Ordinary gesture stubs must not accidentally claim every click by
  // returning a generic success code for this independent export.
  const cameraPreviewInput = vi.fn<(...args: unknown[]) => number>(() => 0);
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
    Module: {
      ccall: (name: string, ...args: unknown[]) =>
        name === 'noveltea_viewport_camera_preview_input'
          ? cameraPreviewInput(...args)
          : ccall(name, ...args),
    },
    runtimeReady: true,
    nativeExportAvailable: () => true,
    protocolVersion: 1,
    previewActivityActive: true,
    previewActivityVisible: true,
    previewMode,
    focusedPendingRequests,
    focusedApplySequence: 0,
    replayActiveStageTransientPatch: vi.fn(),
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
      '\nthis.api = { setStageEditConfiguration, applyStageViewportInspection, publishStageInspectionIfChanged, rebaseStageEditConfiguration, stagePointerDown, stagePointerMove, stagePointerUp, cancelStageDrag, stageLostPointerCapture, applyStageHostInput, releasedIds: () => [...stageReleasedIds], previewMode: () => previewMode, completeFocusedDocument: (completion, message = {}) => { focusedApplySequence = completion.applySequence; focusedPendingRequests.set(completion.requestId, { message, document: {} }); bridge.focusedDocumentApplied(completion); } };',
    context,
  );
  const api = context.api as {
    setStageEditConfiguration(configuration: unknown): void;
    applyStageViewportInspection(message: unknown): void;
    publishStageInspectionIfChanged(): void;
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
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      hostInput,
    });
  return {
    api,
    send,
    ccall,
    cameraPreviewInput,
    capture,
    event,
    configure,
    advance: (ms: number) => {
      now += ms;
    },
  };
}

describe('Stage viewport widget gesture transport', () => {
  it('picks a reference on pointer down without starting a transform or marquee', () => {
    const h = harness();
    h.api.setStageEditConfiguration({
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      nodePath: [],
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      selectionPath: [],
      tool: 'select',
      pickOnly: true,
    });
    h.ccall.mockImplementation((name) => (name.endsWith('_pick') ? '["target"]' : 1));
    h.ccall.mockClear();
    h.api.stagePointerDown(h.event());
    expect(h.send.mock.calls[0]?.[0]).toMatchObject({
      type: 'stage-viewport-selection',
      selectionPath: ['target'],
    });
    expect(
      h.ccall.mock.calls.some(
        ([name]) =>
          name.endsWith('_begin') || name.endsWith('_marquee') || name.endsWith('_set_selection'),
      ),
    ).toBe(false);
    expect(h.capture.size).toBe(0);
    h.api.stagePointerUp(h.event());
    expect(h.send).toHaveBeenCalledTimes(1);
  });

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
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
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
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      tool: 'select',
      hostInput: true,
    };
    h.ccall.mockImplementation((name) => (name === 'noveltea_room_viewport_pick' ? 'null' : 1));
    // Before focused Room publication, the widget is still in runtime mode.
    expect(() => h.api.setStageEditConfiguration(mountConfig)).toThrow(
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
    expect(() => h.api.setStageEditConfiguration(semanticConfig)).toThrow(
      'Retired Room viewport configuration.',
    );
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
    expect(() => h.api.setStageEditConfiguration(mountConfig)).toThrow(
      'Invalid read-only Room viewport configuration.',
    );
  });
  it('revokes mount picking on a new Room publication until a matching lease is admitted', () => {
    const h = harness('room');
    const config = {
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      ownerKind: 'room-preview',
      nodePath: [],
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      tool: 'select',
      hostInput: true,
    };
    h.ccall.mockImplementation((name) => (name === 'noveltea_room_viewport_pick' ? 'null' : 1));
    h.api.setStageEditConfiguration(config);
    expect(h.api.rebaseStageEditConfiguration(config.revision, undefined, 'unchanged')).toBe(true);
    h.ccall.mockClear();
    h.send.mockClear();
    const input = {
      version: 1,
      type: 'stage-viewport-input',
      configurationId: config.configurationId,
      routeId: config.routeId,
      pointerId: 2,
      button: 0,
      point: [0.5, 0.5],
    };
    h.api.applyStageHostInput({ ...input, kind: 'down', buttons: 1 });
    h.api.applyStageHostInput({ ...input, kind: 'up', buttons: 0 });
    expect(h.ccall).not.toHaveBeenCalled();
    expect(h.send).not.toHaveBeenCalled();
    const next = { ...config, configurationId: 'new-config', revision: 'sha256:' + 'b'.repeat(64) };
    h.api.setStageEditConfiguration(next);
    h.api.applyStageHostInput({
      ...input,
      configurationId: next.configurationId,
      kind: 'down',
      buttons: 1,
    });
    h.api.applyStageHostInput({
      ...input,
      configurationId: next.configurationId,
      kind: 'up',
      buttons: 0,
    });
    expect(h.send).toHaveBeenLastCalledWith(
      expect.objectContaining({
        type: 'room-viewport-selection',
        revision: next.revision,
        mount: null,
        open: false,
      }),
    );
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
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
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
    // The retired semantic-target response is rejected rather than routed.
    h.ccall.mockImplementation((name) =>
      name === 'noveltea_room_viewport_pick'
        ? JSON.stringify({ target: { kind: 'hotspot', id: 'door' } })
        : 1,
    );
    h.send.mockClear();
    click();
    expect(h.send).not.toHaveBeenCalled();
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
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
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
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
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

  it('forwards Stage transient patch and clear commands with strict generation fencing', () => {
    const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
    const start = widget.indexOf('function applyStageTransientPatch(');
    const end = widget.indexOf('async function applyPreviewDocument(', start);
    const send = vi.fn();
    const ccall = vi.fn((_name: string, ..._args: unknown[]) => 1);
    const base = 'sha256:' + 'a'.repeat(64);
    const context = vm.createContext({
      send,
      Module: { ccall },
      TextEncoder,
      protocolVersion: 1,
      focusedApplySequence: 5,
      focusedProjectInstanceId: 'project',
      focusedDocumentLimits: { maxRequestBytes: 10000 },
      validateFocusedWireValue: vi.fn(),
      nativeExportAvailable: () => true,
    });
    vm.runInContext(widget.slice(start, end), context);

    context.applyStageTransientPatch({
      requestId: 'patch-1',
      patch: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: base,
        generation: 5,
        requestSeq: 1,
        nodePath: ['avatar'],
        ops: [{ op: 'add', path: '/model/expressionWeights/happy', value: 0.6 }],
      },
    });
    expect(ccall).toHaveBeenCalledTimes(1);
    expect(ccall.mock.calls[0]?.[0]).toBe('noveltea_preview_apply_stage_transient_patch');
    expect(
      JSON.parse(((ccall.mock.calls[0]?.[3] as unknown[] | undefined)?.[0] as string) ?? '{}'),
    ).toMatchObject({
      protocol: 'noveltea.stage-transient-patch',
      protocolVersion: 1,
      projectInstanceId: 'project',
      recordId: 'hall',
      baseRevision: base,
      generation: 5,
      requestSeq: 1,
      nodePath: ['avatar'],
      ops: [{ op: 'add', path: '/model/expressionWeights/happy', value: 0.6 }],
    });
    expect(send).toHaveBeenLastCalledWith({
      version: 1,
      type: 'command-result',
      requestId: 'patch-1',
      ok: true,
    });

    context.clearStageTransientPatch({
      requestId: 'clear-1',
      clear: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: base,
        generation: 5,
        requestSeq: 2,
      },
    });
    expect(ccall).toHaveBeenCalledTimes(2);
    expect(ccall.mock.calls[1]?.[0]).toBe('noveltea_preview_clear_stage_transient_patch');
    expect(
      JSON.parse(((ccall.mock.calls[1]?.[3] as unknown[] | undefined)?.[0] as string) ?? '{}'),
    ).toMatchObject({
      protocol: 'noveltea.stage-transient-clear',
      protocolVersion: 1,
      projectInstanceId: 'project',
      recordId: 'hall',
      baseRevision: base,
      generation: 5,
      requestSeq: 2,
    });
    expect(send).toHaveBeenLastCalledWith({
      version: 1,
      type: 'command-result',
      requestId: 'clear-1',
      ok: true,
    });

    // Stale generation and native rejections throw for command-result error reporting.
    expect(() =>
      context.applyStageTransientPatch({
        requestId: 'stale',
        patch: {
          projectInstanceId: 'project',
          recordId: 'hall',
          baseRevision: base,
          generation: 4,
          requestSeq: 3,
          nodePath: ['avatar'],
          ops: [{ op: 'replace', path: '/light/intensity', value: 1 }],
        },
      }),
    ).toThrow(/stale or invalid/u);
    ccall.mockReturnValue(0);
    expect(() =>
      context.clearStageTransientPatch({
        requestId: 'reject-clear',
        clear: {
          projectInstanceId: 'project',
          recordId: 'hall',
          baseRevision: base,
          generation: 5,
          requestSeq: 3,
        },
      }),
    ).toThrow(/rejected/u);
  });

  it('replays active uncommitted scrubs cleanly, clears racing cancellations, and drops conflicting gizmo /transform scrubs', () => {
    const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
    const start = widget.indexOf('function applyStageTransformDelta(');
    const end = widget.indexOf('async function applyPreviewDocument(', start);
    const send = vi.fn();
    const ccall = vi.fn((_name: string, ..._args: unknown[]) => 1);
    const rev1 = 'sha256:' + 'a'.repeat(64);
    const rev2 = 'sha256:' + 'b'.repeat(64);
    const rev3 = 'sha256:' + 'c'.repeat(64);
    const context = vm.createContext({
      send,
      Module: { ccall },
      TextEncoder,
      protocolVersion: 1,
      nativeHostGeneration: 3,
      focusedApplySequence: 5,
      focusedProjectInstanceId: 'project',
      focusedResourceStageGeneration: 7,
      focusedStagingControllers: new Map(),
      focusedDocumentLimits: { maxRequestBytes: 10000 },
      validateFocusedWireValue: vi.fn(),
      nativeExportAvailable: () => true,
      releaseFocusedStagingController: vi.fn(),
      rejectSupersededFocusedCommand: vi.fn(),
      stageDrag: null,
      stageReleasedIds: ['gizmo-1'],
      stageEditConfiguration: { projectInstanceId: 'project', recordId: 'hall', revision: rev1 },
      activeStageTransientPatch: null,
    });
    vm.runInContext(widget.slice(start, end), context);

    // 1. Active drag replayed onto a newer authoritative apply can still be cleared by a
    // racing clear-stage-transient-patch carrying the drag's original generation.
    context.applyStageTransientPatch({
      requestId: 'p1',
      patch: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: rev1,
        generation: 5,
        requestSeq: 10,
        nodePath: ['avatar'],
        ops: [{ op: 'add', path: '/model/expressionWeights', value: { happy: 0.5 } }],
      },
    });
    context.focusedApplySequence = 6;
    expect(
      context.replayActiveStageTransientPatch({
        disposition: 'applied',
        kind: 'stage-preview',
        projectInstanceId: 'project',
        recordId: 'hall',
        revision: rev2,
        applySequence: 6,
      }),
    ).toBe(true);
    expect(ccall).toHaveBeenLastCalledWith(
      'noveltea_preview_apply_stage_transient_patch',
      'number',
      ['string'],
      [expect.stringContaining(`"baseRevision":"${rev2}"`)],
    );

    ccall.mockClear();
    context.clearStageTransientPatch({
      requestId: 'c1',
      clear: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: rev1,
        generation: 5,
        requestSeq: 11,
      },
    });
    expect(ccall).toHaveBeenCalledTimes(1);
    expect(
      JSON.parse(((ccall.mock.calls[0]?.[3] as unknown[] | undefined)?.[0] as string) ?? '{}'),
    ).toMatchObject({
      protocol: 'noveltea.stage-transient-clear',
      baseRevision: rev2,
      generation: 6,
      requestSeq: 11,
    });
    expect(context.activeStageTransientPatch).toBeNull();

    // 2. markStageTransientCommitted prevents replay on subsequent commits, and ignores stale seqs.
    ccall.mockClear();
    context.applyStageTransientPatch({
      requestId: 'p2',
      patch: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: rev2,
        generation: 6,
        requestSeq: 20,
        nodePath: ['avatar'],
        ops: [{ op: 'add', path: '/model/expressionWeights', value: { happy: 0.9 } }],
      },
    });
    context.markStageTransientCommitted({
      requestId: 'm-stale',
      clear: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: rev2,
        generation: 6,
        requestSeq: 19,
      },
    });
    expect(context.activeStageTransientPatch).not.toBeNull();
    context.markStageTransientCommitted({
      requestId: 'm-current',
      clear: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: rev2,
        generation: 6,
        requestSeq: 20,
      },
    });
    expect(context.activeStageTransientPatch).toBeNull();
    expect(
      context.replayActiveStageTransientPatch({
        disposition: 'applied',
        kind: 'stage-preview',
        projectInstanceId: 'project',
        recordId: 'hall',
        revision: rev3,
        applySequence: 6,
      }),
    ).toBe(false);

    // 3. A retiring viewport gizmo delta clears a conflicting /transform scrub on the same node.
    ccall.mockClear();
    context.applyStageTransientPatch({
      requestId: 'p3',
      patch: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: rev2,
        generation: 6,
        requestSeq: 30,
        nodePath: ['sprite'],
        ops: [{ op: 'replace', path: '/transform/position', value: [1, 2, 0] }],
      },
    });
    ccall.mockClear();
    context.focusedStagingControllers.set('delta-1', { signal: { aborted: false } });
    context.focusedApplySequence = 7;
    context.applyStageTransformDelta({
      requestId: 'delta-1',
      applySequence: 7,
      delta: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: rev2,
        nextRevision: rev3,
        retiredOverlayIds: ['gizmo-1'],
        transforms: [
          {
            nodeAddress: { compositionInstances: [], terminal: ['sprite'] },
            transform: { position: [5, 6, 0] },
          },
        ],
      },
    });
    expect(ccall).toHaveBeenCalledTimes(1);
    expect(ccall.mock.calls[0]?.[0]).toBe('noveltea_preview_apply_stage_transform_delta');
    expect(context.activeStageTransientPatch).toBeNull();

    // 4. Controller reset clears activeStageTransientPatch so it cannot replay later.
    context.applyStageTransientPatch({
      requestId: 'p4',
      patch: {
        projectInstanceId: 'project',
        recordId: 'hall',
        baseRevision: rev3,
        generation: 7,
        requestSeq: 40,
        nodePath: ['avatar'],
        ops: [{ op: 'add', path: '/model/expressionWeights', value: { happy: 0.4 } }],
      },
    });
    expect(context.activeStageTransientPatch).not.toBeNull();
    context.setFocusedControllerMode({
      requestId: 'ctrl-reset',
      generation: 7,
      requestSeq: 1,
      action: 'reset',
    });
    expect(context.activeStageTransientPatch).toBeNull();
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

  it('lets a native camera thumbnail own its gesture instead of editing the Stage', () => {
    const h = harness();
    h.configure();
    h.cameraPreviewInput.mockReturnValue(1);
    h.api.stagePointerDown(h.event());
    h.api.stagePointerMove({ ...h.event(), clientX: 60 });
    h.api.stagePointerUp({ ...h.event(), clientX: 60 });
    expect(h.cameraPreviewInput.mock.calls.map((call) => (call[2] as unknown[])[0])).toEqual([
      'down',
      'move',
      'up',
    ]);
    expect(h.ccall.mock.calls.some(([name]) => name.endsWith('_begin'))).toBe(false);
    expect(h.send).not.toHaveBeenCalled();
    expect(h.capture.size).toBe(0);
  });

  it('matches synced viewportShortcuts descriptors in !hostInput mode and updates previewShortcuts URL state', () => {
    const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
    const start = widget.indexOf('let stageEditConfiguration = null;');
    const end = widget.indexOf('\n    let ', widget.indexOf('function stagePointerUp', start));
    const keydownStart = widget.indexOf(
      "window.addEventListener('keydown', (event) => {\n      if (!stageEditConfiguration",
    );
    const keydownEnd = widget.indexOf("    window.addEventListener('keyup'", keydownStart);
    const applyModeStart = widget.indexOf('function applyPreviewShortcutMode(message) {');
    const applyModeEnd = widget.indexOf('    function applyPreviewWheelRouting', applyModeStart);
    expect(keydownStart).toBeGreaterThan(end);
    expect(keydownEnd).toBeGreaterThan(keydownStart);
    expect(applyModeStart).toBeGreaterThan(end);
    expect(applyModeEnd).toBeGreaterThan(applyModeStart);

    const listeners = new Map<string, (event: unknown) => void>();
    const replaceState = vi.fn();
    const send = vi.fn();
    const ccall = vi.fn((..._args: unknown[]) => 1);
    const context = vm.createContext({
      send,
      failCommand: vi.fn(),
      Module: { ccall },
      runtimeReady: true,
      nativeExportAvailable: () => true,
      protocolVersion: 1,
      previewActivityActive: true,
      previewActivityVisible: true,
      previewMode: 'stage',
      previewShortcutMode: 'interactive',
      document: { getElementById: () => ({ focus: vi.fn() }) },
      window: {
        innerWidth: 100,
        innerHeight: 100,
        location: { href: 'http://127.0.0.1:5000/?sessionToken=token' },
        history: { replaceState },
        addEventListener: (type: string, fn: (event: unknown) => void) => listeners.set(type, fn),
      },
      URL,
      performance: { now: () => 100 },
    });
    vm.runInContext(
      widget.slice(start, end) +
        '\n' +
        widget.slice(applyModeStart, applyModeEnd) +
        '\n' +
        widget.slice(keydownStart, keydownEnd) +
        '\nthis.api = { setStageEditConfiguration, applyPreviewShortcutMode };',
      context,
    );
    const api = context.api as {
      setStageEditConfiguration(config: unknown): void;
      applyPreviewShortcutMode(message: unknown): boolean;
    };

    // Passive preview sets previewShortcuts=passive-preview on the URL.
    expect(
      api.applyPreviewShortcutMode({
        version: 1,
        type: 'set-preview-shortcut-mode',
        requestId: 'req-1',
        mode: 'passive-preview',
      }),
    ).toBe(true);
    expect(String(replaceState.mock.calls.at(-1)?.[2])).toContain(
      'previewShortcuts=passive-preview',
    );

    // Explicit host ownership switches to edit; configuration alone cannot change ownership.
    api.applyPreviewShortcutMode({
      version: 1,
      type: 'set-preview-shortcut-mode',
      requestId: 'edit',
      mode: 'edit',
    });
    api.setStageEditConfiguration({
      configurationId: 'cfg-shortcuts',
      routeId: 'lease-shortcuts',
      projectInstanceId: 'project',
      recordId: 'stage',
      revision: 'sha256:' + 'a'.repeat(64),
      nodePath: [],
      hostInput: false,
      viewportShortcuts: {
        'viewport.select': [],
        'viewport.move': [{ ctrl: true, meta: false, alt: true, shift: false, key: 'M' }],
        'viewport.rotate': [{ ctrl: false, meta: false, alt: false, shift: false, key: 'E' }],
        'viewport.scale': [],
        'viewport.orientation': [],
        'viewport.pivot': [],
        'viewport.frame': [{ ctrl: false, meta: false, alt: false, shift: false, key: 'G' }],
        'viewport.cancel': [{ ctrl: false, meta: false, alt: false, shift: false, key: 'Escape' }],
        'viewport.toggleCameraPreview': [
          { ctrl: false, meta: false, alt: false, shift: false, key: 'C' },
        ],
      },
    });
    expect(String(replaceState.mock.calls.at(-1)?.[2])).toContain('previewShortcuts=edit');

    const keydown = listeners.get('keydown')!;
    const makeKey = (overrides: Record<string, unknown>) => ({
      key: '',
      code: '',
      ctrlKey: false,
      metaKey: false,
      altKey: false,
      shiftKey: false,
      repeat: false,
      isComposing: false,
      preventDefault: vi.fn(),
      stopImmediatePropagation: vi.fn(),
      ...overrides,
    });

    // Unbound Q does nothing (no hardcoded fallback).
    send.mockClear();
    keydown(makeKey({ key: 'q', code: 'KeyQ' }));
    expect(send).not.toHaveBeenCalled();

    // Rebound modifier chord Ctrl+Alt+M dispatches move.
    keydown(makeKey({ key: 'm', code: 'KeyM', ctrlKey: true, altKey: true }));
    expect(send).toHaveBeenLastCalledWith(
      expect.objectContaining({ type: 'stage-viewport-shortcut', tool: 'move' }),
    );

    // Rebound C dispatches toggleCameraPreview.
    keydown(makeKey({ key: 'c', code: 'KeyC' }));
    expect(send).toHaveBeenLastCalledWith(
      expect.objectContaining({ type: 'stage-viewport-shortcut', tool: 'toggleCameraPreview' }),
    );

    // Rebound G frames camera instead of hardcoded F.
    ccall.mockClear();
    keydown(makeKey({ key: 'f', code: 'KeyF' }));
    expect(ccall).not.toHaveBeenCalled();
    keydown(makeKey({ key: 'g', code: 'KeyG' }));
    expect(ccall.mock.calls[0]?.[0]).toBe('noveltea_viewport_camera');
    expect((ccall.mock.calls[0]?.[3] as unknown[] | undefined)?.[0]).toBe('frame');

    // Host mode changes take precedence even while an old edit configuration exists.
    api.applyPreviewShortcutMode({
      version: 1,
      type: 'set-preview-shortcut-mode',
      requestId: 'passive',
      mode: 'passive-preview',
    });
    api.setStageEditConfiguration(null);
    expect(String(replaceState.mock.calls.at(-1)?.[2])).toContain(
      'previewShortcuts=passive-preview',
    );
  });

  it('forwards set-stage-viewport-inspection to native exports, rejects stale results, and clears on null', async () => {
    const snapshot = {
      projectInstanceId: 'proj',
      recordId: 'stage-a',
      revision: 'rev-1',
      requestSeq: 1,
      selectionPath: ['sprite'],
      mode: 'visual-mask',
      weightChannel: 'all',
      selectionResolved: true,
      hasCompositing: true,
      hasVisualMask: true,
      hasDeformation: false,
      hasDeformationWeights: false,
      hasGrid: false,
      gridCols: 0,
      gridRows: 0,
      hasLocalGroupBounds: false,
      isClipped: false,
      missingContext: false,
      surfacePoolUsed: 1,
      surfacePoolCapacity: 32,
      producerUsed: 1,
      producerCapacity: 24,
      viewUsed: 2,
      viewCapacity: 48,
      effectWorkingSetBytes: 65536,
      effectWorkingSetCapacityBytes: 268435456,
      flattenedGroups: 0,
      maxFlattenDepth: 0,
      blurredGroups: 0,
      liveOutputSurfaces: 1,
      surfaces: [],
      diagnostics: [],
      audioReadouts: [],
      output: null,
    };
    const { api, ccall, send } = harness();
    ccall.mockImplementation((name: string, ...args: unknown[]) => {
      if (name === 'noveltea_viewport_inspection_set') {
        const callArgs = args[2] as unknown[];
        const parsed = JSON.parse(String(callArgs[0])) as { requestSeq: number };
        return parsed.requestSeq === 1 ? JSON.stringify(snapshot) : '';
      }
      return 1;
    });

    api.applyStageViewportInspection({
      version: 1,
      type: 'set-stage-viewport-inspection',
      requestId: 'insp-1',
      inspection: {
        projectInstanceId: 'proj',
        recordId: 'stage-a',
        revision: 'rev-1',
        requestSeq: 1,
        selectionPath: ['sprite'],
        mode: 'visual-mask',
        weightChannel: 'all',
        showNeutralGrid: true,
        showDisplacedGrid: false,
        showConservativeBounds: true,
        showRenderSurfacePreview: false,
        output: null,
      },
    });
    expect(send).toHaveBeenNthCalledWith(
      1,
      expect.objectContaining({
        type: 'stage-viewport-inspection',
        requestId: 'insp-1',
        snapshot: expect.objectContaining({ mode: 'visual-mask', surfacePoolUsed: 1 }),
      }),
    );
    expect(send).toHaveBeenNthCalledWith(
      2,
      expect.objectContaining({ type: 'command-result', requestId: 'insp-1', ok: true }),
    );

    // An inspected output reports later size and pipeline changes, once each.
    const inspectOutput = (requestSeq: number, output: unknown) =>
      api.applyStageViewportInspection({
        version: 1,
        type: 'set-stage-viewport-inspection',
        requestId: 'insp-output',
        inspection: { ...snapshot, requestSeq, output },
      });
    let current = JSON.stringify(snapshot);
    const answer = ccall.getMockImplementation()!;
    ccall.mockImplementation((name: string, ...args: unknown[]) =>
      name === 'noveltea_viewport_inspection_snapshot' ? current : answer(name, ...args),
    );
    inspectOutput(1, { index: 0, mode: 'bloom' });
    send.mockClear();
    api.publishStageInspectionIfChanged();
    expect(send).not.toHaveBeenCalled();
    current = JSON.stringify({ ...snapshot, surfacePoolUsed: 3 });
    api.publishStageInspectionIfChanged();
    api.publishStageInspectionIfChanged();
    expect(send).toHaveBeenCalledTimes(1);
    expect(send).toHaveBeenCalledWith(
      expect.objectContaining({
        type: 'stage-viewport-inspection',
        snapshot: expect.objectContaining({ surfacePoolUsed: 3 }),
      }),
    );
    inspectOutput(1, null);
    send.mockClear();
    current = JSON.stringify(snapshot);
    api.publishStageInspectionIfChanged();
    expect(send).not.toHaveBeenCalled();

    // Stale command returns empty string from native decoder -> command-result ok: false.
    send.mockClear();
    api.applyStageViewportInspection({
      version: 1,
      type: 'set-stage-viewport-inspection',
      requestId: 'insp-stale',
      inspection: {
        projectInstanceId: 'proj',
        recordId: 'stage-a',
        revision: 'rev-1',
        requestSeq: 2,
        selectionPath: ['sprite'],
        mode: 'solo-r',
        weightChannel: 'all',
        showNeutralGrid: false,
        showDisplacedGrid: false,
        showConservativeBounds: false,
        showRenderSurfacePreview: false,
        output: null,
      },
    });
    expect(send).toHaveBeenCalledWith(
      expect.objectContaining({ type: 'command-result', requestId: 'insp-stale', ok: false }),
    );

    // Clearing inspection invokes native clear and succeeds.
    send.mockClear();
    ccall.mockClear();
    api.applyStageViewportInspection({
      version: 1,
      type: 'set-stage-viewport-inspection',
      requestId: 'insp-clear',
      inspection: null,
    });
    expect(ccall).toHaveBeenCalledWith('noveltea_viewport_inspection_clear', null, [], []);
    expect(send).toHaveBeenCalledWith(
      expect.objectContaining({ type: 'command-result', requestId: 'insp-clear', ok: true }),
    );
  });
});
