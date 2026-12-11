import { describe, expect, it, vi } from 'vite-plus/test';
import { BuiltinViewportScene } from '@/preview/builtin-viewport-scene';
import type { EnginePreviewController } from '@/hooks/use-engine-preview';
import type {
  AppliedPreviewDocumentResult,
  FocusedRecordPreviewDocument,
  StageTransformDelta,
} from '../../shared/focused-preview-contracts';
import type {
  StageViewportEditConfig,
  StageViewportDragEvent,
  ViewportTransform,
} from '../../shared/preview-protocol';

function ack(
  identity: string,
  revision: AppliedPreviewDocumentResult['revision'],
): AppliedPreviewDocumentResult {
  return {
    disposition: 'applied',
    projectInstanceId: identity,
    revision,
    kind: 'stage-preview',
    recordId: 'viewport-demo',
    resourceStageGeneration: 1,
  };
}

function harness(space: 'canvas-2d' | 'world-3d' = 'world-3d') {
  const transport = {
    applyFocusedEditorDocument: vi.fn(
      async (doc: FocusedRecordPreviewDocument, _sequence: number, _retired?: string[]) =>
        ack(doc.projectInstanceId, doc.revision),
    ),
    applyStageTransformDelta: vi.fn(async (delta: StageTransformDelta, _sequence: number) =>
      ack(delta.projectInstanceId, delta.nextRevision),
    ),
    setStageViewportEdit: vi.fn(async (_config: StageViewportEditConfig | null) => {}),
    clearStageViewportOverlays: vi.fn(async (_id: string) => {}),
    finishStageViewportDrag: vi.fn(async (_config: string, _id: string) => {}),
    resetStageWorkspaceCamera: vi.fn(async () => {}),
    setPreviewMode: vi.fn(
      async (_mode: Parameters<EnginePreviewController['setPreviewMode']>[0]) => {},
    ),
    setPreviewActivity: vi.fn(async (_active: boolean, _visible?: boolean) => {}),
  };
  const scene = new BuiltinViewportScene(transport, vi.fn(), space);
  const config = () => transport.setStageViewportEdit.mock.calls.at(-1)![0]!;
  const event = (id: string) => ({
    version: 1 as const,
    type: 'stage-viewport-drag' as const,
    configurationId: config().configurationId,
    routeId: scene.routeId,
    dragId: id,
  });
  const release = (id: string, transform: ViewportTransform) => {
    expect(scene.handle({ ...event(id), phase: 'begin', nodePath: ['box'] })).toBe(true);
    expect(scene.handle({ ...event(id), phase: 'release', transform })).toBe(true);
  };
  return { scene, transport, config, event, release };
}

describe('built-in viewport local destination', () => {
  it('reconciles a visibility change while initial activation is awaiting acknowledgment', async () => {
    const h = harness();
    let activate!: () => void;
    h.transport.setPreviewActivity.mockImplementationOnce(async () => {});
    h.transport.setPreviewActivity.mockImplementationOnce(
      () =>
        new Promise<void>((resolve) => {
          activate = resolve;
        }),
    );
    const reset = h.scene.reset();
    await vi.waitFor(() => expect(h.transport.setPreviewActivity).toHaveBeenCalledTimes(2));
    await h.scene.setVisible(false);
    activate();
    await reset;
    expect(h.scene.snapshot().ready).toBe(true);
    expect(h.transport.setPreviewActivity.mock.calls).toEqual([
      [true, false],
      [true, true],
      [false, false],
    ]);
    h.scene.dispose();
  });

  it('applies the resource-free fixture before revealing the host and configures an independent route', async () => {
    const h = harness();
    await h.scene.reset();
    const document = h.transport.applyFocusedEditorDocument.mock.calls[0]![0];
    expect(document.projectInstanceId).toMatch(/^builtin:viewport-demo:/);
    expect(document.resources).toEqual([]);
    expect(document.kind).toBe('stage-preview');
    expect(h.config()).toMatchObject({
      space: 'world-3d',
      showGrid: true,
      nodePath: ['box'],
      routeId: h.scene.routeId,
      revision: document.revision,
    });
    expect(h.transport.setPreviewActivity.mock.calls).toEqual([
      [true, false],
      [true, true],
    ]);
    expect(h.scene.snapshot().ready).toBe(true);
    await h.scene.setVisible(false);
    await h.scene.setVisible(true);
    expect(h.transport.setPreviewActivity.mock.calls.slice(-2)).toEqual([
      [false, false],
      [true, true],
    ]);
    expect(h.transport.applyFocusedEditorDocument).toHaveBeenCalledTimes(1);
    h.scene.dispose();
  });

  it('serializes released speculative overlays without blocking a second gesture', async () => {
    const h = harness();
    await h.scene.reset();
    let complete!: (result: AppliedPreviewDocumentResult) => void;
    h.transport.applyStageTransformDelta.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          complete = resolve;
        }),
    );
    h.release('first', { position: [1, 2, -5] });
    await vi.waitFor(() => expect(h.transport.applyStageTransformDelta).toHaveBeenCalledTimes(1));
    h.release('second', { scale: [2, 2, 2] });
    expect(h.transport.applyStageTransformDelta).toHaveBeenCalledTimes(1);
    const first = h.transport.applyStageTransformDelta.mock.calls[0]![0];
    complete(ack(first.projectInstanceId, first.nextRevision));
    await vi.waitFor(() => expect(h.transport.applyStageTransformDelta).toHaveBeenCalledTimes(2));
    const second = h.transport.applyStageTransformDelta.mock.calls[1]![0];
    expect(second.baseRevision).toBe(first.nextRevision);
    expect(first.retiredOverlayIds).toEqual(['first']);
    expect(second.retiredOverlayIds).toEqual(['second']);
    expect(second.transforms[0]!.transform).toMatchObject({
      position: [1, 2, -5],
      scale: [2, 2, 2],
    });
    await vi.waitFor(() => expect(h.scene.snapshot().revision).toBe(second.nextRevision));
    h.scene.dispose();
  });

  it('admits read-only nested selections without accepting writes and resets local controls', async () => {
    const h = harness();
    await h.scene.reset();
    const path = ['small-box', 'composition:', 'box'];
    expect(
      h.scene.handle({
        version: 1,
        type: 'stage-viewport-selection',
        routeId: h.scene.routeId,
        configurationId: h.config().configurationId,
        selectionPath: path,
      }),
    ).toBe(true);
    h.scene.setTool('rotate');
    await vi.waitFor(() =>
      expect(h.config()).toMatchObject({ nodePath: [], selectionPath: path, tool: 'rotate' }),
    );
    expect(h.scene.handle({ ...h.event('readonly'), phase: 'begin', nodePath: path })).toBe(false);
    expect(h.transport.applyStageTransformDelta).not.toHaveBeenCalled();
    h.scene.toggleOrientation();
    await h.scene.reset();
    expect(h.scene.snapshot()).toMatchObject({
      tool: 'select',
      orientation: 'world',
      projection: 'perspective-3d',
      selection: [['box']],
    });
    h.scene.dispose();
  });

  it('cancels without mutation and rejects old releases after reset', async () => {
    const h = harness();
    await h.scene.reset();
    expect(h.scene.handle({ ...h.event('cancel'), phase: 'begin', nodePath: ['box'] })).toBe(true);
    expect(h.scene.handle({ ...h.event('cancel'), phase: 'cancel' })).toBe(true);
    expect(h.transport.applyStageTransformDelta).not.toHaveBeenCalled();
    let complete!: (result: AppliedPreviewDocumentResult) => void;
    h.transport.applyStageTransformDelta.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          complete = resolve;
        }),
    );
    h.release('old', { position: [4, 5, -5] });
    await vi.waitFor(() => expect(h.transport.applyStageTransformDelta).toHaveBeenCalledTimes(1));
    const stale: StageViewportDragEvent = {
      ...h.event('old'),
      phase: 'release',
      position: [9, 9, -5],
    };
    const old = h.transport.applyStageTransformDelta.mock.calls[0]![0];
    await h.scene.reset();
    const resetRevision = h.scene.snapshot().revision;
    complete(ack(old.projectInstanceId, old.nextRevision));
    await Promise.resolve();
    expect(h.scene.handle(stale)).toBe(false);
    expect(h.scene.snapshot().revision).toBe(resetRevision);
    expect(h.transport.applyFocusedEditorDocument).toHaveBeenCalledTimes(2);
    h.scene.dispose();
  });
});

it('admits a Canvas2D demonstration and retires local bounds gestures through a focused document', async () => {
  const h = harness('canvas-2d');
  await h.scene.reset();
  expect(h.scene.snapshot().ready).toBe(true);
  expect(h.config().space).toBe('canvas-2d');
  expect(h.transport.applyFocusedEditorDocument.mock.calls[0]![0].data).toMatchObject({
    stages: [{ space: 'canvas-2d' }],
    compositions: [],
    motionTracks: [],
  });
  const bounds = { x: -360, y: -240, width: 800, height: 480 };
  const common = {
    version: 1 as const,
    type: 'stage-viewport-drag' as const,
    configurationId: h.config().configurationId,
    routeId: h.scene.routeId,
    dragId: 'resize',
  };
  expect(
    h.scene.handle({ ...common, phase: 'begin', intentKind: 'bounds', nodePath: ['box'] }),
  ).toBe(true);
  expect(
    h.scene.handle({
      ...common,
      phase: 'release',
      intent: { kind: 'bounds', bounds },
    }),
  ).toBe(true);
  await vi.waitFor(() => expect(h.transport.applyFocusedEditorDocument).toHaveBeenCalledTimes(2));
  const [document, , retired] = h.transport.applyFocusedEditorDocument.mock.calls[1]!;
  expect(retired).toEqual(['resize']);
  const stage = (document.data as { stages: { nodes: { id: string }[] }[] }).stages[0]!;
  expect(stage.nodes.find((node) => node.id === 'box')).toMatchObject({
    id: 'box',
    transform: { position: [960, 540, 0] },
    bounds,
  });
  expect(stage.nodes.map((node) => node.id)).toEqual(['camera', 'box', 'other']);
  await vi.waitFor(() => expect(h.scene.snapshot().revision).toBe(document.revision));
  h.scene.dispose();
});
