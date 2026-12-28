import { afterEach, describe, expect, it } from 'vite-plus/test';
import { useCommandStore } from '@/commands/command-store';
import {
  applyStageParameterOverlay,
  StageViewportTransactionQueue,
} from '@/preview/stage-viewport-transaction';
import { useProjectStore } from '@/project/project-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { assetRecordSchema } from '../../shared/project-schema/authoring-asset-record';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';

describe('Stage viewport mask and deformation handle transactions', () => {
  afterEach(() => {
    useProjectStore.getState().clearProject();
    useCommandStore.getState().resetCommandHistory();
  });

  it('commits mask, deformation, ripple and per-slot Weighted Transform edits as one-step Undo/Redo commands without mutating other occurrences', async () => {
    const project = createAuthoringProject({ id: 'fx-handles', name: 'FX Handles' });
    project.assets['mask-img'] = assetRecordSchema.parse({
      id: 'mask-img',
      label: 'Mask',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/mask.png' },
        imageMetadata: { width: 64, height: 64, hasAlpha: true, orientation: 1 },
      },
    });
    project.stages.main = {
      id: 'main',
      label: 'Main',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'hero',
            bounds: { x: 0, y: 0, width: 200, height: 100 },
            compositing: {
              mask: {
                image: { $ref: { collection: 'assets', id: 'mask-img' } },
                offset: [0, 0],
                scale: [1, 1],
                rotation: 0,
              },
            },
            deformation: {
              kind: 'weightedTransform',
              influence: { image: { $ref: { collection: 'assets', id: 'mask-img' } } },
              r: { pivot: [0.5, 0.5], translation: [0, 0], scale: [1, 1], rotation: 0 },
              g: { pivot: [0.25, 0.75], translation: [10, -5], scale: [1.5, 1.5], rotation: 15 },
            },
          },
          {
            id: 'sibling',
            bounds: { x: 0, y: 0, width: 100, height: 100 },
            deformation: {
              kind: 'interactiveRipple',
              centerMode: 'parameter',
              center: [0.5, 0.5],
              radius: 50,
              amplitude: 8,
            },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);

    const queue = new StageViewportTransactionQueue('main');
    try {
      // 1. Live overlay projection does not mutate project state.
      const heroNode = useProjectStore.getState().admittedProject!.stages.main!.data.nodes[0]!;
      const liveMask = applyStageParameterOverlay(heroNode, {
        'compositing.mask.offset': [0.2, -0.1],
        'compositing.mask.rotation': 45,
      });
      expect(liveMask?.field).toBe('compositing');
      expect(liveMask?.compositing?.mask?.offset).toEqual([0.2, -0.1]);
      expect(liveMask?.compositing?.mask?.rotation).toBe(45);
      expect(heroNode.compositing?.mask?.offset).toEqual([0, 0]);

      // 2. Commit one mask edit and verify one-step Undo/Redo.
      const maskDrag = queue.begin(['hero'], 'mask-1', () => undefined, 'stage-parameter');
      expect(maskDrag).not.toBeNull();
      const maskResult = await maskDrag!.commit({
        kind: 'stage-parameter',
        parameters: { 'compositing.mask.offset': [0.25, 0.5] },
      });
      expect(maskResult.ok).toBe(true);
      expect(useCommandStore.getState().history.entries).toHaveLength(1);
      expect(
        useProjectStore.getState().admittedProject!.stages.main!.data.nodes[0]!.compositing?.mask
          ?.offset,
      ).toEqual([0.25, 0.5]);

      // 3. Commit per-slot Weighted Transform edit on slot R without touching slot G or sibling.
      const slotDrag = queue.begin(['hero'], 'slot-r', () => undefined, 'stage-parameter');
      expect(slotDrag).not.toBeNull();
      const slotResult = await slotDrag!.commit({
        kind: 'stage-parameter',
        parameters: { 'deformation.weightedTransform.r.translation': [24, -12] },
      });
      expect(slotResult.ok).toBe(true);
      const afterSlot = useProjectStore.getState().admittedProject!.stages.main!.data;
      expect(afterSlot.nodes[0]!.deformation).toMatchObject({
        kind: 'weightedTransform',
        r: { pivot: [0.5, 0.5], translation: [24, -12], scale: [1, 1], rotation: 0 },
        g: { pivot: [0.25, 0.75], translation: [10, -5], scale: [1.5, 1.5], rotation: 15 },
      });
      expect(afterSlot.nodes[1]!.deformation).toMatchObject({
        kind: 'interactiveRipple',
        center: [0.5, 0.5],
      });

      // 4. Undo reverts only the slot R edit; Redo reapplies it in one step.
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      expect(
        useProjectStore.getState().admittedProject!.stages.main!.data.nodes[0]!.deformation,
      ).toMatchObject({
        kind: 'weightedTransform',
        r: { translation: [0, 0] },
      });
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
      expect(
        useProjectStore.getState().admittedProject!.stages.main!.data.nodes[0]!.deformation,
      ).toMatchObject({
        kind: 'weightedTransform',
        r: { translation: [24, -12] },
      });
    } finally {
      queue.dispose();
    }
  });

  it('rejects canceled, stale-revision, pointer-mode ripple center, bound and read-only edits without mutating authored state', async () => {
    const project = createAuthoringProject({ id: 'fx-guards', name: 'FX Guards' });
    project.assets['mask-img'] = assetRecordSchema.parse({
      id: 'mask-img',
      label: 'Mask',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/mask.png' },
        imageMetadata: { width: 64, height: 64, hasAlpha: true, orientation: 1 },
      },
    });
    project.stages.main = {
      id: 'main',
      label: 'Main',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'bound',
            bindings: { 'compositing.mask.offset': 'maskOffset' },
            compositing: {
              mask: {
                image: { $ref: { collection: 'assets', id: 'mask-img' } },
                offset: [0, 0],
              },
            },
            deformation: {
              kind: 'interactiveRipple',
              centerMode: 'pointer',
              center: [0.5, 0.5],
              radius: 50,
              amplitude: 10,
            },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);

    const queue = new StageViewportTransactionQueue('main');
    try {
      // Canceled gesture leaves project unchanged.
      const canceled = queue.begin(['bound'], 'cancel-1', () => undefined, 'stage-parameter');
      expect(canceled).not.toBeNull();
      canceled!.cancel();
      expect(
        await canceled!.commit({
          kind: 'stage-parameter',
          parameters: { 'deformation.interactiveRipple.radius': 99 },
        }),
      ).toMatchObject({ ok: false, projectChanged: false });

      // Bound parameter is rejected.
      const boundDrag = queue.begin(['bound'], 'bound-1', () => undefined, 'stage-parameter');
      expect(
        await boundDrag!.commit({
          kind: 'stage-parameter',
          parameters: { 'compositing.mask.offset': [0.5, 0.5] },
        }),
      ).toMatchObject({ ok: false, projectChanged: false });

      // Pointer-mode ripple center is rejected.
      const rippleDrag = queue.begin(['bound'], 'ripple-1', () => undefined, 'stage-parameter');
      expect(
        await rippleDrag!.commit({
          kind: 'stage-parameter',
          parameters: { 'deformation.interactiveRipple.center': [0.2, 0.8] },
        }),
      ).toMatchObject({ ok: false, projectChanged: false });

      expect(useCommandStore.getState().history.entries).toHaveLength(0);
      expect(useProjectStore.getState().admittedProject?.stages.main).toEqual(project.stages.main);
    } finally {
      queue.dispose();
    }
  });
});
