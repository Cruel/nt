import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { describe, expect, it, vi } from 'vite-plus/test';
import { BuiltinViewportScene } from '@/preview/builtin-viewport-scene';
import { defaultWorldViewportStyle } from '../../shared/preview-protocol';
import type { FocusedRecordPreviewDocument } from '../../shared/focused-preview-contracts';

interface FocusedCommandHarness {
  enqueueCommand(message: Record<string, unknown>): void;
  stagingController(requestId: string): AbortController | undefined;
  applySequence(): number;
  queuedCommands(): Record<string, unknown>[];
}

function createFocusedCommandHarness(builtinViewportDemo = false): FocusedCommandHarness {
  const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
  const start = widget.indexOf('function isFocusedEditorDocumentCommand(');
  const end = widget.indexOf('\n    function rejectSupersededFocusedCommand', start);
  expect(start).toBeGreaterThanOrEqual(0);
  expect(end).toBeGreaterThan(start);
  const implementation = widget.slice(start, end);
  const drainCommands = vi.fn();
  const context = {
    focusedApplySequence: 0,
    focusedActiveStagingController: null as AbortController | null,
    focusedStagingControllers: new Map<string, AbortController>(),
    commandQueue: [] as Record<string, unknown>[],
    AbortController,
    drainCommands,
    builtinViewportDemo,
    builtinIdentity: 'builtin:viewport-demo:',
    builtinStageId: 'viewport-demo',
    failCommand: vi.fn(),
    enqueue: null as FocusedCommandHarness['enqueueCommand'] | null,
    stagingController: null as FocusedCommandHarness['stagingController'] | null,
    applySequence: null as FocusedCommandHarness['applySequence'] | null,
    queuedCommands: null as FocusedCommandHarness['queuedCommands'] | null,
  };
  vm.runInNewContext(
    `${implementation}
enqueue = enqueueCommand;
stagingController = (requestId) => focusedStagingControllers.get(requestId);
applySequence = () => focusedApplySequence;
queuedCommands = () => [...commandQueue];`,
    context,
  );
  if (
    !context.enqueue ||
    !context.stagingController ||
    !context.applySequence ||
    !context.queuedCommands
  )
    throw new Error('Focused command ingress harness did not load.');
  return {
    enqueueCommand: context.enqueue,
    stagingController: context.stagingController,
    applySequence: context.applySequence,
    queuedCommands: context.queuedCommands,
  };
}

describe('preview widget focused command ingress', () => {
  it('forwards speech samples only to the matching native generation', () => {
    const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
    const implementation = widget.slice(
      widget.indexOf('function setFocusedPreviewSampleTime('),
      widget.indexOf('function applyStageTransientPatch('),
    );
    const ccall = vi.fn(() => 1);
    const command = vm.runInNewContext(
      `${implementation}
setFocusedPreviewSampleTime`,
      {
        protocolVersion: 1,
        focusedApplySequence: 4,
        nativeExportAvailable: () => true,
        Module: { ccall },
        send: vi.fn(),
      },
    );
    const speechAudition = { rms: 0.125, keyframes: [{ timeMs: 100, weights: { aa: 0.5 } }] };
    const sample = {
      generation: 4,
      requestSeq: 1,
      sampleTimeMs: 100,
      requestId: 'speech',
      speechAudition,
    };
    expect(() => command({ ...sample, generation: 3 })).toThrow();
    expect(ccall).not.toHaveBeenCalled();
    command(sample);
    const { requestId: _requestId, ...payload } = sample;
    expect(ccall).toHaveBeenCalledWith(
      'noveltea_preview_set_focused_sample_time',
      'number',
      ['string'],
      [
        JSON.stringify({
          protocol: 'noveltea.focused-preview-sample-time',
          protocolVersion: 1,
          ...payload,
        }),
      ],
    );
    const scrub = {
      generation: 4,
      requestSeq: 2,
      sampleTimeMs: 120,
      requestId: 'scrub',
      revealMode: 'click-ahead',
      dialogueSpeechScrub: {
        voice: null,
        expressions: [
          { id: 'cue', start: 1, end: 2, order: 0, expressionId: 'smile', weight: 0.5 },
        ],
      },
    };
    expect(() => command({ ...scrub, generation: 3 })).toThrow('stale');
    expect(() => command({ ...scrub, speechAudition })).toThrow('invalid');
    command(scrub);
    const { requestId: _scrubRequestId, ...scrubPayload } = scrub;
    expect(ccall).toHaveBeenLastCalledWith(
      'noveltea_preview_set_focused_sample_time',
      'number',
      ['string'],
      [
        JSON.stringify({
          protocol: 'noveltea.focused-preview-sample-time',
          protocolVersion: 1,
          ...scrubPayload,
        }),
      ],
    );
  });

  it('passes only the active focused Simulation generation to native code', () => {
    const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
    const implementation = widget.slice(
      widget.indexOf('let lastSimulationState ='),
      widget.indexOf('function setFocusedControllerMode('),
    );
    const ccall = vi.fn(() => 1);
    const send = vi.fn();
    const command = vm.runInNewContext(`${implementation}\ncontrolFocusedSimulation`, {
      protocolVersion: 1,
      runtimeReady: false,
      previewActivityActive: true,
      previewActivityVisible: true,
      focusedApplySequence: 4,
      document: { hidden: false },
      nativeExportAvailable: () => true,
      Module: { ccall },
      send,
    });
    expect(() => command({ generation: 3, action: 'step' })).toThrow();
    expect(ccall).not.toHaveBeenCalled();
    command({ generation: 4, action: 'speed', value: 0.5, requestId: 'sim' });
    expect(ccall).toHaveBeenCalledWith(
      'noveltea_preview_control_simulation',
      'number',
      ['string'],
      [JSON.stringify({ protocolVersion: 1, generation: 4, action: 'speed', value: 0.5 })],
    );
    expect(send).toHaveBeenCalledWith({
      version: 1,
      type: 'command-result',
      requestId: 'sim',
      ok: true,
    });
    command({ generation: 4, action: 'burst', requestId: 'burst' });
    expect(ccall).toHaveBeenCalledWith(
      'noveltea_preview_control_simulation',
      'number',
      ['string'],
      [JSON.stringify({ protocolVersion: 1, generation: 4, action: 'burst' })],
    );
  });

  it.each(['world-3d', 'canvas-2d'] as const)(
    'admits the actual %s Settings scene and style through the built-in command boundary',
    async (space) => {
      const harness = createFocusedCommandHarness(true);
      const scene = new BuiltinViewportScene(
        {
          applyFocusedEditorDocument: async (document) => {
            const message = {
              type: 'apply-focused-editor-document',
              requestId: 'demo',
              version: 1,
              document,
            };
            harness.enqueueCommand(message);
            if (!harness.queuedCommands().includes(message))
              throw new Error('Command is not available in the built-in viewport.');
            return {
              disposition: 'applied',
              kind: 'stage-preview',
              recordId: document.recordId,
              projectInstanceId: document.projectInstanceId,
              revision: document.revision,
              resourceStageGeneration: 1,
            };
          },
          applyStageTransformDelta: vi.fn(),
          setStageViewportEdit: vi.fn().mockResolvedValue(undefined),
          clearStageViewportOverlays: vi.fn().mockResolvedValue(undefined),
          finishStageViewportDrag: vi.fn().mockResolvedValue(undefined),
          resetStageWorkspaceCamera: vi.fn().mockResolvedValue(undefined),
          setPreviewMode: vi.fn().mockResolvedValue(undefined),
          setPreviewActivity: vi.fn().mockResolvedValue(undefined),
        },
        vi.fn(),
        space,
      );
      await scene.reset();
      expect(scene.snapshot()).toMatchObject({ ready: true, error: null });
      const document = harness.queuedCommands()[0]!.document as FocusedRecordPreviewDocument;
      harness.enqueueCommand({
        type: 'set-stage-viewport-style',
        requestId: 'style',
        version: 1,
        style: defaultWorldViewportStyle(),
        showHitRegions: true,
      });
      harness.enqueueCommand({
        type: 'set-stage-camera-preview',
        requestId: 'camera-preview',
        version: 1,
        preferences: { size: 30, edge: 'bottom', offset: 1 },
      });
      expect(harness.queuedCommands().map((message) => message.requestId)).toEqual([
        'demo',
        'style',
        'camera-preview',
      ]);

      // Local nested geometry is not permission to admit project-backed content.
      type DemoData = {
        compositions: {
          nodes: { mesh: { texture?: unknown }; composition?: unknown }[];
          inputs?: unknown;
        }[];
        stages: { nodes: { composition: { id: string } }[] }[];
      };
      if (space === 'canvas-2d') {
        const invalid = structuredClone(document);
        (
          invalid.data as unknown as { stages: { nodes: { sprite?: unknown }[] }[] }
        ).stages[0].nodes[1].sprite = { asset: 'private' };
        harness.enqueueCommand({
          type: 'apply-focused-editor-document',
          requestId: 'rejected',
          version: 1,
          document: invalid,
        });
        expect(harness.queuedCommands().map((message) => message.requestId)).toEqual([
          'demo',
          'style',
          'camera-preview',
        ]);
        scene.dispose();
        return;
      }
      const mutations: ((data: DemoData) => void)[] = [
        (data) => {
          data.compositions[0].nodes[0].mesh.texture = { kind: 'asset', id: 'private' };
        },
        (data) => {
          data.compositions[0].nodes[0].composition = { kind: 'composition', id: 'readonly-box' };
        },
        (data) => {
          data.compositions[0].inputs = {};
        },
        (data) => {
          data.stages[0].nodes[2].composition.id = 'other';
        },
      ];
      for (const mutate of mutations) {
        const invalid = structuredClone(document);
        mutate(invalid.data as unknown as DemoData);
        harness.enqueueCommand({
          type: 'apply-focused-editor-document',
          requestId: 'rejected',
          version: 1,
          document: invalid,
        });
      }
      expect(harness.queuedCommands().map((message) => message.requestId)).toEqual([
        'demo',
        'style',
        'camera-preview',
      ]);
      scene.dispose();
    },
  );
  it('rejects Project, runtime and arbitrary asset commands on a built-in port', () => {
    const harness = createFocusedCommandHarness(true);
    for (const message of [
      { type: 'runtime-reset' },
      { type: 'runtime-load-compiled-project' },
      { type: 'set-preview-mode', mode: 'runtime' },
      {
        type: 'apply-focused-editor-document',
        document: {
          kind: 'stage-preview',
          projectInstanceId: 'project',
          recordId: 'viewport-demo',
          resources: [],
        },
      },
      {
        type: 'apply-focused-editor-document',
        document: {
          kind: 'stage-preview',
          projectInstanceId: 'builtin:viewport-demo:local',
          recordId: 'viewport-demo',
          resources: [{ path: 'project:/private.txt' }],
        },
      },
    ])
      harness.enqueueCommand({ ...message, requestId: 'rejected', version: 1 });
    expect(harness.queuedCommands()).toEqual([]);
    harness.enqueueCommand({
      type: 'set-preview-mode',
      mode: 'stage',
      requestId: 'stage',
      version: 1,
    });
    expect(harness.queuedCommands().map((message) => message.requestId)).toEqual(['stage']);
  });

  it('supersedes and aborts focused staging as soon as a newer command arrives', () => {
    const harness = createFocusedCommandHarness();
    harness.enqueueCommand({
      version: 1,
      type: 'apply-focused-editor-document',
      requestId: 'layout-request',
      applySequence: 1,
    });
    const layoutController = harness.stagingController('layout-request');
    expect(layoutController?.signal.aborted).toBe(false);

    harness.enqueueCommand({
      version: 1,
      type: 'apply-focused-editor-document',
      requestId: 'room-request',
      applySequence: 2,
    });

    expect(layoutController?.signal.aborted).toBe(true);
    expect(harness.stagingController('room-request')?.signal.aborted).toBe(false);
    expect(harness.applySequence()).toBe(2);
    expect(harness.queuedCommands().map((message) => message.requestId)).toEqual([
      'layout-request',
      'room-request',
    ]);
  });
});

it('routes focused audition only for the active visible document', () => {
  const widget = fs.readFileSync(path.resolve('../web/widget.html'), 'utf8');
  const start = widget.indexOf('function stopFocusedAudioAudition(');
  const end = widget.indexOf('function setFocusedPreviewSampleTime(', start);
  const ccall = vi.fn().mockReturnValue(1);
  const send = vi.fn();
  const context = {
    Module: { ccall },
    document: { hidden: false },
    nativeExportAvailable: () => true,
    previewActivityActive: true,
    previewActivityVisible: true,
    focusedApplySequence: 4,
    protocolVersion: 1,
    runtimeReady: true,
    send,
  };
  vm.runInNewContext(widget.slice(start, end), context);
  const focusedContext = context as typeof context & {
    setFocusedAudioAudition(message: Record<string, unknown>): void;
    stopFocusedAudioAudition(): void;
  };
  const solo = {
    requestId: 'audition',
    action: 'solo-video',
    camera: 'workspace',
    generation: 4,
    nodePath: ['mounted', 'composition:', 'video'],
  };
  expect(() => focusedContext.setFocusedAudioAudition({ ...solo, generation: 3 })).toThrow('stale');
  expect(() => focusedContext.setFocusedAudioAudition({ ...solo, nodePath: [] })).toThrow(
    'invalid',
  );
  context.previewActivityActive = false;
  expect(() => focusedContext.setFocusedAudioAudition(solo)).toThrow('stale');
  expect(ccall).not.toHaveBeenCalled();
  context.previewActivityActive = true;
  focusedContext.setFocusedAudioAudition(solo);
  expect(JSON.parse(ccall.mock.lastCall![3][0])).toEqual({
    action: 'solo-video',
    camera: 'workspace',
    generation: 4,
    nodePath: solo.nodePath,
  });
  expect(send).toHaveBeenLastCalledWith({
    version: 1,
    type: 'command-result',
    requestId: 'audition',
    ok: true,
  });
  context.previewActivityVisible = false;
  focusedContext.stopFocusedAudioAudition();
  expect(JSON.parse(ccall.mock.lastCall![3][0])).toEqual({ action: 'stop' });
});
