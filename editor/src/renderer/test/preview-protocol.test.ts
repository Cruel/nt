import { describe, expect, it } from 'vite-plus/test';
import {
  defaultWorldViewportStyle,
  effectiveViewportShortcutBindings,
  isWorldViewportStyle,
  isDevtoolsDebugReport,
  isEditorToPreviewMessage,
  isDevtoolsSnapshot,
  isPreviewDocument,
  isPreviewToEditorMessage,
  isRuntimeDebugSnapshot,
  isStageViewportHoverInput,
  matchesStageViewportShortcutBinding,
  validatePreviewHandshake,
  type EnginePreviewSession,
} from '../../shared/preview-protocol';

describe('preview player V1', () => {
  const handle = {
    leaseId: '1c704428-7351-45c0-9219-a5991d81df8b',
    transportGeneration: 1,
    sessionGeneration: 2,
    backendGeneration: 3,
  };
  it('admits canonical Scene Choice targets and rejects obsolete forms or generations', () => {
    const operation = {
      type: 'preview.profile.seed',
      seen: [{ kind: 'scene-choice', recordId: 'scene', stepId: 'step', optionId: 'option' }],
    };
    const request = {
      version: 1,
      type: 'preview-player-request',
      requestId: 'req',
      handle,
      operation,
    };
    expect(isEditorToPreviewMessage(request)).toBe(true);
    expect(
      isEditorToPreviewMessage({
        ...request,
        operation: {
          ...operation,
          seen: [{ kind: 'scene-choice', recordId: 'scene', itemId: 'option' }],
        },
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({ ...request, handle: { ...handle, sessionGeneration: 0 } }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({ ...request, handle: { ...handle, leaseId: undefined } }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        ...request,
        operation: { type: 'preview.settings.setVoiceLocale', locale: null },
      }),
    ).toBe(true);
  });
  it('validates native result shape and version', () => {
    const response = {
      schema: 'noveltea.editor.preview-player-response',
      version: 1,
      sessionGeneration: 2,
      backendGeneration: 3,
      ok: true,
      diagnostics: [],
      result: {
        enabled: true,
        canRollback: false,
        canRollforward: false,
        rollbackDepth: 0,
        rollforwardDepth: 0,
        retainedBytes: 0,
        memoryBudgetBytes: 1024,
      },
    };
    const reply = {
      version: 1,
      type: 'preview-player-result',
      requestId: 'req',
      requestHandle: handle,
      response,
    };
    expect(isPreviewToEditorMessage(reply)).toBe(true);
    expect(isPreviewToEditorMessage({ ...reply, response: { ...response, version: 2 } })).toBe(
      false,
    );
    expect(
      isPreviewToEditorMessage({
        ...reply,
        response: { ...response, result: { ...response.result, retainedBytes: -1 } },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        ...reply,
        response: { ...response, result: { ...response.result, unknown: true } },
      }),
    ).toBe(false);
  });
});

describe('preview protocol validation', () => {
  it('validates focused simulation controls at the message boundary', () => {
    const command = {
      version: 1,
      type: 'control-focused-simulation',
      requestId: 'test',
      generation: 2,
    };
    expect(isEditorToPreviewMessage({ ...command, action: 'step' })).toBe(true);
    expect(isEditorToPreviewMessage({ ...command, action: 'burst' })).toBe(true);
    expect(isEditorToPreviewMessage({ ...command, action: 'view', value: 4 })).toBe(true);
    expect(isEditorToPreviewMessage({ ...command, action: 'speed', value: 0.25 })).toBe(true);
    expect(isEditorToPreviewMessage({ ...command, action: 'seed', value: 0xffffffff })).toBe(true);
    expect(isEditorToPreviewMessage({ ...command, action: 'burst', value: 1 })).toBe(false);
    expect(isEditorToPreviewMessage({ ...command, action: 'speed', value: 2.1 })).toBe(false);
    expect(isEditorToPreviewMessage({ ...command, action: 'prewarm', value: 0.5 })).toBe(false);
    expect(isEditorToPreviewMessage({ ...command, action: 'pause', generation: 0 })).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'focused-simulation-state',
        state: {
          generation: 2,
          running: true,
          speed: 1,
          view: 4,
          surface: 0,
          surfaces: ['move'],
          width: 16,
          height: 16,
          attachments: 3,
          slots: 1,
          views: 4,
          bytes: 4096,
          format: 'RGBA32F',
          particles: { maxParticles: 256 },
        },
      }),
    ).toBe(true);
  });

  it('admits the version-1 Text Style focused envelope using the Stage sample-card schema', () => {
    const revision = `sha256:${'a'.repeat(64)}`;
    const document = {
      kind: 'text-style-preview',
      recordId: 'sample',
      revision,
      projectInstanceId: 'project',
      projectRevision: 1,
      inputRevision: revision,
      resourceRevision: revision,
      resources: [],
      data: { schema: 'noveltea.stage-preview' },
    };
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'apply-focused-editor-document',
        requestId: 'request',
        applySequence: 1,
        document,
      }),
    ).toBe(true);
    expect(isPreviewDocument(document)).toBe(true);
    expect(isPreviewDocument({ ...document, data: { schema: 'noveltea.layout-preview' } })).toBe(
      false,
    );
  });
  it('admits only read-only Room viewport configurations and exact slot selections', () => {
    const revision = `sha256:${'a'.repeat(64)}`;
    const configuration = {
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      ownerKind: 'room-preview',
      revision,
      nodePath: [],
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      tool: 'select',
    };
    const command = { version: 1, type: 'set-stage-viewport-edit', requestId: 'request' };
    expect(isEditorToPreviewMessage({ ...command, configuration })).toBe(true);
    for (const invalid of [
      { tool: 'move' },
      { nodePath: ['node'] },
      { selectionPaths: [['node']] },
    ])
      expect(
        isEditorToPreviewMessage({ ...command, configuration: { ...configuration, ...invalid } }),
      ).toBe(false);
    const reply = {
      version: 1,
      type: 'room-viewport-selection',
      configurationId: 'config',
      routeId: 'lease',
      revision,
      mount: { slotId: 'front', stageId: 'shared', compositionId: 'panel' },
      open: true,
    };
    expect(isPreviewToEditorMessage(reply)).toBe(true);
    expect(isPreviewToEditorMessage({ ...reply, mount: null, open: false })).toBe(true);
    expect(
      isPreviewToEditorMessage({
        ...reply,
        mount: null,
        open: false,
        target: { kind: 'hotspot', id: 'door' },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        ...reply,
        mount: null,
        open: false,
        target: { kind: 'anchor', id: 'focus' },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        ...reply,
        mount: null,
        open: false,
        target: { kind: 'overlay', id: 'panel' },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        ...reply,
        target: { kind: 'hotspot', id: 'door' },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        ...reply,
        mount: null,
        open: true,
        target: { kind: 'hotspot', id: 'door' },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        ...reply,
        mount: null,
        open: false,
        target: { kind: 'prop', id: 'lamp' },
      }),
    ).toBe(false);
    expect(isPreviewToEditorMessage({ ...reply, mount: null })).toBe(false);
    expect(isPreviewToEditorMessage({ ...reply, revision: 'old' })).toBe(false);
    expect(isPreviewToEditorMessage({ ...reply, mount: { stageId: 'shared' } })).toBe(false);
  });
  it('rejects the retired implicit Room semantic viewport messages', () => {
    const revision = `sha256:${'a'.repeat(64)}`;
    const configuration = {
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision,
      ownerKind: 'room-preview',
      nodePath: [],
      tool: 'select',
    };
    const command = { version: 1, type: 'set-stage-viewport-edit', requestId: 'request' };
    for (const retired of [
      { roomSemantics: true, roomSelection: [] },
      { roomSelection: [] },
      { roomSemantics: false },
    ])
      expect(
        isEditorToPreviewMessage({ ...command, configuration: { ...configuration, ...retired } }),
      ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'room-viewport-semantic',
        configurationId: 'config',
        routeId: 'lease',
        revision,
        phase: 'selection',
        selection: [],
      }),
    ).toBe(false);
  });
  it('validates independent World3D viewport appearance updates', () => {
    const style = defaultWorldViewportStyle();
    const message = {
      version: 1,
      type: 'set-stage-viewport-style',
      requestId: 'style',
      style,
      showHitRegions: false,
    };
    expect(isWorldViewportStyle(style)).toBe(true);
    expect(isEditorToPreviewMessage({ ...message, canvasStyle: { ...style, gizmoSize: 60 } })).toBe(
      true,
    );
    expect(
      isEditorToPreviewMessage({ ...message, canvasStyle: { ...style, gizmoSize: 201 } }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        ...message,
        style: { ...style, gizmoSize: 200, gizmoThickness: 0.25, outlineWidth: 10 },
      }),
    ).toBe(true);
    expect(isEditorToPreviewMessage(message)).toBe(true);
    for (const invalid of [
      { gizmoSize: 35 },
      { gizmoSize: 201 },
      { gizmoSize: Infinity },
      { gizmoThickness: 2.51 },
      { gizmoThickness: 0.24 },
      { gizmoOpacity: NaN },
      { pickTolerance: -0.01 },
      { outlineWidth: 10.1 },
      { selectionStyle: 'unknown' },
      { editableColor: '#ff9d32ff' },
      { readOnlyColor: 'orange' },
      { occludedBounds: 1 },
      { unexpected: true },
    ]) {
      expect(isEditorToPreviewMessage({ ...message, style: { ...style, ...invalid } })).toBe(false);
    }
    expect(isEditorToPreviewMessage({ ...message, showHitRegions: 'true' })).toBe(false);
    expect(isEditorToPreviewMessage({ ...message, fadeHitRegions: true })).toBe(true);
    expect(isEditorToPreviewMessage({ ...message, fadeHitRegions: 1 })).toBe(false);
    expect(
      isEditorToPreviewMessage({ ...message, showHitRegions: true, fadeHitRegions: true }),
    ).toBe(false);
  });
  it('validates bounded hover samples and scoped closed-enum cursor replies', () => {
    const sample = {
      kind: 'hover',
      configurationId: 'edit',
      routeId: 'lease',
      point: [0, 1],
      hoverEpoch: 1,
      shiftKey: false,
      ctrlKey: false,
      altKey: false,
      metaKey: false,
      spaceKey: false,
    };
    expect(isStageViewportHoverInput(sample)).toBe(true);
    for (const bad of [
      { point: [0, Infinity] },
      { point: [1.01, 0] },
      { hoverEpoch: -1 },
      { hoverEpoch: 1.2 },
      { configurationId: '' },
      { altKey: 0 },
    ])
      expect(isStageViewportHoverInput({ ...sample, ...bad })).toBe(false);
    const reply = {
      version: 1,
      type: 'stage-viewport-hover',
      configurationId: 'edit',
      routeId: 'lease',
      hoverEpoch: 1,
      cursor: 'nwse-resize',
    };
    expect(isPreviewToEditorMessage(reply)).toBe(true);
    for (const bad of [
      { cursor: 'pointer' },
      { hoverEpoch: 0 },
      { hoverEpoch: Infinity },
      { routeId: '' },
    ])
      expect(isPreviewToEditorMessage({ ...reply, ...bad })).toBe(false);
  });
  it('admits bounded ordered resident sample-time commands', () => {
    const command = {
      version: 1,
      type: 'set-focused-preview-sample-time',
      requestId: 'scrub',
      generation: 2,
      requestSeq: 1,
      sampleTimeMs: 0,
    };
    const speechAudition = {
      rms: 0.125,
      keyframes: [
        { timeMs: 0, weights: { aa: 1 } },
        { timeMs: 100, weights: { PP: 1 } },
      ],
    };
    expect(isEditorToPreviewMessage({ ...command, speechAudition })).toBe(true);
    expect(
      isEditorToPreviewMessage({
        ...command,
        speechAudition: { ...speechAudition, continuous: true },
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        ...command,
        speechAudition: { ...speechAudition, continuous: false },
      }),
    ).toBe(true);
    const scrub = {
      ...command,
      revealMode: 'click-ahead',
      dialogueSpeechScrub: {
        voice: {
          start: 4,
          length: 5,
          markers: [
            { timeMs: 200, grapheme: 0 },
            { timeMs: 500, grapheme: 5 },
          ],
        },
        expressions: [
          { id: 'smile-cue', start: 3, end: 7, order: 0, expressionId: 'smile', weight: 0.6 },
        ],
      },
    };
    expect(isEditorToPreviewMessage(scrub)).toBe(true);
    for (const invalid of [
      { speechAudition },
      { textPlaybackAction: 'advance' },
      { videoTargetNodePath: ['clip'] },
      { revealMode: undefined },
      { sampleTimeMs: null },
    ]) {
      expect(isEditorToPreviewMessage({ ...scrub, ...invalid })).toBe(false);
    }
    for (const invalid of [
      { sampleTimeMs: null },
      { videoTargetNodePath: ['clip'] },
      { speechAudition: { ...speechAudition, rms: 2 } },
      { speechAudition: { ...speechAudition, continuous: 'yes' } },
      { speechAudition: { ...speechAudition, continuous: 1 } },
      { speechAudition: { ...speechAudition, keyframes: [...speechAudition.keyframes].reverse() } },
    ]) {
      expect(isEditorToPreviewMessage({ ...command, speechAudition, ...invalid })).toBe(false);
    }
    for (const sampleTimeMs of [0, 86400000, null])
      expect(isEditorToPreviewMessage({ ...command, sampleTimeMs })).toBe(true);
    for (const sampleTimeMs of [-1, 86400001, 1.5, undefined, Infinity, '0'])
      expect(isEditorToPreviewMessage({ ...command, sampleTimeMs })).toBe(false);
    for (const requestSeq of [0, -1, 1.5, Number.MAX_SAFE_INTEGER + 1])
      expect(isEditorToPreviewMessage({ ...command, requestSeq })).toBe(false);
    expect(isEditorToPreviewMessage({ ...command, generation: 0 })).toBe(false);
    expect(
      isEditorToPreviewMessage({ ...command, sampleTimeMs: 250, videoTargetNodePath: ['clip'] }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        ...command,
        sampleTimeMs: 250,
        videoTargetNodePath: ['group', 'clip'],
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({ ...command, sampleTimeMs: null, videoTargetNodePath: ['clip'] }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({ ...command, sampleTimeMs: 250, videoTargetNodePath: [] }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        ...command,
        sampleTimeMs: 250,
        videoTargetNodePath: ['invalid id!'],
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        ...command,
        sampleTimeMs: 250,
        textPlaybackAction: 'sample',
        videoTargetNodePath: ['clip'],
      }),
    ).toBe(false);
    for (const revealMode of ['ordinary', 'instant', 'click-ahead'] as const) {
      expect(
        isEditorToPreviewMessage({
          ...command,
          sampleTimeMs: 250,
          textPlaybackAction: 'sample',
          revealMode,
        }),
      ).toBe(true);
    }
    expect(
      isEditorToPreviewMessage({
        ...command,
        sampleTimeMs: null,
        revealMode: 'instant',
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        ...command,
        sampleTimeMs: 250,
        revealMode: 'instant',
        videoTargetNodePath: ['clip'],
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        ...command,
        sampleTimeMs: 250,
        revealMode: 'invalid',
      }),
    ).toBe(false);
  });
  it('admits only revision-bound, unique direct Stage transform deltas', () => {
    const transform = {
      nodeAddress: { compositionInstances: [], terminal: ['sprite'] },
      transform: { position: [1, 2, 0] },
    };
    const delta = {
      projectInstanceId: 'project',
      recordId: 'hall',
      baseRevision: 'sha256:' + 'a'.repeat(64),
      nextRevision: 'sha256:' + 'b'.repeat(64),
      retiredOverlayIds: ['drag-1'],
      transforms: [transform],
    };
    const command = {
      version: 1,
      type: 'apply-stage-transform-delta',
      requestId: 'delta',
      applySequence: 2,
      delta,
    };
    expect(isEditorToPreviewMessage(command)).toBe(true);
    for (const bad of [
      { ...delta, nextRevision: delta.baseRevision },
      { ...delta, retiredOverlayIds: ['drag-1', 'drag-1'] },
      { ...delta, transforms: [transform, transform] },
      {
        ...delta,
        transforms: [
          {
            ...transform,
            nodeAddress: { compositionInstances: [['instance']], terminal: ['sprite'] },
          },
        ],
      },
      { ...delta, transforms: [{ ...transform, transform: { position: [Infinity, 2, 0] } }] },
      { ...delta, transforms: [{ ...transform, transform: { camera: 'perspective' } }] },
    ])
      expect(isEditorToPreviewMessage({ ...command, delta: bad })).toBe(false);
    expect(isEditorToPreviewMessage({ ...command, version: 2 })).toBe(false);
  });
  it('admits only bounded, node-path-scoped Stage transient patch and clear messages', () => {
    const baseRevision = 'sha256:' + 'a'.repeat(64);
    const patch = {
      projectInstanceId: 'project',
      recordId: 'hall',
      baseRevision,
      generation: 3,
      requestSeq: 1,
      nodePath: ['root', 'avatar'],
      ops: [
        { op: 'add', path: '/model/expressionWeights/happy', value: 0.75 },
        { op: 'replace', path: '/light/intensity', value: 1.5 },
        { op: 'remove', path: '/model/morphWeights/blink' },
      ],
    };
    const patchCommand = {
      version: 1,
      type: 'apply-stage-transient-patch',
      requestId: 'patch-1',
      patch,
    };
    expect(isEditorToPreviewMessage(patchCommand)).toBe(true);
    for (const badPatch of [
      { ...patch, generation: 0 },
      { ...patch, requestSeq: 0 },
      { ...patch, baseRevision: 'not-a-sha' },
      { ...patch, nodePath: [] },
      { ...patch, ops: [] },
      { ...patch, ops: [{ op: 'replace', path: '/id', value: 'renamed' }] },
      { ...patch, ops: [{ op: 'replace', path: 'no-leading-slash', value: 1 }] },
      { ...patch, ops: [{ op: 'replace', path: '/model/bad~2escape', value: 1 }] },
      {
        ...patch,
        ops: [{ op: 'replace', path: '/light/intensity', value: Number.POSITIVE_INFINITY }],
      },
      { ...patch, ops: [{ op: 'remove', path: '/light/intensity', value: 1 }] },
      { ...patch, ops: [{ op: 'move', path: '/light/intensity', from: '/a' }] },
    ])
      expect(isEditorToPreviewMessage({ ...patchCommand, patch: badPatch })).toBe(false);
    expect(isEditorToPreviewMessage({ ...patchCommand, extra: true })).toBe(false);

    const clear = {
      projectInstanceId: 'project',
      recordId: 'hall',
      baseRevision,
      generation: 3,
      requestSeq: 2,
    };
    const clearCommand = {
      version: 1,
      type: 'clear-stage-transient-patch',
      requestId: 'clear-1',
      clear,
    };
    expect(isEditorToPreviewMessage(clearCommand)).toBe(true);
    for (const badClear of [
      { ...clear, generation: 0 },
      { ...clear, requestSeq: 0 },
      { ...clear, baseRevision: 'invalid' },
      { ...clear, projectInstanceId: '' },
    ])
      expect(isEditorToPreviewMessage({ ...clearCommand, clear: badClear })).toBe(false);
    expect(isEditorToPreviewMessage({ ...clearCommand, extra: true })).toBe(false);
  });
  it('admits only finite, correlated Stage viewport drag payloads', () => {
    const command = {
      version: 1,
      type: 'set-stage-viewport-edit',
      requestId: 'edit',
      configuration: {
        configurationId: 'config',
        routeId: 'lease',
        projectInstanceId: 'project',
        recordId: 'hall',
        revision: 'sha256:' + 'a'.repeat(64),
        nodePath: ['parent', 'sprite'],
        viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      },
    };
    expect(isEditorToPreviewMessage(command)).toBe(true);
    expect(
      isEditorToPreviewMessage({
        ...command,
        configuration: { ...command.configuration, viewportShortcuts: undefined },
      }),
    ).toBe(false);
    expect(isEditorToPreviewMessage({ ...command, configuration: null })).toBe(true);
    const snap = { enabled: true, moveStep: 8, rotateStepDeg: 15, scaleStep: 0.1 };
    expect(
      isEditorToPreviewMessage({ ...command, configuration: { ...command.configuration, snap } }),
    ).toBe(true);
    for (const field of ['moveStep', 'rotateStepDeg', 'scaleStep']) {
      for (const invalid of [0, -1, Infinity, NaN, '1', null]) {
        expect(
          isEditorToPreviewMessage({
            ...command,
            configuration: {
              ...command.configuration,
              snap: { ...snap, [field]: invalid },
            },
          }),
        ).toBe(false);
      }
    }
    for (const showGrid of [true, false]) {
      expect(
        isEditorToPreviewMessage({
          ...command,
          configuration: { ...command.configuration, space: 'world-3d', showGrid },
        }),
      ).toBe(true);
    }
    for (const showGrid of ['true', 1, null]) {
      expect(
        isEditorToPreviewMessage({
          ...command,
          configuration: { ...command.configuration, space: 'world-3d', showGrid },
        }),
      ).toBe(false);
    }
    for (const orientation of ['world', 'local']) {
      expect(
        isEditorToPreviewMessage({
          ...command,
          configuration: {
            ...command.configuration,
            space: 'world-3d',
            tool: 'select',
            orientation,
          },
        }),
      ).toBe(true);
    }
    expect(
      isEditorToPreviewMessage({
        ...command,
        configuration: { ...command.configuration, orientation: 'world-3d' },
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        ...command,
        configuration: { ...command.configuration, revision: 'stale' },
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        ...command,
        configuration: { ...command.configuration, nodePath: ['../sprite'] },
      }),
    ).toBe(false);
    const event = {
      version: 1,
      type: 'stage-viewport-drag',
      configurationId: 'config',
      routeId: 'lease',
      dragId: '1',
      phase: 'release',
      position: [3, 5, 0],
    };
    expect(isPreviewToEditorMessage(event)).toBe(true);
    expect(isPreviewToEditorMessage({ ...event, position: [3, Infinity, 0] })).toBe(false);
    expect(isPreviewToEditorMessage({ ...event, position: [3, 5] })).toBe(false);
    expect(isPreviewToEditorMessage({ ...event, configurationId: undefined })).toBe(false);
    const { position, ...release } = event;
    expect(
      isPreviewToEditorMessage({ ...release, transform: { position, pivot: [1, 2, 0] } }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({ ...release, transform: { position, scale: [1, 2, 1] } }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({ ...release, transform: { position, pivot: [1, Infinity, 0] } }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        ...command,
        configuration: { ...command.configuration, pivotEdit: true },
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        ...command,
        configuration: { ...command.configuration, pivotEdit: 'true' },
      }),
    ).toBe(false);
    const begin = {
      version: 1,
      type: 'stage-viewport-drag',
      configurationId: 'config',
      routeId: 'lease',
      dragId: '1',
      phase: 'begin',
      nodePath: ['parent', 'sprite'],
    };
    expect(isPreviewToEditorMessage({ ...begin, localFallback: true })).toBe(true);
    expect(isPreviewToEditorMessage({ ...begin, localFallback: 'true' })).toBe(false);
  });
  it('accepts a direct public input handle but rejects malformed and nested write paths', () => {
    const configuration = {
      configurationId: 'config',
      routeId: 'lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + 'a'.repeat(64),
      ownerKind: 'stage-preview',
      nodePath: ['mount', 'composition:', 'leaf'],
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      tool: 'pivot',
    };
    const command = {
      version: 1,
      type: 'set-stage-viewport-edit',
      requestId: 'edit',
      configuration,
    };
    const event = {
      version: 1,
      type: 'stage-viewport-drag',
      configurationId: 'config',
      routeId: 'lease',
      dragId: '1',
      phase: 'begin',
      nodePath: configuration.nodePath,
    };
    expect(isEditorToPreviewMessage(command)).toBe(true);
    expect(isPreviewToEditorMessage(event)).toBe(true);
    for (const nodePath of [
      ['composition:', 'leaf'],
      ['mount', 'composition:'],
      ['mount', 'composition:', 'nested', 'composition:', 'leaf'],
    ]) {
      expect(
        isEditorToPreviewMessage({ ...command, configuration: { ...configuration, nodePath } }),
      ).toBe(false);
      expect(isPreviewToEditorMessage({ ...event, nodePath })).toBe(false);
    }
    expect(
      isEditorToPreviewMessage({
        ...command,
        configuration: { ...configuration, ownerKind: 'composition-preview', nodePath: ['leaf'] },
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        ...command,
        configuration: { ...configuration, ownerKind: 'room-preview' },
      }),
    ).toBe(false);
    const release = { ...event, phase: 'release', transform: { pivot: [1, 2, 3] } };
    expect(isPreviewToEditorMessage(release)).toBe(true);
    expect(
      isPreviewToEditorMessage({ ...release, transform: { pivot: [1, 2, 3], scale: [1, 1, 1] } }),
    ).toBe(false);
    expect(isPreviewToEditorMessage({ ...release, transform: { pivot: [1, 2, Infinity] } })).toBe(
      false,
    );
  });
  const authoredEnvironment = {
    profile: {
      name: 'project',
      nativeResolution: { width: 1920, height: 1080 },
      scalePolicy: { ui: 'ignore', text: 'inherit' },
    },
    project: {
      referenceResolution: { width: 1920, height: 1080 },
      worldRasterPolicy: 'capped',
      barColor: '#000000',
      accessibility: {
        uiScale: { enabled: true, minimum: 0.75, maximum: 2 },
        textScale: { enabled: true, minimum: 0.75, maximum: 2 },
      },
    },
  } as const;

  it('validates debugger visibility and exact context selection commands', () => {
    const command = {
      version: 1,
      type: 'devtools-set-rmlui-debugger',
      requestId: 'debugger',
      visible: true,
      context: 'runtime-ui',
    };
    expect(isEditorToPreviewMessage(command)).toBe(true);
    expect(isEditorToPreviewMessage({ ...command, visible: 'true' })).toBe(false);
    expect(isEditorToPreviewMessage({ ...command, context: '' })).toBe(false);
    expect(isEditorToPreviewMessage({ ...command, context: undefined })).toBe(false);
  });

  it('rejects the removed display-profile command', () => {
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-display-profile',
        requestId: 'removed-command',
        profile: null,
      }),
    ).toBe(false);
  });

  it('requires a typed authored environment for Layout preview loads', () => {
    const document = {
      kind: 'layout-preview',
      recordId: 'layout-a',
      revision: 'rev',
      data: {
        schema: 'noveltea.layout-preview',
        scalePolicy: { ui: 'ignore', text: 'inherit' },
      },
    };
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'load-preview-document',
        requestId: 'authored-layout',
        document,
        environment: authoredEnvironment,
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'load-preview-document',
        requestId: 'missing-environment',
        document,
      }),
    ).toBe(false);

    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'load-preview-document',
        requestId: 'invalid-native-resolution',
        document,
        environment: {
          ...authoredEnvironment,
          profile: {
            ...authoredEnvironment.profile,
            nativeResolution: { width: 0, height: 1080 },
          },
        },
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'load-preview-document',
        requestId: 'invalid-scale-range',
        document,
        environment: {
          ...authoredEnvironment,
          project: {
            ...authoredEnvironment.project,
            accessibility: {
              ...authoredEnvironment.project.accessibility,
              uiScale: { enabled: true, minimum: 1.5, maximum: 1.25 },
            },
          },
        },
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'load-preview-document',
        requestId: 'wrong-state-environment',
        document: {
          kind: 'shader-preview',
          recordId: 'shader-a',
          revision: 'rev',
          data: {},
        },
        environment: authoredEnvironment,
      }),
    ).toBe(false);
  });

  it('rejects malformed messages', () => {
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'state',
        position: { x: 2, y: 0 },
        running: true,
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 2,
        type: 'ready',
        capabilities: [],
        hostGeneration: 1,
        transportGeneration: 1,
        activeShaderVariant: 'glsl-330',
      }),
    ).toBe(false);
    expect(isPreviewToEditorMessage({ version: 1, type: 'object-clicked', objectId: 42 })).toBe(
      false,
    );
  });

  it('accepts valid preview events', () => {
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'ready',
        capabilities: ['demo-click'],
        hostGeneration: 1,
        transportGeneration: 1,
        activeShaderVariant: 'glsl-330',
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'object-clicked',
        objectId: 'demo-triangle',
        position: { x: 0.5, y: 0.5 },
        pointerPosition: { x: 0.5, y: 0.5 },
      }),
    ).toBe(true);
  });

  it('accepts focused Room/Stage acknowledgments and rejects retired roomResolution payloads', () => {
    const message = {
      version: 1,
      type: 'focused-document-applied',
      requestId: 'focused-room',
      hostGeneration: 1,
      applySequence: 3,
      result: {
        disposition: 'applied',
        projectInstanceId: 'project-one',
        kind: 'room-preview',
        recordId: 'foyer',
        revision: `sha256:${'a'.repeat(64)}`,
        resourceStageGeneration: 2,
      },
      diagnostics: [],
    };

    expect(isPreviewToEditorMessage(message)).toBe(true);
    expect(
      isPreviewToEditorMessage({
        ...message,
        result: { ...message.result, kind: 'stage-preview', recordId: 'world' },
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        ...message,
        result: {
          ...message.result,
          roomResolution: {
            castEntryIds: ['hero'],
            interactableOccurrenceIds: ['key'],
            propIds: ['desk'],
            environmentIds: ['fog'],
          },
        },
      }),
    ).toBe(false);
  });

  it('accepts and rejects authoring preview protocol messages', () => {
    const document = {
      kind: 'symbolic',
      target: { collection: 'materials', entityId: 'mat-a' },
      label: 'Material A',
    };
    expect(isPreviewDocument(document)).toBe(true);
    expect(
      isPreviewDocument({
        kind: 'shader-preview',
        recordId: 'shader-a',
        revision: 'rev',
        data: {} as never,
      }),
    ).toBe(true);
    expect(
      isPreviewDocument({
        kind: 'layout-preview',
        recordId: 'layout-a',
        revision: 'rev',
        data: { schema: 'noveltea.layout-preview' },
      }),
    ).toBe(true);
    expect(
      isPreviewDocument({
        kind: 'room-preview',
        recordId: 'room-a',
        revision: 'rev',
        data: {} as never,
      }),
    ).toBe(true);
    expect(
      isPreviewDocument({
        kind: 'stage-preview',
        recordId: 'stage-a',
        revision: 'rev',
        data: { schema: 'noveltea.stage-preview' },
      }),
    ).toBe(true);
    expect(
      isPreviewDocument({
        kind: 'stage-preview',
        recordId: 'stage-a',
        revision: 'rev',
        data: { schema: 'noveltea.room-preview' },
      }),
    ).toBe(false);
    expect(
      isPreviewDocument({
        kind: 'dialogue-preview',
        recordId: 'dialogue-a',
        revision: 'rev',
        data: { schema: 'noveltea.dialogue-preview' },
      }),
    ).toBe(true);
    expect(
      isPreviewDocument({
        kind: 'scene-preview',
        recordId: 'scene-a',
        revision: 'rev',
        data: { schema: 'noveltea.scene-preview' },
      }),
    ).toBe(true);
    expect(
      isPreviewDocument({
        kind: 'character-preview',
        recordId: 'character-a',
        revision: 'rev',
        data: { schema: 'noveltea.character-preview' },
      }),
    ).toBe(true);
    for (const [kind, schema] of [
      ['character-preview', 'noveltea.character-preview.v0'],
      ['dialogue-preview', 'noveltea.dialogue-preview.v1'],
      ['scene-preview', 'noveltea.scene-preview.v1'],
      ['layout-preview', 'noveltea.layout-preview.v0'],
    ] as const) {
      expect(
        isPreviewDocument({
          kind,
          recordId: 'retired',
          revision: 'rev',
          data: { schema },
        }),
      ).toBe(false);
    }
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'load-preview-document',
        requestId: 'r1',
        document,
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-mode',
        requestId: 'r2',
        mode: 'layout',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-mode',
        requestId: 'r2d',
        mode: 'dialogue',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-mode',
        requestId: 'r2s',
        mode: 'scene',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'request-preview-snapshot',
        requestId: 'r3',
        snapshotId: 's1',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-engine-settings',
        requestId: 'r4',
        settings: { showFpsCounter: true, fpsCap: 60, rmluiRasterSnap: 'text' },
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-engine-settings',
        requestId: 'r5',
        settings: { fpsCap: -1 },
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-engine-settings',
        requestId: 'r5b',
        settings: { rmluiRasterSnap: 'pixels' },
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-activity',
        requestId: 'activity-active',
        active: true,
        visible: true,
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-activity',
        requestId: 'activity-inactive',
        active: false,
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-activity',
        requestId: 'activity-missing',
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-activity',
        requestId: 'activity-bad-active',
        active: 1,
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-activity',
        requestId: 'activity-bad-visible',
        active: true,
        visible: 'yes',
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({ version: 1, type: 'runtime-start', requestId: 'runtime-start' }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-load-compiled-project',
        requestId: 'runtime-load-compiled-project',
        artifactHandle: '0123456789abcdef0123456789abcdef',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-load-compiled-project',
        requestId: 'runtime-load-compiled-project-assets',
        artifactHandle: '0123456789abcdef0123456789abcdef',
        compiledProject: { engine: 1 },
        assets: [{ sourcePath: 'assets/images/foyer.png', runtimePath: 'textures/foyer.png' }],
        preparedMediaManifestText:
          '{"schema":"noveltea.private.prepared-media","version":1,"videos":[]}',
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-load-compiled-project',
        requestId: 'runtime-load-compiled-project-bad',
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({ version: 1, type: 'runtime-stop', requestId: 'runtime-stop' }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({ version: 1, type: 'runtime-step', requestId: 'runtime-step' }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-step',
        requestId: 'runtime-step-delta',
        deltaSeconds: 0.016,
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-step',
        requestId: 'runtime-step-bad',
        deltaSeconds: -1,
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-dialogue-choice',
        requestId: 'runtime-dialogue-choice',
        edgeId: 'accept',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-scene-choice',
        requestId: 'runtime-scene-choice',
        optionId: 'investigate',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-dialogue-option',
        requestId: 'obsolete-runtime-dialogue-option',
        optionIndex: 0,
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-select-subjects',
        requestId: 'runtime-select',
        subjects: [
          { kind: 'character', id: 'guard' },
          { kind: 'interactable', id: 'lamp' },
        ],
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-select-subjects',
        requestId: 'runtime-select-bad',
        subjects: [{ kind: 'prop', id: 'lamp' }],
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-primary-activate',
        requestId: 'runtime-primary',
        subject: { kind: 'interactable', id: 'lamp' },
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-open-verb-menu',
        requestId: 'runtime-menu',
        subject: { kind: 'feature', ownerKind: 'room', ownerId: 'foyer', featureId: 'door' },
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-run-interaction',
        requestId: 'runtime-action',
        verbId: 'look',
        bindings: [{ slotId: 'target', subject: { kind: 'interactable', id: 'lamp' } }],
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-run-interaction',
        requestId: 'runtime-action-bad',
        verbId: 'look',
        bindings: [{ slotId: 'target', subject: { kind: 'interactable', id: 1 } }],
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-select-subjects',
        requestId: 'runtime-select-feature',
        subjects: [
          {
            kind: 'feature',
            ownerKind: 'interactable',
            ownerId: 'lamp',
            featureId: 'handle',
          },
        ],
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-select-subjects',
        requestId: 'runtime-select-feature-bad',
        subjects: [{ kind: 'feature', ownerKind: 'room', ownerId: '', featureId: 'door' }],
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-request-debug-snapshot',
        requestId: 'runtime-debug',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-fast-forward-to-input',
        requestId: 'runtime-fast-forward',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-set-variable',
        requestId: 'runtime-set-variable',
        variableId: 'flag',
        value: true,
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-set-variable',
        requestId: 'runtime-set-variable-bad',
        variableId: 'flag',
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-reset-variable',
        requestId: 'runtime-reset-variable',
        variableId: 'flag',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-give-object',
        requestId: 'runtime-give-object',
        objectId: 'lamp',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-remove-inventory-object',
        requestId: 'runtime-remove-object',
        objectId: 'lamp',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-teleport-room',
        requestId: 'runtime-teleport-room',
        roomId: 'foyer',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-create-instance',
        requestId: 'runtime-create-instance',
        instanceKind: 'character',
        sourceKind: 'archetype',
        sourceId: 'guard-template',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-replace-instance-configuration',
        requestId: 'runtime-replace-instance',
        instanceKind: 'room',
        instanceId: 'runtime-room-1',
        sourceKind: 'effective',
        sourceId: 'foyer',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-clear-instance-configuration',
        requestId: 'runtime-clear-instance',
        instanceKind: 'interactable',
        instanceId: 'runtime-interactable-2',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-destroy-instance',
        requestId: 'runtime-destroy-instance',
        instanceKind: 'character',
        instanceId: 'runtime-character-3',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-retarget-room-exit',
        requestId: 'runtime-retarget-exit',
        roomId: 'runtime-room-1',
        exitId: 'east',
        targetRoomId: 'foyer',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'runtime-create-instance',
        requestId: 'runtime-create-instance-bad',
        instanceKind: 'scene',
        sourceKind: 'compiled',
        sourceId: 'opening',
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'load-preview-document',
        requestId: 'r1',
        document: { kind: 'unknown' },
      }),
    ).toBe(false);
    const legacyLayoutMode = `ui-${'layout'}`;
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-mode',
        requestId: 'r2',
        mode: legacyLayoutMode,
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({ version: 1, type: 'preview-interacted', interaction: 'pointer' }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({ version: 1, type: 'preview-interacted', interaction: 'hover' }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'preview-diagnostic',
        diagnostic: { severity: 'warning', message: 'Unsupported preview mode' },
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'command-result',
        requestId: 'runtime-debug',
        ok: true,
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'command-result',
        requestId: 'runtime-debug',
        ok: true,
        snapshot: {},
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'runtime-debug-event',
        requestId: 'runtime-set-variable',
        event: {
          kind: 'variable-set',
          debugOnly: true,
          label: 'Debug set variable',
          target: { type: 'variable', id: 'flag', collection: 'variables' },
          oldValue: false,
          newValue: true,
        },
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'runtime-debug-event',
        event: { kind: 'variable-set', debugOnly: false, label: 'bad' },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'runtime-fast-forward-result',
        requestId: 'runtime-fast-forward',
        result: {
          reason: 'choice-available',
          stepsApplied: 12,
          ticksApplied: 3,
          lastInput: 'continue',
          semanticInputBudget: 500,
          simulatedTickBudget: 300,
          stabilizationTickBudget: 20,
          finalSnapshot: {
            loaded: true,
            running: true,
            waiting: { kind: 'choice', canContinue: false },
            availableInputs: {
              continue: false,
              choices: [{ kind: 'dialogue', id: 'yes', label: 'Yes', enabled: true }],
              navigation: [],
              actions: [],
              verbOffers: [],
              verbMenuOpen: false,
              selectedSubjects: [],
              clickableTargets: [],
            },
            variables: [],
            inventory: [],
            selectedSubjects: [],
            diagnostics: [],
            dialoguePresentation: { stageSlots: [], mediaSlots: [] },
            saveSnapshot: {},
            publication: {
              revision: 1,
              presentationRevision: 1,
              observationCount: 0,
              actorCount: 0,
              interactableCount: 0,
              propCount: 0,
              environmentCount: 0,
              layoutCount: 0,
              desiredAudioCount: 0,
              gameplayInstances: [],
            },
          },
        },
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'runtime-fast-forward-result',
        requestId: 'bad',
        result: { reason: 'continue', stepsApplied: 1, ticksApplied: 0, finalSnapshot: {} },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'preview-snapshot',
        snapshotId: 's1',
        dataUrl: 'data:image/png;base64,test',
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'fps-counter',
        fps: 59.9,
        frameTimeMs: 16.69,
        fpsCap: 60,
      }),
    ).toBe(true);
  });

  it('accepts typed runtime debug snapshots and rejects malformed snapshots', () => {
    const snapshot = {
      requestId: 'runtime-debug',
      loaded: true,
      running: true,
      shellMode: 'game',
      runtimeMode: 'dialogue',
      entrypoint: { type: 'room', id: 'foyer', collection: 'rooms', label: 'Foyer' },
      currentEntity: { type: 'dialogue', id: 'intro', collection: 'dialogues', label: 'Intro' },
      currentRoomId: 'foyer',
      currentDialogueId: 'intro',
      waiting: { kind: 'choice', canContinue: false, reason: 'dialogue choices are available' },
      availableInputs: {
        continue: false,
        choices: [
          {
            kind: 'dialogue',
            id: 'ask-house',
            label: 'Ask about the house',
            enabled: true,
          },
        ],
        navigation: [{ exitId: 'east-exit', direction: 1, label: 'east', enabled: true }],
        actions: [
          {
            verbId: 'look',
            label: 'Look',
            bindingOrder: ['target'],
            selectedCount: 1,
            rank: 0,
            primary: true,
            enabled: true,
          },
        ],
        verbOffers: [
          {
            verbId: 'look',
            slotId: 'target',
            label: 'Look',
            bindingOrder: ['target'],
            rank: 0,
            primary: true,
          },
        ],
        verbMenuOpen: true,
        selectedSubjects: [
          { kind: 'character', id: 'guard' },
          { kind: 'interactable', id: 'lamp' },
        ],
        clickableTargets: [
          {
            kind: 'subject',
            subject: { kind: 'feature', ownerKind: 'room', ownerId: 'foyer', featureId: 'door' },
            label: 'Door',
          },
          { kind: 'exit', exitId: 'east-exit', label: 'East' },
        ],
      },
      variables: [
        {
          id: 'route',
          label: 'Route',
          type: 'string',
          value: 'main',
          dirty: true,
          overridden: true,
        },
      ],
      inventory: [
        {
          id: 'lamp',
          label: 'Lamp',
          selected: true,
          enabled: true,
          location: { type: 'custom_script', id: 'player', collection: 'scripts' },
        },
      ],
      selectedSubjects: [
        { kind: 'character', id: 'guard' },
        { kind: 'interactable', id: 'lamp' },
      ],
      diagnostics: [{ severity: 'warning', category: 'runtime', message: 'Example diagnostic' }],
      dialoguePresentation: {
        stageSlots: [
          {
            id: 'speaker-left',
            speakerSync: true,
            speaking: true,
            presentation: {
              characterId: 'guard',
              profileId: 'stage',
              poseId: 'idle',
              expressionId: 'neutral',
              appearanceId: null,
              position: 0,
              offset: { x: -24, y: 10 },
              scale: 1,
              visible: true,
              weight: 1,
            },
          },
        ],
        mediaSlots: [
          { id: 'evidence', visible: true, content: { kind: 'image', assetId: 'photo' } },
        ],
      },
      saveSnapshot: {
        readinessRevision: 3,
        canCapture: false,
        issues: [
          {
            reason: 5,
            code: 'checkpoint.presentation_barrier_active',
            message: 'A causal presentation operation is active.',
            hasBarrier: true,
          },
        ],
        presentationStatusRevision: 4,
        activeBarrierCount: 1,
        reconstructibleActivity: null,
        retained: {
          revision: 2,
          saveFileFormatVersion: 1,
          project: 'preview-protocol-test',
          projectVersion: '1',
          saveContract: 'test',
          playTimeMs: 1200,
        },
        replayDistance: {
          structuralGenerations: 0,
          timeGenerations: 2,
          playTimeMs: 3400,
        },
        thumbnailAvailable: false,
        thumbnailCapturePending: false,
      },
      publication: {
        revision: 8,
        presentationRevision: 5,
        observationCount: 2,
        actorCount: 1,
        interactableCount: 1,
        propCount: 0,
        environmentCount: 1,
        layoutCount: 2,
        desiredAudioCount: 1,
        gameplayInstances: [
          {
            kind: 'room',
            id: 'foyer',
            declared: true,
            provenance: 'declared',
            archetype: null,
            source: null,
          },
          {
            kind: 'interactable',
            id: 'runtime-interactable-3',
            declared: false,
            provenance: 'clone',
            archetype: null,
            source: 'lamp',
          },
        ],
      },
    };

    expect(isRuntimeDebugSnapshot(snapshot)).toBe(true);
    expect(isRuntimeDebugSnapshot({ ...snapshot, gameplayPaused: true })).toBe(true);
    expect(isRuntimeDebugSnapshot({ ...snapshot, gameplayPaused: 'yes' })).toBe(false);
    expect(
      isRuntimeDebugSnapshot({
        ...snapshot,
        dialoguePresentation: {
          ...snapshot.dialoguePresentation,
          stageSlots: [
            {
              ...snapshot.dialoguePresentation.stageSlots[0],
              presentation: {
                ...snapshot.dialoguePresentation.stageSlots[0]!.presentation!,
                position: 4,
              },
            },
          ],
        },
      }),
    ).toBe(false);
    expect(isRuntimeDebugSnapshot({ ...snapshot, itemStacks: [] })).toBe(false);
    expect(
      isRuntimeDebugSnapshot({
        ...snapshot,
        selectedSubjects: [{ kind: 'item-stack', id: 'coins' }],
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'runtime-debug-snapshot',
        requestId: 'runtime-debug',
        snapshot,
      }),
    ).toBe(true);
    expect(
      isRuntimeDebugSnapshot({ ...snapshot, waiting: { kind: 'blocked', canContinue: false } }),
    ).toBe(false);
    expect(isRuntimeDebugSnapshot({ ...snapshot, saveSnapshot: [] })).toBe(false);
    expect(
      isRuntimeDebugSnapshot({
        ...snapshot,
        saveSnapshot: { ...snapshot.saveSnapshot, canCapture: 'yes' },
      }),
    ).toBe(false);
    expect(
      isRuntimeDebugSnapshot({
        ...snapshot,
        publication: { ...snapshot.publication, layoutCount: -1 },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'runtime-debug-snapshot',
        snapshot: { ...snapshot, diagnostics: [{ severity: 'fatal', message: 'bad' }] },
      }),
    ).toBe(false);

    const devtoolsSnapshot = {
      host: {
        platform: 'SDL3',
        renderer: 'OpenGL',
        gpu: { vendor: 'Microsoft', device: 'D3D12 (NVIDIA)', acceleration: 'hardware' },
        videoHardware: { backend: 'va-api-vp9', status: 'unavailable', reason: 'No DRM device' },
        videoOccurrences: [
          {
            identity: 'video',
            backend: 'libvpx-vp9',
            mode: 'software',
            fallbackReason: 'No usable hardware decoder',
          },
        ],
        hostGeneration: 12,
        surface: {
          logicalWidth: 1280,
          logicalHeight: 720,
          framebufferWidth: 2560,
          framebufferHeight: 1440,
          framebufferScaleX: 2,
          framebufferScaleY: 2,
        },
      },
      input: {
        referenceX: 640,
        referenceY: 360,
        pointerValid: true,
        lastEvent: 'mouse-motion',
        debugProcessed: true,
        debugConsumed: false,
        runtimeUiProcessed: true,
        runtimeUiConsumed: false,
        runtimeUiWantsPointer: false,
        gameplayEvent: true,
        gameplayAdmitted: true,
        gameplayBlockReason: 'none',
        governingLayout: null,
        governingLayoutMode: 'none',
      },
      rmluiDebugger: { available: true, visible: false, context: 'runtime-ui' },
      rmlui: [
        {
          name: 'game-ui',
          label: 'Game UI — runtime-ui',
          lifecycleIdentity: 'game-ui:0:0:gameplay:normal:gameplay:ui-inherit-text-inherit',
          plane: 'game-ui',
          clock: 'gameplay',
          inputMode: 'normal',
          owner: 'gameplay',
          scaleDomain: 'ui-inherit-text-inherit',
          compositionGroup: 0,
          compatibilityGroup: 0,
          width: 1280,
          height: 720,
          mediaQueryWidth: 1280,
          mediaQueryHeight: 720,
          requestedUiScale: 1,
          textScaleFactor: 1,
          referenceToContextScaleX: 1,
          referenceToContextScaleY: 1,
          uiRasterScaleX: 2,
          uiRasterScaleY: 2,
          fontRasterScale: 2,
          hasInspectableDocuments: true,
          mouseInteracting: false,
          recentEventProcessed: true,
          recentEventConsumed: false,
          hover: {
            documentId: 'hud',
            tag: 'button',
            id: 'continue',
            classes: 'primary',
            pointerEvents: 'auto',
          },
          focus: null,
        },
      ],
      stage: {
        controllerMode: null,
        nodes: [],
        outputs: [],
        hit: null,
        referenceX: 640,
        referenceY: 360,
        pointerValid: true,
        captureActive: false,
        underPointer: 'room/foyer/hotspot/door',
        hovered: 'room/foyer/hotspot/door',
        pressed: null,
        hotspots: [
          {
            identity: 'room/foyer/hotspot/door',
            label: 'Door',
            conditionEligible: true,
            targetAvailable: true,
            target: 'room/foyer/exit/hall',
            highlight: 'default',
            cursor: 'system:0',
            preparedHitTarget: true,
            hitTestOrder: 0,
            inputOrder: 10,
            hitShape: 'rect',
            hitShapeX: 0.1,
            hitShapeY: 0.2,
            hitShapeWidth: 0.3,
            hitShapeHeight: 0.4,
            hitBoundsX: 10,
            hitBoundsY: 20,
            hitBoundsWidth: 100,
            hitBoundsHeight: 80,
            underPointer: true,
            hovered: true,
            pressed: false,
          },
        ],
      },
      tooling: {
        previewRunning: true,
        renderPerfLogging: false,
        nativeDebugUiAvailable: false,
        nativeDebugUiEnabled: false,
      },
      runtime: snapshot,
    };
    expect(isDevtoolsSnapshot(devtoolsSnapshot)).toBe(true);
    const cameraNode = {
      key: {
        owner: { kind: 'scene', id: 'foyer', instance: '1' },
        slot: 'main',
        compositionInstances: [],
        terminal: ['camera'],
      },
      authored: { kind: 'stage', record: 'foyer-stage', path: ['camera'] },
      occurrence: '18446744073709551614',
      parent: null,
      visible: true,
      attachments: ['camera'],
      transient: false,
      controllerState: null,
      controllerFault: null,
    };
    const panelNode = {
      ...cameraNode,
      key: { ...cameraNode.key, terminal: ['camera', 'panel'] },
      authored: { ...cameraNode.authored, path: ['camera', 'panel'] },
      occurrence: '18446744073709551615',
      parent: cameraNode.occurrence,
      attachments: ['layout-surface', 'input-region'],
    };
    const spatialHit = {
      node: panelNode.occurrence,
      region: 'panel-input',
      localPosition: [1, 2, 0],
      worldPosition: [1, 2, 3],
      rayDistance: 3,
      uv: [0.25, 0.5],
      surfaceNormal: [0, 0, 1],
    };
    const stage = {
      ...devtoolsSnapshot.stage,
      nodes: [cameraNode, panelNode],
      outputs: [
        {
          camera: cameraNode.occurrence,
          viewport: [0, 0, 1920, 1080],
          surface: null,
          projection: 'perspective',
          admitsInput: true,
          transforms: [
            {
              occurrence: panelNode.occurrence,
              world: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1],
            },
          ],
        },
      ],
      hit: spatialHit,
    };
    expect(isDevtoolsSnapshot({ ...devtoolsSnapshot, stage })).toBe(true);
    const controllerNode = {
      ...cameraNode,
      attachments: ['controller'],
      controllerState: 'faulted',
      controllerFault: 'controller callback failed',
    };
    const spawnedNode = { ...panelNode, transient: true };
    const liveStage = {
      ...stage,
      controllerMode: 'live-paused',
      nodes: [controllerNode, spawnedNode],
    };
    expect(isDevtoolsSnapshot({ ...devtoolsSnapshot, stage: liveStage })).toBe(true);
    expect(
      isDevtoolsSnapshot({
        ...devtoolsSnapshot,
        stage: { ...liveStage, controllerMode: 'neutral' },
      }),
    ).toBe(false);
    expect(
      isDevtoolsSnapshot({
        ...devtoolsSnapshot,
        stage: { ...liveStage, nodes: [{ ...controllerNode, controllerFault: null }, spawnedNode] },
      }),
    ).toBe(false);
    const continuousText = {
      ...panelNode,
      key: {
        ...panelNode.key,
        owner: { kind: 'continuous-stage', id: 'foyer-stage', instance: null },
      },
      attachments: ['text'],
    };
    expect(
      isDevtoolsSnapshot({
        ...devtoolsSnapshot,
        stage: { ...stage, nodes: [cameraNode, continuousText] },
      }),
    ).toBe(true);
    for (const owner of [
      { kind: 'continuous-stage', id: null, instance: null },
      { kind: 'continuous-stage', id: 'foyer-stage', instance: '1' },
    ]) {
      expect(
        isDevtoolsSnapshot({
          ...devtoolsSnapshot,
          stage: {
            ...stage,
            nodes: [cameraNode, { ...continuousText, key: { ...continuousText.key, owner } }],
          },
        }),
      ).toBe(false);
    }
    expect(
      isDevtoolsSnapshot({
        ...devtoolsSnapshot,
        stage: { ...stage, nodes: [panelNode, cameraNode] },
      }),
    ).toBe(false);
    expect(
      isDevtoolsSnapshot({
        ...devtoolsSnapshot,
        stage: { ...stage, hit: { ...spatialHit, node: '123' } },
      }),
    ).toBe(false);
    expect(
      isDevtoolsSnapshot({
        ...devtoolsSnapshot,
        stage: { ...stage, hit: { ...spatialHit, uv: [Infinity, 0] } },
      }),
    ).toBe(false);
    const { stage: oldWorld, ...withoutStage } = devtoolsSnapshot;
    expect(isDevtoolsSnapshot({ ...withoutStage, world: oldWorld })).toBe(false);
    expect(isDevtoolsSnapshot({ ...devtoolsSnapshot, rmluiDebugger: undefined })).toBe(false);
    expect(
      isDevtoolsSnapshot({
        ...devtoolsSnapshot,
        rmluiDebugger: { available: true, visible: 'yes', context: 'runtime-ui' },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'devtools-snapshot',
        requestId: 'devtools-debug',
        snapshot: devtoolsSnapshot,
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'devtools-request-snapshot',
        requestId: 'devtools-debug',
      }),
    ).toBe(true);
    const consoleDelta = {
      afterSequence: '4',
      earliestRetainedSequence: '2',
      latestSequence: '6',
      lostRecordCount: '0',
      historyGap: false,
      records: [
        {
          sequence: '5',
          globalSequence: '9',
          hostGeneration: '2',
          runtimeGeneration: '7',
          frame: '39',
          severity: 'warning',
          category: 'lua',
          message: 'careful',
          source: { chunk: 'project:/scripts/main.lua', line: 12 },
          generationMarker: false,
        },
      ],
    };
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'devtools-console-delta',
        delta: consoleDelta,
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'devtools-clear-console',
        requestId: 'clear-console',
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'devtools-console-delta',
        delta: { ...consoleDelta, latestSequence: 6 },
      }),
    ).toBe(false);
    const traceDelta = {
      afterSequence: '6',
      earliestRetainedSequence: '2',
      latestSequence: '8',
      lostRecordCount: '0',
      historyGap: false,
      records: [
        {
          sequence: '8',
          firstSequence: '7',
          globalSequence: '10',
          firstGlobalSequence: '8',
          hostGeneration: '2',
          runtimeGeneration: '7',
          kind: 'input-routing',
          category: 'input',
          repeatCount: 2,
          firstFrame: '40',
          lastFrame: '41',
          input: {
            event: 'mouse-motion',
            hostX: 320,
            hostY: 180,
            referenceX: 640,
            referenceY: 360,
            mouseButton: null,
            wheelX: null,
            wheelY: null,
            referenceValid: true,
            debugProcessed: true,
            debugConsumed: false,
            runtimeUiProcessed: true,
            runtimeUiConsumed: false,
            runtimeUiWantsPointer: false,
            gameplayEvent: true,
            gameplayAdmitted: true,
            gameplayBlockReason: 'none',
            governingLayout: null,
            governingLayoutMode: 'none',
            rmluiHover: {
              context: 'game-ui',
              documentId: 'hud',
              tag: 'button',
              id: 'continue',
              classes: 'primary',
              pointerEvents: 'auto',
            },
            rmluiFocus: null,
            worldEvaluated: true,
            worldConsumed: false,
            worldHit: 'room/foyer/hotspot/door',
            worldHovered: 'room/foyer/hotspot/door',
            worldPressed: null,
            worldTarget: null,
            spatial: {
              evaluated: true,
              hit: spatialHit,
              layoutSurfaceCandidate: 'panel-document',
              layoutSurfaceDocuments: ['panel-document'],
              layoutSurfaceConsumed: true,
            },
          },
          debuggerMutation: null,
          detail: '',
          generationMarker: false,
        },
      ],
    };
    expect(
      isPreviewToEditorMessage({ version: 1, type: 'devtools-trace-delta', delta: traceDelta }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'devtools-trace-delta',
        delta: {
          ...traceDelta,
          records: [
            {
              ...traceDelta.records[0],
              sequence: '9',
              firstSequence: '9',
              globalSequence: '11',
              firstGlobalSequence: '11',
              kind: 'debugger-mutation',
              category: 'debugger',
              repeatCount: 1,
              input: null,
              debuggerMutation: {
                sourceFrontend: 'editor-react',
                operation: 'set variable trust',
              },
              detail: 'editor-react: set variable trust',
            },
          ],
        },
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'devtools-trace-delta',
        delta: {
          ...traceDelta,
          records: [
            {
              ...traceDelta.records[0],
              kind: 'debugger-mutation',
              input: null,
              debuggerMutation: { sourceFrontend: 7, operation: 'set variable trust' },
            },
          ],
        },
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'devtools-clear-trace',
        requestId: 'clear-trace',
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'devtools-trace-delta',
        delta: { ...traceDelta, records: [{ ...traceDelta.records[0], repeatCount: 0 }] },
      }),
    ).toBe(false);

    const debugReport = {
      formatVersion: 1,
      build: {
        engineVersion: '1.0.0',
        buildConfiguration: 'RelWithDebInfo',
        targetPlatform: 'Emscripten',
        hostPlatform: 'SDL3',
        renderer: 'WebGL',
      },
      capabilities: [
        'devtools-snapshot-v1',
        'devtools-console-v1',
        'devtools-trace-v1',
        'devtools-debug-report-v1',
      ],
      snapshot: devtoolsSnapshot,
      diagnostics: [
        {
          code: 'runtime.example',
          severity: 'warning',
          message: 'Example warning',
          sourcePath: 'project:/scripts/main.lua',
          jsonPointer: '',
          causes: [],
        },
      ],
      rmlui: {
        contexts: devtoolsSnapshot.rmlui,
        debugger: devtoolsSnapshot.rmluiDebugger,
      },
      console: { ...consoleDelta, afterSequence: '0' },
      trace: { ...traceDelta, afterSequence: '0' },
    };
    expect(isDevtoolsDebugReport(debugReport)).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'devtools-request-debug-report',
        requestId: 'debug-report',
      }),
    ).toBe(true);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'devtools-debug-report',
        requestId: 'debug-report',
        report: debugReport,
      }),
    ).toBe(true);
    expect(isDevtoolsDebugReport({ ...debugReport, formatVersion: 2 })).toBe(false);
    expect(
      isDevtoolsDebugReport({
        ...debugReport,
        console: { ...debugReport.console, lostRecordCount: 3 },
      }),
    ).toBe(false);
    expect(isDevtoolsSnapshot({ ...devtoolsSnapshot, runtime: {} })).toBe(false);
    const { gpu: _gpu, ...oldHost } = devtoolsSnapshot.host;
    expect(isDevtoolsSnapshot({ ...devtoolsSnapshot, host: oldHost })).toBe(false);
    for (const host of [
      {
        ...devtoolsSnapshot.host,
        gpu: { ...devtoolsSnapshot.host.gpu, acceleration: 'available' },
      },
      {
        ...devtoolsSnapshot.host,
        videoHardware: { ...devtoolsSnapshot.host.videoHardware, status: 'supported' },
      },
      {
        ...devtoolsSnapshot.host,
        videoOccurrences: [{ ...devtoolsSnapshot.host.videoOccurrences[0], mode: 'gpu' }],
      },
      { ...devtoolsSnapshot.host, gpu: { ...devtoolsSnapshot.host.gpu, unexpected: true } },
    ])
      expect(isDevtoolsSnapshot({ ...devtoolsSnapshot, host })).toBe(false);
    expect(
      isDevtoolsSnapshot({
        ...devtoolsSnapshot,
        host: { ...devtoolsSnapshot.host, hostGeneration: 0 },
      }),
    ).toBe(false);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-shortcut-mode',
        requestId: 'shortcut-mode-1',
        mode: 'passive-preview',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-shortcut-mode',
        requestId: 'shortcut-mode-2',
        mode: 'edit',
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-preview-shortcut-mode',
        requestId: 'shortcut-mode-bad',
        mode: 'unrelated',
      }),
    ).toBe(false);

    const shortcuts = effectiveViewportShortcutBindings(
      {
        'viewport.move': 'Mod+Alt+M',
        'viewport.rotate': null,
        'viewport.toggleCameraPreview': 'C',
      },
      'linux',
    );
    expect(shortcuts['viewport.move']).toEqual([
      { ctrl: true, meta: false, alt: true, shift: false, key: 'M' },
    ]);
    expect(shortcuts['viewport.rotate']).toEqual([]);
    expect(
      matchesStageViewportShortcutBinding(
        { ctrlKey: true, metaKey: false, altKey: true, shiftKey: false, key: 'm', code: 'KeyM' },
        shortcuts['viewport.move'][0]!,
      ),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-stage-viewport-edit',
        requestId: 'viewport-shortcuts-ok',
        configuration: {
          configurationId: 'cfg-1',
          routeId: 'lease-1',
          projectInstanceId: 'proj-1',
          recordId: 'stage-1',
          revision: 'sha256:' + 'a'.repeat(64),
          nodePath: [],
          viewportShortcuts: shortcuts,
        },
      }),
    ).toBe(true);
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-stage-viewport-edit',
        requestId: 'viewport-shortcuts-bad',
        configuration: {
          configurationId: 'cfg-1',
          routeId: 'lease-1',
          projectInstanceId: 'proj-1',
          recordId: 'stage-1',
          revision: 'sha256:' + 'a'.repeat(64),
          nodePath: [],
          viewportShortcuts: {
            ...shortcuts,
            'viewport.move': [{ ctrl: false, meta: false, alt: false, shift: false }],
          },
        },
      }),
    ).toBe(false);
    expect(
      isPreviewToEditorMessage({
        version: 1,
        type: 'stage-viewport-shortcut',
        configurationId: 'cfg-1',
        routeId: 'lease-1',
        tool: 'toggleCameraPreview',
      }),
    ).toBe(true);
  });

  it('rejects handshakes from the wrong source, origin, or token', () => {
    const iframeWindow = window;
    const session: EnginePreviewSession = {
      url: 'http://127.0.0.1:5000/?sessionToken=good',
      origin: 'http://127.0.0.1:5000',
      sessionToken: 'good',
    };
    const makeEvent = (source: Window | null, origin: string, sessionToken: string) =>
      ({
        source,
        origin,
        data: { type: 'noveltea-preview-hello', version: 1, sessionToken },
      }) as MessageEvent;

    expect(
      validatePreviewHandshake(
        makeEvent(iframeWindow, session.origin, 'good'),
        iframeWindow,
        session,
      ),
    ).toBe(true);
    expect(
      validatePreviewHandshake(makeEvent(null, session.origin, 'good'), iframeWindow, session),
    ).toBe(false);
    expect(
      validatePreviewHandshake(
        makeEvent(iframeWindow, 'http://127.0.0.1:1', 'good'),
        iframeWindow,
        session,
      ),
    ).toBe(false);
    expect(
      validatePreviewHandshake(
        makeEvent(iframeWindow, session.origin, 'bad'),
        iframeWindow,
        session,
      ),
    ).toBe(false);
  });
});

it('validates focused Controller commands and typed Activity inputs', () => {
  const command = {
    version: 1,
    type: 'set-focused-controller-mode',
    requestId: 'controller',
    generation: 4,
    requestSeq: 2,
    action: 'play',
  };
  expect(isEditorToPreviewMessage(command)).toBe(true);
  expect(
    isEditorToPreviewMessage({
      ...command,
      inputs: { count: 7, enabled: true, image: { kind: 'asset', id: 'image' } },
    }),
  ).toBe(true);
  for (const invalid of [
    { generation: 0 },
    { requestSeq: 1.5 },
    { action: 'run' },
    { inputs: { count: null } },
    { inputs: { 'bad/name': true } },
    { inputs: { asset: { $ref: { collection: 'assets', id: 'asset' } } } },
    { action: 'pause', inputs: {} },
    { action: 'reset', inputs: {} },
    { extra: true },
  ])
    expect(isEditorToPreviewMessage({ ...command, ...invalid })).toBe(false);
});

it('validates runtime-install-prepared-video commands and deferredVideoWait snapshots', () => {
  const validCommand = {
    version: 1,
    type: 'runtime-install-prepared-video',
    requestId: 'install-1',
    videoHandle: 'a'.repeat(32),
    sessionGeneration: '2',
    waitGeneration: '5',
  };
  expect(isEditorToPreviewMessage(validCommand)).toBe(true);
  for (const invalid of [
    { videoHandle: 'not-hex' },
    { sessionGeneration: '-1' },
    { waitGeneration: '1.5' },
    { extra: true },
  ]) {
    expect(isEditorToPreviewMessage({ ...validCommand, ...invalid })).toBe(false);
  }

  const baseSnapshot = {
    loaded: true,
    running: true,
    waiting: { kind: 'none', canContinue: false },
    availableInputs: {
      continue: false,
      choices: [],
      navigation: [],
      actions: [],
      verbOffers: [],
      verbMenuOpen: false,
      selectedSubjects: [],
      clickableTargets: [],
    },
    variables: [],
    inventory: [],
    selectedSubjects: [],
    diagnostics: [],
    dialoguePresentation: { stageSlots: [], mediaSlots: [] },
    saveSnapshot: {},
    publication: {
      revision: 1,
      presentationRevision: 1,
      observationCount: 0,
      actorCount: 0,
      interactableCount: 0,
      propCount: 0,
      environmentCount: 0,
      layoutCount: 0,
      desiredAudioCount: 0,
      gameplayInstances: [],
    },
  };
  expect(
    isPreviewToEditorMessage({
      version: 1,
      type: 'runtime-debug-snapshot',
      snapshot: {
        ...baseSnapshot,
        deferredVideoWait: {
          sessionGeneration: '2',
          waitGeneration: '5',
          assetIds: ['late-clip'],
        },
      },
    }),
  ).toBe(true);
  expect(
    isPreviewToEditorMessage({
      version: 1,
      type: 'runtime-debug-snapshot',
      snapshot: {
        ...baseSnapshot,
        deferredVideoWait: {
          sessionGeneration: '2',
          waitGeneration: '5',
          assetIds: [],
        },
      },
    }),
  ).toBe(false);
  expect(
    isPreviewToEditorMessage({
      version: 1,
      type: 'runtime-debug-snapshot',
      snapshot: {
        ...baseSnapshot,
        simulatedVideos: ['late-clip'],
      },
    }),
  ).toBe(true);
  expect(
    isPreviewToEditorMessage({
      version: 1,
      type: 'runtime-debug-snapshot',
      snapshot: {
        ...baseSnapshot,
        simulatedVideos: [''],
      },
    }),
  ).toBe(false);
});

it('validates placeholder video timing conversion and runtime-install-placeholder-video commands', async () => {
  const { buildPlaceholderVideoTiming } = await import('../../shared/preview-protocol');
  const built = buildPlaceholderVideoTiming({
    assetId: 'late-clip',
    timing: { sampleTimesMs: [0, 100, 250], endpointMs: 400, width: 640, height: 360 },
    markers: [{ id: 'cue', timeMs: 250 }],
  });
  expect(built.ok).toBe(true);
  if (!built.ok) return;
  expect(built.placeholderVideo.samples).toEqual([
    { durationMs: 100 },
    { durationMs: 150 },
    { durationMs: 150 },
  ]);
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'runtime-install-placeholder-video',
      requestId: 'sim-1',
      sessionGeneration: '2',
      waitGeneration: '5',
      placeholderVideo: built.placeholderVideo,
    }),
  ).toBe(true);
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'runtime-install-placeholder-video',
      requestId: 'sim-2',
      sessionGeneration: '2',
      waitGeneration: '5',
      placeholderVideo: { ...built.placeholderVideo, durationMs: 999 },
    }),
  ).toBe(false);

  expect(buildPlaceholderVideoTiming({ assetId: 'late-clip', timing: null })).toMatchObject({
    ok: false,
    code: 'missing-timing',
  });
  expect(
    buildPlaceholderVideoTiming({
      assetId: 'late-clip',
      timing: { sampleTimesMs: [0, 200, 100], endpointMs: 400 },
    }),
  ).toMatchObject({
    ok: false,
    code: 'invalid-timing',
  });
  expect(
    buildPlaceholderVideoTiming({
      assetId: 'late-clip',
      timing: { sampleTimesMs: [0, 100], endpointMs: 200 },
      markers: [{ id: 'late-cue', timeMs: 300 }],
    }),
  ).toMatchObject({
    ok: false,
    code: 'invalid-markers',
  });
});

it('validates selection- and revision-scoped viewport inspection commands and snapshots', () => {
  const validInspection = {
    projectInstanceId: 'proj-1',
    recordId: 'hall',
    revision: 'rev-1',
    requestSeq: 3,
    selectionPath: ['rig', 'composition:', 'hair'],
    mode: 'deformation-weights' as const,
    weightChannel: 'g' as const,
    showNeutralGrid: true,
    showDisplacedGrid: true,
    showConservativeBounds: true,
    showRenderSurfacePreview: true,
    output: null,
  };
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'set-stage-viewport-inspection',
      requestId: 'insp-1',
      inspection: validInspection,
    }),
  ).toBe(true);
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'set-stage-viewport-inspection',
      requestId: 'insp-clear',
      inspection: null,
    }),
  ).toBe(true);
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'set-stage-viewport-inspection',
      requestId: 'insp-bad-seq',
      inspection: { ...validInspection, requestSeq: 0 },
    }),
  ).toBe(false);
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'set-stage-viewport-inspection',
      requestId: 'insp-bad-mode',
      inspection: { ...validInspection, mode: 'unknown' },
    }),
  ).toBe(false);

  for (const [output, valid] of [
    [{ index: 1, mode: 'hdr-intensity' }, true],
    [{ index: -1, mode: 'final' }, false],
    [{ index: 0, mode: 'glow' }, false],
    [undefined, false],
  ] as const)
    expect(
      isEditorToPreviewMessage({
        version: 1,
        type: 'set-stage-viewport-inspection',
        requestId: 'insp-output',
        inspection: { ...validInspection, output },
      }),
      JSON.stringify(output),
    ).toBe(valid);

  const output = {
    index: 1,
    mode: 'bloom',
    resolved: true,
    width: 640,
    height: 360,
    requestedPipeline: 'hdr',
    effectivePipeline: 'sdr',
    format: 'rgba8',
    passes: 2,
    bytes: 1843200,
    fallbackReason: 'RGBA16F framebuffer is unsupported.',
    failure: '',
    unavailable: {
      final: null,
      'no-postprocess': 'no-postprocess',
      'bloom-threshold': 'hdr-fallback',
      bloom: 'hdr-fallback',
      'hdr-intensity': 'hdr-fallback',
    },
  };
  const snapshot = (report: unknown) =>
    isPreviewToEditorMessage({
      version: 1,
      type: 'stage-viewport-inspection',
      requestId: 'insp-1',
      snapshot: {
        projectInstanceId: 'proj-1',
        recordId: 'hall',
        revision: 'rev-1',
        requestSeq: 3,
        selectionPath: ['rig', 'composition:', 'hair'],
        mode: 'deformation-weights',
        weightChannel: 'g',
        selectionResolved: true,
        hasCompositing: true,
        hasVisualMask: true,
        hasDeformation: true,
        hasDeformationWeights: true,
        hasGrid: true,
        gridCols: 8,
        gridRows: 4,
        hasLocalGroupBounds: true,
        isClipped: false,
        missingContext: false,
        surfacePoolUsed: 2,
        surfacePoolCapacity: 32,
        producerUsed: 2,
        producerCapacity: 24,
        viewUsed: 6,
        viewCapacity: 48,
        effectWorkingSetBytes: 262144,
        effectWorkingSetCapacityBytes: 268435456,
        flattenedGroups: 1,
        maxFlattenDepth: 1,
        blurredGroups: 1,
        liveOutputSurfaces: 0,
        surfaces: [
          {
            kind: 'group',
            label: 'group#2',
            width: 256,
            height: 256,
            bytes: 262144,
            filterViews: 2,
            depth: false,
          },
        ],
        diagnostics: [],
        audioReadouts: [],
        output: report,
      },
    });
  expect(snapshot(null)).toBe(true);
  expect(snapshot(output)).toBe(true);
  expect(snapshot({ ...output, unavailable: { final: null } })).toBe(false);
});

it('validates ephemeral focused layout feed image messages', () => {
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'set-focused-layout-feed-image',
      requestId: 'feed-1',
      port: 'evidence_cam',
      image: null,
    }),
  ).toBe(true);
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'set-focused-layout-feed-image',
      requestId: 'feed-2',
      port: 'evidence-cam',
      image: { width: 2, height: 2, rgbaBase64: 'AAAAAAAAAAAAAAAAAAAAAA==' },
    }),
  ).toBe(true);
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'set-focused-layout-feed-image',
      requestId: 'feed-bad-port',
      port: 'InvalidPort',
      image: null,
    }),
  ).toBe(false);
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'set-focused-layout-feed-image',
      requestId: 'feed-bad-size',
      port: 'evidence_cam',
      image: { width: 4096, height: 2, rgbaBase64: 'AAAA' },
    }),
  ).toBe(false);
  expect(
    isEditorToPreviewMessage({
      version: 1,
      type: 'clear-focused-layout-feed-images',
      requestId: 'feed-clear',
    }),
  ).toBe(true);
});
